// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The GL calls: state, textures, transform and clipping. See softgl.h.
//
// Not here, because the port never turns them on: stencil (cg_shadows 2),
// lines and wire frames (r_showtris), reading depth back (r_flares).

#include <GL/gl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "softgl_int.h"

#ifndef GL_TEXTURE0_ARB
#define GL_TEXTURE0_ARB 0x84C0
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_MAX_TEXTURE_UNITS_ARB
#define GL_MAX_TEXTURE_UNITS_ARB 0x84E2
#endif

#define MAX_TEX   2048
#define MAX_BATCH 2048  // vertices of one locked array; the engine has 1000

sgl_stats_t sgl_stats;
int sgl_w, sgl_h;

static frame_t  frames[2];
static frame_t* cur;       // being collected
static frame_t* drawing;   // handed over
static bool     in_flight;
static band_t   bands[2];
static atomic_int  next_band, bands_left;
static atomic_uint pixel_count;

static tex_t* textures[MAX_TEX];
static tex_t  white;  // for names that were never uploaded

typedef struct { float m[16]; } mat_t;
static struct {
    mat_t  mv[8], pr[4], mvp;
    int    mvi, pri;
    bool   mvp_dirty, on_projection;
    int    unit, client_unit;
    GLuint bound[2];
    bool   tex_on[2], tc_on[2], colour_on;
    GLenum env[2];
    GLenum blend_src, blend_dst, depth_func, alpha_func, cull_face;
    float  alpha_ref;
    bool   blend, depth_test, depth_mask, alpha_test, cull, scissor_test, clip_plane, poly_offset;
    bool   colour_mask;
    float  offset_factor, offset_units;
    float  range0, range1;
    int    vp[4], sc[4];
    float  clip[4];  // in eye space
    uint32_t colour;
    float  clear[4];
    const uint8_t *vptr, *cptr, *tptr[2];
    int    vstride, cstride, tstride[2];
} gl;

// The locked arrays, transformed once for all their passes.
static struct {
    bool  locked, done;
    int   count;
    uint32_t pos;
    bool  any_out;
} lock;
typedef struct { float x, y, z, w, p; } clip_t;  // p: distance to the clip plane
static clip_t  clipv[MAX_BATCH];
static uint8_t out[MAX_BATCH];
enum { OUT_L = 1, OUT_R = 2, OUT_B = 4, OUT_T = 8, OUT_N = 16, OUT_P = 32, OUT_F = 64 };

// --- matrices ---------------------------------------------------------------

static mat_t* top(void) { return gl.on_projection ? &gl.pr[gl.pri] : &gl.mv[gl.mvi]; }

static void mul(mat_t* o, const mat_t* a, const mat_t* b) {
    mat_t r;
    for (int c = 0; c < 4; c++) {
        for (int i = 0; i < 4; i++) {
            r.m[c * 4 + i] = a->m[i] * b->m[c * 4] + a->m[4 + i] * b->m[c * 4 + 1] + a->m[8 + i] * b->m[c * 4 + 2] +
                             a->m[12 + i] * b->m[c * 4 + 3];
        }
    }
    *o = r;
}
static void changed(void) { gl.mvp_dirty = true, lock.done = false; }

static void g_MatrixMode(GLenum m) { gl.on_projection = m == GL_PROJECTION; }
static void g_LoadMatrixf(const GLfloat* m) { memcpy(top()->m, m, sizeof(mat_t)), changed(); }
static void g_LoadIdentity(void) {
    static const mat_t id = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
    *top() = id, changed();
}
static void g_PushMatrix(void) {
    if (gl.on_projection) {
        if (gl.pri < 3) gl.pr[gl.pri + 1] = gl.pr[gl.pri], gl.pri++;
    } else if (gl.mvi < 7) {
        gl.mv[gl.mvi + 1] = gl.mv[gl.mvi], gl.mvi++;
    }
}
static void g_PopMatrix(void) {
    if (gl.on_projection) {
        if (gl.pri) gl.pri--;
    } else if (gl.mvi) {
        gl.mvi--;
    }
    changed();
}
static void g_Translatef(GLfloat x, GLfloat y, GLfloat z) {
    mat_t t = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1}};
    mul(top(), top(), &t), changed();
}
static void g_Ortho(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f) {
    const float rl = 1.f / (float)(r - l), tb = 1.f / (float)(t - b), fn = 1.f / (float)(f - n);
    mat_t o = {{2 * rl, 0, 0, 0, 0, 2 * tb, 0, 0, 0, 0, -2 * fn, 0, -(float)(r + l) * rl, -(float)(t + b) * tb,
                -(float)(f + n) * fn, 1}};
    mul(top(), top(), &o), changed();
}

// --- state ------------------------------------------------------------------

