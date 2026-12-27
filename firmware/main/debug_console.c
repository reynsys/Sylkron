// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
// Sylkron - USB debug console.
// Commands (send a line over /dev/ttyACM0):
//   snap      -> screenshot as base64 RGB565 between "#SNAP <w> <h>" and "#END"
//   tile <n>  -> show tile n (0 = face, 1 = settings)
//   steplog 1|0 -> stream motion magnitudes (mg) for step tuning; imu -> IMU registers
//   steprec   -> the last walk test recording;  pmu -> charger registers;  locks -> power locks
//   wifiscan / wifinow -> look for networks / fetch weather;  swipe l|r|u|d -> pretend a swipe;  beep;  restart
//   town <name> -> look up a town
//   tap x y / drag x0 y0 x1 y1 -> pretend finger
//   batlog    -> battery log (every 10 min); "batlog clear" empties it
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "mbedtls/base64.h"
#include "esp_log.h"
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "ui.h"
#include "hw.h"
#include "batlog.h"
#include "wifi_wx.h"
#include "esp_heap_caps.h"
#include "ui_common.h"
#include "esp_pm.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "sound.h"
#include "activity.h"

static void send_snapshot(void)
{
    bsp_display_lock(0);
    lv_obj_t *src = lv_obj_get_child_count(lv_layer_top()) ? lv_layer_top() : lv_screen_active();   // overlays first
    lv_draw_buf_t *snap = lv_snapshot_take(src, LV_COLOR_FORMAT_RGB565);
    bsp_display_unlock();
    if (!snap) { printf("#ERR snapshot\n"); return; }
    const uint8_t *data = snap->data;
    uint32_t w = snap->header.w, h = snap->header.h, stride = snap->header.stride;
    printf("#SNAP %lu %lu\n", (unsigned long)w, (unsigned long)h);
    static unsigned char out[1100];
    for (uint32_t y = 0; y < h; y++) {
        size_t olen = 0;
        mbedtls_base64_encode(out, sizeof(out), &olen, data + y * stride, w * 2);
        fwrite(out, 1, olen, stdout);
        fputc('\n', stdout);
        if ((y & 15) == 0) fflush(stdout);
    }
    printf("#END\n");
    fflush(stdout);
    bsp_display_lock(0);
    lv_draw_buf_destroy(snap);
    bsp_display_unlock();
}

// A pretend finger: "tap x y" and "drag x0 y0 x1 y1" go through LVGL's normal touch handling, so
// buttons and swipes can be tested from the PC. Created on first use only.
static struct { int x0, y0, x1, y1; int64_t t0; int ms; } fing;
static void finger_read(lv_indev_t *in, lv_indev_data_t *d)
{
    int64_t t = fing.t0 ? (esp_timer_get_time() - fing.t0) / 1000 : -1;
    if (t >= 0 && t < fing.ms) {
        d->point.x = fing.x0 + (int)((fing.x1 - fing.x0) * t / fing.ms);
        d->point.y = fing.y0 + (int)((fing.y1 - fing.y0) * t / fing.ms);
        d->state = LV_INDEV_STATE_PRESSED;
    } else {
        fing.t0 = 0;
        d->point.x = fing.x1; d->point.y = fing.y1;
        d->state = LV_INDEV_STATE_RELEASED;
    }
}
static void finger(int x0, int y0, int x1, int y1, int ms)
{
    static lv_indev_t *in;
    bsp_display_lock(0);
    if (!in) { in = lv_indev_create(); lv_indev_set_type(in, LV_INDEV_TYPE_POINTER); lv_indev_set_read_cb(in, finger_read); ui_tap_sound(in); }
    fing.x0 = x0; fing.y0 = y0; fing.x1 = x1; fing.y1 = y1; fing.ms = ms;
    fing.t0 = esp_timer_get_time();
    bsp_display_unlock();
    vTaskDelay(pdMS_TO_TICKS(ms + 150));
    printf("#OK\n");
}

