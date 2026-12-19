// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
//
// In place of code/sdl/sdl_snd.c: the engine mixes into a ring ahead of the
// play position, tpk_audio's task copies from it and moves the position on.
#include "qcommon/q_shared.h"
#include "client/snd_local.h"

#include "esp_heap_caps.h"
#include "q3_port.h"
#include "tpk_audio.h"

#if TPK_AUDIO_SAMPLE_RATE != Q3_SOUND_RATE
#error "CONFIG_TPK_AUDIO_SAMPLE_RATE must be Q3_SOUND_RATE"
#endif

#define RING_FRAMES 8192  // 372 ms; a power of two, as the mixer wants

static int16_t*     ring;
static volatile int position;  // in 16-bit samples
static volatile bool running;

static void fill(int16_t* out, int frames) {
    if (!running || !ring) {
        memset(out, 0, (size_t)frames * 4);
        return;
    }
    int at = position, left = frames * 2;
    while (left > 0) {
        int n = RING_FRAMES * 2 - at;
        if (n > left) n = left;
        memcpy(out, ring + at, (size_t)n * 2);
        out += n, left -= n, at = (at + n) & (RING_FRAMES * 2 - 1);
    }
    position = at;
}

qboolean SNDDMA_Init(void) {
    static bool started;
    if (!ring) ring = heap_caps_calloc(RING_FRAMES, 4, MALLOC_CAP_SPIRAM);
    if (!ring) return qfalse;
    memset(ring, 0, RING_FRAMES * 4);
    position              = 0;
    dma.channels          = 2;
    dma.samples           = RING_FRAMES * 2;
    dma.fullsamples       = RING_FRAMES;
    dma.submission_chunk  = 1;
    dma.samplebits        = 16;
    dma.isfloat           = qfalse;
    dma.speed             = Q3_SOUND_RATE;
    dma.buffer            = (byte*)ring;
    running               = true;
    if (!started) started = tpk_audio_start(fill) == ESP_OK;
    return started;
}
int  SNDDMA_GetDMAPos(void) { return position; }
void SNDDMA_Shutdown(void) { running = false; }
void SNDDMA_BeginPainting(void) {}
void SNDDMA_Submit(void) {}
void SNDDMA_Activate(void) {}

// No OpenAL: the engine then takes its own mixer.
qboolean S_AL_Init(soundInterface_t* si) {
    (void)si;
    return qfalse;
}