static void enable(GLenum cap, bool on) {
    switch (cap) {
        case GL_BLEND: gl.blend = on; break;
        case GL_DEPTH_TEST: gl.depth_test = on; break;
        case GL_ALPHA_TEST: gl.alpha_test = on; break;
        case GL_CULL_FACE: gl.cull = on; break;
        case GL_SCISSOR_TEST: gl.scissor_test = on; break;
        case GL_TEXTURE_2D: gl.tex_on[gl.unit] = on; break;
        case GL_CLIP_PLANE0: gl.clip_plane = on, lock.done = false; break;
        case GL_POLYGON_OFFSET_FILL: gl.poly_offset = on; break;
        default: break;
    }
}
static void g_Enable(GLenum cap) { enable(cap, true); }
static void g_Disable(GLenum cap) { enable(cap, false); }
static void g_BlendFunc(GLenum s, GLenum d) { gl.blend_src = s, gl.blend_dst = d; }
static void g_DepthFunc(GLenum f) { gl.depth_func = f; }
static void g_DepthMask(GLboolean on) { gl.depth_mask = on; }
static void g_DepthRange(GLclampd a, GLclampd b) { gl.range0 = (float)a, gl.range1 = (float)b; }
static void g_AlphaFunc(GLenum f, GLclampf r) { gl.alpha_func = f, gl.alpha_ref = r; }
static void g_CullFace(GLenum f) { gl.cull_face = f; }
static void g_PolygonOffset(GLfloat f, GLfloat u) { gl.offset_factor = f, gl.offset_units = u; }
static void g_ColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { (void)a, gl.colour_mask = r || g || b; }
static void g_Viewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    gl.vp[0] = x, gl.vp[1] = y, gl.vp[2] = w, gl.vp[3] = h, lock.done = false;
}
static void g_Scissor(GLint x, GLint y, GLsizei w, GLsizei h) { gl.sc[0] = x, gl.sc[1] = y, gl.sc[2] = w, gl.sc[3] = h; }
static void g_ClearColor(GLclampf r, GLclampf g, GLclampf b, GLclampf a) {
    gl.clear[0] = r, gl.clear[1] = g, gl.clear[2] = b, gl.clear[3] = a;
}
static void g_ClipPlane(GLenum p, const GLdouble* eq) {
    // Given in the space of the current model-view matrix, which is a rotation
    // with a move (the engine's s_flipMatrix): to eye space with its inverse
    // transposed.
    (void)p;
    const float* m = gl.mv[gl.mvi].m;
    const float  e[4] = {(float)eq[0], (float)eq[1], (float)eq[2], (float)eq[3]};
    for (int i = 0; i < 3; i++) gl.clip[i] = m[i] * e[0] + m[4 + i] * e[1] + m[8 + i] * e[2];
    gl.clip[3] = e[3] - (gl.clip[0] * m[12] + gl.clip[1] * m[13] + gl.clip[2] * m[14]);
    lock.done = false;
}
static void g_ActiveTexture(GLenum t) { gl.unit = t == GL_TEXTURE0_ARB + 1; }
static void g_ClientActiveTexture(GLenum t) { gl.client_unit = t == GL_TEXTURE0_ARB + 1; }
static void g_TexEnvf(GLenum t, GLenum n, GLfloat v) {
    (void)t;
    if (n == GL_TEXTURE_ENV_MODE) gl.env[gl.unit] = (GLenum)v;
}
static void client(GLenum a, bool on) {
    if (a == GL_COLOR_ARRAY) gl.colour_on = on;
    if (a == GL_TEXTURE_COORD_ARRAY) gl.tc_on[gl.client_unit] = on;
}
static void g_EnableClientState(GLenum a) { client(a, true); }
static void g_DisableClientState(GLenum a) { client(a, false); }
static void g_VertexPointer(GLint n, GLenum t, GLsizei s, const GLvoid* p) {
    (void)n, (void)t;
    gl.vptr = p, gl.vstride = s ? s : 12, lock.done = false;
}
static void g_ColorPointer(GLint n, GLenum t, GLsizei s, const GLvoid* p) {
    (void)n, (void)t;
    gl.cptr = p, gl.cstride = s ? s : 4;
}
static void g_TexCoordPointer(GLint n, GLenum t, GLsizei s, const GLvoid* p) {
    (void)n, (void)t;
    gl.tptr[gl.client_unit] = p, gl.tstride[gl.client_unit] = s ? s : 8;
}
static uint32_t colour4(float r, float g, float b, float a) {
    const float v[4] = {r, g, b, a};
    uint32_t o = 0;
    for (int i = 0; i < 4; i++) {
        const float x = v[i] <= 0.f ? 0.f : v[i] >= 1.f ? 255.f : v[i] * 255.f + .5f;
        o |= (uint32_t)x << (i * 8);
    }
    return o;
}
static void g_Color4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { gl.colour = colour4(r, g, b, a); }
static void g_Color3f(GLfloat r, GLfloat g, GLfloat b) { gl.colour = colour4(r, g, b, 1.f); }
static void g_Color4ubv(const GLubyte* c) { memcpy(&gl.colour, c, 4); }

// --- textures ---------------------------------------------------------------

