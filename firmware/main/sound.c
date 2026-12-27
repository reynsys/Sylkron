// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
#include "sound.h"
#include <math.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_codec_dev.h"
#include "bsp/esp-bsp.h"
#include "settings_store.h"

#define RATE 22050

static QueueHandle_t q;
static volatile bool stop_req, looping;      // looping = a ring or alarm is sounding
static volatile TickType_t last_tap;
static volatile uint32_t played;
static esp_codec_dev_handle_t spk;

// A sound is a list of struck tones that fade away by themselves, like a small bell or a piece of
// wood, not steady beeps. hz 0 = silence.
typedef struct { uint16_t hz, ms, fade; } note_t;       // fade = ms until it is down to a third

static const note_t P_NOTIFY[] = { {880, 130, 70}, {1319, 420, 130}, {0, 0, 0} };
static const note_t P_RING[]   = { {784, 170, 90}, {988, 170, 90}, {1175, 520, 160}, {0, 900, 0}, {0, 0, 0} };
static const note_t P_ALARM[]  = { {1047, 160, 80}, {1319, 160, 80}, {1568, 380, 130}, {0, 450, 0}, {0, 0, 0} };

static int16_t buf[256];
static int fill;
static void put(float v)                      // v = -1..1
{
    buf[fill++] = (int16_t)(v * 30000.0f);
    if (fill == 256) { esp_codec_dev_write(spk, buf, sizeof(buf)); fill = 0; }
}
static void flush(void)
{
    if (fill) esp_codec_dev_write(spk, buf, fill * sizeof(int16_t));
    fill = 0;
}

static void play_note(const note_t *n)
{
    int total = RATE * n->ms / 1000;
    float w = 2.0f * (float)M_PI * n->hz / RATE;
    for (int i = 0; i < total && !stop_req; i++) {
        if (!n->hz) { put(0); continue; }
        float ms = i * 1000.0f / RATE, end = total - i < 110 ? (total - i) / 110.0f : 1.0f;
        float in = ms < 2.0f ? ms / 2.0f : 1.0f;
        put(in * end * (0.60f * sinf(w * i) * expf(-ms / n->fade)
                      + 0.14f * sinf(w * 2.0f * i) * expf(-ms * 2.0f / n->fade)
                      + 0.12f * sinf(w * 4.0f * i) * expf(-ms * 6.0f / n->fade)));
    }
}

// The click on every press: two very short knocks on top of each other. SOFT, TICK, WOOD
static void play_click(int style)
{
    static const struct { float hz1, a1, d1, hz2, a2, d2; int ms; } C[3] = {
        {  750, 0.50f, 5.0f, 1500, 0.15f, 2.0f, 30 },
        { 1500, 0.45f, 2.2f, 3400, 0.45f, 0.9f, 16 },
        { 1050, 0.50f, 9.0f, 2900, 0.30f, 3.0f, 50 },
    };
    if (style < 0 || style > 2) style = 1;
    int total = RATE * C[style].ms / 1000;
    for (int i = 0; i < total; i++) {
        float ms = i * 1000.0f / RATE, r = 2.0f * (float)M_PI * i / RATE;
        put(C[style].a1 * sinf(r * C[style].hz1) * expf(-ms / C[style].d1)
          + C[style].a2 * sinf(r * C[style].hz2) * expf(-ms / C[style].d2));
    }
}

static void sound_task(void *arg)
{
    snd_t s;
    bool open = false;
    while (1) {
        // The speaker stays on for 2 s after a sound, so quick taps answer at once; then it is
        // switched off again (an open speaker keeps the chip awake).
        if (xQueueReceive(q, &s, open ? pdMS_TO_TICKS(2000) : portMAX_DELAY) != pdTRUE) {
            esp_codec_dev_close(spk);
            open = false;
            continue;
        }
        if (!g_settings.sound) continue;
        stop_req = false;
        looping = s == SND_RING || s == SND_ALARM;
        if (!spk) {
            spk = bsp_audio_codec_speaker_init();
            if (!spk) { ESP_LOGE("sound", "speaker init failed"); looping = false; continue; }
        }
        static const int VOL[] = { 65, 82, 100 };
        if (!open) {
            esp_codec_dev_sample_info_t fs = { .sample_rate = RATE, .channel = 1, .bits_per_sample = 16 };
            if (esp_codec_dev_open(spk, &fs) != ESP_CODEC_DEV_OK) { ESP_LOGE("sound", "speaker open failed"); looping = false; continue; }
            open = true;
            for (int i = 0; i < RATE * 60 / 1000; i++) put(0);   // the amplifier needs a moment; without this short sounds are lost
        }
        esp_codec_dev_set_out_vol(spk, VOL[g_settings.volume > 2 ? 2 : g_settings.volume]);
        if (s == SND_TAP) play_click(g_settings.click);
        else {
            const note_t *p = s == SND_NOTIFY ? P_NOTIFY : s == SND_RING ? P_RING : P_ALARM;
            TickType_t start = xTaskGetTickCount();
            do {
                for (const note_t *n = p; n->ms && !stop_req; n++) play_note(n);
            } while (looping && !stop_req && xTaskGetTickCount() - start < pdMS_TO_TICKS(90 * 1000));
        }
        looping = false;
        flush();
        played++;
    }
}

void sound_init(void)
{
    q = xQueueCreate(8, sizeof(snd_t));
    xTaskCreate(sound_task, "sound", 4096, NULL, 4, NULL);
}

void sound_play(snd_t s)
{
    if (!q) return;
    if (s == SND_TAP) {
        last_tap = xTaskGetTickCount();
        if (looping) return;        // touching the screen must not silence an alarm; its STOP button does
    } else stop_req = true;         // replace what is sounding
    xQueueSend(q, &s, 0);
}

void sound_stop(void)
{
    stop_req = true;
    if (!q) return;
    xQueueReset(q);
    if (last_tap && xTaskGetTickCount() - last_tap < pdMS_TO_TICKS(800)) {   // stopped with a button: that press clicks too
        snd_t s = SND_TAP;
        xQueueSend(q, &s, 0);
    }
}

uint32_t sound_played(void) { return played; }
