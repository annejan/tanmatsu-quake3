// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The badge's side of softgl: memory, a task on core 1 that draws bands, and
// three pictures for tpk_display, which scales them by 2 onto the panel.
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_cpu.h"
#include "riscv/csr.h"
#include "soc/cache_reg.h"
#include "soc/soc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "softgl.h"
#include "tpk_display.h"

#define RASTER_PRIORITY 4  // below the sound and the input
#define RASTER_STACK    6144

static SemaphoreHandle_t kicked, done;
static TaskHandle_t      task;
static uint16_t*         pictures[3];

void q3_frame_done(void);
void sgl_vec_test(void);

static void raster_task(void* arg) {
    (void)arg;
    for (;;) {
        xSemaphoreTake(kicked, portMAX_DELAY);
        sgl_work(1);
    }
}

void* sgl_plat_alloc(size_t size) {
    return heap_caps_aligned_calloc(128, 1, (size + 127) & ~(size_t)127, MALLOC_CAP_SPIRAM);
}
void* sgl_plat_alloc_fast(size_t size) {
    void* p = heap_caps_aligned_calloc(128, 1, (size + 127) & ~(size_t)127, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p == NULL) {
        ESP_LOGE("softgl", "No internal RAM for %u bytes of a band", (unsigned)size);
        p = sgl_plat_alloc(size);
    }
    return p;
}
void sgl_plat_free(void* p) { heap_caps_free(p); }

// What the game still needs after a map's textures: images that unpack, the
// video decoder. The map's file goes back to the heap when the map is loaded
// (patches/0010); a large map's surfaces and models still come (patches/0025).
extern int hunk_heapTempBytes;
int        Hunk_HeapNeed(void);
bool sgl_plat_low(int level) {
    const int free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM) - Hunk_HeapNeed(), keep = level == 1 ? 2000 * 1024 : 1000 * 1024;
    return free < 600 * 1024 || free + hunk_heapTempBytes < keep;
}

uint32_t sgl_plat_us(void) { return (uint32_t)esp_timer_get_time(); }

// What each core does in each kind of work, from the chip's counters. Two
// cycles an instruction or more: it waits for memory, see the lines.
typedef struct { uint64_t cycles, instructions, lines[4]; } count_t;
static count_t counts[2][SGL_WORKS];
void sgl_plat_work(int work) {
    static const uint32_t regs[2][4] = {
        {CACHE_L1_IBUS0_ACS_NXTLVL_RD_CNT_REG, CACHE_L1_DBUS0_ACS_NXTLVL_RD_CNT_REG,
         CACHE_L2_IBUS0_ACS_NXTLVL_RD_CNT_REG, CACHE_L2_DBUS0_ACS_NXTLVL_RD_CNT_REG},
        {CACHE_L1_IBUS1_ACS_NXTLVL_RD_CNT_REG, CACHE_L1_DBUS1_ACS_NXTLVL_RD_CNT_REG,
         CACHE_L2_IBUS1_ACS_NXTLVL_RD_CNT_REG, CACHE_L2_DBUS1_ACS_NXTLVL_RD_CNT_REG}};
    static struct { int work; bool on; uint32_t cycles, instructions, lines[4]; } last[2];
    const int      core = esp_cpu_get_core_id();
    const uint32_t c = RV_READ_CSR(mcycle), n = RV_READ_CSR(minstret);
    count_t*       to = &counts[core][last[core].work];
    if (!last[core].on) {
        last[core].on = true;
        REG_WRITE(CACHE_L1_CACHE_ACS_CNT_CTRL_REG, 0xFF);
        REG_WRITE(CACHE_L2_CACHE_ACS_CNT_CTRL_REG, 0xFFFF);
    } else {
        to->cycles += c - last[core].cycles, to->instructions += n - last[core].instructions;
    }
    for (int i = 0; i < 4; i++) {
        const uint32_t v = REG_READ(regs[core][i]);
        to->lines[i] += v - last[core].lines[i], last[core].lines[i] = v;
    }
    last[core].work = work, last[core].cycles = c, last[core].instructions = n;
}
void sgl_plat_log_work(uint32_t frames) {
    static count_t     before[2][SGL_WORKS];
    static const char* name[] = {"engine", "draws", "waits"};
    for (int core = 0; core < 2; core++) {
        for (int w = 0; w < SGL_WORK_WAIT; w++) {
            const count_t now = counts[core][w], *b = &before[core][w];
            if (now.cycles != b->cycles) {
#define EACH(m) (unsigned)((now.m - b->m) / frames)
                ESP_LOGI("softgl", "a frame: core %d %s: %u kcycles, %u kinstructions; lines: L1 code %u data %u, L2 code %u data %u",
                         core, name[w], EACH(cycles) / 1000, EACH(instructions) / 1000, EACH(lines[0]), EACH(lines[1]),
                         EACH(lines[2]), EACH(lines[3]));
#undef EACH
            }
            before[core][w] = now;
        }
    }
}

void sgl_plat_kick(void) {
    if (task == NULL) {
        kicked = xSemaphoreCreateBinary();
        done   = xSemaphoreCreateBinary();
        // Its stack in internal RAM: the rasteriser's planes are on it.
#ifdef SGL_VEC_TEST
        sgl_vec_test();
#endif
        xTaskCreatePinnedToCore(raster_task, "q3-raster", RASTER_STACK, NULL, RASTER_PRIORITY, &task, 1);
    }
    xSemaphoreGive(kicked);
}
void sgl_plat_wait(void) { xSemaphoreTake(done, portMAX_DELAY); }
void sgl_plat_done(void) { xSemaphoreGive(done); }

uint16_t* sgl_plat_picture(void) {
    if (pictures[0] == NULL) {
        ESP_ERROR_CHECK(tpk_display_init(SGL_MAX_W, SGL_MAX_H));
        for (int i = 0; i < 3; i++) {
            pictures[i] = tpk_display_alloc_buffer(SGL_MAX_W, SGL_MAX_H);
            assert(pictures[i] != NULL);
        }
    }
    static int last;
    for (;;) {  // one of three is always free, or is soon
        for (int i = 1; i <= 3; i++) {
            const int n = (last + i) % 3;
            if (!tpk_display_picture_busy(pictures[n])) {
                last = n;
                return pictures[n];
            }
        }
        vTaskDelay(1);
    }
}
void sgl_plat_present(uint16_t* picture) {
    tpk_display_present_async(picture);
    q3_frame_done();
}
