// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The app's entry point, ahead of ESP-IDF's call_start_cpu0.
//
// Before it starts an app, the AppFS bootloader maps the app's file at
// 0x40000000 to read the segment headers, then maps the segments where they
// belong (badgeteam/appfs 2.1.0, bootloader_main/appfs_flashfunctions_wrapper.c,
// mmap_and_start_app). The cache lines it read through that first mapping
// can stay valid. In build 28 the header of segment 4 was at file offset
// 0x1a6438, so the line at 0x401a6400 held image bytes, while the app's
// g_mmu_mem_regions table is at 0x401a6404: esp_mmu_map_init read a wrong
// region size and asserted before the first log line. Which line goes
// stale, and what the app keeps there, changes with every build.
//
// Here every cached line of the flash window is dropped before ESP-IDF
// starts. Lines of flash are never dirty, so nothing is lost.
#include <stdint.h>

#include "esp32p4/rom/cache.h"
#include "esp_attr.h"
#include "soc/soc.h"

// The window the bootloader and the app map flash into: the app's file
// (1.8 MB) and its code and read-only data (1.7 MB) are both below 4 MB.
#define Q3_FLASH_WINDOW (4u * 1024u * 1024u)

extern void call_start_cpu0(void);

void IRAM_ATTR __attribute__((noreturn)) q3_call_start_cpu0(void) {
    Cache_Invalidate_Addr(CACHE_MAP_MASK, SOC_IROM_LOW, Q3_FLASH_WINDOW);
    call_start_cpu0();
    __builtin_unreachable();
}
