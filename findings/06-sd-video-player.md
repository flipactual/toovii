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
| Knob click (IO 0 click) | play | mute / unmute (a turn also unmutes) |
| Knob double / triple click | next / previous | next / previous video |
| Any long press | power off (ignored in the first 5 s) | power off |
| Joystick up / down (AD 0 / 2) | move selection | previous / next episode; down on the last one does nothing |
| Joystick left / right (AD 1 / 3) | previous / next show; back / play in a show | back / forward 10 s (with under 12 s left, forward goes half of what is left) |
| Joystick press (AD 4) | play | pause / resume |
| Other button (IO 1, AD 5–7) | — | back to the library |

The AD directions are inferred from Divoom's message meanings, not measured.

AD keys (scan table copied from `0x61b3718`: 10 ms scan, 2 scans debounce,
long press after 75 scans, hold repeat every 15 after that, 20 scans of
click delay) send a click 200 ms after release, a double or triple click in
its place when presses follow within that time, and long, then hold repeats,
then up, for a press over 750 ms. `key_action` turns every AD event except
long and up into the direction, the same for all four, so left and right
reach `play()` alike; the value comes from the ADC ladder alone (`0x6000c9e`).
"Right does not skip" (p13 to p16, on 30 s and 40 s clips, while left went
back) is not explained. With the bar already up, the time on it did not
change, so the skip code did not run: every path through `begin_at` and
`audio_start` sets the clock to the target (or `pause_pos` when paused), and
the offline run of the flashed code on the 30 s clip skips 5 s to 15 s.

- For an AD click of value 3 the flashed code skips: `next_action`'s table at
  `0x606d0c0` is {1, 3, 2, 4, 5}, and `play()` sends actions 3 and 4 to the
  same code (`0x604a7e6`, which only picks -10000 or 10000).
- `next_action` is the only reader of the key queue and has two callers, the
  library loop and `play()`. Nothing else takes keys during playback.
- So during playback the push arrives as something `key_action` drops (AD
  long or up, AD hold of a value over 3, an IO event other than a click,
  another key type), as a pair that cancels, or not at all. The scanner
  (`0x60015ac`) only reports a value the ADC ladder (`0x6000c9e`, table
  `0x60c6360`: bands end at 53, 176, 309, 433, 556...) holds for four scans
  in a row, so a level that wanders across a band edge while the amplifier
  runs gives no event. That is a guess; the code cannot show the voltage.

Right worked on the speaker in p19, which changed nothing in the key or skip
path; the earlier failure stays unexplained. p19's key readout on the bar is
gone again in p20.

`read_frame` now stops on any seek result but 0: stock `f_seek` (`0x6159de0`)
reports failure as 137 or 150, never below 0.

The sound sits at the end of the file and the decoder reads it through its
own handle. `audio_start` seeks that handle before the clock starts.

After a skip or a resume the sound used to start again from the beginning
(seen on the speaker in p19). The MP3 decoder keeps its own offset, counted
from 0, and asks for every block by address (`mp3_input_data`, `0x60e90b8`);
the file decoder's ops (table at `0x6199c5c`: read `0x6199d38`, seek
`0x6199d5e`, length `0x6199d84`) seek there and read. Our seek op took that
address as absolute in the sound, so the start offset we had set was thrown
away at the first read. Since p20 the handle the decoder gets is the sound
from the target on: `base = audio_off + offset`, `size` what is left, so
address 0 is the target.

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
- `file_dec->flag = 1` so the decoder enters Divoom's "music" audio state, not
  "tone" (`0x60593e0`).

Stop is `0x602782c` (close + audio state exit). MP3 is CBR 48 kHz 128 kbit/s with no bit reservoir: 384-byte frames,
24 ms each, each decodable alone, so seeking is `audio_off + (t/24)*384`.

## Volume

The stock firmware does not turn the output up and down
(`app_audio_state_switch` `0x60223c6` sends it the same constants in every
state: 3 with `0x40044105`, 16384 with `0x40044107`). It gives each decoder
its own digital volume stage, placed in that decoder's stream before the
mixer. `app_audio_set_volume(state, level)` (`0x602219e`) stores the level,
then calls `0x13f7ac(list, name, level, fade)` with name "music", "call" or
"tone" (chosen at `0x6022300`), which sets every stage in the list
`[0x124F70+512]` whose name starts with that. In state 1 it also sets the
stage at `[0x10f29c+80]`, but `audio_dec_init` (`0x6022470`) puts that one on
a side branch that feeds `0x10f2bc` (handler `0x605ad74`, a resampler and
"spk_task"), not on the branch to the DAC (`0x125ab4`, handler `0x605b3c8`).

