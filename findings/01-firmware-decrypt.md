# Finding 01 — Firmware decrypt & unpack (priority #1)

Date: 2026-11-29. Input: `tiivoo.ufw`, 2,183,136 bytes, SHA-1
`17e9fd61b1f8437739aebe2f9427a4d78bb6c9c1`, version 316086.

**Bottom line: GO.** The firmware decrypted fully, the chip key came out for
free, and the SD-card update path is protected by CRC + the chip-key cipher
only — no RSA/signature. A firmware we build and encrypt with the right chip key
and valid CRCs should be accepted by the stock bootloader's SD-update path.

## 1. Decryption — done, no hardware

- Tool: `kagaimiq/jl-misctools` → `firmware/fwunpack_newfw.py`.
- One snag: its `crcmod` dependency won't build a C wheel on a bare ARM
  Mac/Ubuntu-VM. Fix: a ~30-line pure-Python `crcmod.mkCrcFun` shim (in
  `tools/crcmod.py`), verified against the CRC-16-CCITT check vector (0x31C3).
- **Chip key = `0x3496`** (decimal 13462). It is *not* a default key (not
  0x0000/0xFFFF), i.e. Divoom did burn a custom key — but it is embedded in the
  firmware's own `isd_config.ini` entry and the unpacker reads it automatically.
  This answers open question #5 (chip key: known, no dongle needed to get it).

### Flash header

```
chip name : JL701N
base      : @0
VID       : 0.01          flash size : 0x1FF000
FS version: 9             block align: 16
PID       : JL701N
entry pt  : 0x6000100
```

### JLFS contents (unpacked)

Top area:
| name            | notes |
|-----------------|-------|
| `uboot.boot`    | SPL, compressed |
| `isd_config.ini`| holds the chip key (0x3496), `SD_LATCH_IO`, GPIO map |
| `app_dir_head`  | — |
| `key_mac`       | reserved key area |

App area:
| name          | size      | notes |
|---------------|-----------|-------|
| `app.bin`     | 1,855,416 | main application code (pi32v2) |
| `VM`          | 188,416   | VM / NVRAM region |
| `PRCT`        | 1,900,544 | protected region |
| `BTIF`        | 4,096     | BT info |

Plus resources: `cfg_tool.bin`, `eq_cfg_hw.bin`, `1.bin`..`16.bin` (EQ presets),
`p11_code.bin`, `tone/`.

## 2. SD-card update path — CRC-gated, not signed  ← the de-risking result

From `app.bin` strings:

- The device scans the card for firmware by glob **`/*.UFW`** and also references
  **`%s/update.ufw`**. So the standalone update trigger is: **drop a `.ufw`
  (effectively `update.ufw`) file on the card root, power on.** Matches Jieli's
  standard `sd_update2` flow. The full update-type table is present
  (`sd_update2.bin`, `usb_update2.bin`, `uart_user.bin`, `nor_ota.bin`, etc.).
- Verification is **CRC + chip-key cipher only**. Error strings:
  `ufw flash head crc verify err`, `ufw app code head crc verify err`,
  `writen conntent verify fail`, `loader all data verify ok`,
  `not find ufw flash file match`.
- **No asymmetric crypto anywhere.** Grepping `app.bin` for
  rsa/ecc/ecdsa/sha1/sha256/signature/pubkey/cert/x509 returns nothing but
  false positives. Only `DBG_AES` (the SFC chip-key cipher, key already known).

Implication: the SD-update is not key-gated by a secret we don't have. Build a
correctly-formatted `.ufw` with the Jieli tools (which handle the 0x3496 cipher
and CRCs automatically) and the stock loader should flash it. This is the whole
reason to continue — path #2 in the handoff (build-from-SDK + SD flash) is live.

## 3. LCD / display — partially answered

- Driver: `divoom_screen_driver.c`, functions `divoom_screen_init`,
  `imd_spi_write_cmd` / `imd_write_cmd`, `imd_busy`, `dm_lcd_queue`. So the panel
  is a **SPI MCU-interface LCD** with a busy line, driven from a binary init
  command table (no controller model string in the firmware).
- **Controller model: still unknown.** Not recoverable from strings; needs
  either disassembly of the init table in `app.bin`/`uboot.boot`, a logic-analyzer
  trace of the SPI init at boot, or a flash dump via the dongle.
- Resolution: **not a clear-text constant either.** But `divoom_play_gif_com_set_screen_width`
  shows width is set at runtime, and the pixel-art buffers come in
  `send_rgb_buf` / `send_large32_rgb_buf` / `send_large64_rgb_buf` sizes — i.e.
  the UI composes pixel-art canvases (plausibly 32×32 / 64×64 source art) that
  are then driven to the physical panel. The handoff's "assumed 160×128" is
  neither confirmed nor refuted by the firmware; treat it as still open.
- Protocol note: the app protocol exposes `Get5LcdInfoV2`, `Set5LcdChannelType`,
  `PlayGifLCDs`, `SendByLcdIndex`, `SetScreenRotationAngle` — multi-"LCD"/zone
  addressing and rotation exist.

## 4. Build-path lead (bonus for open question #4)

The embedded source paths pin the SDK target exactly:
`D:\work\divoom_tivoo2_jl\sdk\apps\soundbox\board\br28\board_jl701n_demo\board_jl701n_demo.c`.
So the base is the **Jieli "soundbox" SDK, board `br28/board_jl701n_demo`**. Full
source tree in `evidence/app_strings_srcpaths.txt`.

## What's still open

1. LCD controller model + exact physical resolution + RGB565 byte order
   (needs init-table disassembly, SPI trace, or dongle flash dump).
2. Obtain the actual soundbox/BR28 SDK + the JL compiler; prove it builds on
   ARM-Linux via x86 emulation (the handoff's phase-1 toolchain gate).
3. Confirm empirically that a hand-built CRC-valid `.ufw` is accepted from SD.
