// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
// Sylkron - apps menu and apps (messages, music, timer, stopwatch, alarms,
// weather, find phone, settings, about). Each app is a full-screen page (see ui_common.h).

#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "ui_common.h"
#include "hw.h"
#include "ble.h"
#include "alarms.h"
#include "sound.h"
#include "activity.h"
#include "batlog.h"
#include "version.h"
#include "settings_store.h"
#include "wifi_wx.h"

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }
static void rebuild_async(void *a) { page_rebuild(); }

// ================================================================ MESSAGES
static void notif_dismiss_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    ble_lock();
    ble_state_t *s = ble_state();
    int32_t id = -1;
    if (idx < s->notif_count) {
        id = s->notif[idx].id;
        memmove(&s->notif[idx], &s->notif[idx + 1], sizeof(notif_t) * (s->notif_count - idx - 1));
        s->notif_count--;
    }
    ble_unlock();
    if (id >= 0) ble_send_notif_dismiss(id);
    lv_async_call(rebuild_async, NULL);
}

static void notif_clear_cb(lv_event_t *e)
{
    ble_lock();
    ble_state()->notif_count = 0;
    ble_unlock();
    lv_async_call(rebuild_async, NULL);
}

static int build_messages(lv_obj_t *p)
{
    ble_lock();
    ble_state_t *s = ble_state();
    int n = s->notif_count;
    static notif_t copy[NOTIF_MAX];
    memcpy(copy, s->notif, sizeof(notif_t) * n);
    bool conn = s->connected;
    ble_unlock();

    if (n == 0) {
        mk_label(p, &font_raj_20, CX, 200, 330, LV_TEXT_ALIGN_CENTER, 1, T->txt, "NO MESSAGES");
        mk_label(p, &font_mono_17, CX, 236, 360, LV_TEXT_ALIGN_CENTER, 0, GREY,
                 conn ? "Phone connected" : "Phone not connected");
        return 300;
    }
    int y = 96;
    for (int i = 0; i < n; i++) {
        notif_t *m = &copy[i];
        lv_obj_t *card = lv_obj_create(p);
        lv_obj_remove_style_all(card);
        lv_obj_set_pos(card, 40, y);
        lv_obj_set_width(card, 330);
        lv_obj_set_height(card, LV_SIZE_CONTENT);
        lv_obj_set_style_border_side(card, LV_BORDER_SIDE_LEFT, 0);
        lv_obj_set_style_border_color(card, C(T->hud), 0);
        lv_obj_set_style_border_width(card, 3, 0);
        lv_obj_set_style_pad_left(card, 12, 0);
        lv_obj_set_style_pad_ver(card, 4, 0);
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(card, 2, 0);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_GESTURE_BUBBLE);
        lv_obj_add_event_cb(card, notif_dismiss_cb, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)i);
        char hdr[48];
        snprintf(hdr, sizeof(hdr), "%s  %02d:%02d", m->src[0] ? m->src : "MESSAGE", m->hour, m->min);
        for (char *c = hdr; *c; c++) if (*c >= 'a' && *c <= 'z') *c -= 32;
        lv_obj_t *l1 = lv_label_create(card);
        lv_obj_set_style_text_font(l1, &font_mono_17, 0);
        lv_obj_set_style_text_color(l1, C(T->hud), 0);
        lv_obj_set_style_text_letter_space(l1, 1, 0);
        lv_label_set_text(l1, hdr);
        lv_obj_t *l2 = lv_label_create(card);
        lv_obj_set_style_text_font(l2, &font_raj_28, 0);
        lv_obj_set_style_text_color(l2, C(T->txt), 0);
        lv_obj_set_width(l2, 310);
        lv_label_set_long_mode(l2, LV_LABEL_LONG_DOT);
        lv_label_set_text(l2, m->title);
        lv_obj_t *l3 = lv_label_create(card);
        lv_obj_set_style_text_font(l3, &font_mono_17, 0);
        lv_obj_set_style_text_color(l3, C(GREY), 0);
        lv_obj_set_width(l3, 310);
        lv_label_set_long_mode(l3, LV_LABEL_LONG_WRAP);
        lv_label_set_text(l3, m->body);
        lv_obj_update_layout(card);
        y += lv_obj_get_height(card) + 14;
    }
    mk_label(p, &font_mono_17, CX, y + 16, 360, LV_TEXT_ALIGN_CENTER, 0, T->hud2, "Hold a message to remove it");
    mk_button(p, 115, y + 32, 180, 48, false, "CLEAR ALL", notif_clear_cb, 0);
    return y + 86;
}

// ================================================================ MUSIC
static lv_obj_t *mus_track, *mus_artist, *mus_play;
static void music_cb(lv_event_t *e)
{
    const char *cmd = (const char *)lv_event_get_user_data(e);
    ble_send_music(cmd);
}

