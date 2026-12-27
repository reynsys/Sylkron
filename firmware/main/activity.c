// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
#include "activity.h"
#include "nvs.h"
#include "esp_log.h"

// The QMI8658 counter is cleared on every boot (sensor reset), so the day's total is
// base (steps saved earlier today) + current hardware count.
static uint32_t base, last_saved;
static int day_key = -1;
static uint32_t ticks;
static volatile uint32_t last_total;
uint32_t activity_last(void) { return last_total; }

static int ymd(const rtc_time_t *t) { return t->year * 10000 + t->month * 100 + t->day; }

static void save(uint32_t total)
{
    nvs_handle_t h;
    if (nvs_open("damn", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_i32(h, "act_day", day_key);
    nvs_set_u32(h, "act_steps", total);
    nvs_commit(h);
    nvs_close(h);
    last_saved = total;
}

void activity_flush(void) { if (day_key > 0) save(last_total); }   // before a restart

void activity_init(const rtc_time_t *now)
{
    day_key = ymd(now);
    nvs_handle_t h;
    int32_t d = 0;
    uint32_t s = 0;
    if (nvs_open("damn", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i32(h, "act_day", &d);
        nvs_get_u32(h, "act_steps", &s);
        nvs_close(h);
    }
    base = (d == day_key) ? s : 0;
    last_saved = base;
    ESP_LOGI("activity", "day %d, restored %lu steps", day_key, (unsigned long)base);
}

uint32_t activity_steps(const rtc_time_t *now)
{
    int key = ymd(now);
    if (day_key < 0) activity_init(now);
    if (key != day_key) {                  // midnight: start a new day
        hw_steps_reset();
        base = 0;
        day_key = key;
        save(0);
    }
    uint32_t total = base + hw_steps_raw();
    last_total = total;
    // Save at most every 5 minutes, and only when something changed (limits flash wear)
    if (++ticks >= 300 && total != last_saved) { ticks = 0; save(total); }
    return total;
}
