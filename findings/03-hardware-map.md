# 03 — Tiivoo-2 hardware map (from stock firmware)

> The SDK test build described here (`board/`, `build/build.sh`, `build/jl-postbuild.sh`, the key file, `tools/stock_loader.py`) was dropped for a patch on stock firmware (see 06) and removed from the repo. Last commit with it: `5bf9960`.

All of this comes from stock `tiivoo.ufw` (v316086), decrypted with chip key `0x3496`.
`app.bin` maps at VA `0x6000100`. `.data` sits at app.bin `0x1af4f0` and loads to RAM `0x107040`.
Run `python3 tools/hwmap.py app.bin` to regenerate the tables below.

GPIO numbers use the SDK scheme (16 per port): PA=0, PB=16, PC=32, PD=48, PE=64, PG=80, PR00=0x61.

## LCD

| Item | Value | Evidence |
|---|---|---|
| Controller | ST7735S-family (B1–B5, C0–C5, E0/E1 gamma). Extra `F0 11`, `FC`, `D6 CB` suggest a clone | init table at app.bin `0xa6d44`; hand-coded copy at VA `0x604d874` |
| Resolution | 128x160 native, used as **160x128 landscape** | MADCTL `0x60` (MV\|MX, RGB); CASET 0..0x9F, RASET 0..0x7F |
| Pixel format | RGB565 (`3A 05`), TE on (`35 00`) | init table |
| Byte order | High byte first (big-endian) on the wire. **Confirm with the test card** | imd_param out_format + SPI 8-bit 1T8B |
| Interface | SPI1, 4-wire, 1T8B, mode 0. 48 MHz at boot, 24 MHz before LCD init | imd_param at `.data` `0x1b3724`, spi_platform_data |
| SCK / MOSI | PA07 / PA08 (no MISO) | spi1 platform data |
| CS / DC / RST | PA04 / PA06 (low = command) / PA05 (high, 50 ms low, high) | LCD driver code |
| Frame buffer | 2 x 40960 bytes, 60 fps | imd_param |
| Backlight | MCPWM ch0 H on **PA03** (duty = %), **PG01** = backlight enable | brightness fn at VA `0x6000f1a` |

## Power rails

| Pin | Role (best guess) | Stock behaviour |
|---|---|---|
| PC06, PC08 | Active-low high-drive load switches (also in `SD_LATCH_IO`) | driven low at boot |
| PG02 | Active-low rail enable | output low at boot; floats on power-off |
| PC00 | Main power hold | 1 at boot, 0 on power-off |
| PG00 | Probably amp mute | 1 |
| PG04, PG05 | 2-pin control (amp mode?) | 0 |

Boot order (VA `0x602147a`): PG04=0, PG01=0, PC00=1, PG02 low, wait 30 ms, PG05=0, PG00=1.
Power-on (VA `0x602911a`): PG02 low, PG01=1, PA03=1. Power-off (VA `0x6022b1c`): PG01=0, PG02 float, PG00=1, PC00=0.

## Storage

| Device | Pins | Notes |
|---|---|---|
| Internal SD-NAND (stock `sd0`) | CMD PC02, CLK PC03, DAT0 PC01, 12 MHz | holds UI assets (`storage/sd0/C`, `D`). **Our build never touches it.** |
| TF card (stock `sd1`) | CMD PA09, CLK PA10, DAT0 PA11, 1-bit, 12 MHz, clk-detect | our build exposes it as `sd0` (for SD update) |

Both use the single `JL_SD0` controller.

## Keys

- AD keys on PB09 (`AD_CH_PB9`, external pull-up). Thresholds: 53, 176, 309, 433, 556, 682, 755, 773, 782, 904.
- Power key = IO key on PB01 (to ground). SDK long-press reset (8 s) on PB01 stays on.
- Rotary knob on PG03 / PG07 (not enabled in our build yet).

## isd_config / flash

Stock: SPI `2_3_0_0`, debug UART TX PA02 at 1,000,000 baud,
`SD_LATCH_IO=PC06&0_PC08&0_PA03&1_PG02&0_PA05&1`, 2 MB flash.
Our patched build generates a **byte-identical** `isd_config.ini` and `uboot.boot`.
`cfg_tool.bin` and `p11_code.bin` match the SDK; `eq_cfg_hw.bin` differs (audio EQ only).

## What `board/tiivoo2-sdk.patch` changes

- Debug UART off (TX would be PA02). Mic biases off (would drive PA4/PG7/PG5).
- `EX_FLASH_POWER_IO` off (stock SDK drives PC08, which is a rail switch here).
- TF card pins PA09/PA10/PA11. AD keys on PB09 with the stock thresholds.
- `isd_config`: SPI width 2, latch IO as stock, `FLASH_SIZE` passed through (2 MB layout, key_mac at `0x1FF000`), VM erased on update.
- Board code: stock power-on sequence, then a 160x128 test card drawn over SPI1 at 12 MHz, then backlight on.
