// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Draws the triangles of one band: see softgl.h.
//
// Depth is 1/w as a small float of 16 bits (4 of exponent, 12 of mantissa):
// the same relative precision near and far, larger is nearer, 0 is the far
// end. A row is drawn in pieces of up to 16 pixels. At the ends of a piece the
// texture coordinates are exact (one division), and so is the light: the
// vertex colour times the filtered light map. Between them all is linear.

#include <math.h>
#include <string.h>
#include "softgl_int.h"

#define INLINE static inline __attribute__((always_inline))
#define SEG 16

INLINE int ceil_int(float v) {
#if defined(__riscv_flen)
    int i;
    __asm__("fcvt.w.s %0, %1, rup" : "=r"(i) : "f"(v));
    return i;
#else
    return (int)ceilf(v);
#endif
}
INLINE int to_int(float v) {  // saturates on the badge, so here too
#if defined(__riscv_flen)
    int i;
    __asm__("fcvt.w.s %0, %1, rtz" : "=r"(i) : "f"(v));
    return i;
#else
    return v >= 2147483520.f ? 2147483647 : v <= -2147483520.f ? -2147483647 - 1 : (int)v;
#endif
}
INLINE uint32_t float_bits(float f) {
    union { float f; uint32_t u; } c = {f};
    return c.u;
}

// 2^-14 and nearer; everything farther away is 0.
#define DEPTH_BIAS ((127u - 14u) << 23)
INLINE int depth16(float iw) {
    int32_t d = (int32_t)(float_bits(iw) - DEPTH_BIAS) >> 11;
    return d < 0 ? 0 : d > 0xffff ? 0xffff : d;
}

static const float part[SEG + 1] = {0, 1, 1.f / 2, 1.f / 3, 1.f / 4, 1.f / 5, 1.f / 6, 1.f / 7, 1.f / 8,
                                    1.f / 9, 1.f / 10, 1.f / 11, 1.f / 12, 1.f / 13, 1.f / 14, 1.f / 15, 1.f / 16};

// One texture level, ready to read.
typedef struct {
    const uint16_t* texels;
    int      ushift, vshift;
    uint32_t umask, vmask;
} level_t;

typedef struct {
    int32_t u, v, du, dv;  // 16.16 texels of level 0
    int32_t c[4], dc[4];   // r g b a, 8.16
    int32_t ou, ov, xu, xv;  // dither: added to u and v, changed by xor each pixel
} piece_t;

INLINE uint32_t fetch(const level_t* l, int32_t u, int32_t v) {
    return l->texels[(((uint32_t)v >> l->vshift) & l->vmask) | (((uint32_t)u >> l->ushift) & l->umask)];
}

INLINE uint16_t pack(int r, int g, int b) {  // 0..255
    return (uint16_t)((r & 0xf8) << 8 | (g & 0xfc) << 3 | b >> 3);
}

