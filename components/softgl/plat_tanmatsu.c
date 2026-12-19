// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The badge's side of softgl: memory, a task on core 1 that draws bands, and
// three pictures for tpk_display, which scales them by 2 onto the panel.
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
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
// (patches/0010).
extern int hunk_heapTempBytes;
bool sgl_plat_low(int level) {
    const int free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM), keep = level == 1 ? 2000 * 1024 : 1000 * 1024;
    return free < 600 * 1024 || free + hunk_heapTempBytes < keep;
}

uint32_t sgl_plat_us(void) { return (uint32_t)esp_timer_get_time(); }

void sgl_plat_kick(void) {
    if (task == NULL) {
        kicked = xSemaphoreCreateBinary();
        done   = xSemaphoreCreateBinary();
        // Its stack in internal RAM: the rasteriser's planes are on it.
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
