# SPDX-FileCopyrightText: 2024 Nicolai Electronics
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0
cmake_minimum_required(VERSION 3.16)
# tanmatsu-port-kit's components (the submodule port-kit/)
set(EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/port-kit/components)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(application)

# The busiest functions run from PSRAM (components/quake3/hot/). Their bytes
# go into the app's read-only data right after the link, before the image.
get_property(q3_hot_script GLOBAL PROPERTY Q3_HOT_SCRIPT)
get_property(q3_hot_fill GLOBAL PROPERTY Q3_HOT_FILL)
idf_build_get_property(exe EXECUTABLE)
idf_build_get_property(python PYTHON)
target_link_options(${exe} PRIVATE "-T" "${q3_hot_script}")
set_property(TARGET ${exe} APPEND PROPERTY LINK_DEPENDS ${q3_hot_script} ${q3_hot_fill})
add_custom_command(TARGET ${exe} POST_BUILD COMMAND ${python} ${q3_hot_fill} $<TARGET_FILE:${exe}> VERBATIM)
