// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
#include "ble.h"
#include "wifi_wx.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <time.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "cJSON.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "hw.h"
#include "version.h"
#include "activity.h"
#include "settings_store.h"

void ble_store_config_init(void);

static const char *TAG = "ble";

static ble_state_t st;
static SemaphoreHandle_t mtx;
void ble_lock(void) { if (!mtx) mtx = xSemaphoreCreateMutex(); xSemaphoreTake(mtx, portMAX_DELAY); }
void ble_unlock(void) { xSemaphoreGive(mtx); }
ble_state_t *ble_state(void) { return &st; }

static uint16_t conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint16_t tx_handle;            // 6e400003: watch -> phone (notify)
static bool     tx_subscribed;
static uint16_t mtu = 23;
static uint8_t  own_addr_type;
static float    tz_hours;             // phone time zone offset

// 6e400001-b5a3-f393-e0a9-e50e24dcca9e and friends, little-endian
static const ble_uuid128_t UUID_NUS = BLE_UUID128_INIT(0x9e,0xca,0xdc,0x24,0x0e,0xe5,0xa9,0xe0,0x93,0xf3,0xa3,0xb5,0x01,0x00,0x40,0x6e);
static const ble_uuid128_t UUID_RX  = BLE_UUID128_INIT(0x9e,0xca,0xdc,0x24,0x0e,0xe5,0xa9,0xe0,0x93,0xf3,0xa3,0xb5,0x02,0x00,0x40,0x6e);
static const ble_uuid128_t UUID_TX  = BLE_UUID128_INIT(0x9e,0xca,0xdc,0x24,0x0e,0xe5,0xa9,0xe0,0x93,0xf3,0xa3,0xb5,0x03,0x00,0x40,0x6e);

// ------------------------------------------------------------ sending
static void send_raw(const char *s)
{
    if (conn_handle == BLE_HS_CONN_HANDLE_NONE || !tx_subscribed) return;
    size_t len = strlen(s), chunk = mtu > 3 ? mtu - 3 : 20;
    for (size_t off = 0; off < len; off += chunk) {
        size_t n = len - off < chunk ? len - off : chunk;
        struct os_mbuf *om = ble_hs_mbuf_from_flat(s + off, n);
        if (!om) return;
        for (int tries = 0; tries < 10; tries++) {
            int rc = ble_gatts_notify_custom(conn_handle, tx_handle, om);
            if (rc == 0) break;
            if (rc != BLE_HS_ENOMEM) return;
            vTaskDelay(pdMS_TO_TICKS(20));
            om = ble_hs_mbuf_from_flat(s + off, n);
            if (!om) return;
        }
    }
}

static void send_json(cJSON *o)
{
    char *txt = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!txt) return;
    size_t n = strlen(txt);
    char *line = malloc(n + 3);
    if (line) {
        memcpy(line, txt, n);
        memcpy(line + n, "\r\n", 3);          // Gadgetbridge drops the byte before '\n', so CR is required
        send_raw(line);
        free(line);
    }
    cJSON_free(txt);
}

static cJSON *msg(const char *t) { cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "t", t); return o; }

void ble_send_status(void)
{
    batt_t b;
    hw_batt_read(&b);
    cJSON *o = msg("status");
    cJSON_AddNumberToObject(o, "bat", b.percent);
    cJSON_AddNumberToObject(o, "chg", b.charging ? 1 : 0);
    cJSON_AddNumberToObject(o, "volt", b.mv / 1000.0);
    send_json(o);
}

static void send_version(void)
{
    cJSON *o = msg("ver");
    cJSON_AddStringToObject(o, "fw", FW_NAME "-" FW_VERSION);
    cJSON_AddStringToObject(o, "hw", "Waveshare-S3-AMOLED-2.06");
    send_json(o);
}

void ble_send_music(const char *cmd) { cJSON *o = msg("music"); cJSON_AddStringToObject(o, "n", cmd); send_json(o); }
void ble_send_call(const char *cmd)  { cJSON *o = msg("call");  cJSON_AddStringToObject(o, "n", cmd); send_json(o); }
void ble_send_find_phone(bool on)    { cJSON *o = msg("findPhone"); cJSON_AddBoolToObject(o, "n", on); send_json(o); }
void ble_send_weather_request(void)  { if (tx_subscribed) send_json(msg("weather")); }

