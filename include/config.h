// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Copy config.local.example.h to config.local.h for optional Wi-Fi and TCI.
#if __has_include("config.local.h")
#include "config.local.h"
#endif

#ifndef SIM_WIFI_SSID
#define SIM_WIFI_SSID ""
#endif
#ifndef SIM_WIFI_PASSWORD
#define SIM_WIFI_PASSWORD ""
#endif
#ifndef SIM_TCP_PORT
#define SIM_TCP_PORT 7373
#endif
#ifndef SIM_TCP_ENABLED
#define SIM_TCP_ENABLED 0
#endif

// Simple web page with status and a command box (same commands as the console).
// Unauthenticated: trusted LAN only.
#ifndef WEB_ENABLED
#define WEB_ENABLED 0
#endif
#ifndef WEB_PORT
#define WEB_PORT 80
#endif

// Xiegu GPA-100 band following over BLE: this board connects to the amplifier (a BLE
// serial bridge) and reports the TCI frequency as an IC-705 CI-V frame.
#ifndef GPA100_BLE_ENABLED
#define GPA100_BLE_ENABLED 0
#endif
#ifndef GPA100_BLE_ADDR  // amplifier's public BLE address
#define GPA100_BLE_ADDR "aa:aa:1c:05:21:da"
#endif

// Tuner DB-9 interface (LDG RT-11 profile). Off by default: pins stay untouched (simulation only).
#ifndef TUNER_HW_ENABLED
#define TUNER_HW_ENABLED 0
#endif
// Open-drain outputs, pulled low only (momentary ground on the tuner pin).
#ifndef TUNER_PIN_BYPASS      // DB-9 pin 2
#define TUNER_PIN_BYPASS 15
#endif
#ifndef TUNER_PIN_TUNE        // DB-9 pin 3
#define TUNER_PIN_TUNE 16
#endif
// 1: GPIO drives a ULN2803A/transistor input (high = tuner pin grounded, add a 10k
// pulldown on the input so a floating GPIO at boot is harmless).
// 0: GPIO is wired straight to the tuner pin as open-drain (low = grounded).
#ifndef TUNER_OUT_VIA_DRIVER
#define TUNER_OUT_VIA_DRIVER 1
#endif
// DB-9 pins 5 and 6 (5 V, about 2 V with an LED fitted) drive ULN2803A inputs. The
// open-collector outputs go to these GPIOs with a pullup to 3.3 V, so the inputs are
// active low: LOW means the tuner LED line is on.
#ifndef TUNER_PIN_TUNE_LED    // DB-9 pin 5 (tuning in progress)
#define TUNER_PIN_TUNE_LED 6
#endif
#ifndef TUNER_PIN_SWR_LED     // DB-9 pin 6 (on while SWR is below about 2.6:1, no PWM seen)
#define TUNER_PIN_SWR_LED 7
#endif

// Reserved GPIOs, not driven by the firmware yet. Prototype is operated from the
// serial/TCP console and Wi-Fi commands only; the buttons below are optional later.
// ADC1 pins (ADC2 is unusable with Wi-Fi) for the buffered detector test points.
#define PIN_RESERVED_FWD_ADC 4
#define PIN_RESERVED_REV_ADC 5
// I2C for a possible OLED (the ESP32-S3 Arduino default bus).
#define PIN_RESERVED_I2C_SDA 8
#define PIN_RESERVED_I2C_SCL 9
// Optional physical controls.
#define PIN_RESERVED_BTN_TUNE 10
#define PIN_RESERVED_BTN_BYPASS 11
#define PIN_RESERVED_BTN_AUTO 12
#define PIN_RESERVED_ENC_A 13
#define PIN_RESERVED_ENC_B 14
#define PIN_RESERVED_ENC_BTN 17
// LED dim level is set with the 'dim' console command and stored in flash (no pot).
