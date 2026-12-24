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
| Knob turn (rotary) | volume (up: a level every 40 ms at most) | volume |
| Knob press (IO 0 click, or held: IO 0 long) | mute / unmute (a turn also unmutes) | mute / unmute |
| Knob double / triple press | next / previous | next / previous video |
| Power button held (IO 1 long) | power off (ignored in the first 5 s) | power off |
| Power button click (IO 1, AD 5–7) | back; on the shelf: home | back to the list |
| Joystick up / down (AD 0 / 2) | move; up on the shelf: home | previous / next episode, once however long it is held; down on the last one does nothing |
| Joystick left / right (AD 1 / 3) | previous / next show; back / play in a show | back / forward 10 s, repeating while held (with under 12 s left, forward goes half of what is left) |
| Joystick press (AD 4) | open / play | pause / resume |

Two or three quick pushes of a direction come from the scanner as one event
and are that many steps (on a playing screen: left and right only). A press
is never repeated. When the screen changes, the joystick's and Back's
events still waiting are dropped; the knob's turn and press and the power
button's hold are not (v26: they are for the speaker, not for a screen). On
a screen that waits for "any key" (a notice, the radio's scan, "REMOVE?")
the knob is still the volume and is not that key. Until something has been
chosen to listen to, the knob stops at level 4, the highest the first thing
may start at. Only the power button's long press switches off: the knob's
press, held, is a mute (v25; before, any IO long press was power off).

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
Idle auto-off counter: `[[0x124F70+736]+12]`, reset every second by the player (not by the loader: its screens may switch off by Divoom's own idle rule).

## File format

See `tools/toovii-add`. The card holds `VIDEOS/<Show>/<Episode>.tvv` (no list
file; see "Loader and folder scan" below). Each
.TVV is a 512-byte header, raw frames, then the MP3 at a 512-aligned offset.
Default 12 fps: 480 KB/s from a 1-bit 12 MHz card. The player reads frames in
4 KB pieces so the MP3 decoder's reads are not held up, shows each frame when
its time comes (frames are skipped, never shown late in a row) and reads the
next one while the current one is on screen.

## Offline test

`player/host/` builds the same `loader.c` and `player.c` on a Mac with stand-ins for the
stock functions (simulated clock, card folder, screen dumps, keys and an MP3
reader at 16 KB/s). It checks the library, playback timing (picture within
±20 ms of the sound), pause, seek, volume, next/previous and power off.
The stand-in decoder asks for stream stages and announces the stream's end
as the stock one does, logs the gain that would be heard, and stops the test
when a stream has no volume stage or a stage outlives its stream.

## Status 2026-12-17 evening: the player never starts (open)

- The first placement (0x606c864, "the cave") was wrong: that range holds live helpers (0x606c864 has 81 callers, 0x606cc60 has 56). The player now sits in functions that only Divoom's display state machine references (scan: direct calls and branches, every 2-aligned word that points into app.bin, base+offset address forms, tbb/tbh case tables). The regions are listed in player/flash.ld (then syms.ld) and checked by SHA-1 in mkplayer.py.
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

Home menu, music, sleep sounds, radio and screensaver (v22): [findings/07](07-home-music-sleep-radio.md).

## Loader and folder scan (v21, 2026-12-21: built and tested offline, not yet run on the speaker)

Two changes. The card is laid out by name (`VIDEOS/<Show>/<Episode>.tvv`, no
`LIBRARY.TXT`), and the player is a file on the card (`TOOVII.BIN`) that a
small loader in flash reads into RAM, so a new player no longer needs a
flash write.

### Where the player runs

| RAM | Stock use | Now |
| --- | --- | --- |
| 0x107040–0x10EB08 | .data (copied from 0x61af5f0) | same |
| 0x10EB20–0x136340 | bss, zeroed at boot | same, except the two LVGL buffers below |
| 0x10FB86, 40960 B | LVGL draw buffer 1 (set at 0x605cf1a) | the screen buffer, the only one |
| 0x119B86, 40960 B | LVGL draw buffer 2 (its only reference is 0x605cf20) | 0x119B90 TOOVII.BIN (32-byte header, code from 0x119BB0, up to 0x122B80), then 4096 B scratch |
| 0x136340–0x144340 | RAM code, copied from 0x61b70b8 | same |
| 0x144380–0x19FB80 | system heap (malloc 0x6152da2) | same |
| 0x2000000, 2 MB | Divoom's own heap (0x600139c -> 0x6152f02) | the library: one 32 KB block, never freed |

Why buffer 2 is free: LVGL never runs once the ui task is the loader, the
buffer's address appears once in the image (the `lv_disp_draw_buf_init`
call), and p10–p20 already used both buffers as the player's two frame
buffers on the speaker. The player now draws in buffer 1 only and waits for
each frame to leave before it draws the next (40960 bytes at 24 MHz, 14 ms;
in the offline test, frame times and sound positions match the two-buffer
player to within a frame).

Why it can execute: stock start-up (`debug_init` 0x6020e28, called per core
from 0x602114a and 0x615fd40) limits the program counter to three ranges:
mask ROM (0x136cb6), flash 0x6000100–0x61AF5F0 (0x136c76) and RAM code
0x136340–0x144340 (0x136c96(low, high) at 0x6020eb2), then sets bit 4 of
EMU_CON. The patch turns the call at 0x6020eb2 into a call to `lim_hook`
(flash), which calls 0x136c96(0x119B90, high): the same range, starting at
the player. The MPU region debug_init sets on the RAM code range
(0x6020d42, "Cxrw0rw1rw") is left as it is. No cache step is needed: boot
copies the RAM code with a plain word loop (0x6000152) and jumps into it,
and nothing has ever executed from buffer 2 before the loader fills it.
**Not proven offline:** that nothing else forbids executing there (the
limit registers themselves take any bounds: findings/07, "The loader and the
PC limit"). If something does, the speaker resets when the loader jumps to
the player; since v23 the loader then shows "STOPPED" instead of trying
again, and a key press runs the player once with the limit fully open.

### TOOVII.BIN and the loader

`struct bin_hdr` (toovii.h), 8 little-endian words: magic "TVBN", abi 1,
base 0x119B90, size, FNV-1a of the body, entry offset, ~size, version.
`player/mkbin.py` writes it from `player.elf` (linked by `ram.ld` at
0x119BB0; the script refuses a link at any other address or over 36816
bytes) and `mkbin.py --check` verifies a file.

`loader.c` (1.8 KB in flash, where the display state machine was) is entered
from the ui task (0x605cff6 `goto loader_main`). It sets the backlight,
blanks the screen, takes the keys (its own queue, so holding the button
still switches off), calls power-on-picture-over, then every half second
tries `fopen("storage/sd1/C/TOOVII.BIN")`. It reads the header onto its
stack and the body in 4 KB pieces straight to 0x119BB0, and runs it only if
the header fields, the exact length (one more read must give nothing) and
the sum are right. No file after 2.5 s: "INSERT CARD / NO TOOVII.BIN
FOUND". A file that fails: "BAD FILE / TOOVII.BIN ON THE CARD IS DAMAGED.
COPY IT AGAIN", until that card is taken out. It never returns to Divoom's
code. `player_key` and the key trampoline stay in flash; the player's state
begins with the key queue they fill.

### Folder scan

The stock file system is the Jieli SDK's VFS; the FAT operations table is at
0x616049c (+60 fget_name 0x615a258, +64 fget_path 0x615a5d8, +80 fscan
0x615b30a, +88 fscan_release 0x615b522, +92 fsel 0x615beba).

| Call | Address | Notes |
| --- | --- | --- |
| `fscan(path, args, depth)` | 0x6155436 | returns the scan (104 bytes) or 0; file count is the u16 at +68. Arguments parsed at 0x615536e: `-t<EXT…>` types (`ALL` for all), `-s<n\|t>` sort (none/time only: no name sort), `-r` into folders, `-d` folders too, `-m<dir>` leave one out. Depth up to 9. A folder's files come before its sub-folders (0x615aeaa, 0x615b1ec) |
| `fselect(scan, 5, n)` | 0x61554e6 | 5 = by number, n from 1: an open file, or 0 (also 0 once the card is out) |
| `fget_name(file, buf, len)` | 0x615520a | long name: `\U` then UTF-16LE, returns bytes + 2. No long name, or len <= 15: `NAME.EXT` from the 8.3 entry |
| `fget_path(file, scan, buf)` | 0x6155618 | buffer must be 2048 bytes (all cleared). The folders from the scanned folder down to the file the scan is at: `/`, then each folder and a `/`; a long folder name is `\U`, UTF-16LE and a 16-bit `/` |
| `fscan_release(scan)` | 0x61551bc | |

Callers that prove the use: Divoom's clock-face scan (0x604b6fc:
`fscan("storage/sd0/C/clock", "-tALL -sn -r", 9)`, count from +68,
`fselect(fs, 5, n)`, name read and its `\U` checked, close, release) and its
SD song list (0x605249e, on `sd1`: scan with `-t… -sn -r -mJL_REC`, loop
1..count, `fselect(fs, 5, n)`, `fget_name(file, buf, 256)`,
`fget_path(file, fs, buf2048)`, whose result it splits at 8- and 16-bit
slashes). The stock path parser (0x61579b0) takes the same forms.

One stock mistake to step around: `fget_name` hands a long name of fewer
than 7 characters (returned length under 16) to the 8.3 formatter, which
ruins it. The player then asks again with len 13 and gets the 8.3 name (as
stock `file_app_create` does with len 15, 0x61993b8), which for so short a
name is the same in capitals.

The player scans `storage/sd1/C/VIDEOS` with `-tTVV -sn -r`, depth 9, and
keeps the scan open while the card is in. For each file it reads the name
and the path, closes it, and stores: scan number, show (the first folder
under VIDEOS, so season folders inside a show fold into it; a video loose
in VIDEOS is a show of its own), and the file name without `.tvv` and
without a leading "`<Show> - `". Names beginning with `.` (macOS's `._`
files, `.Trashes`) are left out. Shows and episodes are then sorted by name
with numbers in order. A video is opened by `fselect(scan, 5, number)`,
never by path, so any name works. The sound decoder still wants a path
(`file_app_create` 0x619935e opens it itself): it is given TOOVII.BIN's,
and reads the sound through a second handle from `fselect`, which the
player closes after `file_app_stop`. The card going is noticed by
`fselect(scan, 5, 1)` giving 0, once a second.

Names are shown as they are, in the font's capitals: small letters as
capitals, full-width forms (｜) as ASCII, curly quotes, dashes and … as
plain ones, accented Latin letters without the accent, anything else `?`.
The font gained the rest of ASCII punctuation. Long names wrap: three lines
of 25 on the shelf, two of 19 in the list's title, and the selected episode
in full (up to five lines) with its neighbours cut at 25.

Room: about 600 videos in the 32 KB block (8 bytes and the name each; 12 KB
from the system heap if Divoom's heap gives nothing), 200 shows.

### Not proven without the speaker

- Execution at 0x119BB0 after the limit patch (above).
- `fget_path`'s exact output, read from the disassembly (0x615a352) and from
  how Divoom's song list splits it; the player accepts either kind of
  slash and an optional leading `VIDEOS`.
- That Divoom's heap gives 32 KB to this task (falls back to 12 KB).
- How long the scan takes on a real card with hundreds of files ("READING
  THE CARD" shows past 40), and `fselect` by number with a high number.
- One frame buffer in place of two on the real LCD (14 ms a frame less
  time to read ahead).