static void g_GenTextures(GLsizei n, GLuint* names) {
    static GLuint at = 1;
    for (int i = 0; i < n; i++) {
        names[i] = 0;
        for (int tries = 0; tries < MAX_TEX; tries++) {
            if (at >= MAX_TEX) at = 1;
            if (!textures[at]) {
                textures[at] = calloc(1, sizeof(tex_t));
                names[i] = at++;
                break;
            }
            at++;
        }
    }
}
static void free_data(tex_t* t) {
    if (t->data) {
        sgl_stats.tex_bytes -= t->bytes;
        sgl_plat_free(t->data);
        t->data = NULL;
    }
}
static void g_DeleteTextures(GLsizei n, const GLuint* names) {
    sgl_finish();
    for (int i = 0; i < n; i++) {
        if (names[i] && names[i] < MAX_TEX && textures[names[i]]) {
            free_data(textures[names[i]]);
            free(textures[names[i]]);
            textures[names[i]] = NULL;
        }
    }
}
static void g_BindTexture(GLenum target, GLuint name) { (void)target, gl.bound[gl.unit] = name; }
static tex_t* bound(int unit) {
    const GLuint n = gl.bound[unit];
    return n < MAX_TEX ? textures[n] : NULL;
}
static int log2i(int v) {
    int l = 0;
    while (1 << (l + 1) <= v) l++;
    return l;
}
static void store(tex_t* t, int level, int x0, int y0, int w, int h, const uint8_t* src) {
    const int lw = t->lw > level ? t->lw - level : 0;
    for (int y = 0; y < h; y++) {
        uint16_t* d = t->data + t->offset[level] + ((uint32_t)(y0 + y) << lw) + x0;
        for (int x = 0; x < w; x++, src += 4) {
            // Rounded down: light stays below 1, and white is white.
            d[x] = t->fmt == FMT_565 ? (src[0] >> 3) << 11 | (src[1] >> 2) << 5 | src[2] >> 3
                                     : (src[0] >> 4) << 12 | (src[1] >> 4) << 8 | (src[2] >> 4) << 4 | src[3] >> 4;
        }
    }
}
static bool has_alpha(GLint f) {
    switch (f) {
        case 4: case GL_RGBA: case GL_RGBA4: case GL_RGBA8: case GL_RGB5_A1: case GL_LUMINANCE_ALPHA:
        case GL_LUMINANCE8_ALPHA8: case GL_LUMINANCE16_ALPHA16:
            return true;
        default:
            return false;
    }
}
static void g_TexImage2D(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border, GLenum format,
                         GLenum type, const GLvoid* px) {
    (void)target, (void)border, (void)type;
    tex_t* t = bound(gl.unit);
    if (!t || level >= MAX_LEVELS || format != GL_RGBA) {
        return;
    }
    if (level == 0) {
        t->skip = 0;
    } else if (t->data && t->levels == 1 && t->skip + 1 == level && level <= 2 && t->lw > 4 && t->lh > 4 &&
               sgl_plat_low(level)) {
        // Little memory left: this level becomes the largest, half the size.
        sgl_finish();
        free_data(t);
        t->skip = level;
    }
    level -= t->skip;
    if (level == 0) {
        const int fmt = has_alpha(internal) ? FMT_4444 : FMT_565, lw = log2i(w), lh = log2i(h);
        sgl_finish();
        if (t->fmt != fmt || t->lw != lw || t->lh != lh || !t->data) {
            free_data(t);
            t->fmt = fmt, t->lw = lw, t->lh = lh;
        }
        t->levels = 1;
        if (!t->data) {
            // Room for the smaller levels is taken with the first of them.
            t->bytes = (uint32_t)w * h * 2, t->offset[0] = 0;
            t->data  = sgl_plat_alloc(t->bytes);
            if (!t->data) {
                sgl_stats.tex_failed++;
                return;
            }
            sgl_stats.tex_bytes += t->bytes;
        }
    } else if (!t->data) {
        return;
    } else if (level == 1) {
        uint32_t texels = 0;
        for (int l = 0; l < MAX_LEVELS; l++) {
            t->offset[l] = texels;
            texels += (1u << (t->lw > l ? t->lw - l : 0)) << (t->lh > l ? t->lh - l : 0);
            if (l >= t->lw && l >= t->lh) break;
        }
        if (t->bytes != texels * 2) {
            uint16_t* bigger = sgl_plat_alloc(texels * 2);
            if (!bigger) {
                sgl_stats.tex_failed++;
                return;
            }
            sgl_finish();
            memcpy(bigger, t->data, t->bytes);
            free_data(t);
            t->data = bigger, t->bytes = texels * 2;
            sgl_stats.tex_bytes += t->bytes;
        }
    } else if (t->bytes <= t->offset[level] * 2) {
        return;
    }
    if (px) store(t, level, 0, 0, w, h, px);
    t->levels = level + 1;
}
static void g_TexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format,
                            GLenum type, const GLvoid* px) {
    (void)target, (void)type;
    tex_t* t = bound(gl.unit);
    if (t && t->skip == 0 && t->data && level < t->levels && format == GL_RGBA) {
        sgl_finish();
        store(t, level, x, y, w, h, px);
    }
}
static void g_TexParameterf(GLenum target, GLenum name, GLfloat v) {
    (void)target;
    tex_t* t = bound(gl.unit);
    const GLenum e = (GLenum)v;
    if (!t) return;
    if (name == GL_TEXTURE_WRAP_S) t->clamp = e == GL_CLAMP || e == GL_CLAMP_TO_EDGE;
    if (name == GL_TEXTURE_MAG_FILTER) t->linear = e == GL_LINEAR;
    if (name == GL_TEXTURE_MIN_FILTER) t->mipped = e != GL_LINEAR && e != GL_NEAREST;
}
static void g_TexParameteri(GLenum target, GLenum name, GLint v) { g_TexParameterf(target, name, (GLfloat)v); }

// --- triangles --------------------------------------------------------------

static int factor(GLenum f) {
    switch (f) {
        case GL_ZERO: return 0;
        case GL_ONE: return 1;
        case GL_SRC_COLOR: return 2;
        case GL_ONE_MINUS_SRC_COLOR: return 3;
        case GL_DST_COLOR: return 4;
        case GL_ONE_MINUS_DST_COLOR: return 5;
        case GL_SRC_ALPHA: return 6;
        case GL_ONE_MINUS_SRC_ALPHA: return 7;
        case GL_DST_ALPHA: return 8;
        case GL_ONE_MINUS_DST_ALPHA: return 9;
        default: return 10;
    }
}

static void scissor_of(state_t* s) {
    int x0 = 0, y0 = 0, x1 = sgl_w, y1 = sgl_h;
    if (gl.scissor_test) {
        x0 = gl.sc[0], x1 = x0 + gl.sc[2], y1 = sgl_h - gl.sc[1], y0 = y1 - gl.sc[3];
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > sgl_w) x1 = sgl_w;
        if (y1 > sgl_h) y1 = sgl_h;
    }
    s->sx0 = x0, s->sy0 = y0, s->sx1 = x1, s->sy1 = y1;
}

