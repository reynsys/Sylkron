// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
// Sylkron - WiFi weather (see wifi_wx.h).
#include "wifi_wx.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <math.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_timer.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "nvs.h"
#include "esp_heap_caps.h"
#include "cJSON.h"
#include "ble.h"
#include "hw.h"
#include "settings_store.h"

static const char *TAG = "wifiwx";

// ------------------------------------------------------------ saved config (NVS "wifiwx")
typedef struct {
    char ssid[33], pass[65], town[48];
    char place[32];          // resolved place name, e.g. "London GB"
    float lat, lon;
    bool have_pos;
} cfg_t;
static cfg_t cfg;                 // changed only by the WiFi task; the UI hands changes over in `pend`
static portMUX_TYPE cfg_mux = portMUX_INITIALIZER_UNLOCKED;
static struct { bool net, town, forget; char ssid[33], pass[65]; wifiwx_town_t pos; } pend;

static void cfg_load(void)
{
    nvs_handle_t h;
    memset(&cfg, 0, sizeof(cfg));
    if (nvs_open("wifiwx", NVS_READONLY, &h) != ESP_OK) return;
    size_t len = sizeof(cfg);
    if (nvs_get_blob(h, "cfg", &cfg, &len) != ESP_OK || len != sizeof(cfg)) memset(&cfg, 0, sizeof(cfg));
    nvs_close(h);
}

static void cfg_save(void)
{
    nvs_handle_t h;
    if (nvs_open("wifiwx", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "cfg", &cfg, sizeof(cfg));
    nvs_commit(h);
    nvs_close(h);
}

static volatile bool busy, scanning, was_used;
static volatile int last_try;          // 0 = none yet, 1 = worked, -1 = failed
bool wifiwx_busy(void) { return busy; }
wifiwx_state_t wifiwx_state(void)
{
    if (busy) return WIFIWX_ACTIVE;
    if (!g_settings.wifi_wx || !wifiwx_configured()) return WIFIWX_OFF;
    return last_try > 0 ? WIFIWX_OK : last_try < 0 ? WIFIWX_FAILED : WIFIWX_IDLE;
}
bool wifiwx_was_used(void) { bool u = was_used; was_used = false; return u; }

void wifiwx_get_network(char *o, size_t n)
{
    portENTER_CRITICAL(&cfg_mux);
    strlcpy(o, pend.forget ? "" : pend.net ? pend.ssid : cfg.ssid, n);
    portEXIT_CRITICAL(&cfg_mux);
}

void wifiwx_get_town(char *o, size_t n)
{
    portENTER_CRITICAL(&cfg_mux);
    strlcpy(o, pend.town ? pend.pos.name : cfg.town, n);
    portEXIT_CRITICAL(&cfg_mux);
    if (o[0]) return;
    ble_lock();                    // nothing typed yet: propose the place the phone's weather uses
    ble_state_t *s = ble_state();
    if (s->weather_valid && s->wx.loc[0] && strcasecmp(s->wx.loc, "Current location")) strlcpy(o, s->wx.loc, n);
    ble_unlock();
}

bool wifiwx_configured(void)
{
    portENTER_CRITICAL(&cfg_mux);
    bool ok = !pend.forget && (cfg.ssid[0] || pend.net) && (cfg.town[0] || pend.town);
    portEXIT_CRITICAL(&cfg_mux);
    return ok;
}

int wifiwx_fresh_min(void) { return ble_forecast_age_min(); }     // only WiFi brings a forecast

// ------------------------------------------------------------ status line for the UI
static char status[48] = "";
static portMUX_TYPE st_mux = portMUX_INITIALIZER_UNLOCKED;
static void set_status(const char *s)
{
    portENTER_CRITICAL(&st_mux);
    strlcpy(status, s, sizeof(status));
    portEXIT_CRITICAL(&st_mux);
    ESP_LOGI(TAG, "%s", s);
}

void wifiwx_status(char *buf, size_t n)
{
    if (!g_settings.wifi_wx) { strlcpy(buf, "WIFI WEATHER: OFF", n); return; }
    if (!wifiwx_configured()) { strlcpy(buf, "WIFI WEATHER: NOT SET UP", n); return; }
    portENTER_CRITICAL(&st_mux);
    strlcpy(buf, status[0] ? status : "WIFI WEATHER: READY", n);
    portEXIT_CRITICAL(&st_mux);
}

// ------------------------------------------------------------ WiFi on/off
static EventGroupHandle_t ev;
#define EV_GOT_IP  BIT0
#define EV_FAILED  BIT1
static bool wifi_inited;
static int fail_reason;

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *d = data;
        fail_reason = d->reason;
        xEventGroupSetBits(ev, EV_FAILED);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(ev, EV_GOT_IP);
    }
}

