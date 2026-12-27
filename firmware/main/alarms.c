// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
#include "alarms.h"
#include <string.h>
#include "nvs.h"
#include "ble.h"

static walarm_t wa[WATCH_ALARMS] = { {7, 0, 0, 0x1F}, {8, 0, 0, 0x60}, {12, 0, 0, 0} };
static int snooze_at = -1;           // minutes since midnight, one-shot

void alarms_load(void)
{
    nvs_handle_t h;
    if (nvs_open("damn", NVS_READONLY, &h) != ESP_OK) return;
    size_t len = sizeof(wa);
    walarm_t tmp[WATCH_ALARMS];
    if (nvs_get_blob(h, "alarms", tmp, &len) == ESP_OK && len == sizeof(wa)) memcpy(wa, tmp, sizeof(wa));
    nvs_close(h);
}

void alarms_save(void)
{
    nvs_handle_t h;
    if (nvs_open("damn", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "alarms", wa, sizeof(wa));
    nvs_commit(h);
    nvs_close(h);
}

walarm_t *alarms_watch(int i) { return &wa[i]; }

static uint8_t day_bit(int wday) { return wday == 0 ? 0x40 : (uint8_t)(1 << (wday - 1)); }   // rtc wday 0 = Sunday

// Collect all enabled alarms (watch + phone + snooze) as minutes-since-midnight with their day mask
typedef struct { int mins; uint8_t days; } slot_t;
static int collect(slot_t *out, int max)
{
    int n = 0;
    for (int i = 0; i < WATCH_ALARMS && n < max; i++)
        if (wa[i].on) out[n++] = (slot_t){ wa[i].hour * 60 + wa[i].min, wa[i].days };
    ble_lock();
    ble_state_t *s = ble_state();
    for (int i = 0; i < s->alarm_count && n < max; i++)
        if (s->alarms[i].on) out[n++] = (slot_t){ s->alarms[i].hour * 60 + s->alarms[i].min, s->alarms[i].rep & 0x7F };
    ble_unlock();
    if (snooze_at >= 0 && n < max) out[n++] = (slot_t){ snooze_at, 0 };
    return n;
}

bool alarms_next(const rtc_time_t *now, int *h, int *m)
{
    slot_t sl[WATCH_ALARMS + PHONE_ALARMS_MAX + 1];
    int n = collect(sl, sizeof(sl) / sizeof(sl[0]));
    int cur = now->hour * 60 + now->min, best = -1;
    for (int i = 0; i < n; i++) {
        for (int d = 0; d < 8; d++) {                 // look ahead up to a week
            int wd = (now->wday + d) % 7;
            int t = sl[i].mins + d * 1440;
            if (t <= cur) continue;
            if (sl[i].days && !(sl[i].days & day_bit(wd))) continue;
            if (best < 0 || t < best) best = t;
            break;
        }
    }
    if (best < 0) return false;
    *h = (best % 1440) / 60;
    *m = best % 60;
    return true;
}

bool alarms_due(const rtc_time_t *now)
{
    int cur = now->hour * 60 + now->min;
    bool due = false;
    if (snooze_at == cur) { snooze_at = -1; due = true; }
    bool changed = false;
    for (int i = 0; i < WATCH_ALARMS; i++) {
        if (!wa[i].on || wa[i].hour * 60 + wa[i].min != cur) continue;
        if (wa[i].days && !(wa[i].days & day_bit(now->wday))) continue;
        due = true;
        if (!wa[i].days) { wa[i].on = 0; changed = true; }   // one-off alarm switches itself off
    }
    if (changed) alarms_save();
    ble_lock();
    ble_state_t *s = ble_state();
    for (int i = 0; i < s->alarm_count; i++) {
        phone_alarm_t *a = &s->alarms[i];
        if (!a->on || a->hour * 60 + a->min != cur) continue;
        if ((a->rep & 0x7F) && !(a->rep & day_bit(now->wday))) continue;
        due = true;
    }
    ble_unlock();
    return due;
}

void alarms_snooze(const rtc_time_t *now, int minutes) { snooze_at = (now->hour * 60 + now->min + minutes) % 1440; }