// False: nothing would show.
static bool state_of(state_t* s, bool tc0, bool tc1) {
    memset(s, 0, sizeof *s);
    s->cmd = CMD_TRIS;
    scissor_of(s);
    if (s->sx0 >= s->sx1 || s->sy0 >= s->sy1 || !gl.colour_mask) {
        return false;
    }
    s->blend = BL_OPAQUE;
    if (gl.blend) {
        const GLenum a = gl.blend_src, b = gl.blend_dst;
        s->src = factor(a), s->dst = factor(b);
        s->blend = BL_GENERIC;
        if (a == GL_ONE && b == GL_ZERO) s->blend = BL_OPAQUE;
        if (a == GL_ONE && b == GL_ONE) s->blend = BL_ADD;
        if (a == GL_SRC_ALPHA && b == GL_ONE_MINUS_SRC_ALPHA) s->blend = BL_ALPHA;
        if ((a == GL_DST_COLOR && b == GL_ZERO) || (a == GL_ZERO && b == GL_SRC_COLOR)) s->blend = BL_FILTER;
        if (a == GL_ZERO && b == GL_ONE_MINUS_SRC_COLOR) s->blend = BL_DARK;
        if (a == GL_DST_COLOR && b == GL_ONE_MINUS_DST_ALPHA) s->blend = BL_FILTER;  // the picture's alpha is 1
        if (a == GL_DST_COLOR && b == GL_ONE) s->blend = BL_LIGHT;
        if (a == GL_DST_COLOR && b == GL_SRC_COLOR) s->blend = BL_TWICE;
        if (a == GL_DST_COLOR && b == GL_SRC_ALPHA) s->blend = BL_GLOSS;
        if (a == GL_ONE_MINUS_SRC_ALPHA && b == GL_SRC_ALPHA) s->blend = BL_UNDER;
        if (a == GL_ZERO && b == GL_ONE) return false;
    }
    s->atest = !gl.alpha_test ? AT_NONE : gl.alpha_func == GL_GREATER ? AT_GT0 : gl.alpha_func == GL_LESS ? AT_LT80 : AT_GE80;
    s->ztest  = gl.depth_test;
    s->zequal = gl.depth_func == GL_EQUAL;
    s->zwrite = gl.depth_test && gl.depth_mask;
    // The engine uses three ranges: all, the near part (the gun in the hand)
    // and the far end (the sky). In 1/w: all, 16 times nearer, and 0.
    s->zscale = gl.range0 >= 1.f ? 0.f : gl.range1 <= .5f ? 16.f : 1.f;
    if (gl.pr[gl.pri].m[15] != 0.f) {
        s->zscale = 1024.f;  // an orthographic projection: the 2D pictures, nearer than all
    }
    if (gl.poly_offset) {
        s->zscale *= 1.f + 1.f / 512;
    }
    if (tc0 && gl.tex_on[0]) {
        const tex_t* t = bound(0);
        s->tex0 = t && t->data ? t : &white;
        s->t0   = *s->tex0;
        if (s->blend == BL_OPAQUE && s->t0.fmt == FMT_565) s->atest = AT_NONE;
    }
    if (tc1 && gl.tex_on[1]) {
        const tex_t* t = bound(1);
        s->tex1 = t && t->data ? t : &white;
        s->t1   = *s->tex1;
        switch (gl.env[1]) {
            case GL_REPLACE: s->env1 = ENV_REPLACE; break;
            case GL_ADD: s->env1 = ENV_ADD; break;
            case GL_DECAL: s->env1 = ENV_DECAL; break;
            // Light maps are the only clamped pictures without smaller levels
            // that the engine puts on the second unit.
            default: s->env1 = !s->t1.mipped && s->t1.clamp && s->t1.fmt == FMT_565 ? ENV_LIGHTMAP : ENV_MODULATE;
        }
    }
    s->opaque = s->blend == BL_OPAQUE && s->atest == AT_NONE && s->ztest && s->zwrite && !s->zequal;
    return true;
}

static bool add_state(const state_t* s) {
    if (cur->nstates >= MAX_STATES) {
        return false;
    }
    cur->states[cur->nstates] = *s;
    cur->states[cur->nstates++].kind = sgl_kind_of(s);
    return true;
}

static inline float max3(float a, float b, float c) { return a > b ? (a > c ? a : c) : b > c ? b : c; }
// Two steps in each doubling of 1/w, from 1 in 2^30 to 4.
static inline uint8_t near_of(float iw) {
    union { float f; uint32_t u; } v = {iw};
    const int n = (int)(v.u >> 22) - ((127 - 30) << 1);
    return (uint8_t)(n < 1 ? 1 : n > SGL_NEAR ? SGL_NEAR : n);
}

static void add_tri(const state_t* s, int state, unsigned a, unsigned b, unsigned c) {
    const pos_t* p = &cur->pos[s->pos];
    const float  ya = p[a].y, yb = p[b].y, yc = p[c].y;
    float lo = ya < yb ? ya : yb, hi = ya < yb ? yb : ya;
    if (yc < lo) lo = yc;
    if (yc > hi) hi = yc;
    if (hi <= s->sy0 || lo >= s->sy1) return;
    const float xa = p[a].x, xb = p[b].x, xc = p[c].x;
    if ((xa < s->sx0 && xb < s->sx0 && xc < s->sx0) || (xa > s->sx1 && xb > s->sx1 && xc > s->sx1)) return;
    int y0 = lo <= s->sy0 ? s->sy0 : (int)(lo + .5f), y1 = hi >= s->sy1 ? s->sy1 : (int)(hi + .5f);
    if (y0 >= y1) return;  // between two rows' centres
    const int b0 = y0 / SGL_BAND_ROWS, b1 = (y1 - 1) / SGL_BAND_ROWS;
    if (cur->ntris >= MAX_TRIS || cur->nrefs + (b1 - b0 + 1) > MAX_REFS) {
        sgl_stats.dropped++;
        return;
    }
    cur->nrefs += b1 - b0 + 1;
    tri_t* t = &cur->tris[cur->ntris++];
    *t = (tri_t){{(uint16_t)a, (uint16_t)b, (uint16_t)c}, (uint16_t)state, (uint8_t)b0, (uint8_t)b1, 0, 0};
    if (s->opaque) t->near = near_of(s->zscale * max3(p[a].iw, p[b].iw, p[c].iw));
    t->barrier = !s->ztest;
    for (int i = b0; i <= b1; i++) cur->count[i]++;
}

static void project(pos_t* o, const clip_t* c) {
    const float iw = 1.f / c->w;
    o->x = (c->x * iw * .5f + .5f) * gl.vp[2] + gl.vp[0];
    o->y = sgl_h - ((c->y * iw * .5f + .5f) * gl.vp[3] + gl.vp[1]);
    o->iw = iw;
}