// ------------------------------------------------------------ weather
int wx_kind_from_text(const char *txt)
{
    char t[32];
    size_t i = 0;
    for (; txt && txt[i] && i < sizeof(t) - 1; i++) t[i] = (txt[i] >= 'A' && txt[i] <= 'Z') ? txt[i] + 32 : txt[i];
    t[i] = 0;
    if (strstr(t, "thunder") || strstr(t, "storm")) return WX_KIND_STORM;
    if (strstr(t, "snow") || strstr(t, "sleet")) return WX_KIND_SNOW;
    if (strstr(t, "rain") || strstr(t, "shower") || strstr(t, "drizzle")) return WX_KIND_RAIN;
    if (strstr(t, "fog") || strstr(t, "mist") || strstr(t, "haze")) return WX_KIND_FOG;
    if (strstr(t, "partly") || strstr(t, "few") || strstr(t, "scattered")) return WX_KIND_PARTLY;
    if (strstr(t, "clear") || strstr(t, "sun")) return WX_KIND_SUN;
    return WX_KIND_CLOUD;
}

// OpenWeatherMap condition codes (what Gadgetbridge sends)
static int owm_kind(int c, const char *txt)
{
    if (c >= 200 && c < 300) return WX_KIND_STORM;
    if (c >= 300 && c < 600) return WX_KIND_RAIN;
    if (c >= 600 && c < 700) return WX_KIND_SNOW;
    if (c >= 700 && c < 800) return WX_KIND_FOG;
    if (c == 800) return WX_KIND_SUN;
    if (c == 801 || c == 802) return WX_KIND_PARTLY;
    if (c > 802 && c < 900) return WX_KIND_CLOUD;
    return wx_kind_from_text(txt);
}

static uint32_t now_min2000(rtc_time_t *t)
{
    hw_rtc_read(t);
    int y = t->year, m = t->month, d = t->day;          // days_from_civil
    if (y < 2000 || m < 1 || m > 12) return 0;
    y -= m <= 2;
    int era = y / 400, yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (uint32_t)(era * 146097 + doe - 719468 - 10957) * 1440 + t->hour * 60 + t->min;
}