// The common cases, each a loop of its own. mask: the pixels that show.
INLINE uint32_t piece(uint16_t* restrict c, uint16_t* restrict z, const uint16_t* zv, uint32_t mask, int n,
                      const level_t* l, const piece_t* p, const int FMT, const int LIT, const int BLEND, const int ATEST, const int DITHER) {
    int32_t  u = p->u, v = p->v;
    const int32_t du = p->du, dv = p->dv;
    int32_t  r = p->c[0], g = p->c[1], b = p->c[2], a = p->c[3];
    const int32_t dr = p->dc[0], dg = p->dc[1], db = p->dc[2], da = p->dc[3];
    int32_t ou = p->ou, ov = p->ov;
    const int32_t xu = p->xu, xv = p->xv;
    for (int i = 0; i < n; i++, mask >>= 1) {
        if (mask & 1) {
            int sr, sg, sb, sa = 255;
            uint32_t t = FMT == FMT_NONE ? 0 : DITHER ? fetch(l, u + ou, v + ov) : fetch(l, u, v);
            if (FMT == FMT_565 && !LIT && BLEND == BL_OPAQUE) {
                c[i] = (uint16_t)t;
                goto next;
            }
            if (FMT == FMT_565) {
                sr = t >> 8 & 0xf8, sg = t >> 3 & 0xfc, sb = t << 3 & 0xf8;
            } else if (FMT == FMT_4444) {
                sr = (t >> 12) * 17, sg = (t >> 8 & 15) * 17, sb = (t >> 4 & 15) * 17, sa = (t & 15) * 17;
            } else {
                sr = sg = sb = 255;
            }
            if (LIT) {
                // +1/256: white times white stays white.
                sr = sr * ((r >> 16) + 1) >> 8, sg = sg * ((g >> 16) + 1) >> 8, sb = sb * ((b >> 16) + 1) >> 8;
                if (BLEND == BL_ALPHA || ATEST) {
                    sa = sa * ((a >> 16) + 1) >> 8;
                }
            }
            if (ATEST) {
                if (ATEST == AT_GT0 ? sa == 0 : ATEST == AT_LT80 ? sa >= 128 : sa < 128) {
                    goto next;
                }
                if (z) {
                    z[i] = zv[i];
                }
            }
            if (BLEND == BL_OPAQUE) {
                c[i] = pack(sr, sg, sb);
            } else {
                uint32_t d = c[i];
                int      r5 = d >> 11, g6 = d >> 5 & 63, b5 = d & 31;
                if (BLEND == BL_ADD) {
                    r5 += sr >> 3, g6 += sg >> 2, b5 += sb >> 3;
                    if (r5 > 31) r5 = 31;
                    if (g6 > 63) g6 = 63;
                    if (b5 > 31) b5 = 31;
                } else if (BLEND == BL_FILTER) {
                    r5 = r5 * (sr + 1) >> 8, g6 = g6 * (sg + 1) >> 8, b5 = b5 * (sb + 1) >> 8;
                } else {
                    const int k = sa + (sa >> 7), m = 256 - k;
                    r5 = ((sr >> 3) * k + r5 * m) >> 8;
                    g6 = ((sg >> 2) * k + g6 * m) >> 8;
                    b5 = ((sb >> 3) * k + b5 * m) >> 8;
                }
                c[i] = (uint16_t)(r5 << 11 | g6 << 5 | b5);
            }
        }
    next:
        u += du, v += dv;
        if (DITHER) ou ^= xu, ov ^= xv;
        if (LIT) {
            r += dr, g += dg, b += db;
            if (BLEND == BL_ALPHA || ATEST) {
                a += da;
            }
        }
    }
    return 0;
}

#define PIECE_ARGS uint16_t *restrict c, uint16_t *restrict z, const uint16_t *zv, uint32_t mask, int n, const level_t *l, const piece_t *p
typedef uint32_t (*piece_fn)(PIECE_ARGS);
#define P(name, fmt, lit, blend, atest)                                                                     \
    static uint32_t name(PIECE_ARGS) { return piece(c, z, zv, mask, n, l, p, fmt, lit, blend, atest, 0); } \
    static uint32_t name##_d(PIECE_ARGS) { return piece(c, z, zv, mask, n, l, p, fmt, lit, blend, atest, 1); }
P(p_op_none, FMT_NONE, 1, BL_OPAQUE, AT_NONE)
P(p_op_565, FMT_565, 0, BL_OPAQUE, AT_NONE)
P(p_op_565_lit, FMT_565, 1, BL_OPAQUE, AT_NONE)
P(p_op_4444_lit, FMT_4444, 1, BL_OPAQUE, AT_NONE)
P(p_al_none, FMT_NONE, 1, BL_ALPHA, AT_NONE)
P(p_al_565, FMT_565, 1, BL_ALPHA, AT_NONE)
P(p_al_4444, FMT_4444, 1, BL_ALPHA, AT_NONE)
P(p_ad_none, FMT_NONE, 1, BL_ADD, AT_NONE)
P(p_ad_565, FMT_565, 1, BL_ADD, AT_NONE)
P(p_ad_4444, FMT_4444, 1, BL_ADD, AT_NONE)
P(p_fi_none, FMT_NONE, 1, BL_FILTER, AT_NONE)
P(p_fi_565, FMT_565, 1, BL_FILTER, AT_NONE)
P(p_fi_4444, FMT_4444, 1, BL_FILTER, AT_NONE)
P(p_ge80_4444, FMT_4444, 1, BL_OPAQUE, AT_GE80)
P(p_gt0_4444, FMT_4444, 1, BL_OPAQUE, AT_GT0)

