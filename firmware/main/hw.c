// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
#include "hw.h"
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "bsp/esp-bsp.h"

static const char *TAG = "hw";

#define RTC_ADDR 0x51   // PCF85063
#define PMU_ADDR 0x34   // AXP2101
#define IMU_ADDR 0x6B   // QMI8658
#define BTN_BOOT GPIO_NUM_0    // active low
#define BTN_PWR  GPIO_NUM_10   // active high

static i2c_master_dev_handle_t rtc_dev, pmu_dev, imu_dev;
static bool imu_ok;

static esp_err_t reg_read(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *buf, size_t len)
{
    return i2c_master_transmit_receive(dev, &reg, 1, buf, len, 100);
}

static esp_err_t reg_write(i2c_master_dev_handle_t dev, uint8_t reg, const uint8_t *buf, size_t len)
{
    uint8_t tmp[16];
    tmp[0] = reg;
    memcpy(&tmp[1], buf, len);
    return i2c_master_transmit(dev, tmp, len + 1, 100);
}

static esp_err_t reg_set_bit(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t bit)
{
    uint8_t v;
    ESP_RETURN_ON_ERROR(reg_read(dev, reg, &v, 1), TAG, "read 0x%02x", reg);
    v |= (1 << bit);
    return reg_write(dev, reg, &v, 1);
}

// Change only the bits in mask
static esp_err_t reg_bits(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t mask, uint8_t val)
{
    uint8_t v;
    ESP_RETURN_ON_ERROR(reg_read(dev, reg, &v, 1), TAG, "read 0x%02x", reg);
    uint8_t n = (v & ~mask) | (val & mask);
    return n == v ? ESP_OK : reg_write(dev, reg, &n, 1);
}

static uint8_t bcd2bin(uint8_t v) { return (v >> 4) * 10 + (v & 0x0F); }
static uint8_t bin2bcd(uint8_t v) { return ((v / 10) << 4) | (v % 10); }

// ---------- RTC ----------
void hw_rtc_read(rtc_time_t *t)
{
    uint8_t r[7];
    if (reg_read(rtc_dev, 0x04, r, 7) != ESP_OK) { t->valid = false; return; }
    t->valid = !(r[0] & 0x80);
    t->sec   = bcd2bin(r[0] & 0x7F);
    t->min   = bcd2bin(r[1] & 0x7F);
    t->hour  = bcd2bin(r[2] & 0x3F);
    t->day   = bcd2bin(r[3] & 0x3F);
    t->wday  = r[4] & 0x07;
    t->month = bcd2bin(r[5] & 0x1F);
    t->year  = 2000 + bcd2bin(r[6]);
}

void hw_rtc_write(const rtc_time_t *t)
{
    uint8_t r[7] = {
        bin2bcd(t->sec), bin2bcd(t->min), bin2bcd(t->hour), bin2bcd(t->day),
        (uint8_t)t->wday, bin2bcd(t->month), bin2bcd(t->year - 2000),
    };
    reg_write(rtc_dev, 0x04, r, 7);
}

static int day_of_week(int y, int m, int d)
{
    static const int k[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + k[m - 1] + d) % 7;
}

static void rtc_init_from_build_time(void)
{
    rtc_time_t t;
    hw_rtc_read(&t);
    if (t.valid && t.year >= 2025) return;
    static const char *months = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char mon[4] = {0};
    sscanf(__DATE__, "%3s %d %d", mon, &t.day, &t.year);
    sscanf(__TIME__, "%d:%d:%d", &t.hour, &t.min, &t.sec);
    t.month = (strstr(months, mon) - months) / 3 + 1;
    t.wday = day_of_week(t.year, t.month, t.day);
    hw_rtc_write(&t);
    ESP_LOGW(TAG, "RTC was not set; set to build time %s %s", __DATE__, __TIME__);
}