static void weather_save(void)
{
    nvs_handle_t h;
    if (nvs_open("damn", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "weather", &st.wx, sizeof(st.wx));
    nvs_commit(h);
    nvs_close(h);
}

static void weather_load(void)
{
    nvs_handle_t h;
    if (nvs_open("damn", NVS_READONLY, &h) != ESP_OK) return;
    size_t len = sizeof(st.wx);
    if (nvs_get_blob(h, "weather", &st.wx, &len) == ESP_OK && len == sizeof(st.wx)) st.weather_valid = st.wx.at != 0;
    else memset(&st.wx, 0, sizeof(st.wx));
    nvs_close(h);
}

// Mark the current weather as freshly updated and save it (caller holds the lock)
static void weather_stamp(int src)
{
    rtc_time_t t;
    st.wx.at = now_min2000(&t);
    st.wx.src = src;
    st.wx.h = t.hour;
    st.wx.m = t.min;
    st.weather_valid = true;
    st.weather_seq++;
    weather_save();
}

void ble_set_weather(const weather_t *now, int src)
{
    ble_lock();
    weather_t keep = st.wx;
    st.wx = *now;
    st.wx.fc_n = keep.fc_n;
    memcpy(st.wx.fc, keep.fc, sizeof(keep.fc));
    st.wx.fc_at = keep.fc_at;
    weather_stamp(src);
    ble_unlock();
}

void ble_set_forecast(const weather_t *fc)
{
    ble_lock();
    rtc_time_t t;
    st.wx.fc_n = fc->fc_n;
    memcpy(st.wx.fc, fc->fc, sizeof(fc->fc));
    st.wx.fc_at = now_min2000(&t);
    st.weather_seq++;
    weather_save();
    ble_unlock();
}

static int age_min(uint32_t at)
{
    rtc_time_t t;
    uint32_t now = now_min2000(&t);
    if (!at || !now) return -1;
    return now >= at ? (int)(now - at) : 0;
}
int ble_weather_age_min(void)  { ble_lock(); int a = st.weather_valid ? age_min(st.wx.at) : -1; ble_unlock(); return a; }
int ble_forecast_age_min(void) { ble_lock(); int a = st.wx.fc_n ? age_min(st.wx.fc_at) : -1; ble_unlock(); return a; }
void ble_send_notif_dismiss(int32_t id)
{
    cJSON *o = msg("notify");
    cJSON_AddStringToObject(o, "n", "DISMISS");
    cJSON_AddNumberToObject(o, "id", id);
    send_json(o);
}

// Steps since the last report, as a Gadgetbridge activity sample
static void send_activity(void)
{
    static uint32_t prev = UINT32_MAX;
    uint32_t total = activity_last();
    if (prev == UINT32_MAX) prev = total;
    uint32_t delta = total >= prev ? total - prev : total;   // total < prev: a new day started
    prev = total;
    struct timeval tv;
    gettimeofday(&tv, NULL);
    if (tv.tv_sec < 1700000000) return;                 // phone hasn't set the time yet
    cJSON *o = msg("act");
    cJSON_AddNumberToObject(o, "stp", delta);
    cJSON_AddNumberToObject(o, "hrm", 0);
    cJSON_AddNumberToObject(o, "rt", 0);
    cJSON_AddNumberToObject(o, "ts", (double)tv.tv_sec * 1000.0);
    send_json(o);
}

// ------------------------------------------------------------ receiving
// Gadgetbridge strings are JavaScript, not strict JSON: \xHH, \v, octal \NNN and atob("base64")
// can appear. Convert to strict JSON, mapping Latin-1 bytes to UTF-8 escapes.
static int b64val(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static void put_byte_json(char **o, uint8_t b)
{
    if (b == '"' || b == '\\') { *(*o)++ = '\\'; *(*o)++ = b; }
    else if (b < 0x20 || b >= 0x7F) *o += sprintf(*o, "\\u%04x", b);
    else *(*o)++ = b;
}

static char *js_to_json(const char *in)
{
    size_t n = strlen(in);
    char *out = malloc(n * 6 + 1), *o = out;
    if (!out) return NULL;
    bool in_str = false;
    for (size_t i = 0; i < n; i++) {
        char c = in[i];
        if (!in_str && strncmp(in + i, "atob(\"", 6) == 0) {      // atob("...") -> "decoded"
            i += 6;
            *o++ = '"';
            int acc = 0, bits = 0;
            for (; i < n && in[i] != '"'; i++) {
                int v = b64val(in[i]);
                if (v < 0) continue;
                acc = (acc << 6) | v; bits += 6;
                if (bits >= 8) { bits -= 8; put_byte_json(&o, (acc >> bits) & 0xFF); }
            }
            *o++ = '"';
            if (i + 1 < n && in[i + 1] == ')') i++;
            continue;
        }
        if (c == '"') { in_str = !in_str; *o++ = c; continue; }
        if (in_str && c == '\\' && i + 1 < n) {
            char e = in[++i];
            if (e == 'x' && i + 2 < n) {
                char hx[3] = { in[i + 1], in[i + 2], 0 };
                i += 2;
                put_byte_json(&o, (uint8_t)strtol(hx, NULL, 16));
            } else if (e >= '0' && e <= '7') {
                int v = e - '0';
                for (int k = 0; k < 2 && i + 1 < n && in[i + 1] >= '0' && in[i + 1] <= '7'; k++) v = v * 8 + (in[++i] - '0');
                put_byte_json(&o, (uint8_t)v);
            } else if (e == 'v') { o += sprintf(o, "\\u000b"); }
            else if (e == '\'') { *o++ = '\''; }
            else { *o++ = '\\'; *o++ = e; }
            continue;
        }
        if (in_str && (uint8_t)c >= 0x80) { put_byte_json(&o, (uint8_t)c); continue; }   // raw Latin-1 byte
        *o++ = c;
    }
    *o = 0;
    return out;
}

// Copy a UTF-8 string into the watch's ASCII fonts, replacing what they can't draw.
static void copy_ascii(char *dst, size_t cap, const char *src)
{
    size_t j = 0;
    if (!src) src = "";
    for (const unsigned char *p = (const unsigned char *)src; *p && j + 1 < cap; p++) {
        if (*p >= 0x20 && *p < 0x7F) dst[j++] = *p;
        else if (*p == '\n') dst[j++] = ' ';
        else if (*p >= 0xC0) {                 // start of a multi-byte char
            unsigned cp = 0;
            int extra = *p >= 0xF0 ? 3 : *p >= 0xE0 ? 2 : 1;
            cp = *p & (0x3F >> extra);
            for (int k = 0; k < extra && p[1]; k++) cp = (cp << 6) | (*++p & 0x3F);
            const char *rep = NULL;
            if (cp >= 0xC0 && cp <= 0xC5) rep = "A"; else if (cp >= 0xE0 && cp <= 0xE5) rep = "a";
            else if (cp >= 0xC8 && cp <= 0xCB) rep = "E"; else if (cp >= 0xE8 && cp <= 0xEB) rep = "e";
            else if (cp >= 0xCC && cp <= 0xCF) rep = "I"; else if (cp >= 0xEC && cp <= 0xEF) rep = "i";
            else if (cp >= 0xD2 && cp <= 0xD6) rep = "O"; else if (cp >= 0xF2 && cp <= 0xF6) rep = "o";
            else if (cp >= 0xD9 && cp <= 0xDC) rep = "U"; else if (cp >= 0xF9 && cp <= 0xFC) rep = "u";
            else if (cp == 0xD1) rep = "N"; else if (cp == 0xF1) rep = "n";
            else if (cp == 0xDF) rep = "ss"; else if (cp == 0x2018 || cp == 0x2019) rep = "'";
            else if (cp == 0x201C || cp == 0x201D) rep = "\""; else if (cp == 0x2013 || cp == 0x2014) rep = "-";
            else if (cp == 0x2026) rep = "...";
            else if (cp >= 0x1F000) rep = "*";      // emoji
            if (rep) for (; *rep && j + 1 < cap; rep++) dst[j++] = *rep;
        }
    }
    dst[j] = 0;
}

static const char *jstr(cJSON *o, const char *k)
{
    cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

static double jnum(cJSON *o, const char *k, double def)
{
    cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsNumber(v) ? v->valuedouble : def;
}

static void handle_gb(cJSON *o)
{
    const char *t = jstr(o, "t");
    if (!t) return;
    ESP_LOGI(TAG, "GB %s", t);
    if (!strcmp(t, "weather")) {            // log the whole message (fields vary by Gadgetbridge version)
        char *raw = cJSON_PrintUnformatted(o);
        if (raw) { printf("#GBWX %s\n", raw); cJSON_free(raw); }
    }
    ble_lock();
    if (!strcmp(t, "notify")) {
        if (st.notif_count == NOTIF_MAX) st.notif_count--;
        memmove(&st.notif[1], &st.notif[0], sizeof(notif_t) * st.notif_count);
        notif_t *n = &st.notif[0];
        memset(n, 0, sizeof(*n));
        n->id = (int32_t)jnum(o, "id", 0);
        copy_ascii(n->src, sizeof(n->src), jstr(o, "src"));
        const char *title = jstr(o, "title");
        if (!title || !*title) title = jstr(o, "sender");
        copy_ascii(n->title, sizeof(n->title), title);
        const char *body = jstr(o, "body");
        if (!body || !*body) body = jstr(o, "subject");
        copy_ascii(n->body, sizeof(n->body), body);
        rtc_time_t now;
        hw_rtc_read(&now);
        n->hour = now.hour; n->min = now.min;
        st.notif_count++;
        st.notif_seq++;
    } else if (!strcmp(t, "notify-")) {
        int32_t id = (int32_t)jnum(o, "id", 0);
        for (int i = 0; i < st.notif_count; i++) if (st.notif[i].id == id) {
            memmove(&st.notif[i], &st.notif[i + 1], sizeof(notif_t) * (st.notif_count - i - 1));
            st.notif_count--;
            break;
        }
    } else if (!strcmp(t, "call")) {
        const char *cmd = jstr(o, "cmd");
        st.call_active = cmd && (!strcmp(cmd, "incoming") || !strcmp(cmd, "outgoing") || !strcmp(cmd, "start"));
        copy_ascii(st.call_name, sizeof(st.call_name), jstr(o, "name"));
        copy_ascii(st.call_number, sizeof(st.call_number), jstr(o, "number"));
        st.call_seq++;
    } else if (!strcmp(t, "musicinfo")) {
        copy_ascii(st.music_artist, sizeof(st.music_artist), jstr(o, "artist"));
        copy_ascii(st.music_track, sizeof(st.music_track), jstr(o, "track"));
        st.music_seq++;
    } else if (!strcmp(t, "musicstate")) {
        const char *s = jstr(o, "state");
        st.music_playing = s && !strcmp(s, "play");
        st.music_seq++;
    } else if (!strcmp(t, "weather")) {
        // {"temp":278,"hi":278,"lo":276,"hum":89,"rain":6,"code":804,"txt":"Overcast","wind":19.08,"wdir":129,"loc":"London"}
        // Temperatures are whole Kelvin (rounded by Gadgetbridge, so +-0.5 C).
        double k = jnum(o, "temp", -1000);
        int wifi_age = g_settings.wifi_wx && wifiwx_configured() && st.wx.fc_n ? age_min(st.wx.fc_at) : -1;
        // The watch's own WiFi weather is more exact: use the phone's only when that is missing or old
        if (k > -500 && (wifi_age < 0 || wifi_age > 90)) {
            #define KC(x) ((int)lround((x) > 150 ? (x) - 273.15 : (x)))
            weather_t *w = &st.wx;
            w->temp = KC(k);
            w->hi = KC(jnum(o, "hi", k));
            w->lo = KC(jnum(o, "lo", k));
            w->hum = (uint8_t)jnum(o, "hum", 0);
            w->rain = (uint8_t)jnum(o, "rain", 0);
            w->wind = (uint16_t)lround(jnum(o, "wind", 0));
            w->wdir = (uint16_t)jnum(o, "wdir", 0);
            copy_ascii(w->txt, sizeof(w->txt), jstr(o, "txt"));
            copy_ascii(w->loc, sizeof(w->loc), jstr(o, "loc"));
            w->kind = owm_kind((int)jnum(o, "code", 0), w->txt);
            weather_stamp(WX_SRC_PHONE);
        }
    } else if (!strcmp(t, "alarm")) {
        cJSON *d = cJSON_GetObjectItemCaseSensitive(o, "d");
        st.alarm_count = 0;
        cJSON *a;
        cJSON_ArrayForEach(a, d) {
            if (st.alarm_count >= PHONE_ALARMS_MAX) break;
            phone_alarm_t *pa = &st.alarms[st.alarm_count++];
            pa->hour = (uint8_t)jnum(a, "h", 0);
            pa->min  = (uint8_t)jnum(a, "m", 0);
            pa->rep  = (uint8_t)jnum(a, "rep", 0);
            cJSON *on = cJSON_GetObjectItemCaseSensitive(a, "on");
            pa->on = on ? cJSON_IsTrue(on) : 1;
        }
        st.alarms_seq++;
        nvs_handle_t h;
        if (nvs_open("damn", NVS_READWRITE, &h) == ESP_OK) {        // keep phone alarms across restarts
            nvs_set_blob(h, "ph_alarms", st.alarms, sizeof(phone_alarm_t) * st.alarm_count);
            nvs_commit(h);
            nvs_close(h);
        }
    } else if (!strcmp(t, "find")) {
        cJSON *n = cJSON_GetObjectItemCaseSensitive(o, "n");
        st.find_on = cJSON_IsTrue(n);
        st.find_seq++;
    }
    ble_unlock();
}

// "setTime(1700000000);E.setTimeZone(1.0);..." -> set the RTC to local time
static void handle_set_time(const char *line)
{
    long long ts = atoll(line + 8);
    const char *z = strstr(line, "E.setTimeZone(");
    tz_hours = z ? strtof(z + 14, NULL) : 0;
    struct timeval tv = { .tv_sec = (time_t)ts };
    settimeofday(&tv, NULL);
    time_t local = (time_t)(ts + (long long)(tz_hours * 3600.0f));
    struct tm tm;
    gmtime_r(&local, &tm);
    rtc_time_t r = { .year = tm.tm_year + 1900, .month = tm.tm_mon + 1, .day = tm.tm_mday, .wday = tm.tm_wday,
                     .hour = tm.tm_hour, .min = tm.tm_min, .sec = tm.tm_sec, .valid = true };
    hw_rtc_write(&r);
    nvs_handle_t h;
    if (nvs_open("damn", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "tz_min", (int32_t)(tz_hours * 60));
        nvs_commit(h);
        nvs_close(h);
    }
    ble_lock(); st.time_seq++; ble_unlock();
    ESP_LOGI(TAG, "time set from phone: %04d-%02d-%02d %02d:%02d (tz %+.1f h)", r.year, r.month, r.day, r.hour, r.min, tz_hours);
}

static void handle_line(char *line)
{
    while (*line == 0x10 || *line == ' ' || *line == '\r') line++;
    size_t n = strlen(line);
    while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
    if (!strncmp(line, "setTime(", 8)) { handle_set_time(line); return; }
    if (!strncmp(line, "GB(", 3)) {
        char *end = strrchr(line, ')');
        if (!end) return;
        *end = 0;
        char *json = js_to_json(line + 3);
        if (!json) return;
        cJSON *o = cJSON_Parse(json);
        if (o) { handle_gb(o); cJSON_Delete(o); }
        else ESP_LOGW(TAG, "bad GB json: %.80s", json);
        free(json);
        return;
    }
    ESP_LOGD(TAG, "ignored: %.60s", line);
}

static char   rx_line[2048];
static size_t rx_len;

static void rx_bytes(const uint8_t *d, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (d[i] == '\n') { rx_line[rx_len] = 0; handle_line(rx_line); rx_len = 0; }
        else if (rx_len + 1 < sizeof(rx_line)) rx_line[rx_len++] = d[i];
    }
}

// ------------------------------------------------------------ GATT
static int nus_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint8_t buf[256];
        uint16_t len = 0;
        if (ble_hs_mbuf_to_flat(ctxt->om, buf, sizeof(buf), &len) == 0) rx_bytes(buf, len);
        return 0;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_svc_def gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &UUID_NUS.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            { .uuid = &UUID_RX.u, .access_cb = nus_access, .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP },
            { .uuid = &UUID_TX.u, .access_cb = nus_access, .flags = BLE_GATT_CHR_F_NOTIFY, .val_handle = &tx_handle },
            { 0 },
        },
    },
    { 0 },
};

