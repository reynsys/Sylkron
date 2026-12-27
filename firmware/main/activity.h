// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
// Sylkron - daily step count (survives reboots, resets at midnight)
#pragma once
#include <stdint.h>
#include "hw.h"

void     activity_init(const rtc_time_t *now);
uint32_t activity_steps(const rtc_time_t *now);   // call regularly (e.g. once per second)
uint32_t activity_last(void);                     // last value returned by activity_steps (any thread)
void     activity_flush(void);                    // save now (before a restart)