// ---------- PMIC ----------
void hw_batt_read(batt_t *b)
{
    uint8_t s1 = 0, s2 = 0, pct = 0, v[2] = {0};
    reg_read(pmu_dev, 0x00, &s1, 1);
    reg_read(pmu_dev, 0x01, &s2, 1);
    reg_read(pmu_dev, 0xA4, &pct, 1);
    reg_read(pmu_dev, 0x34, v, 2);
    b->present  = s1 & (1 << 3);
    b->usb      = s1 & (1 << 5);
    b->charging = ((s2 >> 5) & 0x03) == 0x01;
    b->full     = b->usb && (s2 & 0x07) == 0x04;       // charger state 4 = charge done
    b->percent  = pct > 100 ? 100 : pct;
    b->mv       = ((v[0] & 0x1F) << 8) | v[1];
}

void hw_pmu_dump(void)
{
    static const uint8_t R[] = { 0x00, 0x01, 0x14, 0x15, 0x16, 0x18, 0x30, 0x50, 0x61, 0x62, 0x63, 0x64, 0x68, 0xA4 };
    printf("#PMU");
    for (int i = 0; i < (int)sizeof(R); i++) { uint8_t v = 0; reg_read(pmu_dev, R[i], &v, 1); printf(" %02x=%02x", R[i], v); }
    printf("\n");
}

// Charger set up the way Waveshare's own firmware does it for this board
static void pmu_charger_init(void)
{
    reg_bits(pmu_dev, 0x30, 1 << 1, 0);        // battery temperature (TS) input off: this board has no sensor
                                               // there, and a floating pin makes the charger stop at random
    reg_bits(pmu_dev, 0x61, 0x0F, 2);          // precharge 50 mA
    reg_bits(pmu_dev, 0x62, 0x1F, 10);         // charge current 400 mA
    reg_bits(pmu_dev, 0x63, 0x0F, 1);          // finished below 25 mA
    reg_bits(pmu_dev, 0x64, 0x07, 3);          // charge to 4.2 V
    reg_bits(pmu_dev, 0x18, 1 << 1, 1 << 1);   // battery charging enabled
}

// ---------- QMI8658 IMU ----------
#define QMI_CTRL1 0x02
#define QMI_CTRL2 0x03
#define QMI_CTRL5 0x06
#define QMI_CTRL7 0x08
#define QMI_CTRL8 0x09
#define QMI_CTRL9 0x0A
#define QMI_STATUS_INT 0x2D
#define QMI_AX_L 0x35
#define QMI_FIFO_WTM 0x13
#define QMI_FIFO_CTRL 0x14
#define QMI_FIFO_CNT 0x15      // + 0x16 FIFO_STATUS (count msb in bits 1:0, not-empty = bit4)
#define QMI_FIFO_DATA 0x17
#define FIFO_MODE ((3 << 2) | 2)   // 128 samples, stream mode
#define QMI_RST_RESULT 0x4D
#define QMI_RESET 0x60

// One user of the IMU at a time: the step task's FIFO read is a multi-step command sequence
// and must not be interleaved with the UI's accelerometer reads.
static SemaphoreHandle_t imu_mtx;
static void imu_lock(void) { xSemaphoreTakeRecursive(imu_mtx, portMAX_DELAY); }   // created in hw_init
static void imu_unlock(void) { xSemaphoreGiveRecursive(imu_mtx); }
static uint32_t fifo_fail, fifo_resets, imu_restarts;
static bool imu_init(void);

static esp_err_t imu_w(uint8_t reg, uint8_t v) { return reg_write(imu_dev, reg, &v, 1); }
static int imu_r(uint8_t reg) { uint8_t v; return reg_read(imu_dev, reg, &v, 1) == ESP_OK ? v : -1; }

// CTRL9 command handshake (STATUS_INT bit7 = command done)
static bool imu_cmd(uint8_t cmd)
{
    imu_w(QMI_CTRL9, cmd);
    int v, n = 0;
    do { vTaskDelay(1); v = imu_r(QMI_STATUS_INT); } while (v >= 0 && !(v & 0x80) && ++n < 200);
    imu_w(QMI_CTRL9, 0x00);   // ACK
    n = 0;
    do { vTaskDelay(1); v = imu_r(QMI_STATUS_INT); } while (v >= 0 && (v & 0x80) && ++n < 200);
    return n < 200;
}

