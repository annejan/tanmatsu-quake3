# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Copies the parts of ioquake3 that the badge build compiles into the build
# folder and applies patches/ to the copy. The submodule stays unchanged. The
# copy is made again when a patch or the submodule's commit changes (the
# stamp). After tanmatsu-halflife components/xash3d/upstream.cmake.
#
# Sets Q3_CODE, the patched copy of ioq3/code.
get_filename_component(_q3_root ${CMAKE_CURRENT_LIST_DIR}/../.. ABSOLUTE)
set(_q3_src ${_q3_root}/components/quake3/ioq3)
set(_q3_dst ${CMAKE_BINARY_DIR}/upstream/ioq3)
set(Q3_CODE ${_q3_dst}/code)
find_program(_q3_patch patch REQUIRED)
find_package(Git REQUIRED)
if(NOT EXISTS ${_q3_src}/code/qcommon/common.c)
    message(FATAL_ERROR "ioquake3 is missing. Run: git submodule update --init --recursive")
endif()
execute_process(COMMAND ${GIT_EXECUTABLE} -C ${_q3_src} rev-parse HEAD
    OUTPUT_VARIABLE _q3_head OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
file(GLOB _q3_patches CONFIGURE_DEPENDS ${_q3_root}/patches/*.patch)
list(SORT _q3_patches)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_q3_patches})
set(_q3_stamp_text "${_q3_head} 2\n")  # 2: raise when the parts copied change
foreach(p ${_q3_patches})
    file(SHA256 ${p} sum)
    string(APPEND _q3_stamp_text "${p} ${sum}\n")
endforeach()
set(_q3_old "")
if(EXISTS ${_q3_dst}.stamp)
    file(READ ${_q3_dst}.stamp _q3_old)
endif()
if(NOT _q3_old STREQUAL _q3_stamp_text)
    message(STATUS "Copying and patching ioquake3")
    file(REMOVE_RECURSE ${_q3_dst})
    foreach(part asm botlib cgame client game q3_ui qcommon renderercommon renderergl1 sdl server sys ui)
        file(COPY ${_q3_src}/code/${part} DESTINATION ${Q3_CODE})
    endforeach()
    file(COPY ${_q3_src}/ui/menudef.h DESTINATION ${_q3_dst}/ui)
    foreach(p ${_q3_patches})
        execute_process(COMMAND ${_q3_patch} -p1 -s --no-backup-if-mismatch -i ${p}
            WORKING_DIRECTORY ${_q3_dst} RESULT_VARIABLE rc)
        if(NOT rc EQUAL 0)
            message(FATAL_ERROR "Patch ${p} does not apply to ioquake3")
        endif()
    endforeach()
    file(WRITE ${_q3_dst}.stamp "${_q3_stamp_text}")
endif()
