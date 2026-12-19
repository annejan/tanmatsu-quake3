# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-2.0-or-later
include(${CMAKE_CURRENT_LIST_DIR}/../quake3/q3_module.cmake)
set(sources
    game/g_main game/ai_chat game/ai_cmd game/ai_dmnet game/ai_dmq3 game/ai_main game/ai_team
    game/ai_vcmd game/bg_misc game/bg_pmove game/bg_slidemove game/g_active game/g_arenas game/g_bot
    game/g_client game/g_cmds game/g_combat game/g_items game/g_mem game/g_misc game/g_missile
    game/g_mover game/g_session game/g_spawn game/g_svcmds game/g_target game/g_team game/g_trigger
    game/g_utils game/g_weapon game/g_syscalls)
q3_module(qagame QAGAME "${sources}")
