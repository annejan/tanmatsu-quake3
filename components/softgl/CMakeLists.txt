# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-2.0-or-later
idf_component_register(SRCS raster.c softgl.c plat_tanmatsu.c
    INCLUDE_DIRS .
    PRIV_INCLUDE_DIRS shim ../quake3/ioq3/code/thirdparty/SDL2-2.32.8/include
    LDFRAGMENTS linker.lf
    PRIV_REQUIRES tpk_display tpk_crashlog esp_timer freertos)
# Not -O3: that made 49 KB of the triangle loop, three times the instruction cache.
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -ffast-math -fno-math-errno -fno-strict-aliasing
    -fno-stack-protector -Wno-cast-function-type)