static bool transform(int n) {
    if (gl.mvp_dirty) {
        mul(&gl.mvp, &gl.pr[gl.pri], &gl.mv[gl.mvi]);
        gl.mvp_dirty = false;
    }
    if (n > MAX_BATCH || cur->npos + n > MAX_POS) {
        return false;
    }
    float m[16];
    memcpy(m, gl.mvp.m, sizeof m);
    float pl[4] = {0};
    if (gl.clip_plane) {  // from eye space to the arrays' space
        const float* v = gl.mv[gl.mvi].m;
        for (int i = 0; i < 4; i++) {
            pl[i] = v[i * 4] * gl.clip[0] + v[i * 4 + 1] * gl.clip[1] + v[i * 4 + 2] * gl.clip[2] + v[i * 4 + 3] * gl.clip[3];
        }
    }
    const float sx = gl.vp[2] * .5f, sy = gl.vp[3] * -.5f;
    const float ox = gl.vp[0] + sx, oy = sgl_h - gl.vp[1] + sy;
    const bool plane = gl.clip_plane;
    uint8_t any = 0;
    const uint8_t* src = gl.vptr;
    pos_t* o = &cur->pos[cur->npos];
    for (int i = 0; i < n; i++, src += gl.vstride, o++) {
        const float* v = (const float*)src;
        const float  x = v[0], y = v[1], z = v[2];
        clip_t* c = &clipv[i];
        const float cx = m[0] * x + m[4] * y + m[8] * z + m[12];
        const float cy = m[1] * x + m[5] * y + m[9] * z + m[13];
        const float cz = m[2] * x + m[6] * y + m[10] * z + m[14];
        const float cw = m[3] * x + m[7] * y + m[11] * z + m[15];
        c->x = cx, c->y = cy, c->z = cz, c->w = cw;
        uint8_t k = 0;
        if (cx < -cw) k = OUT_L;
        if (cx > cw) k |= OUT_R;
        if (cy < -cw) k |= OUT_B;
        if (cy > cw) k |= OUT_T;
        if (cz < -cw || cw < .001f) k |= OUT_N;
        if (plane) {
            c->p = pl[0] * x + pl[1] * y + pl[2] * z + pl[3];
            if (c->p < 0.f) k |= OUT_P;
        }
        out[i] = k, any |= k;
        if (!(k & OUT_N)) {
            const float iw = 1.f / cw;
            o->x = cx * iw * sx + ox, o->y = cy * iw * sy + oy, o->iw = iw;
        }
    }
    lock.pos = cur->npos, lock.count = n, lock.done = true, lock.any_out = any & (OUT_N | OUT_P);
    cur->npos += n;
    return true;
}

typedef struct { clip_t c; float s, t, s1, t1; float col[4]; } cv_t;

static cv_t lerp(const cv_t* a, const cv_t* b, float k) {
    cv_t o;
    const float *x = (const float*)a, *y = (const float*)b;
    float* z = (float*)&o;
    for (size_t i = 0; i < sizeof(cv_t) / sizeof(float); i++) z[i] = x[i] + (y[i] - x[i]) * k;
    return o;
}
static int clip_one(const cv_t* in, int n, cv_t* o, bool plane) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        const cv_t *a = &in[i], *b = &in[(i + 1) % n];
        const float da = plane ? a->c.p : a->c.z + a->c.w, db = plane ? b->c.p : b->c.z + b->c.w;
        if (da >= 0.f) o[m++] = *a;
        // Always from the inside out, so that two triangles with this edge
        // get the same corner.
        if (da >= 0.f && db < 0.f) o[m++] = lerp(a, b, da / (da - db));
        if (da < 0.f && db >= 0.f) o[m++] = lerp(b, a, db / (db - da));
    }
    return m;
}

static inline bool culled(float area) {
    // y points down here: a counter-clockwise (front) triangle has area < 0.
    return gl.cull && (gl.cull_face == GL_FRONT ? area <= 0.f : area >= 0.f);
}

static void clip_tri(state_t* s, const unsigned v[3], const float* tc0, int st0, const float* tc1, int st1, const uint8_t* col, int cst) {
    cv_t a[6], b[6];
    for (int i = 0; i < 3; i++) {
        a[i].c = clipv[v[i]];
        const float* t = tc0 ? (const float*)((const uint8_t*)tc0 + v[i] * st0) : NULL;
        a[i].s = t ? t[0] : 0.f, a[i].t = t ? t[1] : 0.f;
        t = tc1 ? (const float*)((const uint8_t*)tc1 + v[i] * st1) : NULL;
        a[i].s1 = t ? t[0] : 0.f, a[i].t1 = t ? t[1] : 0.f;
        const uint8_t* c = col ? col + v[i] * cst : (const uint8_t*)&gl.colour;
        for (int k = 0; k < 4; k++) a[i].col[k] = c[k];
    }
    int n = clip_one(a, 3, b, false);
    const cv_t* r = b;
    if (gl.clip_plane && n) n = clip_one(b, n, a, true), r = a;
    if (n < 3 || cur->npos + n > MAX_POS || cur->nattr + n > MAX_ATTR || cur->nattr1 + n > MAX_ATTR1) return;
    state_t c = *s;
    c.pos = cur->npos, c.attr = cur->nattr, c.attr1 = cur->nattr1;
    for (int i = 0; i < n; i++) {
        clip_t q = r[i].c;
        if (q.w < .001f) q.w = .001f;
        project(&cur->pos[cur->npos + i], &q);
        uint32_t rgba = 0;
        for (int k = 0; k < 4; k++) rgba |= (uint32_t)(r[i].col[k] + .5f) << (k * 8);
        cur->attr[cur->nattr + i]   = (attr_t){r[i].s, r[i].t, rgba};
        cur->attr1[cur->nattr1 + i] = (attr1_t){r[i].s1, r[i].t1};
    }
    const pos_t* p = &cur->pos[cur->npos];
    float area = 0.f;
    for (int i = 1; i + 1 < n; i++) {
        area += (p[i].x - p[0].x) * (p[i + 1].y - p[0].y) - (p[i + 1].x - p[0].x) * (p[i].y - p[0].y);
    }
    if (culled(area) || !add_state(&c)) return;
    cur->npos += n, cur->nattr += n, cur->nattr1 += n;
    for (int i = 1; i + 1 < n; i++) add_tri(&c, cur->nstates - 1, 0, i, i + 1);
}

