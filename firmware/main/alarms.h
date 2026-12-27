// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
// Sylkron - alarms set on the watch + alarms received from Gadgetbridge
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "hw.h"

#define WATCH_ALARMS 3
typedef struct { uint8_t hour, min, on, days; } walarm_t;   // days: bit0 = Mon ... bit6 = Sun, 0 = once

void      alarms_load(void);
void      alarms_save(void);
walarm_t *alarms_watch(int i);
bool      alarms_next(const rtc_time_t *now, int *h, int *m);  // next enabled alarm today/tomorrow
bool      alarms_due(const rtc_time_t *now);                   // call once per new minute
void      alarms_snooze(const rtc_time_t *now, int minutes);
