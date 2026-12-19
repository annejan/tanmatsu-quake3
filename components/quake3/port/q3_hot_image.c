// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Room in flash for the functions that run from PSRAM (q3_hot.c). Filled
// after the link (hot/fill_image.py), so in a file of its own: no code may
// see that it is empty here.
#include <stdint.h>

extern const uint8_t q3_hot_image[];
const uint8_t __attribute__((aligned(16))) q3_hot_image[Q3_HOT_KB * 1024] = {0};
