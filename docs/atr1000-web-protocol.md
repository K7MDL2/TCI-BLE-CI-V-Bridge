# ATR-1000 web interface: preliminary protocol notes

These notes describe the ATR-1000 page served by the tuner at the time of
inspection. Command mappings are derived from that page's JavaScript, not
from a capture of the phone's actions. Memory selection and bypass/restore
have also been tested separately; other state-changing commands remain
unverified. Firmware versions may differ.

A two-minute capture on the PC, filtered to the phone and tuner, received no
packets while the phone was operated. A switched network may not forward
their unicast traffic to the PC. To verify the actual phone exchange, capture
at an endpoint or use a mirrored switch port. Avoid recording unrelated
traffic or sharing credentials.

## Transport

For the local HTTP page, connect a binary WebSocket to
`ws://192.168.2.52:60001/`. The page sends one binary WebSocket message per
command:

```text
FF command payload_length [payload bytes...]
```

All examples below are hexadecimal bytes, not text. The page also supports
an HTTPS proxy at `wss://<page-host>/ws` and optional token authentication;
those paths were not tested. On a local connection the page requests sync
with `FF 01 00`, followed by the memory list and status.

**Safety:** selecting memories or antennas, changing relays, tuning and
saving can change the RF path or persistent settings. Do not send these
commands while transmitting unless the equipment is set up safely. A sent
WebSocket frame alone does not confirm that an operation succeeded.

### Operator-reported tuning constraints

The operator reports that Auto and Fine cause a tune on the next
transmission, intended for 0-20 W. More than 20 W during tuning can arc and
damage the tuner relays. The GPA-100 can also trip at SWR greater than 3.0
when keyed, regardless of power level.

The operator reports that the radios driving this station's amplifier cannot
exceed 10 W; amplifier output can still exceed the tuner's tuning limit.
Switching tuner or amplifier paths must not occur under RF. The operator
states that the amplifier is effectively bypassed when its PTT is not keyed.
Phase 2 will need to ensure that the amplifier is actually unkeyed during
tuning; sending a command alone does not confirm its physical state.

For phase 1, the operator will prepare frequency-labeled memories with
appropriate relay settings and handle manual-trigger mode and safe station
operation. The current 20-memory test uses two memories per HF band;
other antennas may need a different number. The diagnostic should discover the
tuner-reported count and select an existing memory without setting tuner
mode, initiating a tune, writing memories, or controlling the amplifier.
The exact command and readback for manual-trigger mode remain unverified.
An explicit initialization command may assign frequency names on the current
antenna while preserving each memory's L/C and topology. A separate test
reset may clear and populate M1-M20 on the operator-selected `Antenna2`.
The available memory write command carries the complete record, so even a
name-only update must send the existing L/C and topology unchanged.
The current initialization diagnostic creates the 20-entry test layout
only; generalizing initialization and selection for more than two
memories per band remains future work.

The TCI bridge also bypasses outside its configured band ranges
and restores the previous bypass/tuned state when returning. It checks TCI
receive state and a recent zero-power report before relay changes; these
network checks are not a physical interlock. With more than two memories per
band, that bridge selects the nearest frequency label.

## Controls

| Requested function | Page behavior / binary message |
| --- | --- |
| Tune / tuned | `FF 03 01 01` selects the button labeled **Tuned**; it is paired with Bypass. This mapping alone does not establish that it starts an automatic tuning cycle. |
| Fine Tune | `FF 04 01 03` selects the **Fine** tuning mode. Whether this immediately initiates a tuning cycle is unverified. |
| Bypass | `FF 03 01 00` bypasses; `FF 03 01 01` restores the tuned path. The UI accepts a four-byte `03` report, but the tested tuner did not return one in response to a read or sync request. |
| Activate memory 1-30 | `FF 08 01 NN`, where `NN` is the **one-based** slot number in hex: M1 = `01`, M10 = `0A`, M30 = `1E`. Only the slot is sent in this selection request. The tuner can report the memory's values separately. |
| Save memory | With a current memory selected, the meter-page Save sends `FF 09 01 01`. With no current selection, the UI finds a free slot or prompts for an overwrite, sends a memory write described below, then selects the slot. The desktop memory-card save action instead sends `FF 09 01 02` after confirmation. |
| Current memory | Request `FF 06 00`. In a seven-byte `FF 06 04 ...` report, byte 3 is the one-based selected memory ID (zero means none), and byte 6 is the displayed slot count. |
| Memory Name | The page's **Memory Name** display is the selected memory's numeric frequency, in MHz, not an arbitrary text name. Editing it writes the full memory record described below. |
| Memory List | Page navigation is local, but a first load or refresh sends `FF 25 00` then `FF 06 00`. If the list is already loaded, entering the memory tab may instead re-select the current memory with `FF 08 01 NN`. |
| Antenna list | First load or refresh sends `FF 23 00` and `FF 22 00` for the list and current antenna. Returning to a loaded list requests `FF 22 00`. Selection sends `FF 27 01 II`, using the zero-based antenna ID from the report. |
| Auto | `FF 04 01 02` selects **Auto** mode. The same command with payload `00` selects Reset, `01` selects Memory, and `03` selects Fine. |
| Settings | The settings page itself is local navigation; opening it sends `FF 2D 00` for remote status. Individual settings pages can issue further requests, including network configuration containing sensitive data; they are outside this reference. |
| Radio list | First load or refresh sends `FF 18 00`. Selection sends `FF 1A 01 II`, using the zero-based radio ID from the report. |
| Forward Power | Read from the `02` meter report below; no separate power-display command is needed. |
| SWR | Read from the same `02` meter report. |
| SWR meter | The bar and graph are rendered locally from the SWR reading. Tapping the SWR value toggles the graph locally. |
| Forward Power meter | The bar and graph are rendered locally from forward power and maximum-scale values. Tapping the power value toggles the graph locally. |

