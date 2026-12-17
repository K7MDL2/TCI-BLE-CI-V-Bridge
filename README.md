<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# TCI-BLE-CI-V-Bridge

**TCI-BLE-CI-V-Bridge** is a compact, radio-independent **ESP32-S3** bridge that follows your SDR software over **TCI (Transceiver Control Interface)** and automates shack accessories over **Bluetooth LE (BLE)**, **websockets** and **GPIO** — no serial or PTT cables required between your PC and amplifier and (optional) tuner.  GPIO is available for wired band decoder and PTT control.

Supported Hardware:
- Amplifiers - Xiegu GPA-100 via BT
- Tuners ATR-1000 auto-tuner via websocket.  https://antuner.com/product.php#ATR-1000  
   Code exists for LDG RT-11 remote tuner (no memories) but has not been tested and is not used.

If you use the GPIO and appropriate buffering, this can also do antenna and/or transverter switching and wired PTT (PTT breakout) for each band.  There are up to 3 transceiver connections possible, selected on the console, web page, or the AtomS3 pushbutton screen.  This is handy if you are running a SDR app on multiple computers and the SDR (or a networked radio like the IC-705 controlled with sdroxide app) is network connected.  If you have an RF switch (maybe controlled by the GPIO) you can also share the amplifier with multiple radios. A future change could have band patterns per radio to better support multiple rigs and still select a HF antenna per band.

Seen here running on a M5stack AtomS3 connected by BT to the GPA-100 amp and TCI to my Linux computer.   My current setup is a Hermes Lite 2 (aka HL2) HF networked ARP SDR connected to the Xiegu GPA-100 amp via Bluetooth (BLE to be precise).  I only have 1 HF antenna shared by a manual RF switch on the output of the amp
````
SDR app -> TCI -> TCI-BLE_Bridge -> GPA-100 BT (PTT over BT and band following)

HL2 ANT port -> GPA-100 -> Ant Switch -> Antenna Tuner -> Antenna (RF flow)

HL2 RF1 and AuxRF (split IF) -> dual band VHF transverter -> VHF antennas (RF cables and wired PTT between the HL2 and transverters and the GPA-100)

(optional) HL2 IO board analog band voltage (Icom or Yaesu) -> GPA-100
````
The presence of the transverters in the above diagram highlights the band decoder capability. It can operate GPIO per band, and PTT over GPIO and/or BT.  In this case I have a PTT feature in the Bridge that blocks PTT to the GPA-100 when I am on VHF bands since the HF amp will be idle.

In the above example I could just wire PTT for VHF and HF bands HL2 IO Board and write custom firmware to operate PTT and select the transverters automatically, as well as send out analog voltage for the GPA-100 to track band changes.  This works fine for radios like the HL2.  For radios without programmable outputs, USB HID relays boards, or GPIO (RPi), or folks who cannot write such firmware, this can be a solution.

<img width="1482" height="723" alt="image" src="https://github.com/user-attachments/assets/6bedfd08-a433-4dd0-8ba8-bff1927f6664" />


---

## Purpose & Use Cases

