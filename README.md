# toovii

Reverse-engineering notes for turning a **Divoom Tiivoo-2** (Jieli JL701N /
AC701N / BR28 SoC) into a standalone SD-card video player.

Owner project. Everything here is for interoperability / homebrew on hardware I
own. No Divoom firmware binaries are redistributed in this repo — only findings,
scripts, and string/metadata evidence that can be regenerated from a firmware
image you obtain yourself.

## Status

- ✅ Official firmware `tiivoo.ufw` (v316086, SHA-1 `17e9fd61…b6c9c1`) obtained & verified.
- ✅ **Firmware fully decrypted & unpacked.** Chip key recovered: `0x3496`.
- ✅ SD-update path confirmed and characterized (CRC-gated, **not** signature-gated).
- ✅ Hardware map: ST7735S-family LCD, 160x128, SPI1 on PA07/PA08 ([03](findings/03-hardware-map.md)).
- ⚠️ Test build v5 flashed over Bluetooth **bricked the speaker** (2026-11-29); restored with the JL USB Updater dongle. Never flash without a full flash backup ([04](findings/04-first-flash-and-recovery.md), [05](findings/05-bluetooth-update.md)).
- 🎬 **Toovii player**: standalone microSD video player with sound, as a patch on stock v316086 built from your own dump ([player/](player/README.md), [06](findings/06-sd-video-player.md)). Shows are folders on the card (`VIDEOS/<Show>/<Episode>.tvv`); the player itself is a file on the card too (`TOOVII.BIN`). Add videos with `tools/toovii-add`.

See [`findings/01-firmware-decrypt.md`](findings/01-firmware-decrypt.md) for the detail.

## Repo layout

- `findings/` — written conclusions.
- `tools/` — scripts to reproduce the decrypt (`crcmod.py` shim + `unpack.sh`), and `toovii-add.swift`, which puts videos on the card.
- `player/` — the video player (C for the pi32v2 core), its patcher and an offline test.
- `evidence/` — regenerated string dumps and metadata (no copyrighted binaries).

## Reproduce the decrypt

```sh
# 1. Get the unpacker
git clone https://github.com/kagaimiq/jl-misctools
# 2. Drop in the pure-Python crcmod shim (crcmod won't build on bare ARM Macs/VMs)
cp tools/crcmod.py jl-misctools/firmware/crcmod.py
# 3. pip install pyyaml, then run from inside jl-misctools/firmware:
python3 fwunpack_newfw.py /path/to/tiivoo.ufw --dirname /tmp/tiivoo_unpack
```

The unpacker auto-recovers the chip key from the firmware's embedded
`isd_config.ini` — no dongle needed.
