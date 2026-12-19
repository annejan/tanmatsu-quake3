// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Eight pixels at a time with the ESP32-P4's vector instructions (PIE), and
// the same in C: the PC build draws with it, and sgl_vec_test() compares the
// two on the badge. All buffers have 16 pixels and are aligned to 16 bytes,
// but for d, the picture. two: pixels 8 to 15 as well.
//
// Light is 16384 for a colour as it is (VEC_ONE), a shift of 14 in the product.

#pragma once
#include <stdint.h>

#if defined(__riscv) && !defined(__XTENSA__)
#define SGL_PIE 1
#endif

#define VEC_ONE 16384

// 565 times a light that changes from pixel to pixel.
// l: r, dr, g, dg, b, db, then 8 dr, 8 dg, 8 db.
static inline void vec_lit_c(uint16_t* out, const uint16_t* t, const int16_t* l, int two) {
    for (int i = 0; i < (two ? 16 : 8); i++) {
        const uint32_t r = (uint16_t)(l[0] + i * l[1]), g = (uint16_t)(l[2] + i * l[3]), b = (uint16_t)(l[4] + i * l[5]);
        out[i] = (uint16_t)(((t[i] & 0xf800) * r >> 14 & 0xf800) | ((t[i] & 0x7e0) * g >> 14 & 0x7e0) | (t[i] & 31) * b >> 14);
    }
}

// 565 times one light, added to the picture. k: 0xf800, r, 0x7e0, g, 0x1f, b.
static inline void vec_add_c(uint16_t* out, const uint16_t* t, const uint16_t* d, const uint16_t* k, int two) {
    for (int i = 0; i < (two ? 16 : 8); i++) {
        uint32_t r = ((uint32_t)(t[i] & 0xf800) * k[1] >> 14) + (d[i] & 0xf800);
        uint32_t g = ((uint32_t)(t[i] & 0x7e0) * k[3] >> 14) + (d[i] & 0x7e0);
        uint32_t b = ((uint32_t)(t[i] & 31) * k[5] >> 14) + (d[i] & 31);
        out[i] = (uint16_t)(((r > 0xffff ? 0xffff : r) & 0xf800) | ((g > 0x7e0 ? 0x7e0 : g) & 0x7e0) | (b > 31 ? 31 : b));
    }
}

// 4444 times one light over the picture. k: see vec_alpha_k().
static inline void vec_alpha_c(uint16_t* out, const uint16_t* t, const uint16_t* d, const uint16_t* k, int two) {
    for (int i = 0; i < (two ? 16 : 8); i++) {
        const int qr = (uint32_t)(t[i] & 0xf000) * k[1] >> 14, qg = (uint32_t)(t[i] & 0xf00) * k[3] >> 14;
        const int qb = (uint32_t)(t[i] & 0xf0) * k[5] >> 14, m = (uint32_t)(t[i] & 15) * k[7] >> 14;
        const int dr = d[i] & 0xf800, dg = d[i] & 0x7e0, db = d[i] & 31;
        const int r = (dr * (32 - m) >> 5) + (qr * m >> 5), g = dg + ((qg - dg) * m >> 5), b = db + ((qb - db) * m >> 5);
        out[i] = (uint16_t)((r & 0xf800) | (g & 0x7e0) | b);
    }
}

// The constants for a light of 0..256 a colour.
static inline void vec_add_k(uint16_t k[6], int r, int g, int b) {
    k[0] = 0xf800, k[1] = (uint16_t)(r * 64), k[2] = 0x7e0, k[3] = (uint16_t)(g * 64), k[4] = 0x1f, k[5] = (uint16_t)(b * 64);
}
static inline void vec_alpha_k(uint16_t k[12], int r, int g, int b, int a) {
    // 15 becomes 31.99 or 63.99 in its place, and 32 for alpha.
    k[0] = 0xf000, k[1] = (uint16_t)(r * 17476 >> 8), k[2] = 0x0f00, k[3] = (uint16_t)(g * 8734 >> 8);
    k[4] = 0x00f0, k[5] = (uint16_t)(b * 2184 >> 8), k[6] = 0x000f, k[7] = (uint16_t)((a * 34953 + 255) >> 8);
    k[8] = 0x1f, k[9] = 0x7e0, k[10] = 32, k[11] = 0xf800;
}

