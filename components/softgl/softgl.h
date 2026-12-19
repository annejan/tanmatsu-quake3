// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The part of OpenGL 1.1 (with two texture units) that Quake III's
// renderergl1 calls, for a machine without a GPU.
//
// A frame's triangles are collected first and drawn at the swap, in bands of
// SGL_BAND_ROWS rows. The colour and the depth of one band are in fast memory
// while it is drawn; there is no depth buffer for the whole picture. Two cores
// can draw bands of the same picture at the same time, and the engine can
// collect the next picture meanwhile.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SGL_BAND_ROWS 16
#define SGL_MAX_W 400
#define SGL_MAX_H 240

typedef struct sgl_stats {
    uint32_t tris, verts, states;  // of the last finished frame
    uint32_t dropped;              // triangles without room, since the start
    uint32_t pixels;               // written
    uint32_t tex_bytes;            // in use
    uint32_t tex_failed;           // uploads without memory, since the start
    // Sums since the start, in microseconds: the engine's core drawing bands
    // and waiting for the other core at the end of a frame; core 1 drawing.
    uint32_t us_help, us_wait, us_raster;
    uint32_t frames;
} sgl_stats_t;
extern sgl_stats_t sgl_stats;

// Memory and the second core: the platform has these.
void* sgl_plat_alloc(size_t size);       // large, slow memory is fine
void* sgl_plat_alloc_fast(size_t size);  // internal RAM, for the bands
void  sgl_plat_free(void* p);
uint32_t sgl_plat_us(void);  // a clock
// The calling core goes on with other work: for the counters of the chip.
enum { SGL_WORK_ENGINE, SGL_WORK_DRAW, SGL_WORK_WAIT, SGL_WORKS };
void  sgl_plat_work(int work);
void  sgl_plat_log_work(uint32_t frames);  // a frame's share since the last call
bool  sgl_plat_low(int level);  // little memory left: leave out the largest level of a texture (1), or two (2)
void  sgl_plat_kick(void);               // a frame waits: some worker calls sgl_work()
void  sgl_plat_wait(void);               // until sgl_plat_done() was called for it
void  sgl_plat_done(void);               // the last band is finished

// Picture buffers, RGB565, pitch = width.
uint16_t* sgl_plat_picture(void);             // an empty one to draw the next frame in
void      sgl_plat_present(uint16_t* picture);  // called by the core that finishes the frame

bool  sgl_init(int width, int height);
void  sgl_shutdown(void);
void  sgl_swap(void);       // hand the collected frame over, start a new one
void  sgl_finish(void);     // wait until the handed-over frame is drawn
void  sgl_work(int worker);  // draws bands of the frame in hand until none are left; worker 0 or 1
void* sgl_proc(const char* name);  // "glBindTexture" and so on; NULL when there is none
