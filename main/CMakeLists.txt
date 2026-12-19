# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
	SRCS
		"main.c"
		"entry.c"
		"wifi.c"
		"font/font8x8.c"
	PRIV_REQUIRES
		esp_app_format
		esp_timer
		esp_event
		esp_netif
		esp_wifi
		tanmatsu-wifi
		fatfs
		nvs_flash
		badge-bsp
		quake3
		softgl
		tpk_badge_hid
		tpk_display
		tpk_audio
		tpk_sdlog
		tpk_crashlog
		tpk_profiler
	INCLUDE_DIRS
		"."
)
# The engine's exit() goes back to the launcher (main.c, __wrap_exit).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=exit")
# Our own entry point drops stale flash cache lines left by the AppFS
# bootloader, then calls call_start_cpu0 (entry.c).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,-e,q3_call_start_cpu0" "-Wl,-u,q3_call_start_cpu0")
