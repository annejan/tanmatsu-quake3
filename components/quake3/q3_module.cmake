# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-2.0-or-later
#
# One part of the game's code (cgame, qagame, ui) as a component. On a PC each
# is a library of its own; here all three are in the app. They share names
# (Com_Printf, vmMain, hundreds of bg_*), so each is linked into one object
# (ld -r) in which every name is local but vmMain_<name>, dllEntry_<name> and
# the ends of its data (q3_module.ld), which port/q3_sys.c uses to set the
# variables back when the engine loads the module again.
# After tanmatsu-quake2 components/quake2/q2_game_pack.cmake.
macro(q3_module name define sources)
    if(CMAKE_BUILD_EARLY_EXPANSION)
        idf_component_register()
        return()
    endif()
    include(${CMAKE_CURRENT_LIST_DIR}/../quake3/upstream.cmake)
    set(_q ${CMAKE_CURRENT_LIST_DIR}/../quake3)
    set(module_srcs ${sources})
    list(TRANSFORM module_srcs PREPEND ${Q3_CODE}/)
    list(TRANSFORM module_srcs APPEND .c)
    idf_component_register(SRCS ${module_srcs} ${Q3_CODE}/qcommon/q_shared.c ${Q3_CODE}/qcommon/q_math.c
        PRIV_INCLUDE_DIRS ${_q}/shim)
    target_compile_options(${COMPONENT_LIB} PRIVATE -w -std=gnu11 -O2 -fno-strict-aliasing -ffast-math
        -fsingle-precision-constant -fno-stack-protector -fno-common "SHELL:-include ${_q}/port/q3_prefix.h")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE ${define} NDEBUG PRODUCT_VERSION="1.36_tanmatsu")
    set(MODULE ${name})
    configure_file(${_q}/q3_module.ld.in ${CMAKE_CURRENT_BINARY_DIR}/module.ld @ONLY)
    set(all ${CMAKE_CURRENT_BINARY_DIR}/${name}_all.o)
    set(one ${CMAKE_CURRENT_BINARY_DIR}/${name}.o)
    add_custom_command(TARGET ${COMPONENT_LIB} POST_BUILD
        COMMAND ${CMAKE_LINKER} -r -T ${CMAKE_CURRENT_BINARY_DIR}/module.ld
                --whole-archive $<TARGET_FILE:${COMPONENT_LIB}> -o ${all}
        COMMAND ${CMAKE_OBJCOPY}
                --redefine-sym vmMain=vmMain_${name} --redefine-sym dllEntry=dllEntry_${name}
                --keep-global-symbol=vmMain_${name} --keep-global-symbol=dllEntry_${name}
                --keep-global-symbol=q3_${name}_bss_start --keep-global-symbol=q3_${name}_bss_end
                --keep-global-symbol=q3_${name}_data_start --keep-global-symbol=q3_${name}_data_end
                ${all} ${one}
        COMMAND ${CMAKE_COMMAND} -E rm -f $<TARGET_FILE:${COMPONENT_LIB}>
        COMMAND ${CMAKE_AR} rcs $<TARGET_FILE:${COMPONENT_LIB}> ${one}
        COMMENT "Hiding the names of ${name}"
        VERBATIM)
endmacro()
