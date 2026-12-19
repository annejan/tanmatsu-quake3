// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Included before each engine file: what qcommon/q_platform.h asks of a
// platform that it does not know.
#pragma once
#include <sys/types.h>
#define OS_STRING   "tanmatsu"
#define ARCH_STRING "riscv32"
#define ID_INLINE   inline
#define PATH_SEP    '/'
#define DLL_EXT     ".so"
#define Q3_LITTLE_ENDIAN
// The engine's float code calls sqrt(), sin() and floor() of doubles, which
// are software on this chip. With a float argument, the float function.
#include <math.h>
#include <stdlib.h>
#ifndef ESP_PLATFORM  // host/badge: the plain C code, as on the badge, not x86 assembly
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#undef __i386__
#endif
#define Q3_F1(fn, x) _Generic((x), float: fn##f, default: fn)(x)
#define sqrt(x)  Q3_F1(sqrt, x)
#define sin(x)   Q3_F1(sin, x)
#define cos(x)   Q3_F1(cos, x)
#define tan(x)   Q3_F1(tan, x)
#define acos(x)  Q3_F1(acos, x)
#define asin(x)  Q3_F1(asin, x)
#define atan(x)  Q3_F1(atan, x)
#define exp(x)   Q3_F1(exp, x)
#define log(x)   Q3_F1(log, x)
#define fabs(x)  Q3_F1(fabs, x)
#define floor(x) Q3_F1(floor, x)
#define ceil(x)  Q3_F1(ceil, x)
#define atan2(y, x) _Generic((y) + (x), float: atan2f, default: atan2)(y, x)
#define pow(x, y)   _Generic((x) + (y), float: powf, default: pow)(x, y)
