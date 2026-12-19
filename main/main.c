// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Quake III Arena on the Tanmatsu: ioquake3 (components/quake3) with its GL1
// renderer on a software GL (components/softgl).
//
// Start-up as in tanmatsu-halflife: the crash record, the SD log in
// /sd/quake3, the build stamp, a report of the previous crash or stall. Then
// the game data is looked for and the engine runs on a task of its own with a
// large stack in PSRAM. A heartbeat line every 5 s gives frames, free memory
// and what the renderer did.
//
// The game data: /sd/quake3/baseq3/pak0.pk3 to pak8.pk3. The log, with the
// engine's console in it: /sd/quake3/log.txt.

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "badge_hid_host.h"
#include "bsp/device.h"
#include "bsp/display.h"
#include "bsp/input.h"
#include "bsp/power.h"
#include "bsp/storage.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "q3_port.h"
#include "softgl.h"
#include "tpk_audio.h"
#include "tpk_crashlog.h"
#include "tpk_display.h"
#include "tpk_profiler.h"
#include "tpk_sdlog.h"
#include "wifi.h"

static char const TAG[] = "quake3";

#define SD_ROOT  "/sd"
#define DATA_DIR Q3_BASE  // the user sees /quake3 on the card

// The engine's stack, in PSRAM: it was written for a PC's 8 MB.
#define ENGINE_STACK (512 * 1024)

static atomic_uint frames_done;

void q3_frame_done(void) {
    atomic_fetch_add(&frames_done, 1);
    tpk_crashlog_progress();
}