// [blend][format][dithered]
#define D(name) {name, name##_d}
static const piece_fn pieces[4][3][2] = {
    {D(p_op_none), D(p_op_565_lit), D(p_op_4444_lit)},
    {D(p_al_none), D(p_al_565), D(p_al_4444)},
    {D(p_ad_none), D(p_ad_565), D(p_ad_4444)},
    {D(p_fi_none), D(p_fi_565), D(p_fi_4444)},
};
static const piece_fn piece_565[2] = D(p_op_565), piece_ge80[2] = D(p_ge80_4444), piece_gt0[2] = D(p_gt0_4444);

// Every case, slowly: clamped or filtered textures, a second texture that is
// not a light map, any blend function.
typedef struct { int r, g, b, a; } rgba_t;

static rgba_t unpack(int fmt, uint32_t t) {
    rgba_t o;
    if (fmt == FMT_565) {
        o.r = t >> 11, o.g = t >> 5 & 63, o.b = t & 31;
        o.r = o.r << 3 | o.r >> 2, o.g = o.g << 2 | o.g >> 4, o.b = o.b << 3 | o.b >> 2, o.a = 255;
    } else {
        o.r = (t >> 12) * 17, o.g = (t >> 8 & 15) * 17, o.b = (t >> 4 & 15) * 17, o.a = (t & 15) * 17;
    }
    return o;
}

static rgba_t texel(const tex_t* t, int level, int x, int y) {
    const int lw = t->lw > level ? t->lw - level : 0, lh = t->lh > level ? t->lh - level : 0;
    const int w = 1 << lw, h = 1 << lh;
    if (t->clamp) {
        x = x < 0 ? 0 : x >= w ? w - 1 : x;
        y = y < 0 ? 0 : y >= h ? h - 1 : y;
    } else {
        x &= w - 1, y &= h - 1;
    }
    return unpack(t->fmt, t->data[t->offset[level] + ((uint32_t)y << lw) + x]);
}

// u and v: 16.16 texels of level 0.
static rgba_t sample(const tex_t* t, int level, bool filter, int32_t u, int32_t v) {
    u >>= level, v >>= level;
    if (!filter) {
        return texel(t, level, u >> 16, v >> 16);
    }
    u -= 0x8000, v -= 0x8000;
    const int x = u >> 16, y = v >> 16, fx = u >> 8 & 255, fy = v >> 8 & 255;
    const rgba_t a = texel(t, level, x, y), b = texel(t, level, x + 1, y);
    const rgba_t c = texel(t, level, x, y + 1), d = texel(t, level, x + 1, y + 1);
    const int w0 = (256 - fx) * (256 - fy), w1 = fx * (256 - fy), w2 = (256 - fx) * fy, w3 = fx * fy;
    rgba_t o;
    o.r = (a.r * w0 + b.r * w1 + c.r * w2 + d.r * w3) >> 16;
    o.g = (a.g * w0 + b.g * w1 + c.g * w2 + d.g * w3) >> 16;
    o.b = (a.b * w0 + b.b * w1 + c.b * w2 + d.b * w3) >> 16;
    o.a = (a.a * w0 + b.a * w1 + c.a * w2 + d.a * w3) >> 16;
    return o;
}

// GL's blend factors, in the order of softgl.c's factor().
static int factor(int f, int s, int sa, int d) {
    switch (f) {
        case 0: return 0;
        case 1: return 255;
        case 2: return s;
        case 3: return 255 - s;
        case 4: return d;
        case 5: return 255 - d;
        case 6: return sa;
        case 7: return 255 - sa;
        case 8: return 255;  // the picture has no alpha: 1
        case 9: return 0;
        default: return 0;   // min(sa, 1 - da)
    }
}
static int mul255(int a, int b) { return (a * b * 257 + 32768) >> 16; }
static int min255(int a) { return a > 255 ? 255 : a; }

typedef struct {
    int32_t u1, v1, du1, dv1;
    int  level, level1;
    bool filter, filter1;
} slow_t;