static bool imu_init(void)
{
    if (imu_r(0x00) != 0x05) { ESP_LOGE(TAG, "QMI8658 not found"); return false; }
    imu_w(QMI_RESET, 0xB0);
    for (int i = 0; i < 50 && imu_r(QMI_RST_RESULT) != 0x80; i++) vTaskDelay(pdMS_TO_TICKS(10));
    imu_w(QMI_CTRL1, 0x40);        // address auto-increment, little endian
    imu_w(QMI_CTRL8, 0x80);        // STATUS_INT bit7 used as CTRL9 handshake
    imu_w(QMI_CTRL7, 0x00);        // sensors off while configuring, async mode
    imu_w(QMI_CTRL2, (1 << 4) | 7);// accel +-4 g, 62.5 Hz (aODR 7; 6 would be 125 Hz)
    imu_w(QMI_CTRL5, 0x00);        // accel low-pass filter off (it blurred the step peaks)
    imu_cmd(0x04);                 // reset FIFO
    imu_w(QMI_FIFO_CTRL, FIFO_MODE);
    imu_w(QMI_FIFO_WTM, 64);
    imu_w(QMI_CTRL7, 0x01);        // accelerometer on
    ESP_LOGI(TAG, "QMI8658 ready");
    return true;
}

uint32_t hw_imu_restarts(void) { return imu_restarts; }
bool hw_imu_ok(void) { return imu_ok; }

void hw_imu_write(uint8_t reg, uint8_t val) { imu_lock(); imu_w(reg, val); imu_unlock(); }

void hw_imu_dump(void)
{
    imu_lock();
    printf("#IMU");
    for (int r = 0x00; r <= 0x0A; r++) printf(" %02x=%02x", r, imu_r(r));
    printf(" st0=%02x st1=%02x stint=%02x", imu_r(0x2E), imu_r(0x2F), imu_r(QMI_STATUS_INT));
    printf(" fifo wtm=%02x ctrl=%02x cnt=%02x st=%02x", imu_r(0x13), imu_r(0x14), imu_r(0x15), imu_r(0x16));
    printf(" steps=%lu\n", (unsigned long)hw_steps_raw());
    printf("#FIFO fails=%lu resets=%lu imu_restarts=%lu\n", (unsigned long)fifo_fail, (unsigned long)fifo_resets, (unsigned long)imu_restarts);
    imu_unlock();
}

// Accelerometer samples buffered in the sensor's FIFO (62.5 Hz, up to 128 = 2 s). Returns the
// number of xyz samples copied (raw counts, +-4 g = +-32768).
int hw_imu_fifo(int16_t (*xyz)[3], int max)
{
    static uint8_t buf[128 * 6];
    static int fails_in_row;
    static int stalls;
    uint8_t c[2];
    if (!imu_ok) return 0;
    imu_lock();
    if (reg_read(imu_dev, QMI_FIFO_CNT, c, 2) != ESP_OK) { imu_unlock(); return 0; }
    int bytes = (c[1] & 0x10) ? 2 * (((c[1] & 0x03) << 8) | c[0]) : 0;
    // Watchdog: the accelerometer has been seen to stop sampling (FIFO stops filling). Called
    // every 1.5 s, so a healthy sensor always has ~90 samples here; an empty one is stuck.
    if (bytes <= 6) {
        if (++stalls >= 1) {
            stalls = 0;
            imu_restarts++;
            ESP_LOGW(TAG, "accelerometer stalled, restarting it (%lu): ctrl1-9 %02x %02x %02x %02x %02x %02x %02x %02x %02x "
                     "st0 %02x st1 %02x stint %02x fifo %02x %02x %02x %02x", (unsigned long)imu_restarts,
                     imu_r(0x02), imu_r(0x03), imu_r(0x04), imu_r(0x05), imu_r(0x06), imu_r(0x07), imu_r(0x08), imu_r(0x09), imu_r(0x0A),
                     imu_r(0x2E), imu_r(0x2F), imu_r(0x2D), imu_r(0x13), imu_r(0x14), imu_r(0x15), imu_r(0x16));
            imu_init();
        }
        imu_unlock();
        return 0;
    }
    stalls = 0;
    if (bytes > (int)sizeof(buf)) bytes = sizeof(buf);
    bytes -= bytes % 6;
    esp_err_t e = ESP_FAIL;
    if (bytes > 0 && imu_cmd(0x05)) e = reg_read(imu_dev, QMI_FIFO_DATA, buf, bytes);   // request FIFO read mode
    imu_w(QMI_FIFO_CTRL, FIFO_MODE);                           // leave read mode (also after a failure)
    if (e != ESP_OK) {
        fifo_fail++;
        if (++fails_in_row >= 3) {                             // stuck: clear the handshake and reset the FIFO
            imu_w(QMI_CTRL9, 0x00);
            imu_cmd(0x04);
            imu_w(QMI_FIFO_CTRL, FIFO_MODE);
            imu_w(QMI_FIFO_WTM, 64);
            fifo_resets++;
            fails_in_row = 0;
            ESP_LOGW(TAG, "IMU FIFO reset");
        }
        imu_unlock();
        return 0;
    }
    fails_in_row = 0;
    imu_unlock();
    int n = bytes / 6;
    if (n > max) n = max;
    for (int i = 0; i < n; i++)
        for (int k = 0; k < 3; k++) xyz[i][k] = (int16_t)(buf[6 * i + 2 * k] | (buf[6 * i + 2 * k + 1] << 8));
    return n;
}

