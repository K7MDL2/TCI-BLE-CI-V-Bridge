// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Copy config.local.example.h to config.local.h for optional Wi-Fi and TCI.
#if __has_include("config.local.h")
#include "config.local.h"
#endif

// M5Stack AtomS3 build: LCD instead of LEDs, and no GPIO-driven tuner or antenna switch yet
// (the Grove pins G1/G2 stay free for I2C modules).
#ifdef BOARD_ATOMS3
#undef TUNER_HW_ENABLED
#define TUNER_HW_ENABLED 0
#undef ANTENNA_SWITCH_ENABLED
#define ANTENNA_SWITCH_ENABLED 0
#undef LEDS_ENABLED
#define LEDS_ENABLED 0
#undef DISPLAY_ENABLED
#define DISPLAY_ENABLED 1
#endif

// Eight status LEDs on the prototype board (GPIOs listed in main.cpp).
#ifndef LEDS_ENABLED
#define LEDS_ENABLED 1
#endif
// Color LCD status screen (AtomS3).
#ifndef DISPLAY_ENABLED
#define DISPLAY_ENABLED 0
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
// CI-V PTT is withheld from the amplifier at or above this TX frequency in Hz (0 = never withhold).
// Use it when the amplifier is the HF amp and a transverter band has its own PTT wiring.
#ifndef GPA100_PTT_MAX_HZ
#define GPA100_PTT_MAX_HZ 50000000ULL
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

// Current prototype enables antenna outputs. Override to 0 until the GPIOs
// are wired to suitable external drivers.
#ifndef ANTENNA_SWITCH_ENABLED
#define ANTENNA_SWITCH_ENABLED 1
#endif
#ifndef ANTENNA_SWITCH_BAND_LINE_COUNT
#define ANTENNA_SWITCH_BAND_LINE_COUNT 5
#endif
#ifndef ANTENNA_SWITCH_PIN_0
#define ANTENNA_SWITCH_PIN_0 10
#endif
#ifndef ANTENNA_SWITCH_PIN_1
#define ANTENNA_SWITCH_PIN_1 11
#endif
#ifndef ANTENNA_SWITCH_PIN_2
#define ANTENNA_SWITCH_PIN_2 12
#endif
#ifndef ANTENNA_SWITCH_PIN_3
#define ANTENNA_SWITCH_PIN_3 13
#endif
#ifndef ANTENNA_SWITCH_PIN_4
#define ANTENNA_SWITCH_PIN_4 14
#endif
#ifndef ANTENNA_SWITCH_PIN_5
#define ANTENNA_SWITCH_PIN_5 -1
#endif
#ifndef ANTENNA_SWITCH_PIN_6
#define ANTENNA_SWITCH_PIN_6 18
#endif

// Reserved GPIOs, not driven by the firmware yet. Prototype is operated from the
// serial/TCP console and Wi-Fi commands only; buttons/encoders are not implemented.
// ADC1 pins (ADC2 is unusable with Wi-Fi) for the buffered detector test points.
#ifndef PIN_RESERVED_FWD_ADC
#define PIN_RESERVED_FWD_ADC 4
#endif
#ifndef PIN_RESERVED_REV_ADC
#define PIN_RESERVED_REV_ADC 5
#endif
// I2C for a possible OLED (the ESP32-S3 Arduino default bus).
#ifndef PIN_RESERVED_I2C_SDA
#define PIN_RESERVED_I2C_SDA 8
#endif
#ifndef PIN_RESERVED_I2C_SCL
#define PIN_RESERVED_I2C_SCL 9
#endif
// Unused physical controls. Set a reservation to -1 to release its GPIO.
// GPIOs 10-14 are available for the default antenna outputs.
#ifndef PIN_RESERVED_BTN_TUNE
#define PIN_RESERVED_BTN_TUNE -1
#endif
#ifndef PIN_RESERVED_BTN_BYPASS
#define PIN_RESERVED_BTN_BYPASS -1
#endif
#ifndef PIN_RESERVED_BTN_AUTO
#define PIN_RESERVED_BTN_AUTO -1
#endif
#ifndef PIN_RESERVED_ENC_A
#define PIN_RESERVED_ENC_A -1
#endif
#ifndef PIN_RESERVED_ENC_B
#define PIN_RESERVED_ENC_B -1
#endif
#ifndef PIN_RESERVED_ENC_BTN
#define PIN_RESERVED_ENC_BTN -1
#endif
// LED dim level is set with the 'dim' console command and stored in flash (no pot).