#if SGL_PIE
// q0 to q7 belong to no compiler: each function is one block of assembly. The
// instructions take addresses in x8 to x15 only: constraint "cr".

static inline __attribute__((always_inline)) void vec_lit_p(uint16_t* out, const uint16_t* t, const int16_t* l, int two) {
    static const uint16_t table[11] __attribute__((aligned(16))) = {0, 1, 2, 3, 4, 5, 6, 7, 0xf800, 0x7e0, 0x1f};
    const uint16_t* m = table;
    int sar = 0;
#define LIT8                                                                                    \
    "esp.vld.128.ip q0, %[t], 16\n"                                                             \
    "esp.vldbc.16.ip q7, %[m], 2\n esp.andq q4, q0, q7\n esp.vmul.u16 q4, q4, q1\n esp.andq q4, q4, q7\n" \
    "esp.vldbc.16.ip q7, %[m], 2\n esp.andq q5, q0, q7\n esp.vmul.u16 q5, q5, q2\n esp.andq q5, q5, q7\n" \
    "esp.vldbc.16.ip q7, %[m], -4\n esp.andq q6, q0, q7\n esp.vmul.u16 q6, q6, q3\n"              \
    "esp.orq q4, q4, q5\n esp.orq q4, q4, q6\n esp.vst.128.ip q4, %[out], 16\n"
    __asm__ volatile(
        "esp.movx.w.sar %[sar]\n"
        "esp.vld.128.ip q7, %[m], 16\n"
        "esp.vldbc.16.ip q1, %[l], 2\n esp.vldbc.16.ip q4, %[l], 2\n"
        "esp.vldbc.16.ip q2, %[l], 2\n esp.vldbc.16.ip q5, %[l], 2\n"
        "esp.vldbc.16.ip q3, %[l], 2\n esp.vldbc.16.ip q6, %[l], 2\n"
        "esp.vmul.s16 q4, q4, q7\n esp.vmul.s16 q5, q5, q7\n esp.vmul.s16 q6, q6, q7\n"
        "esp.vadd.s16 q1, q1, q4\n esp.vadd.s16 q2, q2, q5\n esp.vadd.s16 q3, q3, q6\n"
        "li %[sar], 14\n esp.movx.w.sar %[sar]\n"
        LIT8
        "beqz %[two], 1f\n"
        "esp.vldbc.16.ip q4, %[l], 2\n esp.vldbc.16.ip q5, %[l], 2\n esp.vldbc.16.ip q6, %[l], 2\n"
        "esp.vadd.s16 q1, q1, q4\n esp.vadd.s16 q2, q2, q5\n esp.vadd.s16 q3, q3, q6\n"
        LIT8
        "1:\n"
        : [out] "+cr"(out), [t] "+cr"(t), [l] "+cr"(l), [m] "+cr"(m), [sar] "+cr"(sar)
        : [two] "r"(two) : "memory");
#undef LIT8
}

