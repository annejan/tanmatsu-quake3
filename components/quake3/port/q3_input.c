// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Keys and mouse for ioquake3 on the Tanmatsu, in place of code/sdl/sdl_input.c.
// After tanmatsu-halflife components/xash3d/port/q3_input.c.
//
// The BSP reports PC set 1 scancodes, with 0xe0 in a second byte for the
// grey keys. A USB keyboard sends the same events.
//
// The badge has F1 to F6 only, and no Page Up, Page Down, Home, End or
// Delete. With Fn held:
//   F1 to F6        F7 to F12
//   up, down        Page Up, Page Down
//   left, right     Home, End
//   Backspace       Delete
// The three space bars are all Space. The volume keys change the speaker
// volume; the power button leaves the game. A USB mouse moves the view; its
// buttons are the engine's mouse buttons.
//
// The BSP's queue has 32 places and what does not fit is lost; the engine
// does not look while it loads a map. A task takes the events at once and
// keeps them in a larger queue.

#include "qcommon/q_shared.h"
#include "qcommon/qcommon.h"
#include "client/keycodes.h"

#include <stdatomic.h>

#include "badge_hid_host.h"
#include "bsp/input.h"
#include "bsp/power.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "q3_port.h"
#include "tpk_crashlog.h"
#include "tpk_audio.h"

static const char TAG[] = "q3-input";

// PC set 1 to the engine's keys
static const uint16_t set1_keys[128] = {
    0,         K_ESCAPE, '1',       '2',  '3',  '4',  '5',  '6',  '7',  '8',  '9',         '0',  '-',  '=',  K_BACKSPACE, K_TAB,
    'q',       'w',      'e',       'r',  't',  'y',  'u',  'i',  'o',  'p',  '[',         ']',  K_ENTER, K_CTRL, 'a', 's',
    'd',       'f',      'g',       'h',  'j',  'k',  'l',  ';',  '\'', K_CONSOLE,  K_SHIFT,     '\\', 'z',  'x',  'c',         'v',
    'b',       'n',      'm',       ',',  '.',  '/',  K_SHIFT, K_KP_STAR, K_ALT, K_SPACE, K_CAPSLOCK, K_F1, K_F2, K_F3, K_F4, K_F5,
    K_F6,      K_F7,     K_F8,      K_F9, K_F10, 0,   0,    K_KP_HOME, K_KP_UPARROW, K_KP_PGUP, K_KP_MINUS, K_KP_LEFTARROW, K_KP_5, K_KP_RIGHTARROW, K_KP_PLUS, K_KP_END,
    K_KP_DOWNARROW, K_KP_PGDN, K_KP_INS, K_KP_DEL, 0, 0, 0, K_F11, K_F12, 0, 0, 0, 0, 0, 0, 0,
};

static int grey_key(uint32_t code) {
    switch (code) {
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_UP:      return K_UPARROW;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_DOWN:    return K_DOWNARROW;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_LEFT:    return K_LEFTARROW;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_RIGHT:   return K_RIGHTARROW;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_HOME:    return K_HOME;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_END:     return K_END;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_PGUP:    return K_PGUP;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_PGDN:    return K_PGDN;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_INSERT:  return K_INS;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_DEL:     return K_DEL;
        case BSP_INPUT_SCANCODE_ESCAPED_RCTRL:        return K_CTRL;
        case BSP_INPUT_SCANCODE_ESCAPED_RALT:         return K_ALT;
        case BSP_INPUT_SCANCODE_ESCAPED_KPENTER:      return K_KP_ENTER;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_KPSLASH: return K_KP_SLASH;
        case BSP_INPUT_SCANCODE_ESCAPED_LEFTMETA:
        case BSP_INPUT_SCANCODE_ESCAPED_RIGHTMETA:    return K_SUPER;
        default:                                      return 0;
    }
}

static int fn_key(int key) {
    if (key >= K_F1 && key <= K_F6) {
        return key + (K_F7 - K_F1);
    }
    switch (key) {
        case K_UPARROW:    return K_PGUP;
        case K_DOWNARROW:  return K_PGDN;
        case K_LEFTARROW:  return K_HOME;
        case K_RIGHTARROW: return K_END;
        case K_BACKSPACE:  return K_DEL;
        default:           return key;
    }
}

static QueueHandle_t bsp_queue, game_queue;
static TaskHandle_t  drain_handle;
static atomic_bool   events_lost;
static atomic_bool   stopping;

static bool    fn_held;
static uint8_t badge_spaces;    // the badge's three space bars, one bit each
static bool    usb_space_down;  // a USB keyboard's space bar
static int     sent_set1[128];  // the key each held set 1 key was sent as (Fn)