static esp_err_t mount_sd_card(void) {
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < 3; attempt++) {
        // The engine keeps nine pak files open and opens one again for each
        // file it streams; the default mount allows 10 files. Never format.
        err = bsp_storage_mount_advanced(BSP_STORAGE_TYPE_SDCARD, SD_ROOT, 32, false);
        if (err == ESP_OK) {
            q3_fastread_init();
            return ESP_OK;
        }
        ESP_LOGW(TAG, "SD mount attempt %d failed: %s", attempt + 1, esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    return err;
}

// With /sd/quake3/profile.on on the card, not empty, a task is sampled: the
// rasteriser on core 1 when the file begins with 1, or else the engine.
// The last minute before leaving goes to PROFILE_FILE, for
// port-kit/tools/profile_report.py.
#define PROFILE_TRIGGER DATA_DIR "/profile.on"
#define PROFILE_FILE    DATA_DIR "/profile.bin"
static bool profiling;

// Leave to the launcher, in the order the SNES port worked out.
void q3_leave(void) {
    tpk_crashlog_pause(true);
    ESP_LOGI(TAG, "Leaving");
    if (profiling) {
        profiling = false;
        tpk_profiler_stop(PROFILE_FILE);
        ESP_LOGI(TAG, "Profile written to " PROFILE_FILE);
    }
    tpk_sdlog_flush();
    tpk_audio_stop();
    q3_input_stop();
    if (!tpk_display_present_wait_ms(500)) {
        ESP_LOGW(TAG, "The last picture did not finish in 500 ms");
    }
    if (badge_hid_deinit() == ESP_OK) {
        bsp_power_set_usb_host_boost_enabled(false);
    }
    ESP_LOGI(TAG, "To the launcher");
    tpk_sdlog_flush();
    tpk_sdlog_stop();
    bsp_device_restart_to_launcher();
    for (;;) {
        vTaskDelay(portMAX_DELAY);
    }
}

// The engine's exit() (-Wl,--wrap=exit): back to the launcher, not a reset
// into the same app.
void __wrap_exit(int status) {
    ESP_LOGI(TAG, "The engine quit (%d)", status);
    q3_leave();
    for (;;) {
        vTaskDelay(portMAX_DELAY);
    }
}

// A screen with text, for what stops the game before it starts. The font is
// the public-domain font8x8 (font/font8x8.c): pax-gfx would cost 156K of the
// app's 50 AppFS pages.
extern const uint8_t font8x8_basic[128][8];

static void draw_text(uint16_t* pic, int w, int x, int y, uint16_t colour, const char* text) {
    for (; *text != '\0' && x + 8 <= w; text++, x += 8) {
        const uint8_t* glyph = font8x8_basic[(uint8_t)*text & 0x7f];
        for (int row = 0; row < 8; row++) {
            for (int col = 0; col < 8; col++) {
                if (glyph[row] & (1 << col)) {
                    pic[(y + row) * w + x + col] = colour;
                }
            }
        }
    }
}

static void show_message(const char* lines[], int count) {
    const int w   = SGL_MAX_W;
    const int h   = SGL_MAX_H;
    uint16_t* pic = tpk_display_alloc_buffer(w, h);
    if (pic == NULL || tpk_display_init(w, h) != ESP_OK) {
        return;
    }
    memset(pic, 0, (size_t)w * h * sizeof(uint16_t));
    for (int i = 0; i < count && 10 + i * 14 + 8 <= h; i++) {
        draw_text(pic, w, 10, 10 + i * 14, i == 0 ? 0xfc00 : 0xffff, lines[i]);
    }
    tpk_display_present(pic);
}

static void wait_for_key(void) {
    QueueHandle_t input = NULL;
    bsp_input_get_queue(&input);
    if (input == NULL) {
        return;
    }
    xQueueReset(input);
    bsp_input_event_t event;
    while (xQueueReceive(input, &event, portMAX_DELAY) == pdTRUE &&
           !(event.type == INPUT_EVENT_TYPE_NAVIGATION && event.args_navigation.state)) {
    }
}

// The engine gave up (Sys_Error): its message on the screen.
void q3_fatal(const char* text) {
    static char lines[8][48];
    const char* shown[11] = {"Quake III Arena stopped", ""};
    int         n         = 2;
    tpk_crashlog_pause(true);
    tpk_sdlog_flush();
    q3_input_stop();
    for (int i = 0; i < 8 && *text; i++) {
        size_t len = strcspn(text, "\n");
        if (len > 46) {
            len = 46;
        }
        memcpy(lines[i], text, len);
        lines[i][len] = '\0';
        shown[n++]    = lines[i];
        text += len + (text[len] == '\n');
    }
    shown[n++] = "Press any key to go back.";
    show_message(shown, n);
    wait_for_key();
    q3_leave();
}

static bool have_file(const char* path) {
    struct stat st;
    return stat(path, &st) == 0;
}

// Keys for a badge without a mouse, until the player has a q3config.cfg.
#define KEYS_FILE DATA_DIR "/baseq3/tanmatsu.cfg"
static const char keys[] =
    "// Written by the app. Used while there is no q3config.cfg.\n"
    "bind w +forward\nbind s +back\nbind a +moveleft\nbind d +moveright\n"
    "bind UPARROW +lookup\nbind DOWNARROW +lookdown\nbind LEFTARROW +left\nbind RIGHTARROW +right\n"
    "bind SPACE +moveup\nbind c +movedown\nbind CTRL +attack\nbind ENTER +attack\nbind ALT +zoom\n"
    "bind SHIFT +speed\nbind e weapnext\nbind q weapprev\nbind f +button2\nbind TAB +scores\n"
    "bind MOUSE1 +attack\nbind MOUSE2 +zoom\n"
    "seta cl_run 1\nseta cl_yawspeed 160\nseta cl_pitchspeed 100\nseta cg_autoswitch 1\n";

static void engine_task(void* arg) {
    (void)arg;
    static char line[1000];
    // The picture is always 400x240; tpk_display doubles it.
    strcpy(line, "+set r_mode -1 +set r_customwidth 400 +set r_customheight 240 +set r_fullscreen 1"
                 " +set com_hunkMegs 11 +set com_zoneMegs 1.625 +set com_soundMegs 1 +set sv_pure 0 +set s_useOpenAL 0"
                 " +set r_stencilbits 0 +set r_smp 0 +set com_maxfps 60");
    if (!have_file(DATA_DIR "/baseq3/q3config.cfg")) {
        strcat(line, " +set r_picmip 1 +set r_texturebits 16 +set cg_shadows 1 +set r_dynamiclight 0"
                     " +set r_lodbias 1 +set cg_marks 1 +set cg_drawFPS 1 +set s_volume 0.5 +exec tanmatsu.cfg");
        FILE* f = fopen(KEYS_FILE, "w");
        if (f != NULL) {
            fwrite(keys, 1, sizeof(keys) - 1, f);
            fclose(f);
        }
    }
    // More of the command line for a test: "+map q3dm17", "+demo four".
    FILE* f = fopen(DATA_DIR "/args.txt", "r");
    if (f != NULL) {
        const size_t at = strlen(line);
        line[at]        = ' ';
        line[at + 1]    = '\0';
        if (fgets(line + at + 1, (int)(sizeof(line) - at - 1), f) != NULL) {
            line[strcspn(line, "\r\n")] = '\0';
        }
        fclose(f);
    }
    ESP_LOGI(TAG, "Command line: %s", line);
    q3_input_start();
    q3_run(line);
}

#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
// Debug builds: how busy each core and our tasks were since the last line,
// from FreeRTOS's run-time counters (esp_timer microseconds), in % of one
// core. Not uxTaskGetSystemState(): it looks for the free stack of every task
// with interrupts off, and the engine's 512 KB stack made the panel's refresh
// late (build 76).
static void task_load_log(void) {
    static const char* const names[] = {"IDLE0", "IDLE1", "q3-engine", "q3-raster", "tpk-audio"};
    enum { TASKS = sizeof(names) / sizeof(names[0]) };
    static TaskHandle_t task[TASKS];
    static uint32_t     last[TASKS];
    static int64_t      last_us;
    const int64_t       now  = esp_timer_get_time();
    const float         span = (float)(now - last_us);
    char                line[200];
    int                 len = 0;
    for (int i = 0; i < TASKS; i++) {
        if (task[i] == NULL) {
            task[i] = xTaskGetHandle(names[i]);
        }
        if (task[i] == NULL) {
            continue;
        }
        TaskStatus_t info;
        vTaskGetInfo(task[i], &info, pdFALSE, eReady);  // pdFALSE: leave the stack alone
        const uint32_t time = (uint32_t)info.ulRunTimeCounter;
        len += snprintf(line + len, sizeof(line) - len, "%s%s %.1f%%", len ? ", " : "", names[i],
                        (float)(time - last[i]) * 100.0f / span);
        last[i] = time;
    }
    last_us = now;
    ESP_LOGI(TAG, "load: %s", line);
}
#endif

static void heartbeat(void) {
    unsigned last_frames = 0;
    uint32_t last_shown  = 0;
    int64_t  last_us     = esp_timer_get_time();
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        const int64_t       now    = esp_timer_get_time();
        const unsigned      frames = atomic_load(&frames_done);
        tpk_display_stats_t shown;
        tpk_display_get_stats(&shown);
        const float secs = (float)(now - last_us) / 1e6f;
        // Only counters that cost nothing: a walk of the heap has interrupts
        // off long enough to make the panel's refresh late.
        ESP_LOGI(TAG, "alive: %.1f frames/s, %.1f shown; internal %u free, PSRAM %u free",
                 (frames - last_frames) / secs, (shown.presented - last_shown) / secs,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        const sgl_stats_t g = sgl_stats;
        ESP_LOGI(TAG, "last frame: %d triangles, %d vertices, %d states, %d dropped, %d pixels; textures %d KB, %d failed",
                 (int)g.tris, (int)g.verts, (int)g.states, (int)g.dropped, (int)g.pixels, (int)(g.tex_bytes / 1024),
                 (int)g.tex_failed);
        static sgl_stats_t before;
        const uint32_t     n = g.frames - before.frames;
        if (n > 0) {
            // A frame: the engine's core builds the next one, helps to draw
            // this one, then waits for core 1.
            const float help = (g.us_help - before.us_help) / 1e3f / n, wait = (g.us_wait - before.us_wait) / 1e3f / n;
            ESP_LOGI(TAG, "frame: %.1f ms; core 0: engine %.1f, draws %.1f, waits %.1f; core 1 draws %.1f",
                     secs * 1e3f / n, secs * 1e3f / n - help - wait, help, wait,
                     (g.us_raster - before.us_raster) / 1e3f / n);
            sgl_plat_log_work(n);
        }
        before = g;
        q3_fastread_stats_t io;
        q3_fastread_stats(&io);
        ESP_LOGI(TAG, "reads: %lu calls, %lu KB in %lu ms; sector cache %lu hits, %lu misses",
                 (unsigned long)io.read_calls, (unsigned long)io.read_kb, (unsigned long)io.read_ms,
                 (unsigned long)io.cache_hits, (unsigned long)io.cache_misses);
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
        task_load_log();
#endif
        last_frames = frames;
        last_shown  = shown.presented;
        last_us     = now;
    }
}

// The stall detector restarts the app. The next start must only report that
// and go to the launcher: a stall in the start would else go on for ever.
#define STALLED 0x5a11ed03u
static RTC_NOINIT_ATTR uint32_t stall_restart;

static void on_restart(void) {
    if (strcmp(pcTaskGetName(NULL), CONFIG_TPK_CRASHLOG_WATCH_TASK_NAME) == 0) stall_restart = STALLED;
}

void app_main(void) {
    const bool crashed = tpk_crashlog_pending(), stalled = stall_restart == STALLED;
    stall_restart      = 0;
    esp_register_shutdown_handler(on_restart);

    esp_err_t res = nvs_flash_init();
    if (res == ESP_ERR_NVS_NO_FREE_PAGES || res == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    const bsp_configuration_t bsp_configuration = {
        .display =
            {
                .requested_color_format = BSP_DISPLAY_COLOR_FORMAT_16_565RGB,
                .num_fbs                = 2,  // the PPA draws into one while the other is on screen
            },
    };
    res = bsp_device_initialize(&bsp_configuration);
    if (res != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize the BSP: %s", esp_err_to_name(res));
        return;
    }

    wifi_radio_off();
    const bool have_card = mount_sd_card() == ESP_OK;
    if (have_card) {
        mkdir(DATA_DIR, 0777);
        tpk_sdlog_start(DATA_DIR "/log.txt", DATA_DIR "/log.old.txt");
    }
    esp_log_level_set("BADGE_HID_HOST", ESP_LOG_WARN);

    const esp_app_desc_t* app = esp_app_get_description();
    char                  elf[17];
    esp_app_get_elf_sha256(elf, sizeof(elf));
    ESP_LOGI(TAG, "Quake III Arena %s, ELF %s", app->version, elf);
    ESP_LOGI(TAG, "At start: internal %u free (largest %u), PSRAM %u free (largest %u)",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));

    tpk_crashlog_report();
    tpk_crashlog_report_stall();
    tpk_sdlog_flush();
    if (crashed || stalled) {
        tpk_sdlog_stop();
        bsp_device_restart_to_launcher();
        return;
    }

    if (!have_card || !have_file(DATA_DIR "/baseq3/pak0.pk3")) {
        ESP_LOGE(TAG, "No game data in " DATA_DIR "/baseq3");
        tpk_sdlog_flush();
        static const char* lines[] = {
            "Quake III Arena: game data not found",
            "",
            "Put your own copy of the game on the SD card:",
            "  /quake3/baseq3/pak0.pk3 to pak8.pk3,",
            "from the baseq3 folder of an installed game.",
            "",
            "Press any key to go back.",
        };
        show_message(lines, sizeof(lines) / sizeof(lines[0]));
        wait_for_key();
        q3_leave();
    }

#if !CONFIG_LOG_DEFAULT_LEVEL_NONE
    // Debug builds: the speaker's volume for a quiet test, 0-100.
    FILE* quiet = fopen(DATA_DIR "/volume.txt", "r");
    if (quiet != NULL) {
        int percent = 0;
        if (fscanf(quiet, "%d", &percent) == 1) {
            tpk_audio_set_volume(percent);
            ESP_LOGI(TAG, "Speaker volume %d from volume.txt", percent);
        }
        fclose(quiet);
    }
#endif

    tpk_crashlog_watch();
    TaskHandle_t engine = NULL;
    if (xTaskCreatePinnedToCoreWithCaps(engine_task, "q3-engine", ENGINE_STACK, NULL, 5, &engine, 0,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "No memory for the engine's task");
        q3_leave();
    }
    struct stat trigger;
    if (stat(PROFILE_TRIGGER, &trigger) == 0 && trigger.st_size > 0) {  // emptied: off
        FILE* f    = fopen(PROFILE_TRIGGER, "r");
        int   core = f != NULL && fgetc(f) == '1';
        if (f != NULL) {
            fclose(f);
        }
        TaskHandle_t task = engine;
        while (core == 1 && (task = xTaskGetHandle("q3-raster")) == NULL) {  // it starts with the first picture
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        profiling = true;
        tpk_profiler_start(task, core);
        ESP_LOGI(TAG, "Profiling core %d (" PROFILE_TRIGGER ")", core);
    }
    heartbeat();
}
