# 04 — First flash and recovery

> The SDK test build described here (`board/`, `build/build.sh`, `build/jl-postbuild.sh`, the key file, `tools/stock_loader.py`) was dropped for a patch on stock firmware (see 06) and removed from the repo. Last commit with it: `5bf9960`.

## Go / no-go

**NO-GO until the dongle is here and a full 2 MB flash dump is saved.** Flashing is dongle-only (see Step 2).

## Candidate

`build/build.sh` → `update.ufw` (about 2.2 MB, chip key `0x3496`, 2 MB layout).
It runs the stock power-on sequence, then draws a test card and turns on the backlight.

Known limits: charging is off, there's no soft power-off (hold power 8 s to reset), the amp is probably muted, and the SDK Bluetooth demo still runs.
Flash back to stock soon after testing.

## What a good result looks like (160x128 landscape)

- Eight vertical bars, left to right: white, yellow, cyan, green, magenta, red, blue, black.
- Red square top-left, green top-right, blue bottom-left. 1-px white border all round.
- Grey ramp (dark → light) across the bottom 24 rows.

| You see | Meaning |
|---|---|
| Correct colours | Byte order and RGB order right |
| Noise / wrong colours everywhere | Byte order swapped (set little-endian) |
| Red and blue swapped | BGR panel (MADCTL bit 3) |
| Picture mirrored / rotated | MADCTL wrong (try `0xA0` / `0x60` / `0xC0`) |
| Shifted by a few px with garbage edge | Panel offset (common on 7735 clones: +1/+2 or +2/+3) |
| Black screen, backlight on | Init or SPI pins wrong |
| Nothing at all | Didn't boot. Use the dongle |

## Step 1: dump the flash (do this first)

1. Pass the dongle through to the UTM VM (UTM → USB → Jieli `0x16EF`).
2. Chain: Mac → USB-C-to-A adapter → dongle → A-to-C cable → speaker. Speaker off (or hold power 8 s).
3. In the VM:
   ```sh
   git clone https://github.com/kagaimiq/jl-uboot-tool && cd jl-uboot-tool
   cp ~/toovii/tools/crcmod.py .         # pure-Python shim
   ls /dev/sg*                           # find the dongle
   sudo python3 jluboottool.py --device /dev/sgX 'read 0 0x200000 tiivoo2-flash-backup.bin'
   ```
4. Run the read twice and compare `sha256sum`. Copy the file to the Mac. Keep it safe; it holds the device's key area.

## Step 2: flash the test card

**The TF card route does not work on stock.** Tested 2026-11-29: the card mounts, but neither our `.ufw` nor stock `tiivoo.ufw` (as `update.ufw`) triggers an update, at boot or on insert. Cause, traced in the power-on function (VA `0x602911a`, check at `0x6029148`): stock opens only `storage/sd0/C/update.ufw`, which is the **internal** SD-NAND (partition C), on every boot. The TF card is never scanned for updates.

USB checked too: the speaker enumerates as Jieli `0x4c4a:0x4e55` with mass storage, but LUN0 is the TF card and LUN1 is empty. The internal storage is not exposed, so only Divoom's app can write that path. **First flash is dongle-only.**

So the first flash goes through the dongle. The build also outputs a raw image (`jl_isd.bin`, about 1 MB) for `jluboottool.py 'write 0 …'`. Check it against the backup before writing it.

## Recovery

1. **Our firmware boots:** our build keeps SD update on the TF pins, so stock `tiivoo.ufw` as `update.ufw` on the card should work (not yet tested).
2. **It doesn't boot:** enter ROM download mode with the dongle (it lives in mask ROM, so flash contents can't break it) and restore:
   `sudo python3 jluboottool.py --device /dev/sgX 'write 0 tiivoo2-flash-backup.bin'`
