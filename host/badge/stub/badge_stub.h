// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
// What the port's files use of ESP-IDF and tanmatsu-port-kit, for a PC.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/random.h>
#include <time.h>
#include <unistd.h>
#define MALLOC_CAP_SPIRAM 0
#define MALLOC_CAP_INTERNAL 0
#define ESP_OK 0
#define portMAX_DELAY 1000
#define pdMS_TO_TICKS(x) (x)
#define TPK_AUDIO_SAMPLE_RATE 22050
static inline void*   heap_caps_malloc(size_t n, int c) { (void)c; return malloc(n); }
static inline void*   heap_caps_calloc(size_t n, size_t s, int c) { (void)c; return calloc(n, s); }
static inline void    esp_fill_random(void* p, size_t n) { (void)!getrandom(p, n, 0); }
static inline int64_t esp_timer_get_time(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}
static inline void vTaskDelay(int ms) { usleep(ms * 1000); }
static inline void tpk_crashlog_progress(void) {}
#define tpk_sdlog_printf printf
int tpk_audio_start(void (*fill)(int16_t*, int));
