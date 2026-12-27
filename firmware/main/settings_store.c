// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
#include "settings_store.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include <stddef.h>
#include <string.h>

#define NS  "damn"
#define KEY "settings"
#define VERSION 8

settings_t g_settings = { .theme = 0, .brightness = 80, .timeout_s = 15, .sleep_mode = 0, .step_goal = 8000, .wrist_raise = 1, .sound = 1, .bluetooth = 1, .anim = 1, .wifi_wx = 0, .volume = 2, .click = 1 };

typedef struct { uint8_t version; settings_t s; } blob_t;

void settings_load(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    blob_t b;
    size_t len = sizeof(b);
    // Fields are only ever appended, so an older blob (v4+) is copied over the defaults and the
    // new fields keep their default values.
    if (nvs_get_blob(h, KEY, &b, &len) == ESP_OK && b.version >= 4 && b.version <= VERSION &&
        len > offsetof(blob_t, s) && len <= sizeof(b)) {
        settings_t def = g_settings;
        size_t n = len - offsetof(blob_t, s);
        memcpy(&def, &b.s, n);
        if (b.version < 7) def.volume = 2;      // sits in what was padding before
        if (b.version < 8) def.click = 1;
        g_settings = def;
    }
    nvs_close(h);
    if (g_settings.brightness < 10 || g_settings.brightness > 100) g_settings.brightness = 80;
    if (g_settings.timeout_s < 5 || g_settings.timeout_s > 600) g_settings.timeout_s = 15;
    if (g_settings.sleep_mode > 1) g_settings.sleep_mode = 0;
    if (g_settings.step_goal < 1000 || g_settings.step_goal > 30000) g_settings.step_goal = 8000;
    if (g_settings.wrist_raise > 1) g_settings.wrist_raise = 1;
    if (g_settings.sound > 1) g_settings.sound = 1;
    if (g_settings.bluetooth > 1) g_settings.bluetooth = 1;
    if (g_settings.anim > 1) g_settings.anim = 1;
    if (g_settings.volume > 2) g_settings.volume = 2;
    if (g_settings.click > 2) g_settings.click = 1;
    if (g_settings.wifi_wx > 1) g_settings.wifi_wx = 0;
    ESP_LOGI("settings", "theme=%d brightness=%d timeout=%ds", g_settings.theme, g_settings.brightness, g_settings.timeout_s);
}

void settings_save(void)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    blob_t b = { .version = VERSION, .s = g_settings };
    nvs_set_blob(h, KEY, &b, sizeof(b));
    nvs_commit(h);
    nvs_close(h);
}