static void music_refresh(lv_timer_t *t)
{
    static uint32_t seen = UINT32_MAX;
    ble_lock();
    ble_state_t *s = ble_state();
    if (s->music_seq != seen || !t) {
        seen = s->music_seq;
        lv_label_set_text(mus_track, s->music_track[0] ? s->music_track : (s->connected ? "Nothing playing" : "Phone not connected"));
        lv_label_set_text(mus_artist, s->music_artist);
        lv_label_set_text(lv_obj_get_child(mus_play, 0), s->music_playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
    }
    ble_unlock();
}

static lv_obj_t *icon_button(lv_obj_t *p, int x, int y, int w, int h, const char *sym, const char *cmd, bool big)
{
    lv_obj_t *b = mk_button(p, x, y, w, h, big, NULL, music_cb, (intptr_t)cmd);
    lv_obj_t *l = lv_label_create(b);
    lv_obj_set_style_text_font(l, big ? &lv_font_montserrat_26 : &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(l, C(big ? T->txt : T->hud), 0);
    lv_label_set_text(l, sym);
    lv_obj_center(l);
    return b;
}

static int build_music(lv_obj_t *p)
{
    mk_label(p, &font_raj_20, CX, 112, 330, LV_TEXT_ALIGN_CENTER, 3, T->hud2, "NOW PLAYING");
    mus_track = mk_label(p, &font_raj_28, CX, 156, 330, LV_TEXT_ALIGN_CENTER, 0, T->txt, "");
    lv_label_set_long_mode(mus_track, LV_LABEL_LONG_SCROLL_CIRCULAR);
    mus_artist = mk_label(p, &font_mono_17, CX, 186, 330, LV_TEXT_ALIGN_CENTER, 0, GREY, "");
    lv_label_set_long_mode(mus_artist, LV_LABEL_LONG_DOT);
    icon_button(p, 45, 232, 90, 76, LV_SYMBOL_PREV, "previous", false);
    mus_play = icon_button(p, 150, 222, 110, 96, LV_SYMBOL_PLAY, "playpause", true);
    icon_button(p, 275, 232, 90, 76, LV_SYMBOL_NEXT, "next", false);
    icon_button(p, 80, 342, 110, 60, LV_SYMBOL_VOLUME_MID, "volumedown", false);
    icon_button(p, 220, 342, 110, 60, LV_SYMBOL_VOLUME_MAX, "volumeup", false);
    music_refresh(NULL);
    page_set_timer(lv_timer_create(music_refresh, 300, NULL));
    return 420;
}

// ================================================================ TIMER
static bool tmr_running, tmr_fired;
static int64_t tmr_end_ms;
static int32_t tmr_left_ms = 5 * 60 * 1000, tmr_set_ms = 5 * 60 * 1000;
static lv_obj_t *tmr_lbl, *tmr_arc;

static int32_t timer_left(void) { return tmr_running ? (int32_t)(tmr_end_ms - now_ms()) : tmr_left_ms; }

static void timer_show(lv_timer_t *t)
{
    int32_t left = timer_left();
    if (left < 0) left = 0;
    int s = (left + 999) / 1000;
    lv_label_set_text_fmt(tmr_lbl, "%02d:%02d", s / 60, s % 60);
    lv_arc_set_value(tmr_arc, tmr_set_ms ? (int)(1000LL * left / tmr_set_ms) : 0);
}

static void timer_preset_cb(lv_event_t *e)
{
    tmr_set_ms = tmr_left_ms = (int32_t)(intptr_t)lv_event_get_user_data(e) * 60 * 1000;
    tmr_running = false;
    timer_show(NULL);
}

static void timer_go_cb(lv_event_t *e)
{
    if (tmr_running) { tmr_left_ms = timer_left(); tmr_running = false; }
    else if (tmr_left_ms > 0) { tmr_end_ms = now_ms() + tmr_left_ms; tmr_running = true; tmr_fired = false; }
    lv_async_call(rebuild_async, NULL);
}

static void timer_reset_cb(lv_event_t *e)
{
    tmr_running = false;
    tmr_left_ms = tmr_set_ms;
    lv_async_call(rebuild_async, NULL);
}

static int build_timer(lv_obj_t *p)
{
    tmr_arc = lv_arc_create(p);
    lv_obj_set_size(tmr_arc, 210, 210);
    lv_obj_set_pos(tmr_arc, CX - 105, 88);
    lv_arc_set_rotation(tmr_arc, 270);
    lv_arc_set_bg_angles(tmr_arc, 0, 360);
    lv_arc_set_range(tmr_arc, 0, 1000);
    lv_obj_remove_style(tmr_arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(tmr_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(tmr_arc, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_color(tmr_arc, C(T->dim), LV_PART_MAIN);
    lv_obj_set_style_arc_width(tmr_arc, 8, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(tmr_arc, C(T->hud), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(tmr_arc, false, LV_PART_INDICATOR);
    tmr_lbl = mk_label(p, &font_raj_64, CX, 214, 200, LV_TEXT_ALIGN_CENTER, 1, T->txt, "");
    static const int PRESETS[] = {1, 3, 5, 10, 15, 30};
    for (int i = 0; i < 6; i++) {
        char t[8];
        snprintf(t, sizeof(t), "%dm", PRESETS[i]);
        mk_button(p, 45 + (i % 3) * 110, 312 + (i / 3) * 54, 100, 46, tmr_set_ms == PRESETS[i] * 60000, t, timer_preset_cb, PRESETS[i]);
    }
    mk_button(p, 45, 426, 154, 52, true, tmr_running ? "PAUSE" : "START", timer_go_cb, 0);
    mk_button(p, 211, 426, 154, 52, false, "RESET", timer_reset_cb, 0);
    timer_show(NULL);
    page_set_timer(lv_timer_create(timer_show, 250, NULL));
    return 480;
}

// ================================================================ STOPWATCH
static bool sw_running;
static int64_t sw_start_ms, sw_acc_ms;
static int64_t sw_laps[4];
static int sw_nlaps;
static lv_obj_t *sw_lbl, *sw_cs;

static int64_t sw_elapsed(void) { return sw_acc_ms + (sw_running ? now_ms() - sw_start_ms : 0); }

static void sw_show(lv_timer_t *t)
{
    int64_t e = sw_elapsed();
    int m = (int)(e / 60000), s = (int)(e / 1000 % 60), cs = (int)(e / 10 % 100);
    lv_label_set_text_fmt(sw_lbl, "%02d:%02d", m % 100, s);
    lv_label_set_text_fmt(sw_cs, ".%02d", cs);
}

static void sw_go_cb(lv_event_t *e)
{
    if (sw_running) { sw_acc_ms += now_ms() - sw_start_ms; sw_running = false; }
    else { sw_start_ms = now_ms(); sw_running = true; }
    lv_async_call(rebuild_async, NULL);
}

static void sw_lap_cb(lv_event_t *e)
{
    if (sw_running) {
        memmove(&sw_laps[1], &sw_laps[0], sizeof(sw_laps[0]) * 3);
        sw_laps[0] = sw_elapsed();
        if (sw_nlaps < 4) sw_nlaps++;
    } else {
        sw_acc_ms = 0;
        sw_nlaps = 0;
    }
    lv_async_call(rebuild_async, NULL);
}

static int build_stopwatch(lv_obj_t *p)
{
    sw_lbl = mk_label(p, &font_time_104, CX - 20, 210, 300, LV_TEXT_ALIGN_CENTER, 0, T->txt, "");
    sw_cs = mk_label(p, &font_mono_22, 330, 206, 60, LV_TEXT_ALIGN_LEFT, 0, T->hud, "");
    for (int i = 0; i < sw_nlaps; i++) {
        int64_t v = sw_laps[i];
        char t[32];
        snprintf(t, sizeof(t), "LAP %d   %02d:%02d.%02d", sw_nlaps - i, (int)(v / 60000), (int)(v / 1000 % 60), (int)(v / 10 % 100));
        mk_label(p, &font_mono_17, CX, 256 + i * 26, 340, LV_TEXT_ALIGN_CENTER, 1, i ? GREY : T->hud, t);
    }
    mk_button(p, 45, 370, 154, 60, true, sw_running ? "STOP" : "START", sw_go_cb, 0);
    mk_button(p, 211, 370, 154, 60, false, sw_running ? "LAP" : "RESET", sw_lap_cb, 0);
    sw_show(NULL);
    page_set_timer(lv_timer_create(sw_show, 50, NULL));
    return 440;
}

// ================================================================ ALARMS
static void alarm_adj_cb(lv_event_t *e)
{
    intptr_t v = (intptr_t)lv_event_get_user_data(e);
    int i = v / 100, op = v % 100;
    walarm_t *a = alarms_watch(i);
    if (op == 0) a->hour = (a->hour + 23) % 24;
    else if (op == 1) a->hour = (a->hour + 1) % 24;
    else if (op == 2) a->min = (a->min + 55) % 60;
    else if (op == 3) a->min = (a->min + 5) % 60;
    else if (op == 4) a->on = !a->on;
    else if (op == 5) a->days = a->days == 0 ? 0x7F : a->days == 0x7F ? 0x1F : a->days == 0x1F ? 0x60 : 0;
    alarms_save();
    lv_async_call(rebuild_async, NULL);
}

static const char *days_txt(uint8_t d)
{
    return d == 0 ? "ONCE" : d == 0x7F ? "DAILY" : d == 0x1F ? "MON-FRI" : d == 0x60 ? "SAT-SUN" : "CUSTOM";
}

static void small_btn(lv_obj_t *p, int x, int y, const char *t, intptr_t v)
{
    mk_button(p, x, y, 50, 42, false, t, alarm_adj_cb, v);
}

static void phone_alarm_cb(lv_event_t *e)
{
    ble_phone_alarm_toggle((int)(intptr_t)lv_event_get_user_data(e));
    lv_async_call(rebuild_async, NULL);
}

static int build_alarms(lv_obj_t *p)
{
    int y = 92;
    for (int i = 0; i < WATCH_ALARMS; i++) {
        walarm_t *a = alarms_watch(i);
        char t[8];
        snprintf(t, sizeof(t), "%02d:%02d", a->hour, a->min);
        small_btn(p, 40, y + 6, "H-", i * 100 + 0);
        small_btn(p, 92, y + 6, "H+", i * 100 + 1);
        mk_label(p, &font_raj_28, CX, y + 38, 120, LV_TEXT_ALIGN_CENTER, 1, a->on ? T->txt : GREY, t);
        small_btn(p, 266, y + 6, "M-", i * 100 + 2);
        small_btn(p, 318, y + 6, "M+", i * 100 + 3);
        mk_button(p, 40, y + 54, 160, 40, false, days_txt(a->days), alarm_adj_cb, i * 100 + 5);
        mk_button(p, 210, y + 54, 160, 40, a->on, a->on ? "ON" : "OFF", alarm_adj_cb, i * 100 + 4);
        y += 120;
    }
    ble_lock();
    ble_state_t *s = ble_state();
    int n = s->alarm_count;
    phone_alarm_t pa[PHONE_ALARMS_MAX];
    memcpy(pa, s->alarms, sizeof(pa));
    ble_unlock();
    section_label(p, y + 14, "FROM PHONE (GADGETBRIDGE)");
    y += 30;
    if (n == 0) { mk_label(p, &font_mono_17, 45, y + 18, 320, LV_TEXT_ALIGN_LEFT, 0, GREY, "None"); y += 30; }
    for (int i = 0; i < n; i++) {
        char t[40];
        snprintf(t, sizeof(t), "%02d:%02d  %s", pa[i].hour, pa[i].min, days_txt(pa[i].rep & 0x7F));
        mk_label(p, &font_mono_17, 45, y + 28, 210, LV_TEXT_ALIGN_LEFT, 1, pa[i].on ? T->txt : GREY, t);
        mk_button(p, 260, y, 110, 42, pa[i].on, pa[i].on ? "ON" : "OFF", phone_alarm_cb, i);
        y += 52;
    }
    return y + 10;
}

// ================================================================ WEATHER
static uint32_t wx_seq_shown;
static char wx_status_shown[48];
static int64_t wx_asked_us;               // when REFRESH was pressed (0 = not waiting)
static uint32_t wx_asked_seq;

// What the line under the weather says
static void weather_line(char *o, size_t n, bool conn, uint32_t seq)
{
    int64_t since = wx_asked_us ? (esp_timer_get_time() - wx_asked_us) / 1000000 : -1;
    bool got = wx_asked_us && seq != wx_asked_seq;
    char wifi[48];
    wifiwx_status(wifi, sizeof(wifi));
    bool wifi_on = g_settings.wifi_wx && wifiwx_configured();
    if (got) { strlcpy(o, "UPDATED", n); return; }
    if (since >= 0 && since < 20) {
        if (wifi_on) strlcpy(o, wifi, n);
        else strlcpy(o, conn ? "ASKING PHONE..." : "PHONE NOT CONNECTED", n);
        return;
    }
    if (since >= 20) {
        if (wifi_on) strlcpy(o, wifi, n);
        else strlcpy(o, conn ? "NO REPLY FROM PHONE (SEE BELOW)" : "PHONE NOT CONNECTED", n);
        return;
    }
    strlcpy(o, wifi_on ? wifi : "", n);
}

static void weather_refresh_cb(lv_event_t *e)
{
    ble_lock();
    wx_asked_seq = ble_state()->weather_seq;
    ble_unlock();
    wx_asked_us = esp_timer_get_time();
    ble_send_weather_request();          // Gadgetbridge (if connected)
    wifiwx_request();                    // WiFi backup (if switched on and set up)
    page_rebuild();
}

// Rebuild the page when new weather arrives or the status line changes
static void weather_tick(lv_timer_t *t)
{
    ble_lock();
    uint32_t seq = ble_state()->weather_seq;
    bool conn = ble_state()->connected;
    ble_unlock();
    char line[48];
    weather_line(line, sizeof(line), conn, seq);
    if (seq != wx_seq_shown || strcmp(line, wx_status_shown)) page_rebuild();
}

const char *wx_icon(int kind)
{
    switch (kind) {
    case WX_KIND_SUN:    return ICO_SUN;
    case WX_KIND_PARTLY: return ICO_PARTLY;
    case WX_KIND_RAIN:   return ICO_RAIN;
    case WX_KIND_SNOW:   return ICO_SNOW;
    case WX_KIND_STORM:  return ICO_STORM;
    case WX_KIND_FOG:    return ICO_FOG;
    default:             return ICO_WEATHER;
    }
}

// icon + value pair used in the details grid
static void wx_cell(lv_obj_t *p, int x, int y, const char *ico, const char *val)
{
    mk_label(p, &font_icon_28, x + 16, y, 36, LV_TEXT_ALIGN_CENTER, 0, T->hud, ico);
    mk_label(p, &font_raj_28, x + 40, y - 1, 130, LV_TEXT_ALIGN_LEFT, 0, T->txt, val);
}

static void weather_wifi_cb(lv_event_t *e) { page_open_child("WIFI", build_wifi); }

static int build_weather(lv_obj_t *p)
{
    static const char *WD[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    ble_lock();
    ble_state_t *s = ble_state();
    bool ok = s->weather_valid, conn = s->connected;
    weather_t w = s->wx;
    wx_seq_shown = s->weather_seq;
    ble_unlock();
    weather_line(wx_status_shown, sizeof(wx_status_shown), conn, wx_seq_shown);
    int y;

    if (!ok) {
        mk_label(p, &font_raj_28, CX, 150, 340, LV_TEXT_ALIGN_CENTER, 1, T->txt, "NO WEATHER YET");
        if (!g_settings.bluetooth) {
            mk_label(p, &font_mono_17, CX, 186, 360, LV_TEXT_ALIGN_CENTER, 0, GREY, "Bluetooth is OFF in Settings");
        } else if (!conn) {
            mk_label(p, &font_mono_17, CX, 186, 360, LV_TEXT_ALIGN_CENTER, 0, GREY, "Phone not connected");
        } else {
            mk_label(p, &font_mono_17, 30, 186, 360, LV_TEXT_ALIGN_LEFT, 0, GREY, "In the Breezy Weather app:");
            mk_label(p, &font_mono_17, 30, 212, 360, LV_TEXT_ALIGN_LEFT, 0, T->txt, "Settings > External modules");
            mk_label(p, &font_mono_17, 30, 236, 360, LV_TEXT_ALIGN_LEFT, 0, T->txt, "> Send Gadgetbridge data ON");
            mk_label(p, &font_mono_17, 30, 266, 360, LV_TEXT_ALIGN_LEFT, 0, GREY, "then pull down to refresh.");
        }
        y = 300;
    } else {
        char b[40];
        // Big icon + temperature
        mk_label(p, &font_icon_56, 120, 166, 70, LV_TEXT_ALIGN_CENTER, 0, T->hud, wx_icon(w.kind));
        snprintf(b, sizeof(b), "%d\xC2\xB0", w.temp);
        mk_label(p, &font_raj_64, 250, 170, 170, LV_TEXT_ALIGN_CENTER, 0, T->txt, b);
        mk_label(p, &font_raj_28, CX, 212, 360, LV_TEXT_ALIGN_CENTER, 1, T->hud, w.txt);
        y = 212;
        bool place = w.loc[0] && strcasecmp(w.loc, "Current location");
        if (place) {
            mk_label(p, &font_icon_28, CX - 70, 244, 30, LV_TEXT_ALIGN_CENTER, 0, T->hud2, ICO_PIN);
            mk_label(p, &font_raj_20, CX - 52, 240, 200, LV_TEXT_ALIGN_LEFT, 1, GREY, w.loc);
            y = 240;
        }
        // Details: high/low, rain chance, humidity, wind
        y += 44;
        snprintf(b, sizeof(b), "%d\xC2\xB0/%d\xC2\xB0", w.hi, w.lo);
        wx_cell(p, 30, y, ICO_TEMP, b);
        snprintf(b, sizeof(b), "%d%%", w.rain);
        wx_cell(p, 220, y, ICO_UMBRELLA, b);
        y += 40;
        snprintf(b, sizeof(b), "%d%%", w.hum);
        wx_cell(p, 30, y, ICO_DROP, b);
        snprintf(b, sizeof(b), "%d km/h", w.wind);
        wx_cell(p, 220, y, ICO_WIND, b);
        // Forecast (from WiFi; Gadgetbridge only sends today)
        y += 44;
        if (w.fc_n) {
            section_label(p, y, "NEXT DAYS");
            y += 10;
            for (int i = 0; i < w.fc_n; i++) {
                y += 40;
                mk_label(p, &font_raj_28, 40, y, 80, LV_TEXT_ALIGN_LEFT, 2, T->txt, WD[w.fc[i].wday % 7]);
                mk_label(p, &font_icon_28, 170, y + 2, 36, LV_TEXT_ALIGN_CENTER, 0, T->hud, wx_icon(w.fc[i].kind));
                snprintf(b, sizeof(b), "%d\xC2\xB0 / %d\xC2\xB0", w.fc[i].hi, w.fc[i].lo);
                mk_label(p, &font_raj_28, 370, y, 160, LV_TEXT_ALIGN_RIGHT, 0, T->txt, b);
            }
            y += 10;
        } else {
            mk_label(p, &font_mono_17, CX, y, 370, LV_TEXT_ALIGN_CENTER, 0, GREY,
                     g_settings.wifi_wx && wifiwx_configured() ? "Forecast: next WiFi update" : "Forecast: set up WiFi below");
            y += 8;
        }
        y += 30;
        snprintf(b, sizeof(b), "%02d:%02d FROM %s", w.h, w.m, w.src == WX_SRC_WIFI ? "WIFI" : "PHONE");
        mk_label(p, &font_raj_20, CX, y, 370, LV_TEXT_ALIGN_CENTER, 2, T->hud2, b);
    }
    y += 28;
    if (wx_status_shown[0]) { mk_label(p, &font_mono_17, CX, y, 380, LV_TEXT_ALIGN_CENTER, 0, T->acc2, wx_status_shown); y += 16; }
    mk_button(p, 115, y, 180, 50, false, "REFRESH", weather_refresh_cb, 0);
    if (!(g_settings.wifi_wx && wifiwx_configured())) {
        y += 58;
        mk_button(p, 115, y, 180, 50, false, "SET UP WIFI", weather_wifi_cb, 0);
    }
    page_set_timer(lv_timer_create(weather_tick, 1000, NULL));
    return y + 60;
}

// ================================================================ KEYBOARD
// Full-page text entry. done() gets the text; it opens the next page itself.
static struct { char title[34], text[65]; int max; void (*done)(const char *txt); } kb;
static lv_obj_t *kb_ta;
static const char *KB_LOWER[] = { "q","w","e","r","t","y","u","i","o","p","\n", "a","s","d","f","g","h","j","k","l","\n",
    "ABC","z","x","c","v","b","n","m","DEL","\n", "123","SPACE","OK","" };
static const char *KB_UPPER[] = { "Q","W","E","R","T","Y","U","I","O","P","\n", "A","S","D","F","G","H","J","K","L","\n",
    "abc","Z","X","C","V","B","N","M","DEL","\n", "123","SPACE","OK","" };
static const char *KB_SYM[] = { "1","2","3","4","5","6","7","8","9","0","\n", "!","@","#","$","%","&","*","(",")","-","\n",
    "+","=","/","?",".",",",":",";","_","DEL","\n", "abc","#+=","SPACE","OK","" };
static const char *KB_SYM2[] = { "[","]","{","}","<",">","\\","|","\n", "~","`","^","\"","'","-","_","\n",
    "+","=","/","?",".",",","DEL","\n", "abc","123","SPACE","OK","" };

static void kb_set(lv_obj_t *m, const char **map)
{
    lv_buttonmatrix_set_map(m, map);
    int id = 0;
    for (int i = 0; map[i][0]; i++) {
        if (map[i][0] == '\n') continue;
        const char *k = map[i];
        int w = !strcmp(k, "SPACE") ? 4 : (!strcmp(k, "OK") || !strcmp(k, "123") || !strcmp(k, "#+=")) ? 2 : 1;
        if (!strcmp(k, "abc") && map != KB_UPPER) w = 2;
        lv_buttonmatrix_set_button_width(m, id, w);
        if (strlen(k) > 1) lv_buttonmatrix_set_button_ctrl(m, id, LV_BUTTONMATRIX_CTRL_CHECKED);     // highlighted
        if (strcmp(k, "DEL")) lv_buttonmatrix_set_button_ctrl(m, id, LV_BUTTONMATRIX_CTRL_NO_REPEAT);
        id++;
    }
}

static void kb_done_async(void *a) { if (kb.done) kb.done(kb.text); }
static void kb_cb(lv_event_t *e)
{
    lv_obj_t *m = lv_event_get_target(e);
    uint32_t id = lv_buttonmatrix_get_selected_button(m);
    if (id == LV_BUTTONMATRIX_BUTTON_NONE) return;
    const char *k = lv_buttonmatrix_get_button_text(m, id);
    if (!k) return;
    if (!strcmp(k, "ABC")) kb_set(m, KB_UPPER);
    else if (!strcmp(k, "abc")) kb_set(m, KB_LOWER);
    else if (!strcmp(k, "123")) kb_set(m, KB_SYM);
    else if (!strcmp(k, "#+=")) kb_set(m, KB_SYM2);
    else if (!strcmp(k, "DEL")) lv_textarea_delete_char(kb_ta);
    else if (!strcmp(k, "SPACE")) lv_textarea_add_char(kb_ta, ' ');
    else if (!strcmp(k, "OK")) { strlcpy(kb.text, lv_textarea_get_text(kb_ta), sizeof(kb.text)); lv_async_call(kb_done_async, NULL); }
    else lv_textarea_add_text(kb_ta, k);
}

static int build_keyboard(lv_obj_t *p)
{
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p, PAGE_NO_SWIPE);
    page_keep_awake(5 * 60 * 1000);
    lv_obj_t *l = mk_label(p, &font_raj_20, CX, 98, 330, LV_TEXT_ALIGN_CENTER, 1, T->hud, kb.title);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_height(l, 26);
    kb_ta = lv_textarea_create(p);
    lv_obj_remove_style_all(kb_ta);
    lv_obj_set_pos(kb_ta, 24, 110);
    lv_obj_set_size(kb_ta, W - 48, 50);
    lv_textarea_set_one_line(kb_ta, true);
    lv_textarea_set_max_length(kb_ta, kb.max);
    lv_obj_set_style_text_font(kb_ta, &font_mono_22, 0);
    lv_obj_set_style_text_color(kb_ta, C(T->txt), 0);
    lv_obj_set_style_border_color(kb_ta, C(T->hud), 0);
    lv_obj_set_style_border_width(kb_ta, 2, 0);
    lv_obj_set_style_pad_hor(kb_ta, 10, 0);
    lv_obj_set_style_pad_ver(kb_ta, 11, 0);
    lv_obj_set_style_border_color(kb_ta, C(T->acc2), LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(kb_ta, 2, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_side(kb_ta, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_add_state(kb_ta, LV_STATE_FOCUSED);
    lv_textarea_set_text(kb_ta, kb.text);

    lv_obj_t *m = lv_buttonmatrix_create(p);
    lv_obj_remove_style_all(m);
    lv_obj_set_pos(m, 6, 170);
    lv_obj_set_size(m, W - 12, 262);
    lv_obj_set_style_pad_row(m, 6, 0);
    lv_obj_set_style_pad_column(m, 4, 0);
    lv_obj_set_style_text_font(m, &font_raj_28, LV_PART_ITEMS);
    lv_obj_set_style_text_color(m, C(T->txt), LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(m, C(0x0a1214), LV_PART_ITEMS);
    lv_obj_set_style_border_color(m, C(T->hud2), LV_PART_ITEMS);
    lv_obj_set_style_border_width(m, 1, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(m, C(T->dim), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_font(m, &font_raj_20, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(m, C(T->hud), LV_PART_ITEMS | LV_STATE_PRESSED);
    kb_set(m, KB_LOWER);
    lv_obj_add_event_cb(m, kb_cb, LV_EVENT_VALUE_CHANGED, NULL);
    return 432;
}

static void kb_open(const char *title, const char *text, int max, void (*done)(const char *))
{
    strlcpy(kb.title, title, sizeof(kb.title));
    strlcpy(kb.text, text, sizeof(kb.text));
    kb.max = max;
    kb.done = done;
    page_open_child("TYPE", build_keyboard);
}

// ================================================================ WIFI (opened from Settings or Weather)
static char ws_shown[48], wn_shown[33];
static char pick_ssid[33];
static bool scan_shown;

static void wifi_tick(lv_timer_t *t)
{
    char st[48];
    wifiwx_status(st, sizeof(st));
    if (strcmp(st, ws_shown)) page_rebuild();
}

static wifiwx_town_t town_list[WIFIWX_TOWN_MAX];
static bool town_shown;
static void town_pick_cb(lv_event_t *e)
{
    wifiwx_set_town(&town_list[(int)(intptr_t)lv_event_get_user_data(e)]);
    page_open("CONNECTIONS", build_connections);
    page_open_child("WIFI", build_wifi);
}
static void town_tick(lv_timer_t *t) { if (wifiwx_town_searching() != town_shown) page_rebuild(); }
static int build_towns(lv_obj_t *p)
{
    page_keep_awake(3 * 60 * 1000);
    town_shown = wifiwx_town_searching();
    page_set_timer(lv_timer_create(town_tick, 300, NULL));
    if (town_shown) {
        mk_label(p, &font_raj_28, CX, 220, 360, LV_TEXT_ALIGN_CENTER, 2, T->hud, "SEARCHING...");
        return 300;
    }
    int n = wifiwx_town_get(town_list, WIFIWX_TOWN_MAX), y = 88;
    if (n <= 0) {
        mk_label(p, &font_raj_28, CX, 200, 370, LV_TEXT_ALIGN_CENTER, 1, T->txt, n < 0 ? "NO CONNECTION" : "NO SUCH PLACE FOUND");
        mk_label(p, &font_mono_17, CX, 236, 370, LV_TEXT_ALIGN_CENTER, 0, GREY, n < 0 ? "Check the WiFi network" : "Go back, try a bigger town");
        return 280;
    }
    for (int i = 0; i < n; i++, y += 78) {
        lv_obj_t *b = mk_button(p, 36, y, 338, 70, false, NULL, town_pick_cb, i);
        char l2[48];
        lv_obj_t *l = mk_label(b, &font_raj_28, 14, 34, 310, LV_TEXT_ALIGN_LEFT, 0, T->txt, town_list[i].name);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_height(l, 36);
        snprintf(l2, sizeof(l2), "%s%s%s", town_list[i].area, town_list[i].area[0] ? ", " : "", town_list[i].country);
        l = mk_label(b, &font_raj_20, 14, 58, 310, LV_TEXT_ALIGN_LEFT, 0, T->hud, l2);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_height(l, 26);
    }
    return y;
}

void town_done(const char *txt)
{
    page_open("CONNECTIONS", build_connections);
    page_open_child("WIFI", build_wifi);
    if (!txt[0]) return;
    wifiwx_town_search(txt);
    page_open_child("WHICH ONE?", build_towns);
}

// A network was chosen (with its password): switch WiFi weather on and make sure there is a town
static void network_done(const char *pass)
{
    char town[48];
    wifiwx_set_network(pick_ssid, pass);
    if (!g_settings.wifi_wx) { g_settings.wifi_wx = 1; settings_save(); }
    wifiwx_get_town(town, sizeof(town));
    page_open("CONNECTIONS", build_connections);
    page_open_child("WIFI", build_wifi);
    if (wifiwx_configured()) return;
    if (town[0]) town_done(town);      // place known from the phone: just confirm it
    else kb_open("YOUR TOWN, FOR THE WEATHER", "", 40, town_done);
}

static wifiwx_ap_t aps[WIFIWX_SCAN_MAX];
static void ap_cb(lv_event_t *e)
{
    const wifiwx_ap_t *a = &aps[(int)(intptr_t)lv_event_get_user_data(e)];
    strlcpy(pick_ssid, a->ssid, sizeof(pick_ssid));
    if (a->open) { network_done(""); return; }
    char t[34];
    snprintf(t, sizeof(t), "PASSWORD: %.22s", a->ssid);
    kb_open(t, "", 63, network_done);
}
static void scan_tick(lv_timer_t *t) { if (wifiwx_scanning() != scan_shown) page_rebuild(); }
static void rescan_cb(lv_event_t *e) { wifiwx_scan_start(); lv_async_call(rebuild_async, NULL); }

static int build_wifi_list(lv_obj_t *p)
{
    page_keep_awake(3 * 60 * 1000);
    scan_shown = wifiwx_scanning();
    page_set_timer(lv_timer_create(scan_tick, 300, NULL));
    if (scan_shown) {
        mk_label(p, &font_raj_28, CX, 220, 360, LV_TEXT_ALIGN_CENTER, 2, T->hud, "SEARCHING...");
        return 300;
    }
    int n = wifiwx_scan_get(aps, WIFIWX_SCAN_MAX), y = 92;
    if (!n) { mk_label(p, &font_raj_20, CX, 200, 360, LV_TEXT_ALIGN_CENTER, 1, GREY, "NO NETWORKS FOUND"); y = 230; }
    for (int i = 0; i < n; i++, y += 60) {
        lv_obj_t *b = mk_button(p, 36, y, 338, 52, false, NULL, ap_cb, i);
        lv_obj_t *l = mk_label(b, &font_raj_20, 14, 33, 240, LV_TEXT_ALIGN_LEFT, 0, T->txt, aps[i].ssid);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_height(l, 26);
        for (int k = 0; k < 4; k++) {        // signal strength
            lv_obj_t *s = lv_obj_create(b);
            lv_obj_remove_style_all(s);
            lv_obj_set_size(s, 6, 8 + 5 * k);
            lv_obj_set_pos(s, 286 + 10 * k, 38 - 8 - 5 * k);
            lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(s, C(aps[i].rssi > -85 + 10 * k ? T->hud : T->dim), 0);
            lv_obj_remove_flag(s, LV_OBJ_FLAG_CLICKABLE);
        }
    }
    mk_button(p, 95, y + 6, 220, 50, true, "SEARCH AGAIN", rescan_cb, 0);
    return y + 62;
}

static void wifi_choose_cb(lv_event_t *e) { wifiwx_scan_start(); page_open_child("NETWORKS", build_wifi_list); }
static void wifi_now_cb(lv_event_t *e)
{
    if (!g_settings.wifi_wx) { g_settings.wifi_wx = 1; settings_save(); }
    wifiwx_request();
}
static void wifi_forget_cb(lv_event_t *e) { wifiwx_forget(); lv_async_call(rebuild_async, NULL); }
static void wifi_town_cb(lv_event_t *e)
{
    char town[48];
    wifiwx_get_town(town, sizeof(town));
    kb_open("YOUR TOWN, FOR THE WEATHER", town, 40, town_done);
}

int build_wifi(lv_obj_t *p)
{
    char town[48];
    page_keep_awake(3 * 60 * 1000);
    wifiwx_status(ws_shown, sizeof(ws_shown));
    wifiwx_get_network(wn_shown, sizeof(wn_shown));
    wifiwx_get_town(town, sizeof(town));
    section_label(p, 108, "NETWORK");
    lv_obj_t *l = mk_label(p, &font_raj_28, 45, 138, 320, LV_TEXT_ALIGN_LEFT, 0, T->txt, wn_shown[0] ? wn_shown : "NOT CHOSEN YET");
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_height(l, 36);
    mk_button(p, 45, 154, 320, 50, !wn_shown[0], "CHOOSE A NETWORK", wifi_choose_cb, 0);
    section_label(p, 240, "TOWN");
    l = mk_label(p, &font_raj_28, 45, 270, 320, LV_TEXT_ALIGN_LEFT, 0, T->txt, town[0] ? town : "NOT SET YET");
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_height(l, 36);
    mk_button(p, 45, 286, 320, 50, false, "CHANGE THE TOWN", wifi_town_cb, 0);
    mk_label(p, &font_mono_17, CX, 368, 380, LV_TEXT_ALIGN_CENTER, 0, T->acc2, ws_shown);
    page_set_timer(lv_timer_create(wifi_tick, 500, NULL));
    if (!wn_shown[0]) return 390;
    mk_button(p, 45, 384, 320, 50, true, "UPDATE THE WEATHER NOW", wifi_now_cb, 0);
    mk_button(p, 45, 444, 320, 50, false, "FORGET THIS NETWORK", wifi_forget_cb, 0);
    return 504;
}

// ================================================================ STEPS
static lv_obj_t *st_lbl, *st_sub;
static void steps_show(lv_timer_t *t)
{
    if (steps_test_active()) lv_label_set_text_fmt(st_lbl, "%lu", (unsigned long)steps_test_count());
    else lv_label_set_text_fmt(st_lbl, "%lu", (unsigned long)activity_last());
}
static void steps_test_cb(lv_event_t *e)
{
    if (steps_test_active()) steps_test_stop(); else steps_test_start();
    lv_async_call(rebuild_async, NULL);
}
static int build_steps(lv_obj_t *p)
{
    bool on = steps_test_active();
    if (on) page_keep_awake(4 * 60 * 1000);
    st_lbl = mk_label(p, &font_raj_64, CX, 160, 330, LV_TEXT_ALIGN_CENTER, 1, on ? T->acc2 : T->txt, "");
    char x[40];
    snprintf(x, sizeof(x), on ? "COUNTED IN THIS TEST" : "TODAY, GOAL %u", (unsigned)g_settings.step_goal);
    st_sub = mk_label(p, &font_raj_20, CX, 194, 360, LV_TEXT_ALIGN_CENTER, 1, T->hud, x);
    section_label(p, 246, "WALK TEST");
    mk_label(p, &font_mono_17, 45, 276, 340, LV_TEXT_ALIGN_LEFT, 0, GREY, on ? "Walk 100 steps, count them" : "Press START, walk 100");
    mk_label(p, &font_mono_17, 45, 300, 340, LV_TEXT_ALIGN_LEFT, 0, GREY, on ? "yourself, then press STOP." : "steps, press STOP.");
    if (!on && steps_test_count()) {
        snprintf(x, sizeof(x), "LAST TEST: %lu STEPS", (unsigned long)steps_test_count());
        mk_label(p, &font_raj_20, 45, 332, 340, LV_TEXT_ALIGN_LEFT, 1, T->acc2, x);
    }
    mk_button(p, 105, 352, 200, 64, true, on ? "STOP" : "START", steps_test_cb, 0);
    steps_show(NULL);
    page_set_timer(lv_timer_create(steps_show, 500, NULL));
    return 430;
}

// ================================================================ POWER
static void restart_cb(lv_event_t *e) { activity_flush(); esp_restart(); }
static void off_cb(lv_event_t *e) { activity_flush(); hw_power_off(); }
int build_power(lv_obj_t *p)
{
    batt_t b;
    hw_batt_read(&b);
    mk_button(p, 60, 110, 290, 90, false, NULL, restart_cb, 0);
    mk_label(p, &font_raj_28, CX, 165, 280, LV_TEXT_ALIGN_CENTER, 3, T->txt, "RESTART");
    lv_obj_t *o = mk_button(p, 60, 220, 290, 90, false, NULL, off_cb, 0);
    lv_obj_set_style_border_color(o, C(T->low), 0);
    mk_label(p, &font_raj_28, CX, 275, 280, LV_TEXT_ALIGN_CENTER, 3, T->low, "TURN OFF");
    mk_label(p, &font_mono_17, CX, 348, 380, LV_TEXT_ALIGN_CENTER, 0, GREY, "To start again, hold the");
    mk_label(p, &font_mono_17, CX, 372, 380, LV_TEXT_ALIGN_CENTER, 0, GREY, "PWR button on the side.");
    if (b.usb) mk_label(p, &font_mono_17, CX, 404, 380, LV_TEXT_ALIGN_CENTER, 0, T->acc2, "Unplug the cable to turn off");
    return 420;
}

// ================================================================ FIND PHONE
static bool finding;
static void find_cb(lv_event_t *e)
{
    finding = !finding;
    ble_send_find_phone(finding);
    lv_async_call(rebuild_async, NULL);
}

static int build_find(lv_obj_t *p)
{
    ble_lock();
    bool conn = ble_state()->connected;
    ble_unlock();
    mk_label(p, &font_mono_17, CX, 140, 360, LV_TEXT_ALIGN_CENTER, 0, GREY, conn ? "Makes your phone ring" : "Phone not connected");
    lv_obj_t *b = mk_button(p, 80, 170, 250, 160, finding, finding ? "STOP" : "RING PHONE", find_cb, 0);
    if (finding) lv_obj_set_style_border_color(b, C(T->warn), 0);
    return 360;
}

// ================================================================ BATTERY
static lv_obj_t *bat_pct, *bat_state, *bat_run, *bat_est;

static void fmt_dur(char *o, size_t n, uint32_t min)
{
    if (min >= 1440) snprintf(o, n, "%lud %luh %02lum", (unsigned long)(min / 1440), (unsigned long)(min / 60 % 24), (unsigned long)(min % 60));
    else snprintf(o, n, "%luh %02lum", (unsigned long)(min / 60), (unsigned long)(min % 60));
}

// "24 NOV 08:10" from minutes since 2000-01-01 (Howard Hinnant's civil_from_days)
static void fmt_when(char *o, size_t n, uint32_t m2000)
{
    static const char *MO[] = {"JAN","FEB","MAR","APR","MAY","JUN","JUL","AUG","SEP","OCT","NOV","DEC"};
    int32_t z = m2000 / 1440 + 10957 + 719468;
    int32_t era = z / 146097, doe = z - era * 146097;
    int32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    int d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    snprintf(o, n, "%02d %s %02lu:%02lu", d, MO[m - 1], (unsigned long)(m2000 / 60 % 24), (unsigned long)(m2000 % 60));
}

static void battery_refresh(lv_timer_t *t)
{
    batt_t b;
    hw_batt_read(&b);
    batruns_t r;
    batruns_get(&r);
    lv_label_set_text_fmt(bat_pct, "%d%%", b.percent);
    lv_obj_set_style_text_color(bat_pct, C(b.percent <= 15 ? T->low : T->txt), 0);
    lv_obj_set_style_text_color(bat_state, C(b.charging || b.full ? 0x39ff6e : b.usb ? T->low : T->hud), 0);
    lv_label_set_text_fmt(bat_state, "%s  %d.%02dV", b.charging ? "CHARGING" : b.full ? "FULL, PLUGGED IN" : b.usb ? "PLUGGED IN, NOT CHARGING" : "ON BATTERY",
                          b.mv / 1000, (b.mv % 1000) / 10);
    char d[24];
    if (r.active) {
        fmt_dur(d, sizeof(d), r.cur.minutes);
        lv_label_set_text_fmt(bat_run, "%s   %u%% > %u%%", d, r.cur.start_pct, r.cur.end_pct);
        int used = r.cur.start_pct - r.cur.end_pct;
        if (used >= 3 && r.cur.minutes >= 30) {
            fmt_dur(d, sizeof(d), (uint32_t)r.cur.minutes * (r.cur.end_pct > 2 ? r.cur.end_pct - 2 : 0) / used);
            lv_label_set_text_fmt(bat_est, "~%s LEFT AT THIS RATE", d);
        } else lv_label_set_text(bat_est, "ESTIMATING...");
    } else {
        lv_label_set_text(bat_run, b.usb ? "COUNTING STARTS WHEN UNPLUGGED" : "STARTS AT THE NEXT MINUTE");
        lv_label_set_text(bat_est, "");
    }
}

static int build_battery(lv_obj_t *p)
{
    static const char *WHY[] = {"PLUGGED", "LOW", "DIED"};
    bat_pct = mk_label(p, &font_raj_64, CX, 170, 300, LV_TEXT_ALIGN_CENTER, 0, T->txt, "");
    bat_state = mk_label(p, &font_raj_20, CX, 202, 360, LV_TEXT_ALIGN_CENTER, 2, T->hud, "");
    section_label(p, 250, "SINCE UNPLUGGED");
    bat_run = mk_label(p, &font_mono_17, 45, 280, 330, LV_TEXT_ALIGN_LEFT, 0, T->txt, "");
    bat_est = mk_label(p, &font_mono_17, 45, 306, 350, LV_TEXT_ALIGN_LEFT, 0, T->acc2, "");
    battery_refresh(NULL);

    section_label(p, 352, "LAST CHARGES");
    batruns_t r;
    batruns_get(&r);
    int y = 382;
    if (!r.count) { mk_label(p, &font_mono_17, 45, y, 330, LV_TEXT_ALIGN_LEFT, 0, GREY, "None yet"); y += 30; }
    for (int i = 0; i < r.count; i++) {
        const batrun_t *x = &r.runs[i];
        char when[24], dur[24], l1[64], l2[96];
        fmt_when(when, sizeof(when), x->start);
        fmt_dur(dur, sizeof(dur), x->minutes);
        snprintf(l1, sizeof(l1), "%s  %s", when, dur);
        int used = x->start_pct - x->end_pct;
        char full[40] = "";
        if (used >= 5) { char f[20]; fmt_dur(f, sizeof(f), (uint32_t)x->minutes * 100 / used); snprintf(full, sizeof(full), " ~%s", f); }
        snprintf(l2, sizeof(l2), "%u>%u%% %s%s", x->start_pct, x->end_pct, WHY[x->end_reason < 3 ? x->end_reason : 2], full);
        mk_label(p, &font_mono_17, 40, y, 350, LV_TEXT_ALIGN_LEFT, 0, T->txt, l1);
        mk_label(p, &font_mono_17, 40, y + 24, 350, LV_TEXT_ALIGN_LEFT, 0, GREY, l2);
        y += 60;
    }
    page_set_timer(lv_timer_create(battery_refresh, 1000, NULL));
    return y + 20;
}

// ================================================================ ABOUT
static lv_obj_t *about_lbl;

// "24 NOV 2026 11:40" from the compiler's __DATE__ ("Nov 24 2026" / "Nov  4 2026") and __TIME__
static const char *build_str(void)
{
    static char b[24];
    const char *d = __DATE__;
    char day0 = d[4] == ' ' ? '0' : d[4];
    snprintf(b, sizeof(b), "%c%c %c%c%c %.4s %.5s", day0, d[5], d[0], d[1] - 32, d[2] - 32, d + 7, __TIME__);
    return b;
}
static void about_refresh(lv_timer_t *t)
{
    batt_t b;
    hw_batt_read(&b);
    ble_lock();
    bool conn = ble_state()->connected;
    ble_unlock();
    int64_t up = esp_timer_get_time() / 1000000;
    lv_label_set_text_fmt(about_lbl,
        "WATCH     " FW_NAME "\n"
        "FIRMWARE  v" FW_VERSION "\n"
        "BUILT     %s\n"
        "PHONE     %s\n"
        "BATTERY   %d%%  %d.%02dV%s\n"
        "STEPS     %lu today\n"
        "UPTIME    %dh %02dm\n"
        "RAM FREE  %u / %u KB",
        build_str(), conn ? "connected" : "not connected",
        b.percent, b.mv / 1000, (b.mv % 1000) / 10, b.charging ? " CHG" : "",
        (unsigned long)activity_last(), (int)(up / 3600), (int)(up / 60 % 60),
        (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
        (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}

static int build_about(lv_obj_t *p)
{
    about_lbl = mk_label(p, &font_mono_17, 40, 116, 340, LV_TEXT_ALIGN_LEFT, 0, T->txt, "");
    lv_obj_set_style_text_line_space(about_lbl, 12, 0);
    lv_obj_set_height(about_lbl, LV_SIZE_CONTENT);
    about_refresh(NULL);
    mk_label(p, &font_mono_17, CX, 386, 360, LV_TEXT_ALIGN_CENTER, 0, T->hud2, "In Gadgetbridge it is");
    mk_label(p, &font_mono_17, CX, 410, 360, LV_TEXT_ALIGN_CENTER, 0, T->hud2, "\"" BLE_DEVICE_NAME "\"");
    page_set_timer(lv_timer_create(about_refresh, 1000, NULL));
    return 430;
}

// ================================================================ background work
void apps_poll(void)
{
    if (tmr_running && !tmr_fired && now_ms() >= tmr_end_ms) {
        tmr_fired = true;
        tmr_running = false;
        tmr_left_ms = tmr_set_ms;
        int m = tmr_set_ms / 60000;
        char t[16];
        snprintf(t, sizeof(t), "%d MIN", m);
        ui_ring("TIME'S UP", t, false);
    }
}

// ================================================================ menu
// Apps are grouped: the menu tile shows 4 big group tiles; a group opens a page with one large
// row per app. MESSAGES is opened directly (it's the one used most). Indices into APPS[] are
// also used by apps_open() (face hot spots, debug console "app N").
typedef struct { const char *name; const char *ico; const char *title; page_build_fn fn; } app_t;
static const app_t APPS[] = {
    { "MESSAGES",   ICO_MSGS,      "MESSAGES",   build_messages },   // 0
    { "MUSIC",      ICO_MUSIC,     "MUSIC",      build_music },      // 1
    { "TIMER",      ICO_TIMER,     "TIMER",      build_timer },      // 2
    { "STOPWATCH",  ICO_STOPWATCH, "STOPWATCH",  build_stopwatch },  // 3
    { "ALARMS",     ICO_ALARM,     "ALARMS",     build_alarms },     // 4
    { "WEATHER",    ICO_WEATHER,   "WEATHER",    build_weather },    // 5
    { "FIND PHONE", ICO_FIND,      "FIND PHONE", build_find },       // 6
    { "SETTINGS",   ICO_SETTINGS,  "SETTINGS",   settings_build },   // 7
    { "BATTERY",    ICO_BATT_3,    "BATTERY",    build_battery },    // 8
    { "ABOUT",      ICO_ABOUT,     "ABOUT",      build_about },      // 9
    { "STEPS",      ICO_WALK,      "STEPS",      build_steps },      // 10
    { "POWER",      ICO_BOLT,      "POWER",      build_power },      // 11
    { "CONNECTIONS", ICO_BT,       "CONNECTIONS", build_connections },   // 12
};
#define APP_COUNT (sizeof(APPS) / sizeof(APPS[0]))

typedef struct { const char *name; const char *ico; int apps[7]; } group_t;   // apps: -1 terminated
static const group_t GROUPS[] = {
    { "MESSAGES", ICO_MSGS,   { 0, -1 } },
    { "PHONE",    ICO_PHONE,  { 1, 5, 6, -1 } },
    { "TIME",     ICO_CLOCK,  { 4, 2, 3, -1 } },
    { "SYSTEM",   ICO_SYSTEM, { 11, 7, 12, 8, 10, 9, -1 } },
};
#define GROUP_COUNT (sizeof(GROUPS) / sizeof(GROUPS[0]))
static int cur_group;

void apps_open(int i) { if (i >= 0 && i < (int)APP_COUNT) page_open(APPS[i].title, APPS[i].fn); }

static void app_row_cb(lv_event_t *e)
{
    const app_t *a = &APPS[(int)(intptr_t)lv_event_get_user_data(e)];
    page_open_child(a->title, a->fn);       // BACK returns to the group
}

// Group page: one big row per app (icon + name)
static int build_group(lv_obj_t *p)
{
    const group_t *g = &GROUPS[cur_group];
    int y = 100;
    for (int k = 0; k < 6 && g->apps[k] >= 0; k++, y += 104) {
        const app_t *a = &APPS[g->apps[k]];
        lv_obj_t *b = mk_button(p, 40, y, 330, 92, false, NULL, app_row_cb, g->apps[k]);
        lv_obj_t *ic = lv_label_create(b);
        lv_obj_set_style_text_font(ic, &font_icon_40, 0);
        lv_obj_set_style_text_color(ic, C(T->hud), 0);
        lv_label_set_text(ic, a->ico);
        lv_obj_align(ic, LV_ALIGN_LEFT_MID, 22, 0);
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_style_text_font(l, &font_raj_28, 0);
        lv_obj_set_style_text_color(l, C(T->txt), 0);
        lv_obj_set_style_text_letter_space(l, 3, 0);
        lv_label_set_text(l, a->name);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 88, 2);
        lv_obj_t *c = lv_obj_create(b);       // HUD corner tick
        lv_obj_remove_style_all(c);
        lv_obj_set_size(c, 18, 3);
        lv_obj_set_style_bg_color(c, C(T->hud), 0);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
    }
    return y;
}

static void group_open(int gi)
{
    const group_t *g = &GROUPS[gi];
    if (g->apps[1] < 0) { apps_open(g->apps[0]); return; }   // single-app group: open the app itself
    cur_group = gi;
    page_open(g->name, build_group);
}
static void group_cb(lv_event_t *e) { group_open((int)(intptr_t)lv_event_get_user_data(e)); }
void apps_open_group(int gi) { if (gi >= 0 && gi < (int)GROUP_COUNT) group_open(gi); }

static void to_face_async(void *a) { ui_go_face(); }
static void to_face_cb(lv_event_t *e) { lv_async_call(to_face_async, NULL); }

static void menu_power_cb(lv_event_t *e) { apps_open(11); }

static lv_obj_t *menu_badge;
static int badge_shown;
void apps_menu_build(lv_obj_t *tile)
{
    lv_obj_clean(tile);
    mk_label(tile, &font_raj_28, CX, 62, 300, LV_TEXT_ALIGN_CENTER, 6, T->txt, "APPS");
    menu_badge = NULL;
    badge_shown = -1;
    for (int i = 0; i < (int)GROUP_COUNT; i++) {
        int x = 36 + (i % 2) * 174, y = 84 + (i / 2) * 174;
        lv_obj_t *b = mk_button(tile, x, y, 164, 164, false, NULL, group_cb, i);
        lv_obj_t *ic = lv_label_create(b);
        lv_obj_set_style_text_font(ic, &font_icon_56, 0);
        lv_obj_set_style_text_color(ic, C(T->hud), 0);
        lv_label_set_text(ic, GROUPS[i].ico);
        lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 26);
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_style_text_font(l, &font_raj_20, 0);
        lv_obj_set_style_text_color(l, C(T->txt), 0);
        lv_obj_set_style_text_letter_space(l, 3, 0);
        lv_label_set_text(l, GROUPS[i].name);
        lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 2, -20);
        // HUD corner ticks (top-left and bottom-right)
        for (int k = 0; k < 2; k++) {
            lv_obj_t *c = lv_obj_create(b);
            lv_obj_remove_style_all(c);
            lv_obj_set_size(c, 22, 3);
            lv_obj_set_style_bg_color(c, C(T->hud), 0);
            lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
            lv_obj_align(c, k ? LV_ALIGN_BOTTOM_RIGHT : LV_ALIGN_TOP_LEFT, 0, 0);
            lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
        }
        if (i == 0) {                          // unread count on the MESSAGES tile
            menu_badge = lv_label_create(b);
            lv_obj_set_style_text_font(menu_badge, &font_raj_28, 0);
            lv_obj_set_style_text_color(menu_badge, C(T->acc2), 0);
            lv_label_set_text(menu_badge, "");
            lv_obj_align(menu_badge, LV_ALIGN_TOP_RIGHT, -14, 8);
        }
    }
    mk_button(tile, 62, 434, 138, 50, false, "< WATCH", to_face_cb, 0);
    mk_button(tile, 210, 434, 138, 50, false, "POWER", menu_power_cb, 0);
    apps_menu_update();
}

void apps_menu_update(void)
{
    if (!menu_badge) return;
    ble_lock();
    int n = ble_state()->notif_count;
    ble_unlock();
    if (n == badge_shown) return;        // only touch the label when the count changes
    badge_shown = n;
    if (n) lv_label_set_text_fmt(menu_badge, "%d", n); else lv_label_set_text(menu_badge, "");
}