static void draw(int count, GLenum type, const void* indices, int verts, bool colour_array, const uint8_t* tptr0, int tst0,
                 const uint8_t* tptr1, int tst1, const uint8_t* cptr, int cst) {
    state_t s;
    if (!cur || !state_of(&s, tptr0 != NULL, tptr1 != NULL)) {
        return;
    }
    if (!lock.done && !transform(verts)) {
        sgl_stats.dropped += count / 3;
        return;
    }
    const bool one = s.env1 != ENV_OFF;
    if (cur->nattr + verts > MAX_ATTR || (one && cur->nattr1 + verts > MAX_ATTR1) || !s.sx1) {
        sgl_stats.dropped += count / 3;
        return;
    }
    s.pos = lock.pos, s.attr = cur->nattr, s.attr1 = cur->nattr1;
    if (!add_state(&s)) {
        sgl_stats.dropped += count / 3;
        return;
    }
    const int si = cur->nstates - 1;
    attr_t* at = &cur->attr[cur->nattr];
    const uint8_t *c = cptr, *t = tptr0;
    for (int i = 0; i < verts; i++) {
        if (t) at[i].s = ((const float*)t)[0], at[i].t = ((const float*)t)[1], t += tst0;
        else at[i].s = at[i].t = 0.f;
        if (colour_array) at[i].rgba = *(const uint32_t*)c, c += cst;
        else at[i].rgba = gl.colour;
    }
    cur->nattr += verts;
    if (one) {
        attr1_t* a1 = &cur->attr1[cur->nattr1];
        t = tptr1;
        for (int i = 0; i < verts; i++, t += tst1) a1[i].s = ((const float*)t)[0], a1[i].t = ((const float*)t)[1];
        cur->nattr1 += verts;
    }
    const pos_t* p = &cur->pos[lock.pos];
    const uint32_t* i32 = indices;
    const uint16_t* i16 = indices;
    const uint32_t before = cur->ntris;
    for (int i = 0; i + 2 < count; i += 3) {
        unsigned v[3];
        for (int k = 0; k < 3; k++) v[k] = type == GL_UNSIGNED_INT ? i32[i + k] : i16[i + k];
        const uint8_t o0 = out[v[0]], o1 = out[v[1]], o2 = out[v[2]];
        if (o0 & o1 & o2) continue;
        if ((o0 | o1 | o2) & (OUT_N | OUT_P)) {
            clip_tri(&s, v, (const float*)tptr0, tst0, (const float*)tptr1, tst1, colour_array ? cptr : NULL, cst);
            p = &cur->pos[lock.pos];
            continue;
        }
        const pos_t *a = &p[v[0]], *b = &p[v[1]], *d = &p[v[2]];
        if (culled((b->x - a->x) * (d->y - a->y) - (d->x - a->x) * (b->y - a->y))) continue;
        add_tri(&s, si, v[0], v[1], v[2]);
    }
    if (cur->ntris == before && cur->nstates - 1 == (uint32_t)si) {
        cur->nstates--, cur->nattr -= verts;  // nothing of it shows
        if (one) cur->nattr1 -= verts;
    }
}

static void g_DrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid* indices) {
    if (mode != GL_TRIANGLES) return;
    int verts = lock.count;
    if (!lock.locked) {
        verts = 0;
        for (int i = 0; i < count; i++) {
            const int v = type == GL_UNSIGNED_INT ? (int)((const uint32_t*)indices)[i] : ((const uint16_t*)indices)[i];
            if (v >= verts) verts = v + 1;
        }
        lock.done = false;
    }
    draw(count, type, indices, verts, gl.colour_on, gl.tc_on[0] ? gl.tptr[0] : NULL, gl.tstride[0],
         gl.tc_on[1] ? gl.tptr[1] : NULL, gl.tstride[1], gl.cptr, gl.cstride);
    if (!lock.locked) lock.done = false;
}
static void g_LockArrays(GLint first, GLsizei n) { lock.locked = true, lock.done = false, lock.count = first + n; }
static void g_UnlockArrays(void) { lock.locked = false, lock.done = false; }

// glBegin(): the sky box, full-screen pictures.
static struct {
    GLenum mode;
    int    n;
    float  s, t;
    struct { float x, y, z, s, t; uint32_t c; } v[512];
} im;
static void g_Begin(GLenum m) { im.mode = m, im.n = 0; }
static void g_TexCoord2f(GLfloat s, GLfloat t) { im.s = s, im.t = t; }
static void g_TexCoord2fv(const GLfloat* v) { im.s = v[0], im.t = v[1]; }
static void g_Vertex3f(GLfloat x, GLfloat y, GLfloat z) {
    if (im.n < 512) {
        im.v[im.n].x = x, im.v[im.n].y = y, im.v[im.n].z = z, im.v[im.n].s = im.s, im.v[im.n].t = im.t;
        im.v[im.n++].c = gl.colour;
    }
}
static void g_Vertex3fv(const GLfloat* v) { g_Vertex3f(v[0], v[1], v[2]); }
static void g_Vertex2f(GLfloat x, GLfloat y) { g_Vertex3f(x, y, 0.f); }
static void g_End(void) {
    static uint16_t idx[1536];
    int n = 0;
    if (im.mode == GL_QUADS) {
        for (int i = 0; i + 3 < im.n; i += 4) {
            const uint16_t q[6] = {i, i + 1, i + 2, i, i + 2, i + 3};
            memcpy(idx + n, q, sizeof q), n += 6;
        }
    } else if (im.mode == GL_TRIANGLE_STRIP) {
        for (int i = 0; i + 2 < im.n; i++) {
            idx[n++] = i + (i & 1), idx[n++] = i + !(i & 1), idx[n++] = i + 2;
        }
    } else if (im.mode == GL_TRIANGLES) {
        for (int i = 0; i + 2 < im.n; i += 3) idx[n++] = i, idx[n++] = i + 1, idx[n++] = i + 2;
    }
    if (!n) return;
    const uint8_t* vp = gl.vptr;
    const int vs = gl.vstride;
    const bool was = lock.locked;
    gl.vptr = (const uint8_t*)im.v, gl.vstride = sizeof im.v[0], lock.done = false;
    draw(n, GL_UNSIGNED_SHORT, idx, im.n, true, (const uint8_t*)&im.v[0].s, sizeof im.v[0], NULL, 0,
         (const uint8_t*)&im.v[0].c, sizeof im.v[0]);
    gl.vptr = vp, gl.vstride = vs, lock.locked = was, lock.done = false;
}

