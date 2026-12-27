// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
// Sylkron - user settings saved in flash (NVS)
#pragma once
#include <stdint.h>

typedef struct {
    uint8_t  theme;        // index into THEMES
    uint8_t  brightness;   // 10..100 %
    uint16_t timeout_s;    // full-brightness time after last activity
    uint8_t  sleep_mode;   // what happens after the timeout: 0 = dim (always on), 1 = screen off
    uint16_t step_goal;    // daily step goal
    uint8_t  wrist_raise;  // 1 = raising the wrist wakes the screen
    uint8_t  sound;        // 1 = beeps for notifications, alarms, timer
    // v5
    uint8_t  bluetooth;    // 1 = Bluetooth on (phone link); 0 = radio completely idle
    uint8_t  anim;         // 1 = spinning arcs on the face
    // v6
    uint8_t  wifi_wx;      // 1 = fetch weather over WiFi when the phone hasn't sent any for an hour
    // v7
    uint8_t  volume;       // 0 low, 1 medium, 2 high
    // v8
    uint8_t  click;        // press sound: 0 soft, 1 tick, 2 wood
} settings_t;

extern settings_t g_settings;

void settings_load(void);
void settings_save(void);