static void piece_slow(uint16_t* c, uint16_t* z, const uint16_t* zv, uint32_t mask, int n, const state_t* st,
                       const piece_t* p, const slow_t* s) {
    for (int i = 0; i < n; i++, mask >>= 1) {
        if (!(mask & 1)) {
            continue;
        }
        rgba_t o = {min255((p->c[0] + i * p->dc[0]) >> 16), min255((p->c[1] + i * p->dc[1]) >> 16),
                    min255((p->c[2] + i * p->dc[2]) >> 16), min255((p->c[3] + i * p->dc[3]) >> 16)};
        if (st->tex0) {
            const rgba_t t = sample(&st->t0, s->level, s->filter, p->u + i * p->du, p->v + i * p->dv);
            o.r = mul255(o.r, t.r), o.g = mul255(o.g, t.g), o.b = mul255(o.b, t.b), o.a = mul255(o.a, t.a);
        }
        if (st->env1 > ENV_LIGHTMAP) {
            const rgba_t t = sample(&st->t1, s->level1, s->filter1, s->u1 + i * s->du1, s->v1 + i * s->dv1);
            switch (st->env1) {
                case ENV_MODULATE:
                    o.r = mul255(o.r, t.r), o.g = mul255(o.g, t.g), o.b = mul255(o.b, t.b), o.a = mul255(o.a, t.a);
                    break;
                case ENV_ADD:
                    o.r = min255(o.r + t.r), o.g = min255(o.g + t.g), o.b = min255(o.b + t.b), o.a = mul255(o.a, t.a);
                    break;
                case ENV_DECAL:
                    o.r = mul255(o.r, 255 - t.a) + mul255(t.r, t.a), o.g = mul255(o.g, 255 - t.a) + mul255(t.g, t.a);
                    o.b = mul255(o.b, 255 - t.a) + mul255(t.b, t.a);
                    break;
                default:
                    o = t;
            }
        }
        if ((st->atest == AT_GT0 && o.a == 0) || (st->atest == AT_LT80 && o.a >= 128) ||
            (st->atest == AT_GE80 && o.a < 128)) {
            continue;
        }
        if (z) {
            z[i] = zv[i];
        }
        if (st->blend != BL_OPAQUE) {
            const rgba_t d = unpack(FMT_565, c[i]);
            const rgba_t q = o;
            o.r = min255(mul255(q.r, factor(st->src, q.r, q.a, d.r)) + mul255(d.r, factor(st->dst, q.r, q.a, d.r)));
            o.g = min255(mul255(q.g, factor(st->src, q.g, q.a, d.g)) + mul255(d.g, factor(st->dst, q.g, q.a, d.g)));
            o.b = min255(mul255(q.b, factor(st->src, q.b, q.a, d.b)) + mul255(d.b, factor(st->dst, q.b, q.a, d.b)));
        }
        c[i] = pack(o.r, o.g, o.b);
    }
}

// The filtered light map at u, v (16.16 texels), times the vertex colour.
INLINE void light_at(const tex_t* t, int32_t u, int32_t v, int32_t c[4]) {
    u -= 0x8000, v -= 0x8000;
    const int mu = (1 << t->lw) - 1, mv = (1 << t->lh) - 1;
    int x = u >> 16, y = v >> 16;
    const int fx = u >> 11 & 31, fy = v >> 11 & 31;
    int x1 = x + 1, y1 = y + 1;
    x = x < 0 ? 0 : x > mu ? mu : x, x1 = x1 < 0 ? 0 : x1 > mu ? mu : x1;
    y = y < 0 ? 0 : y > mv ? mv : y, y1 = y1 < 0 ? 0 : y1 > mv ? mv : y1;
    const uint16_t *r0 = t->data + ((uint32_t)y << t->lw), *r1 = t->data + ((uint32_t)y1 << t->lw);
    const uint32_t a = r0[x], b = r0[x1], d = r1[x], e = r1[x1];
    const int w3 = fx * fy, w1 = fx * 32 - w3, w2 = fy * 32 - w3, w0 = 1024 - w1 - w2 - w3;
    // 5 or 6 bits times 1024 parts: to 8 bits with the top value at 255.
    const int r = ((a >> 11) * w0 + (b >> 11) * w1 + (d >> 11) * w2 + (e >> 11) * w3) * 1053 >> 17;
    const int g = ((a >> 5 & 63) * w0 + (b >> 5 & 63) * w1 + (d >> 5 & 63) * w2 + (e >> 5 & 63) * w3) * 259 >> 16;
    const int l = ((a & 31) * w0 + (b & 31) * w1 + (d & 31) * w2 + (e & 31) * w3) * 1053 >> 17;
    c[0] = (c[0] >> 8) * (r + 1), c[1] = (c[1] >> 8) * (g + 1), c[2] = (c[2] >> 8) * (l + 1);
}

