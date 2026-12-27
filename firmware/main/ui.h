// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
// Sylkron - UI: HUD face, settings screen, screen power
#pragma once

#define THEME_COUNT 5

void ui_init(void);   // call with the display lock held
void ui_debug_show_tile(int n);   // debug console helper (lock held)
void debug_console_start(void);
void ui_debug_scroll(int y);
void ui_debug_sleep(int mode);   // 0 = dim, 1 = off
void ui_debug_swipe(char dir);  // l r u d
void apps_open(int i);           // debug console: open app i from the menu
