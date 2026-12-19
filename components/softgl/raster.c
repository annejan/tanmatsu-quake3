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
#include "raster_vec.h"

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

// 2^32 / n, for the high half of a product.
static const int32_t recip[SEG] = {0, 0, 0, 0, 1073741824, 858993459, 715827883, 613566757, 536870912, 477218588,
                                   429496730, 390451572, 357913941, 330382100, 306783378, 286331153};

// One texture level, ready to read.
typedef struct {
    const uint16_t* texels;
    int      ushift, vshift;  // u has the texture's width in its top bits
    uint32_t umask, vmask;    // umask: only for fetch4()
} level_t;

typedef struct {
    int32_t u, v, du, dv;  // 16.16 texels of level 0; u for fetch(): 2^32 is the texture's width
    int32_t c[4], dc[4];   // r g b a, 8.16
    int32_t ou, ov, xu, xv;  // dither: added to u and v, changed by xor each pixel
} piece_t;

INLINE uint32_t fetch(const level_t* l, int32_t u, int32_t v) {
    return l->texels[(((uint32_t)v >> l->vshift) & l->vmask) | ((uint32_t)u >> l->ushift)];
}

// Four texels, mixed: the pictures of the menus and the status bar. Gives 5 or
// 6 bits a colour in their places in 0x07e0f81f, or 0..240 in each byte: a, g,
// b, r from the lowest.
INLINE uint32_t fetch4(const level_t* l, int32_t u, int32_t v, const int FMT) {
    const uint32_t  x0 = (uint32_t)u >> 16 & l->umask, x1 = (x0 + 1) & l->umask;
    const uint16_t* r0 = l->texels + (((uint32_t)v >> l->vshift) & l->vmask);
    const uint16_t* r1 = l->texels + (((uint32_t)(v + 0x10000) >> l->vshift) & l->vmask);
    const uint32_t  a = r0[x0], b = r0[x1], c = r1[x0], d = r1[x1];
    if (FMT == FMT_4444) {
        if (!(a | b | c | d)) return 0;
        const uint32_t fx = u >> 12 & 15, fy = v >> 12 & 15;
        const uint32_t w3 = (fx * fy + 8) >> 4, w1 = fx - w3, w2 = fy - w3, w0 = 16 - fx - w2;
#define X4(t) ((((t) << 12 | (t)) & 0x0f000f0f) | ((t) & 0xf0) << 12)
        return X4(a) * w0 + X4(b) * w1 + X4(c) * w2 + X4(d) * w3;
#undef X4
    }
    const uint32_t fx = u >> 11 & 31, fy = v >> 11 & 31;
    const uint32_t w3 = (fx * fy + 16) >> 5, w1 = fx - w3, w2 = fy - w3, w0 = 32 - fx - w2;
#define X5(t) (((t) << 16 | (t)) & 0x07e0f81f)
    return (X5(a) * w0 + X5(b) * w1 + X5(c) * w2 + X5(d) * w3) >> 5 & 0x07e0f81f;
#undef X5
}

INLINE uint16_t pack(int r, int g, int b) {  // 0..255
    return (uint16_t)((r & 0xf8) << 8 | (g & 0xfc) << 3 | b >> 3);
}

enum { HOW_PLAIN, HOW_DITHER, HOW_FILTER };

// 565 times light, 0..256 a colour.
INLINE uint32_t lit565(uint32_t t, uint32_t r, uint32_t g, uint32_t b) {
    return ((t & 0xf800) * r >> 8 & 0xf800) | ((t & 0x7e0) * g >> 8 & 0x7e0) | (t & 0x1f) * b >> 8;
}
INLINE uint32_t spread565(uint32_t t) { return (t | t << 16) & 0x07e0f81f; }

// The loops that draw most of a picture, for pieces that show whole: two
// pixels with the same light at a time. Dithering costs nothing here: each of
// the two has its own u and v.
INLINE void pairs(uint16_t* restrict c, int n, const level_t* l, const piece_t* p, const int FMT, const int LIT,
                  const int BLEND, const int DITHER) {
    const uint16_t* const texels = l->texels;
    const uint32_t vmask = l->vmask;
    const int      us = l->ushift, vs = l->vshift;
    uint32_t       u0 = p->u, v0 = p->v, u1 = p->u + p->du, v1 = p->v + p->dv;
    if (DITHER) u0 += p->ou, v0 += p->ov, u1 += p->ou ^ p->xu, v1 += p->ov ^ p->xv;
    const uint32_t du = p->du * 2, dv = p->dv * 2;
    // Light: one more, so that white stays white; that of the pair's middle.
    // For FMT_4444 times 17, which makes 8 bits of 4.
    const int k = FMT == FMT_4444 ? 17 : 1;
    int32_t   r = (p->c[0] + 0x10000 + (p->dc[0] >> 1)) * k, g = (p->c[1] + 0x10000 + (p->dc[1] >> 1)) * k;
    int32_t   b = (p->c[2] + 0x10000 + (p->dc[2] >> 1)) * k, a = (p->c[3] + 0x10000 + (p->dc[3] >> 1)) * k;
    const int32_t dr = p->dc[0] * 2 * k, dg = p->dc[1] * 2 * k, db = p->dc[2] * 2 * k, da = p->dc[3] * 2 * k;
#define PIXEL(u, v, at)                                                                        \
    do {                                                                                       \
        const uint32_t t = texels[(v >> vs & vmask) | u >> us];                                \
        if (FMT == FMT_565) {                                                                  \
            const uint32_t q = LIT ? lit565(t, r >> 16, g >> 16, b >> 16) : t;                 \
            if (BLEND == BL_OPAQUE) {                                                          \
                at = (uint16_t)q;                                                              \
            } else if (q) { /* BL_ADD: a carry out of a colour fills that colour */            \
                const uint32_t d = at, sum = q + d, carry = (sum ^ q ^ d) & 0x10820;           \
                at = (uint16_t)((sum - carry) | (carry - (carry >> 5)));                       \
            }                                                                                  \
        } else if (t & 15) { /* BL_ALPHA */                                                    \
            uint32_t m = (t & 15) * (uint32_t)(a >> 16) >> 11;                                 \
            m += m >> 4;                                                                       \
            const uint32_t q = (t >> 12) * (uint32_t)(r >> 16) >> 11 << 11 |                   \
                               (t >> 8 & 15) * (uint32_t)(g >> 16) >> 10 << 21 |               \
                               (t >> 4 & 15) * (uint32_t)(b >> 16) >> 11;                      \
            const uint32_t d = spread565(at);                                                  \
            const uint32_t o = ((d << 5) + (q - d) * m) >> 5 & 0x07e0f81f;                     \
            at = (uint16_t)(o | o >> 16);                                                      \
        }                                                                                      \
    } while (0)
    for (uint16_t* const end = c + (n & ~1); c != end; c += 2) {
        PIXEL(u0, v0, c[0]);
        PIXEL(u1, v1, c[1]);
        u0 += du, v0 += dv, u1 += du, v1 += dv;
        if (LIT) r += dr, g += dg, b += db;
        if (BLEND == BL_ALPHA) a += da;
    }
    if (n & 1) PIXEL(u0, v0, c[0]);
#undef PIXEL
}

