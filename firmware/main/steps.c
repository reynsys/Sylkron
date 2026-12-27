// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
// Sylkron - software step counter.
// The QMI8658's built-in pedometer never counted on this watch, so steps are detected here from
// the accelerometer FIFO (62.5 Hz), read in batches every 1.5 s (one short wake-up).
// Method: |a| is smoothed to about 2 Hz. A step is one clear up-and-down of that curve (the rise and
// the fall both large enough compared with the recent movement). Steps count once START_N come in an
// even rhythm; those first ones are then added too. Tuned with a real recording (console steprec).
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "hw.h"

#define FS        62.5f
#define MIN_GAP   ((int)(0.30f * FS))     // fastest step: ~3.3 steps/s
#define MAX_GAP   ((int)(1.3f * FS))      // slower than this = walking stopped
#define MIN_G     0.08f                   // smallest rise and fall of a step
#define START_N   4                       // even steps needed before counting
#define AGAIN_N   3                       // the same, shortly after a walk (stop and go indoors)
#define AGAIN_T   ((uint32_t)(20 * FS))

static volatile uint32_t count;
static volatile bool debug;
static float f1 = 1.0f, f2 = 1.0f;         // two smoothing stages
static float ext = 1.0f;                   // highest (rising) or lowest (falling) value since the last turn
static float swing = 0.2f;                 // typical size of the recent ups and downs
static float low = 1.0f;                   // the last valley
static bool rising;
static uint32_t t, ext_t, last_peak;
static int streak;
static uint32_t gap_min, gap_max;          // of the steps in the current streak, until it counts

uint32_t hw_steps_raw(void) { return count; }
void hw_steps_reset(void) { count = 0; }
void steps_debug(bool on) { debug = on; }

// ---------- recording (ring buffer in PSRAM)
#define REC_MAX (int)(FS * 1800)
static uint16_t *rec;
static uint32_t rec_n;                     // samples ever written; index = rec_n % REC_MAX
static uint32_t test_a, test_b, test_c0, test_c1;
static volatile bool test_on;
void steps_test_start(void) { test_a = test_b = rec_n; test_c0 = test_c1 = count; test_on = true; }
void steps_test_stop(void) { if (test_on) { test_b = rec_n; test_c1 = count; } test_on = false; }
bool steps_test_active(void) { return test_on; }
uint32_t steps_test_count(void) { uint32_t c = test_on ? count : test_c1; return c >= test_c0 ? c - test_c0 : 0; }
void steps_rec_dump(void)
{
    uint32_t end = rec_n, n = end < REC_MAX ? end : REC_MAX;
    printf("#REC first %lu end %lu test %lu-%lu counted %lu total %lu\n", (unsigned long)(end - n), (unsigned long)end,
           (unsigned long)test_a, (unsigned long)test_b, (unsigned long)steps_test_count(), (unsigned long)count);
    for (uint32_t i = end - n, k = 0; rec && i < end; i++, k++) printf("%u%c", rec[i % REC_MAX], k % 25 == 24 ? '\n' : ' ');
    printf("\n#RECEND\n");
}

static uint32_t walked;                    // when the last step was counted (0 = never)
static int need_n = START_N;

static void step_at(uint32_t when)
{
    uint32_t gap = when - last_peak;
    if (gap < MIN_GAP) return;             // a wobble on the same step
    last_peak = when;
    if (gap > MAX_GAP || streak == 0) {
        streak = 1;
        gap_min = 10000;
        gap_max = 0;
        need_n = walked && when - walked < AGAIN_T ? AGAIN_N : START_N;
        return;
    }
    if (streak < need_n) {                 // walking not proven yet: the gaps must be alike
        if (gap < gap_min) gap_min = gap;
        if (gap > gap_max) gap_max = gap;
        if (gap_max > gap_min * 2) { streak = 2; gap_min = gap_max = gap; return; }
        if (++streak < need_n) return;
        count += need_n;
    } else count++;
    walked = when;
}

static void sample(float mag)
{
    t++;
    if (mag > 2.5f) mag = 2.5f;            // one hard knock must not hide the steps after it
    f1 += (mag - f1) * 0.25f;
    f2 += (f1 - f2) * 0.25f;
    swing += (0.2f - swing) * 0.004f;      // back to normal within ~4 s
    float need = fmaxf(MIN_G, swing * 0.3f);
    if (rising) {
        if (f2 > ext) { ext = f2; ext_t = t; }
        else if (ext - f2 > need) {        // over the top: that was a step
            if (ext - low > need) step_at(ext_t);
            swing += (ext - low - swing) * 0.3f;
            rising = false;
            ext = f2;
        }
    } else {
        if (f2 < ext) ext = f2;
        else if (f2 - ext > need) { rising = true; low = ext; ext = f2; ext_t = t; }
    }
}

static volatile bool quick;
void steps_quick(bool on) { quick = on; }

static void steps_task(void *arg)
{
    static int16_t xyz[128][3];
    int empty = 0;
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(quick ? 500 : 1500));   // shorter while the screen is on: the number follows you
        int n = hw_imu_fifo(xyz, 128);
        if (debug) printf("#S %lu %d", (unsigned long)count, n);
        if (!n) empty++;
        for (int i = 0; i < n; i++) {
            float x = xyz[i][0] * (4.0f / 32768.0f), y = xyz[i][1] * (4.0f / 32768.0f), z = xyz[i][2] * (4.0f / 32768.0f);
            float m = sqrtf(x * x + y * y + z * z);
            if (empty && !i) {              // samples were lost while the sensor was stuck
                f1 = f2 = ext = low = m;
                if (empty > 3) streak = 0; else last_peak = t;
                empty = 0;
            }
            sample(m);
            if (rec) { rec[rec_n % REC_MAX] = (uint16_t)(m * 1000); rec_n++; }
            if (debug) printf(" %d", (int)(m * 1000));
        }
        if (debug) printf("\n");
    }
}

void steps_start(void)
{
    if (!hw_imu_ok()) return;
    rec = heap_caps_malloc(REC_MAX * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    xTaskCreate(steps_task, "steps", 3072, NULL, 3, NULL);
}