// ------------------------------------------------------------ GAP
static void advertise(void);

static int gap_event(struct ble_gap_event *ev, void *arg)
{
    switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (ev->connect.status == 0) {
            conn_handle = ev->connect.conn_handle;
            ESP_LOGI(TAG, "connected");
            ble_lock(); st.connected = true; ble_unlock();
        } else {
            advertise();
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "disconnected (reason %d)", ev->disconnect.reason);
        conn_handle = BLE_HS_CONN_HANDLE_NONE;
        tx_subscribed = false;
        mtu = 23;
        rx_len = 0;
        ble_lock(); st.connected = false; ble_unlock();
        advertise();
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        break;
    case BLE_GAP_EVENT_CONN_UPDATE: {
        struct ble_gap_conn_desc d;
        if (ble_gap_conn_find(ev->conn_update.conn_handle, &d) == 0)
            ESP_LOGI(TAG, "conn params: interval %d ms, latency %d", d.conn_itvl * 5 / 4, d.conn_latency);
        break;
    }
    case BLE_GAP_EVENT_MTU:
        mtu = ev->mtu.value;
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (ev->subscribe.attr_handle == tx_handle) {
            tx_subscribed = ev->subscribe.cur_notify;
            if (tx_subscribed) {
                send_version();
                ble_send_status();
                // Ask the phone for a relaxed connection: radio wakes every ~150-200 ms and may
                // skip 2 events when idle. Much cheaper than Android's default ~30-50 ms.
                struct ble_gap_upd_params up = { .itvl_min = 120, .itvl_max = 160, .latency = 2,
                                                 .supervision_timeout = 600, .min_ce_len = 0, .max_ce_len = 0 };
                int rc = ble_gap_update_params(conn_handle, &up);
                if (rc) ESP_LOGW(TAG, "conn param update request failed %d", rc);
            }
        }
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find(ev->repeat_pairing.conn_handle, &desc) == 0) ble_store_util_delete_peer(&desc.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    default:
        break;
    }
    return 0;
}

