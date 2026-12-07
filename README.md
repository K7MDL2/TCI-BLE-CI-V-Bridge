<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# TCI-BLE-CI-V-Bridge (ESP32-S3)

A small, radio-independent bridge that follows SDR software over TCI and drives
station accessories: it sends the SDR's frequency to amplifiers over BLE as CI-V and,
optionally, controls an automatic antenna tuner. It is developed on an ESP32-S3
DevKitC prototype but needs very little hardware, so a tiny board such as an M5Stamp
S3 or AtomS3 (with its small colour screen) is a good target.

**Supported devices so far:**

- **Amplifier:** Xiegu GPA-100 RF amplifier (BLE, band following and PTT).
- **Tuner:** (In dev, off by default) LDG RT-11 remote tuner, and likely other similar LDG tuners that use the
  same tune/bypass interface. The tuner feature is **optional** and off by default.  Likely put this on ice in favor of work on the ATR-1000 tuner whcih shoudl be TCI compatible (TBD).
- **Antenna switch:** configurable band outputs for external SP4T/SP6T coax-switch
  drivers (enabled in the current prototype configuration).
- **CPU:** ESP32-S3 Devkit and M5Stack AtomS3.  I reused my USB 6-band band decoder prototype for the buffered IO capability.  If no, or limited, IO is required, it is running on a AtomS3, the screen replaces the 8 LEDs.  Push the screen switch to change pages.

More tuners and amplifiers may be added over time.

## Status

| Feature | Status |
|---|---|
| TCI client (deskHPSDR, Thetis, SDROxide): VFO, `tx_frequency`, `trx`, `tune` | Working |
| **Xiegu GPA-100 band following over BLE** (VFO changes and split) | **Working**, verified with deskHPSDR |
| TCI-frequency antenna switch outputs and web configuration | Selected outputs hardware-tested; full pin/polarity test pending |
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
- `1C 00` (transmit status) is answered with the current PTT state.
- A frequency frame is also sent whenever the TCI frequency changes.
- When TCI reports transmit or tune on transceiver 0, a CI-V PTT frame (`1C 00 01`, or
  `1C 00 00` on release) is sent, so the amplifier needs no PTT cable. Every frame the
  amplifier sends can be logged as `GPA-100 BLE RX:` with `amp debug on` (off by default) to
  help find other usable commands.
- `amp pttmode off|on|vhf|hf` chooses which frequencies send CI-V PTT to the amp over
  Bluetooth: never, always, only at or above `GPA100_PTT_MAX_HZ` (default 50 MHz), or only
  below it. It applies to the BLE CI-V PTT command only; the antenna-switch GPIO PTT output
  always follows TCI regardless of this setting. Default `hf`; saved in
  flash (an old `vhfblock` setting maps to `hf` or `on`). Use `hf` when the GPA-100 is only
  the HF amplifier and a transverter band has its own PTT wiring.
- `amp` prints the delay from the TCI PTT message to the BLE write being acknowledged
  (last, average and worst case, key-down and key-up). Run `amp ptt reset`, operate for
  a while, then run `amp` to find the worst case and set the SDR's PTT lead and hang
  times above it to avoid hot switching.
- Observed delays (TCI message to BLE write acknowledged, 12 key cycles on a GPA-100):
  key-down average about 6 ms, worst 10 ms; key-up average about 5 ms, worst 10 ms.
  This excludes the amplifier's own relay and keying time, which is not measurable over
  BLE. Suggested starting points in the SDR: PTT lead (pre-TX delay) of at least 50 ms
  and PTT hang/release delay of at least 50 ms. That gives several times the measured
  worst case plus margin for the amplifier relay, and for BLE retries or a busy link
  (the amplifier polls about every 150 ms, so a lost write may take longer). Confirm on
  your own setup with `amp ptt reset`, normal operation, then `amp`, and keep the lead
  and hang times well above the reported worst case.

Set up:

1. On the amplifier, enable **Auto** band and select **BT** as the band source
   (not analog voltage).
2. Set `GPA100_BLE_ENABLED 1`. Choose the amp at run time: switch the amp on but
   leave it unconnected (a connected amp does not advertise), run `amp scan` (the
   amp is listed first, marked `*`, service `0xffe0`), then `amp addr NUMBER`. You
   can also type `amp addr AA:BB:CC:DD:EE:FF`, or use the Scan and Select buttons on
   the `/control` page. The choice is saved; `GPA100_BLE_ADDR` is only the default.
