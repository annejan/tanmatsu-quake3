// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Faster reads from the SD card, in two places:
//
// - read(): Xash's FS_Read reads anything over 1 KB straight into the
//   engine's buffer, which is almost never aligned to the cache line. The SD
//   host can DMA only into an aligned buffer, so the driver then reads one
//   sector per command through a bounce buffer (port-game skill,
//   storage-memory.md, "Read speed"). FATFS copies the bytes up to the next
//   sector boundary from its own buffer and DMAs the whole sectors after
//   them straight into the destination: those must start on 128 bytes. A
//   read of Q3_BOUNCE_MIN bytes or more where they would not goes through
//   a buffer of our own, at an offset that puts them on 128 bytes.
// - sdmmc_read_sectors(): reads of a few sectors (FS_Read's 2 KB refills,
//   the FAT's own walks) go through a small read cache of 16 KB lines, after
//   tanmatsu-xcom components/openxcom/port/sdcache.c (a8f67af), where it
//   halved UFO's start on the badge.
//
// Both count what they do, for the heartbeat (q3_fastread_stats).

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "q3_port.h"
#include "sdmmc_cmd.h"
#include "tpk_profiler.h"

static const char TAG[] = "quake3";

// ---- read() ----

#define ALIGN         128          // covers either L2 line size
#define Q3_BOUNCE_MIN 4096         // smaller reads are not worth the copy
#define BOUNCE_SIZE   (64 * 1024)  // one read() of up to 128 sectors
#define SECTOR_BYTES  512

static uint8_t*          bounce;
static SemaphoreHandle_t bounce_lock;
static bool              bounce_tried;

static volatile uint32_t read_calls, read_bounced;
static volatile uint64_t read_bytes, read_us;

ssize_t __real_read(int fd, void* buf, size_t count);

static bool bounce_ready(void) {
    if (bounce != NULL) {
        return true;
    }
    if (bounce_tried) {
        return false;
    }
    bounce_tried = true;
    bounce_lock  = xSemaphoreCreateMutex();
    bounce       = heap_caps_aligned_alloc(ALIGN, BOUNCE_SIZE + ALIGN, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA);
    if (bounce_lock == NULL || bounce == NULL) {
        ESP_LOGW(TAG, "fast read: no memory, reads go straight to the card");
        heap_caps_free(bounce);
        bounce = NULL;
        return false;
    }
    return true;
}

// The bytes FATFS copies from its own sector buffer before it DMAs whole
// sectors: up to the next sector boundary of the file position.
static size_t head_bytes(int fd) {
    const off_t pos = lseek(fd, 0, SEEK_CUR);
    return pos < 0 ? 0 : (size_t)((SECTOR_BYTES - pos % SECTOR_BYTES) % SECTOR_BYTES);
}

ssize_t __wrap_read(int fd, void* buf, size_t count) {
    const int64_t start = esp_timer_get_time();
    ssize_t       done;

    tpk_profiler_io = TPK_PROFILER_IO_READ;

    if (count < Q3_BOUNCE_MIN || (((uintptr_t)buf + head_bytes(fd)) & (ALIGN - 1)) == 0 || !bounce_ready()) {
        done = __real_read(fd, buf, count);
    } else {
        xSemaphoreTake(bounce_lock, portMAX_DELAY);
        done = 0;
        while ((size_t)done < count) {
            // the whole sectors of this piece start on 128 bytes in bounce
            const size_t  pad  = (ALIGN - (head_bytes(fd) & (ALIGN - 1))) & (ALIGN - 1);
            const size_t  want = count - done < BOUNCE_SIZE ? count - done : BOUNCE_SIZE;
            const ssize_t got  = __real_read(fd, bounce + pad, want);
            if (got < 0) {
                if (done == 0) {
                    done = got;
                }
                break;
            }
            memcpy((uint8_t*)buf + done, bounce + pad, got);
            done += got;
            if ((size_t)got < want) {
                break;  // end of the file
            }
        }
        xSemaphoreGive(bounce_lock);
        read_bounced++;
    }

    read_calls++;
    if (done > 0) {
        read_bytes += done;
    }
    read_us += esp_timer_get_time() - start;
    tpk_profiler_io = TPK_PROFILER_IO_NONE;
    return done;
}

// ---- sdmmc_read_sectors(), after tanmatsu-xcom port/sdcache.c ----

#define SECTOR       512
#define LINE_SECTORS 32  // 16 KB, one card command
#define LINES        16  // 256 KB of PSRAM
#define SMALL_READ   8   // reads of fewer sectors go through the cache
#define NO_LINE      UINT32_MAX

typedef struct {
    uint32_t first;  // first sector of the line, NO_LINE if empty
    uint32_t used;   // for LRU: the access counter at the last use
} line_t;

static uint8_t*          lines_data;  // LINES * LINE_SECTORS * SECTOR, aligned for DMA
static line_t            lines[LINES];
static SemaphoreHandle_t cache_lock;
static volatile bool     cache_ready;
static uint32_t          clock_now;
static volatile uint32_t hits, misses, bypass;

