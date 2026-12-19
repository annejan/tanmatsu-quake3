// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Wi-Fi for network play, from tanmatsu-redalert's main/network.c: the radio
// stays off until the game asks for an address (q3_net.c). Then: power for
// the ESP32-C6, ESP-Hosted, and the strongest network that the launcher has
// stored. With the radio on, SD card reads can stall now and then.
#include <stdlib.h>
#include <string.h>

#include "bsp/power.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "tpk_crashlog.h"
#include "wifi.h"
#include "wifi_connection.h"
#include "wifi_remote.h"
#include "wifi_settings.h"

#include "q3_port.h"

static const char TAG[] = "wifi";

void wifi_radio_off(void) {
    bsp_radio_state_t state = BSP_POWER_RADIO_STATE_OFF;
    bsp_power_get_radio_state(&state);
    if (state != BSP_POWER_RADIO_STATE_OFF) {
        bsp_power_set_radio_state(BSP_POWER_RADIO_STATE_OFF);
    }
}

// Why the access point let us go (wifi_err_reason_t).
static void on_disconnected(void* arg, esp_event_base_t base, int32_t id, void* data) {
    (void)arg, (void)base, (void)id;
    const wifi_event_sta_disconnected_t* event = data;
    ESP_LOGW(TAG, "Disconnected, reason %d, signal %d dBm", event->reason, event->rssi);
}

static bool start_radio(void) {
    static bool radio_ready, stack_ready;

    if (!radio_ready) {
        // ESP-Hosted does not survive being opened again on a live link.
        wifi_radio_off();
        vTaskDelay(pdMS_TO_TICKS(100));
        bsp_power_set_radio_state(BSP_POWER_RADIO_STATE_APPLICATION);
        if (wifi_remote_initialize() != ESP_OK) {
            ESP_LOGE(TAG, "The radio does not answer");
            return false;
        }
        radio_ready = true;
    }
    // Before wifi_connection_is_connected(): it reads an event group that
    // only exists once the stack is up.
    if (!stack_ready) {
        if (wifi_connection_init_stack() != ESP_OK) {
            ESP_LOGE(TAG, "The network stack does not start");
            return false;
        }
        stack_ready = true;
        esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_disconnected, NULL);
    }
    return true;
}

// The slot of the stored network with the strongest signal, -1 for none.
static int find_network(void) {
    int               best = -1, best_rssi = -1000;
    uint16_t          count   = 0;
    wifi_ap_record_t* records = calloc(32, sizeof(wifi_ap_record_t));

    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_start();
    // A scan can come back empty or miss most networks (4 of 16, once): scan
    // until a stored one is there. Count the records:
    // esp_wifi_scan_get_ap_num() always says 0 over ESP-Hosted.
    for (int scan = 0; records != NULL && scan < 3 && best < 0; scan++) {
        count = 32;
        if (esp_wifi_scan_start(NULL, true) != ESP_OK || esp_wifi_scan_get_ap_records(&count, records) != ESP_OK) {
            count = 0;
        }
        for (int slot = 0; slot < WIFI_SETTINGS_MAX && count > 0; slot++) {
            wifi_settings_t settings;
            if (wifi_settings_get((uint8_t)slot, &settings) != ESP_OK) continue;
            for (int r = 0; r < count; r++) {
                if (strncmp((const char*)records[r].ssid, settings.ssid, sizeof(settings.ssid)) == 0 &&
                    records[r].rssi > best_rssi) {
                    best = slot, best_rssi = records[r].rssi;
                }
            }
        }
        if (best < 0) ESP_LOGW(TAG, "Scan %d: %u networks, none of them stored", scan + 1, count);
    }
    free(records);
    ESP_LOGI(TAG, "%u networks in range; the best stored one is slot %d, %d dBm", count, best, best_rssi);
    // The events of this stop must not arrive during the connect.
    esp_wifi_stop();
    vTaskDelay(pdMS_TO_TICKS(800));
    return best;
}

static bool join(void) {
    if (!start_radio()) return false;
    if (wifi_connection_is_connected()) return true;

    const int slot = find_network();
    if (slot < 0) return false;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (wifi_connection_connect((uint16_t)slot, 3) != ESP_OK) break;
        const int64_t started = esp_timer_get_time();
        if (wifi_connection_await(15000)) {
            const esp_netif_ip_info_t* ip = wifi_get_ip_info();
            if (ip != NULL) ESP_LOGI(TAG, "Connected, address " IPSTR, IP2STR(&ip->ip));
            // With power save on, a packet waits up to 800 ms in the access
            // point (measured with ping from a PC).
            const esp_err_t res = esp_wifi_set_ps(WIFI_PS_NONE);
            if (res != ESP_OK) ESP_LOGW(TAG, "Power save stays on: %s", esp_err_to_name(res));
            return true;
        }
        if (esp_timer_get_time() - started > 2000000) break;  // not a late event of the attempt before
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    wifi_connection_disconnect();
    return false;
}

static SemaphoreHandle_t done;
static bool              joined;

static void join_task(void* arg) {
    (void)arg;
    joined = join();
    xSemaphoreGive(done);
    vTaskDelete(NULL);
}

// The engine's stack is in PSRAM, and the stored networks are in flash: a
// task with its stack in internal RAM reads them. The game waits.
bool q3_wifi_start(void) {
    const int64_t started = esp_timer_get_time();

    if (done == NULL) done = xSemaphoreCreateBinary();
    ESP_LOGI(TAG, "Joining; internal %u free, PSRAM %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    if (xTaskCreatePinnedToCore(join_task, "wifi-join", 8192, NULL, 5, NULL, 1) != pdPASS) return false;
    tpk_crashlog_pause(true);
    xSemaphoreTake(done, portMAX_DELAY);
    tpk_crashlog_pause(false);
    ESP_LOGI(TAG, "%s after %d ms; internal %u free, PSRAM %u", joined ? "Joined" : "Not joined",
             (int)((esp_timer_get_time() - started) / 1000), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    return joined;
}
