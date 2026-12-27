// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
#include "batlog.h"
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_pm.h"
#include "esp_attr.h"
#include "ble.h"
#include "wifi_wx.h"

#define N 144

typedef struct {
    uint8_t day, hour, min, pct;
    uint16_t mv;
    uint8_t flags;        // bit0 charging, bit1 USB, bit2 phone linked, bit3 WiFi was used, bits 4-7 time asleep (0..15 = 0..100 %)
    uint8_t scr_min10;    // screen-on time in the interval, units of 6 s (0..100 = 0..10 min)
} entry_t;

static entry_t log_[N];
static uint16_t head, count;
static int64_t on_since = -1, on_us;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static batruns_t R;              // charge runs; R.cur is only meaningful while R.active

static void save(void)
{
    nvs_handle_t h;
    if (nvs_open("damn", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "batlog", log_, sizeof(log_));
    nvs_set_u16(h, "batlog_h", head);
    nvs_set_u16(h, "batlog_n", count);
    nvs_commit(h);
    nvs_close(h);
}

// Real light-sleep time, reported by the power manager (it does not sleep while USB is plugged in)
static volatile int64_t slept_us;
static int64_t slept_seen, slept_at;
static esp_err_t IRAM_ATTR slept_cb(int64_t us, void *arg) { slept_us += us; return ESP_OK; }

void batlog_load(void)
{
    esp_pm_sleep_cbs_register_config_t sc = { .exit_cb = slept_cb };
    esp_pm_light_sleep_register_cbs(&sc);
    nvs_handle_t h;
    if (nvs_open("damn", NVS_READONLY, &h) != ESP_OK) return;
    size_t len = sizeof(log_);
    if (nvs_get_blob(h, "batlog", log_, &len) != ESP_OK || len != sizeof(log_)) { memset(log_, 0, sizeof(log_)); }
    else { nvs_get_u16(h, "batlog_h", &head); nvs_get_u16(h, "batlog_n", &count); }
    if (head >= N || count > N) head = count = 0;
    len = sizeof(R);
    if (nvs_get_blob(h, "batruns", &R, &len) != ESP_OK || len != sizeof(R) || R.count > RUNS_MAX) memset(&R, 0, sizeof(R));
    nvs_close(h);
}

void batlog_screen(bool on)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    if (on && on_since < 0) on_since = now;
    else if (!on && on_since >= 0) { on_us += now - on_since; on_since = -1; }
    portEXIT_CRITICAL(&mux);
}

// ------------------------------------------------------------ charge runs
static bool runs_checked;        // boot check done
static bool low_done;            // run ended at 2 %: don't start a new one until charged

uint32_t batlog_now_min(const rtc_time_t *t)
{
    // days since 2000-01-01 (Howard Hinnant's days_from_civil), then minutes
    int y = t->year, m = t->month, d = t->day;
    if (y < 2000 || m < 1 || m > 12) return 0;
    y -= m <= 2;
    int era = y / 400, yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int32_t days = era * 146097 + doe - 719468 - 10957;     // 1970 epoch -> 2000 epoch
    return (uint32_t)days * 1440 + t->hour * 60 + t->min;
}