static volatile bool bt_enabled = true, bt_synced;

static void advertise(void)
{
    if (!bt_enabled) return;
    struct ble_hs_adv_fields adv = {0}, rsp = {0};
    adv.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    adv.uuids128 = (ble_uuid128_t *)&UUID_NUS;
    adv.num_uuids128 = 1;
    adv.uuids128_is_complete = 1;
    ble_gap_adv_set_fields(&adv);
    rsp.name = (const uint8_t *)BLE_DEVICE_NAME;
    rsp.name_len = strlen(BLE_DEVICE_NAME);
    rsp.name_is_complete = 1;
    ble_gap_adv_rsp_set_fields(&rsp);
    struct ble_gap_adv_params p = {0};
    p.conn_mode = BLE_GAP_CONN_MODE_UND;
    p.disc_mode = BLE_GAP_DISC_MODE_GEN;
    p.itvl_min = BLE_GAP_ADV_ITVL_MS(300);       // slow advertising saves power
    p.itvl_max = BLE_GAP_ADV_ITVL_MS(500);
    int rc = ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER, &p, gap_event, NULL);
    if (rc && rc != BLE_HS_EALREADY) ESP_LOGE(TAG, "adv start failed %d", rc);
}

static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &own_addr_type);
    bt_synced = true;
    advertise();
    if (bt_enabled) ESP_LOGI(TAG, "advertising as \"%s\"", BLE_DEVICE_NAME);
    else ESP_LOGI(TAG, "Bluetooth switched off in settings");
}

