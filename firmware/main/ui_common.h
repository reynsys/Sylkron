// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
// Sylkron - shared UI helpers (theme, fonts, widgets, full-screen pages)
#pragma once
#include <stdbool.h>
#include "lvgl.h"

#define W  410
#define H  502
#define CX 205
#define CY 240
#define C(x) lv_color_hex(x)
#define GREY 0x9aa5b1

LV_FONT_DECLARE(font_time_104);
LV_FONT_DECLARE(font_raj_64);
LV_FONT_DECLARE(font_mono_10);
LV_FONT_DECLARE(font_mono_12);
LV_FONT_DECLARE(font_mono_14);
LV_FONT_DECLARE(font_mono_17);
LV_FONT_DECLARE(font_mono_22);
LV_FONT_DECLARE(font_raj_20);
LV_FONT_DECLARE(font_raj_28);

// HUD line icons (Tabler Icons, MIT; fonts/src/tabler-icons-damn-subset.ttf). Fonts: font_icon_28/40/56.
LV_FONT_DECLARE(font_icon_28);
LV_FONT_DECLARE(font_icon_40);
LV_FONT_DECLARE(font_icon_56);
#define ICO_BATT_4     "\xEE\xA8\xB2"
#define ICO_BATT_3     "\xEE\xA8\xB1"
#define ICO_BATT_2     "\xEE\xA8\xB0"
#define ICO_BATT_1     "\xEE\xA8\xAF"
#define ICO_BATT_0     "\xEE\xA8\xB4"
#define ICO_BATT_CHG   "\xEE\xA8\xB3"
#define ICO_WALK       "\xEE\xB2\x87"
#define ICO_MSG        "\xEE\xAB\xAF"
#define ICO_MSGS       "\xEE\xAD\xAC"
#define ICO_BT         "\xEE\xA8\xB7"
#define ICO_BT_CONN    "\xEE\xB3\xAA"
#define ICO_WIFI       "\xEE\xAD\x92"
#define ICO_WIFI_OFF   "\xEE\xB3\xBA"
#define ICO_BT_OFF     "\xEE\xB3\xAB"
#define ICO_ALARM      "\xEE\xA8\x84"
#define ICO_MUSIC      "\xEE\xAB\xBC"
#define ICO_TIMER      "\xEE\xBE\x93"
#define ICO_STOPWATCH  "\xEF\xBE\x9B"
#define ICO_WEATHER    "\xEE\xA9\xB6"
#define ICO_FIND       "\xEF\x80\x97"
#define ICO_PHONE      "\xEE\xAA\x8A"
#define ICO_SETTINGS   "\xEE\xAC\xA0"
#define ICO_ABOUT      "\xEF\x9E\xAA"
#define ICO_CLOCK      "\xEF\x8C\x99"
#define ICO_BOLT       "\xEE\xA8\xB8"
#define ICO_ALARM_OFF  "\xEF\x82\xA9"
#define ICO_SUN        "\xEE\xAC\xB0"
#define ICO_RAIN       "\xEE\xA9\xB2"
#define ICO_SNOW       "\xEE\xA9\xB3"
#define ICO_STORM      "\xEE\xA9\xB4"
#define ICO_FOG        "\xEE\xB3\x99"
#define ICO_DROP       "\xEE\xAA\x97"
#define ICO_WIND       "\xEE\xB0\xB4"
#define ICO_UMBRELLA   "\xEE\xAF\xB1"
#define ICO_TEMP       "\xEE\xAC\xB8"
#define ICO_PIN        "\xEE\xAB\xA8"
#define ICO_PARTLY     "\xEE\xBE\xAA"
#define ICO_SYSTEM     "\xEE\xBE\x8E"

// hud = main accent, hud2 = darker accent, dim = unlit parts, acc2 = second accent (battery, seconds),
// warn = charging / goal reached, low = alerts, txt = main text
typedef struct { const char *name; uint32_t hud, hud2, dim, warn, low, txt, acc2; } theme_t;
extern const theme_t *T;

lv_obj_t *mk_label(lv_obj_t *p, const lv_font_t *f, int x, int baseline, int w,
                   lv_text_align_t align, int letter_space, uint32_t col, const char *txt);
lv_obj_t *mk_button(lv_obj_t *p, int x, int y, int w, int h, bool selected, const char *txt,
                    lv_event_cb_t cb, intptr_t user);
void      section_label(lv_obj_t *p, int baseline, const char *txt);

// Full-screen pages (apps, settings). build() lays out children and returns the next free y;
// the page adds a "<" at the top and a BACK button below. Swipe right also goes back.
typedef int (*page_build_fn)(lv_obj_t *page);
void page_open(const char *title, page_build_fn build);
void page_open_child(const char *title, page_build_fn build);   // BACK returns to the current page
void page_close(void);
void page_back(void);               // what BACK does
void page_keep_awake(uint32_t ms);  // call in build(): stay on screen this long without a touch (default 60 s)
#define PAGE_NO_SWIPE LV_OBJ_FLAG_USER_1   // set on a page where swiping must not go back (keyboard)
void page_rebuild(void);            // re-run build, keeping the scroll position
bool page_is_open(void);
void page_set_timer(lv_timer_t *t); // deleted automatically when the page closes

// Apps (ui_apps.c)
void apps_menu_build(lv_obj_t *tile);
void apps_menu_update(void);        // refresh the unread badge
const char *wx_icon(int kind);      // weather kind -> icon (ui_apps.c)
void apps_open_group(int g);        // 0 messages, 1 phone, 2 time, 3 system
void apps_open(int i);              // open app i (see APPS[] in ui_apps.c) as a page
void apps_poll(void);               // timer / stopwatch background work (called every 200 ms)
int  settings_build(lv_obj_t *p);   // ui.c
int  build_power(lv_obj_t *p);      // restart / turn off
int  build_connections(lv_obj_t *p); // Bluetooth, WiFi, USB (ui.c)
int  build_wifi(lv_obj_t *p);       // ui_apps.c, opened from CONNECTIONS
void town_done(const char *txt);    // look up a typed town and show the list (ui_apps.c)
void ui_tap_sound(lv_indev_t *in);   // click on every tap of this touch input
void ui_go_face(void);
void ui_ring(const char *title, const char *sub, bool alarm);   // full-screen ringing overlay