static bool wifi_up(wifi_mode_t mode)
{
    static bool netif_done;
    if (!netif_done) {
        esp_netif_init();
        esp_err_t e = esp_event_loop_create_default();
        if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return false;
        esp_netif_create_default_wifi_sta();
        esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL);
        esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL);
        netif_done = true;
    }
    if (!wifi_inited) {
        wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
        if (esp_wifi_init(&ic) != ESP_OK) return false;
        esp_wifi_set_storage(WIFI_STORAGE_RAM);
        wifi_inited = true;
    }
    was_used = true;
    return esp_wifi_set_mode(mode) == ESP_OK;
}

static void wifi_down(void)
{
    if (!wifi_inited) return;
    esp_wifi_disconnect();
    esp_wifi_stop();
    esp_wifi_deinit();             // frees the WiFi driver's memory; the radio is fully off
    wifi_inited = false;
}

static bool sta_connect(void)
{
    if (!wifi_up(WIFI_MODE_STA)) { set_status("WIFI: START FAILED"); return false; }
    wifi_config_t wc = {0};
    strlcpy((char *)wc.sta.ssid, cfg.ssid, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, cfg.pass, sizeof(wc.sta.password));
    wc.sta.threshold.authmode = cfg.pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    esp_wifi_set_config(WIFI_IF_STA, &wc);
    xEventGroupClearBits(ev, EV_GOT_IP | EV_FAILED);
    esp_wifi_start();
    for (int attempt = 0; attempt < 3; attempt++) {
        xEventGroupClearBits(ev, EV_GOT_IP | EV_FAILED);
        esp_wifi_connect();
        EventBits_t b = xEventGroupWaitBits(ev, EV_GOT_IP | EV_FAILED, pdTRUE, pdFALSE, pdMS_TO_TICKS(15000));
        if (b & EV_GOT_IP) return true;
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    if (fail_reason == WIFI_REASON_NO_AP_FOUND) set_status("WIFI: NETWORK NOT FOUND");
    else if (fail_reason == WIFI_REASON_AUTH_FAIL || fail_reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
             fail_reason == WIFI_REASON_HANDSHAKE_TIMEOUT) set_status("WIFI: WRONG PASSWORD?");
    else set_status("WIFI: CAN'T CONNECT");
    return false;
}

// ------------------------------------------------------------ HTTPS GET into a buffer
static int http_get(const char *url, char *out, int max)
{
    esp_http_client_config_t hc = { .url = url, .crt_bundle_attach = esp_crt_bundle_attach, .timeout_ms = 10000 };
    esp_http_client_handle_t c = esp_http_client_init(&hc);
    if (!c) return -1;
    int total = -1;
    if (esp_http_client_open(c, 0) == ESP_OK) {
        esp_http_client_fetch_headers(c);
        if (esp_http_client_get_status_code(c) == 200) {
            total = 0;
            int r;
            while (total < max - 1 && (r = esp_http_client_read(c, out + total, max - 1 - total)) > 0) total += r;
            out[total] = 0;
        }
    }
    esp_http_client_cleanup(c);
    return total;
}

static void url_encode(char *dst, size_t n, const char *src)
{
    size_t o = 0;
    for (; *src && o + 4 < n; src++) {
        unsigned char ch = *src;
        if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.') dst[o++] = ch;
        else o += snprintf(dst + o, n - o, "%%%02X", ch);
    }
    dst[o] = 0;
}

// WMO weather code -> short text (also drives the face icon: "rain" / "clear" / other = cloud)
static const char *wmo_text(int c)
{
    if (c == 0) return "Clear";
    if (c <= 2) return "Partly cloudy";
    if (c == 3) return "Cloudy";
    if (c == 45 || c == 48) return "Fog";
    if (c >= 51 && c <= 57) return "Drizzle";
    if (c >= 61 && c <= 67) return "Rain";
    if (c >= 71 && c <= 77) return "Snow";
    if (c >= 80 && c <= 82) return "Rain showers";
    if (c >= 85 && c <= 86) return "Snow showers";
    if (c >= 95) return "Thunderstorm";
    return "Cloudy";
}

static int wmo_kind(int c)
{
    if (c == 0) return WX_KIND_SUN;
    if (c <= 2) return WX_KIND_PARTLY;
    if (c == 3) return WX_KIND_CLOUD;
    if (c == 45 || c == 48) return WX_KIND_FOG;
    if ((c >= 51 && c <= 67) || (c >= 80 && c <= 82)) return WX_KIND_RAIN;
    if ((c >= 71 && c <= 77) || c == 85 || c == 86) return WX_KIND_SNOW;
    if (c >= 95) return WX_KIND_STORM;
    return WX_KIND_CLOUD;
}

static bool fetch_weather(void)
{
    static char buf[3072];
    char url[512];
    if (!cfg.have_pos) { set_status("WIFI: CHOOSE YOUR TOWN"); return false; }
    snprintf(url, sizeof(url), "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m,wind_direction_10m"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"
             "&forecast_days=%d&timezone=auto", cfg.lat, cfg.lon, WX_FC_DAYS + 1);
    if (http_get(url, buf, sizeof(buf)) <= 0) { set_status("WIFI: WEATHER SERVICE FAILED"); return false; }
    cJSON *j = cJSON_Parse(buf);
    cJSON *cur = j ? cJSON_GetObjectItem(j, "current") : NULL, *day = j ? cJSON_GetObjectItem(j, "daily") : NULL;
    cJSON *t = cur ? cJSON_GetObjectItem(cur, "temperature_2m") : NULL, *wc = cur ? cJSON_GetObjectItem(cur, "weather_code") : NULL;
    if (!cJSON_IsNumber(t) || !cJSON_IsNumber(wc) || !day) { cJSON_Delete(j); set_status("WIFI: BAD WEATHER DATA"); return false; }
    cJSON *dc = cJSON_GetObjectItem(day, "weather_code"), *dmax = cJSON_GetObjectItem(day, "temperature_2m_max");
    cJSON *dmin = cJSON_GetObjectItem(day, "temperature_2m_min"), *drain = cJSON_GetObjectItem(day, "precipitation_probability_max");
    cJSON *dtime = cJSON_GetObjectItem(day, "time");
    #define NUM(a, i) (cJSON_GetArrayItem(a, i) ? cJSON_GetArrayItem(a, i)->valuedouble : 0)
    weather_t w = {0};
    w.temp = (int8_t)lround(t->valuedouble);
    w.hi = (int8_t)lround(NUM(dmax, 0));
    w.lo = (int8_t)lround(NUM(dmin, 0));
    w.rain = (uint8_t)NUM(drain, 0);
    cJSON *hum = cJSON_GetObjectItem(cur, "relative_humidity_2m"), *ws = cJSON_GetObjectItem(cur, "wind_speed_10m"), *wd = cJSON_GetObjectItem(cur, "wind_direction_10m");
    w.hum = cJSON_IsNumber(hum) ? (uint8_t)hum->valuedouble : 0;
    w.wind = cJSON_IsNumber(ws) ? (uint16_t)lround(ws->valuedouble) : 0;
    w.wdir = cJSON_IsNumber(wd) ? (uint16_t)wd->valuedouble : 0;
    strlcpy(w.txt, wmo_text(wc->valueint), sizeof(w.txt));
    strlcpy(w.loc, cfg.place, sizeof(w.loc));
    w.kind = wmo_kind(wc->valueint);
    // Forecast: tomorrow onwards
    w.fc_n = 0;
    for (int i = 1; i <= WX_FC_DAYS && cJSON_GetArrayItem(dmax, i); i++) {
        cJSON *ds = cJSON_GetArrayItem(dtime, i);
        int yy = 0, mm = 0, dd = 0;
        if (cJSON_IsString(ds)) sscanf(ds->valuestring, "%d-%d-%d", &yy, &mm, &dd);
        struct tm tmv = { .tm_year = yy - 1900, .tm_mon = mm - 1, .tm_mday = dd, .tm_hour = 12 };
        mktime(&tmv);
        w.fc[w.fc_n].wday = tmv.tm_wday;
        w.fc[w.fc_n].hi = (int8_t)lround(NUM(dmax, i));
        w.fc[w.fc_n].lo = (int8_t)lround(NUM(dmin, i));
        w.fc[w.fc_n].kind = wmo_kind((int)NUM(dc, i));
        w.fc_n++;
    }
    ble_set_weather(&w, WX_SRC_WIFI);
    ble_set_forecast(&w);
    cJSON_Delete(j);
    rtc_time_t now;
    hw_rtc_read(&now);
    char s[48];
    snprintf(s, sizeof(s), "WIFI WEATHER OK %02d:%02d", now.hour, now.min);
    set_status(s);
    return true;
}

// ------------------------------------------------------------ network scan
static wifiwx_ap_t found[WIFIWX_SCAN_MAX];
static int nfound;
static volatile bool scan_req;

static void do_scan(void)
{
    static wifi_ap_record_t recs[24];
    uint16_t n = 24;
    wifi_scan_config_t sc = {0};
    bool ok = wifi_up(WIFI_MODE_STA) && esp_wifi_start() == ESP_OK && esp_wifi_scan_start(&sc, true) == ESP_OK &&
              esp_wifi_scan_get_ap_records(&n, recs) == ESP_OK;       // sorted, strongest first
    wifi_down();
    static wifiwx_ap_t list[WIFIWX_SCAN_MAX];
    int k = 0;
    for (int i = 0; ok && i < n && k < WIFIWX_SCAN_MAX; i++) {
        const char *name = (const char *)recs[i].ssid;
        bool dup = !name[0];
        for (int j = 0; j < k; j++) if (!strcmp(list[j].ssid, name)) dup = true;
        if (dup) continue;
        strlcpy(list[k].ssid, name, sizeof(list[k].ssid));
        list[k].rssi = recs[i].rssi;
        list[k].open = recs[i].authmode == WIFI_AUTH_OPEN;
        k++;
    }
    portENTER_CRITICAL(&cfg_mux);
    memcpy(found, list, sizeof(found));
    nfound = k;
    portEXIT_CRITICAL(&cfg_mux);
    ESP_LOGI(TAG, "scan %s: %d networks", ok ? "ok" : "failed", k);
}

int wifiwx_scan_get(wifiwx_ap_t *out, int max)
{
    portENTER_CRITICAL(&cfg_mux);
    int n = nfound < max ? nfound : max;
    memcpy(out, found, n * sizeof(*out));
    portEXIT_CRITICAL(&cfg_mux);
    return n;
}

// ------------------------------------------------------------ requests from the UI
static TaskHandle_t task;
static volatile bool fetch_now;
static void poke(void) { if (task) xTaskNotifyGive(task); }

bool wifiwx_scanning(void) { return scanning; }
void wifiwx_scan_start(void) { scanning = true; scan_req = true; poke(); }
void wifiwx_request(void) { fetch_now = true; poke(); }

void wifiwx_set_network(const char *ssid, const char *pass)
{
    portENTER_CRITICAL(&cfg_mux);
    strlcpy(pend.ssid, ssid, sizeof(pend.ssid));
    strlcpy(pend.pass, pass, sizeof(pend.pass));
    pend.net = true;
    pend.forget = false;
    portEXIT_CRITICAL(&cfg_mux);
    wifiwx_request();
}

void wifiwx_set_town(const wifiwx_town_t *t)
{
    portENTER_CRITICAL(&cfg_mux);
    pend.pos = *t;
    pend.town = true;
    portEXIT_CRITICAL(&cfg_mux);
    wifiwx_request();
}

void wifiwx_forget(void)
{
    portENTER_CRITICAL(&cfg_mux);
    pend.forget = true;
    pend.net = false;
    portEXIT_CRITICAL(&cfg_mux);
    poke();
}

static void take_changes(void)
{
    portENTER_CRITICAL(&cfg_mux);
    bool changed = pend.forget || pend.net || pend.town;
    if (pend.forget) { memset(cfg.ssid, 0, sizeof(cfg.ssid)); memset(cfg.pass, 0, sizeof(cfg.pass)); }
    if (pend.net) { strlcpy(cfg.ssid, pend.ssid, sizeof(cfg.ssid)); strlcpy(cfg.pass, pend.pass, sizeof(cfg.pass)); }
    if (pend.town) {
        strlcpy(cfg.town, pend.pos.name, sizeof(cfg.town));
        cfg.lat = pend.pos.lat;
        cfg.lon = pend.pos.lon;
        strlcpy(cfg.place, pend.pos.name, sizeof(cfg.place));
        cfg.have_pos = true;
    }
    memset(&pend, 0, sizeof(pend));
    portEXIT_CRITICAL(&cfg_mux);
    if (changed) { cfg_save(); set_status(""); last_try = 0; }
}

// ------------------------------------------------------------ town search
static wifiwx_town_t towns[WIFIWX_TOWN_MAX];
static int ntowns;
static char town_typed[65];
static volatile bool town_req, town_busy;

static bool has_word(const char *hay, const char *word)      // case-insensitive "contains"
{
    size_t n = strlen(word);
    for (; *hay; hay++) if (!strncasecmp(hay, word, n)) return true;
    return n == 0;
}

static void copy_txt(char *o, size_t n, cJSON *v)            // the watch fonts only have plain ASCII
{
    size_t k = 0;
    for (const char *c = cJSON_IsString(v) ? v->valuestring : ""; *c && k + 1 < n; c++) {
        if (((unsigned char)*c & 0xC0) == 0x80) continue;
        o[k++] = (unsigned char)*c < 0x80 ? *c : '?';
    }
    o[k] = 0;
}

static int do_town_search(void)
{
    static wifiwx_town_t list[20];
    const int BUF = 24 * 1024;
    char name[65], q[200], url[330], *area = "";
    portENTER_CRITICAL(&cfg_mux);
    strlcpy(name, town_typed, sizeof(name));
    portEXIT_CRITICAL(&cfg_mux);
    char *comma = strchr(name, ',');
    if (comma) { *comma = 0; for (area = comma + 1; *area == ' '; area++); }
    for (int i = strlen(name); i > 0 && name[i - 1] == ' '; i--) name[i - 1] = 0;
    char *buf = heap_caps_malloc(BUF, MALLOC_CAP_SPIRAM);
    if (!buf) return -1;
    int n = -1;
    if (sta_connect()) {
        while (1) {
            url_encode(q, sizeof(q), name);
            snprintf(url, sizeof(url), "https://geocoding-api.open-meteo.com/v1/search?name=%s&count=20&format=json", q);
            if (http_get(url, buf, BUF) <= 0) break;
            n = 0;
            cJSON *j = cJSON_Parse(buf), *e;
            cJSON_ArrayForEach(e, cJSON_GetObjectItem(j, "results")) {
                cJSON *la = cJSON_GetObjectItem(e, "latitude"), *lo = cJSON_GetObjectItem(e, "longitude"), *a2 = cJSON_GetObjectItem(e, "admin2");
                if (n >= 20 || !cJSON_IsNumber(la) || !cJSON_IsNumber(lo)) continue;
                wifiwx_town_t *t = &list[n++];
                copy_txt(t->name, sizeof(t->name), cJSON_GetObjectItem(e, "name"));
                copy_txt(t->area, sizeof(t->area), cJSON_IsString(a2) ? a2 : cJSON_GetObjectItem(e, "admin1"));
                copy_txt(t->country, sizeof(t->country), cJSON_GetObjectItem(e, "country_code"));
                t->lat = la->valuedouble;
                t->lon = lo->valuedouble;
            }
            cJSON_Delete(j);
            char *sp = strrchr(name, ' ');          // "Newport Shropshire": the service knows only "Newport"
            if (n > 0 || !sp) break;
            if (!*area) area = sp + 1;
            *sp = 0;
        }
    }
    wifi_down();
    free(buf);
    // Places in the typed area first, then this watch's clock-side of the world (GMT: Britain and Ireland), then the rest
    static wifiwx_town_t out[WIFIWX_TOWN_MAX];
    int k = 0;
    for (int pass = 0; pass < 3; pass++)
        for (int i = 0; i < n && k < WIFIWX_TOWN_MAX; i++) {
            bool in_area = *area && (has_word(list[i].area, area) || !strcasecmp(list[i].country, area));
            bool near = fabsf(list[i].lon - ble_tz_hours() * 15.0f) < 20.0f;
            if ((in_area ? 0 : near ? 1 : 2) == pass) out[k++] = list[i];
        }
    portENTER_CRITICAL(&cfg_mux);
    memcpy(towns, out, sizeof(towns));
    ntowns = n < 0 ? -1 : k;
    portEXIT_CRITICAL(&cfg_mux);
    ESP_LOGI(TAG, "town search: %d places", ntowns);
    return n;
}

void wifiwx_town_search(const char *typed)
{
    portENTER_CRITICAL(&cfg_mux);
    strlcpy(town_typed, typed, sizeof(town_typed));
    portEXIT_CRITICAL(&cfg_mux);
    town_busy = town_req = true;
    poke();
}
bool wifiwx_town_searching(void) { return town_busy; }
int wifiwx_town_get(wifiwx_town_t *o, int max)
{
    portENTER_CRITICAL(&cfg_mux);
    int n = ntowns < max ? ntowns : max;
    if (n > 0) memcpy(o, towns, n * sizeof(*o));
    portEXIT_CRITICAL(&cfg_mux);
    return n;
}

// ------------------------------------------------------------ background task
static bool do_fetch(void)
{
    bool ok = false;
    set_status("WIFI: CONNECTING...");
    if (sta_connect()) {
        set_status("WIFI: GETTING WEATHER...");
        ok = fetch_weather();
    }
    wifi_down();
    return ok;
}

static void wx_task(void *arg)
{
    int64_t next_try = 0;
    int fails = 0;
    while (1) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(60000));
        take_changes();
        if (scan_req) {
            scan_req = false;
            busy = true;
            do_scan();
            busy = false;
            scanning = false;
        }
        if (town_req) {
            town_req = false;
            busy = true;
            do_town_search();
            busy = false;
            town_busy = false;
        }
        if (!g_settings.wifi_wx || !wifiwx_configured()) { fetch_now = false; continue; }
        int64_t now = esp_timer_get_time();
        int age = wifiwx_fresh_min();
        bool stale = age < 0 || age >= 60;
        if (fetch_now || (stale && now >= next_try)) {
            fetch_now = false;
            busy = true;
            fails = do_fetch() ? 0 : fails + 1;
            last_try = fails ? -1 : 1;
            busy = false;
            // Away from home the network isn't there: try again after 15, 30, then every 60 minutes
            int wait = fails == 0 ? 60 : fails == 1 ? 15 : fails == 2 ? 30 : 60;
            next_try = esp_timer_get_time() + wait * 60LL * 1000000;
        }
    }
}

void wifiwx_start(void)
{
    cfg_load();
    ev = xEventGroupCreate();
    xTaskCreate(wx_task, "wifiwx", 8192, NULL, 2, &task);
}
