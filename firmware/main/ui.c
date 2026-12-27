// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
// Sylkron - HUD face, settings, pages, overlays and screen power management.
// Geometry matches design/hud-mockup.html (410 x 502 px). Angles in this file
// are "watch angles": 0 = 12 o'clock, increasing clockwise.
//
// Performance: everything static on the face (frame, rings, gauge segments) is drawn
// once into a PSRAM canvas. Only small objects (seconds ticks, labels) change each second.
//
// Navigation: two full-screen "tiles", the face and the apps menu, one of them visible. Apps and
// settings open as full-screen "pages" above them. Popups/overlays live on lv_layer_top().
// Swipes change screen at once, without a sliding animation: sliding redraws the whole panel for
// every frame, which this display link is too slow for. All swipes arrive in swipe().

#include "ui.h"
#include "ui_common.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_pm.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_lvgl_port.h"
#include "batlog.h"
#include "wifi_wx.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "hw.h"
#include "settings_store.h"
#include "activity.h"
#include "ble.h"
#include "alarms.h"
#include "sound.h"
#include "version.h"

static const char *TAG = "ui";

static const theme_t THEMES[THEME_COUNT] = {
    { "NEON",   0x22e5c8, 0x14907e, 0x0b3a33, 0xffe14d, 0xff3b3b, 0xeafffb, 0xff9a2e },  // teal + orange (default)
    { "ARC",    0x21e6ff, 0x0e7f93, 0x0c3a44, 0xffb020, 0xff3b3b, 0xe9fbff, 0x21e6ff },
    { "EMBER",  0xff8a1f, 0x9c4f0c, 0x3d2208, 0xffd23f, 0xff3b3b, 0xfff3e6, 0xff8a1f },
    { "VECTOR", 0x39ff9e, 0x168a52, 0x0b3a24, 0xffb020, 0xff3b3b, 0xecfff5, 0x39ff9e },
    { "GHOST",  0xc9d6e3, 0x6c7a89, 0x232a33, 0xffb020, 0xff3b3b, 0xffffff, 0xc9d6e3 },
};
const theme_t *T = &THEMES[0];

static lv_obj_t *tile_face, *tile_apps;
static bool on_apps;                 // the apps menu is the visible tile

// ---------------------------------------------------------------- geometry helpers
static void polar(float r, float a, float *x, float *y)
{
    float t = (a - 90.0f) * (float)M_PI / 180.0f;
    *x = CX + r * cosf(t);
    *y = CY + r * sinf(t);
}

// ---------------------------------------------------------------- canvas drawing (static art)
static lv_obj_t *canvas;
static lv_draw_buf_t *canvas_buf;
static lv_layer_t layer;

static void cv_line(float x0, float y0, float x1, float y1, int w, uint32_t col)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.p1.x = lroundf(x0); d.p1.y = lroundf(y0);
    d.p2.x = lroundf(x1); d.p2.y = lroundf(y1);
    d.width = w;
    d.color = C(col);
    lv_draw_line(&layer, &d);
}

static void cv_radial(float r0, float r1, float a, int w, uint32_t col)
{
    float x0, y0, x1, y1;
    polar(r0, a, &x0, &y0);
    polar(r1, a, &x1, &y1);
    cv_line(x0, y0, x1, y1, w, col);
}

static void cv_arc_at(int cx, int cy, int r, int w, int a0, int a1, uint32_t col)
{
    lv_draw_arc_dsc_t d;
    lv_draw_arc_dsc_init(&d);
    d.center.x = cx; d.center.y = cy;
    d.radius = r + (w + 1) / 2;          // LVGL radius is the outer edge
    d.width = w;
    d.color = C(col);
    if (a1 - a0 >= 360) { d.start_angle = 0; d.end_angle = 360; }
    else { d.start_angle = (a0 + 270) % 360; d.end_angle = (a1 + 270) % 360; }
    lv_draw_arc(&layer, &d);
}

static void cv_arc(int r, int w, int a0, int a1, uint32_t col) { cv_arc_at(CX, CY, r, w, a0, a1, col); }

#define SEGS 20
#define RA   180
static void cv_segments(int batt_lit, uint32_t batt_col, int step_lit, uint32_t step_col)
{
    for (int k = 0; k < SEGS; k++) {
        cv_arc(RA, 11, 200 + 7 * k + 1, 200 + 7 * k + 6, k < batt_lit ? batt_col : T->dim);
        cv_arc(RA, 11, 160 - 7 * (k + 1) + 1, 160 - 7 * k - 1, k < step_lit ? step_col : T->dim);
    }
}

static void canvas_draw_static(void)
{
    lv_canvas_fill_bg(canvas, C(0x000000), LV_OPA_COVER);
    lv_canvas_init_layer(canvas, &layer);

    const int R = 84, i = 10, L = 40;   // corner brackets following the rounded screen
    cv_arc_at(i + R, i + R, R, 2, 270, 360, T->hud2);
    cv_arc_at(W - i - R, i + R, R, 2, 0, 90, T->hud2);
    cv_arc_at(W - i - R, H - i - R, R, 2, 90, 180, T->hud2);
    cv_arc_at(i + R, H - i - R, R, 2, 180, 270, T->hud2);
    cv_line(i, i + R, i, i + R + L, 2, T->hud2);
    cv_line(i + R, i, i + R + L, i, 2, T->hud2);
    cv_line(W - i - R - L, i, W - i - R, i, 2, T->hud2);
    cv_line(W - i, i + R, W - i, i + R + L, 2, T->hud2);
    cv_line(i, H - i - R - L, i, H - i - R, 2, T->hud2);
    cv_line(i + R, H - i, i + R + L, H - i, 2, T->hud2);
    cv_line(W - i - R - L, H - i, W - i - R, H - i, 2, T->hud2);
    cv_line(W - i, H - i - R - L, W - i, H - i - R, 2, T->hud2);

    cv_line(i, 200, i, 300, 2, T->dim);    // side rails
    cv_line(W - i, 200, W - i, 300, 2, T->dim);
    for (int y = 210; y <= 290; y += 20) {
        cv_line(i, y, i + 6, y, 2, T->hud2);
        cv_line(W - i - 6, y, W - i, y, 2, T->hud2);
    }

    cv_line(98, 28, 108, 28, 2, T->hud); cv_line(98, 28, 98, 58, 2, T->hud); cv_line(98, 58, 108, 58, 2, T->hud);
    cv_line(302, 28, 312, 28, 2, T->hud); cv_line(312, 28, 312, 58, 2, T->hud); cv_line(302, 58, 312, 58, 2, T->hud);

    cv_arc(RA - 11, 1, 200, 340, T->dim);
    cv_arc(RA - 11, 1, 20, 160, T->dim);
    cv_radial(RA - 16, RA + 8, 200, 2, T->hud);
    cv_radial(RA - 16, RA + 8, 340, 2, T->hud);
    cv_radial(RA - 16, RA + 8, 20, 2, T->hud);
    cv_radial(RA - 16, RA + 8, 160, 2, T->hud);

    cv_arc(138, 1, 0, 360, T->hud2);
    for (int a = 0; a < 360; a += 90) cv_radial(132, 144, a, 3, T->hud);
    for (int a = 0; a < 360; a += 9) cv_arc(124, 2, a, a + 2, T->hud2);

    // Sensor readout box (replaces "LOCAL TIME"): bracket corners + tag divider
    cv_line(132, 152, 278, 152, 1, T->hud2);
    cv_line(132, 180, 278, 180, 1, T->hud2);
    cv_line(128, 150, 140, 150, 2, T->hud); cv_line(128, 150, 128, 182, 2, T->hud); cv_line(128, 182, 140, 182, 2, T->hud);
    cv_line(270, 150, 282, 150, 2, T->hud); cv_line(282, 150, 282, 182, 2, T->hud); cv_line(270, 182, 282, 182, 2, T->hud);
    cv_line(182, 156, 182, 176, 1, T->hud2);

    cv_line(150, 288, 260, 288, 1, T->hud2);
    cv_line(172, 298, 178, 298, 2, T->acc2); cv_line(172, 298, 172, 322, 2, T->acc2); cv_line(172, 322, 178, 322, 2, T->acc2);
    cv_line(232, 298, 238, 298, 2, T->acc2); cv_line(238, 298, 238, 322, 2, T->acc2); cv_line(232, 322, 238, 322, 2, T->acc2);

    cv_line(173, 454, 173, 486, 1, T->hud2);      // status row dividers: BLUETOOTH | WIFI | ALARM
    cv_line(237, 454, 237, 486, 1, T->hud2);

    cv_segments(0, T->acc2, 0, T->hud);
    lv_canvas_finish_layer(canvas, &layer);
}