static inline __attribute__((always_inline)) void vec_add_p(uint16_t* out, const uint16_t* t, const uint16_t* d, const uint16_t* k, int two) {
#define ADD8                                                                                    \
    "esp.vld.128.ip q0, %[t], 16\n"                                                             \
    "esp.ld.128.usar.ip q5, %[d], 16\n esp.vld.128.ip q6, %[d], 0\n esp.src.q q1, q5, q6\n"        \
    "esp.vldbc.16.ip q7, %[k], 2\n esp.vldbc.16.ip q6, %[k], 2\n"                                \
    "esp.andq q2, q0, q7\n esp.vmul.u16 q2, q2, q6\n esp.andq q3, q1, q7\n esp.vadd.u16 q2, q2, q3\n esp.andq q2, q2, q7\n" \
    "esp.vldbc.16.ip q7, %[k], 2\n esp.vldbc.16.ip q6, %[k], 2\n"                                \
    "esp.andq q4, q0, q7\n esp.vmul.u16 q4, q4, q6\n esp.andq q3, q1, q7\n esp.vadd.u16 q4, q4, q3\n esp.vmin.u16 q4, q4, q7\n" \
    "esp.andq q4, q4, q7\n esp.orq q2, q2, q4\n"                                                 \
    "esp.vldbc.16.ip q7, %[k], 2\n esp.vldbc.16.ip q6, %[k], -10\n"                              \
    "esp.andq q4, q0, q7\n esp.vmul.u16 q4, q4, q6\n esp.andq q3, q1, q7\n esp.vadd.u16 q4, q4, q3\n esp.vmin.u16 q4, q4, q7\n" \
    "esp.orq q2, q2, q4\n esp.vst.128.ip q2, %[out], 16\n"
    __asm__ volatile(
        "esp.movx.w.sar %[sar]\n"
        ADD8 "beqz %[two], 1f\n" ADD8 "1:\n"
        : [out] "+cr"(out), [t] "+cr"(t), [d] "+cr"(d), [k] "+cr"(k) : [sar] "cr"(14), [two] "r"(two) : "memory");
#undef ADD8
}

static inline __attribute__((always_inline)) void vec_alpha_p(uint16_t* out, const uint16_t* t, const uint16_t* d, const uint16_t* k, int two) {
#define Q8(q) "esp.vldbc.16.ip q7, %[k], 2\n esp.andq " q ", q0, q7\n esp.vldbc.16.ip q7, %[k], 2\n esp.vmul.u16 " q ", " q ", q7\n"
#define ALPHA8                                                                                  \
    "esp.movx.w.sar %[s14]\n esp.vld.128.ip q0, %[t], 16\n"                                      \
    Q8("q1") Q8("q2") Q8("q3") Q8("q4")                                                         \
    "esp.movx.w.sar %[s5]\n"                                                                    \
    "esp.ld.128.usar.ip q5, %[d], 16\n esp.vld.128.ip q6, %[d], 0\n esp.src.q q0, q5, q6\n"        \
    "esp.vldbc.16.ip q7, %[k], 2\n esp.andq q5, q0, q7\n"                                        \
    "esp.vsub.s16 q3, q3, q5\n esp.vmul.s16 q3, q3, q4\n esp.vadd.s16 q3, q3, q5\n"               \
    "esp.vldbc.16.ip q7, %[k], 2\n esp.andq q5, q0, q7\n"                                        \
    "esp.vsub.s16 q2, q2, q5\n esp.vmul.s16 q2, q2, q4\n esp.vadd.s16 q2, q2, q5\n esp.andq q2, q2, q7\n esp.orq q3, q3, q2\n" \
    "esp.vldbc.16.ip q7, %[k], 2\n esp.vsub.s16 q5, q7, q4\n"                                    \
    "esp.vldbc.16.ip q7, %[k], -22\n esp.andq q0, q0, q7\n"                                      \
    "esp.vmul.u16 q0, q0, q5\n esp.vmul.u16 q1, q1, q4\n esp.vadd.u16 q0, q0, q1\n esp.andq q0, q0, q7\n esp.orq q3, q3, q0\n" \
    "esp.vst.128.ip q3, %[out], 16\n"
    __asm__ volatile(
        ALPHA8 "beqz %[two], 1f\n" ALPHA8 "1:\n"
        : [out] "+cr"(out), [t] "+cr"(t), [d] "+cr"(d), [k] "+cr"(k) : [s14] "cr"(14), [s5] "cr"(5), [two] "r"(two) : "memory");
#undef ALPHA8
#undef Q8
}
#define vec_lit   vec_lit_p
#define vec_add   vec_add_p
#define vec_alpha vec_alpha_p
#else
#define vec_lit   vec_lit_c
#define vec_add   vec_add_c
#define vec_alpha vec_alpha_c
#endif
