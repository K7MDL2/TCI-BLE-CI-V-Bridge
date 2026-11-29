<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# TCI-BLE-CI-V-Bridge (ESP32-S3)

A small, radio-independent bridge that follows SDR software over TCI and drives
station accessories: it sends the SDR's frequency to amplifiers over BLE as CI-V and,
optionally, controls an automatic antenna tuner. It is developed on an ESP32-S3
DevKitC prototype but needs very little hardware, so a tiny board such as an M5Stamp
S3 or AtomS3 (with its small colour screen) is a good target.

**Supported devices so far:**

- **Amplifier:** Xiegu GPA-100 RF amplifier (BLE, band following).
- **Tuner:** LDG RT-11 remote tuner, and likely other similar LDG tuners that use the
  same tune/bypass interface. The tuner feature is **optional** and off by default.

More tuners and amplifiers may be added over time.

## Status

| Feature | Status |
|---|---|
| TCI client (deskHPSDR, Thetis, SDROxide): VFO, `tx_frequency`, `trx`, `tune` | Working |
| **Xiegu GPA-100 band following over BLE** (VFO changes and split) | **Working**, verified with deskHPSDR |
| Status LEDs, `dim` brightness | Working |
| Serial and TCP line console | Working |
| Tuner control (tune / bypass, DB-9, LDG RT-11 profile) | **Under development**, off by default; to be continued |
| Forward/reflected power ADC, 2.5:1 SWR and 100 W protection | Not started |

Everything except tuning is useful on its own. The **tune feature is disabled by
default** so the controller can be used by anyone who cannot or does not want to
use a tuner. Enable it with the `tuner enable` console command (see below). The
setting is stored in flash.

Tuning is still a simulation plus bench-test code: do not rely on it for
protection, and do not connect real tuner or RF hardware without checking the
wiring notes below.

## GPA-100 amplifier band following

The GPA-100 is a Bluetooth LE serial bridge (service `0xFFE0`, characteristic
`0xFFE1`). The ESP32 connects to it as the BLE client and answers the amplifier's
CI-V polls as if it were an IC-705 (address `0xA4`, controller `0xE0`):

- `03` (read frequency) is answered with the current TCI TX frequency.
- `1C 00` (transmit status) is answered "receive".
- A frequency frame is also sent whenever the TCI frequency changes.

Set up:

1. On the amplifier, enable **Auto** band and select **BT** as the band source
   (not analog voltage).
2. Put the amplifier's BLE address in `GPA100_BLE_ADDR` (`config.h` or
   `config.local.h`) and set `GPA100_BLE_ENABLED 1`. `amp scan` lists nearby
   devices; look for service `0xffe0`.
3. Set the TCI server with `tci HOST PORT`.

The amplifier follows the TCI `tx_frequency` (VFO B when split is on, otherwise VFO A),
so the band is correct for transmit in split operation. If the server never sends
`tx_frequency`, it falls back to VFO A. If the amplifier only allows one BLE
connection, close any phone or PC app connected to it.

## Configuration

Copy `include/config.local.example.h` to `include/config.local.h` (ignored by Git;
do not commit credentials) and set:

| Define | Meaning |
|---|---|
| `SIM_WIFI_SSID` / `SIM_WIFI_PASSWORD` | Wi-Fi credentials |
| `SIM_TCP_ENABLED` | `1` for the line console on TCP port 7373 (password protected) |
| `WEB_ENABLED` / `WEB_PORT` | `1` for the web page (default port 80, password protected) |
| `GPA100_BLE_ENABLED` / `GPA100_BLE_ADDR` | GPA-100 BLE link and its address |
| `TUNER_HW_ENABLED` | `1` to build the tuner DB-9 interface (LDG RT-11 profile; tune still needs `tuner enable`) |
| `TUNER_OUT_VIA_DRIVER` | `1` (default): GPIO high grounds the tuner pin through a ULN2803A input |

`config.local.h` overrides `-D` build flags, so edit it rather than using
`PLATFORMIO_BUILD_FLAGS`.

The TCI server address is stored in flash and has no compile-time default. Set it
with `tci HOST PORT` (serial or TCP); `tci` alone shows it. Typical ports:
deskHPSDR/SDROxide 40005, Thetis 40002.

## Build and flash