// ---------------------------------------------------------------- shared widgets
lv_obj_t *mk_label(lv_obj_t *p, const lv_font_t *f, int x, int baseline, int w,
                   lv_text_align_t align, int letter_space, uint32_t col, const char *txt)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, C(col), 0);
    lv_obj_set_style_text_letter_space(l, letter_space, 0);
    lv_obj_set_style_text_align(l, align, 0);
    lv_obj_set_width(l, w);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    int left = align == LV_TEXT_ALIGN_CENTER ? x - w / 2 : (align == LV_TEXT_ALIGN_RIGHT ? x - w : x);
    lv_obj_set_pos(l, left, baseline - (f->line_height - f->base_line));
    lv_label_set_text(l, txt);
    return l;
}

// One click each time a finger lands on the screen, whatever is under it, swipes and scrolling included
static uint32_t woke_at;                 // the touch that wakes the screen has clicked already
static void tap_sound_cb(lv_event_t *e)
{
    if (woke_at && lv_tick_elaps(woke_at) < 600) return;
    sound_play(SND_TAP);
}
void ui_tap_sound(lv_indev_t *in) { lv_indev_add_event_cb(in, tap_sound_cb, LV_EVENT_PRESSED, NULL); }

lv_obj_t *mk_button(lv_obj_t *p, int x, int y, int w, int h, bool selected, const char *txt,
                    lv_event_cb_t cb, intptr_t user)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_remove_style_all(b);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, C(selected ? T->dim : 0x000000), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(b, C(selected ? T->hud : T->hud2), 0);
    lv_obj_set_style_border_width(b, selected ? 3 : 1, 0);
    lv_obj_set_style_bg_color(b, C(T->hud2), LV_STATE_PRESSED);
    lv_obj_set_ext_click_area(b, 4);
    lv_obj_add_flag(b, LV_OBJ_FLAG_GESTURE_BUBBLE);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)user);
    if (txt) {
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_style_text_font(l, &font_mono_17, 0);
        lv_obj_set_style_text_color(l, C(selected ? T->txt : GREY), 0);
        lv_label_set_text(l, txt);
        lv_obj_center(l);
    }
    return b;
}

void section_label(lv_obj_t *p, int baseline, const char *txt)
{
    mk_label(p, &font_raj_20, 45, baseline, 340, LV_TEXT_ALIGN_LEFT, 2, T->hud, txt);
}

// ---------------------------------------------------------------- pages
static lv_obj_t *page;
static page_build_fn page_fn;
static const char *page_title;
static lv_timer_t *page_timer;

// Pages that BACK returns to, oldest first
static struct { const char *title; page_build_fn fn; } page_stack[6];
static int page_depth;
static uint32_t page_awake_ms;           // how long this page stays without a touch
#define PAGE_AWAKE_MS 60000
void page_keep_awake(uint32_t ms) { page_awake_ms = ms; }

static void page_show(const char *title, page_build_fn build);
static void page_remove(void);
void page_back(void)
{
    if (page_depth > 0) {
        page_depth--;
        page_show(page_stack[page_depth].title, page_stack[page_depth].fn);
    } else page_close();
}
static void page_close_async(void *arg) { page_back(); }
static void page_back_cb(lv_event_t *e) { lv_async_call(page_close_async, NULL); }

static void page_fill(void)
{
    mk_label(page, &font_raj_28, CX, 62, 320, LV_TEXT_ALIGN_CENTER, 4, T->txt, page_title);
    lv_obj_t *bk = lv_obj_create(page);      // "<" next to the title: back without scrolling down
    lv_obj_remove_style_all(bk);
    lv_obj_set_pos(bk, 30, 24);
    lv_obj_set_size(bk, 66, 56);
    lv_obj_add_flag(bk, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(bk, page_back_cb, LV_EVENT_CLICKED, NULL);
    mk_label(bk, &font_raj_28, 34, 38, 30, LV_TEXT_ALIGN_CENTER, 0, T->hud, "<");
    int y = page_fn(page);
    if (y < 440) y = 440;
    mk_button(page, 140, y + 8, 130, 44, false, "< BACK", page_back_cb, 0);
    lv_obj_t *sp = lv_obj_create(page);      // spacer: lets BACK scroll clear of the rounded corners
    lv_obj_remove_style_all(sp);
    lv_obj_set_size(sp, 10, 40);
    lv_obj_set_pos(sp, 0, y + 52);
}

void page_open_child(const char *title, page_build_fn build)
{
    if (page && page_depth < 6) {
        page_stack[page_depth].title = page_title;
        page_stack[page_depth].fn = page_fn;
        page_depth++;
    }
    page_show(title, build);
}

void page_open(const char *title, page_build_fn build)
{
    page_depth = 0;
    page_show(title, build);
}

static void page_show(const char *title, page_build_fn build)
{
    page_remove();
    page_fn = build;
    page_title = title;
    page_awake_ms = PAGE_AWAKE_MS;
    page = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, W, H);
    lv_obj_set_style_bg_color(page, C(0x000000), 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);
    lv_obj_set_scroll_dir(page, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(page, LV_SCROLLBAR_MODE_OFF);
    page_fill();
}

static void page_remove(void)
{
    if (page_timer) { lv_timer_delete(page_timer); page_timer = NULL; }
    if (page) { lv_obj_delete(page); page = NULL; }
}

void page_close(void)
{
    page_depth = 0;
    page_remove();
}

void page_rebuild(void)
{
    if (!page) return;
    int32_t y = lv_obj_get_scroll_y(page);
    if (page_timer) { lv_timer_delete(page_timer); page_timer = NULL; }
    lv_obj_clean(page);
    page_fill();
    lv_obj_update_layout(page);
    lv_obj_scroll_to_y(page, y, LV_ANIM_OFF);
}

bool page_is_open(void) { return page != NULL; }
void page_set_timer(lv_timer_t *t) { if (page_timer) lv_timer_delete(page_timer); page_timer = t; }

// ---------------------------------------------------------------- HUD face
static lv_point_precise_t tick_pts[60][2];
static lv_obj_t *mk_tick(lv_obj_t *p, int s)
{
    bool longt = s % 5 == 0;
    float x0, y0, x1, y1;
    polar(longt ? 146 : 152, s * 6, &x0, &y0);
    polar(160, s * 6, &x1, &y1);
    int w = longt ? 3 : 2;
    int ox = (int)floorf(fminf(x0, x1)) - w, oy = (int)floorf(fminf(y0, y1)) - w;
    tick_pts[s][0].x = lroundf(x0 - ox); tick_pts[s][0].y = lroundf(y0 - oy);
    tick_pts[s][1].x = lroundf(x1 - ox); tick_pts[s][1].y = lroundf(y1 - oy);
    lv_obj_t *l = lv_line_create(p);
    lv_line_set_points(l, tick_pts[s], 2);
    lv_obj_set_pos(l, ox, oy);
    lv_obj_set_style_line_width(l, w, 0);
    lv_obj_set_style_line_color(l, C(T->dim), 0);
    return l;
}

static lv_obj_t *ticks[60];
static uint8_t tick_state[60];
static lv_obj_t *lbl_time, *lbl_sec, *lbl_date, *lbl_batt, *lbl_batt_tag, *lbl_steps;
static lv_obj_t *lbl_link, *ico_wifi, *lbl_msg, *lbl_sens_tag, *lbl_sens;
static lv_obj_t *ico_msg, *ico_alarm, *ico_wx, *lbl_wx;
static lv_obj_t *sweep[2];           // the two spinning orange arcs inside the ring
static int sweep_rot;
#define SCAN_N 11
static lv_obj_t *scan_seg[SCAN_N];   // the light that glides to and fro under the date
static uint8_t scan_lvl[SCAN_N];      // brightness now: 0 dim .. 3 head
static int last_sec = -1, last_min = -1, last_batt_lit = -1, last_step_lit = -1;
static uint32_t last_batt_col, last_step_col;
static int batt_lit_now, step_lit_now;
static uint32_t batt_col_now, step_col_now;

// Invisible tap area on the face that opens an app (index into the apps list, see apps_open)
static void face_hotspot_cb(lv_event_t *e)
{
    int app = (int)(intptr_t)lv_event_get_user_data(e);
    apps_open(app);
}

// Change a label only when its text differs (avoids redrawing it every second)
static void set_text(lv_obj_t *l, const char *txt)
{
    if (strcmp(lv_label_get_text(l), txt)) lv_label_set_text(l, txt);
}
static void face_hotspot(lv_obj_t *p, int x, int y, int w, int h, int app)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, C(T->hud2), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(o, LV_OPA_40, LV_STATE_PRESSED);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(o, face_hotspot_cb, LV_EVENT_CLICKED, (void *)(intptr_t)app);
}

