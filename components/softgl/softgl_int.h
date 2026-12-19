// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdatomic.h>
#include "softgl.h"

#define MAX_LEVELS 10
#define MAX_BANDS  ((SGL_MAX_H + SGL_BAND_ROWS - 1) / SGL_BAND_ROWS)

enum { FMT_NONE, FMT_565, FMT_4444 };

typedef struct {
    uint8_t  fmt, lw, lh, levels;  // log2 of the size of level 0
    bool     clamp, mipped, linear;
    uint8_t  skip;  // the largest levels left out, for want of memory
    uint32_t bytes;
    uint16_t* data;
    uint32_t  offset[MAX_LEVELS];  // in texels
} tex_t;

typedef struct { float x, y, iw; } pos_t;
typedef struct { float s, t; uint32_t rgba; } attr_t;
typedef struct { float s, t; } attr1_t;
// near: how near its nearest corner is, for an opaque triangle, 1 to
// SGL_NEAR; 0: draw it in its turn. In a run of both kinds the opaque ones go
// first, nearest first, so that the depth test saves pixels.
#define SGL_NEAR 63
typedef struct { uint16_t v[3], state; uint8_t band0, band1, near, barrier; } tri_t;

// q the triangle's colour, d the picture's: BL_TWICE 2qd, BL_GLOSS d(q + qa), BL_UNDER q(1 - qa) + d qa
enum { BL_OPAQUE, BL_ALPHA, BL_ADD, BL_FILTER, BL_DARK, BL_LIGHT, BL_TWICE, BL_GLOSS, BL_UNDER, BL_GENERIC };
enum { AT_NONE, AT_GT0, AT_LT80, AT_GE80 };
enum { ENV_OFF, ENV_LIGHTMAP, ENV_MODULATE, ENV_ADD, ENV_REPLACE, ENV_DECAL };
enum { CMD_TRIS, CMD_CLEAR };

typedef struct {
    uint8_t  cmd, blend, atest, env1;
    uint8_t  kind;      // which loops draw it: sgl_kind_of()
    uint8_t  src, dst;  // blend factors, for BL_GENERIC
    bool     ztest, zequal, zwrite;
    bool     opaque;  // hides what is behind it: may be drawn out of turn
    bool     clear_colour, clear_depth;
    uint16_t clear_value;
    int16_t  sx0, sy0, sx1, sy1;  // scissor, y down, x1 and y1 not included
    float    zscale;              // depth = zscale / w; 0: the far end
    const tex_t *tex0, *tex1;
    tex_t    t0, t1;  // copies: the engine may change a texture's parameters later
    uint32_t pos, attr, attr1;    // where the batch's vertices begin
} state_t;

#define MAX_TRIS 12000
#define MAX_POS 18000
#define MAX_ATTR 18000
#define MAX_ATTR1 10000
#define MAX_STATES 900
#define MAX_REFS 24000

typedef struct {
    tri_t*   tris;
    pos_t*   pos;
    attr_t*  attr;
    attr1_t* attr1;
    state_t* states;
    uint16_t* refs;  // triangle numbers, band after band
    uint16_t* next;  // for the order of the opaque triangles
    uint32_t ntris, npos, nattr, nattr1, nstates, nrefs;
    uint32_t count[MAX_BANDS], first[MAX_BANDS + 1];
    bool     load;  // the bands begin with what the picture has, not black
    uint16_t* picture;
} frame_t;

typedef struct {
    uint16_t* colour;  // SGL_BAND_ROWS rows of the picture's width
    uint16_t* depth;
} band_t;

extern int sgl_w, sgl_h;

void sgl_bin(frame_t* f);
int  sgl_kind_of(const state_t* s);
uint32_t sgl_draw_band(const frame_t* f, int band, const band_t* b);  // returns pixels written