3. Set the TCI server with `tci HOST PORT`.

The bridge omits the WebSocket `Origin` header: it is a native client, not a
web page. This allows it to connect to sdroxide 1.8.1 without relaxing the
server's browser-origin protection.

The amplifier follows the TCI `tx_frequency` (VFO B when split is on, otherwise VFO A),
so the band is correct for transmit in split operation. If the server never sends
`tx_frequency`, it falls back to VFO A. If the amplifier only allows one BLE
connection, close any phone or PC app connected to it.

## Antenna switch outputs

The optional antenna-switch feature maps the split-aware TCI transmit frequency to
user-editable frequency ranges and drives an external switch controller. The current
prototype defaults to `ANTENNA_SWITCH_ENABLED 1`; the example local configuration
disables it until wiring is ready. Check the output GPIOs and connect suitable
external drivers before using an enabled build. ESP32 GPIOs are
3.3 V logic and must not drive relay coils or unknown switch inputs directly.

When `WEB_ENABLED` is on, use the authenticated **Antenna switch settings** link on
the status page to edit the band table. It starts with common US amateur-band ranges
assigned to output 1. Each row has an editable name, low and high frequency in MHz,
and an output assignment. The low bound is inclusive and the high bound exclusive.
Add rows for local allocations or transverters; ranges may extend through 122 GHz.
Overlapping ranges and invalid assignments are rejected. The table, output mode
and per-line polarity are stored in flash.

<img width="682" height="758" alt="image" src="https://github.com/user-attachments/assets/f1885df5-efef-4b91-92f3-80dd25509a5a" />

The output modes are:

- **Parallel:** up to six GPIOs are band outputs; exactly one is active for a
  matched band. The configured line count defaults to five; assign each band to an
  output from 1 through that count. A sixth band line is available by setting the
  count to six and assigning its GPIO. This is suitable for a one-of-N relay driver.
- **Encoded 4-bit:** the first four GPIOs provide a configurable 0-15 pattern per
  band, entered in decimal or hexadecimal (for example `10` or `0xA`), for an
  external band decoder.

The dedicated PTT GPIO follows TCI transmit state, independent of frequency; the
band outputs remain selected in receive. Choose
active-high or active-low polarity independently for each configured GPIO in the
settings page. On boot, on TCI disconnect, or when the frequency matches no range,
all band outputs are inactive. Frequency selection follows `tx_frequency`
(including split); if the TCI server doesn't report it, VFO A is used as the
fallback. `antenna` reports the current selection and PTT state in the console.

The current five-line assignment is GPIOs 10-14 for band outputs and GPIO18 for
PTT. It can be adjusted with `ANTENNA_SWITCH_PIN_0` through `_4` and
`ANTENNA_SWITCH_PIN_6`; configure `_5` and set
`ANTENNA_SWITCH_BAND_LINE_COUNT` to six to use a sixth band output. GPIOs 10-14
are not used for buttons or encoders in this firmware. Pin assignments must be
distinct and avoid GPIOs reserved for LEDs, tuner control, ADC/I2C, native USB,
serial, or boot strapping. Confirm availability for the specific ESP32-S3
board/module before enabling the outputs. The user is responsible for any buffering
or level conversion required by the coax-switch controller.

## Configuration

Copy `include/config.local.example.h` to `include/config.local.h` (ignored by Git;
do not commit credentials) and set:

| Define | Meaning |
|---|---|
| `SIM_WIFI_SSID` / `SIM_WIFI_PASSWORD` | Leave blank (the default). Provision Wi-Fi with `wifi SSID PASSWORD` on the USB serial port; it is stored only on the device. Compiled-in values are a fallback for development |
| `SIM_TCP_ENABLED` | `1` for the line console on TCP port 7373 (password protected) |
| `WEB_ENABLED` / `WEB_PORT` | `1` for the web page (default port 80, password protected) |
| `GPA100_BLE_ENABLED` / `GPA100_BLE_ADDR` | GPA-100 BLE link and its address |
| `GPA100_PTT_MAX_HZ` | CI-V PTT is not sent to the amp at or above this frequency (Hz, 0 = always send) |
| `TUNER_HW_ENABLED` | `1` to build the tuner DB-9 interface (LDG RT-11 profile; tune still needs `tuner enable`) |
| `TUNER_OUT_VIA_DRIVER` | `1` (default): GPIO high grounds the tuner pin through a ULN2803A input |
| `ANTENNA_SWITCH_ENABLED` | `1` to drive the configured antenna-switch GPIOs (current prototype default; example local config uses `0`) |
| `ANTENNA_SWITCH_BAND_LINE_COUNT` | Number of parallel band outputs (defaults to 5; maximum 6) |
| `ANTENNA_SWITCH_PIN_0` ... `_5` | Band-output GPIOs; `_5` is only used with six band lines |
| `ANTENNA_SWITCH_PIN_6` | Dedicated PTT GPIO |
| `PIN_RESERVED_xxxx` | GPIO reserved from antenna use; set to `-1` to ignore that reservation |