static void face_build(lv_obj_t *p)
{
    lv_obj_clean(p);
    canvas = lv_canvas_create(p);
    if (!canvas_buf) canvas_buf = lv_draw_buf_create(W, H, LV_COLOR_FORMAT_RGB565, 0);
    lv_canvas_set_draw_buf(canvas, canvas_buf);
    lv_obj_set_pos(canvas, 0, 0);
    lv_obj_remove_flag(canvas, LV_OBJ_FLAG_CLICKABLE);
    canvas_draw_static();

    for (int s = 0; s < 60; s++) { ticks[s] = mk_tick(p, s); tick_state[s] = 0; }
    for (int i = 0; i < 2; i++) {
        lv_obj_t *a = lv_arc_create(p);
        lv_obj_remove_style_all(a);
        lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(a, 2 * 126, 2 * 126);         // stroke centred on r = 124
        lv_obj_set_pos(a, CX - 126, CY - 126);
        lv_obj_set_style_arc_width(a, 3, LV_PART_MAIN);
        lv_obj_set_style_arc_color(a, C(T->acc2), LV_PART_MAIN);
        lv_obj_set_style_arc_opa(a, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_arc_rounded(a, false, LV_PART_MAIN);
        lv_arc_set_value(a, lv_arc_get_min_value(a));
        sweep[i] = a;
    }
    for (int i = 0; i < SCAN_N; i++) {
        lv_obj_t *o = scan_seg[i] = lv_obj_create(p);
        lv_obj_remove_style_all(o);
        lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_pos(o, 152 + i * 10, 66);
        lv_obj_set_size(o, 6, 4);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(o, C(T->dim), 0);
        scan_lvl[i] = 0;
    }
    last_sec = last_min = last_batt_lit = last_step_lit = -1;

    // Date: letter spacing is applied after every glyph incl. the last, so shift right by half of it
    lbl_date = mk_label(p, &font_mono_22, CX + 1, 51, 196, LV_TEXT_ALIGN_CENTER, 2, T->txt, "");
    lbl_sens_tag = mk_label(p, &font_mono_12, 157, 171, 50, LV_TEXT_ALIGN_CENTER, 2, T->hud, "");
    lbl_sens     = mk_label(p, &font_mono_17, 230, 173, 96, LV_TEXT_ALIGN_CENTER, 0, T->txt, "");
    lbl_time = mk_label(p, &font_time_104, CX, 270, 300, LV_TEXT_ALIGN_CENTER, 1, T->txt, "--:--");
    lbl_sec  = mk_label(p, &font_mono_22, CX, 316, 50, LV_TEXT_ALIGN_CENTER, 0, T->acc2, "--");

    // Four corners: messages (top-left), weather (top-right), power (bottom-left), steps (bottom-right).
    // Icons sit above their values; the corners stay outside the ring gauges.
    ico_msg   = mk_label(p, &font_icon_28, 60, 72, 40, LV_TEXT_ALIGN_CENTER, 0, T->hud2, ICO_MSG);
    lbl_msg   = mk_label(p, &font_raj_20, 60, 97, 60, LV_TEXT_ALIGN_CENTER, 0, T->hud2, "0");
    ico_wx    = mk_label(p, &font_icon_28, 350, 72, 40, LV_TEXT_ALIGN_CENTER, 0, T->hud2, ICO_WEATHER);
    lbl_wx    = mk_label(p, &font_raj_20, 350, 97, 60, LV_TEXT_ALIGN_CENTER, 0, T->hud2, "--");
    lbl_batt_tag = mk_label(p, &font_icon_28, 66, 412, 40, LV_TEXT_ALIGN_CENTER, 0, T->acc2, ICO_BOLT);
    lbl_batt     = mk_label(p, &font_raj_28, 66, 446, 90, LV_TEXT_ALIGN_CENTER, 0, T->acc2, "--%");
    mk_label(p, &font_raj_20, CX, 430, 120, LV_TEXT_ALIGN_CENTER, 4, T->hud, FW_NAME);
    mk_label(p, &font_icon_28, 344, 412, 40, LV_TEXT_ALIGN_CENTER, 0, T->hud, ICO_WALK);
    lbl_steps    = mk_label(p, &font_raj_28, 344, 446, 100, LV_TEXT_ALIGN_CENTER, 0, T->txt, "--");

    // Bottom row: Bluetooth | WiFi | alarm. The colour says how each of them is doing
    lbl_link  = mk_label(p, &font_icon_28, 141, 484, 40, LV_TEXT_ALIGN_CENTER, 0, T->low, ICO_BT);
    ico_wifi  = mk_label(p, &font_icon_28, CX, 484, 40, LV_TEXT_ALIGN_CENTER, 0, T->hud2, ICO_WIFI_OFF);
    ico_alarm = mk_label(p, &font_icon_28, 269, 484, 40, LV_TEXT_ALIGN_CENTER, 0, T->hud2, ICO_ALARM_OFF);

    face_hotspot(p, 22, 38, 76, 66, 0);          // messages -> MESSAGES
    face_hotspot(p, 312, 38, 76, 66, 5);         // weather  -> WEATHER
    face_hotspot(p, 18, 380, 96, 72, 8);         // power    -> BATTERY
    face_hotspot(p, 296, 380, 96, 72, 10);       // steps    -> STEPS
    face_hotspot(p, 110, 448, 62, 48, 12);       // Bluetooth -> CONNECTIONS
    face_hotspot(p, 174, 448, 62, 48, 12);       // WiFi     -> CONNECTIONS
    face_hotspot(p, 238, 448, 62, 48, 4);        // alarm    -> ALARMS
}

static void face_redraw_gauges(void)
{
    if (batt_lit_now == last_batt_lit && batt_col_now == last_batt_col &&
        step_lit_now == last_step_lit && step_col_now == last_step_col) return;
    lv_canvas_init_layer(canvas, &layer);
    cv_segments(batt_lit_now, batt_col_now, step_lit_now, step_col_now);
    lv_canvas_finish_layer(canvas, &layer);
    last_batt_lit = batt_lit_now; last_batt_col = batt_col_now;
    last_step_lit = step_lit_now; last_step_col = step_col_now;
}

static void face_update_status(const rtc_time_t *t)
{
    ble_lock();
    bool conn = ble_state()->connected;
    int msgs = ble_state()->notif_count;
    bool wx_ok = ble_state()->weather_valid;
    int wx_t = ble_state()->wx.temp, wx_kind = ble_state()->wx.kind;
    ble_unlock();
    {
        char w[16];
        if (wx_ok) snprintf(w, sizeof(w), "%d\xC2\xB0", wx_t); else strcpy(w, "--");
        set_text(ico_wx, wx_ok ? wx_icon(wx_kind) : ICO_WEATHER);
        set_text(lbl_wx, w);
        lv_obj_set_style_text_color(ico_wx, C(wx_ok ? T->hud : T->hud2), 0);
        lv_obj_set_style_text_color(lbl_wx, C(wx_ok ? T->txt : T->hud2), 0);
    }
    bool bt = ble_is_enabled();
    set_text(lbl_link, conn ? ICO_BT_CONN : bt ? ICO_BT : ICO_BT_OFF);
    lv_obj_set_style_text_color(lbl_link, C(conn ? T->hud : bt ? T->low : T->hud2), 0);
    wifiwx_state_t ws = wifiwx_state();
    set_text(ico_wifi, ws == WIFIWX_OFF ? ICO_WIFI_OFF : ICO_WIFI);
    lv_obj_set_style_text_color(ico_wifi, C(ws == WIFIWX_ACTIVE ? T->acc2 : ws == WIFIWX_OK ? T->hud :
                                            ws == WIFIWX_FAILED ? T->low : T->hud2), 0);
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", msgs);
    set_text(lbl_msg, buf);
    lv_obj_set_style_text_color(lbl_msg, C(msgs ? T->acc2 : T->hud2), 0);
    lv_obj_set_style_text_color(ico_msg, C(msgs ? T->acc2 : T->hud2), 0);
    int h, m;
    bool al = alarms_next(t, &h, &m);
    set_text(ico_alarm, al ? ICO_ALARM : ICO_ALARM_OFF);
    lv_obj_set_style_text_color(ico_alarm, C(al ? T->hud : T->hud2), 0);
}

static void check_minute_events(const rtc_time_t *t);

static void face_update_time(void)
{
    static const char *WD[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    static const char *MO[] = {"JAN","FEB","MAR","APR","MAY","JUN","JUL","AUG","SEP","OCT","NOV","DEC"};
    rtc_time_t t;
    hw_rtc_read(&t);
    if (t.sec == last_sec) return;
    last_sec = t.sec;
    if (t.min != last_min) {
        bool first = last_min < 0;
        last_min = t.min;
        lv_label_set_text_fmt(lbl_time, "%02d:%02d", t.hour, t.min);
        if (t.month >= 1 && t.month <= 12)
            lv_label_set_text_fmt(lbl_date, "%s \xC2\xB7 %02d %s", WD[t.wday % 7], t.day, MO[t.month - 1]);
        if (!first) check_minute_events(&t);
    }
    face_update_status(&t);
    lv_label_set_text_fmt(lbl_sec, "%02d", t.sec);
    for (int k = 0; k < 60; k++) {
        uint8_t st = k == t.sec ? 2 : (k < t.sec ? 1 : 0);
        if (st == tick_state[k]) continue;
        tick_state[k] = st;
        lv_obj_set_style_line_color(ticks[k], C(st == 2 ? T->acc2 : st == 1 ? T->hud : T->dim), 0);
    }
}

static void face_update_steps(void)
{
    rtc_time_t t;
    hw_rtc_read(&t);
    uint32_t st = activity_steps(&t);
    if (!hw_imu_ok()) { lv_label_set_text(lbl_steps, "--"); return; }
    if (st >= 10000) lv_label_set_text_fmt(lbl_steps, "%lu,%03lu", (unsigned long)(st / 1000), (unsigned long)(st % 1000));
    else lv_label_set_text_fmt(lbl_steps, "%lu", (unsigned long)st);
    bool done = st >= g_settings.step_goal;
    uint32_t lit = st * SEGS / g_settings.step_goal;
    step_lit_now = lit > SEGS ? SEGS : (int)lit;
    step_col_now = done ? T->warn : T->hud;
    lv_obj_set_style_text_color(lbl_steps, C(done ? T->warn : T->txt), 0);
    face_redraw_gauges();
}

#define CHG_GREEN 0x39ff6e            // charging: clearly different from the normal battery colour
static void face_update_battery(void)
{
    batt_t b;
    hw_batt_read(&b);
    batt_lit_now = (b.percent + 2) / 5;
    batt_col_now = b.charging || b.full ? CHG_GREEN : (b.percent <= 15 ? T->low : T->acc2);
    face_redraw_gauges();
    set_text(lbl_batt_tag, b.charging ? ICO_BATT_CHG : b.usb ? ICO_BATT_4 : ICO_BOLT);
    lv_label_set_text_fmt(lbl_batt, "%d%%", b.percent);
    lv_obj_set_style_text_color(lbl_batt, C(batt_col_now), 0);
    lv_obj_set_style_text_color(lbl_batt_tag, C(batt_col_now), 0);
}

// Spin the two sweep arcs. Changing an arc's angles only redraws the strip it moves
// through (unlike rotating the object), so this stays cheap.
static void sweep_set(void)
{
    for (int i = 0; i < 2; i++) {
        int start = (sweep_rot + 70 + i * 180) % 360;     // LVGL angles: 0 = 3 o'clock
        lv_arc_set_bg_angles(sweep[i], start, (start + 60) % 360);
    }
}

// Rotating sensor readout in the HUD box under the ring: temperature / battery voltage / tilt
static void face_update_sensor(int phase)
{
    float v;
    switch (phase % 3) {
    case 0:
        lv_label_set_text(lbl_sens_tag, "TMP");
        if (hw_imu_temp(&v)) lv_label_set_text_fmt(lbl_sens, "%d.%d\xC2\xB0" "C", (int)v, (int)(v * 10) % 10);
        else lv_label_set_text(lbl_sens, "--");
        break;
    case 1: {
        batt_t b;
        hw_batt_read(&b);
        lv_label_set_text(lbl_sens_tag, "VLT");
        lv_label_set_text_fmt(lbl_sens, "%d.%02dV", b.mv / 1000, (b.mv % 1000) / 10);
        break;
    }
    default: {
        float g[3];
        lv_label_set_text(lbl_sens_tag, "TLT");
        if (hw_accel_read(g)) {
            float m = sqrtf(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
            float a = m > 0.1f ? acosf(fminf(1.0f, fabsf(g[2]) / m)) * 180.0f / (float)M_PI : 0;
            lv_label_set_text_fmt(lbl_sens, "%d\xC2\xB0", (int)(a + 0.5f));
        } else lv_label_set_text(lbl_sens, "--");
        break;
    }
    }
}

static void face_refresh_all(void)
{
    last_sec = -1;
    face_update_time();
    face_update_steps();
    face_update_battery();
    face_update_sensor(0);
    sweep_set();
}

// ---------------------------------------------------------------- screen power
// The dimmed screen shows only a small clock on black: few lit pixels, redrawn once a minute, and
// moved a little every minute so nothing burns into the AMOLED panel.
static lv_obj_t *dimclk, *dim_time, *dim_date, *dim_batt;
static void dimclk_update(void)
{
    static const char *WD[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    static const char *MO[] = {"JAN","FEB","MAR","APR","MAY","JUN","JUL","AUG","SEP","OCT","NOV","DEC"};
    if (!dimclk) return;
    rtc_time_t t;
    batt_t b;
    hw_rtc_read(&t);
    hw_batt_read(&b);
    char x[32];
    snprintf(x, sizeof(x), "%02d:%02d", t.hour, t.min);
    set_text(dim_time, x);
    if (t.month >= 1 && t.month <= 12) {
        snprintf(x, sizeof(x), "%s \xC2\xB7 %02d %s", WD[t.wday % 7], t.day, MO[t.month - 1]);
        set_text(dim_date, x);
    }
    snprintf(x, sizeof(x), b.charging ? "CHARGING %d%%" : b.full ? "FULL" : "%d%%", b.percent);
    set_text(dim_batt, x);
    lv_obj_set_style_text_color(dim_batt, C(b.charging || b.full ? CHG_GREEN : b.percent <= 15 ? T->low : T->hud2), 0);
    lv_obj_t *box = lv_obj_get_parent(dim_time);
    int ny = 130 + (t.min % 5) * 8, nx = (t.min / 5 % 3 - 1) * 8;
    if (lv_obj_get_style_y(box, 0) != ny || lv_obj_get_style_x(box, 0) != nx) lv_obj_set_pos(box, nx, ny);
}
static void dimclk_show(bool on)
{
    if (dimclk) { lv_obj_delete(dimclk); dimclk = NULL; }
    if (!on) return;
    dimclk = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(dimclk);
    lv_obj_set_size(dimclk, W, H);
    lv_obj_set_style_bg_color(dimclk, C(0x000000), 0);
    lv_obj_set_style_bg_opa(dimclk, LV_OPA_COVER, 0);
    lv_obj_t *box = lv_obj_create(dimclk);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, W, 200);
    dim_time = mk_label(box, &font_time_104, CX, 100, 300, LV_TEXT_ALIGN_CENTER, 1, T->txt, "");
    dim_date = mk_label(box, &font_mono_22, CX, 144, 300, LV_TEXT_ALIGN_CENTER, 2, T->hud2, "");
    dim_batt = mk_label(box, &font_raj_28, CX, 186, 300, LV_TEXT_ALIGN_CENTER, 1, T->hud2, "");
    dimclk_update();
}

typedef enum { SCR_ACTIVE, SCR_DIM, SCR_OFF } scr_state_t;
static scr_state_t scr = SCR_ACTIVE;
static bool wrist_reset = true;
static bool ringing;                 // a ringing overlay keeps the screen on

static esp_pm_lock_handle_t pm_fast;
static void cpu_fast(bool on)
{
    static bool held;
    if (!pm_fast || on == held) return;
    held = on;
    if (on) esp_pm_lock_acquire(pm_fast); else esp_pm_lock_release(pm_fast);
}

// While the screen sleeps the UI timers run slower, so the chip can stay in light sleep longer.
static lv_timer_t *t_tick, *t_power, *t_events, *t_sweep;
static void timers_awake(bool on)
{
    if (!t_tick) return;
    lv_timer_set_period(t_tick, on ? 200 : 2000);
    lv_timer_set_period(t_power, on ? 50 : 100);     // asleep: button, wrist and touch checks at 10 Hz
    lv_timer_set_period(t_events, on ? 200 : 1000);
    if (on) lv_timer_resume(t_sweep); else lv_timer_pause(t_sweep);
}

static int dim_level(void) { int v = g_settings.brightness / 5; return v < 4 ? 4 : v; }

static void screen_wake(void)
{
    if (scr == SCR_ACTIVE) { lv_display_trigger_activity(NULL); return; }
    cpu_fast(true);
    timers_awake(true);
    batlog_screen(true);
    steps_quick(true);
    dimclk_show(false);
    if (scr == SCR_DIM) face_refresh_all();
    if (scr == SCR_OFF) {
        bsp_display_panel_power(true);
        face_refresh_all();
        lv_obj_invalidate(lv_screen_active());     // the panel slept: send it the whole picture
        lv_refr_now(NULL);
    }
    bsp_display_brightness_set(g_settings.brightness);
    scr = SCR_ACTIVE;
    lv_display_trigger_activity(NULL);
    ESP_LOGI(TAG, "screen active");
}

static void show_tile(bool apps)
{
    on_apps = apps;
    if (apps) { lv_obj_add_flag(tile_face, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(tile_apps, LV_OBJ_FLAG_HIDDEN); }
    else { lv_obj_add_flag(tile_apps, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(tile_face, LV_OBJ_FLAG_HIDDEN); }
}

void ui_go_face(void)
{
    page_close();
    show_tile(false);
}

static void open_settings_page(void) { page_open("SETTINGS", settings_build); }

// Every swipe on the screen ends up here.
//   face:  left = apps, right = weather, up = messages, down = settings
//   apps:  right = face
//   pages: right = back
static void swipe(lv_dir_t d)
{
    if (page) { if (d == LV_DIR_RIGHT) page_back(); return; }
    if (on_apps) { if (d == LV_DIR_RIGHT) show_tile(false); return; }
    if (d == LV_DIR_LEFT) show_tile(true);
    else if (d == LV_DIR_RIGHT) apps_open(5);
    else if (d == LV_DIR_TOP) apps_open(0);
    else if (d == LV_DIR_BOTTOM) open_settings_page();
}
static void swipe_async(void *arg) { swipe((lv_dir_t)(intptr_t)arg); }
static void gesture_cb(lv_event_t *e)
{
    lv_indev_t *in = lv_indev_active();
    if (!in || dimclk || (page && lv_obj_has_flag(page, PAGE_NO_SWIPE))) return;
    lv_dir_t d = lv_indev_get_gesture_dir(in);
    lv_indev_wait_release(in);           // the swipe must not also press what is under the finger
    lv_async_call(swipe_async, (void *)(intptr_t)d);
}

static void screen_sleep(void)
{
    if (scr != SCR_ACTIVE || ringing) return;
    wrist_reset = true;
    ui_go_face();
    if (g_settings.sleep_mode == 0) {
        dimclk_show(true);
        lv_refr_now(NULL);
        bsp_display_brightness_set(dim_level());
        scr = SCR_DIM;
    } else {
        bsp_display_brightness_set(0);
        bsp_display_panel_power(false);
        scr = SCR_OFF;
    }
    timers_awake(false);
    batlog_screen(false);
    steps_quick(false);
    cpu_fast(false);
    ESP_LOGI(TAG, "screen %s", scr == SCR_DIM ? "dimmed" : "off");
}

// Wrist raise: the screen turns to face up (screen normal is -Z on this board) after
// having been sideways/down within the last ~1.2 s.
static bool wrist_raised(void)
{
    static float hist[12];
    static int idx, cooldown;
    float g[3];                                 // called at 10 Hz while the screen sleeps
    if (!hw_accel_read(g)) return false;
    float face = -g[2];
    float mag2 = g[0] * g[0] + g[1] * g[1] + g[2] * g[2];
    static uint32_t restarts;                   // a sensor restart reads as zero for a moment: not a wrist movement
    if (hw_imu_restarts() != restarts) { restarts = hw_imu_restarts(); wrist_reset = true; }
    if (g[0] == 0 && g[1] == 0 && g[2] == 0) { wrist_reset = true; return false; }
    if (wrist_reset) {
        for (int i = 0; i < 12; i++) hist[i] = face;
        wrist_reset = false;
        return false;
    }
    float minf = 1.0f;
    for (int i = 0; i < 12; i++) if (hist[i] < minf) minf = hist[i];
    hist[idx] = face;
    idx = (idx + 1) % 12;
    if (cooldown > 0) { cooldown--; return false; }
    if (face > 0.6f && minf < 0.2f && mag2 > 0.6f && mag2 < 1.6f) {
        cooldown = 20;
        for (int i = 0; i < 12; i++) hist[i] = 1.0f;
        return true;
    }
    return false;
}

static void charger_watch(void);
static void overlay_close(void);
static uint32_t ring_since;
static void power_cb(lv_timer_t *t)
{
    static bool woke;                        // this press woke the screen: letting go does nothing more
    hw_btn_t ev = hw_button_event();
    if (ev == HW_BTN_HOLD && !ringing) {     // holding a side button: restart / turn off
        woke = false;
        screen_wake();
        page_open("POWER", build_power);
        return;
    }
    if (ev == HW_BTN_DOWN) sound_play(SND_TAP);
    if (ev == HW_BTN_DOWN) woke = scr != SCR_ACTIVE;
    bool btn = scr == SCR_ACTIVE ? ev == HW_BTN_SHORT && !woke : ev == HW_BTN_DOWN;
    if (scr != SCR_ACTIVE && bsp_touch_is_down()) {                // tap to wake
        btn = true;
        woke_at = lv_tick_get();
        sound_play(SND_TAP);
    }
    if (scr != SCR_ACTIVE && g_settings.wrist_raise && hw_imu_ok() && wrist_raised()) {
        ESP_LOGI(TAG, "wrist raise");
        btn = true;
    }
    static int since_batt;                       // charger plugged in or out? (checked about once a second)
    if (++since_batt >= (scr == SCR_ACTIVE ? 20 : 10)) { since_batt = 0; charger_watch(); }
    uint32_t idle = lv_display_get_inactive_time(NULL);
    if (scr == SCR_ACTIVE) {
        if (ringing && lv_tick_elaps(ring_since) > 120000) { overlay_close(); return; }   // nobody there: stop, save the battery
        if (btn && ringing) { sound_stop(); return; }
        if (btn && (page || on_apps)) { ui_go_face(); lv_display_trigger_activity(NULL); return; }   // side button: watch face
        // Apps need time to read and type; only the face goes to sleep after the short time
        uint32_t limit = g_settings.timeout_s * 1000u;
        if (page && limit < page_awake_ms) limit = page_awake_ms;
        else if (!page && on_apps && limit < 30000) limit = 30000;
        if (btn || idle > limit) screen_sleep();
    } else if (btn || idle < 500) {
        screen_wake();
    }
}

// ---------------------------------------------------------------- overlays (top layer)
static lv_obj_t *popup, *overlay;
static lv_timer_t *popup_timer;

static void popup_hide(void)
{
    if (popup_timer) { lv_timer_delete(popup_timer); popup_timer = NULL; }
    if (popup) { lv_obj_delete(popup); popup = NULL; }
}
static void popup_hide_async(void *arg) { popup_hide(); }
static void popup_timeout_cb(lv_timer_t *t) { lv_async_call(popup_hide_async, NULL); }
static void popup_click_cb(lv_event_t *e) { lv_async_call(popup_hide_async, NULL); }

// New notification: a HUD panel over the bottom of the screen for 8 s
static void popup_show(const notif_t *n)
{
    popup_hide();
    popup = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(popup);
    lv_obj_set_pos(popup, 30, 330);
    lv_obj_set_size(popup, 350, 140);
    lv_obj_set_style_bg_color(popup, C(0x05080a), 0);
    lv_obj_set_style_bg_opa(popup, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(popup, C(T->hud), 0);
    lv_obj_set_style_border_width(popup, 2, 0);
    lv_obj_add_flag(popup, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(popup, popup_click_cb, LV_EVENT_CLICKED, NULL);
    char hdr[48];
    snprintf(hdr, sizeof(hdr), "> %s  %02d:%02d", n->src[0] ? n->src : "MESSAGE", n->hour, n->min);
    for (char *c = hdr; *c; c++) if (*c >= 'a' && *c <= 'z') *c -= 32;
    mk_label(popup, &font_mono_17, 14, 28, 320, LV_TEXT_ALIGN_LEFT, 1, T->hud, hdr);
    mk_label(popup, &font_raj_20, 14, 54, 320, LV_TEXT_ALIGN_LEFT, 0, T->txt, n->title);
    lv_obj_t *b = mk_label(popup, &font_mono_17, 14, 84, 320, LV_TEXT_ALIGN_LEFT, 0, GREY, n->body);
    lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(b, 50);
    popup_timer = lv_timer_create(popup_timeout_cb, 8000, NULL);
    lv_timer_set_repeat_count(popup_timer, 1);
    lv_timer_set_auto_delete(popup_timer, false);
}

// Panel for 4 s when the charger is connected or removed
static void charger_popup(const batt_t *b)
{
    popup_hide();
    popup = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(popup);
    lv_obj_set_pos(popup, 45, 170);
    lv_obj_set_size(popup, 320, 150);
    lv_obj_set_style_bg_color(popup, C(0x05080a), 0);
    lv_obj_set_style_bg_opa(popup, LV_OPA_COVER, 0);
    uint32_t col = b->charging || b->full ? CHG_GREEN : T->acc2;
    lv_obj_set_style_border_color(popup, C(col), 0);
    lv_obj_set_style_border_width(popup, 2, 0);
    lv_obj_add_flag(popup, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(popup, popup_click_cb, LV_EVENT_CLICKED, NULL);
    mk_label(popup, &font_icon_56, 62, 98, 70, LV_TEXT_ALIGN_CENTER, 0, col, b->usb ? ICO_BATT_CHG : ICO_BATT_4);
    char x[16];
    snprintf(x, sizeof(x), "%d%%", b->percent);
    mk_label(popup, &font_raj_64, 200, 78, 200, LV_TEXT_ALIGN_CENTER, 0, T->txt, x);
    mk_label(popup, &font_raj_28, 200, 122, 230, LV_TEXT_ALIGN_CENTER, 1, col,
             b->charging ? "CHARGING" : b->full ? "FULL" : b->usb ? "NOT CHARGING" : "UNPLUGGED");
    popup_timer = lv_timer_create(popup_timeout_cb, 4000, NULL);
    lv_timer_set_repeat_count(popup_timer, 1);
    lv_timer_set_auto_delete(popup_timer, false);
}

static void charger_watch(void)
{
    static int was_usb = -1, was_chg = -1;
    static int settle;                       // the charger chip needs a few seconds to decide
    batt_t b;
    hw_batt_read(&b);
    if (was_usb >= 0 && b.usb != was_usb) settle = b.usb ? 4 : 1;
    if (b.usb != was_usb || b.charging != was_chg) {
        was_usb = b.usb;
        was_chg = b.charging;
        ESP_LOGI(TAG, "charger: usb %d charging %d full %d, %d%% %d mV", b.usb, b.charging, b.full, b.percent, b.mv);
        face_update_battery();
        dimclk_update();
    }
    if (settle && --settle == 0 && !overlay) { screen_wake(); charger_popup(&b); }
}

static void overlay_close(void)
{
    ringing = false;
    sound_stop();
    if (overlay) { lv_obj_delete(overlay); overlay = NULL; }
}
static void overlay_close_async(void *arg) { overlay_close(); }

static lv_obj_t *overlay_new(void)
{
    overlay_close();
    popup_hide();
    overlay = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(overlay);
    lv_obj_set_size(overlay, W, H);
    lv_obj_set_style_bg_color(overlay, C(0x000000), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, 0);
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *f = lv_obj_create(overlay);      // HUD frame
    lv_obj_remove_style_all(f);
    lv_obj_set_pos(f, 24, 24);
    lv_obj_set_size(f, W - 48, H - 48);
    lv_obj_set_style_radius(f, 70, 0);
    lv_obj_set_style_border_color(f, C(T->hud2), 0);
    lv_obj_set_style_border_width(f, 2, 0);
    lv_obj_remove_flag(f, LV_OBJ_FLAG_CLICKABLE);
    return overlay;
}

static void call_btn_cb(lv_event_t *e)
{
    ble_send_call((const char *)lv_event_get_user_data(e));
    lv_async_call(overlay_close_async, NULL);
}

static void call_show(const char *name, const char *number)
{
    lv_obj_t *o = overlay_new();
    mk_label(o, &font_raj_20, CX, 110, 340, LV_TEXT_ALIGN_CENTER, 4, T->hud, "INCOMING CALL");
    lv_obj_t *n = mk_label(o, &font_raj_28, CX, 190, 330, LV_TEXT_ALIGN_CENTER, 1, T->txt, name[0] ? name : number);
    lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
    mk_label(o, &font_mono_17, CX, 226, 330, LV_TEXT_ALIGN_CENTER, 1, GREY, name[0] ? number : "");
    lv_obj_t *rej = mk_button(o, 50, 300, 145, 64, false, "REJECT", call_btn_cb, (intptr_t)"reject");
    lv_obj_set_style_border_color(rej, C(T->low), 0);
    lv_obj_set_style_border_width(rej, 3, 0);
    lv_obj_t *acc = mk_button(o, 215, 300, 145, 64, false, "ANSWER", call_btn_cb, (intptr_t)"accept");
    lv_obj_set_style_border_color(acc, C(0x39ff9e), 0);
    lv_obj_set_style_border_width(acc, 3, 0);
    mk_button(o, 130, 384, 150, 48, false, "SILENCE", call_btn_cb, (intptr_t)"ignore");
    ringing = true;
    ring_since = lv_tick_get();
    sound_play(SND_RING);
}

static void ring_stop_cb(lv_event_t *e) { lv_async_call(overlay_close_async, NULL); }
static void ring_snooze_cb(lv_event_t *e)
{
    rtc_time_t t;
    hw_rtc_read(&t);
    alarms_snooze(&t, 5);
    lv_async_call(overlay_close_async, NULL);
}

void ui_ring(const char *title, const char *sub, bool alarm)
{
    screen_wake();
    lv_obj_t *o = overlay_new();
    mk_label(o, &font_raj_20, CX, 120, 340, LV_TEXT_ALIGN_CENTER, 4, T->hud, alarm ? "ALARM" : "TIMER");
    mk_label(o, &font_raj_64, CX, 220, 330, LV_TEXT_ALIGN_CENTER, 2, T->txt, title);
    mk_label(o, &font_mono_17, CX, 256, 330, LV_TEXT_ALIGN_CENTER, 1, GREY, sub);
    if (alarm) {
        mk_button(o, 50, 320, 145, 64, false, "SNOOZE 5", ring_snooze_cb, 0);
        mk_button(o, 215, 320, 145, 64, true, "STOP", ring_stop_cb, 0);
    } else {
        mk_button(o, 105, 320, 200, 64, true, "STOP", ring_stop_cb, 0);
    }
    ringing = true;
    ring_since = lv_tick_get();
    sound_play(SND_ALARM);
}

static void find_stop_cb(lv_event_t *e) { lv_async_call(overlay_close_async, NULL); }

static void find_show(void)
{
    screen_wake();
    lv_obj_t *o = overlay_new();
    mk_label(o, &font_raj_20, CX, 150, 340, LV_TEXT_ALIGN_CENTER, 4, T->hud, "PHONE IS LOOKING");
    mk_label(o, &font_raj_64, CX, 240, 330, LV_TEXT_ALIGN_CENTER, 2, T->txt, "FOUND?");
    mk_button(o, 105, 320, 200, 64, true, "YES, STOP", find_stop_cb, 0);
    ringing = true;
    ring_since = lv_tick_get();
    sound_play(SND_RING);
}

static void check_minute_events(const rtc_time_t *t)
{
    batlog_minute(t);
    if (alarms_due(t)) {
        char hm[8];
        snprintf(hm, sizeof(hm), "%02d:%02d", t->hour, t->min);
        ui_ring(hm, "WAKE UP", true);
    }
}

// Watch the Bluetooth state for new events (runs in the LVGL task)
static void events_cb(lv_timer_t *tm)
{
    static uint32_t notif_seq, call_seq, find_seq, time_seq;
    ble_lock();
    ble_state_t *s = ble_state();
    bool new_notif = s->notif_seq != notif_seq;
    notif_t n = s->notif[0];
    notif_seq = s->notif_seq;
    bool call_changed = s->call_seq != call_seq;
    bool call_active = s->call_active;
    char cname[40], cnum[24];
    strcpy(cname, s->call_name);
    strcpy(cnum, s->call_number);
    call_seq = s->call_seq;
    bool find_changed = s->find_seq != find_seq;
    bool find_on = s->find_on;
    find_seq = s->find_seq;
    bool time_changed = s->time_seq != time_seq;
    time_seq = s->time_seq;
    ble_unlock();

    if (time_changed) face_refresh_all();
    if (call_changed) {
        if (call_active) { screen_wake(); call_show(cname, cnum); }
        else if (overlay && ringing) overlay_close();
    }
    if (find_changed) {
        if (find_on) find_show();
        else if (overlay) overlay_close();
    }
    if (new_notif && !(overlay && ringing)) {
        screen_wake();
        popup_show(&n);
        sound_play(SND_NOTIFY);
        if (page_is_open()) page_rebuild();     // e.g. notification list open
    }
    apps_menu_update();
    apps_poll();
}

// One step of the light under the date: a bright head with a short fading tail. Only the few
// segments that change are redrawn.
static void scan_step(void)
{
    static int head, dir = 1;
    if (head + dir < 0 || head + dir >= SCAN_N) dir = -dir;
    head += dir;
    for (int i = 0; i < SCAN_N; i++) {
        int behind = (head - i) * dir;
        uint8_t l = behind == 0 ? 3 : behind == 1 ? 2 : behind == 2 ? 1 : 0;
        if (l == scan_lvl[i]) continue;
        scan_lvl[i] = l;
        lv_obj_set_style_bg_color(scan_seg[i], C(l == 3 ? T->acc2 : l == 2 ? T->hud : l == 1 ? T->hud2 : T->dim), 0);
    }
}

static void sweep_cb(lv_timer_t *t)
{
    // Animate only while the face itself is visible at full brightness (saves battery)
    if (!g_settings.anim || scr != SCR_ACTIVE || page_is_open() || overlay || on_apps) return;
    sweep_rot = (sweep_rot + 2) % 360;       // 2 degrees per 66 ms = 30 degrees per second
    sweep_set();
    static bool odd;
    if ((odd = !odd)) scan_step();
}

static void tick_cb(lv_timer_t *t)
{
    static int n;
    n++;
    if (scr == SCR_OFF) {             // runs every 2 seconds: keep step roll-over, saving and alarms alive
        rtc_time_t rt;
        hw_rtc_read(&rt);
        activity_steps(&rt);
        if (rt.min != last_min) { last_min = rt.min; check_minute_events(&rt); }
        return;
    }
    if (scr == SCR_DIM) {             // every 2 seconds: the small clock changes once a minute
        rtc_time_t rt;
        hw_rtc_read(&rt);
        activity_steps(&rt);
        if (rt.min != last_min) { last_min = rt.min; dimclk_update(); check_minute_events(&rt); }
        return;
    }
    face_update_time();
    if (n % 5 == 0) face_update_steps();
    if (n % 25 == 0) face_update_battery();
    if (n % 20 == 0) face_update_sensor(n / 20);   // new reading every 4 s
}

// ---------------------------------------------------------------- settings page
static void rebuild_all(void *arg)
{
    T = &THEMES[g_settings.theme];
    face_build(tile_face);
    apps_menu_build(tile_apps);
    face_refresh_all();
    page_rebuild();
}
static void page_rebuild_async(void *arg) { page_rebuild(); }

static void theme_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx == g_settings.theme) return;
    g_settings.theme = idx;
    settings_save();
    lv_async_call(rebuild_all, NULL);
}

static const uint16_t TIMEOUTS[] = {10, 15, 30, 60};
static void timeout_cb(lv_event_t *e)
{
    g_settings.timeout_s = TIMEOUTS[(int)(intptr_t)lv_event_get_user_data(e)];
    settings_save();
    lv_async_call(page_rebuild_async, NULL);
}

static const uint16_t GOALS[] = {5000, 8000, 10000, 12000};
static void goal_cb(lv_event_t *e)
{
    g_settings.step_goal = GOALS[(int)(intptr_t)lv_event_get_user_data(e)];
    settings_save();
    lv_async_call(rebuild_all, NULL);
}

static void toggle_cb(lv_event_t *e)
{
    intptr_t v = (intptr_t)lv_event_get_user_data(e);
    int which = v / 10, val = v % 10;
    if (which == 0) g_settings.sleep_mode = val;
    else if (which == 1) g_settings.wrist_raise = val;
    else if (which == 2) { g_settings.sound = val; if (val) sound_play(SND_NOTIFY); }
    else if (which == 3) { g_settings.bluetooth = val; ble_set_enabled(val); }
    else if (which == 4) g_settings.anim = val;
    else if (which == 7) { g_settings.click = val; sound_play(SND_TAP); }     // let the new choice be heard
    else if (which == 6) { g_settings.volume = val; sound_play(SND_TAP); }
    else if (which == 5) { g_settings.wifi_wx = val; if (val) wifiwx_request(); }
    settings_save();
    lv_async_call(page_rebuild_async, NULL);
}

static lv_obj_t *lbl_bright;
static void bright_cb(lv_event_t *e)
{
    lv_obj_t *s = lv_event_get_target(e);
    int v = lv_slider_get_value(s);
    g_settings.brightness = v;
    bsp_display_brightness_set(v);
    lv_label_set_text_fmt(lbl_bright, "%d%%", v);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) settings_save();
}

static void two_choice(lv_obj_t *p, int y, const char *a, const char *b, bool a_sel, int which, int a_val, int b_val)
{
    mk_button(p, 45, y, 154, 46, a_sel, a, toggle_cb, which * 10 + a_val);
    mk_button(p, 211, y, 154, 46, !a_sel, b, toggle_cb, which * 10 + b_val);
}

static void wifi_net_cb(lv_event_t *e) { page_open_child("WIFI", build_wifi); }
static void connections_cb(lv_event_t *e) { page_open_child("CONNECTIONS", build_connections); }

int settings_build(lv_obj_t *p)
{
    section_label(p, 104, "COLOUR THEME");
    for (int i = 0; i < THEME_COUNT; i++) {
        bool sel = i == g_settings.theme;
        lv_obj_t *b = mk_button(p, 37 + i * 68, 114, 62, 62, sel, NULL, theme_cb, i);
        lv_obj_t *sw = lv_obj_create(b);
        lv_obj_remove_style_all(sw);
        lv_obj_set_size(sw, 40, 10);
        lv_obj_set_style_bg_color(sw, C(THEMES[i].hud), 0);
        lv_obj_set_style_bg_grad_color(sw, C(THEMES[i].acc2), 0);
        lv_obj_set_style_bg_grad_dir(sw, LV_GRAD_DIR_HOR, 0);
        lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
        lv_obj_align(sw, LV_ALIGN_TOP_MID, 0, 10);
        lv_obj_remove_flag(sw, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_style_text_font(l, &font_raj_20, 0);
        lv_obj_set_style_text_color(l, C(sel ? T->txt : GREY), 0);
        lv_label_set_text(l, THEMES[i].name);
        lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -6);
    }

    section_label(p, 212, "BRIGHTNESS");
    lv_obj_t *s = lv_slider_create(p);
    lv_obj_set_size(s, 240, 14);
    lv_obj_set_pos(s, 52, 232);
    lv_slider_set_range(s, 10, 100);
    lv_slider_set_value(s, g_settings.brightness, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s, C(T->dim), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, C(T->hud), LV_PART_INDICATOR);
    lv_obj_set_style_radius(s, 0, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, C(T->txt), LV_PART_KNOB);
    lv_obj_set_style_radius(s, 3, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 8, LV_PART_KNOB);
    lv_obj_set_ext_click_area(s, 24);
    lv_obj_add_event_cb(s, bright_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s, bright_cb, LV_EVENT_RELEASED, NULL);
    lbl_bright = mk_label(p, &font_mono_17, 365, 246, 60, LV_TEXT_ALIGN_RIGHT, 0, T->txt, "");
    lv_label_set_text_fmt(lbl_bright, "%d%%", g_settings.brightness);

    section_label(p, 288, "FULL BRIGHTNESS FOR");
    for (int i = 0; i < 4; i++) {
        char txt[8];
        snprintf(txt, sizeof(txt), "%ds", TIMEOUTS[i]);
        mk_button(p, 45 + i * 82, 298, 72, 46, TIMEOUTS[i] == g_settings.timeout_s, txt, timeout_cb, i);
    }

    section_label(p, 380, "THEN");
    two_choice(p, 390, "DIM", "OFF", g_settings.sleep_mode == 0, 0, 0, 1);

    mk_label(p, &font_mono_17, CX, 462, 360, LV_TEXT_ALIGN_CENTER, 0, T->hud2, "Scroll for more");

    section_label(p, 500, "DAILY STEP GOAL");
    for (int i = 0; i < 4; i++) {
        char txt[8];
        snprintf(txt, sizeof(txt), "%dk", GOALS[i] / 1000);
        mk_button(p, 45 + i * 82, 510, 72, 46, GOALS[i] == g_settings.step_goal, txt, goal_cb, i);
    }

    section_label(p, 592, "RAISE WRIST TO WAKE");
    two_choice(p, 602, "ON", "OFF", g_settings.wrist_raise == 1, 1, 1, 0);

    section_label(p, 684, "SOUND");
    two_choice(p, 694, "ON", "OFF", g_settings.sound == 1, 2, 1, 0);

    section_label(p, 776, "VOLUME");
    static const char *VOLS[] = { "LOW", "MEDIUM", "HIGH" };
    for (int i = 0; i < 3; i++) mk_button(p, 45 + i * 109, 786, 102, 46, i == g_settings.volume, VOLS[i], toggle_cb, 60 + i);

    section_label(p, 858, "PRESS SOUND");
    static const char *CLICKS[] = { "SOFT", "TICK", "WOOD" };
    for (int i = 0; i < 3; i++) mk_button(p, 45 + i * 109, 868, 102, 46, i == g_settings.click, CLICKS[i], toggle_cb, 70 + i);

    section_label(p, 940, "FACE ANIMATION");
    two_choice(p, 950, "ON", "OFF", g_settings.anim == 1, 4, 1, 0);

    mk_button(p, 45, 1024, 320, 50, false, "BLUETOOTH AND WIFI", connections_cb, 0);
    return 1086;
}

// Everything that links the watch to something else: Bluetooth, WiFi, USB
static void conn_texts(char *bt, char *wf, char *usb, size_t n)
{
    ble_lock();
    bool linked = ble_state()->connected;
    ble_unlock();
    batt_t b;
    hw_batt_read(&b);
    strlcpy(bt, !ble_is_enabled() ? "Switched off" : linked ? "Phone connected" : "Waiting for the phone", n);
    wifiwx_status(wf, n);
    strlcpy(usb, !b.usb ? "No cable" : b.full ? "Cable in, battery full" : b.charging ? "Cable in, charging" : "Cable in", n);
}
static lv_obj_t *conn_lbl[3];
static void conn_tick(lv_timer_t *t)
{
    char s[3][48];
    conn_texts(s[0], s[1], s[2], sizeof(s[0]));
    for (int i = 0; i < 3; i++) set_text(conn_lbl[i], s[i]);
}
int build_connections(lv_obj_t *p)
{
    page_keep_awake(2 * 60 * 1000);
    section_label(p, 108, "BLUETOOTH (PHONE)");
    two_choice(p, 118, "ON", "OFF", g_settings.bluetooth == 1, 3, 1, 0);
    conn_lbl[0] = mk_label(p, &font_mono_17, 45, 188, 330, LV_TEXT_ALIGN_LEFT, 0, T->txt, "");
    section_label(p, 226, "WIFI (WEATHER)");
    two_choice(p, 236, "ON", "OFF", g_settings.wifi_wx == 1, 5, 1, 0);
    conn_lbl[1] = mk_label(p, &font_mono_17, 45, 306, 330, LV_TEXT_ALIGN_LEFT, 0, T->txt, "");
    mk_button(p, 45, 320, 320, 50, false, "NETWORK AND TOWN", wifi_net_cb, 0);
    section_label(p, 408, "USB");
    conn_lbl[2] = mk_label(p, &font_mono_17, 45, 434, 330, LV_TEXT_ALIGN_LEFT, 0, T->txt, "");
    conn_tick(NULL);
    page_set_timer(lv_timer_create(conn_tick, 1000, NULL));
    return 446;
}

static void open_settings_cb(lv_event_t *e) { lv_indev_wait_release(lv_indev_active()); open_settings_page(); }

// ---------------------------------------------------------------- init
static uint32_t lv_tick_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

void ui_init(void)
{
    T = &THEMES[g_settings.theme < THEME_COUNT ? g_settings.theme : 0];
    lv_obj_t *scr_obj = lv_screen_active();
    lv_obj_set_style_bg_color(scr_obj, C(0x000000), 0);
    lv_obj_set_style_bg_opa(scr_obj, LV_OPA_COVER, 0);

    lv_obj_remove_flag(scr_obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(scr_obj, gesture_cb, LV_EVENT_GESTURE, NULL);    // swipes bubble up to the screen
    for (int i = 0; i < 2; i++) {
        lv_obj_t *o = lv_obj_create(scr_obj);
        lv_obj_remove_style_all(o);
        lv_obj_set_size(o, W, H);
        lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
        if (i) tile_apps = o; else tile_face = o;
    }
    show_tile(false);
    lv_obj_add_flag(tile_face, LV_OBJ_FLAG_CLICKABLE);     // long-press the face for settings
    lv_obj_add_event_cb(tile_face, open_settings_cb, LV_EVENT_LONG_PRESSED, NULL);

    for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in)) ui_tap_sound(in);
    steps_quick(true);

    rebuild_all(NULL);
    bsp_display_brightness_set(g_settings.brightness);

    // The touch chip naps when untouched and doesn't answer I2C; while the screen sleeps we poll it
    // for tap-to-wake, so silence its "read error" logs (they are expected and harmless).
    esp_log_level_set("FT5x06", ESP_LOG_NONE);
    esp_log_level_set("lcd_panel.io.i2c", ESP_LOG_NONE);

    // LVGL's clock: read the system timer instead of the port's 5 ms tick interrupt, which
    // would wake the chip 200 times a second. lvgl_port_stop() stops that tick timer.
    lv_tick_set_cb(lv_tick_ms);
    lvgl_port_stop();
    lv_timer_enable(true);

    // ESP-IDF forces "disable all GPIOs in light sleep" on with tickless idle. Exempt our pins
    // (panel, touch, I2C, buttons, audio) so they keep their state and the dimmed screen survives.
    // Flash/PSRAM (26-37) and USB (19/20) are handled by ESP-IDF itself.
    for (int g = 0; g <= 48; g++) {
        if ((g >= 19 && g <= 20) || (g >= 26 && g <= 37) || !GPIO_IS_VALID_GPIO(g)) continue;
        gpio_sleep_sel_dis(g);
    }

    // Automatic light sleep: the chip naps between jobs (240 MHz while the screen is on)
    esp_pm_config_t pm = { .max_freq_mhz = 240, .min_freq_mhz = 80, .light_sleep_enable = true };
    if (esp_pm_configure(&pm) == ESP_OK && esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "ui", &pm_fast) == ESP_OK)
        cpu_fast(true);
    else
        ESP_LOGW(TAG, "power management unavailable");

    t_tick   = lv_timer_create(tick_cb, 200, NULL);
    t_power  = lv_timer_create(power_cb, 50, NULL);
    t_events = lv_timer_create(events_cb, 200, NULL);
    t_sweep  = lv_timer_create(sweep_cb, 66, NULL);  // ~30 degrees per second
    batlog_screen(true);
}

// ---------------------------------------------------------------- debug console helpers
void ui_debug_show_tile(int n)
{
    page_close();
    if (n == 2) open_settings_page();
    else show_tile(n == 1);
    screen_wake();
}

void ui_debug_scroll(int y) { if (page) lv_obj_scroll_to_y(page, y, LV_ANIM_OFF); }

void ui_debug_sleep(int mode)
{
    uint8_t keep = g_settings.sleep_mode;
    g_settings.sleep_mode = mode;
    screen_sleep();
    g_settings.sleep_mode = keep;
}

void ui_debug_swipe(char c)
{
    screen_wake();
    swipe(c == 'l' ? LV_DIR_LEFT : c == 'r' ? LV_DIR_RIGHT : c == 'u' ? LV_DIR_TOP : LV_DIR_BOTTOM);
}
