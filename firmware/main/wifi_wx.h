// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
// Sylkron - WiFi weather.
// The watch joins a saved WiFi network for a few seconds about once an hour, fetches the weather from
// Open-Meteo (HTTPS, no account), then turns WiFi completely off again. The network is chosen on the
// watch itself (CONNECTIONS > NETWORK AND TOWN): scan, tap a name, type the password. Results go into the same
// weather fields Gadgetbridge fills.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WIFIWX_SCAN_MAX 14
typedef struct { char ssid[33]; int8_t rssi; bool open; } wifiwx_ap_t;

void wifiwx_start(void);              // background task (call once at boot)
void wifiwx_request(void);            // fetch now (REFRESH / UPDATE NOW), if set up
bool wifiwx_configured(void);         // WiFi network + town saved
typedef enum { WIFIWX_OFF, WIFIWX_IDLE, WIFIWX_OK, WIFIWX_FAILED, WIFIWX_ACTIVE } wifiwx_state_t;
wifiwx_state_t wifiwx_state(void);    // for the icon: IDLE = not tried yet, OK/FAILED = last try, ACTIVE = radio on right now
bool wifiwx_busy(void);               // scanning, connecting or downloading
bool wifiwx_was_used(void);           // WiFi was on since the last call (battery log)
int  wifiwx_fresh_min(void);          // minutes since the last successful WiFi weather, -1 = none

void wifiwx_scan_start(void);
bool wifiwx_scanning(void);
int  wifiwx_scan_get(wifiwx_ap_t *out, int max);   // strongest first

void wifiwx_get_network(char *ssid, size_t n);     // "" = none
void wifiwx_get_town(char *town, size_t n);        // "" = none; proposes the phone's weather place
void wifiwx_set_network(const char *ssid, const char *pass);

// Many places share a name, so a typed town is looked up first and the user picks from the list
#define WIFIWX_TOWN_MAX 12
typedef struct { char name[32], area[40], country[4]; float lat, lon; } wifiwx_town_t;
void wifiwx_town_search(const char *typed);        // "Newport" or "Newport, Shropshire"
bool wifiwx_town_searching(void);
int  wifiwx_town_get(wifiwx_town_t *out, int max); // -1 = no connection
void wifiwx_set_town(const wifiwx_town_t *t);
void wifiwx_forget(void);                          // erase the network and its password
void wifiwx_status(char *buf, size_t n);           // one line for the UI, e.g. "WIFI WEATHER OK 11:52"