Use PlatformIO: `pio run`, then `pio run -e prototype -t upload`. The prototype has
a USB-UART console (115200 baud, newline-terminated commands) and a native USB port
used for flashing. Flashing replaces the board's existing firmware.

## Password

The web page (user `admin`) and the TCP console are protected by one password. The
default is **`0000`**: change it before putting the board on a shared network.

- **Change it:** `passwd OLD NEW` on any interface (USB serial, logged-in TCP console
  or the web command box). It is stored in flash and survives power cycles and
  firmware updates. A wrong password is delayed by 1 s per attempt.
- **Forgot it or locked out:** connect a USB cable to the console serial port (115200
  baud, newline-terminated) and enter `passwd reset`. This restores `0000`. It works
  only on the USB serial port, so it needs physical access to the board; it is
  deliberately refused over Wi-Fi.
- **No USB serial access:** erase the flash (`pio run -e prototype -t erase`) and
  reflash. This also clears the saved TCI server, brightness and tune setting.

The USB serial port itself is not password protected. The password is stored
unencrypted in flash and sent unencrypted over Wi-Fi (HTTP Basic, plain TCP), so it
keeps casual users out but is not strong security: keep the board on a trusted LAN.

## Console commands

Available on USB serial and, if enabled, over TCP.

**TCP console:** set `SIM_TCP_ENABLED 1` (port `SIM_TCP_PORT`, default 7373) and
configure Wi-Fi. The board prints its IP at boot (`Wi-Fi connected: <IP>`); a DHCP
reservation keeps it fixed. Connect with any raw TCP client, for example PuTTY in
Raw mode, `nc IP 7373` or `telnet IP 7373`, and type the same commands as on
serial, one per line, after logging in with `login PASSWORD` (see Password). Replies
go to the issuing connection. It is unencrypted, so use it only on a trusted LAN, and
it accepts one client at a time.

**Web page:** set `WEB_ENABLED 1` and open `http://<board IP>/` in a browser. Sign in
with user `admin` and the password (HTTP Basic, unencrypted). It shows live status
(refreshed every 2 s: simulator, TCI target, GPA-100 link, tune feature) and has a
command box that accepts the same commands as the console.

| Command | Action |
|---|---|
| `help`, `status` | Help and simulator status |
| `login PASSWORD` | Unlock a TCP console session |
| `passwd OLD NEW` | Change the password (4 to 32 characters, no spaces; saved to flash) |
| `passwd reset` | Reset the password to `0000` (USB serial port only) |
| `tci [HOST PORT]` | Show or set the TCI server (saved to flash) |
| `amp` | GPA-100 link status and poll counters |
| `amp freq HZ` | Send a test frequency to the amplifier |
| `amp scan` | Scan 8 s for BLE devices |
| `dim [0-255]` | LED brightness (saved to flash) |
| `ledtest` | Light each LED in turn |
| `tuner enable` / `tuner disable` | Enable or disable the tune feature (saved to flash, default disabled; `rt11` still works as an alias) |
| `tuner` | Tune feature and tuner link state |
| `tuner tune` / `bypass` / `abort` | Bench control of the tuner (feature must be enabled) |
| `power on/off`, `ptt on/off`, `rf FWD REV`, `tune`, `done ok/fail`, `reset` | Simulator controls |

When the tune feature is disabled, TCI `tune` events are ignored and the tuner pins
are not driven.

## RT-11 tuner wiring (development)

LDG RT-11 DB-9: 1 +12 V, 2 Bypass (momentary ground), 3 Tune (momentary ground,
never hold low), 4 Auto/Semi, 5 Tune LED, 6 1.5 LED, 7 radio out (leave open), 8 and
9 ground.

The control lines go through ULN2803A inputs on the band decoder PCB (open collector
outputs, no external pullups):

- GPIO 15 (`TUNER_PIN_BYPASS`) and GPIO 16 (`TUNER_PIN_TUNE`) drive the ULN inputs for
  pins 2 and 3.
- Tuner pins 5 and 6 (LED lines, 5 V open circuit) go to ULN inputs. The outputs read
  on GPIO 6 and 7 with the ESP32 internal pullups, so they are active low.
- Measured: pin 5 is 5.0 V open and 2.02 V with an LED. Pin 6 is 1.94 V with an LED
  when SWR is below about 2.6:1 and 0 V above it (on/off only).