`config.local.h` overrides `-D` build flags, so edit it rather than using
`PLATFORMIO_BUILD_FLAGS`.

The TCI server address is stored in flash and has no compile-time default. Set it
with `tci HOST PORT` (serial or TCP); `tci` alone shows it. Typical ports:
deskHPSDR/SDROxide 40005, Thetis 40002.

## Build and flash

Use PlatformIO: `pio run`, then `pio run -e prototype -t upload`. The prototype has
a USB-UART console (115200 baud, newline-terminated commands) and a native USB port
used for flashing. Flashing replaces the board's existing firmware.

For the M5Stack AtomS3 build use `pio run -e atoms3 -t upload` (upload port is set in
`platformio.ini`; change `upload_port`/`monitor_port` to match your COM port). See
[AtomS3 display](#atoms3-display).

### Prebuilt AtomS3 firmware

Each GitHub release has `atoms3-vX.Y-factory.bin` (bootloader, partitions and app in one
image) for the M5Stack AtomS3. No toolchain is needed:

```
python -m esptool --chip esp32s3 --port COMx write_flash 0x0 atoms3-v1.0-factory.bin
```

`atoms3-vX.Y-app.bin` is the application alone (offset `0x10000`) for updating a board
that already runs this firmware. The prebuilt image has no Wi-Fi credentials, the web page
and TCP console are on, and the tuner hardware and antenna switch are off. Configure it
from the USB serial console (115200 baud): `wifi SSID PASSWORD`, `web auth USER PASSWORD`,
`tci HOST PORT`, then `amp scan`, `amp scan list`, and `amp addr NUMBER` to pick your
GPA-100 (the default address is the author's amp).

## Password

The web page and the TCP console are protected by a username and password stored in
flash as a random 16-byte salt and 1000-round `SHA-256` hash (never plaintext).
There is **no default password**: the web UI returns `403 Forbidden` (and TCP `login`
is locked) until credentials are configured via the USB serial console.

- **Set or reset credentials (USB serial only):** connect a USB cable to the console
  serial port (115200 baud) and run `web auth USER PASSWORD` (username 1–32 chars
  without `:`, password 6–63 chars, no spaces). It is deliberately refused over HTTP
  and TCP.
- **Lock the web UI (USB serial only):** run `web clear` on the USB serial console to
  erase stored credentials.
- **Brute-force rate limiting:** failed web or TCP login attempts trigger a
  non-blocking 1 s cooldown (`429 Too Many Requests` on HTTP) so TCI PTT handling is
  never stalled.
- **No USB serial access:** erase the flash (`pio run -e prototype -t erase`) and
  reflash. This also clears saved Wi-Fi, TCI server, brightness, tune, and
  antenna-switch configuration.

The USB serial port itself is not password protected. Because HTTP Basic and plain TCP
are unencrypted on the wire, keep the board on a trusted LAN.

## Console commands

Available on USB serial (with a `>` prompt, character echo, and backspace) and, if
enabled, over TCP. Use `log off` or `log error` to prevent periodic logs from
scrolling menus off screen.

**TCP console:** set `SIM_TCP_ENABLED 1` (port `SIM_TCP_PORT`, default 7373) and
configure Wi-Fi and `web auth`. The board prints its IP at boot (`Wi-Fi connected: <IP>`),
or you can set a static IP with `wifi ip`. Connect with any raw TCP client (PuTTY Raw,
`nc IP 7373`, or `telnet IP 7373`), and type commands one per line after logging in with
`login PASSWORD`. Replies go to the issuing connection. It is unencrypted, so use it
only on a trusted LAN, and it accepts one client at a time.

**Web page:** set `WEB_ENABLED 1`, configure credentials on USB serial (`web auth USER PASSWORD`),
and open `http://<board IP>/` in a browser. Sign in with your username and password
(HTTP Basic). It shows live status (refreshed every 3 s), one-click status/command
buttons, and a command box. The antenna settings page (`/antenna`) edits frequency
ranges and switch outputs. The controls page (`/control`) has buttons/forms for TCI,
Wi-Fi, GPA-100 BLE, tuner, simulator, and LEDs, and shows each command's reply.

<img width="1035" height="653" alt="image" src="https://github.com/user-attachments/assets/4d0982a2-6504-464a-baea-af28721104d7" />

| Command | Action |
|---|---|
| `help` / `?`, `status` | Formatted help menu and simulator/system status |
| `log [off\|error\|warn\|tci\|info]` | Show or set console log output (default `info`; `off`/`error` stop scrolling) |
| `antenna` | Show the current frequency-to-output selection |
| `login PASSWORD` | Unlock a TCP console session |
| `web` | Show Web UI login status (configured username or locked) |
| `web auth USER PASSWORD` | Set initial Web UI/TCP username and password or reset password (USB serial only; stored as salted SHA-256 hash) |
| `web clear` | Erase stored Web UI/TCP login credentials and lock web access (USB serial only) |
| `tci [HOST PORT]` | Show or set the TCI server (saved to flash) |
| `wifi [SSID PASSWORD \| clear]` | Show Wi-Fi SSID/BSSID/RSSI/IP/TX power, or save/clear credentials (USB serial only; no spaces; restarts) |
| `wifi bssid <mac\|auto>` | Pin and save a specific AP BSSID (`aa:bb:cc:dd:ee:ff`) or return to `auto` (restarts) |
| `wifi ip <ip> [mask] [gw] \| dhcp` | Set and save a static IPv4 address (omitted mask/gw inherit current values) or switch to DHCP (restarts) |
| `wifi txpower <2-20\|auto>` | Pin and save max Wi-Fi TX power in dBm, or enable automatic close-range backoff (`20 -> 14 -> 11 -> 8 dBm`, saves settled level) |
| `amp` | GPA-100 link status, PTT delay statistics and poll counters |
| `amp ptt reset` | Clear the PTT delay statistics |
| `amp debug on\|off` | Log every received CI-V frame as `GPA-100 BLE RX:` (default off, not saved) |
| `amp probe` | Send about 60 read-only CI-V queries (0.3 s apart) and log any reply, to find what the amp answers |
| `amp civ HEX` | Send one CI-V frame from the hex command bytes, e.g. `amp civ 1C0100` sends `FE FE E0 A4 1C 00 FD`; unvetted, can change amp state |
| `amp pttmode off\|on\|vhf\|hf` | Bluetooth CI-V PTT to the amp only (not the GPIO PTT output): never, always, VHF only (at or above 50 MHz) or HF only (default); saved in flash |
| `amp freq HZ` | Send a test frequency to the amplifier |
| `amp scan` | Start a non-blocking 8 s BLE scan (does not stall TCI PTT) |
| `amp scan list` | Show numbered BLE devices from the last scan; GPA-100s marked `*` |
| `amp addr [NUMBER \| AA:BB:CC:DD:EE:FF]` | Show or select (and save) the amp to connect to |
| `dim [0-255]` | LED / LCD backlight brightness (saved to flash) |
| `ledtest` | Light each LED in turn (non-blocking) |
| `tuner enable` / `tuner disable` | Enable or disable the tune feature (saved to flash, default disabled; `rt11` still works as an alias) |
| `tuner` | Tune feature and tuner link state |
| `tuner tune` / `bypass` / `abort` | Bench control of the tuner (feature must be enabled) |
| `power on/off`, `ptt on/off`, `rf FWD REV`, `tune`, `done ok/fail`, `reset` | Simulator controls |

When the tune feature is disabled, TCI `tune` events are ignored and the tuner pins
are not driven. Enter `antenna` to inspect the frequency-based switch selection.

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

The default reserved map includes I2C 8/9. Unused button/encoder reservations
default to `-1`, releasing GPIOs 10-14 for antenna outputs and GPIO17 for other
uses. Any reserved-pin macro can be
set to `-1` when that peripheral is unused. Antenna-switch GPIOs must not overlap
the LED/tuner pins or other active reserved inputs.

## AtomS3 display

The `atoms3` environment targets the M5Stack AtomS3 (ESP32-S3, 128x128 color LCD, native
USB). The LCD replaces the status LEDs; the antenna-switch, tuner hardware and LED code
are compiled out. Wi-Fi, TCI, BLE, web and console work as on the prototype. The Grove
pins (G1/G2) are unused and reserved for I2C. The `dim` command sets the LCD backlight
(default 128). Press the screen (button) to change pages. Set the TCI target with
`tci HOST PORT`. The amp accepts only one BLE connection, so power down any other
bridge first.

Main page: TCI and AMP status chips (green = up, yellow = connecting, red = no Wi-Fi,
grey = BLE disabled), the frequency (MHz, or GHz from 1 GHz up), the ham band name,
the amp PTT mode ("AMP PTT: HF ONLY" etc., orange when PTT is withheld at the current
frequency, green otherwise), and an RX / TX / TUNE /
FAULT bar. Details page: IP, RSSI, TCI and AMP state, and the worst key-down (Dn) and
key-up (Up) PTT delay with counts.

<img src="docs/atoms3-main-2m.jpg" width="220" alt="AtomS3 main page, 2 m">
<img src="docs/atoms3-main-23cm.jpg" width="220" alt="AtomS3 main page, 23 cm">
<img src="docs/atoms3-details.jpg" width="220" alt="AtomS3 details page">

## Web pages

The built-in web server (trusted LAN only, password protected) has a status page with a
command box, a controls page with a button for every console command (defaults marked,
active options highlighted light blue), and the antenna switch settings.

<img width="1035" height="653" alt="image" src="https://github.com/user-attachments/assets/6fe2a9c7-5d97-4ae8-b4cd-f1fedb8e1d91" />

<img width="558" height="757" alt="image" src="https://github.com/user-attachments/assets/355eb636-0556-4ac8-a429-ce3404f1c370" />

<img width="630" height="822" alt="image" src="https://github.com/user-attachments/assets/c7977c13-0291-4a77-b056-8b2dc830a3e1" />


## Prototype LEDs

These are the `PROTOTYPE` assignments from the IC-905 band decoder's `LED_Control.h`.
LEDs are active-high with PWM dimming (`dim`). With tune enabled, the 10G LED
mirrors the tuner's 1.5 SWR line.

| Original label | GPIO | Indication when lit |
|---|---:|---|
| 144 | 35 | Switch 1 selects amplifier (simulated) |
| 430 | 37 | Switch 2 selects amplifier (simulated) |
| 1200 | 39 | Unused (always off) |
| 2300 | 41 | Unused (always off) |
| 5600 | 2 | Tuning or waiting for RF quiet (simulated) |
| 10G | 42 | Simulated RF present, or tuner 1.5 SWR |
| Power | 40 | Link status: solid = TCI and GPA-100 BLE up, slow blink = TCI only, fast blink = BLE only, off = neither; also lit when the simulated RT-11 power is on |
| PTT input | 47 | Red: solid while TCI is transmitting or tuning (trx 0), flashing on a fault |

Physical order, left to right: red Fault (47), blue 144, 430, 1200, 2300, 5600, 10G
(35, 37, 39, 41, 2, 42), green Power (40). The LEDs show commands, not physical
positions.

## Tests

The platform-independent logic can be built and run with a host C++ compiler:

```
g++ -std=c++17 -static -Iinclude test/gpa100_civ_test.cpp src/gpa100_civ.cpp -o civ_test
g++ -std=c++17 -static -Iinclude test/antenna_switch_test.cpp src/antenna_switch.cpp -o antenna_switch_test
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
| M5Unified 0.2.11 and M5GFX 0.3.0 (M5Stack) | AtomS3 LCD and button (AtomS3 build only; downloaded by PlatformIO) | MIT | https://github.com/m5stack/M5Unified and https://github.com/m5stack/M5GFX |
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

The arduinoWebSockets and NimBLE-Arduino libraries are vendored in `lib/` with their
license files. M5Unified 0.2.11 and M5GFX 0.3.0 (M5Stack, MIT; the AtomS3 build only)
are not stored here; PlatformIO downloads them at build time per `platformio.ini`,
as it does the arduino-esp32 core and ESP-IDF. If you distribute firmware binaries,
preserve these notices, include the license texts, and provide the corresponding source
(and, for the LGPL components, the means to relink: this repository's source and
`platformio.ini` meet that). Check each project's own `LICENSE` file for the
authoritative terms.