static void console_task(void *arg)
{
    char line[64];
    while (1) {
        if (!fgets(line, sizeof(line), stdin)) { vTaskDelay(pdMS_TO_TICKS(50)); continue; }
        if (strncmp(line, "snap", 4) == 0) send_snapshot();
        else if (strncmp(line, "batlog clear", 12) == 0) { batlog_clear(); printf("#OK\n"); }
        else if (strncmp(line, "batlog", 6) == 0) batlog_print();
        else if (strncmp(line, "wifiscan", 8) == 0) { wifiwx_scan_start(); printf("#OK\n"); }
        else if (strncmp(line, "wifinow", 7) == 0) { wifiwx_request(); printf("#OK\n"); }
        else if (strncmp(line, "swipe ", 6) == 0) { bsp_display_lock(0); ui_debug_swipe(line[6]); bsp_display_unlock(); printf("#OK\n"); }
        else if (strncmp(line, "wifipage", 8) == 0) {
            bsp_display_lock(0);
            ui_debug_show_tile(0);
            page_open("WIFI", build_wifi);
            bsp_display_unlock();
            printf("#OK\n");
        }
        else if (strncmp(line, "mem", 3) == 0) printf("#MEM int %u KB (min %u KB, largest %u KB) psram %u KB\n",
            (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024), (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
            (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024), (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
        else if (strncmp(line, "steplog ", 8) == 0) { steps_debug(line[8] == '1'); printf("#OK\n"); }
        else if (strncmp(line, "town ", 5) == 0) {       // like typing a town on the watch
            line[strcspn(line, "\r\n")] = 0;
            bsp_display_lock(0);
            ui_debug_show_tile(0);
            town_done(line + 5);
            bsp_display_unlock();
            printf("#OK\n");
        }
        else if (strncmp(line, "tap ", 4) == 0) { int x, y; if (sscanf(line + 4, "%d %d", &x, &y) == 2) finger(x, y, x, y, 120); }
        else if (strncmp(line, "drag ", 5) == 0) { int a, b, c, d; if (sscanf(line + 5, "%d %d %d %d", &a, &b, &c, &d) == 4) finger(a, b, c, d, 250); }
        else if (strncmp(line, "steprec", 7) == 0) steps_rec_dump();
        else if (strncmp(line, "pmu", 3) == 0) hw_pmu_dump();
        else if (strncmp(line, "locks", 5) == 0) { esp_pm_dump_locks(stdout); printf("#END\n"); }
        else if (strncmp(line, "beep", 4) == 0) {          // beep = click, beep 1 = message chime
            sound_play(line[4] == ' ' && line[5] == '1' ? SND_NOTIFY : SND_TAP);
            printf("#OK\n");
        }
        else if (strncmp(line, "sounds", 6) == 0) printf("#SOUNDS %lu\n", (unsigned long)sound_played());
        else if (strncmp(line, "restart", 7) == 0) { activity_flush(); esp_restart(); }
        else if (strncmp(line, "imuw ", 5) == 0) {
            unsigned r, v;
            if (sscanf(line + 5, "%x %x", &r, &v) == 2) hw_imu_write(r, v);
            printf("#OK\n");
        }
        else if (strncmp(line, "imu", 3) == 0) { bsp_display_lock(0); hw_imu_dump(); bsp_display_unlock(); }
        else if (strncmp(line, "accel", 5) == 0) {
            float g[3] = {0};
            bsp_display_lock(0);
            bool ok = hw_accel_read(g);
            uint32_t st = hw_steps_raw();
            bsp_display_unlock();
            printf("#ACCEL %d %.3f %.3f %.3f steps=%lu\n", ok, g[0], g[1], g[2], (unsigned long)st);
        }
        else if (strncmp(line, "sleep ", 6) == 0) {
            bsp_display_lock(0);
            ui_debug_sleep(atoi(line + 6));
            bsp_display_unlock();
            printf("#OK\n");
        }
        else if (strncmp(line, "app ", 4) == 0) {
            bsp_display_lock(0);
            ui_debug_show_tile(1);
            apps_open(atoi(line + 4));
            bsp_display_unlock();
            printf("#OK\n");
        }
        else if (strncmp(line, "group ", 6) == 0) {
            bsp_display_lock(0);
            ui_debug_show_tile(1);
            apps_open_group(atoi(line + 6));
            bsp_display_unlock();
            printf("#OK\n");
        }
        else if (strncmp(line, "scroll ", 7) == 0) {
            bsp_display_lock(0);
            ui_debug_scroll(atoi(line + 7));
            bsp_display_unlock();
            printf("#OK\n");
        }
        else if (strncmp(line, "tile ", 5) == 0) {
            bsp_display_lock(0);
            ui_debug_show_tile(line[5] - '0');
            bsp_display_unlock();
            printf("#OK\n");
        }
    }
}

void debug_console_start(void)
{
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    cfg.rx_buffer_size = 256;
    cfg.tx_buffer_size = 4096;
    usb_serial_jtag_driver_install(&cfg);
    usb_serial_jtag_vfs_use_driver();
    setvbuf(stdin, NULL, _IONBF, 0);
    xTaskCreate(console_task, "dbg", 6144, NULL, 2, NULL);
}
