// SPDX-FileCopyrightText: 2026 Rey Osman
// SPDX-License-Identifier: Apache-2.0
// Sylkron firmware version (shown in ABOUT, sent to Gadgetbridge, printed at boot).
// Rule: two numbers, MAJOR.MINOR, and NEITHER is ever 0. Every update flashed to
// the watch adds 1 to MINOR (1.4, 1.5 ... 1.9); after 1.9 comes 2.1. Log it in docs/CHANGELOG.md.
#pragma once
#define FW_NAME    "SYLKRON"
#define FW_VERSION "2.3"
#define FW_BUILD   __DATE__ " " __TIME__
