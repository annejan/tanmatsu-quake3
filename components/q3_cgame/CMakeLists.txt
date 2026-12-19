# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-2.0-or-later
include(${CMAKE_CURRENT_LIST_DIR}/../quake3/q3_module.cmake)
set(sources
    cgame/cg_main game/bg_misc game/bg_pmove game/bg_slidemove cgame/cg_consolecmds cgame/cg_draw
    cgame/cg_drawtools cgame/cg_effects cgame/cg_ents cgame/cg_event cgame/cg_info cgame/cg_localents
    cgame/cg_marks cgame/cg_particles cgame/cg_players cgame/cg_playerstate cgame/cg_predict
    cgame/cg_scoreboard cgame/cg_servercmds cgame/cg_snapshot cgame/cg_view cgame/cg_weapons
    cgame/cg_syscalls)
q3_module(cgame CGAME "${sources}")