static void g_Clear(GLbitfield mask) {
    state_t s;
    memset(&s, 0, sizeof s);
    s.cmd = CMD_CLEAR;
    scissor_of(&s);
    s.clear_colour = (mask & GL_COLOR_BUFFER_BIT) && gl.colour_mask;
    s.clear_depth  = mask & GL_DEPTH_BUFFER_BIT;
    if (!cur || (!s.clear_colour && !s.clear_depth) || s.sx0 >= s.sx1 || s.sy0 >= s.sy1) return;
    const uint32_t c = colour4(gl.clear[0], gl.clear[1], gl.clear[2], 1.f);
    s.clear_value = (c & 0xf8) << 8 | (c >> 5 & 0x7e0) | (c >> 19 & 0x1f);
    const int b0 = s.sy0 / SGL_BAND_ROWS, b1 = (s.sy1 - 1) / SGL_BAND_ROWS;
    if (cur->nstates >= MAX_STATES || cur->ntris >= MAX_TRIS || cur->nrefs + (b1 - b0 + 1) > MAX_REFS) return;
    add_state(&s);
    cur->nrefs += b1 - b0 + 1;
    cur->tris[cur->ntris++] = (tri_t){{0, 0, 0}, (uint16_t)(cur->nstates - 1), (uint8_t)b0, (uint8_t)b1, 0, 1};
    for (int i = b0; i <= b1; i++) cur->count[i]++;
}

// --- frames -----------------------------------------------------------------

static void start_frame(frame_t* f) {
    f->ntris = f->npos = f->nattr = f->nattr1 = f->nstates = f->nrefs = 0;
    memset(f->count, 0, sizeof f->count);
    f->load = false;
    lock.done = false;
}

void sgl_work(int worker) {
    const int      n  = (sgl_h + SGL_BAND_ROWS - 1) / SGL_BAND_ROWS;
    uint32_t       t0 = sgl_plat_us();
    sgl_plat_work(SGL_WORK_DRAW);
    for (;;) {
        const int b = atomic_fetch_add(&next_band, 1);
        if (b >= n) break;
        atomic_fetch_add(&pixel_count, sgl_draw_band(drawing, b, &bands[worker]));
        if (worker == 1) {  // before the last band is reported
            const uint32_t t1 = sgl_plat_us();
            sgl_stats.us_raster += t1 - t0, t0 = t1;
        }
        if (worker == 1) sgl_plat_work(SGL_WORK_DRAW);  // adds up what it did
        if (atomic_fetch_sub(&bands_left, 1) == 1) sgl_plat_done();
    }
    sgl_plat_work(SGL_WORK_WAIT);
}

static void hand_over(frame_t* f) {
    sgl_bin(f);
    drawing = f;
    atomic_store(&pixel_count, 0);
    atomic_store(&bands_left, (sgl_h + SGL_BAND_ROWS - 1) / SGL_BAND_ROWS);
    in_flight = true;
    atomic_store(&next_band, 0);
    sgl_plat_kick();
}

void sgl_finish(void) {
    if (in_flight) {
        const uint32_t t0 = sgl_plat_us();
        sgl_work(0);  // this core helps
        const uint32_t t1 = sgl_plat_us();
        sgl_plat_wait();
        sgl_stats.us_help += t1 - t0, sgl_stats.us_wait += sgl_plat_us() - t1;
        sgl_stats.frames++;
        sgl_plat_work(SGL_WORK_ENGINE);
        in_flight = false;
        sgl_stats.tris = drawing->ntris, sgl_stats.verts = drawing->nattr, sgl_stats.states = drawing->nstates;
        sgl_stats.pixels = atomic_load(&pixel_count);
    }
}

void sgl_swap(void) {
    if (!cur) return;
    sgl_finish();
    if (drawing && drawing->picture) {
        sgl_plat_present(drawing->picture);
        drawing->picture = NULL;
    }
    if (!cur->picture) cur->picture = sgl_plat_picture();
    frame_t* f = cur;
    cur = f == &frames[0] ? &frames[1] : &frames[0];
    start_frame(cur);
    hand_over(f);
}

// Draws what is collected now and goes on with the same picture; the depth is lost.
static void partial(void) {
    sgl_finish();
    if (drawing && drawing != cur && drawing->picture) {
        sgl_plat_present(drawing->picture);
        drawing->picture = NULL;
    }
    if (!cur->picture) cur->picture = sgl_plat_picture();
    hand_over(cur);
    sgl_finish();
    start_frame(cur);
    cur->load = true;
}

static void g_ReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, GLvoid* px) {
    (void)type;
    if (!cur || format != GL_RGB) return;
    // The engine asks at the start of a frame, for the picture before it.
    const uint16_t* pic;
    if (cur->ntris == 0 && !cur->load && drawing && drawing->picture) {
        sgl_finish();
        pic = drawing->picture;
    } else {
        partial();
        pic = cur->picture;
    }
    const int pitch = (w * 3 + 3) & ~3;
    for (int r = 0; r < h; r++) {
        uint8_t* d = (uint8_t*)px + r * pitch;
        const int sy = sgl_h - 1 - (y + r);
        for (int i = 0; i < w; i++, d += 3) {
            const uint16_t c = sy >= 0 && sy < sgl_h && x + i < sgl_w ? pic[sy * sgl_w + x + i] : 0;
            d[0] = c >> 8 & 0xf8, d[1] = c >> 3 & 0xfc, d[2] = c << 3 & 0xf8;
        }
    }
}

