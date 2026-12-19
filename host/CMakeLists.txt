# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-2.0-or-later
#
# The badge's renderer as a renderer library for ioquake3 on a PC
# (cl_renderer softgl), to compare its pictures with those of a real GL.
cmake_minimum_required(VERSION 3.16)
project(q3softgl C)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
set(C ${CMAKE_CURRENT_LIST_DIR}/../components)
set(Q3_CODE ${C}/quake3/ioq3/code CACHE PATH "ioq3/code, or a copy with patches/ applied")
set(E ${Q3_CODE})
file(GLOB gl1 ${E}/renderergl1/*.c)
file(GLOB jpeg ${E}/thirdparty/jpeg-*/j*.c)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)
set(JPEG_INCLUDE_DIRS ${E}/thirdparty/jpeg-9f)
set(common tr_font tr_image_bmp tr_image_jpg tr_image_pcx tr_image_png tr_image_pvr tr_image_tga tr_noise tr_subs puff)
list(TRANSFORM common PREPEND ${E}/renderercommon/)
list(TRANSFORM common APPEND .c)
add_library(renderer_softgl SHARED ${jpeg} ${gl1} ${common} ${E}/qcommon/q_shared.c ${E}/qcommon/q_math.c
    ${C}/quake3/port/q3_glimp.c ${C}/softgl/raster.c ${C}/softgl/softgl.c plat_host.c)
set_target_properties(renderer_softgl PROPERTIES PREFIX "")
target_compile_definitions(renderer_softgl PRIVATE USE_RENDERER_DLOPEN USE_INTERNAL_JPEG)
target_include_directories(renderer_softgl PRIVATE ${C}/softgl ${E} ${SDL2_INCLUDE_DIRS} ${JPEG_INCLUDE_DIRS})
target_compile_options(renderer_softgl PRIVATE -w -fno-strict-aliasing)
set_source_files_properties(${C}/softgl/raster.c ${C}/softgl/softgl.c PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wno-cast-function-type;-O3")
target_link_libraries(renderer_softgl ${SDL2_LIBRARIES} m pthread)
