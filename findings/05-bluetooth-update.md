# 05 — Updating over Bluetooth (no dongle)

Stock v316086 accepts a firmware file over Bluetooth with the same app-update protocol Divoom uses on
other devices (compare the Ditoo Pro flasher in mert4x4/ditoo-pro-custom-firmware). Transport is
Bluetooth Classic SPP, RFCOMM channel 1 (channel 10 only echoes). Frames: `01 <len u16> <op> <args> <sum u16> 02`.

## Traced in stock firmware

| Step | Where (VA) | What |
|---|---|---|
| 0x98 parse | `0x6061f68` | type byte must be 0; then version, size, byte-sum as u32 LE |
| 0x98 handler | `0x605fa34` | family = version/1000 must be 316 (or 310); **version must be > 316086** (hard-coded), else reply `00 02`; size ≤ 0x500000 else `00 01` |
| file open | `0x605fc06` | opens type 0x1b = `storage/sd0/C/update.ufw` (internal SD-NAND) for writing; reply `00 00 00 00` (ready, chunk 0) |
| 0x99 parse | `0x6061fd0` | `[chunk u16 LE][data]`, 256-byte chunks |
| verify | `0x6067d02` | re-reads update.ufw, 32-bit byte sum must equal the announced sum; reply `0x99 00 01`, then "we will update device" |
| boot check | `0x6029148` | every power-on: opens `storage/sd0/C/update.ufw` and runs the Jieli updater on it |

## Tool

`tools/ota/tiivoo-ota.swift` (macOS, IOBluetooth; build with `tools/ota/build.sh`).

- `probe` announces version 316086, which the device must refuse (`00 02`). Nothing is written.
- `flash <file> <version> --yes` announces a version in 316087..316999 and streams the file.

## Safety ladder

1. `probe`: handshake only.
2. Stock `tiivoo.ufw` announced as 316087: the device reinstalls the firmware it already runs.
3. Test build. It checks the TF card for `*.ufw` **before** drawing anything (verified in the built ELF:
   `dev_status_event_filter` → fopen update path → `app_active_update_task_init`; the test card is only
   scheduled when no file is found, or by a 15 s fallback timer). Way back: stock `tiivoo.ufw` on the TF card.

No flash backup is possible on this route. If the test build fails before it mounts the TF card, recovery
needs the USB key (dongle or the Raspberry Pi method in findings/04).
