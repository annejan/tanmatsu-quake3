# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-2.0-or-later
#
# ioquake3 for the Tanmatsu: client, server, bot library and the GL1
# renderer, which draws through components/softgl. The base game's code is in
# components/q3_cgame, q3_qagame and q3_ui.
# The hunk holds a map, its models and the renderer's lists; the zone the rest.
set(Q3_HUNK_MEGS 11)
set(Q3_ZONE_MEGS 1)
set(requires badge-bsp esp_timer esp_hw_support esp_mm lwip freertos fatfs sdmmc softgl q3_cgame q3_qagame q3_ui
    tpk_audio tpk_badge_hid tpk_sdlog tpk_crashlog tpk_profiler)
if(CMAKE_BUILD_EARLY_EXPANSION)
    idf_component_register(INCLUDE_DIRS port PRIV_REQUIRES ${requires})
    return()
endif()
include(${CMAKE_CURRENT_LIST_DIR}/upstream.cmake)
set(T ${CMAKE_CURRENT_LIST_DIR}/ioq3/code/thirdparty)

file(GLOB botlib ${Q3_CODE}/botlib/*.c)
file(GLOB server ${Q3_CODE}/server/*.c)
list(FILTER server EXCLUDE REGEX "sv_rankings")  # for a service that is gone
file(GLOB gl1 ${Q3_CODE}/renderergl1/*.c)
file(GLOB jpeg ${T}/jpeg-9f/j*.c)
set(zlib adler32 crc32 inffast inflate inftrees zutil)
list(TRANSFORM zlib PREPEND ${T}/zlib-1.3.1/)
set(client cl_cgame cl_cin cl_console cl_input cl_keys cl_main cl_net_chan cl_parse cl_scrn cl_ui cl_avi
    snd_adpcm snd_dma snd_mem snd_mix snd_wavelet snd_main snd_codec snd_codec_wav)
list(TRANSFORM client PREPEND ${Q3_CODE}/client/)
set(common cm_load cm_patch cm_polylib cm_test cm_trace cmd common cvar files md4 md5 msg net_chan huffman
    q_math q_shared unzip ioapi vm vm_interpreted)
list(TRANSFORM common PREPEND ${Q3_CODE}/qcommon/)
set(render tr_font tr_image_bmp tr_image_jpg tr_image_pcx tr_image_png tr_image_pvr tr_image_tga tr_noise puff)
list(TRANSFORM render PREPEND ${Q3_CODE}/renderercommon/)
set(engine ${zlib} ${client} ${common} ${render})
list(TRANSFORM engine APPEND .c)
list(APPEND engine ${botlib} ${server} ${gl1} ${jpeg})

# Room for the functions that run from PSRAM (hot/, port/q3_hot.c).
set(Q3_HOT_KB 232)
set(port port/q3_hot.c port/q3_hot_image.c port/q3_sys.c port/q3_net.c port/q3_snd.c port/q3_input.c port/q3_fastread.c port/q3_glimp.c)

idf_component_register(SRCS ${engine} ${port}
    INCLUDE_DIRS port
    PRIV_INCLUDE_DIRS shim ${Q3_CODE} ${T}/zlib-1.3.1 ${T}/jpeg-9f ${T}/SDL2-2.32.8/include
    PRIV_REQUIRES ${requires}
    LDFRAGMENTS linker.lf)

# Someone else's code: no warnings.
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -fno-strict-aliasing -ffast-math -fsingle-precision-constant
    -fno-stack-protector)
set_source_files_properties(${engine} PROPERTIES COMPILE_OPTIONS
    "-w;-std=gnu11;-include;${CMAKE_CURRENT_LIST_DIR}/port/q3_prefix.h")
set_source_files_properties(port/q3_sys.c port/q3_net.c port/q3_snd.c port/q3_input.c port/q3_glimp.c PROPERTIES
    COMPILE_OPTIONS "-include;${CMAKE_CURRENT_LIST_DIR}/port/q3_prefix.h")
target_compile_definitions(${COMPONENT_LIB} PRIVATE BOTLIB USE_INTERNAL_JPEG NO_GZIP NDEBUG
    DEF_COMHUNKMEGS=${Q3_HUNK_MEGS} DEF_COMZONEMEGS=${Q3_ZONE_MEGS}
    PRODUCT_VERSION="1.36_tanmatsu" Q3_HOT_KB=${Q3_HOT_KB})
# The engine's search for a game library: our own (port/q3_sys.c). Reads from
# the card: port/q3_fastread.c.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=FS_FindVM"
    "-Wl,--wrap=read,--wrap=sdmmc_read_sectors,--wrap=sdmmc_write_sectors,--wrap=sdmmc_erase_sectors")

if(NOT ESP_PLATFORM)  # host/badge
    return()
endif()

# hot/functions.txt as input sections of hot/hot.ld.in. The project's
# CMakeLists.txt adds the script to the app's link, ahead of ESP-IDF's own,
# and runs hot/fill_image.py after it.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/hot/functions.txt)
file(STRINGS hot/functions.txt hot_lines REGEX "^[a-z]")
set(Q3_HOT_INPUT "")
foreach(line ${hot_lines})
    string(REGEX REPLACE "^.* " "" name "${line}")
    string(REGEX REPLACE " .*$" "" from "${line}")
    if(from STREQUAL "maths")
        set(from "*libc.a:libm_*")
    else()
        set(from "*lib${from}.a:*")
    endif()
    # With the compiler's copies of it (.isra.0, .constprop.0, .part.0)
    string(APPEND Q3_HOT_INPUT
        "        ${from}(.text.${name} .text.${name}.isra.* .text.${name}.constprop.* .text.${name}.part.* .rodata.${name})\n")
endforeach()
configure_file(hot/hot.ld.in ${CMAKE_CURRENT_BINARY_DIR}/hot.ld @ONLY)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,-u,q3_hot_load" "-Wl,-u,q3_hot_image")
set_property(GLOBAL PROPERTY Q3_HOT_SCRIPT ${CMAKE_CURRENT_BINARY_DIR}/hot.ld)
set_property(GLOBAL PROPERTY Q3_HOT_FILL ${CMAKE_CURRENT_LIST_DIR}/hot/fill_image.py)