typedef struct { float v, dx, dy; } plane_t;

INLINE void plane(plane_t* p, float f0, float f1, float f2, float x10, float y10, float x20, float y20, float inv) {
    const float a = f1 - f0, b = f2 - f0;
    p->v  = f0;
    p->dx = (a * y20 - b * y10) * inv;
    p->dy = (b * x10 - a * x20) * inv;
}

INLINE int32_t colour_fix(float v) {
    int i = to_int(v * 65536.f);
    return i < 0 ? 0 : i > 0xffffff ? 0xffffff : i;
}

static uint32_t draw_tri(const frame_t* f, const tri_t* t, const state_t* st, int y0, int y1, const band_t* band) {
    const pos_t* P0 = &f->pos[st->pos + t->v[0]];
    const pos_t* P1 = &f->pos[st->pos + t->v[1]];
    const pos_t* P2 = &f->pos[st->pos + t->v[2]];
    if (y0 < st->sy0) y0 = st->sy0;
    if (y1 > st->sy1) y1 = st->sy1;

    // Corners from top to bottom, for the edges.
    const pos_t *a = P0, *b = P1, *c = P2, *q;
    if (b->y < a->y) q = a, a = b, b = q;
    if (c->y < b->y) q = b, b = c, c = q;
    if (b->y < a->y) q = a, a = b, b = q;
    int top = ceil_int(a->y - .5f), mid = ceil_int(b->y - .5f), bottom = ceil_int(c->y - .5f);
    if (top < y0) top = y0;
    if (bottom > y1) bottom = y1;
    if (top >= bottom) {
        return 0;
    }

    const float x10 = P1->x - P0->x, y10 = P1->y - P0->y, x20 = P2->x - P0->x, y20 = P2->y - P0->y;
    const float area = x10 * y20 - x20 * y10;
    if (area == 0.f) {
        return 0;
    }
    const float inv = 1.f / area;
    // Is the middle corner left or right of the long edge?
    const float ac = (c->x - a->x) / (c->y - a->y);
    const float ab = b->y > a->y ? (b->x - a->x) / (b->y - a->y) : 0.f;
    const float bc = c->y > b->y ? (c->x - b->x) / (c->y - b->y) : 0.f;
    const bool  mid_right = (b->x - a->x) * (c->y - a->y) > (c->x - a->x) * (b->y - a->y);

    plane_t iw;
    plane(&iw, P0->iw, P1->iw, P2->iw, x10, y10, x20, y20, inv);

    const attr_t* A0 = &f->attr[st->attr + t->v[0]];
    const attr_t* A1 = &f->attr[st->attr + t->v[1]];
    const attr_t* A2 = &f->attr[st->attr + t->v[2]];

    bool    set_up = false, affine = false, slow = false, lit = true, flat = false;
    plane_t su = {0}, sv = {0}, lu = {0}, lv = {0}, col[4] = {0};
    float   lod = 0.f;
    const piece_fn* fn = NULL;
    level_t  level = {0};
    int      now = -1;
    int      max_level = 0;
    slow_t   sl = {0};
    uint32_t pixels = 0;
    const tex_t* const t0 = st->tex0 ? &st->t0 : NULL;
    const tex_t* const t1 = st->env1 ? &st->t1 : NULL;
    const bool late_z = st->atest != AT_NONE;

    for (int y = top; y < bottom; y++) {
        const float yc = y + .5f;
        const float xl = a->x + (yc - a->y) * ac;
        const float xs = y < mid ? a->x + (yc - a->y) * ab : b->x + (yc - b->y) * bc;
        int x0 = ceil_int((mid_right ? xl : xs) - .5f), x1 = ceil_int((mid_right ? xs : xl) - .5f);
        if (x0 < st->sx0) x0 = st->sx0;
        if (x1 > st->sx1) x1 = st->sx1;
        if (x0 >= x1) {
            continue;
        }
        uint16_t* const crow = band->colour + (y - y0) * sgl_w;
        uint16_t* const zrow = band->depth + (y - y0) * sgl_w;
        (void)crow;
        const float dy = yc - P0->y;
        const float iw_row = iw.v + dy * iw.dy;
        bool    have_end = false;
        int32_t eu = 0, ev = 0, elu = 0, elv = 0, ec[4];

        for (int x = x0; x < x1; x += SEG) {
            const int n = x1 - x < SEG ? x1 - x : SEG;
            const float dx = x + .5f - P0->x;
            uint32_t mask = (1u << n) - 1;
            uint16_t zv[SEG];
            if (st->ztest || st->zwrite) {
                uint16_t* z = zrow + x;
                float d = (iw_row + dx * iw.dx) * st->zscale;
                const float dd = iw.dx * st->zscale;
                uint32_t m = 0;
                if (!st->ztest) {
                    for (int i = 0; i < n; i++, d += dd) zv[i] = depth16(d);
                    m = mask;
                } else if (st->zequal) {
                    for (int i = 0; i < n; i++, d += dd) {
                        zv[i] = depth16(d);
                        m |= (uint32_t)(zv[i] == z[i]) << i;
                    }
                } else {
                    for (int i = 0; i < n; i++, d += dd) {
                        const int v = depth16(d);
                        if (v >= z[i]) {
                            m |= 1u << i;
                            if (st->zwrite && !late_z) z[i] = v;
                        }
                        zv[i] = v;
                    }
                }
                if (!m) {
                    have_end = false;
                    continue;
                }
                if (st->zwrite && !late_z && (!st->ztest || st->zequal)) {
                    for (int i = 0; i < n; i++) if (m >> i & 1) z[i] = zv[i];
                }
                mask = m;
            }
            pixels += __builtin_popcount(mask);

            if (!set_up) {  // only now: most triangles are hidden
                set_up = true;
                const float w0 = 1.f / P0->iw, w1 = 1.f / P1->iw, w2 = 1.f / P2->iw;
                float wmin = w0 < w1 ? w0 : w1, wmax = w0 < w1 ? w1 : w0;
                if (w2 < wmin) wmin = w2;
                if (w2 > wmax) wmax = w2;
                affine = wmax < wmin * 1.02f;
                const float k0 = affine ? 1.f : P0->iw, k1 = affine ? 1.f : P1->iw, k2 = affine ? 1.f : P2->iw;
                bool clamp0 = false;
                if (t0) {
                    const float W = (float)(65536 << t0->lw), H = (float)(65536 << t0->lh);
                    float smin = fminf(A0->s, fminf(A1->s, A2->s)), tmin = fminf(A0->t, fminf(A1->t, A2->t));
                    float so = 0.f, to = 0.f;
                    if (t0->clamp) {
                        const float smax = fmaxf(A0->s, fmaxf(A1->s, A2->s)), tmax = fmaxf(A0->t, fmaxf(A1->t, A2->t));
                        clamp0 = smin < 0.f || tmin < 0.f || smax > 1.f || tmax > 1.f;
                    } else {
                        so = floorf(smin), to = floorf(tmin);
                    }
                    const float s0 = (A0->s - so) * W, s1 = (A1->s - so) * W, s2 = (A2->s - so) * W;
                    const float q0 = (A0->t - to) * H, q1 = (A1->t - to) * H, q2 = (A2->t - to) * H;
                    plane(&su, s0 * k0, s1 * k1, s2 * k2, x10, y10, x20, y20, inv);
                    plane(&sv, q0 * k0, q1 * k1, q2 * k2, x10, y10, x20, y20, inv);
                    // Texels of level 0 in one pixel: their area in the texture
                    // over that on the screen, which goes with w to the third.
                    const float ta = ((s1 - s0) * (q2 - q0) - (s2 - s0) * (q1 - q0)) * (1.f / 4294967296.f);
                    lod = fabsf(ta * inv) * (P0->iw * P1->iw * P2->iw);
                    max_level = t0->mipped ? t0->levels - 1 : 0;
                }
                if (t1) {
                    const float W = (float)(65536 << t1->lw), H = (float)(65536 << t1->lh);
                    const attr1_t* B0 = &f->attr1[st->attr1 + t->v[0]];
                    const attr1_t* B1 = &f->attr1[st->attr1 + t->v[1]];
                    const attr1_t* B2 = &f->attr1[st->attr1 + t->v[2]];
                    float so = 0.f, to = 0.f;
                    if (!t1->clamp) {
                        so = floorf(fminf(B0->s, fminf(B1->s, B2->s))), to = floorf(fminf(B0->t, fminf(B1->t, B2->t)));
                    }
                    plane(&lu, (B0->s - so) * W * k0, (B1->s - so) * W * k1, (B2->s - so) * W * k2, x10, y10, x20, y20, inv);
                    plane(&lv, (B0->t - to) * H * k0, (B1->t - to) * H * k1, (B2->t - to) * H * k2, x10, y10, x20, y20, inv);
                }
                flat = A0->rgba == A1->rgba && A1->rgba == A2->rgba;
                for (int i = 0; i < 4; i++) {
                    const int s = i * 8;
                    if (flat) {
                        col[i] = (plane_t){(float)(A0->rgba >> s & 255), 0.f, 0.f};
                    } else {
                        plane(&col[i], (float)(A0->rgba >> s & 255), (float)(A1->rgba >> s & 255),
                              (float)(A2->rgba >> s & 255), x10, y10, x20, y20, inv);
                    }
                }
                lit = !(flat && A0->rgba == 0xffffffffu && st->env1 != ENV_LIGHTMAP);
                // Pictures without smaller levels (the 2D ones) are filtered.
                sl.filter = t0 && !t0->mipped && t0->linear && affine;
                sl.filter1 = false;
                slow = st->blend == BL_GENERIC || st->env1 > ENV_LIGHTMAP || clamp0 || sl.filter ||
                       (late_z && (st->blend != BL_OPAQUE || !t0 || t0->fmt != FMT_4444 || st->atest == AT_LT80));
                if (late_z) {
                    fn = st->atest == AT_GE80 ? piece_ge80 : piece_gt0;
                    lit = true;
                } else if (!slow) {
                    if (!lit && st->blend == BL_OPAQUE && t0 && t0->fmt == FMT_565) {
                        fn = piece_565;
                    } else {
                        fn  = pieces[st->blend][t0 ? t0->fmt : 0];
                        lit = true;
                    }
                }
            }

            // This piece's first pixel, unless the last piece ended there.
            piece_t p;
            float w = 1.f;
            const bool more = n == SEG && x + SEG < x1;
            const int  steps = more ? SEG : n - 1;
#define AT(pl, ddx) ((pl).v + dy * (pl).dy + (ddx) * (pl).dx)
#define ENDS(ddx, U, V, LU, LV, C)                                                   \
    do {                                                                            \
        if (!affine) w = 1.f / AT(iw, ddx);                                         \
        if (t0) U = to_int(AT(su, ddx) * w), V = to_int(AT(sv, ddx) * w);           \
        if (lit || slow) for (int i = 0; i < 4; i++) C[i] = colour_fix(AT(col[i], ddx)); \
        if (t1) {                                                                   \
            LU = to_int(AT(lu, ddx) * w), LV = to_int(AT(lv, ddx) * w);             \
            if (st->env1 == ENV_LIGHTMAP) light_at(t1, LU, LV, C);                  \
        }                                                                           \
    } while (0)
            int32_t ulu = 0, ulv = 0;
            if (have_end) {
                p.u = eu, p.v = ev, ulu = elu, ulv = elv;
                memcpy(p.c, ec, sizeof p.c);
            } else {
                p.u = p.v = 0;
                ENDS(dx, p.u, p.v, ulu, ulv, p.c);
            }
            have_end = more;
            if (steps) {
                ENDS(dx + steps, eu, ev, elu, elv, ec);
                const float k = part[steps];
                if (more) {
                    p.du = (eu - p.u) >> 4, p.dv = (ev - p.v) >> 4;
                    if (lit || slow) for (int i = 0; i < 4; i++) p.dc[i] = (ec[i] - p.c[i]) >> 4;
                } else {
                    p.du = to_int((float)(eu - p.u) * k), p.dv = to_int((float)(ev - p.v) * k);
                    if (lit || slow) for (int i = 0; i < 4; i++) p.dc[i] = to_int((float)(ec[i] - p.c[i]) * k);
                }
                sl.du1 = to_int((float)(elu - ulu) * k), sl.dv1 = to_int((float)(elv - ulv) * k);
            } else {
                p.du = p.dv = sl.du1 = sl.dv1 = 0;
                memset(p.dc, 0, sizeof p.dc);
            }
            int dither = 0;
            if (t0) {
                const float W = affine ? 1.f / P0->iw : w;
                // log2 of the area, rounded, halved.
                int lv0 = ((int)(float_bits(lod * W * W * W * 2.f) >> 23) - 127) >> 1;
                if (lv0 < 0) {
                    // Texels larger than pixels: take neighbours in turn, as
                    // Unreal's software renderer did, instead of filtering.
                    static const int32_t du[2][2] = {{-0x4000, 0}, {0x4000, -0x8000}};
                    static const int32_t dv[2][2] = {{-0x8000, 0x4000}, {0, -0x4000}};
                    dither = 1;
                    p.ou = du[y & 1][x & 1], p.xu = p.ou ^ du[y & 1][~x & 1];
                    p.ov = dv[y & 1][x & 1], p.xv = p.ov ^ dv[y & 1][~x & 1];
                }
                {
                    lv0 = lv0 < 0 ? 0 : lv0 > max_level ? max_level : lv0;
                }
                if (lv0 != now) {
                    now = lv0;
                    const int lw = t0->lw > now ? t0->lw - now : 0, lh = t0->lh > now ? t0->lh - now : 0;
                    level.texels = t0->data + t0->offset[now];
                    level.ushift = 16 + now, level.umask = (1u << lw) - 1;
                    level.vshift = 16 + now - lw, level.vmask = ((1u << lh) - 1) << lw;
                }
            }
            if (slow) {
                sl.u1 = ulu, sl.v1 = ulv, sl.level = now < 0 ? 0 : now, sl.level1 = 0;
                piece_slow(crow + x, late_z && st->zwrite ? zrow + x : NULL, zv, mask, n, st, &p, &sl);
            } else {
                fn[dither](crow + x, late_z && st->zwrite ? zrow + x : NULL, zv, mask, n, &level, &p);
            }
        }
    }
    return pixels;
}

