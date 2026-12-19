# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-2.0-or-later
#
# The app's engine for a 32-bit PC, headless (main.c):
#   cmake -S host/badge -B build/badge32 && cmake --build build/badge32
cmake_minimum_required(VERSION 3.16)
project(q3badge C)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
set(Q3_HUNK_MEGS 11 CACHE STRING "")
set(Q3_ZONE_MEGS 1 CACHE STRING "")
set(C ${CMAKE_CURRENT_LIST_DIR}/../../components)
add_compile_options(-m32 -msse2 -mfpmath=sse -fno-pie -w -fno-strict-aliasing -ffast-math -fsingle-precision-constant)
add_link_options(-m32 -no-pie)

# The components' own CMakeLists.txt, with ESP-IDF's function replaced.
set(CMAKE_OBJCOPY objcopy)
set(CMAKE_LINKER ld -m elf_i386)
set(MODULE_OBJECTS "")
macro(idf_component_register)
    cmake_parse_arguments(_c "" "LDFRAGMENTS" "SRCS;INCLUDE_DIRS;PRIV_INCLUDE_DIRS;PRIV_REQUIRES" ${ARGN})
    get_filename_component(_n ${CMAKE_CURRENT_LIST_DIR} NAME)
    set(COMPONENT_LIB ${_n})
    set(_s ${_c_SRCS})
    list(FILTER _s EXCLUDE REGEX "q3_(input|fastread|hot|hot_image)\\.c$")
    add_library(${_n} STATIC ${_s})
    target_include_directories(${_n} PRIVATE ${_c_INCLUDE_DIRS} ${_c_PRIV_INCLUDE_DIRS}
        ${CMAKE_SOURCE_DIR}/stub ${CMAKE_SOURCE_DIR}/../../components/softgl)
endmacro()
foreach(c q3_cgame q3_qagame q3_ui quake3)
    add_subdirectory(${C}/${c} ${CMAKE_BINARY_DIR}/${c})
endforeach()
set(SDL ${C}/quake3/ioq3/code/thirdparty/SDL2-2.32.8/include)
add_executable(q3badge main.c ../plat_host.c ${C}/softgl/softgl.c ${C}/softgl/raster.c)
target_compile_definitions(q3badge PRIVATE NO_WINDOW)
target_include_directories(q3badge PRIVATE stub ${C}/softgl ${C}/softgl/shim ${SDL} ${C}/quake3/port)
set_source_files_properties(${C}/softgl/softgl.c ${C}/softgl/raster.c PROPERTIES COMPILE_OPTIONS "-O3")
target_link_libraries(q3badge quake3 q3_cgame q3_qagame q3_ui m pthread -Wl,--wrap=FS_FindVM)
