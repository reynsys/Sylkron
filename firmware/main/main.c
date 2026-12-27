// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
// Sylkron - firmware entry point (version in version.h)

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "hw.h"
#include "version.h"
#include "settings_store.h"
#include "ui.h"
#include "ble.h"
#include "alarms.h"
#include "sound.h"
#include "batlog.h"
#include "wifi_wx.h"

void app_main(void)
{
    ESP_LOGI("damn", "" FW_NAME " v" FW_VERSION " starting");
    settings_load();
    alarms_load();
    batlog_load();

    bsp_display_start();          // display, touch and the shared I2C bus
    bsp_display_lock(0);          // touch runs on the same I2C bus from the LVGL task
    ESP_ERROR_CHECK(hw_init());
    steps_start();
    ui_init();
    bsp_display_unlock();
    sound_init();
    ble_start();
    wifiwx_start();
    debug_console_start();
    ESP_LOGI("damn", "free internal RAM %u KB, PSRAM %u KB", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024), (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}