- **Cable-free Xiegu GPA-100 HF amplifier and ATR-1000 Tuner band following & PTT**: Connects over BLE (CI-V) to a Xiegu GPA-100 RF amplifier, and over websockets to a ATR-1000 auto-tuner so it automatically tracks band changes (including split operation) and keys/unkeys directly from TCI.
- **Works with any TCI-capable SDR or radio bridge**: Tested with **SDRoxide**, **deskHPSDR**, and **Thetis**, and pairs naturally with [DigiBridge](https://github.com/K7MDL2/DigiBridge) for conventional analog/CAT radios.
- **HF + VHF/UHF/Transverter station automation**: Configurable `amp pttmode` (`hf`, `vhf`, `on`, `off`) lets the GPA-100 handle HF while a transverter or separate VHF/UHF path uses dedicated GPIO PTT and antenna-switch band outputs (up to 122 GHz).
- **Tiny footprint or full I/O**: Runs on a tiny **M5Stack AtomS3** (built-in color LCD showing live status — press the screen to cycle pages) for pure BLE control, or on an **ESP32-S3 DevKitC** with buffered GPIO outputs for coax antenna switches and optional tuner control.

---

## Key Features

- **Xiegu GPA-100 BLE (CI-V) Client**: Emulates an IC-705 CI-V controller (`0xE0`/`0xA4`) over BLE service `0xFFE0`/`0xFFE1`, with split-aware `tx_frequency` tracking, frequency-gated BLE PTT, PTT latency telemetry, non-blocking BLE scanning (`amp scan` / `amp scan list`), and stepped reconnect backoff that pauses during active TX.
- **ATR-1000 Antenna Tuner (websocket) Client**: Removes need for a PC client app to send band, frequency and/or memories to set the tuner L/C values per band.  This tuner does not today (as of 2.0 alpha firmware) sense RF.  It does accept voltages or other signals on the front panel ext jack for Icom, Yaesu and others.  I am using Yaesu model setting which reads the frequency sent over the network.  The tuner V2.0alpha (Dev 11, 2026) firmware does not appear to use the frequency or band data it receives to recall LC values, it seems to only use it to load cal tables for each band.  I assume this is a bug.  hene and if future firmware fixes it, it should just work and can turn off memory mode.  For now, Memory Mode must be enabled.  I tell the tuner to load a memory (stored LC values for a given frequency).  The memory frequency (also its label) closest to the radio's VFO frequency (received over TCI) is selected.  PTT to the amplifier is blocked until the tuner update is confirmed to prevent high power RF damage to the relays.
- **ATR-1000 bench tools**: See [host diagnostics](diagnostics/host/README.md) for memory backup and testing, and [protocol notes](docs/atr1000-web-protocol.md). Disable RF and amplifier keying before memory changes; these tools do not enforce RF-off.
- **Configurable Antenna Switch Outputs**: Split-aware frequency-to-output mapping (parallel or 4-bit encoded, up to 32 custom bands up to 122 GHz, per-line polarity) editable live via the Web UI.
- **Authenticated LAN Web UI**: Clean, mobile-friendly status, quick controls, and antenna-switch editor protected by HTTP Basic Auth with a random-salt 1000-round `SHA-256` hash in flash (fail-closed until configured via USB serial `web auth`).
- **Interactive Serial & TCP Console**: `>` prompt with echo/backspace, formatted `help` menu, `log [off|error|warn|tci|info]` verbosity presets, and non-blocking auth rate limiting.
- **Resilient Wi-Fi Configuration**: Persistent SSID/password, AP BSSID pinning (`wifi bssid`), static IPv4 or DHCP (`wifi ip`), and Wi-Fi TX power control with automatic close-range backoff (`wifi txpower <2-20|auto>`).
- **Three Saved TCI Servers**: Persistent, most-recent-first server history selectable by console, web controls, or AtomS3 long press, with connection-result flashes and responsive button handling independent of network waits.
- **Optional RT-11 Tuner Control (In Development)**: Off by default (`tuner enable`); currently targets LDG RT-11 DB-9 tune/bypass signaling.  This is on hold in favor of development for the ATR-1000.

---

## Supported Hardware & Status

| Feature / Hardware | Status | Notes |
| --- | --- | --- |
| **TCI client** (SDRoxide, deskHPSDR, Thetis) | **Working** | Follows VFO, `tx_frequency`, `trx`, and `tune`; ~9 s dead-link unkey |
| **Xiegu GPA-100 BLE band & PTT** | **Working** | Verified with deskHPSDR & SDRoxide; ~6 ms avg / 10 ms worst BLE write |
| **ESP32-S3 DevKitC & M5Stack AtomS3** | **Working** | AtomS3 uses built-in LCD; DevKitC supports status LEDs and buffered GPIOs |
| **Web UI & Serial/TCP Console** | **Working** | Salted SHA-256 login (USB-serial setup), live status, controls, and log levels |
| **Antenna switch outputs & Web editor** | **Working** | Selected outputs hardware-tested; check external 3.3 V driver wiring before use |
| **ATR-1000 tuner control (websockets)** | **Working** | Optional, disabled by default.  Uses memory mode only as of Dec 11, 2026 firmware v2.0alpha |
| **LDG RT-11 tuner control (DB-9)** | **In dev (off)** | Optional, disabled by default; simulation + bench code only |
| **FWD/REV power ADC & SWR protection** | **Planned** | Not yet implemented |

Everything except RT-11 tuning is ready for daily use. The **RT-11 tune feature is disabled by
default** (`tuner enable` to opt in, saved in flash). Do not rely on tuner simulation
code for RF protection, and always use external drivers on ESP32 3.3 V GPIOs.

## Quick Start: Build, Flash, and First-Time Setup

### Build and Flash (PlatformIO)

Use PlatformIO from the repository root:

- **ESP32-S3 DevKitC (`prototype`)**:

  ```bash
  pio run -e prototype -t upload
  ```

- **M5Stack AtomS3 (`atoms3`)**:

  ```bash
  pio run -e atoms3 -t upload --upload-port COMx
  ```

Flashing replaces the board's existing firmware. The `prototype` board uses a
USB-UART console (`115200` baud) and a native USB port; the AtomS3 uses native
USB-Serial/JTAG (`115200` baud).

### Prebuilt AtomS3 Firmware

Each GitHub release provides `atoms3-vX.Y-factory.bin` (bootloader, partition
table, and app in one image) for the M5Stack AtomS3 — no toolchain required:

Latest: [v1.5.1](https://github.com/K7MDL2/TCI-BLE-CI-V-Bridge/releases/tag/v1.5.1).

```bash
python -m esptool --chip esp32s3 --port COMx write_flash 0x0 atoms3-v1.5.1-factory.bin
```

`atoms3-vX.Y-app.bin` is the application alone (offset `0x10000`) for updating a
board that already runs this firmware while preserving saved flash settings.

### First-Time Configuration & Login Security

Connect over USB serial (`115200` baud) and run:

```text
wifi set SSID PASSWORD
web auth USER PASSWORD
tci HOST PORT
amp scan
amp scan list
amp addr NUMBER
atr host IP_ADDRESS
atr enable
```
Use the atr commands only if you have a ATR-1000 tuner.

- **Salted SHA-256 Login (No Default Password)**: The web UI and TCP console are
  protected by a custom username (`1–32` chars, no `:`) and password (`6–63` chars,
  no spaces) stored in flash as a random 16-byte salt and 1000-round `SHA-256`
  hash (never plaintext). Until configured via USB serial `web auth`, the web UI
  returns `403 Forbidden` and TCP `login` is locked.
- **USB Serial Only for Auth Changes**: `web auth` and `web clear` are deliberately
  refused over HTTP and TCP so physical access is required to set or reset
  credentials.
- **Non-Blocking Rate Limiting**: Failed web or TCP login attempts trigger a
  non-blocking 1 s cooldown (`429 Too Many Requests` on HTTP) so TCI PTT handling
  is never stalled.
- **Recovery without USB Serial**: Erase flash (`pio run -e prototype -t erase`)
  and reflash (clears all saved settings).
- **Network Safety**: HTTP Basic Auth and raw TCP are unencrypted on the wire —
  keep the board on a trusted LAN.

---

## Web UI & Console Commands

### Web Pages (`http://<board IP>/`)

Set `WEB_ENABLED 1`, configure credentials on USB serial (`web auth USER PASSWORD`),
and open `http://<board IP>/` in a browser on your LAN. The UI provides:

- **Status (`/`)**: Auto-refreshing status (every 3 s), one-click status/command
  buttons (`Status`, `Wi-Fi`, `TCI`, `Amp`, `Antenna`, `Tuner`, `Log Level`, `Help`),
  and a console command box.
- **Controls (`/control`)**: One-click buttons and forms for TCI, Wi-Fi (TX power,
  BSSID pinning, static IP/DHCP), GPA-100 BLE (non-blocking scan, results, address,
  PTT mode, probe, CI-V), tuners, simulator, and LEDs (defaults highlighted in green,
  active states highlighted in light blue).
- **Antenna Switch (`/antenna`)**: Interactive band table and per-line GPIO
  polarity editor.

<img width="687" height="407" alt="image" src="https://github.com/user-attachments/assets/fe15a50c-026c-4952-977b-c5dbec818f2b" />

<img width="371" height="678" alt="image" src="https://github.com/user-attachments/assets/d8fea14b-2d47-4284-b716-ea9088bcfe3f" />

<img width="422" height="551" alt="image" src="https://github.com/user-attachments/assets/836f238a-139c-446a-a1f4-0f1c06298efd" />

### Serial & TCP Console

Available on USB serial (with a `>` prompt, character echo, and backspace) and, if
`SIM_TCP_ENABLED 1` is set, on raw TCP port `SIM_TCP_PORT` (default `7373`, one
client at a time, unlocked with `login PASSWORD`). Use `log off` or `log error` to
keep periodic logs from scrolling menus off screen.

| Command | Action |
| --- | --- |
| `help` / `?`, `status` | Formatted help menu and simulator/system status |
| `log [off\|error\|warn\|tci\|info]` | Show or set console log output (default `info`; `off`/`error` stop scrolling). The level is saved and persists across reboots |
| `reboot` | Restart the device |
| `antenna` | Show the current frequency-to-output selection |
| `login PASSWORD` | Unlock a TCP console session |
| `web` | Show Web UI login status (configured username or locked) |
| `web auth USER PASSWORD` | Set initial Web UI/TCP username and password or reset password (USB serial only; stored as salted SHA-256 hash) |
| `web clear` | Erase stored Web UI/TCP login credentials and lock web access (USB serial only) |
| `tci [HOST PORT]` | Show or set the TCI server (saved to flash; typical ports: SDRoxide/deskHPSDR `40005`, Thetis `40002`, DigiBridge `50001`). Remembers the last 3 unique host:port combinations, most recent first |
| `tci list` | Show the saved servers mapped to slots 1-3, with the active target marked |
| `tci 1\|2\|3` | Select a saved server, make it active, and reconnect using the existing Wi-Fi settings; moves it to slot 1 |
| `tci name NUMBER NAME` | Set and save a rig name for slot 1-3 without reconnecting. Names allow spaces, max 10 printable ASCII characters (no `\|`); e.g. `tci name 1 Hermes HL2` |
| `wifi [set SSID PASSWORD \| clear]` | Show Wi-Fi SSID/BSSID/RSSI/IP/TX power, or save/clear credentials (USB serial only; reconnects live without rebooting) |
| `wifi bssid <mac\|auto>` | Pin and save a specific AP BSSID (`aa:bb:cc:dd:ee:ff`) or return to `auto` (reconnects live) |
| `wifi ip <ip> [mask] [gw] \| dhcp` | Set and save a static IPv4 address (omitted mask/gw inherit current values) or switch to DHCP (reconnects live) |
| `wifi txpower <2-20\|auto>` | Pin and save max Wi-Fi TX power in dBm, or enable automatic close-range backoff (`20 -> 14 -> 11 -> 8 dBm`, saves settled level) |
| `amp` | GPA-100 link status, PTT delay statistics, and poll counters |
| `amp ptt reset` | Clear the PTT delay statistics |
| `amp debug on\|off` | Log every received CI-V frame as `GPA-100 BLE RX:` (default off, not saved) |
| `amp probe` | Send ~60 read-only CI-V queries (0.3 s apart) and log replies |
| `amp civ HEX` | Send one CI-V frame from hex command bytes (e.g., `amp civ 1C0100` sends `FE FE E0 A4 1C 00 FD`) |
| `amp pttmode off\|on\|vhf\|hf` | Gate BLE CI-V PTT to the amp (does not affect GPIO PTT): never, always, VHF only (`>= 50 MHz`), or HF only (default); saved in flash |
| `amp freq HZ` | Send a test frequency to the amplifier |
| `amp scan` | Start a non-blocking 8 s BLE scan (does not stall TCI PTT) |
| `amp scan list` | Show numbered BLE devices from the last scan; GPA-100s marked `*` |
| `amp addr [NUMBER \| AA:BB:CC:DD:EE:FF]` | Show or select (and save) the amp BLE address |
| `atr host HOST` | Set the IP address for an ATR-1000 Tuner (saved to flash) |
| `atr mode memory` | Use predefined tuner memories to recall Tuner L/C value pairs (saved to flash) |
| `atr mode frequency` | Use radio VFO frequency sent to the Tuner so it recalls Tuner L/C value pairs (saved to flash) |
| `atr enable` | Enable ATR-1000 Tuner control features (saved to flash) |
| `atr disable` | Disable ATR-1000 Tuner control features (saved to flash) |
| `atr clear-bypass` | Forget saved bypass recovery; Tuner must be disabled and tuner is not changed (saved to flash) |
| `dim [0-255]` | LED / LCD backlight brightness (saved to flash) |
| `ledtest` | Light each LED in turn (non-blocking, prototype only) |
| `tuner` / `tuner enable` / `tuner disable` | Show or enable/disable the tuner feature (default disabled; `rt11` works as an alias) |
| `tuner tune` / `bypass` / `abort` | Bench control of the tuner (requires `tuner enable`) |
| `power on/off`, `ptt on/off`, `rf FWD REV`, `tune`, `done ok/fail`, `reset` | Simulator controls |

---

## Troubleshooting

### Mesh Wi-Fi Drops or High PTT Latency (`wifi bssid`)

If `wifi` shows weaker-than-expected RSSI or the board associates with a distant
mesh satellite instead of your nearest 2.4 GHz access point:

1. Run `wifi` to inspect the current `BSSID`, `RSSI`, and `IP`.
2. Pin the board to your nearest 2.4 GHz AP's BSSID (saved in flash across reboots):

   ```text
   wifi bssid aa:bb:cc:dd:ee:ff
   ```

3. For best results on mesh routers, also disable mesh steering for the board's MAC
   address and pin it to the nearby 2.4 GHz node in your router UI.
4. To return to automatic AP selection:

   ```text
   wifi bssid auto
   ```

### Wi-Fi TX Power Control & Automatic Backoff (`wifi txpower`)

Operating very close to an AP or on a tight USB 5 V rail at `20 dBm` can cause
Wi-Fi retries or TCI disconnects:

- **Automatic mode (default)**: `wifi txpower auto` steps max Wi-Fi TX power down
  along `20 -> 14 -> 11 -> 8 dBm` if Wi-Fi/TCI link drops occur at strong signal
  (`RSSI >= -65 dBm`). Once a lower level settles cleanly, it is saved in flash for
  future boots; if RSSI later drops (`<= -70 dBm`), it steps back up.
- **Re-run auto discovery**: Run `wifi txpower auto` to clear the saved level and
  start fresh at `20 dBm`.
- **Manual override**: Run `wifi txpower 11` (or any integer `2`–`20` dBm) to pin
  and save a fixed TX ceiling.

### Keeping a Stable Web UI Address (`wifi ip`)

If DHCP changes the board's IP address across reboots, assign a static IPv4 address
(omitted netmask/gateway inherit the current active values):

```text
wifi ip 192.168.2.55
```

Switch back to DHCP at any time with `wifi ip dhcp`.

### Web UI Returns `403 Forbidden`

The web UI is locked by default until login credentials are set on the USB serial
console. Connect over USB serial (`115200` baud) and run `web auth USER PASSWORD`.

### GPA-100 Not Found During `amp scan`

A GPA-100 only advertises over BLE when no other client is connected. Close any
phone/PC app or power down any other bridge connected to the amp, then run
`amp scan`, wait ~8 s, and run `amp scan list`.

### ESP32-S3 Wi-Fi + BLE Coexistence

ESP-IDF requires Wi-Fi modem sleep (`WIFI_PS_MIN_MODEM`) whenever both Wi-Fi and
BLE are enabled on the ESP32-S3's shared 2.4 GHz radio. The firmware keeps modem
sleep enabled automatically when `GPA100_BLE_ENABLED=1` and disables it only in
non-BLE builds. When the GPA-100 is off, BLE reconnects automatically back off
(`1 s -> 5 s -> 15 s`) and pause during active TX to protect Wi-Fi/TCI latency.

---

## Hardware & Feature Details

### GPA-100 Amplifier Band & PTT Following (BLE / CI-V)

The GPA-100 is a Bluetooth LE serial bridge (service `0xFFE0`, characteristic
`0xFFE1`). The ESP32 connects to it as the BLE client and answers the amplifier's
CI-V polls as if it were an IC-705 (address `0xA4`, controller `0xE0`):

- `03` (read frequency) is answered with the current TCI TX frequency.
- `1C 00` (transmit status) is answered with the current PTT state.
- A frequency frame is also sent whenever the TCI frequency changes.
- When TCI reports transmit or tune on transceiver 0, a CI-V PTT frame (`1C 00 01`
  or `1C 00 00` on release) is sent, so the amplifier needs no PTT cable.
- `amp pttmode off|on|vhf|hf` chooses which frequencies send CI-V PTT over BLE
  (default `hf`, below `GPA100_PTT_MAX_HZ` = 50 MHz; GPIO PTT always follows TCI).
- Observed BLE write delays (12 key cycles on a GPA-100): key-down ~6 ms avg /
  10 ms worst; key-up ~5 ms avg / 10 ms worst (excluding amplifier relay time).
  Start with at least **50 ms** PTT lead and **50 ms** PTT hang in your SDR and
  verify on your own setup with `amp ptt reset` -> operate -> `amp`.

Setup on the GPA-100: enable **Auto** band and select **BT** as the band source
(not analog voltage). The bridge omits the WebSocket `Origin` header (native
client, compatible with SDRoxide 1.8.1+), follows split-aware `tx_frequency`
(falling back to VFO A), and unkeys on TCI disconnect or heartbeat timeout (~9 s).

### Antenna Switch Outputs

The optional antenna-switch feature maps the split-aware TCI transmit frequency to
user-editable frequency ranges and drives an external switch controller. ESP32
GPIOs are 3.3 V logic and must not drive relay coils or unknown switch inputs
directly.

<img width="682" height="758" alt="Antenna switch configuration" src="https://github.com/user-attachments/assets/a1885df5-efef-4b91-92f3-80dd25509a5a" />

- **Parallel mode**: up to six GPIOs are band outputs (`1`–`5` by default, or `6`
  via `ANTENNA_SWITCH_BAND_LINE_COUNT`); exactly one is active for a matched band.
- **Encoded 4-bit mode**: the first four GPIOs output a configurable `0`–`15`
  pattern (decimal or hex, e.g., `10` or `0xA`) for an external band decoder.
- **Dedicated PTT GPIO** (`GPIO18` by default) follows TCI transmit state
  regardless of frequency; band outputs stay selected in receive and go inactive
  on boot, TCI disconnect, or unmatched frequency.
- Default 5-line prototype assignment: `GPIO10`–`GPIO14` (band outputs) and
  `GPIO18` (PTT), configurable via `ANTENNA_SWITCH_PIN_0`..`_6`.

### AtomS3 Display

The `atoms3` environment targets the M5Stack AtomS3 (ESP32-S3, 128x128 color LCD,
native USB). The LCD replaces the status LEDs; antenna-switch, tuner hardware, and
LED code are compiled out. Grove pins (`G1`/`G2`) remain free for I2C. Use `dim`
for backlight brightness (default `128`). Short taps cycle through five pages
on release, with an immediate redraw:

- **Main page**: Taller TCI and AMP status chips, with the active rig name below
  the TCI label, frequency (MHz / GHz), ham band name, and a compact RX/TX/TUNE/FAULT bar.
- **Details page**: IP, RSSI, TCI and AMP state, and worst key-down (`Dn`) /
  key-up (`Up`) PTT delays with counts.
- **TCI server pages 1-3**: One page for each saved server's address and port
  (or an empty-slot message), with its rig name above the address and the AMP PTT
  mode (orange normally, red when withheld). Hold the screen for 0.8 seconds from button-down
  to select that server without waiting for release. The target and history are
  saved; Wi-Fi settings are unchanged.
  Connection progress is shown. Success flashes the background green with
  **Connected** for 0.6 seconds, then shows server details for 1.2 seconds before
  returning to the main page (not while the button is still held).
  Failure flashes red with **Connection Failed** for 0.6 seconds, then stays on
  the server page with the failure reason. A connection attempt times out after
  20 seconds; connection retries continue in the background, but the failure
  page remains until you hold to retry or click to leave.
  If Wi-Fi is down, the page shows the reason (or disconnect reason code)
  and ignores long presses.

Button polling and display updates run in a dedicated task so network waits do
not cause missed taps or stretch the result flashes. Server changes are still
applied by the main control task.

The same numbered history is available in the web Controls page's **TCI server**
section: use **Show recent** to see the address:port mapping, then **Select**
with a number from 1 to 3. Selecting or entering a server moves it to slot 1;
entering a fourth unique server drops the oldest. Existing saved TCI settings
are retained as the first entry when upgrading.
Use **Name rig** or `tci name NUMBER NAME` to assign a persistent name of up to
10 characters. Custom names follow their server when the history reorders.
Entries without a custom name show **Rig #1**, **Rig #2**, or **Rig #3**
according to their current slot. Console and web lists show the name before the
address and port.

In receive, connected to a TCI server (the app controlling the radio) and to the GPA-100 amp on the 30M band
<img width="2016" height="1134" alt="20261208_181711" src="https://github.com/user-attachments/assets/8968324a-4dab-4700-b985-d3d9146e82fa" />

In transmit on the 2M Band.  PTT to the amp via BT or GPIO is blocked if VHF Blocked option is enabled.
<img width="2016" height="1134" alt="20261208_181800" src="https://github.com/user-attachments/assets/740b7b44-d757-4404-a631-078c36508d18" />

The AtomS3 LCD screen is also a push button.  Tap it to cycle through the screens.  The ESP32-S3-DevKitC-1 board uses LEDs.  The screen is far more user friendly and still very low cost, especially if you do not need GPIO though the AtomS3 does have a few GPIO lines on the back.

Connection details
<img width="2016" height="1134" alt="20261208_181844" src="https://github.com/user-attachments/assets/600d110f-b079-45c6-9c5e-2117f2a4aff1" />

Rig names are customizable up to 10 characters.  Here the 1st TCI server is my Linux machine
<img width="2016" height="1134" alt="20261208_181917" src="https://github.com/user-attachments/assets/e1afec07-3193-40a2-b69b-e4358fe382e0" />

2nd TCI server is my Windows 11 machine
<img width="2016" height="1134" alt="20261208_181926" src="https://github.com/user-attachments/assets/a362e306-047a-43e3-94ac-26aa5c67b5a1" />

The 3rd possible TCI server is not yet configured here
<img width="2016" height="1134" alt="20261208_181943" src="https://github.com/user-attachments/assets/bfa50f7a-f678-4db3-a917-4a8b5977fad0" />


### Prototype LEDs

Active-high with PWM dimming (`dim`). With tune enabled, the `10G` LED mirrors the
tuner's `1.5 SWR` line.

| Original label | GPIO | Indication when lit |
| --- | ---: | --- |
| 144 | 35 | Switch 1 selects amplifier (simulated) |
| 430 | 37 | Switch 2 selects amplifier (simulated) |
| 1200 | 39 | Unused (always off) |
| 2300 | 41 | Unused (always off) |
| 5600 | 2 | Tuning or waiting for RF quiet (simulated) |
| 10G | 42 | Simulated RF present, or tuner 1.5 SWR |
| Power | 40 | Link status: solid = TCI + BLE up, slow blink = TCI only, fast blink = BLE only, off = neither |
| PTT input | 47 | Red: solid while TCI is transmitting or tuning (`trx 0`), flashing on fault |

### RT-11 Tuner Wiring (Development)

LDG RT-11 DB-9: `1` +12 V, `2` Bypass (momentary ground), `3` Tune (momentary
ground, never hold low), `4` Auto/Semi, `5` Tune LED, `6` 1.5 LED, `7` radio out
(leave open), `8` and `9` ground.

- `GPIO15` (`TUNER_PIN_BYPASS`) and `GPIO16` (`TUNER_PIN_TUNE`) drive ULN2803A
  inputs for DB-9 pins 2 and 3.
- DB-9 pins 5 and 6 (5 V open circuit) drive ULN2803A inputs read on `GPIO6` and
  `GPIO7` with internal pullups (active low).
- Future 2.5:1 SWR and 100 W protection will use buffered ADC1 reads (`GPIO4`/`GPIO5`,
  reserved, not yet implemented).

### Compile-Time Configuration (`include/config.local.h`)

Copy `include/config.local.example.h` to `include/config.local.h` (gitignored;
overrides `-D` build flags):

| Define | Meaning |
| --- | --- |
| `SIM_WIFI_SSID` / `SIM_WIFI_PASSWORD` | Leave blank (default). Provision Wi-Fi via USB serial `wifi set SSID PASSWORD` |
| `SIM_TCP_ENABLED` / `SIM_TCP_PORT` | `1` for raw TCP console (default port `7373`, login protected) |
| `WEB_ENABLED` / `WEB_PORT` | `1` for HTTP web UI (default port `80`, HTTP Basic Auth protected) |
| `GPA100_BLE_ENABLED` / `GPA100_BLE_ADDR` | Enable GPA-100 BLE client and default target address |
| `GPA100_PTT_MAX_HZ` | Frequency ceiling (Hz) for `hf`/`vhf` BLE PTT gating (default `50000000`; `0` = always) |
| `TUNER_HW_ENABLED` / `TUNER_OUT_VIA_DRIVER` | Build LDG RT-11 DB-9 interface (`1` = ULN2803A driver, still requires `tuner enable`) |
| `ANTENNA_SWITCH_ENABLED` / `ANTENNA_SWITCH_BAND_LINE_COUNT` | Enable antenna-switch GPIOs (`5` parallel lines default, max `6`) |
| `ANTENNA_SWITCH_PIN_0` .. `_6` | Band-output GPIOs (`_0`..`_5`) and dedicated PTT GPIO (`_6`) |
| `PIN_RESERVED_xxxx` | Reserve GPIOs from antenna-switch use (`-1` releases a reservation) |

---

## Host Unit Tests

Platform-independent logic can be built and run with a host C++ compiler:

```bash
g++ -std=c++17 -static -Iinclude test/gpa100_civ_test.cpp src/gpa100_civ.cpp -o civ_test
g++ -std=c++17 -static -Iinclude test/antenna_switch_test.cpp src/antenna_switch.cpp -o antenna_switch_test
g++ -std=c++17 -I include src/tuner_link.cpp test/tuner_link_test.cpp -o tuner_link_test
g++ -std=c++11 -I include src/simulator.cpp test/simulator_test.cpp -o simulator_test
```

---

## License and Attributions

This project is licensed under **GPL-3.0-or-later**; see [LICENSE](LICENSE).
Third-party components and their licenses:

| Component | Use | License | Source |
| --- | --- | --- | --- |
| **TCI client (`lib/tci`)** | TCI protocol client adapted for ESP32 by VK6NX (TCI spec by Expert Electronics) | GPL-3.0-or-later *(TCI spec: MIT)* | [ExpertSDR3/TCI](https://github.com/ExpertSDR3/TCI) (`lib/tci/licenses/GPL-3.0.txt`) |
| **arduinoWebSockets 2.7.3** (Markus Sattler) | WebSocket transport for TCI | LGPL-2.1 | [Links2004/arduinoWebSockets](https://github.com/Links2004/arduinoWebSockets) |
| **NimBLE-Arduino 1.4.3** (h2zero) | BLE client for GPA-100 (bundles Apache Mynewt NimBLE) | Apache-2.0 | [h2zero/NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino) / [apache/mynewt-nimble](https://github.com/apache/mynewt-nimble) |
| **M5Unified 0.2.11 & M5GFX 0.3.0** (M5Stack) | AtomS3 LCD and button (`atoms3` build only) | MIT | [m5stack/M5Unified](https://github.com/m5stack/M5Unified) / [m5stack/M5GFX](https://github.com/m5stack/M5GFX) |
| **arduino-esp32 core** (Espressif) | Arduino framework (`WiFi`, `WebServer`, `Preferences`) | LGPL-2.1 | [espressif/arduino-esp32](https://github.com/espressif/arduino-esp32) |
| **ESP-IDF** (Espressif) | Underlying SDK, crypto, and drivers | Apache-2.0 | [espressif/esp-idf](https://github.com/espressif/esp-idf) |
| **PlatformIO `espressif32` 6.12.0** | Build platform and toolchain packaging (not in firmware) | Apache-2.0 | [platformio/platform-espressif32](https://github.com/platformio/platform-espressif32) |

Prototype LED pin assignments and the IC-705 BLE service layout were referenced
from K7MDL2's own IC-905 band decoder and IC-705 BLE example projects (CC0 1.0).
The GPA-100 CI-V frame layout was taken from the Xiegu GPA-100 Bluetooth control
program. The [HB9DUT](https://github.com/HB9DUT) AH-4 tuner controller and LDG's
published documentation were read for design notes only; no code from them is
included. LDG, Xiegu, Icom, Expert Electronics, deskHPSDR, Thetis, and SDROxide
are trademarks of their respective owners.

`arduinoWebSockets` and `NimBLE-Arduino` are vendored in `lib/` with their license
files; `M5Unified` and `M5GFX` are downloaded at build time per `platformio.ini`.
If distributing firmware binaries, preserve these notices, include the license
texts, and provide corresponding source (and relinking means for LGPL components).