bool hw_accel_read(float g[3])
{
    uint8_t b[6];
    if (!imu_ok) return false;
    imu_lock();
    esp_err_t e = reg_read(imu_dev, QMI_AX_L, b, 6);
    imu_unlock();
    if (e != ESP_OK) return false;
    for (int i = 0; i < 3; i++) g[i] = (int16_t)(b[2 * i] | (b[2 * i + 1] << 8)) * (4.0f / 32768.0f);
    return true;
}

bool hw_imu_temp(float *c)
{
    uint8_t b[2];
    if (!imu_ok) return false;
    imu_lock();
    esp_err_t e = reg_read(imu_dev, 0x33, b, 2);
    imu_unlock();
    if (e != ESP_OK) return false;
    *c = (int16_t)(b[0] | (b[1] << 8)) / 256.0f;
    return true;
}

// ---------- Buttons ----------
// Side buttons: DOWN when pressed, then SHORT when let go, or HOLD after 1.2 s (then no SHORT)
hw_btn_t hw_button_event(void)
{
    static int64_t since;                 // 0 = up, -1 = hold already reported
    bool now = gpio_get_level(BTN_PWR) == 1 || gpio_get_level(BTN_BOOT) == 0;
    if (now && !since) { since = esp_timer_get_time(); return HW_BTN_DOWN; }
    if (now && since > 0 && esp_timer_get_time() - since > 1200000) { since = -1; return HW_BTN_HOLD; }
    if (!now && since) { bool shrt = since > 0; since = 0; return shrt ? HW_BTN_SHORT : HW_BTN_NONE; }
    return HW_BTN_NONE;
}

void hw_power_off(void) { reg_set_bit(pmu_dev, 0x10, 0); }     // AXP2101 soft power-off

esp_err_t hw_init(void)
{
    imu_mtx = xSemaphoreCreateRecursiveMutex();
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    i2c_device_config_t rtc_cfg = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = RTC_ADDR, .scl_speed_hz = 400000 };
    i2c_device_config_t pmu_cfg = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = PMU_ADDR, .scl_speed_hz = 400000 };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &rtc_cfg, &rtc_dev), TAG, "rtc");
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &pmu_cfg, &pmu_dev), TAG, "pmu");
    i2c_device_config_t imu_cfg = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = IMU_ADDR, .scl_speed_hz = 400000 };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &imu_cfg, &imu_dev), TAG, "imu");

    rtc_init_from_build_time();
    reg_set_bit(pmu_dev, 0x68, 0);   // battery detection on
    reg_set_bit(pmu_dev, 0x30, 0);   // battery voltage ADC on
    reg_set_bit(pmu_dev, 0x18, 3);   // fuel gauge on
    hw_pmu_dump();                   // before / after, in the boot log
    pmu_charger_init();
    hw_pmu_dump();

    gpio_config_t boot = { .pin_bit_mask = 1ULL << BTN_BOOT, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE };
    gpio_config_t pwr  = { .pin_bit_mask = 1ULL << BTN_PWR,  .mode = GPIO_MODE_INPUT };
    gpio_config(&boot);
    gpio_config(&pwr);
    imu_ok = imu_init();
    return ESP_OK;
}
