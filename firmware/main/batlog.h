// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdbool.h>
#include "hw.h"

// Battery log: every 10 minutes stores battery %, voltage and how long the screen was on.
// Kept in NVS (survives reboots), 144 entries = 24 hours. Read with the console command "batlog".
void batlog_load(void);
void batlog_minute(const rtc_time_t *t);   // call once per new minute
void batlog_screen(bool on);               // screen state changes (counts screen-on time)
void batlog_print(void);
void batlog_clear(void);

// Charge runs: from unplugging the charger until it is plugged in again, the battery reaches
// 2 %, or the watch loses power. The last RUNS_MAX finished runs are kept (newest first).
#define RUNS_MAX 5
enum { RUN_END_CHARGER, RUN_END_LOW, RUN_END_POWER_LOST };
typedef struct {
    uint32_t start;        // minutes since 2000-01-01 (watch time)
    uint32_t minutes;      // duration
    uint8_t  start_pct, end_pct, end_reason, _pad;
} batrun_t;
typedef struct {
    bool     active;       // running on battery right now
    batrun_t cur;          // the current run (when active)
    int      count;
    batrun_t runs[RUNS_MAX];
} batruns_t;
void batruns_get(batruns_t *out);
uint32_t batlog_now_min(const rtc_time_t *t);