static void g_GetIntegerv(GLenum n, GLint* v) {
    *v = n == GL_MAX_TEXTURE_SIZE ? 256 : n == GL_MAX_TEXTURE_UNITS_ARB ? 2 : n == GL_PACK_ALIGNMENT ? 4 : 0;
}
static void g_GetBooleanv(GLenum n, GLboolean* v) { (void)n, v[0] = v[1] = v[2] = v[3] = gl.colour_mask; }
static const GLubyte* g_GetString(GLenum n) {
    return (const GLubyte*)(n == GL_VENDOR ? "tanmatsu-quake3" : n == GL_RENDERER ? "softgl" : n == GL_VERSION ? "1.1" : "");
}
static GLenum g_GetError(void) { return GL_NO_ERROR; }
static void nothing(void) {}

// Calls with arguments that do nothing.
static void n_e(GLenum a) { (void)a; }
static void n_i(GLint a) { (void)a; }
static void n_u(GLuint a) { (void)a; }
static void n_f(GLfloat a) { (void)a; }
static void n_d(GLclampd a) { (void)a; }
static void n_ee(GLenum a, GLenum b) { (void)a, (void)b; }
static void n_eiu(GLenum a, GLint b, GLuint c) { (void)a, (void)b, (void)c; }
static void n_eee(GLenum a, GLenum b, GLenum c) { (void)a, (void)b, (void)c; }
static void n_eff(GLenum a, GLfloat b, GLfloat c) { (void)a, (void)b, (void)c; }

void* sgl_proc(const char* name) {
#define G(n) {"gl" #n, (void*)g_##n}
    static const struct { const char* name; void* fn; } table[] = {
        G(BindTexture), G(BlendFunc), G(ClearColor), G(Clear), G(ColorMask), G(CullFace), G(DeleteTextures), G(DepthFunc),
        G(DepthMask), G(Disable), G(DrawElements), G(Enable), G(GenTextures), G(GetBooleanv), G(GetError), G(GetIntegerv),
        G(GetString), G(PolygonOffset), G(ReadPixels), G(Scissor), G(TexImage2D), G(TexParameterf), G(TexParameteri),
        G(TexSubImage2D), G(Viewport), G(AlphaFunc), G(Color4f), G(ColorPointer), G(DisableClientState),
        G(EnableClientState), G(LoadIdentity), G(LoadMatrixf), G(MatrixMode), G(PopMatrix), G(PushMatrix),
        G(TexCoordPointer), G(TexEnvf), G(Translatef), G(VertexPointer), G(DepthRange), G(Begin), G(ClipPlane), G(Color3f),
        G(Color4ubv), G(End), G(Ortho), G(TexCoord2f), G(TexCoord2fv), G(Vertex2f), G(Vertex3f), G(Vertex3fv),
        {"glActiveTextureARB", (void*)g_ActiveTexture}, {"glClientActiveTextureARB", (void*)g_ClientActiveTexture},
        {"glMultiTexCoord2fARB", (void*)n_eff}, {"glLockArraysEXT", (void*)g_LockArrays},
        {"glUnlockArraysEXT", (void*)g_UnlockArrays},
        {"glClearStencil", (void*)n_i}, {"glClearDepth", (void*)n_d}, {"glFinish", (void*)nothing},
        {"glFlush", (void*)nothing}, {"glLineWidth", (void*)n_f}, {"glStencilFunc", (void*)n_eiu},
        {"glStencilMask", (void*)n_u}, {"glStencilOp", (void*)n_eee}, {"glShadeModel", (void*)n_e},
        {"glDrawBuffer", (void*)n_e}, {"glPolygonMode", (void*)n_ee}, {"glArrayElement", (void*)n_i},
    };
    for (size_t i = 0; i < sizeof table / sizeof table[0]; i++) {
        if (!strcmp(name, table[i].name)) return table[i].fn;
    }
    return NULL;
}

bool sgl_init(int width, int height) {
    if (width > SGL_MAX_W || height > SGL_MAX_H) return false;
    sgl_w = width, sgl_h = height;
    memset(&gl, 0, sizeof gl);
    gl.mvp_dirty = true, gl.colour = 0xffffffff, gl.colour_mask = true, gl.depth_mask = true;
    gl.depth_func = GL_LEQUAL, gl.blend_src = GL_ONE, gl.blend_dst = GL_ZERO, gl.cull_face = GL_BACK, gl.range1 = 1.f;
    gl.env[0] = gl.env[1] = GL_MODULATE;
    gl.vp[2] = width, gl.vp[3] = height;
    g_MatrixMode(GL_PROJECTION), g_LoadIdentity(), g_MatrixMode(GL_MODELVIEW), g_LoadIdentity();
    static uint16_t one = 0xffff;
    white = (tex_t){.fmt = FMT_565, .levels = 1, .data = &one};
    for (int i = 0; i < 2; i++) {
        frame_t* f = &frames[i];
        if (!f->tris) {
            f->tris = sgl_plat_alloc(MAX_TRIS * sizeof(tri_t)), f->pos = sgl_plat_alloc(MAX_POS * sizeof(pos_t));
            f->attr = sgl_plat_alloc(MAX_ATTR * sizeof(attr_t)), f->attr1 = sgl_plat_alloc(MAX_ATTR1 * sizeof(attr1_t));
            f->states = sgl_plat_alloc(MAX_STATES * sizeof(state_t)), f->refs = sgl_plat_alloc(MAX_REFS * 2);
            f->next = sgl_plat_alloc(MAX_TRIS * 2);
            bands[i].colour = sgl_plat_alloc_fast(SGL_BAND_ROWS * SGL_MAX_W * 2);
            bands[i].depth  = sgl_plat_alloc_fast(SGL_BAND_ROWS * SGL_MAX_W * 2);
        }
        if (!f->tris || !f->pos || !f->attr || !f->attr1 || !f->states || !f->refs || !f->next || !bands[i].colour || !bands[i].depth) {
            return false;
        }
        start_frame(f);
        f->picture = NULL;
    }
    drawing = NULL, in_flight = false;
    cur = &frames[0];
    return true;
}

void sgl_shutdown(void) {
    if (!cur) return;
    sgl_finish();
    if (drawing && drawing->picture) sgl_plat_present(drawing->picture), drawing->picture = NULL;
    cur = NULL;
    for (GLuint i = 1; i < MAX_TEX; i++) g_DeleteTextures(1, &i);
}