// The same for five pixels and more, by the vector unit, for any mask. k: the
// constants of BL_ADD and BL_ALPHA, whose triangles have one colour.
INLINE void eights(uint16_t* restrict c, int n, uint32_t mask, const level_t* l, const piece_t* p, const uint16_t* k, const int BLEND) {
    const uint16_t* const texels = l->texels;
    const uint32_t vmask = l->vmask;
    const int      us = l->ushift, vs = l->vshift;
    uint32_t       u0 = p->u + p->ou, v0 = p->v + p->ov, u1 = p->u + p->du + (p->ou ^ p->xu), v1 = p->v + p->dv + (p->ov ^ p->xv);
    const uint32_t du = p->du * 2, dv = p->dv * 2;
    uint16_t t[SEG] __attribute__((aligned(16))), o[SEG] __attribute__((aligned(16)));
    for (uint16_t *at = t, *const end = t + n; at < end; at += 2) {  // one more when n is odd
        const uint32_t a = texels[(v0 >> vs & vmask) | u0 >> us], b = texels[(v1 >> vs & vmask) | u1 >> us];
        at[0] = (uint16_t)a, at[1] = (uint16_t)b;
        u0 += du, v0 += dv, u1 += du, v1 += dv;
    }
    if (BLEND == BL_ADD) {
        vec_add(o, t, c, k, n > 8);
    } else if (BLEND == BL_ALPHA) {
        vec_alpha(o, t, c, k, n > 8);
    } else {
        // One more, so that white stays white.
        const int dr = (p->dc[0] + 512) >> 10, dg = (p->dc[1] + 512) >> 10, db = (p->dc[2] + 512) >> 10;
        const int16_t light[9] = {(int16_t)((p->c[0] + 0x10000) >> 10), (int16_t)dr, (int16_t)((p->c[1] + 0x10000) >> 10), (int16_t)dg,
                                  (int16_t)((p->c[2] + 0x10000) >> 10), (int16_t)db, (int16_t)(dr * 8), (int16_t)(dg * 8), (int16_t)(db * 8)};
        vec_lit(o, t, light, n > 8);
    }
    const uint16_t* q = o;
    if (mask == (1u << n) - 1) {
        for (uint16_t* const end = c + (n & ~1); c != end; c += 2, q += 2) {
            const uint16_t a = q[0], b = q[1];
            c[0] = a, c[1] = b;
        }
        if (n & 1) *c = *q;
    } else {
        for (; mask; mask >>= 1, c++, q++) if (mask & 1) *c = *q;
    }
}