The 1.5 SWR line gives only a "good enough" flag. The 2.5:1 and 100 W protection will
need buffered ADC reads of the tuner's forward and reflected detectors on ADC1 pins
(GPIO 4 and 5), which are not implemented.

Other reserved GPIOs: I2C 8/9, optional tune/bypass/auto buttons 10/11/12, encoder
13/14/17.

## Prototype LEDs

These are the `PROTOTYPE` assignments from the IC-905 band decoder's `LED_Control.h`.
LEDs are active-high with PWM dimming (`dim`). With tune enabled, the 10G LED
mirrors the tuner's 1.5 SWR line.

| Original label | GPIO | Indication when lit |
|---|---:|---|
| 144 | 35 | Switch 1 selects amplifier (simulated) |
| 430 | 37 | Switch 2 selects amplifier (simulated) |
| 1200 | 39 | PA PTT asserted (simulated) |
| 2300 | 41 | PTT relay selects controller (simulated) |
| 5600 | 2 | Tuning or waiting for RF quiet (simulated) |
| 10G | 42 | Simulated RF present, or tuner 1.5 SWR |
| Power | 40 | Simulated RT-11 power on |
| PTT input | 47 | Fault |

Physical order, left to right: red Fault (47), blue 144, 430, 1200, 2300, 5600, 10G
(35, 37, 39, 41, 2, 42), green Power (40). The LEDs show commands, not physical
positions.

## Tests

The platform-independent logic can be built and run with a host C++ compiler:

```
g++ -std=c++17 -static -Iinclude test/gpa100_civ_test.cpp src/gpa100_civ.cpp -o civ_test
g++ -std=c++17 -I include src/tuner_link.cpp test/tuner_link_test.cpp -o tuner_link_test
g++ -std=c++11 -I include src/simulator.cpp test/simulator_test.cpp -o simulator_test
```

Each prints nothing or a "passed" line on success. Hardware behaviour and real
network or BLE integration need testing on the board.

## License and attributions

This project's own code is GPL-3.0-or-later; see [LICENSE](LICENSE). Third-party
components, their licenses and where they come from:

| Component | Use | License | Source |
|---|---|---|---|
| TCI client (`lib/tci`) | TCI protocol client, adapted for ESP32 by VK6NX. The TCI protocol is by Expert Electronics. | GPL-3.0-or-later (adaptation); TCI specification MIT, Copyright (c) 2021 Expert Electronics | https://github.com/ExpertSDR3/TCI (adaptation notices in `lib/tci`, text in `lib/tci/licenses/GPL-3.0.txt`) |
| arduinoWebSockets 2.7.3 (Markus Sattler) | WebSocket transport for TCI | LGPL-2.1 | https://github.com/Links2004/arduinoWebSockets |
| NimBLE-Arduino 1.4.3 (h2zero) | BLE client for the GPA-100; bundles the Apache Mynewt NimBLE stack | Apache-2.0 | https://github.com/h2zero/NimBLE-Arduino and https://github.com/apache/mynewt-nimble |
| arduino-esp32 core (Espressif) | Arduino framework, including the WiFi, WebServer and Preferences libraries used here | LGPL-2.1 | https://github.com/espressif/arduino-esp32 |
| ESP-IDF (Espressif) | Underlying SDK and drivers, pulled in by the core | Apache-2.0 | https://github.com/espressif/esp-idf |
| PlatformIO `espressif32` platform 6.12.0 | Build platform and toolchain packaging (not part of the firmware) | Apache-2.0 | https://github.com/platformio/platform-espressif32 |

Prototype LED pin assignments and the IC-705 BLE service layout were referenced from
K7MDL2's own IC-905 band decoder and IC-705 BLE example projects (CC0 1.0 terms). The
GPA-100 CI-V frame layout was taken from the Xiegu GPA-100 Bluetooth control program.
The HB9DUT AH-4 tuner controller (https://github.com/HB9DUT) and LDG's published
documentation were read for design notes only; no code from them is included. LDG,
Xiegu, Icom, Expert Electronics, deskHPSDR, Thetis and SDROxide are trademarks or
names of their respective owners and are used only to identify compatibility.

The libraries are downloaded by PlatformIO at build time and are not stored in this
repository. If you distribute firmware binaries, preserve these notices, include the
license texts, and provide the corresponding source (and, for the LGPL components, the
means to relink: this repository's source and `platformio.ini` meet that). Check each
project's own `LICENSE` file for the authoritative terms.

