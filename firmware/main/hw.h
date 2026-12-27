// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
// Sylkron - hardware access: RTC (PCF85063), PMIC (AXP2101), side buttons
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct { int year, month, day, wday, hour, min, sec; bool valid; } rtc_time_t;
typedef struct { int percent; int mv; bool present, charging, usb, full; } batt_t;   // full = charger says done

esp_err_t hw_init(void);              // call after bsp_display_start() (shares its I2C bus)
void hw_rtc_read(rtc_time_t *t);
void hw_rtc_write(const rtc_time_t *t);
void hw_batt_read(batt_t *b);
void hw_pmu_dump(void);               // debug: print charger registers
typedef enum { HW_BTN_NONE, HW_BTN_DOWN, HW_BTN_SHORT, HW_BTN_HOLD } hw_btn_t;
hw_btn_t hw_button_event(void);       // PWR or BOOT; call regularly
void hw_power_off(void);              // whole watch off; the PWR button starts it again

// QMI8658 motion sensor
bool     hw_imu_ok(void);
void     hw_imu_write(uint8_t reg, uint8_t val);   // debug
void     hw_imu_dump(void);           // debug: print IMU registers
uint32_t hw_steps_raw(void);          // step count since boot / last reset (software counter, steps.c)
uint32_t hw_imu_restarts(void);       // times the stuck accelerometer was restarted since boot
int      hw_imu_fifo(int16_t (*xyz)[3], int max);   // buffered accel samples (62.5 Hz)
void     steps_start(void);           // start the step counter task (after hw_init)
void     steps_debug(bool on);        // stream raw motion magnitudes to the console
void     hw_steps_reset(void);
// The last 30 minutes of motion strength (mg, 62.5 Hz) are always kept in RAM, to tune the counter
// with real walking. The walk test marks a part of it.
void     steps_quick(bool on);        // true while the screen is on: read the sensor more often
void     steps_test_start(void);
void     steps_test_stop(void);
bool     steps_test_active(void);
uint32_t steps_test_count(void);      // steps counted in the (last) test
void     steps_rec_dump(void);        // console: print the recording
bool     hw_accel_read(float g[3]);   // acceleration in g (x, y, z)
bool     hw_imu_temp(float *c);       // sensor die temperature (reads warm when worn)
