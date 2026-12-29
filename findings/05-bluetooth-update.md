# 05 — Updating over Bluetooth (no dongle)

> The SDK test build described here (`board/`, `build/build.sh`, `build/jl-postbuild.sh`, the key file, `tools/stock_loader.py`) was dropped for a patch on stock firmware (see 06) and removed from the repo. Last commit with it: `5bf9960`.

> **Warning (2026-11-29): v5 flashed over Bluetooth bricked the speaker** (no screen, Bluetooth or USB; TF-card
> recovery did not work). Do not flash any test build this way. Wait for the USB dongle, dump the full flash
> first (findings/04 Step 1), and only flash builds that have a tested way back.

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

## Refusal of 316087 (2026-11-29)

Flashing stock as 316087 got `00 02` then `00 01`, nothing written. In stock code only two paths answer 0x98 `00 02`:
the version gate (`version > 316086`, compiled into the *installed* firmware, compare semantics checked against
`uECC_vli_rshift1` in our ELF) and a failed `malloc(0x130)`. The trailing `00 01` is the parser reporting the
handler's failure status, not a separate error. Battery, mode and the `bd 13 01 03 00` notice are not gates.

`tiivoo-ota <MAC> version` tells these apart without writing: it announces sizes above 0x500000, which the
device checks only after the gate and malloc, and refuses before opening the update file (`00 01`).
316999 refused => out of memory; 316087 accepted => installed is 316086 and the earlier refusal was memory;
otherwise it binary-searches the installed version.

## Result and test build v3 (2026-11-29)

Stock `tiivoo-stock.ufw` announced as 316999 was accepted and fully sent (8528 chunks, `0x99 00 01`).
So 316087 had been refused by the version gate: the installed firmware was newer than 316086. Always announce 316999.

Our build has no Divoom 0x98/0x99 receiver, so this route is gone once it's flashed. Test build v3 adds a second way back:
Jieli's own BLE update (RCSP, `CONFIG_APP_BT_ENABLE` + `TCFG_USER_BLE_ENABLE 1`), usable with Jieli's OTA phone app.
It keeps the TF-first order: `dev_status_event_filter` opens `update.ufw` on the card and starts the update,
and only schedules `tiivoo2_test_card_once` when no file is found; board_init only adds the 15 s fallback.
Unproven on hardware: SDK TF-card update and RCSP update. Dongle remains the last resort.

## v3 hang and test build v5 (2026-11-29)

v3 went over fine (`0x99 00 01`), then sat on Divoom's "Device is being upgraded" screen with Bluetooth up but
the app unresponsive. Power-cycling booted stock normally. In stock, boot fn 0x602911a opens the update file and
calls the SDK single-bank prep (0x613eecc, "single bank update"); when its check (0x613e618) fails, the code
loops on delay(10) forever waiting for a reset. So the file was rejected before anything was erased.

Comparing the .ufw entries against stock showed why our files were wrong:
- Flash layout differed: VM at 0x112000 (stock 0x1D0000, 0x2E000 long), BTIF moved to 0x1FD000 with an EXIF
  area at stock's BTIF address 0x1FE000, plus an otp_cfg entry. Installing that would have overwritten the
  speaker's Bluetooth/RF data. Now pinned in isd_config_rule.c (`CONFIG_VM_ADDR`, `CONFIG_BTIF_ADDR`, ...).
- Install loader: stock ships `OTA_LOADER @20240105`, the SDK `@20230803`. `tools/stock_loader.py` rebuilds
  Divoom's loader in raw ota.bin form from the stock .ufw (method checked by rebuilding the SDK's own ota.bin
  byte-for-byte); v5's ota.bin entry is byte-identical to stock's. Only v_ota.bin (a 64-byte version tag) differs.
- Dropped the authrun token entry (stock has none). Still different: our image also carries `flash2.bin`.

v5 = v2 features (TF check before drawing) + the three fixes above. Header, uboot.boot and isd_config.ini match stock.

**Result: v5 bricked the speaker** (see warning at top). Recovery is now dongle-only.