static void key(int k, bool down) {
    Com_QueueEvent(0, SE_KEY, k, down, 0, NULL);
    if (down && k == K_BACKSPACE) {
        Com_QueueEvent(0, SE_CHAR, 'h' - 'a' + 1, 0, 0, NULL);  // what a text field deletes on
    }
}

static void drain_task(void* arg) {
    (void)arg;
    bsp_input_event_t event;
    while (!atomic_load(&stopping)) {
        if (xQueueReceive(bsp_queue, &event, pdMS_TO_TICKS(100)) != pdTRUE) {
            continue;
        }
        if (event.type == INPUT_EVENT_TYPE_ACTION) {
            // Here, not on the engine's task: it must also work while a map
            // loads or the engine hangs.
            if (event.args_action.type == BSP_INPUT_ACTION_TYPE_POWER_BUTTON && event.args_action.state) {
                q3_leave();
            }
            continue;
        }
        if (event.type == INPUT_EVENT_TYPE_NONE) {
            continue;
        }
        if (xQueueSend(game_queue, &event, 0) != pdTRUE) {
            atomic_store(&events_lost, true);
        }
    }
    drain_handle = NULL;
    vTaskDelete(NULL);
}

void q3_input_start(void) {
    if (game_queue != NULL) {
        return;
    }
    if (bsp_input_get_queue(&bsp_queue) != ESP_OK || bsp_queue == NULL) {
        ESP_LOGE(TAG, "No input queue");
        return;
    }
    game_queue = xQueueCreate(128, sizeof(bsp_input_event_t));
    if (game_queue == NULL) {
        ESP_LOGE(TAG, "No memory for the input queue");
        return;
    }
    // The key that started the app in the launcher is not for the game.
    xQueueReset(bsp_queue);
    xTaskCreatePinnedToCore(drain_task, "q3-input", 3072, NULL, 6, &drain_handle, 1);
    // A USB keyboard sends its keys through the same queue; a mouse is read
    // in IN_Frame().
    if (bsp_power_set_usb_host_boost_enabled(true) == ESP_OK && badge_hid_init(bsp_queue) != ESP_OK) {
        ESP_LOGW(TAG, "No USB host");
        bsp_power_set_usb_host_boost_enabled(false);
    }
}