A decoder gets its stage in `audio_dec_app_start` (`0x6199706`): it calls the
decoder's event callback with event 10 and a list `{void **entries; u16 n,
max;}` (decoder first, room for 8), then adds the mixer channel after whatever
the callback appended. Divoom's tone callbacks append a stage named
"tone_tone" (`0x6199f94`, `0x619a08a`). The stock callback of the file decoder
the player uses (`0x6199ca0`) handles only events 5, 7 and 9, so that decoder
has no stage: it played at full scale, and no `app_audio_set_volume` call
could change it. That is why the knob moved the number but not the sound in
p14 (state 1), p15 (state 1 and a reopened stream) and p16 (state 3).

The player now adds its own stage, outside Divoom's list, so nothing but the
player sets it:

- `0x13f634(cfg)` makes one. cfg is 16 bytes: start level, max level,
  channels, fade on, fade points (u16), fade step (u16), gain table, 32-bit
  flag. The player passes `{0, 16, 2, 1, 5, 10, 0x60c24f0, 0}`: silent until
  set, with Divoom's music curve (17 gains, 16384 = full scale: 0, 82, 164,
  327, 652, 1301, 2063, 3269, 5181, 8211, 13014, 13534, 14074, 14619, 15185,
  15773, 16384). The stream entry is at handle + 24.
- `0x13f6f8(handle, 0xffff, level)` sets the level; the stage fades to it.
- Event 8 (`audio_dec_app_close` `0x619907e`, sent before the stream is
  closed): `0x142ecc(entry)` takes the stage out of the stream and
  `0x13f84a(handle)` frees it, as Divoom's `0x60261fc` does for its own.
  Event 7 (start failed; the stream is already gone): free only.
- No stage (out of memory) means no sound, never full-scale sound.

`app_audio_set_volume(1, level, 0)` is still called so that Divoom saves the
level; power-on reads it back and caps it at 4, which is gain 652 (-28 dB).
Until this fix every test played at 16384.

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
The stand-in decoder asks for stream stages and announces the stream's end
as the stock one does, logs the gain that would be heard, and stops the test
when a stream has no volume stage or a stage outlives its stream.

## Status 2026-12-17 evening: the player never starts (open)

- The first placement (0x606c864, "the cave") was wrong: that range holds live helpers (0x606c864 has 81 callers, 0x606cc60 has 56). The player now sits in functions that only Divoom's display state machine references (scan: direct calls and branches, every 2-aligned word that points into app.bin, base+offset address forms, tbb/tbh case tables). The regions are listed in player/syms.ld and checked by SHA-1 in mkplayer.py.
- Writing: jluboottool `write` erases the whole range first, so a USB error partway through leaves a broken image. Use a resumable 4 KB write (read, compare, erase, write, verify, top-down).
- Run 5 (p8): plain white screen from power-on, Divoom's volume pop-up (blue, ring with number) on the knob, no sound. Flash read back afterwards: identical to p8.
- Run 6 (p9, current commit): the start-up marks (SLPOUT/DISPON, then an 8x8 square per step, drawn first thing in player_main) never appear. White screen throughout, so player_main never ran.
- Contradiction under investigation: 0x6097dfa (dm_lcd_queue task entry, its only reference is the immediate at 0x604db26) holds `goto player_main` (checked by disassembling the image), yet the pop-up seen in run 5 can only be drawn through 0x602c1d2, which is called only from boot (0x604db1e) and from the queue task body (0x6098086). In the earlier p6 build, with the same four patches and the player at 0x606c870, the TOOVII splash did appear.
- Patches: 0x6049a22 `r0 = 0; rts` (display state machine), 0x6097dfa `goto player_main`, 0x60b2b76 stack 0x100 -> 0x300, 0x60016ba `goto key_hook`.

### Cause found (Fable review, checked): the wrong task was hooked

dm_lcd_queue (0x6097dfa) is only created in boot mode 2, the factory test mode ("enter product test!", AD key 5 held at power-on; 0x6022a4e, branch at 0x604c454). On a normal boot, 0x6022ae8 creates the `ui` task instead (lvgl_task, entry 0x605ccf4, created at 0x6022b0a). It drives the panel through its own LCD driver ("imd": ops table at 0x61af570; wait 0x6002a98, set area 0x600332a(x0, x1, y0, y1), draw 0x60031f8(buf)), and uses two 160x128 LVGL buffers at 0x10FB86 and 0x119B86. The p6 splash was most likely a mode-2 boot.

p10: the dm_lcd_queue and stack patches are gone. 0x605cf8a (just after lvgl_task has initialised the LCD driver and set it on) now does `goto player_main`, so the ui task becomes the player and LVGL never starts. The player draws through the imd driver into the two LVGL buffers.

### Run 7 (p10): it plays, then resets

Library, playback, picture and sound all worked, but the speaker reset 1–5 s into each video, and holding power rebooted it instead of switching off. The LVGL task's loop calls 0x6001824 on every pass, which feeds the hardware watchdog (unlock 0xF2A804, set bit 16 of 0xF2A800); with LVGL gone nothing fed it often enough. It also drains its queue with os_taskq_accept (0x13906e, returns 13 per message). p11 feeds the watchdog in every wait and loop pass, drains the queue, waits 5 s for Divoom's own power-off before forcing one, and starts at no more than 4/16 volume (the knob level is kept across boots, capped there at power-on). Stock caps volume at 16 too (0x60221fe), so the loud beeps were the test clip's full-scale tones at 8/16, not a bypassed limit.
