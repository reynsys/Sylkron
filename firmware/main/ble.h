// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
// Sylkron - Bluetooth LE link to Gadgetbridge (Android), using its Bangle.js protocol:
// Nordic UART service; phone sends "\x10GB({...})\n" lines and "\x10setTime(...)" JS; watch replies JSON + "\r\n".
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define BLE_DEVICE_NAME "Bangle.js DAMN"   // Gadgetbridge only recognises names matching Bangle.js*/Espruino*/...

#define NOTIF_MAX 12
typedef struct {
    int32_t  id;
    char     src[24];      // app name, e.g. "WhatsApp"
    char     title[48];
    char     body[160];
    uint8_t  hour, min;    // when it arrived (watch local time)
} notif_t;

#define PHONE_ALARMS_MAX 6
typedef struct { uint8_t hour, min, rep, on; } phone_alarm_t;   // rep: day bitmask (bit0 = Monday)

// Weather, filled by Gadgetbridge (current day) and/or the WiFi backup (current + forecast).
// Saved to flash so it survives restarts.
enum { WX_KIND_CLOUD, WX_KIND_SUN, WX_KIND_PARTLY, WX_KIND_RAIN, WX_KIND_SNOW, WX_KIND_STORM, WX_KIND_FOG };
#define WX_FC_DAYS 3
typedef struct {
    int8_t   temp, hi, lo;         // degrees C
    uint8_t  hum, rain;            // humidity %, chance of rain %
    uint16_t wind;                 // km/h
    uint16_t wdir;                 // degrees the wind comes from
    uint8_t  kind;                 // WX_KIND_*
    uint8_t  src;                  // WX_SRC_PHONE / WX_SRC_WIFI
    uint8_t  h, m;                 // watch time it arrived
    uint32_t at;                   // minutes since 2000 when it arrived (for its age)
    char     txt[32], loc[32];
    uint8_t  fc_n;                 // forecast days (tomorrow onwards), WiFi only
    struct { uint8_t wday; int8_t hi, lo; uint8_t kind; } fc[WX_FC_DAYS];
    uint32_t fc_at;                // minutes since 2000 when the forecast arrived
} weather_t;

typedef struct {
    bool     connected;
    uint32_t notif_seq;            // increments on every new notification
    int      notif_count;
    notif_t  notif[NOTIF_MAX];     // newest first
    bool     call_active;
    uint32_t call_seq;             // increments on every call state change
    char     call_name[40], call_number[24];
    bool     music_playing;
    uint32_t music_seq;
    char     music_artist[40], music_track[56];
    bool     weather_valid;
    uint32_t weather_seq;          // increments on every update
    weather_t wx;
    uint32_t alarms_seq;
    int      alarm_count;
    phone_alarm_t alarms[PHONE_ALARMS_MAX];
    uint32_t find_seq;             // phone asked "find my watch"
    bool     find_on;
    uint32_t time_seq;             // phone set the time
} ble_state_t;

enum { WX_SRC_PHONE, WX_SRC_WIFI };
void ble_set_weather(const weather_t *now, int src);   // current conditions (keeps the forecast); takes the lock
void ble_set_forecast(const weather_t *fc);           // copies fc_n/fc[]; takes the lock
int  ble_weather_age_min(void);    // minutes since the current weather arrived, -1 = never
int  ble_forecast_age_min(void);   // minutes since the forecast arrived, -1 = never
int  wx_kind_from_text(const char *txt);
void ble_start(void);
void ble_set_enabled(bool on);     // off = stop advertising and drop the link; radio stays idle
bool ble_is_enabled(void);
void ble_phone_alarm_toggle(int i);   // on the watch only; the phone's next alarm message replaces it
float ble_tz_hours(void);          // time zone last sent by the phone (hours from GMT, 0 if never)
void ble_lock(void);
void ble_unlock(void);
ble_state_t *ble_state(void);      // read/modify only between ble_lock()/ble_unlock()

// Watch -> phone
void ble_send_music(const char *cmd);      // "play", "pause", "playpause", "next", "previous", "volumeup", "volumedown"
void ble_send_call(const char *cmd);       // "accept", "reject", "ignore"
void ble_send_find_phone(bool on);
void ble_send_notif_dismiss(int32_t id);
void ble_send_status(void);                // battery
void ble_send_weather_request(void);