static void runs_save(void)
{
    nvs_handle_t h;
    if (nvs_open("damn", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "batruns", &R, sizeof(R));
    nvs_commit(h);
    nvs_close(h);
}

static void run_finish(uint32_t end_min, int end_pct, int reason)
{
    batrun_t r = R.cur;
    r.minutes = end_min > r.start ? end_min - r.start : 0;
    r.end_pct = end_pct;
    r.end_reason = reason;
    memmove(&R.runs[1], &R.runs[0], sizeof(batrun_t) * (RUNS_MAX - 1));
    R.runs[0] = r;
    if (R.count < RUNS_MAX) R.count++;
    R.active = false;
    runs_save();
    printf("batrun: ended (%d) after %lu min, %u%% -> %d%%\n", reason, (unsigned long)r.minutes, r.start_pct, end_pct);
}

static void runs_minute(const rtc_time_t *t, const batt_t *b)
{
    uint32_t now = batlog_now_min(t);
    if (!now || !b->present) return;
    if (!runs_checked) {
        runs_checked = true;
        // A run that was going when the watch last stopped: it's still the same run after a quick
        // restart, but if more than 15 minutes are missing the watch ran out of power (or was off).
        uint32_t last = R.cur.start + R.cur.minutes;
        if (R.active && (b->usb || now < last || now - last > 15))
            run_finish(last, R.cur.end_pct, RUN_END_POWER_LOST);
    }
    if (b->usb) {
        low_done = false;
        if (R.active) run_finish(now, b->percent, RUN_END_CHARGER);
        return;
    }
    if (!R.active) {
        if (low_done) return;
        R.active = true;
        R.cur = (batrun_t){ .start = now, .minutes = 0, .start_pct = b->percent, .end_pct = b->percent };
        runs_save();
        printf("batrun: started at %d%%\n", b->percent);
        return;
    }
    R.cur.minutes = now > R.cur.start ? now - R.cur.start : 0;
    R.cur.end_pct = b->percent;
    if (b->percent <= 2) { low_done = true; run_finish(now, b->percent, RUN_END_LOW); }
    else if (t->min % 10 == 0 || b->percent <= 5) runs_save();     // progress survives a dead battery
}

void batruns_get(batruns_t *out) { *out = R; }

void batlog_minute(const rtc_time_t *t)
{
    batt_t bt;
    hw_batt_read(&bt);
    runs_minute(t, &bt);
    if (t->min % 10) return;
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    int64_t us = on_us;
    if (on_since >= 0) { us += now - on_since; on_since = now; }
    on_us = 0;
    portEXIT_CRITICAL(&mux);

    batt_t b = bt;
    int u = (int)(us / 6000000);
    int64_t s = slept_us, span = now - slept_at;
    int sl = span > 0 ? (int)((s - slept_seen) * 15 / span) : 0;
    slept_seen = s; slept_at = now;
    if (sl > 15) sl = 15;
    ble_lock();
    bool linked = ble_state()->connected;
    ble_unlock();
    entry_t e = { .day = t->day, .hour = t->hour, .min = t->min, .pct = b.percent, .mv = b.mv,
                  .flags = (b.charging ? 1 : 0) | (b.usb ? 2 : 0) | (linked ? 4 : 0) | (wifiwx_was_used() ? 8 : 0) | (sl << 4), .scr_min10 = u > 255 ? 255 : u };
    log_[head] = e;
    head = (head + 1) % N;
    if (count < N) count++;
    save();
}

void batlog_print(void)
{
    printf("#BATLOG %u entries (day hh:mm  %%  mV  screen-on-min  asleep  flags)\n", count);
    for (int i = 0; i < count; i++) {
        const entry_t *e = &log_[(head + N - count + i) % N];
        printf("%02u %02u:%02u %3u%% %4umV scr %2u.%u slp %3u%% %s%s%s%s\n", e->day, e->hour, e->min, e->pct, e->mv,
               e->scr_min10 / 10, e->scr_min10 % 10, (e->flags >> 4) * 100 / 15, e->flags & 2 ? "USB " : "", e->flags & 1 ? "CHG " : "",
               e->flags & 4 ? "LINK " : "", e->flags & 8 ? "WIFI" : "");
    }
    printf("#RUNS active=%d", R.active);
    if (R.active) printf(" (%lu min, %u%% -> %u%%)", (unsigned long)R.cur.minutes, R.cur.start_pct, R.cur.end_pct);
    printf("\n");
    for (int i = 0; i < R.count; i++)
        printf("run %d: %lu min, %u%% -> %u%%, end %u\n", i, (unsigned long)R.runs[i].minutes, R.runs[i].start_pct, R.runs[i].end_pct, R.runs[i].end_reason);
    printf("#END\n");
}

void batlog_clear(void)
{
    head = count = 0;
    memset(log_, 0, sizeof(log_));
    save();
    memset(&R, 0, sizeof(R));
    runs_save();
}