The UI also has manual relay controls: `FF 05 03 SS LL CC`, where `SS`
selects network orientation (0 or 1), and `LL` and `CC` are seven-bit
inductor and capacitor relay masks. These are state-changing writes.
The inspected memory-count dropdown offers 20 through 80 in increments of
10. Do not assume its reported count is the number of frequency-labeled
memories, or that a zero-frequency record has no relay settings.

## Memory records

The `25` list request produces individual `07` reports. The page accepts
13-, 14-, or 16-byte messages and reads the following offsets from the
beginning of each complete message:

| Offset | Value |
| --- | --- |
| 0-2 | `FF 07 payload_length` |
| 3 | One-based slot ID |
| 4, 5 | Inductor and capacitor relay masks |
| 6-7 | Inductance, unsigned little-endian, divided by 100 for microhenries |
| 8-9 | Capacitance, unsigned little-endian, in picofarads |
| 10-11 | Frequency, unsigned little-endian, in kHz |
| 12 | Network: zero = LC; nonzero = CL |
| 13 | Antenna ID, when present |
| 14 | Memory bank ID in 16-byte records; zero is the user bank |

Editing a memory or its displayed frequency sends
`FF 07 06 NN SS LL CC KL KH`: slot, network, relay masks, and frequency in
kHz as a little-endian 16-bit value. The frequency editor allows 1-55 MHz.
This is a write; it is not the same format as a `07` report.

### Read-only snapshot

A separate direct WebSocket client sent `FF 25 00` and `FF 06 00`, and
received all 30 records. A subsequent `FF 22 00` identified antenna ID 9,
displayed as **Antenna10**. The snapshot was taken on 2026-12-12 around
22:00 Pacific time; it does **not** show what was sent during the earlier
phone actions or the contents of other antennas' memory banks.

| Memory | Frequency | L mask | C mask | Inductance | Capacitance | Network |
| --- | --- | --- | --- | --- | --- | --- |
| M1-M30, each | 0 kHz | 0 | 0 | 0 uH | 0 pF | LC |

The status response reported M11 selected and a 30-slot count. The page's
backup logic treats a record with zero frequency and zero relay settings as
empty. The antenna and selection could have changed since this snapshot.

### Edited-memory comparison

After the operator edited the memories, a separate read-only query returned
these 16-byte reports for Antenna10 (antenna ID `09`):

```text
M1:  FF 07 0D 01 05 0A 32 00 64 00 74 72 00 09 00 00
M2:  FF 07 0D 02 00 00 00 00 00 00 00 00 00 09 00 00
M17: FF 07 0D 11 02 03 14 00 1E 00 00 00 01 09 00 00
```

M1's frequency bytes `74 72` are little-endian `0x7274`, or 29300 kHz
(29.300 MHz), matching the operator's screenshot. Its relay masks are `05`
and `0A`, and the reported values `32 00` and `64 00` decode to 0.50 uH
and 100 pF; topology `00` is LC. M2 is zero-filled. M17 has zero frequency
but nonzero relay settings: `0.20 uH`, `30 pF`, and CL topology. Thus a zero
frequency alone does not mean the entire memory record is empty.

In an RF-off test on Antenna2, bypass changed the selected memory from M8 to
zero and the relay masks from L=4, C=0 to L=0, C=0. Restoring the tuned path
returned M8 and its original masks. The web UI also infers bypass from the
relay report; a manually tuned zero-relay state with no selected memory cannot
be distinguished from bypass using these reports alone.

The same read reported M1 selected, and the current relay report showed
LC, 0.50 uH, and 100 pF. This confirms the read format and matches the
operator's selection; it does not independently validate sending a
memory-select command.

## Meter reports

The page accepts `FF 02` reports of 10, 12, or 14 bytes when the length
byte matches the message size. Offsets are measured from the initial `FF`:

| Offset | Value |
| --- | --- |
| 3 | Not decoded here |
| 4-5 | SWR x 100, unsigned little-endian; zero is displayed as unavailable |
| 6-7 | Forward power x 10, unsigned little-endian, in watts |
| 8-9 | Forward-power full-scale value, unsigned little-endian, in watts |
| 10-11 | Reverse power x 10, in watts, when present |
| 12-13 | Forward ADC millivolts when present; `FFFF` means unavailable |

The page consumes meter reports during normal operation and may request a
fresh one with `FF 02 00` when a previously active report becomes stale.
Report cadence and behavior under actual RF have not been verified here.
