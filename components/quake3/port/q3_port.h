// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Between the port's engine side (components/quake3/port) and main/main.c.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef ESP_PLATFORM
#define Q3_BASE "/sd/quake3"
#else
extern char q3_base[];  // host/badge/main.c
#define Q3_BASE q3_base
#endif
#define Q3_SOUND_RATE 22050

void q3_run(const char* command_line);  // the engine; does not return
void q3_leave(void);                    // main.c: to the launcher, does not return
void q3_fatal(const char* text);        // main.c: a screen with this text, then the launcher
void q3_frame_done(void);               // main.c: a picture went to the panel
bool q3_wifi_start(void);               // main/wifi.c: joins a network, waits for it
void q3_input_start(void);
void q3_input_stop(void);
void q3_fastread_init(void);
typedef struct {
    uint32_t read_calls, read_bounced, read_kb, read_ms;
    uint32_t cache_hits, cache_misses, cache_bypass;
} q3_fastread_stats_t;
void q3_fastread_stats(q3_fastread_stats_t* stats);
