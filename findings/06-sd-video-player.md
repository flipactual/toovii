# 06 — Standalone SD video player (patch on stock v316086)

The player in [`player/`](../player) turns the speaker into a microSD video
player with sound. It is a patch on Divoom's own firmware (v316086), built from
your own flash dump: Divoom's boot, audio, card and power code keep running,
and everything that draws or takes keys is replaced.

## What the patch does

| Where (VA) | Stock | Patched |
| --- | --- | --- |
| `0x6049a22` | display state machine (logo, clock, menus, pop-ups, GIF/UI) | `r0 = 0; rts`: nothing Divoom draws ever starts |
| `0x6097dfa` | entry of task `dm_lcd_queue`, the only SPI LCD writer | `goto player_main` |
| `0x60b2b76` | that task's stack, 256 words (task table entry at `0x60b2b70`) | 768 words |
| `0x60016ba` | key scanner: `r0 = r6+8; call 0x6000dee` (Divoom key remap) | `goto key_hook`: every key event goes to the player first |
| `0x606c870` | GIF player and game screens (only reachable from the display machine) | the player, 4.9 KB of 14 KB free |

App CRCs and header CRCs are fixed and the area is re-encrypted (sfc cipher,
key `0x3496`) the way `mkplayer.py` does it.

## Screen

- Panel: ST7735S-type on SPI1, CS PA04 (`0x602c130(0)` = select), DC PA06
  (`*0x618577c(6) |= 0x40` = data). Divoom's init leaves MADCTL `0x60`
  (MV|MX), so a full frame is CASET 0..159, RASET 0..127, RAMWR, then
  40960 bytes of big-endian RGB565 by DMA: `0x602c1c8(buf, len)`; done flag
  `0x61863e4`, clear `0x61863f2`.
- Divoom's own `0x602c1d2(127, 127, buf)` path is the 128x128 pixel-art
  window; the 160x128 UI never went through it, which is why the earlier GIF
  path ran through the UI pipeline (and its overlays and flicker).
- Backlight: `0x60252e6` (sets the enable flag at `0x124F70+1104` and applies
  the stored brightness).

## Keys

`key_driver_scan` fills a `struct key_event {u8 init, type; u16 event; u32 value}`
at `sp+8`. Types: 0 IO, 1 AD, 6 rotary. Events: 0 click, 1 long, 2 hold,
3 up, 4 double, 5 triple. Divoom's tables (base `0x60D2D60`): IO `+10092`,
AD `+9876`, rotary `+10524`. AD value to message: 0→1, 1→95 (decrement),
2→2, 3→96 (increment), 4→21 (confirm), 5→24, 6→97, 7→107. Rotary value 0 is
volume up.

Player mapping (`key_action` in `player.c`):

| Control | Library | Playing |
| --- | --- | --- |
| Knob turn | move selection | volume |
| Knob click | play | pause / resume |
| Knob double / triple click | next / previous | next / previous video |
| Any long press | power off (ignored in the first 5 s) | power off |
| Joystick up / down (AD 0 / 2) | move selection | previous / next video |
| Joystick left / right (AD 1 / 3) | page up / play | back / forward 10 s |
| Joystick press (AD 4) | play | pause / resume |
| Other button (IO 1, AD 5–7) | — | back to the library |

The AD directions are inferred from Divoom's message meanings, not measured.

## Sound

Stock `audio_dec_file_app_create(path, mix=1)` (`0x619935e`) opens the .TVV
and builds a decoder whose type is unknown (extension). Before
`audio_dec_file_app_open` (`0x6199436`) the player sets, in
`struct audio_dec_app_hdl`:

- `+432 dec_type = 1` (MP3)
- `+452 evt_cb`: a wrapper that keeps "start failed" (7) and "end" (9) from
  freeing the handle; everything else goes to the stock callback `0x6199ca0`
- `+496 file_hdl` / `+500 file ops {read, seek, len}`: the decoder reads only
  the audio part of the file (the stock read path at `0x6199d3a` uses the ops
  when set)
- `file_dec->flag = 1` so it uses the music volume, not the tone volume.

Stop is `0x602782c` (close + audio state exit). Volume: `0x602219e(1, v, 1)`,
max 16. MP3 is CBR 48 kHz 128 kbit/s with no bit reservoir: 384-byte frames,
24 ms each, each decodable alone, so seeking is `audio_off + (t/24)*384`.

## Other stock functions used

fopen `0x6154de8`, fread `0x6154e78`, fseek `0x6154eb8`, fclose `0x6154f0a`,
malloc `0x6152da2`, zalloc `0x6152be2`, free `0x6152d56`,
os_time_dly (10 ms ticks, RAM) `0x1383e0`, ms clock `0x6185520`,
"power-on picture over" to main `0x60679d2`, Divoom power off `0x60661fa`,
soft power off `0x602938e(0)`, Bluetooth scan off
`hci_discoverable_control 0x614b55e` / `hci_connectable_control 0x614210c`,
Divoom BLE advertising on/off `0x6002340`.
Idle auto-off counter: `[[0x124F70+736]+12]`, reset every second.

## File format

See `tools/toovii-add`. `VIDEOS/LIBRARY.TXT` lists `Vnnnn.TVV|TITLE`; each
.TVV is a 512-byte header, raw frames, then the MP3 at a 512-aligned offset.
Default 12 fps: 480 KB/s from a 1-bit 12 MHz card. The player reads frames in
4 KB pieces so the MP3 decoder's reads are not held up, shows each frame when
its time comes (frames are skipped, never shown late in a row) and reads the
next one while the current one is on screen.

## Offline test

`player/host/` builds the same `player.c` on a Mac with stand-ins for the
stock functions (simulated clock, card folder, screen dumps, keys and an MP3
reader at 16 KB/s). It checks the library, playback timing (picture within
±20 ms of the sound), pause, seek, volume, next/previous and power off.
