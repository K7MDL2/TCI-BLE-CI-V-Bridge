// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Leave blank: provision Wi-Fi at run time over USB serial with "wifi SSID PASSWORD" (saved in flash).
#define SIM_WIFI_SSID ""
#define SIM_WIFI_PASSWORD ""

// Simulation-only, unauthenticated line protocol. Enable only on a trusted LAN.
#define SIM_TCP_ENABLED 0
#define SIM_TCP_PORT 7373

// Web page with status and a command box. Unauthenticated: trusted LAN only.
#define WEB_ENABLED 0
#define WEB_PORT 80

// Drive the tuner DB-9 interface (see config.h for pins). Off by default.
#define TUNER_HW_ENABLED 0

// GPA-100 amplifier band following over BLE (the amp's BLE address is in config.h).
#define GPA100_BLE_ENABLED 0

// Optional antenna switch: five band outputs on GPIO 10-14 and PTT on GPIO 18.
// Verify the board pinout and provide suitable external drivers before enabling.
#define ANTENNA_SWITCH_ENABLED 0
#define ANTENNA_SWITCH_BAND_LINE_COUNT 5
#define ANTENNA_SWITCH_PIN_0 10
#define ANTENNA_SWITCH_PIN_1 11
#define ANTENNA_SWITCH_PIN_2 12
#define ANTENNA_SWITCH_PIN_3 13
#define ANTENNA_SWITCH_PIN_4 14
#define ANTENNA_SWITCH_PIN_5 -1
#define ANTENNA_SWITCH_PIN_6 18

// Set a reserved pin to -1 when that input/peripheral is not used and its GPIO
// should be available for another assignment.
#define PIN_RESERVED_BTN_TUNE -1
#define PIN_RESERVED_BTN_BYPASS -1
#define PIN_RESERVED_BTN_AUTO -1
#define PIN_RESERVED_ENC_A -1
#define PIN_RESERVED_ENC_B -1
#define PIN_RESERVED_ENC_BTN -1