void q3_input_stop(void) {
    atomic_store(&stopping, true);
    if (xTaskGetCurrentTaskHandle() == drain_handle) {
        return;
    }
    for (int i = 0; i < 30 && drain_handle != NULL; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void release_all(void) {
    for (int i = 0; i < 128; i++) {
        if (sent_set1[i]) {
            key(sent_set1[i], false);
            sent_set1[i] = 0;
        }
    }
    if (badge_spaces || usb_space_down) {
        key(K_SPACE, false);
    }
    badge_spaces   = 0;
    usb_space_down = false;
    fn_held        = false;
}

static void handle_scancode(uint32_t raw) {
    const bool     release = (raw & BSP_INPUT_SCANCODE_RELEASE_MODIFIER) != 0;
    const uint32_t code    = raw & ~(uint32_t)BSP_INPUT_SCANCODE_RELEASE_MODIFIER;
    if (code == BSP_INPUT_SCANCODE_FN) {
        fn_held = !release;
        return;
    }
    if (code == BSP_INPUT_SCANCODE_SPACE) {
        // The badge's space bars come as navigation events first; a USB
        // keyboard sends only the scancode.
        if (!release && badge_spaces == 0 && !usb_space_down) {
            usb_space_down = true;
            key(K_SPACE, true);
        } else if (release && usb_space_down) {
            usb_space_down = false;
            key(K_SPACE, false);
        }
        return;
    }
    // A slot in sent_set1 for each k: set 1 keys at their number, grey
    // keys at their number without the 0xe0, which set 1 does not use for
    // the same keys.
    int k;
    int slot;
    if (code >= 0xe000 && code <= 0xe0ff) {
        k  = grey_key(code);
        slot = code & 0x7f;
    } else if (code < 128) {
        k  = set1_keys[code];
        slot = (int)code;
    } else {
        return;
    }
    if (k == 0) {
        return;
    }
    if (release) {
        if (sent_set1[slot]) {
            key(sent_set1[slot], false);
            sent_set1[slot] = 0;
        }
        return;
    }
    if (sent_set1[slot]) {
        return;  // a repeat
    }
    if (fn_held) {
        k = fn_key(k);
    }
    sent_set1[slot] = k;
    key(k, true);
}

static void handle_navigation(const bsp_input_event_args_navigation_t* nav) {
    switch (nav->key) {
        case BSP_INPUT_NAVIGATION_KEY_SPACE_L:
        case BSP_INPUT_NAVIGATION_KEY_SPACE_M:
        case BSP_INPUT_NAVIGATION_KEY_SPACE_R: {
            const uint8_t bit = nav->key == BSP_INPUT_NAVIGATION_KEY_SPACE_L   ? 1
                                : nav->key == BSP_INPUT_NAVIGATION_KEY_SPACE_M ? 2
                                                                               : 4;
            const bool was_down = badge_spaces != 0 || usb_space_down;
            if (nav->state) {
                badge_spaces |= bit;
            } else {
                badge_spaces &= (uint8_t)~bit;
            }
            const bool is_down = badge_spaces != 0 || usb_space_down;
            if (is_down != was_down) {
                key(K_SPACE, is_down);
            }
            break;
        }
        case BSP_INPUT_NAVIGATION_KEY_VOLUME_UP:
        case BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN:
            if (nav->state) {
                const int step = nav->key == BSP_INPUT_NAVIGATION_KEY_VOLUME_UP ? 5 : -5;
                int       vol  = tpk_audio_get_volume() + step;
                tpk_audio_set_volume(vol < 0 ? 0 : (vol > 100 ? 100 : vol));
            }
            break;
        default:
            break;  // the other keys also arrive as scancodes
    }
}

static void handle_keyboard(const bsp_input_event_args_keyboard_t* kb) {
    // .utf8 is right for AltGr characters, .ascii is not (tanmatsu skill)
    const unsigned char c = (unsigned char)(kb->utf8[0] && !kb->utf8[1] ? kb->utf8[0] : kb->ascii);
    if (c >= 32 && c < 127) {
        Com_QueueEvent(0, SE_CHAR, c, 0, 0, NULL);
    }
}

// The mouse's buttons as the engine's keys
static const int mouse_keys[5] = {K_MOUSE1, K_MOUSE2, K_MOUSE3, K_MOUSE4, K_MOUSE5};
static int       mouse_last_x, mouse_last_y, mouse_last_scroll;
static bool      mouse_known;

static void poll_mouse(void) {
    badge_hid_state_t state;
    badge_hid_take_state(&state, true, false);
    if (!state.mouse_seen) {
        return;
    }
    if (mouse_known) {
        const int dx = state.mouse_x - mouse_last_x, dy = state.mouse_y - mouse_last_y;
        if (dx || dy) {
            Com_QueueEvent(0, SE_MOUSE, dx, dy, 0, NULL);
        }
        for (int s = state.mouse_scroll - mouse_last_scroll; s != 0; s += s > 0 ? -1 : 1) {
            const int wheel = s > 0 ? K_MWHEELUP : K_MWHEELDOWN;
            key(wheel, true);
            key(wheel, false);
        }
    }
    mouse_known       = true;
    mouse_last_x      = state.mouse_x;
    mouse_last_y      = state.mouse_y;
    mouse_last_scroll = state.mouse_scroll;
    for (int i = 0; i < 5; i++) {
        if (state.mouse_pressed & (1 << i)) {
            key(mouse_keys[i], true);
        }
        if (state.mouse_released & (1 << i)) {
            key(mouse_keys[i], false);
        }
    }
}

void IN_Frame(void) {
    // The event pump runs in the menu and on a pause screen too: progress
    // for the stall detector (tpk_crashlog.h).
    tpk_crashlog_progress();
    if (game_queue == NULL) {
        return;
    }
    if (atomic_exchange(&events_lost, false)) {
        ESP_LOGW(TAG, "Input events lost: letting go of every key");
        release_all();
    }
    bsp_input_event_t event;
    while (xQueueReceive(game_queue, &event, 0) == pdTRUE) {
        switch (event.type) {
            case INPUT_EVENT_TYPE_SCANCODE:
                handle_scancode(event.args_scancode.scancode);
                break;
            case INPUT_EVENT_TYPE_NAVIGATION:
                handle_navigation(&event.args_navigation);
                break;
            case INPUT_EVENT_TYPE_KEYBOARD:
                handle_keyboard(&event.args_keyboard);
                break;
            default:
                break;
        }
    }
    poll_mouse();
}

void IN_Init(void* window) {
    (void)window;
    // Not "0": the engine then takes the mouse's movement.
    Cvar_Get("in_mouse", "1", CVAR_ARCHIVE);
}
void IN_Shutdown(void) {}
void IN_Restart(void) {}
