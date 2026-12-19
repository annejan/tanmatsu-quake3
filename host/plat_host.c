// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The PC's side of softgl, for tests: a second thread as the second core, and
// a hidden window, because the engine's input code wants one. With
// SGL_THREADS=1 all is drawn on one thread.
#ifndef NO_WINDOW  // host/badge
#include <SDL.h>
#endif
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "softgl.h"

static sem_t kicked, done;
static uint16_t pictures[3][SGL_MAX_W * SGL_MAX_H];
static int at;
static int two = -1;

static void *worker(void *arg) {
    (void)arg;
    for (;;) {
        sem_wait(&kicked);
        sgl_work(1);
    }
}
#ifndef NO_WINDOW
static SDL_Window *window;
void *q3_plat_window(void) {
    if (!SDL_WasInit(SDL_INIT_VIDEO)) SDL_Init(SDL_INIT_VIDEO);
    if (!window) window = SDL_CreateWindow("softgl", 0, 0, SGL_MAX_W, SGL_MAX_H, SDL_WINDOW_HIDDEN);
    return window;
}
#endif
void *sgl_plat_alloc(size_t n) { return calloc(1, n); }
void *sgl_plat_alloc_fast(size_t n) { return calloc(1, n); }
void sgl_plat_free(void *p) { free(p); }
// SGL_TEX_KB=<n>: as if there were n KB for textures.
bool sgl_plat_low(int level) {
    const char *e = getenv("SGL_TEX_KB");
    return e && (int)(sgl_stats.tex_bytes / 1024) > atoi(e) - (level == 1 ? 2000 : 1000);
}
void sgl_plat_work(int work) { (void)work; }
void sgl_plat_log_work(uint32_t frames) { (void)frames; }
uint32_t sgl_plat_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000000LL + t.tv_nsec / 1000);
}
void sgl_plat_kick(void) {
    if (two < 0) {
        const char *t = getenv("SGL_THREADS");
        two = !t || atoi(t) > 1;
        sem_init(&kicked, 0, 0), sem_init(&done, 0, 0);
        pthread_t th;
        if (two) pthread_create(&th, NULL, worker, NULL);
    }
    if (two) sem_post(&kicked);
}
void sgl_plat_wait(void) { sem_wait(&done); }
void sgl_plat_done(void) { sem_post(&done); }
uint16_t *sgl_plat_picture(void) { return pictures[at = (at + 1) % 3]; }
// SGL_DUMP=<prefix>: every 50th picture to <prefix>NNNNN.ppm; SGL_STATS=1: a line for it.
void sgl_plat_present(uint16_t *p) {
    static int n;
    const char *d = getenv("SGL_DUMP");
    const char *e = getenv("SGL_EVERY");
    const int every = e ? atoi(e) : 50;
    if (++n % every) return;
    if (getenv("SGL_STATS"))
        fprintf(stderr, "[sgl] %d: %u tris %u attrs %u states %u pixels %u dropped %u tex bytes %u failed\n", n, sgl_stats.tris,
                sgl_stats.verts, sgl_stats.states, sgl_stats.pixels, sgl_stats.dropped, sgl_stats.tex_bytes, sgl_stats.tex_failed);
    if (!d) return;
    char name[512];
    snprintf(name, sizeof name, "%s%05d.ppm", d, n);
    FILE *f = fopen(name, "wb");
    if (!f) return;
    fprintf(f, "P6 %d %d 255\n", SGL_MAX_W, SGL_MAX_H);
    for (int i = 0; i < SGL_MAX_W * SGL_MAX_H; i++) {
        const unsigned char c[3] = {p[i] >> 8 & 0xf8, p[i] >> 3 & 0xfc, p[i] << 3 & 0xf8};
        fwrite(c, 1, 3, f);
    }
    fclose(f);
}