// The common cases, each a loop of its own. mask: the pixels that show.
INLINE uint32_t piece(uint16_t* restrict c, uint16_t* restrict z, const uint16_t* zv, uint32_t mask, int n,
                      const level_t* l, const piece_t* p, const int FMT, const int LIT, const int BLEND, const int ATEST, const int HOW) {
    if (HOW != HOW_FILTER && ATEST == AT_NONE && mask == (1u << n) - 1 &&
        ((FMT == FMT_565 && (BLEND == BL_OPAQUE || BLEND == BL_ADD)) || (FMT == FMT_4444 && BLEND == BL_ALPHA))) {
        pairs(c, n, l, p, FMT, LIT, BLEND, HOW == HOW_DITHER);
        return 0;
    }
    const bool ALPHA = BLEND == BL_ALPHA || BLEND == BL_GLOSS || BLEND == BL_UNDER || ATEST;
    int32_t  u = p->u, v = p->v;
    const int32_t du = p->du, dv = p->dv;
    int32_t  r = p->c[0], g = p->c[1], b = p->c[2], a = p->c[3];
    const int32_t dr = p->dc[0], dg = p->dc[1], db = p->dc[2], da = p->dc[3];
    int32_t ou = p->ou, ov = p->ov;
    const int32_t xu = p->xu, xv = p->xv;
    for (int i = 0; i < n; i++, mask >>= 1) {
        if (mask & 1) {
            int sr, sg, sb, sa = 255;
            uint32_t t = FMT == FMT_NONE ? 0 : HOW == HOW_FILTER ? fetch4(l, u, v, FMT)
                       : HOW == HOW_DITHER ? fetch(l, u + ou, v + ov) : fetch(l, u, v);
            if (FMT == FMT_4444 && BLEND == BL_ALPHA && !(HOW == HOW_FILTER ? t & 0xff : t & 15)) {
                goto next;  // clear
            }
            if (FMT == FMT_565 && !LIT && BLEND == BL_OPAQUE) {
                c[i] = (uint16_t)t;
                goto next;
            }
            if (HOW == HOW_FILTER && FMT == FMT_565) {
                sr = t >> 8 & 0xf8, sg = t >> 19 & 0xfc, sb = t << 3 & 0xf8;
            } else if (HOW == HOW_FILTER && FMT == FMT_4444) {
                sr = t >> 24, sg = t >> 8 & 255, sb = t >> 16 & 255, sa = t & 255;
                sr += sr >> 4, sg += sg >> 4, sb += sb >> 4, sa += sa >> 4;
            } else if (FMT == FMT_565) {
                sr = t >> 8 & 0xf8, sg = t >> 3 & 0xfc, sb = t << 3 & 0xf8;
            } else if (FMT == FMT_4444) {
                sr = (t >> 12) * 17, sg = (t >> 8 & 15) * 17, sb = (t >> 4 & 15) * 17, sa = (t & 15) * 17;
            } else {
                sr = sg = sb = 255;
            }
            if (LIT) {
                // +1/256: white times white stays white.
                sr = sr * ((r >> 16) + 1) >> 8, sg = sg * ((g >> 16) + 1) >> 8, sb = sb * ((b >> 16) + 1) >> 8;
                if (ALPHA) {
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
                } else if (BLEND == BL_DARK) {
                    r5 = r5 * (256 - sr) >> 8, g6 = g6 * (256 - sg) >> 8, b5 = b5 * (256 - sb) >> 8;
                } else if (BLEND == BL_LIGHT || BLEND == BL_TWICE || BLEND == BL_GLOSS) {
                    if (BLEND == BL_LIGHT) {
                        r5 += r5 * (sr + 1) >> 8, g6 += g6 * (sg + 1) >> 8, b5 += b5 * (sb + 1) >> 8;
                    } else if (BLEND == BL_TWICE) {
                        r5 = r5 * (sr + 1) >> 7, g6 = g6 * (sg + 1) >> 7, b5 = b5 * (sb + 1) >> 7;
                    } else {
                        sa += 1;
                        r5 = r5 * (sr + sa) >> 8, g6 = g6 * (sg + sa) >> 8, b5 = b5 * (sb + sa) >> 8;
                    }
                    if (r5 > 31) r5 = 31;
                    if (g6 > 63) g6 = 63;
                    if (b5 > 31) b5 = 31;
                } else {
                    if (BLEND == BL_UNDER) sa = 255 - sa;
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
        if (HOW == HOW_DITHER) ou ^= xu, ov ^= xv;
        if (LIT) {
            r += dr, g += dg, b += db;
            if (ALPHA) {
                a += da;
            }
        }
    }
    return 0;
}

#define PIECE_ARGS uint16_t *restrict c, uint16_t *restrict z, const uint16_t *zv, uint32_t mask, int n, const level_t *l, const piece_t *p
typedef uint32_t (*piece_fn)(PIECE_ARGS);
#define P(name, fmt, lit, blend, atest)                                                                              \
    static uint32_t name(PIECE_ARGS) { return piece(c, z, zv, mask, n, l, p, fmt, lit, blend, atest, HOW_PLAIN); }    \
    static uint32_t name##_d(PIECE_ARGS) { return piece(c, z, zv, mask, n, l, p, fmt, lit, blend, atest, HOW_DITHER); }
#define PF(name, fmt, lit, blend, atest) \
    P(name, fmt, lit, blend, atest)      \
    static uint32_t name##_f(PIECE_ARGS) { return piece(c, z, zv, mask, n, l, p, fmt, lit, blend, atest, HOW_FILTER); }
P(p_op_none, FMT_NONE, 1, BL_OPAQUE, AT_NONE)
P(p_op_565, FMT_565, 0, BL_OPAQUE, AT_NONE)
PF(p_op_565_lit, FMT_565, 1, BL_OPAQUE, AT_NONE)
PF(p_op_4444_lit, FMT_4444, 1, BL_OPAQUE, AT_NONE)
P(p_al_none, FMT_NONE, 1, BL_ALPHA, AT_NONE)
PF(p_al_565, FMT_565, 1, BL_ALPHA, AT_NONE)
PF(p_al_4444, FMT_4444, 1, BL_ALPHA, AT_NONE)
P(p_ad_none, FMT_NONE, 1, BL_ADD, AT_NONE)
PF(p_ad_565, FMT_565, 1, BL_ADD, AT_NONE)
PF(p_ad_4444, FMT_4444, 1, BL_ADD, AT_NONE)
P(p_fi_none, FMT_NONE, 1, BL_FILTER, AT_NONE)
PF(p_fi_565, FMT_565, 1, BL_FILTER, AT_NONE)
P(p_fi_4444, FMT_4444, 1, BL_FILTER, AT_NONE)
P(p_da_none, FMT_NONE, 1, BL_DARK, AT_NONE)
P(p_da_565, FMT_565, 1, BL_DARK, AT_NONE)
P(p_da_4444, FMT_4444, 1, BL_DARK, AT_NONE)
P(p_li_none, FMT_NONE, 1, BL_LIGHT, AT_NONE)
P(p_li_565, FMT_565, 1, BL_LIGHT, AT_NONE)
P(p_li_4444, FMT_4444, 1, BL_LIGHT, AT_NONE)
P(p_tw_none, FMT_NONE, 1, BL_TWICE, AT_NONE)
PF(p_tw_565, FMT_565, 1, BL_TWICE, AT_NONE)
P(p_tw_4444, FMT_4444, 1, BL_TWICE, AT_NONE)
P(p_gl_none, FMT_NONE, 1, BL_GLOSS, AT_NONE)
P(p_gl_565, FMT_565, 1, BL_GLOSS, AT_NONE)
PF(p_gl_4444, FMT_4444, 1, BL_GLOSS, AT_NONE)
P(p_un_none, FMT_NONE, 1, BL_UNDER, AT_NONE)
P(p_un_565, FMT_565, 1, BL_UNDER, AT_NONE)
PF(p_un_4444, FMT_4444, 1, BL_UNDER, AT_NONE)
P(p_ge80_4444, FMT_4444, 1, BL_OPAQUE, AT_GE80)
P(p_gt0_4444, FMT_4444, 1, BL_OPAQUE, AT_GT0)

// [blend][format][how]; NULL: piece_slow() does it.
#define D(name) {name, name##_d, NULL}
#define DF(name) {name, name##_d, name##_f}
static const piece_fn pieces[BL_GENERIC][3][3] = {
    {D(p_op_none), DF(p_op_565_lit), DF(p_op_4444_lit)},
    {D(p_al_none), DF(p_al_565), DF(p_al_4444)},
    {D(p_ad_none), DF(p_ad_565), DF(p_ad_4444)},
    {D(p_fi_none), DF(p_fi_565), D(p_fi_4444)},
    {D(p_da_none), D(p_da_565), D(p_da_4444)},
    {D(p_li_none), D(p_li_565), D(p_li_4444)},
    {D(p_tw_none), DF(p_tw_565), D(p_tw_4444)},
    {D(p_gl_none), D(p_gl_565), DF(p_gl_4444)},
    {D(p_un_none), D(p_un_565), DF(p_un_4444)},
};
static const piece_fn piece_565[3] = D(p_op_565), piece_ge80[3] = D(p_ge80_4444), piece_gt0[3] = D(p_gt0_4444);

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

static __attribute__((noinline)) void piece_slow(uint16_t* c, uint16_t* z, const uint16_t* zv, uint32_t mask, int n, const state_t* st,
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

// What the pixels of a triangle need. Made when the first one shows: most
// triangles are hidden in most bands.
typedef struct {
    plane_t  su, sv, lu, lv, col[4];
    int32_t  c0[4];     // the colour, when all corners have the same
    int32_t  dcol[4];   // the colour's change from pixel to pixel
    int32_t  du, dv;    // the texture's, when affine
    uint32_t ulimit, vlimit;  // clamped textures: the fast loops read below these
    level_t  level;
    float    lod;
    int      now, max_level, how;
    bool     ready, affine, flat, light, slow, clamp, filter;
    uint16_t vec[12];         // eights()'s constants
    const piece_fn* fn;
} look_t;

INLINE void set_level(look_t* k, const tex_t* t, float w) {
    // log2 of the area, rounded, halved.
    int n = ((int)(float_bits(k->lod * w * w * w * 2.f) >> 23) - 127) >> 1;
    // Texels larger than pixels: take neighbours in turn, as Unreal's software
    // renderer did, instead of filtering.
    if (!k->filter) k->how = n < 0 ? HOW_DITHER : HOW_PLAIN;
    n = n < 0 ? 0 : n > k->max_level ? k->max_level : n;
    if (n != k->now) {
        k->now = n;
        const int lw = t->lw > n ? t->lw - n : 0, lh = t->lh > n ? t->lh - n : 0;
        k->level.texels = t->data + t->offset[n];
        k->level.ushift = lw ? 32 - lw : 31, k->level.umask = (1u << lw) - 1;
        k->level.vshift = 16 + n - lw, k->level.vmask = ((1u << lh) - 1) << lw;
    }
}

static __attribute__((noinline)) void set_up(look_t* k, const frame_t* f, const tri_t* t, const state_t* st,
                                             const pos_t* P0, const pos_t* P1, const pos_t* P2, float inv) {
    const float x10 = P1->x - P0->x, y10 = P1->y - P0->y, x20 = P2->x - P0->x, y20 = P2->y - P0->y;
    const attr_t* A0 = &f->attr[st->attr + t->v[0]];
    const attr_t* A1 = &f->attr[st->attr + t->v[1]];
    const attr_t* A2 = &f->attr[st->attr + t->v[2]];
    const tex_t* const t0 = st->tex0 ? &st->t0 : NULL;
    const tex_t* const t1 = st->env1 ? &st->t1 : NULL;
    const bool late_z = st->atest != AT_NONE;

    k->ready = true, k->now = -1, k->how = HOW_PLAIN, k->max_level = 0, k->lod = 0.f;
    k->clamp = k->filter = false;
    k->light = st->env1 == ENV_LIGHTMAP;
    const float w0 = 1.f / P0->iw, w1 = 1.f / P1->iw, w2 = 1.f / P2->iw;
    float wmin = w0 < w1 ? w0 : w1, wmax = w0 < w1 ? w1 : w0;
    if (w2 < wmin) wmin = w2;
    if (w2 > wmax) wmax = w2;
    k->affine = wmax < wmin * 1.02f;
    const float k0 = k->affine ? 1.f : P0->iw, k1 = k->affine ? 1.f : P1->iw, k2 = k->affine ? 1.f : P2->iw;
    if (t0) {
        const float W = (float)(65536 << t0->lw), H = (float)(65536 << t0->lh);
        float so = 0.f, to = 0.f;
        // Menus and the status bar are filtered. Smoke and blood have no
        // smaller levels either, but there nobody sees the difference.
        k->filter = !st->ztest && !t0->mipped && t0->linear && k->affine;
        if (t0->clamp) {
            k->clamp = true;
            k->ulimit = (65536u << t0->lw) - (k->filter ? 65536 : 0);
            k->vlimit = (65536u << t0->lh) - (k->filter ? 65536 : 0);
        } else {
            so = floorf(fminf(A0->s, fminf(A1->s, A2->s))), to = floorf(fminf(A0->t, fminf(A1->t, A2->t)));
        }
        const float s0 = (A0->s - so) * W, s1 = (A1->s - so) * W, s2 = (A2->s - so) * W;
        const float q0 = (A0->t - to) * H, q1 = (A1->t - to) * H, q2 = (A2->t - to) * H;
        plane(&k->su, s0 * k0, s1 * k1, s2 * k2, x10, y10, x20, y20, inv);
        plane(&k->sv, q0 * k0, q1 * k1, q2 * k2, x10, y10, x20, y20, inv);
        k->du = to_int(k->su.dx), k->dv = to_int(k->sv.dx);
        // Texels of level 0 in one pixel: their area in the texture
        // over that on the screen, which goes with w to the third.
        const float ta = ((s1 - s0) * (q2 - q0) - (s2 - s0) * (q1 - q0)) * (1.f / 4294967296.f);
        k->lod = fabsf(ta * inv) * (P0->iw * P1->iw * P2->iw);
        k->max_level = t0->mipped ? t0->levels - 1 : 0;
        if (k->filter) k->how = HOW_FILTER;
        set_level(k, t0, w0);  // an affine triangle keeps it
    } else {
        k->su = k->sv = (plane_t){0}, k->du = k->dv = 0;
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
        plane(&k->lu, (B0->s - so) * W * k0, (B1->s - so) * W * k1, (B2->s - so) * W * k2, x10, y10, x20, y20, inv);
        plane(&k->lv, (B0->t - to) * H * k0, (B1->t - to) * H * k1, (B2->t - to) * H * k2, x10, y10, x20, y20, inv);
    }
    k->flat = A0->rgba == A1->rgba && A1->rgba == A2->rgba;
    for (int i = 0; i < 4; i++) {
        const int s = i * 8;
        k->c0[i] = (int32_t)(A0->rgba >> s & 255) << 16;
        if (k->flat) {
            k->dcol[i] = 0;
            k->col[i]  = (plane_t){(float)(A0->rgba >> s & 255), 0.f, 0.f};
        } else {
            plane(&k->col[i], (float)(A0->rgba >> s & 255), (float)(A1->rgba >> s & 255),
                  (float)(A2->rgba >> s & 255), x10, y10, x20, y20, inv);
            k->dcol[i] = to_int(k->col[i].dx * 65536.f);
        }
    }
    if (k->flat && st->blend == BL_ADD) {
        vec_add_k(k->vec, (k->c0[0] >> 16) + 1, (k->c0[1] >> 16) + 1, (k->c0[2] >> 16) + 1);
    } else if (k->flat && st->blend == BL_ALPHA) {
        vec_alpha_k(k->vec, (k->c0[0] >> 16) + 1, (k->c0[1] >> 16) + 1, (k->c0[2] >> 16) + 1, (k->c0[3] >> 16) + 1);
    }
    k->slow = st->blend == BL_GENERIC || st->env1 > ENV_LIGHTMAP ||
              (late_z && (st->blend != BL_OPAQUE || !t0 || t0->fmt != FMT_4444 || st->atest == AT_LT80 || k->filter));
    if (k->slow) {
        return;
    }
    if (late_z) {
        k->fn = st->atest == AT_GE80 ? piece_ge80 : piece_gt0;
    } else if (k->flat && A0->rgba == 0xffffffffu && !k->light && st->blend == BL_OPAQUE && t0 && t0->fmt == FMT_565 && !k->filter) {
        k->fn = piece_565;
    } else {
        k->fn = pieces[st->blend][t0 ? t0->fmt : 0];
        if (k->filter && !k->fn[HOW_FILTER]) k->slow = true;
    }
}

// One piece of a triangle that no fast loop can draw. dx, dy: its first
// pixel's place from the first corner; iw: 1/w over the triangle.
static __attribute__((noinline)) void draw_slow(uint16_t* c, uint16_t* z, const uint16_t* zv, uint32_t mask, int n,
                                                const state_t* st, const look_t* k, const plane_t* iw, float dx, float dy) {
    piece_t p = {0};
    slow_t  sl = {.level = k->now < 0 ? 0 : k->now, .filter = k->filter};
    int32_t end[2][8] = {0};
    for (int e = 0; e < 2; e++) {
        const float x = dx + (e ? n - 1 : 0);
#define AT(pl) ((pl).v + dy * (pl).dy + x * (pl).dx)
        const float w = k->affine ? 1.f : 1.f / AT(*iw);
        for (int i = 0; i < 4; i++) end[e][i] = colour_fix(AT(k->col[i]));
        if (st->tex0) end[e][4] = to_int(AT(k->su) * w), end[e][5] = to_int(AT(k->sv) * w);
        if (st->env1) end[e][6] = to_int(AT(k->lu) * w), end[e][7] = to_int(AT(k->lv) * w);
#undef AT
        if (k->light) light_at(&st->t1, end[e][6], end[e][7], end[e]);
    }
    const float part_of = part[n - 1];
#define STEP(i) to_int((float)(end[1][i] - end[0][i]) * part_of)
    for (int i = 0; i < 4; i++) p.c[i] = end[0][i], p.dc[i] = STEP(i);
    p.u = end[0][4], p.v = end[0][5], p.du = STEP(4), p.dv = STEP(5);
    sl.u1 = end[0][6], sl.v1 = end[0][7], sl.du1 = STEP(6), sl.dv1 = STEP(7);
#undef STEP
    piece_slow(c, z, zv, mask, n, st, &p, &sl);
}

// The depth test of a piece: the pixels that show. Writes the depth, or with
// late the new values to zv for the pixel loop to write. All ways to get to a
// depth give the same value for the same triangle: EQUAL needs that.
INLINE uint32_t depth_test(uint16_t* restrict z, uint16_t* restrict zv, int n, float d, float dd, const bool test,
                           const bool equal, const bool write, const bool late) {
    const uint32_t first = float_bits(d), last = float_bits(d + dd * (float)(n - 1));
    const uint32_t stop = 1u << n;
    uint32_t       m = 0;
    if (first >> 23 == last >> 23 && first >= DEPTH_BIAS && first < DEPTH_BIAS + (16u << 23)) {
        // The usual case. With one exponent the bits of the float are linear too.
        const union { uint32_t u; float f; } unit = {(2u * 127 + 23 - (first >> 23)) << 23};
        int32_t       v = (int32_t)(first - DEPTH_BIAS);
        const int32_t dv = to_int(dd * unit.f);
        if (test && !equal && !late) {
            if (write) {
                for (uint32_t bit = 1; bit != stop; bit <<= 1, v += dv, z++) {
                    const int q = v >> 11;
                    if (q >= *z) *z = (uint16_t)q, m |= bit;
                }
            } else {
                for (uint32_t bit = 1; bit != stop; bit <<= 1, v += dv, z++) {
                    if (v >> 11 >= *z) m |= bit;
                }
            }
            return m;
        }
        for (int i = 0; i < n; i++, v += dv) zv[i] = (uint16_t)(v >> 11);
    } else {
        for (int i = 0; i < n; i++, d += dd) zv[i] = (uint16_t)depth16(d);
    }
    for (int i = 0; i < n; i++) m |= (uint32_t)(!test || (equal ? zv[i] == z[i] : zv[i] >= z[i])) << i;
    if (write && !late) {
        for (int i = 0; i < n; i++) if (m >> i & 1) z[i] = zv[i];
    }
    return m;
}

// The kinds of triangle that make up most of a picture: each gets its own
// copy of the loops below, without the tests that can't apply. All have a
// depth test and a first texture; that of the opaque ones repeats.
enum {
    KIND_ANY,
    KIND_WORLD,  // opaque 565 times a light map
    KIND_MODEL,  // opaque 565 times the vertex colour
    KIND_ALPHA,  // 4444 over the picture, writes no depth
    KIND_ADD,    // 565 added to the picture, writes no depth
};

int sgl_kind_of(const state_t* st) {
    const tex_t* t = &st->t0;
    if (st->cmd != CMD_TRIS || !st->ztest || st->zequal || st->atest != AT_NONE || !st->tex0) {
        return KIND_ANY;
    }
    if (st->blend == BL_OPAQUE && st->zwrite && t->fmt == FMT_565 && !t->clamp) {
        return st->env1 == ENV_LIGHTMAP ? KIND_WORLD : st->env1 == ENV_OFF ? KIND_MODEL : KIND_ANY;
    }
    if (st->env1 != ENV_OFF || st->zwrite) return KIND_ANY;
    if (st->blend == BL_ALPHA && t->fmt == FMT_4444) return KIND_ALPHA;
    if (st->blend == BL_ADD && t->fmt == FMT_565) return KIND_ADD;
    return KIND_ANY;
}

INLINE uint32_t draw_tri(const frame_t* f, const tri_t* t, const state_t* st, int y0, int y1, const band_t* band,
                         const int KIND) {
    const bool ANY = KIND == KIND_ANY;
    const pos_t* P0 = &f->pos[st->pos + t->v[0]];
    const pos_t* P1 = &f->pos[st->pos + t->v[1]];
    const pos_t* P2 = &f->pos[st->pos + t->v[2]];
    const int band_y = y0;
    if (y0 < st->sy0) y0 = st->sy0;
    if (y1 > st->sy1) y1 = st->sy1;

    // Corners from top to bottom, for the edges.
    const pos_t *a = P0, *b = P1, *c = P2, *q;
    if (b->y < a->y) q = a, a = b, b = q;
    if (c->y < b->y) q = b, b = c, c = q;
    if (b->y < a->y) q = a, a = b, b = q;
    int top = ceil_int(a->y - .5f), bottom = ceil_int(c->y - .5f);
    const int mid = ceil_int(b->y - .5f);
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
    const float ax = a->x, ay = a->y, bx = b->x, by = b->y, px = P0->x - .5f, py = P0->y;

    plane_t iw;
    plane(&iw, P0->iw, P1->iw, P2->iw, x10, y10, x20, y20, inv);

    look_t k;
    k.ready = false;
    uint32_t pixels = 0;
    const tex_t* const t0 = !ANY || st->tex0 ? &st->t0 : NULL;
    const tex_t* const t1 = &st->t1;
    // The state, where writes of pixels can't change it.
    const bool  ztest = ANY ? st->ztest : true, zequal = ANY && st->zequal, late_z = ANY && st->atest != AT_NONE;
    const bool  zwrite = ANY ? st->zwrite : KIND == KIND_WORLD || KIND == KIND_MODEL;
    const bool  depth = ztest || zwrite;
    const float zscale = st->zscale, dd = iw.dx * zscale;
    const int   sx0 = st->sx0, sx1 = st->sx1;
    const int   pitch = sgl_w;
    uint16_t*   crow = band->colour + (top - band_y) * pitch;
    uint16_t*   zrow = band->depth + (top - band_y) * pitch;

    bool        light = false, filter = false;  // known for a KIND, see set_up() for the others

    for (int y = top; y < bottom; y++, crow += pitch, zrow += pitch) {
        const float yc = y + .5f;
        const float xl = ax + (yc - ay) * ac;
        const float xs = y < mid ? ax + (yc - ay) * ab : bx + (yc - by) * bc;
        int x0 = ceil_int((mid_right ? xl : xs) - .5f), x1 = ceil_int((mid_right ? xs : xl) - .5f);
        if (x0 < sx0) x0 = sx0;
        if (x1 > sx1) x1 = sx1;
        if (x0 >= x1) {
            continue;
        }
        const float dy = yc - py;
        const float iw_row = iw.v + dy * iw.dy;
        bool    have_row = false, have_end = false;
        float   su = 0.f, sv = 0.f, lu = 0.f, lv = 0.f, w = 1.f;
        piece_t p;
        int32_t eu = 0, ev = 0, ec[4];

        for (int x = x0; x < x1; x += SEG) {
            const int   n = x1 - x < SEG ? x1 - x : SEG;
            const float dx = (float)x - px;
            uint32_t    mask = (1u << n) - 1;
            uint16_t    zv[SEG];
            if (depth) {
                const float d = (iw_row + dx * iw.dx) * zscale;
                mask = depth_test(zrow + x, zv, n, d, dd, ztest, zequal, zwrite, late_z);
                if (!mask) {
                    have_end = false;
                    continue;
                }
            }
            pixels += __builtin_popcount(mask);

            if (!k.ready) {
                set_up(&k, f, t, st, P0, P1, P2, inv);
                light = ANY ? k.light : KIND == KIND_WORLD, filter = ANY && k.filter;
            }
            uint16_t* const zlate = late_z && zwrite ? zrow + x : NULL;
            if (ANY && k.slow) {
                draw_slow(crow + x, zlate, zv, mask, n, st, &k, &iw, dx, dy);
                continue;
            }
            if (!have_row) {
                have_row = true;
                if (t0) su = k.su.v + dy * k.su.dy, sv = k.sv.v + dy * k.sv.dy;
                if (light) lu = k.lu.v + dy * k.lu.dy, lv = k.lv.v + dy * k.lv.dy;
            }

            const bool more = n == SEG && x + SEG < x1;
            const int  steps = more ? SEG : n - 1;

// The light at a pixel: the light map there times the colour.
#define LIGHT(ddx, W, C)                                                                                   \
    do {                                                                                                   \
        if (k.flat) memcpy(C, k.c0, sizeof k.c0);                                                          \
        else for (int i = 0; i < 4; i++) C[i] = colour_fix(k.col[i].v + dy * k.col[i].dy + (ddx) * k.col[i].dx); \
        light_at(t1, to_int((lu + (ddx) * k.lu.dx) * (W)), to_int((lv + (ddx) * k.lv.dx) * (W)), C);          \
    } while (0)

            // The piece's first pixel, unless the last piece ended there.
            if (have_end) {
                p.u = eu, p.v = ev;
                if (light) memcpy(p.c, ec, sizeof p.c);
            } else {
                if (!k.affine) w = 1.f / (iw_row + dx * iw.dx);
                if (t0) p.u = to_int((su + dx * k.su.dx) * w), p.v = to_int((sv + dx * k.sv.dx) * w);
                if (light) LIGHT(dx, w, p.c);
            }
            if (!light) {
                // Linear on the screen; the centre of a pixel is never outside.
                if (k.flat) {
                    memcpy(p.c, k.c0, sizeof p.c);
                } else {
                    for (int i = 0; i < 4; i++) p.c[i] = colour_fix(k.col[i].v + dy * k.col[i].dy + dx * k.col[i].dx);
                }
                memcpy(p.dc, k.dcol, sizeof p.dc);
            }
            // Its last pixel, or the first one of the next piece. A short
            // piece goes on as it starts, with the light of its first pixel.
            have_end = more;
            if (steps < 4) {
                if (k.affine || !t0) {
                    p.du = k.du, p.dv = k.dv;
                } else {
                    p.du = to_int((k.su.dx - (float)p.u * iw.dx) * w), p.dv = to_int((k.sv.dx - (float)p.v * iw.dx) * w);
                }
                if (light) memset(p.dc, 0, sizeof p.dc);
            } else {
                const float ex = dx + (float)steps;
                if (!k.affine) w = 1.f / (iw_row + ex * iw.dx);
                if (k.affine || !t0) {
                    p.du = k.du, p.dv = k.dv;
                    eu = p.u + k.du * SEG, ev = p.v + k.dv * SEG;
                } else {
                    eu = to_int((su + ex * k.su.dx) * w), ev = to_int((sv + ex * k.sv.dx) * w);
                    if (more) {
                        p.du = (eu - p.u) >> 4, p.dv = (ev - p.v) >> 4;
                    } else {
                        p.du = to_int((float)(eu - p.u) * part[steps]), p.dv = to_int((float)(ev - p.v) * part[steps]);
                    }
                }
                if (light) {
                    LIGHT(ex, w, ec);
                    if (more) {
                        for (int i = 0; i < 4; i++) p.dc[i] = (ec[i] - p.c[i]) >> 4;
                    } else {
                        for (int i = 0; i < 4; i++) p.dc[i] = (int32_t)((int64_t)(ec[i] - p.c[i]) * recip[steps] >> 32);
                    }
                }
            }
#undef LIGHT
            if (t0) {
                if (!k.affine) set_level(&k, t0, w);
                const int32_t bias = filter ? 0x8000 : 0;
                if ((ANY || KIND == KIND_ALPHA || KIND == KIND_ADD) && k.clamp) {
                    const int32_t u = p.u - bias, v = p.v - bias;
                    if ((uint32_t)u >= k.ulimit || (uint32_t)(u + p.du * (n - 1)) >= k.ulimit ||
                        (uint32_t)v >= k.vlimit || (uint32_t)(v + p.dv * (n - 1)) >= k.vlimit) {
                        draw_slow(crow + x, zlate, zv, mask, n, st, &k, &iw, dx, dy);
                        continue;
                    }
                }
                if (filter) {
                    p.u -= bias, p.v -= bias;
                } else if (k.how != HOW_DITHER) {
                    p.ou = p.ov = p.xu = p.xv = 0;
                } else {
                    static const int32_t du[2][2] = {{-0x4000, 0}, {0x4000, -0x8000}};
                    static const int32_t dv[2][2] = {{-0x8000, 0x4000}, {0, -0x4000}};
                    p.ou = du[y & 1][x & 1], p.xu = p.ou ^ du[y & 1][~x & 1];
                    p.ov = dv[y & 1][x & 1], p.xv = p.ov ^ dv[y & 1][~x & 1];
                }
                if (!filter) {  // the texture's width to 2^32
                    const int up = k.level.umask ? 16 - t0->lw : 31;
                    p.u <<= up, p.du <<= up, p.ou <<= up, p.xu <<= up;
                    if (up == 31) p.u = p.du = p.ou = p.xu = 0;
                }
            }
            const int fmt = KIND == KIND_ALPHA ? FMT_4444 : FMT_565;
            const int blend = KIND == KIND_ALPHA ? BL_ALPHA : KIND == KIND_ADD ? BL_ADD : BL_OPAQUE;
            if (!ANY && n > 4 && (blend == BL_OPAQUE || k.flat)) {
                const piece_t q = p;
                eights(crow + x, n, mask, &k.level, &q, k.vec, blend);
            } else if (!ANY && mask == (1u << n) - 1) {
                pairs(crow + x, n, &k.level, &p, fmt, 1, blend, 1);
            } else {
                const piece_t q = p;  // p stays in registers
                k.fn[k.how](crow + x, zlate, zv, mask, n, &k.level, &q);
            }
        }
    }
    return pixels;
}

#define KIND_FN(name, kind)                                                                                         \
    static __attribute__((noinline)) uint32_t name(const frame_t* f, const tri_t* t, const state_t* st, int y0, int y1, \
                                                   const band_t* band) {                                                \
        return draw_tri(f, t, st, y0, y1, band, kind);                                                                  \
    }
KIND_FN(draw_any, KIND_ANY)
KIND_FN(draw_world, KIND_WORLD)
KIND_FN(draw_model, KIND_MODEL)
KIND_FN(draw_alpha, KIND_ALPHA)
KIND_FN(draw_add, KIND_ADD)

static inline void put(frame_t* f, uint32_t* at, uint32_t i) {
    for (int b = f->tris[i].band0; b <= f->tris[i].band1; b++) {
        f->refs[at[b]++] = (uint16_t)i;
    }
}

void sgl_bin(frame_t* f) {
    const int bands = (sgl_h + SGL_BAND_ROWS - 1) / SGL_BAND_ROWS;
    uint32_t  at[MAX_BANDS], n = 0;
    for (int i = 0; i < bands; i++) {
        f->first[i] = at[i] = n;
        n += f->count[i];
    }
    f->first[bands] = n;
    for (uint32_t i = 0; i < f->ntris;) {
        if (f->tris[i].barrier) {
            put(f, at, i++);
            continue;
        }
        // A run of triangles with a depth test: the opaque ones by nearness,
        // each list in the order it came in, then the others in their turn.
        uint16_t head[SGL_NEAR + 1], tail[SGL_NEAR + 1];
        memset(head, 0xff, sizeof head);
        uint32_t end = i;
        for (; end < f->ntris && !f->tris[end].barrier; end++) {
            const int k = f->tris[end].near;
            if (head[k] == 0xffff) head[k] = (uint16_t)end;
            else f->next[tail[k]] = (uint16_t)end;
            tail[k] = (uint16_t)end;
            f->next[end] = 0xffff;
        }
        for (int k = SGL_NEAR; k >= 0; k--) {
            for (uint32_t t = head[k]; t != 0xffff; t = f->next[t]) put(f, at, t);
        }
        i = end;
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
        static uint32_t (*const draw[])(const frame_t*, const tri_t*, const state_t*, int, int, const band_t*) = {
            draw_any, draw_world, draw_model, draw_alpha, draw_add};
        pixels += draw[st->kind](f, t, st, y0, y1, out);
    }
    memcpy(f->picture + y0 * sgl_w, out->colour, bytes);
    return pixels;
}
