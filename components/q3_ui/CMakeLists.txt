# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-2.0-or-later
include(${CMAKE_CURRENT_LIST_DIR}/../quake3/q3_module.cmake)
set(sources
    q3_ui/ui_main game/bg_misc q3_ui/ui_addbots q3_ui/ui_atoms q3_ui/ui_cdkey q3_ui/ui_cinematics
    q3_ui/ui_confirm q3_ui/ui_connect q3_ui/ui_controls2 q3_ui/ui_credits q3_ui/ui_demo2
    q3_ui/ui_display q3_ui/ui_gameinfo q3_ui/ui_ingame q3_ui/ui_loadconfig q3_ui/ui_menu
    q3_ui/ui_mfield q3_ui/ui_mods q3_ui/ui_network q3_ui/ui_options q3_ui/ui_playermodel
    q3_ui/ui_players q3_ui/ui_playersettings q3_ui/ui_preferences q3_ui/ui_qmenu q3_ui/ui_removebots
    q3_ui/ui_saveconfig q3_ui/ui_serverinfo q3_ui/ui_servers2 q3_ui/ui_setup q3_ui/ui_sound
    q3_ui/ui_sparena q3_ui/ui_specifyserver q3_ui/ui_splevel q3_ui/ui_sppostgame q3_ui/ui_spskill
    q3_ui/ui_startserver q3_ui/ui_team q3_ui/ui_teamorders q3_ui/ui_video ui/ui_syscalls)
q3_module(ui UI "${sources}")
