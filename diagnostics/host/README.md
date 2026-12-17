# ATR-1000 host diagnostics

These standalone diagnostics require Node.js 22 or later. They interact with
the tuner independently of the bridge; disable competing tuner clients first.

**Safety:** Disable RF and amplifier keying before selecting or changing
memories, and prevent other clients from changing the tuner. These scripts do
not enforce RF-off or control PTT. A restore or selection can change active
relay settings; never transmit using the example test-reset settings.

- `node diagnostics\host\atr1000_memory_backup.js backup ws://192.168.2.52:60001/ "80-10 EFHW" <new-backup.json>`
  reads the selected antenna's entire memory bank twice and saves it to a new
  file. Restore with
  `node diagnostics\host\atr1000_memory_backup.js restore ws://192.168.2.52:60001/ <backup.json>`.
  Restore overwrites every memory in the backup, including empty slots;
  it requires typed confirmation, checks antenna and count, and verifies
  readback. It does not restore the previously selected memory. Read-only
  backup has been exercised on hardware; restore remains untested.
- `node diagnostics\host\atr1000_memory_backup.js copy-to-antenna2 ws://192.168.2.52:60001/ <efhw-backup.json> <new-antenna2-backup.json>`
  overwrites all Antenna2 slots, backs up the target first, and verifies
  written values. It requires typed RF-off confirmation and does not select
  the antenna. A 30-slot copy and readback was verified with RF off.
- `node diagnostics\host\atr1000_memory_test.js ws://192.168.2.52:60001/ "80-10 EFHW"`
  selects every frequency-labeled memory in slot order without writing memory
  data. It requires typed RF-off confirmation, checks the selected antenna,
  verifies selection and relay values, and waits two seconds between selections.
- `node diagnostics\host\atr1000_memory_setup.js names ws://192.168.2.52:60001/ "80-10 EFHW" <new-backup.json>`
  initializes M1-M20 frequency labels for the specific 20-entry test layout,
  preserving existing L/C and topology. It saves a backup first and requires
  typed RF-off confirmation. The write format sends complete records, so do not
  make concurrent edits.
- `node diagnostics\host\atr1000_memory_setup.js test-reset ws://192.168.2.52:60001/ "Antenna2" <new-backup.json>`
  is a destructive test that clears M1-M20 and writes labels and example L/C
  values. It requires an existing, selected antenna named exactly `Antenna2`,
  saves a backup first, and requires separate typed confirmation. Neither setup
  command creates or selects an antenna. The 60 m labels are channel centers,
  not operating frequency authorization.

Offline tests:

```powershell
node --test diagnostics\tests\atr1000_memory_test.js diagnostics\tests\atr1000_memory_backup_test.js
```