esp_err_t __real_sdmmc_read_sectors(sdmmc_card_t* card, void* dst, size_t start_sector, size_t sector_count);
esp_err_t __real_sdmmc_write_sectors(sdmmc_card_t* card, const void* src, size_t start_sector, size_t sector_count);
esp_err_t __real_sdmmc_erase_sectors(sdmmc_card_t* card, size_t start_sector, size_t sector_count,
                                     sdmmc_erase_arg_t arg);

void q3_fastread_init(void) {
    if (cache_ready) {
        return;
    }
    cache_lock = xSemaphoreCreateMutex();
    lines_data = heap_caps_aligned_alloc(ALIGN, (size_t)LINES * LINE_SECTORS * SECTOR,
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA);
    if (cache_lock == NULL || lines_data == NULL) {
        ESP_LOGW(TAG, "SD read cache: no memory, reads go straight to the card");
        return;
    }
    for (int i = 0; i < LINES; i++) {
        lines[i].first = NO_LINE;
    }
    cache_ready = true;
    ESP_LOGI(TAG, "SD read cache: %d KB, %d KB lines", LINES * LINE_SECTORS * SECTOR / 1024,
             LINE_SECTORS * SECTOR / 1024);
}

// The line that holds `sector`, filled from the card if needed. Under lock.
static const uint8_t* line_for(sdmmc_card_t* card, uint32_t sector, esp_err_t* err) {
    const uint32_t first = sector - sector % LINE_SECTORS;
    int            empty = -1, oldest = 0;
    for (int i = 0; i < LINES; i++) {
        if (lines[i].first == first) {
            lines[i].used = ++clock_now;
            hits++;
            return lines_data + (size_t)i * LINE_SECTORS * SECTOR;
        }
        if (lines[i].first == NO_LINE) {
            empty = i;
        } else if (lines[i].used < lines[oldest].used) {
            oldest = i;
        }
    }
    const int i = empty >= 0 ? empty : oldest;
    // A line must not reach past the end of the card.
    uint32_t       count    = LINE_SECTORS;
    const uint32_t capacity = (uint32_t)card->csd.capacity;
    if (capacity != 0 && first + count > capacity) {
        count = capacity - first;
    }
    uint8_t* buf   = lines_data + (size_t)i * LINE_SECTORS * SECTOR;
    lines[i].first = NO_LINE;
    *err           = __real_sdmmc_read_sectors(card, buf, first, count);
    if (*err != ESP_OK) {
        return NULL;
    }
    lines[i].first = first;
    lines[i].used  = ++clock_now;
    misses++;
    return buf;
}

static void drop(uint32_t start, uint32_t count) {
    for (int i = 0; i < LINES; i++) {
        if (lines[i].first != NO_LINE && lines[i].first < start + count && start < lines[i].first + LINE_SECTORS) {
            lines[i].first = NO_LINE;
        }
    }
}

esp_err_t __wrap_sdmmc_read_sectors(sdmmc_card_t* card, void* dst, size_t start_sector, size_t sector_count) {
    if (!cache_ready || sector_count >= SMALL_READ) {
        // Large reads already go to the card in few commands.
        if (cache_ready) {
            bypass++;
        }
        return __real_sdmmc_read_sectors(card, dst, start_sector, sector_count);
    }
    xSemaphoreTake(cache_lock, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    uint8_t*  out = dst;
    for (size_t s = start_sector; s < start_sector + sector_count; s++) {
        const uint8_t* line = line_for(card, s, &err);
        if (line == NULL) {
            break;
        }
        memcpy(out, line + (s % LINE_SECTORS) * SECTOR, SECTOR);
        out += SECTOR;
    }
    xSemaphoreGive(cache_lock);
    if (err != ESP_OK) {
        // The line read failed: try the sectors asked for alone.
        return __real_sdmmc_read_sectors(card, dst, start_sector, sector_count);
    }
    return ESP_OK;
}

esp_err_t __wrap_sdmmc_write_sectors(sdmmc_card_t* card, const void* src, size_t start_sector, size_t sector_count) {
    if (!cache_ready) {
        return __real_sdmmc_write_sectors(card, src, start_sector, sector_count);
    }
    xSemaphoreTake(cache_lock, portMAX_DELAY);
    // Drop first, under the lock: no read can bring the old data back.
    drop(start_sector, sector_count);
    esp_err_t err = __real_sdmmc_write_sectors(card, src, start_sector, sector_count);
    xSemaphoreGive(cache_lock);
    return err;
}

esp_err_t __wrap_sdmmc_erase_sectors(sdmmc_card_t* card, size_t start_sector, size_t sector_count,
                                     sdmmc_erase_arg_t arg) {
    if (!cache_ready) {
        return __real_sdmmc_erase_sectors(card, start_sector, sector_count, arg);
    }
    xSemaphoreTake(cache_lock, portMAX_DELAY);
    drop(start_sector, sector_count);
    esp_err_t err = __real_sdmmc_erase_sectors(card, start_sector, sector_count, arg);
    xSemaphoreGive(cache_lock);
    return err;
}

void q3_fastread_stats(q3_fastread_stats_t* s) {
    s->read_calls   = read_calls;
    s->read_bounced = read_bounced;
    s->read_kb      = (uint32_t)(read_bytes / 1024);
    s->read_ms      = (uint32_t)(read_us / 1000);
    s->cache_hits   = hits;
    s->cache_misses = misses;
    s->cache_bypass = bypass;
}