void ble_phone_alarm_toggle(int i)
{
    phone_alarm_t copy[PHONE_ALARMS_MAX];
    ble_lock();
    int n = st.alarm_count;
    if (i >= 0 && i < n) st.alarms[i].on = !st.alarms[i].on;
    memcpy(copy, st.alarms, sizeof(copy));
    ble_unlock();
    nvs_handle_t h;
    if (n > 0 && nvs_open("damn", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, "ph_alarms", copy, sizeof(phone_alarm_t) * n);
        nvs_commit(h);
        nvs_close(h);
    }
}
float ble_tz_hours(void) { return tz_hours; }
bool ble_is_enabled(void) { return bt_enabled; }

void ble_set_enabled(bool on)
{
    bt_enabled = on;
    if (!bt_synced) return;
    if (on) {
        advertise();
    } else {
        ble_gap_adv_stop();
        if (conn_handle != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(conn_handle, BLE_ERR_REM_USER_CONN_TERM);
    }
    ESP_LOGI(TAG, "Bluetooth %s", on ? "on" : "off");
}

static void on_reset(int reason) { ESP_LOGW(TAG, "host reset %d", reason); }

static void host_task(void *arg)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

// Periodic reports to the phone: battery every 10 min, steps every 10 min
static void report_task(void *arg)
{
    int n = 0;
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(60 * 1000));
        if (!tx_subscribed) continue;
        if (++n % 10 == 0) { ble_send_status(); send_activity(); }
    }
}

void ble_start(void)
{
    if (!mtx) mtx = xSemaphoreCreateMutex();
    bt_enabled = g_settings.bluetooth;
    weather_load();
    nvs_handle_t h;
    int32_t tz = 0;
    if (nvs_open("damn", NVS_READONLY, &h) == ESP_OK) { nvs_get_i32(h, "tz_min", &tz); nvs_close(h); }
    tz_hours = tz / 60.0f;
    if (nvs_open("damn", NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(st.alarms);
        if (nvs_get_blob(h, "ph_alarms", st.alarms, &len) == ESP_OK) st.alarm_count = len / sizeof(phone_alarm_t);
        nvs_close(h);
    }

    if (nimble_port_init() != ESP_OK) { ESP_LOGE(TAG, "nimble init failed"); return; }
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_NO_IO;          // "just works" bonding
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_gatts_count_cfg(gatt_svcs);
    ble_gatts_add_svcs(gatt_svcs);
    ble_svc_gap_device_name_set(BLE_DEVICE_NAME);
    ble_store_config_init();
    nimble_port_freertos_init(host_task);
    xTaskCreate(report_task, "ble_rep", 4096, NULL, 2, NULL);
}