void sgl_bin(frame_t* f) {
    const int bands = (sgl_h + SGL_BAND_ROWS - 1) / SGL_BAND_ROWS;
    uint32_t  at[MAX_BANDS], n = 0;
    for (int i = 0; i < bands; i++) {
        f->first[i] = at[i] = n;
        n += f->count[i];
    }
    f->first[bands] = n;
    for (uint32_t i = 0; i < f->ntris; i++) {
        for (int b = f->tris[i].band0; b <= f->tris[i].band1; b++) {
            f->refs[at[b]++] = (uint16_t)i;
        }
    }
}

uint32_t sgl_draw_band(const frame_t* f, int band, const band_t* out) {
    const int y0 = band * SGL_BAND_ROWS;
    const int y1 = y0 + SGL_BAND_ROWS < sgl_h ? y0 + SGL_BAND_ROWS : sgl_h;
    const size_t bytes = (size_t)(y1 - y0) * sgl_w * 2;
    uint32_t pixels = 0;
    if (f->load) {
        memcpy(out->colour, f->picture + y0 * sgl_w, bytes);
    } else {
        memset(out->colour, 0, bytes);
    }
    memset(out->depth, 0, bytes);
    for (uint32_t i = f->first[band]; i < f->first[band + 1]; i++) {
        const tri_t*   t  = &f->tris[f->refs[i]];
        const state_t* st = &f->states[t->state];
        if (st->cmd == CMD_CLEAR) {
            for (int y = y0 > st->sy0 ? y0 : st->sy0; y < y1 && y < st->sy1; y++) {
                uint16_t *c = out->colour + (y - y0) * sgl_w, *z = out->depth + (y - y0) * sgl_w;
                if (st->clear_depth) memset(z + st->sx0, 0, (st->sx1 - st->sx0) * 2);
                if (st->clear_colour) for (int x = st->sx0; x < st->sx1; x++) c[x] = st->clear_value;
            }
            continue;
        }
        pixels += draw_tri(f, t, st, y0, y1, out);
    }
    memcpy(f->picture + y0 * sgl_w, out->colour, bytes);
    return pixels;
}
