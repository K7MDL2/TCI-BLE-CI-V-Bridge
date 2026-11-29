// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#define SIM_WIFI_SSID "your-ssid"
#define SIM_WIFI_PASSWORD "your-password"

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
