// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
// Sylkron - beeps through the ES8311 codec + speaker
#pragma once
#include <stdint.h>

typedef enum { SND_TAP, SND_NOTIFY, SND_RING, SND_ALARM } snd_t;   // RING/ALARM repeat until sound_stop()

void sound_init(void);
void sound_play(snd_t s);
void sound_stop(void);
uint32_t sound_played(void);        // sounds finished since boot (console check)
