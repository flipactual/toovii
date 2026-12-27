# 07 — Home menu, music, sleep sounds, radio, screensaver (v22, reviewed: v24)

2026-12-23. Built and tested offline (player/host, `player-test/run-all.sh`).
**Not yet run on the speaker**, which still runs p20 (all in flash). v23 is
v22 after the first review round and v24 after the second ("Review round 1"
and "2" below; the later is current wherever sections differ). The loader
changed, so the device step is a flash write of the loader (`mkplayer.py`,
image in `toovii-build/v39/`) plus a card copy.
`TOOVII.BIN` is 21 476 bytes of the 36 816 that fit; the loader is 1584 +
613 bytes of the 4038 + 852 it may use.

Addresses are in stock v316086 (`app.bin`, address = file offset + 0x6000100).

## What it does

Power-on goes to the video shelf when the card has videos, as before, and to
the home menu otherwise (no card needed for radio and sleep sounds).

The controls are the same on every screen since v27; the table under
"Controls" in `player/README.md` is the one place they are written (the
tables that were here, with "up: home" on the shelf and left / right as
back / open in lists, are gone with those keys). The sections below still
describe the v22–v26 screens where they say "RADIO OFF row", "TURN RADIO
ON", "SAVE THIS STATION" or name a key; "UI round (v27)" at the end says
what replaced them.

One sound at a time: music, a sleep sound or the radio. It keeps playing in
the menus and while the videos are looked through (the home menu marks its
row and names it at the bottom) and stops when a video starts.

Sleep timer: its time left is on the home menu, the playing screens, the
radio and the screensaver. In its last minute every screen (a video too)
says "SLEEP: OFF IN n S / PRESS A KEY TO STAY ON", the level goes evenly
from where it is to 0, and then the speaker **switches off**. A key in that
minute cancels the timer and does nothing else, and the level comes back up
a step at a time; a turn of the knob is only the volume.

Screensaver: after 2 minutes without a key on any menu or sound screen the
backlight goes to 10 % and the screen shows the time (white, 30 x 35 px
digits), the date, what is playing and the sleep timer, moved to another
place each minute. A turn or press of the knob wakes the screen and does
what the knob does; any other key only wakes it. The time is only shown
when the clock's year is 2024–2099. A video (playing or paused) never dims.
Why 10 % and not more: it is for a dark room, white on black is all the
contrast the panel has, and a brighter backlight lights the room. Whether
10 % is readable is a speaker question; `SAVER_DIM` is the one number.

Volume: the start level is Divoom's saved one capped at 4. Every stream
(music, noise, Divoom's sounds, the radio, a video's sound) starts with its
stage at 0 and comes up one level every 40 ms; so does coming back from
mute, pause and a cancelled sleep fade (a skip inside a video goes on at
the level it was at). A new thing to listen to (music after something else,
a sleep sound, the radio, a video after any of them) starts at no more than
4 whatever the knob was at; the next track of an album and the next episode
keep the knob's level. The old sound is taken to 0 before it is stopped.

## Music

`MUSIC/<album>/<track>` on the card; files loose in `MUSIC` are the album
"TRACKS". Same scan as videos (`fscan`, findings/06) with Divoom's own type
list from its song list (string at 0x60cd0b7): MP1 MP2 MP3 WMA WAV DTS FLA
APE M4A AAC MP4 AMR. Albums and tracks are sorted with numbers in order.

Decoder: the same `audio_dec_file_app` as the videos' sound, fed through our
file ops from a handle the scan opened, type from the extension.

| Format | Type bit | Evidence |
| --- | --- | --- |
| MP3 (MP1, MP2) | 0x1 | in the stock table for this decoder app (0x60d1934) and in the decoder list (0x619e928..0x619ed68); the videos' sound |
| WMA 0x2, WAV 0x4, AAC 0x200 | | in both tables; not yet heard |
| FLAC 0x800, APE 0x1000, M4A/MP4 0x2000+ALAC 0x400000, AMR 0x4000, DTS 0x8000 | | in the decoder list with real ops (flac 0x60f3804, ape 0x60f950c, m4a 0x60ed436), but Divoom plays them through its other music player, not this app: **unproven** |

A file that will not start (event 7) is passed over; three in a row stop the
music with "CAN'T PLAY".

| Stock function | Address | Stock's own use |
| --- | --- | --- |
| `flen(file)` | 0x61550b4 | 12 callers, e.g. 0x6027642, 0x6199d9e (the file decoder's own length op) |
| `audio_decoder_get_play_time(dec+20)` | 0x6192726 | 0x619bc20, 0x60582be; returns seconds from decoder op +20 |
| `audio_decoder_pause(dec+20)` then `audio_mixer_ch_pause(dec+188, 1)` | 0x619237a, 0x61962f0 | this decoder app's own wait handler, 0x6199a04 / 0x6199a12 |
| `audio_mixer_ch_pause(dec+188, 0)` then `audio_decoder_start(dec+20)` | 0x61962f0, 0x6192392 | same handler, 0x61999d4 / 0x61999e2 |
| `audio_decoder_forward` / `_rewind` `(dec+20)` | 0x61923b8 / 0x61923ce | 3 s through decoder op +24 / +28; called three times a press (v23). AAC has neither: the keys do nothing there |
| total time | u32 at dec+48 | decoder.fmt.total_time; 0 when the decoder does not know: then only the elapsed time is shown |

End of a track: the decoder posts event 9 to the task that started it;
`os_taskq_accept` (0x13906e, RAM) runs such a message itself, so `a_evt(9)`
runs in the player's own task during housekeeping, and the next track is
started from there (`snd_service`).

## Sleep sounds

Divoom's sounds are files in the speaker's own storage,
`storage/sd0/D/tone/<name>` (path built at 0x60275b2 from the table at
0x60d6a28). Two kinds:

- 27 MP3s, `Sleep_White_Noise.mp3` .. `Sleep_Bird_Chirping.mp3` and
  `Clock_Whale.mp3` .. `Clock_Forest.mp3` (table entries from 0x60d6a50).
  v23: read by the player and fed to the decoder as frames round and round
  ("Review round 1"); one that does not parse is played as Divoom plays it,
  by its path, and started again at its end (a short gap).
- 8 raw PCM loops, `1_fengce.pcm` .. `8_song_bowl.pcm` (table 0x60c1018),
  which Divoom's mixer (`divoom_white_noise_ctrl_init` 0x60259f8) reads in
  1024-byte blocks and feeds to a 16 000 Hz, 1-channel PCM decoder
  (0x6025fe2). We wrap them as a WAV file that does not exist: 44 bytes of
  header, then 16 kHz 16-bit stereo made from the file as the decoder reads,
  over and over, 1 GiB long (hours; then started again).

The list shows only the files that open on this speaker. Three generated
ones are always there: white, pink (Voss, 8 rows) and brown noise, 32 kHz,
made in the same made-up WAV, about 29 dB below full scale before the volume
stage. The WAV decoder still needs a real file to open first: `TOOVII.BIN`
on the card, or with no card one of the speaker's own sounds.

## Radio

Only one FM chip driver is linked: RDA5807 (device table at 0x6134fe0: init
0x60008d4, close 0x60009d8, set_fre 0x6000ad2, mute 0x6000b72, read_id
0x6000b9a, name "rda5807"), on a soft I2C bus on PB04/PB05
(`soft_iic_init(0)` 0x61860d8, caller 0x60543c2). Divoom's radio app
(`app_fm_task` 0x6054368, never started by us) does, and we do in the same
order:

1. `0x60982d8(1)`: PG00, FM power (callers 0x6054370 on, 0x6054a52 off).
2. `soft_iic_init(0)`, `read_id(dev)`: 1 when the chip answers (IDs 0x5804,
   0x5801, 0x5808, 0x5803). 0: power off again and "NO RADIO".
3. `init(dev)`; we then `mute(dev, 1)` at once (init leaves it unmuted, but
   no stream is open yet so nothing is heard).
4. band word `[0x124f70+444] = 0` (87–108 MHz), `set_fre(dev, f)` with f in
   10 kHz units; returns bit 0 of the chip's status byte at 0x124f70+1510
   (station there). About 55 ms.
5. `0x60982ba(0)`: the amplifier's FM setting (callers 0x60544b8, 0x6054a4c
   back to 1).
6. The sound: the chip's output goes into the MCU's analogue input and
   Divoom's "linein" stream plays it. As at 0x60544e8..0x60545f4: a 444-byte
   block at `[0x124f70+544]`, source 0x18, 44 100 Hz, wait handler 0x60588d8,
   `clock_add(256)` (0x6027f94), `audio_decoder_task_add_wait(0x124f70+2684,
   block+164)` (0x6191f62). The handler builds the stream with a volume stage
   named "music_linein" (0x6058bcc) and, before it starts the stream, calls
   `app_audio_state_switch(1, 16)` (0x6058c3c -> 0x60223c6), which sets that
   stage to the saved music level (0x6022448 -> 0x602219e, the
   `app_audio_set_volume` we already call with the knob's level). So the
   stream opens at the knob's level, not at full.
7. v23: wait for that stage to exist, set it to 0, `mute(dev, 0)`, then up a
   level every 40 ms ("Review round 1"; also the 192 MHz clock call and the
   "radio on" byte, which v22 left out).

Off: mute, `linein_dec_close` (0x605410e, callers 0x6054500, 0x6054a3c),
chip close, amplifier back, power off. Tuning mutes the chip around
`set_fre`. Scan steps 87.5–108.0 in 0.1 MHz and keeps what `set_fre` calls a
station; any key stops it and leaves the saved stations as they were. The bars are the status byte >> 1 (RSSI by the
chip's datasheet, not checked in the code).

Stations are kept in `TOOVIIFM.TXT` at the top of the card: a frequency in
MHz per line, written whole (256 bytes, padded with empty lines) with
`fopen(path, "w+")` and `fwrite` (0x615502a), the way Divoom writes
`storage/sd1/C/songlist.txt` (0x6052546; an 8.3 name at the top of the card,
so no folder has to be made). You can edit it on the Mac. Up to 30. Without a
card the stations live until power-off and the screen says so.

Antenna: nothing in the firmware says what the chip's antenna pin is wired
to. The stock radio app has no "plug in a cable" check, so it is either a
wire inside or the USB cable. Reception is a speaker question.

## Clock

`0x6022da8(struct sys_time *)` reads the chip's RTC under its mutex (10
callers, e.g. 0x602c41e in the wrapper that adds the weekday). The clock
keeps running in the chip's own power domain and holds local time as
Divoom's app last set it (setter 0x6060fba); after a full power loss it
starts from 2020-01-01, which the year test rejects. 24-hour only.

Brightness: `set_brightness` (0x6000f1a) has no lower limit; Divoom's menu
uses 10–100, so the screensaver uses 10.

## Review round 1 (v23)

An independent review of v22 found 20 things. What was done, with the
evidence; "the test stops on" means the stand-in for the stock firmware
(player/host/host.c) ends the run when it sees that.

### The loader and the PC limit

What is proven: the limit registers are per core (`pc_limit1`, RAM
0x136c96, writes low to 0xFFE224 + core * 0x800 and high to 0xFFE220 + core
* 0x800; limit 0 and 2 likewise at 0xFFE21C/218 and 0xFFE22C/228). Stock
gives them unaligned, link-dependent values ((4, 0x20000), (0x6000100,
0x61AF5F0), (0x136340, 0x144340)); the SDK's `pc_rang_limit` takes linker
symbols. Stock itself writes (0, 0x7FFFFFFF) to all three at 0x60017a0 and
goes on running. So the registers take any bounds. They do trap (SDK
debug.h; our v12–v14 PC exceptions on core 1). What cannot be proven
offline is only that nothing else objects to code at 0x119BB0.

Placing TOOVII.BIN inside 0x136340–0x144340 is not possible: the RAM code
fills it exactly (0xE000 bytes copied from 0x61b70b8) and all of it is live.

Chosen: keep the limit, lowered to 0x119B90 (a stray jump still traps), and
make a failure unable to loop. `is_reset_source(n)` (0x6189614; the bits
are filled by 0x6189316 from `main`, 0x6021114) tells how the chip came up;
stock's own "abnormal reset" test at 0x61878e0 asks for 8 (watchdog) and 20
(exception) together, 21 is an assert. After any of the three the loader
does not run TOOVII.BIN: it shows "STOPPED / THE PLAYER CRASHED. / PRESS TO
TRY AGAIN". A key then runs it once with range 1 opened to stock's own
(0, 0x7FFFFFFF) (through `pc_limit1` on this core and by writing both cores'
registers), and the home menu's title is "TOOVII!" so it can be seen that
this happened. So: if the lowered limit is what fails, the first boot shows
STOPPED after one reset, and one key press tells whether the open limit
works. A long press on that screen switches off. (See round 2 for the first
boot after a flash write.)
Not proven: that a write to the other core's limit registers from this core
takes effect (the SDK only ever writes its own), and that the reset-source
bits are set after a PC-limit exception as they are after the others.
Alternative, if the lowered limit fails on the speaker: `lim_hook` calls
`pc_limit1(0, 0x7FFFFFFF)` always (one line, a flash write).

### Sound

- **Start level and ramp** (6): see Volume above. The test stops on any
  stream that opens with its stage above 0, on any step up of more than one
  level while heard ("LOUD STEP"), and on the radio being heard above the
  level it was last heard at ("RADIO LOUD"). Generated noise is 12 dB lower
  than v22 (about -29 dBFS RMS, `check-wav.py`). There is a table of trims
  per source (`trim[]`, levels to take off); all are 0, because Divoom's
  sound files are in the speaker's own storage and in no dump we have, so
  they cannot be measured offline.
- **Radio levels**: the stock handler makes the stage "music_linein" at full
  and sets it to the saved music level before the stream starts (0x6058c3c).
  The chip is muted through all of that; the player waits for the stage to
  exist (`0x13f808(list at Divoom+512, "music_linein")`, stock caller
  0x6026208), sets it to 0, unmutes the chip and ramps. While the radio is
  on, levels are set with `0x13f7ac(list, "music", level, 0)` (what
  `app_audio_set_volume` itself calls at 0x602232a: every stage whose name
  starts with "music"), not with `app_audio_set_volume`, so a fade or a mute
  is never what Divoom saves; the knob's level is saved when the radio stops.
- **Radio start** (3): `0x602586e` (clk_set("sys", 192 MHz); every Divoom app
  calls it on entry, 6 callers) is now called as stock does at 0x6054388
  (boot has already set 192 MHz: round 2). `0x615e8ba` only clears a key-disable flag
  (byte 0x1073e8+3) of Divoom's key handling, which the player does not use;
  `0x6053f3c` fills Divoom's own FM app state (Divoom+440), which only its
  UI reads: neither is called. Found on the way and added: stock sets byte
  Divoom+436 to 1 while the radio is on (0x6054374, cleared 0x6054a40); the
  low-power check "fm" (0x6189f88 -> 0x6056398) reads it to keep the chip
  awake.
- **Pause** (5): stock marks a paused decoder with 0x100 at dec+420
  (0x6199a1a) and clears it on resume (0x61999ca); its close (0x619907e)
  does not look at the mark, so stopping a paused decoder is stock's own
  path. The player keeps the mark the same way. The test stops when the
  mark and the state differ at stop, or when resume is in the wrong order.
- **Skip** (2): now `audio_decoder_forward` / `_rewind` themselves
  (0x61923b8, 0x61923ce), three times a press. Each returns -22 and does
  nothing when the codec has no such entry (AAC) or, for MP3, before the
  first frame is found (byte priv+58 bit 0, 0x618b346); MP3 counts the
  calls (priv+48, 0x618b368), so three make 9 s. The decoder block's
  offsets are now the same macros in the test, which lays out a block of
  the stock size with 32-bit stand-ins for pointers, so the offsets and
  argument order execute. `linein_open` runs in the test too: the stand-in
  checks every field of the 444-byte block against 0x60544e8..0x60545f4.
- **Sleep sounds without a gap** (12): noise and the PCM sounds are one WAV
  of 1 GiB (2.3 h at 32 kHz, 4.6 h at 16 kHz). Divoom's MP3s are fed through
  the player's own read as their frames round and round (after an ID3v2 tag
  and a Xing/Info frame, before an ID3v1 tag) as one 1 GiB stream. An MP3
  that does not parse is played by its path as before and starts again with
  a gap. Not proven: that the MP3 decoder is silent across the seam (the
  first frames after it may lean on the bit reservoir of frames it did not
  just read: a tick at most).
- **Brown noise** (8): the integrator is clamped to ±32767.
- **Voices** (7): `divoom_power_off` (0x60661fa, message 313 -> 0x602b4c2 ->
  0x602938e -> the power-off app 0x6050e48) plays nothing. "poweroff.mp3"
  (tone 9 of the table at 0x60d6a28) is played only at 0x60672e8, at 70 %,
  reached from the flat-battery path (message 323 -> 0x606a1ea -> 0x6066fea)
  in Divoom's own task, which still runs; it is skipped when byte
  [Divoom+1004]+257 is 0 (0x60276b0). The player and the loader write 0
  there every second. The low-battery warning (0x6066fa8) only dims and
  posts a notice to the UI that no longer runs; no caller plays
  "lowpower.mp3". The byte is saved with Divoom's settings at power-off
  (round 2). Not proven: that nothing writes it back between our writes.
- **Sleep fade** (11): over the last 60 s, on the stage only. The test
  checks levels N..0 for N = 1..4 and that Divoom's saved level is still N
  at power-off.

### Behaviour

- **Scan** (9): into the list in memory, with the old one kept aside; the
  file is written only when the scan reached 108.0 and found something.
  Stopped or empty: "THE SAVED STATIONS ARE AS THEY WERE".
- **Stations file** (4): always 256 bytes written from offset 0 (the rest
  line ends) and read back; only the first 256 bytes are read, and only
  lines that are a frequency of the band and nothing else. So it does not
  matter whether "w+" empties a file that is there. Tested with a "w+" that
  keeps the old bytes and with a file of garbage.
- **Two libraries** (13): videos and music each have a 32 KB block and a
  scan. `fscan` allocates per scan (0x615547e), but two scans open at once
  were never tried on the speaker: if the second scan or block is refused,
  the player lets the other library go (music then stops when the videos
  are opened, and its track is the one marked when Music is opened again).
- **Too much on the card**: more than 200 folders, or more names than fit
  32 KB (about 500–600 files), are left out and the screen says so once
  ("TOO MANY").
- **Card out with music on**: the music library is polled each second;
  three read errors in a row with the card gone no longer say "CAN'T PLAY".

### The test program

- The decoder now runs "at the same time": whenever the player is inside a
  file-system call, the stand-in decoder may read through the player's ops
  (guarded against re-entry). Nothing broke.
- Stack: `tools/stackdepth.py player/out/player.dis stock.dis` adds frames
  along the call graph, following calls into stock. Deepest path it can
  follow from `player_main`: 2264 bytes of the 8192 (through `lib_load`,
  whose frame is 472 bytes, into `linein_close`). The file system is called
  through pointers, which it cannot follow; the deepest function anywhere in
  the FAT code (0x6155700–0x615d000) needs at least 1588 bytes, which under
  `lib_load` makes about 2.6 KB plus the card driver. A lower bound, with
  more than half the stack to spare.
- New tests: r4 (scan stopped), r4b (scan finds nothing), r5 (hold to
  remove, yes / no / no answer), r6 (garbage file), r7 (card out during a
  scan), r8 (stream does not start), z3-fade-1..4, z4 (key in the last
  minute), v2 (timer runs out in a video), v3 (knob: mute in menus, on the
  screensaver), h3 (paused, then next / another sound / card out), h4 (skip
  past the end), h5–h7 (music over the shelf; one scan; one block), b1 (230
  folders, 700 tracks), l-crash (loader after a crash). `checks.py` holds
  what the logs and files must show.

## Review round 2 (v24)

Thirteen more things from the second review; where this differs from round 1
above, this is current.

- **A video is a new source too.** `play()` applies the cap (never above 4)
  whenever the last thing started was not a video, and ramps from 0. The
  next episode keeps the knob's level. Test v4 (the reviewer's t5: noise,
  knob to 10, video).
- **Skip and resume in a video.** A skip opens a new decoder stream; it now
  goes on at the level that was just heard instead of ramping from 0 again.
  No pop is expected because every stage is opened at 0 with the stock
  stage's own fade (`dvol_cfg`: fade on, 5 points, step 10) and only then
  given its level, which is how p10–p20 behaved on the speaker. Resume from
  pause ramps from 0 (the knob may have moved meanwhile, and nothing is
  waiting on it). The test stops on a video stream that opens above the
  level a video was last heard at.
- **Flash image.** `mkplayer.py` refuses a base dump, and so an output,
  longer than 0x1D0000 bytes (the code area): the settings behind it are
  never in an image. The v24 image is made from `stock-flash-0x000000.bin`
  (1 900 544 bytes); the newest one is in `toovii-build/v39/` with its SHA-1.
- **Voice setting.** Byte 257 of the settings block is written to
  `sys_config.cfg` with the rest at power-off (0x604fc9a). So the 0 the
  player keeps there is saved: Divoom's spoken prompts stay off, also under
  Divoom's own firmware if it is ever put back, until switched on again in
  its app. Only that byte is touched; the flat-battery power-off is the one
  path that reads it while the player runs (0x60672ec).
- **STOPPED screen.** TOOVII.BIN is read once, then the loader waits; with
  no key for two minutes it switches off. The screen names the reset: (W)
  watchdog, (E) exception, (A) assert.
  **First boot after a flash write:** how the USB updater restarts the chip
  is not in anything we can read. If it does it through the watchdog, the
  first boot shows STOPPED (W) once, and the press that follows runs with
  the limit open ("TOOVII!"). That says nothing about the lowered limit:
  the test of it is the next power-on from off, which must show plain
  "TOOVII".
- **Joystick events.** The scanner sends two or three quick presses as one
  event (4, 5): now that many steps. A direction held (event 1 at 750 ms,
  then repeats) acts. A held press is a press everywhere except on a saved
  station of the radio, where it asks to remove it.
- **192 MHz.** Boot already sets it (0x6022afe: `0x6022ab4(64)` ->
  clk_set("sys", 192 MHz), just before the ui task is made), so round 1's
  "boot leaves 48 MHz" was wrong (0x600065a is only the first, early
  setting). `app_clock_192` is kept: it is what every stock app does on
  entry and changes nothing here.
- **Radio start.** After the stage "music_linein" appears the player waits
  100 ms before it sets it to 0, unmutes and ramps: the stock handler sets
  the saved level right after making the stage (0x6058c3c). The test's
  handler does that 60 ms after the stage appears and stops the run if the
  radio is heard by then.
- **MP3 loops.** The end of the sound is where the last whole frame ends,
  found in the last 3 KB before an ID3v1 tag: an APE or Lyrics3 tag or a cut
  frame is left out. More than 3 KB of such things: no loop, played by its
  path. The test file has a cut frame and an APE tag.
- **The card, once a second.** While a decoder runs, the player no longer
  opens a file from a folder scan to see that the card is there (the
  decoder reads through a file of that scan in its own task): it opens
  TOOVII.BIN by its path instead, as it did for other reasons already. The
  test stops when a scan is used while the decoder reads through it.
  Not proven: that an open by path is safe beside the decoder (stock's own
  screens do it while its player plays, e.g. the song list, 0x6052546).
- **Sleep timer.** A turn of the knob in the last minute is the volume and
  does not cancel; any other key does. The banner says "PRESS A KEY TO STAY
  ON".
- **Stations file.** A line may have anything after its number ("89.1
  BBC"). Saving writes the numbers only, so such names are lost when a
  station is saved or removed on the speaker.
- **Radio rows.** "RADIO OFF" is the first row; the screen opens on the
  second, so a press never switches off by accident, and from any list
  "off" is one step up from the top.
  (v25: the row is "TURN RADIO OFF" / "TURN RADIO ON", see round 3.)

## Review round 3 (v25)

### What Divoom's own task can still do by itself

Only the screen task is ours. Divoom's main task ("divoom-main", entry
0x606a366, made at 0x602538c) still runs every 10 ticks and calls
0x606997a (at 0x606a3a2), which runs the alarm, sleep-aid, countdown and
power state machines. What that can sound or switch on, and what v25 does
about each (all in `mkplayer.py`, list `QUIET`; every new encoding is one
Divoom's code uses itself, and `mkplayer.py` refuses if the old bytes
differ):

| What | Where | v25 |
| --- | --- | --- |
| Alarm rings: tone 44 or the chosen one for 900 s through 0x6027734. Tones 10–45 ignore the voice setting (0x6027682). | The RTC alarm event (0x6056b9c, type 4, 0x414C4D00) -> 0x602b58a -> 0x6026d4c -> `divoom_alarm_ctrl_active` 0x605d2b2 sets the state byte [Divoom+3861] to 1; the state machine 0x60692fa then calls `divoom_alarm_ctrl_start_alarm` 0x60688d2 (0x6069328, 0x60693c4) -> 0x605d54e | 0x605d2b2 `7504` -> `8000` (rts): the state never leaves 0. 0x60688d2 `7904` -> `8000` as well. Both callers ignore the result. With the state never 2 or 3, the re-ring at 0x606937a and 0x60694bc cannot be reached. |
| The RTC alarm is set for the next alarm, also at power-off (0x604f41e, 0x604f470 -> 0x604ad38), which is what would switch the speaker on at alarm time | 0x604ad38 | 0x604ad3e `1457` -> `1497`: always the branch for "no alarm" (0x604adae: `0x604ad18(0)`, alarm off) |
| Sleep aid starts its sound (0x6027734 or 0x605d4f8) | state [Divoom+1876] = 1 -> 0x6069542 -> 0x60689dc; also 0x606b040 | 0x60689dc `7404` -> `8000`. The state is zeroed at start (0x604c512) and only menu or app handlers set it, so this is a second lock. |
| Switch to Bluetooth mode after 1800 s with nothing playing, when the app id [Divoom+22] is 5 | 0x60690f2..0x6069124 -> 0x6026084(0) | 0x6069112 `00ec4620` -> `24874620`: always the "not yet" branch (0x60691a2) |
| Bluetooth made discoverable or connectable; BLE advertising | `hci_discoverable_control` 0x614b55e, `hci_connectable_control` 0x614210c (the only two senders of Write_Scan_Enable, through 0x6170036); `ble_adv_enable` 0x6002340 (the only user of op 1 of 0x61404a0) | 0x614b570 and 0x614211e `8041` -> `2416` (v26; v25 had `8040`, an encoding stock never uses): `r4 = r2` in place of the branch over the `r4 = r2` that follows, so the bit can only be cleared. 0x6002344 `0416` -> `4420` (r4 = 0): it only disables. So there is no window: from the first instruction nothing in this firmware can switch them on. The loader's `idle()` and the player still call all three with 0, since v26 no sooner than 2 s apart and not in the first seconds (round 4). |
| Power-on tone | 0x60672e8 | skipped when the voice byte is 0 (0x60276b0), which is saved as 0 since v23 |
| Power-off and flat-battery voice (tones 9, 49), prompts 0 and 8, tone 46 | 0x6067696, 0x6029078, 0x60277b2, 0x6068fd6 | governed by the voice byte: level 0. 0x6027734 itself is not patched: the flat-battery power-off waits for its end callback. |
| Countdown tool (tone 41, 5 s, ignores the voice byte) | 0x60696ae, when [Divoom+720] status is 1 | set only from Divoom's menu or app: not reachable (no Divoom screen, keys go to the player, Bluetooth off). Not patched. |
| Focus timer (ids 0x20000001+n) | 0x6069eea, 0x6069f42 when [[Divoom+804]+480] is not 0 | the same |
| White-noise countdown | 0x6068810 | only counts down to a power-off, and only in app 14 |
| Idle power-off | 0x6069228 -> 0x60661fa, counter [[Divoom+736]+12] against the setting [config+332] | the player zeroes the counter every second (`IDLE_STATE[3]`), as before. The loader does not (v25's note here said it did): on INSERT CARD, BAD FILE and STOPPED Divoom's own idle power-off stays as it is, which suits a battery. It runs only if the setting is not 0 and [[Divoom+736]+6] is 0 (0x6069210), ends in the same 0x60661fa the loader's own power-off calls, and says nothing: the loader keeps the voice byte at 0 on every pass. |
| Hourly chime | — | none in this firmware (no string, no path) |
| Charger, card, battery-low, Bluetooth-connect tones | — | none found outside the prompt wrappers above (voice byte); the event handlers were not each traced |
| Wi-Fi | — | no driver or network stack in app.bin (no ssid/wpa/lwip/dhcp/sdio strings); only Divoom's app-protocol command names |

The alarm list is not in the flash dump: it is read from
`storage/sd0/C/divoom_alarm_config.cfg` in the speaker's own storage
(0x604d28c, string at 0x60c51da). `~/fullstock-0-1FE000.bin` holds no alarm
text at all, so whether this speaker has an alarm stored is not known
offline; with the patches it does not matter.

The v25 image differs from stock in exactly: the two header CRC pairs, the
five v21 patches, the two loader parts, and the eight above (checked with
the reviewer's `fdiff.py`).

### The watchdog and a large card

`wdt_clear` is 0x6001824. The main watchdog is set up at 0x6021022 with
index 14 of the table at 0x60b6198: 16.4 s. (The P11 side has its own, whose
time is in its own firmware; unfed, the speaker reset "a few seconds" into a
video in p2.) The stock scan feeds it itself: `fscan` 0x6155436 -> fat op
+80 -> 0x615aeaa, whose loop calls the feed (0x601faba) for every directory
entry at 0x615af36; `fselect` goes through the same loop. So the number of
files and folders cannot starve it. The player's own sort feeds it every
32 entries. The test program now measures the longest unfed time: 45 ms on
the big card (230 folders, 700 tracks).

What does not feed it is the stock seek (no feed in 0x6159de0), and the
player seeks to a video's sound at the end of the file on every start and
skip. The test program charges 1 ms a megabyte walked (a guess, on the slow
side): 2.3 s for a file of 2 GiB, the longest gap in all scripts. Not timed
on the speaker; the 1.7 GiB episodes played on p20 without a reset.

### TOOVII.BIN

- **Paused video started again** (3): `begin_at` ramps whenever the sound
  starts from silence (the video's start, a pause's end, Up or a triple
  press while paused, the sound having ended), and `audio_start` when
  finding the place took 250 ms or more.
- **Radio hold** (4): `fm_hold` keeps the chip muted through a scan and a
  retune whatever `vol_apply` is called for (the ramp's ticks were what
  unmuted it). After a scan the level comes up from 0.
- **Repeats** (5, 6): on the video and track screens only left and right
  repeat (held, or pushed two or three times). A press is never repeated.
  The key queue and any repeat are dropped whenever the screen changes.
- **Radio screen** (7): opens with the radio as it was. Off: "TURN RADIO
  ON", the stations (press one: on, at that station), "SCAN FOR STATIONS";
  with no station saved the scan is the first row. What plays stops only in
  `radio_on`.
- **Power-off** (8): IO long press with value 1 only (player and loader).
  The knob's press held is a mute.
- **Levels** (9, 12): `src_vol[]` keeps a level for videos, music, radio
  and sleep sounds for as long as the speaker is on; the first use of each
  is capped at 4. Leaving a video for the shelf ends "the next video is not
  new". With nothing playing the knob moves the level of what played last.
  This is where items 9 and 12 of the review pull apart: a video chosen
  again after browsing comes back at the level videos were left at, not at
  4, because that is what "remember the last level per source" means; its
  first use is at 4 at most, and it always ramps.
- **Noise loudness** (12): four converted episodes measure -24.4 to
  -24.8 LUFS (BS.1770; mean RMS -27.5 to -27.9 dB, peaks -3.5 to -8.1 dB).
  v24 noise: white -22.8, pink -25.3, brown -35.2 LUFS. v25: white -24.6
  (x13/256), pink -24.6 (x13/512), brown -25.7 (x3/4, 9.5 dB up; RMS
  -19.3 dB, peak -7.6 dB, cannot clip). "-57 dBFS at the cap" was the level
  after the volume curve at 4, which takes the same 28 dB off a video.
  Divoom's own sleep sounds and the radio are not measured (trim 0).
- **Radio off** (13): stage to 0, 120 ms, then the chip's mute and the
  stream.
- **Knob** (14): clicks up are kept and taken one every 40 ms; down is at
  once and drops any still waiting.
- **Long videos** (10): the player refuses a file whose pictures or sound
  reach past byte 0x7fffffff ("TOO LONG / ADD IT AGAIN: TOOVII-ADD");
  one that ends exactly there plays. `toovii-add` writes a video that
  would be over 2046 MiB (about 70 minutes at 12 fps) as "Name (Part n)",
  cutting the sound on MP3 frames (made without a bit reservoir); a loose
  video's parts go in a folder of their own so they play in a row.
- **Screens** (15): MUTE mark on a video once the bar is gone; "UP: HOME"
  on the shelf; a second hint line on the radio ("BACK: RADIO STAYS ON" /
  "BACK: LEAVE IT OFF"); a key in the sleep timer's last minute also wakes
  the screensaver; the no-card and empty-folder screens say "ANY KEY: BACK
  TO HOME".

### The test program

New refusals: a stream that opens above level 0 after 300 ms of silence
(LOUD REOPEN, radio too); a kind of sound heard above 4 on its first use, or
above what the knob has since added (LOUD CAP); a Bluetooth call that
switches on; 4 s without feeding the watchdog. It counts the player's
blocks of memory and open files (six rounds of everything leave what one
round leaves: 3 blocks, 0 files), and its clock rolls months and years.
New scripts: v5, v6, v7, v9, k2, k3, k4, r10, u1, u2, m0, m1, b2, l-knob,
`parts.py`; sheet `n-round3.png`.

## Review round 4 (v26)

### Flash

| What | Where | v26 |
| --- | --- | --- |
| The speaker calls the last paired phone at power-on. Divoom's start-up (0x6028652..0x602865c) loads the stored phones, `0x60273e2` arms 60 s ([Divoom+3048] = 60000) when one is stored and config byte 259 is not 0, and `0x60274ae` then sends Bluetooth command 1 (connect to this address) every 6 s through `0x61413f2`. 0x6028cc6 sends command 0 (connect to the stored list). | the Bluetooth task's dispatcher 0x614b63a: table at 0x614b700, case 0 at 0x614b72e, case 1 at 0x614b9b4, case 3 (0x614b9b0, the same for SPP) falls into case 1 | 0x614b72e `bfeac0a8` and 0x614b9b4 `bfea7da7` (both `call 0x61408b2`) become a 4-byte goto to 0x614bfea, the dispatcher's own exit, which takes the command off the queue. It is where stock itself goes from both places when 0x61408b2 answers non-zero. Commands 0, 1 and 3 do nothing. |
| Anything else that would open a connection to a phone: every outgoing L2CAP channel (SDP, A2DP, AVRCP, HFP, SPP; eight callers) goes through 0x61445ca | 0x61445d4, `call 0x614301a` (get a channel block) | `bfea21f5` -> `40204020` (`r0 = 0` twice): the path stock takes when it has no block to give (`r4 = r0; if (r4 == 0) goto 0x6144688`, return). With the three commands gone and the scan bits clear-only nothing should reach it. |
| BLE as a central: the BLE task's dispatcher 0x614c93a has a "create connection" case (30, at 0x614cb60) -> 0x616ea1c, which posts HCI 0x200d | 0x616ea1c | `1004` -> `8000` (rts). One caller, which ignores the result. Who would send case 30 was not found (0x61404a2 is reached through a pointer). |

Not patched, on purpose: **0x6027400**. The review proposed `7059` -> `f799`
there so that the 60 s are never armed. That hangs Divoom's task when a
phone is stored: `0x60274ae` loops (0x602750c..0x6027534) until either the
60 s are armed or the count of stored phones still to try
(`0x61416e8(0)`, bits 3..5 of byte 314 at 0x12be98) is 0, and the only
thing that counts it down is `0x614174e(1)` at 0x6027404, behind the
patched branch. With the branch always taken the count never falls, the
60 s are never armed, and the loop never ends (it also posts command 18 on
every turn). So the 60 s are left as they are: this is the path stock
takes when the phone is not in range, 6 s steps that each send command 1
(now nothing) and `0x6027428(0)` (commands 12 and 14, scans off), then the
next stored phone, then `0x6027428(1)` (commands 13 and 15, which ask for
the scan bits on and can only clear them). Nothing in it waits for an
answer: `0x61413f2` only puts a byte in a 16-place queue, and the
countdown is by the timer (0x615f004, 6000 ms), not by a page-timeout
event.

Other paths looked at: reconnecting after a lost link (0x6028dea..0x6028f74)
is in the handler of events from a link, which cannot exist; page and
inquiry scan are the two clear-only bits; commands 13 and 15 are covered by
the same. Not followed: every HCI command the stack could send by itself
(remote name request, inquiry); those make no link to a phone.

**The loader's Bluetooth calls** (3): each HCI call posts to the
controller's task and, for as long as the answer is "queue full" (21),
waits two ticks and posts again (0x6164732). Any other answer, such as no
such task yet, is dropped. `idle()` now calls the three not before 3 s
after it starts and then once in 2 s (`keyq.bt_ms`); the player calls them
2 s after it starts, every 2 s four times, then every 10 s, and no longer
at its start. The test program refuses a call in the first 2 s or within
2 s of the last.

**An alarm armed before the flash** (4): nothing added to the loader. With
v25's patch at 0x604ad3e, `0x604ad38` always ends in `0x604ad18(0)`: device
ioctl 38 with 0 on the RTC, stock's own "no alarm". It is called at every
start: Divoom's init 0x6054fb6 opens the RTC (0x60557e2), then
0x60559f6 -> 0x604db86 -> 0x604c350 -> 0x604d4ce -> `0x604add4`, every path
of which ends in `0x604ad38` (0x604b06c, 0x604b088, 0x604b0b4); and at
power-off when an alarm had been stored (0x604f41e, 0x604f470). So the
first start after the flash should clear an alarm armed before it, and the
speaker would then not switch itself on for it at all. Not proven: that
ioctl 38 with 0 clears an alarm already in the RTC's registers (it is what
stock does when the last alarm is deleted), and that no early way out of
0x604c350 skips the call (four jumps pass over it: 0x604c4a8, 0x604c8c8,
0x604c92e, 0x604c946, not followed). If it does switch itself on once, it
comes up in the player, silent.

### TOOVII.BIN

- **Clicks still to come** (5): `up_n` is cleared in `source_cap`,
  `snd_stop` and `video_close`.
- **A first start that fails** (6): `source_cap` notes a first use
  (`src_new`). It counts only when the decoder says it runs (event 6,
  `source_settle` in `snd_service`), when the radio's stream is up, or
  when a video is open. `source_undo` (a video that will not open, a
  track or sleep sound the decoder refuses, at once or by event 7, the
  radio's stream not starting) puts the kind back to "not used yet" and
  the knob back to "nothing chosen". A track that starts by itself after
  one that would not play is capped as a first use again (`source_used`
  in `dec_open`): an album whose first tracks are all broken leaves the
  knob at 4 at most, and the next album starts there (v13; the review's
  own script reached level 5 of 4 before this).
- **A scan that switched the radio on** (7): `radio_scan` switches it on
  itself when it is off, and off again when nothing was saved (STOPPED,
  NONE FOUND). Started with the radio on, it leaves it on.
- **No FM chip** (8): `radio_on` asks the chip who it is before it stops
  anything. What plays is taken to level 0 first (120 ms), because the
  chip's power, the 192 MHz clock and the bus are switched under it; with
  no chip it comes back up a level at a time and plays on. On the speaker
  that is about a third of a second of silence in the music.
- **The radio's first level** (9): the saved level is set to 0 before the
  stream opens, so the stage the stock handler makes holds 0, not the
  knob's level, while the chip is muted. The knob's level is saved again
  (`app_audio_set_volume`, which also sets the stage) only when it is the
  level heard (`vol_apply`); the test program stops if the handler is
  given anything but 0.
- **The knob on "any key" screens** (10): `next_key` gives the knob's
  turn and press to `knob()` and reports no key. The scan, "REMOVE?" and
  the notices use it.
- **Screen changes** (11): `flush` takes out the joystick's and Back's
  events only (it overwrites them in place, between `kt` and `kh`, which
  the key scanner's side does not touch). The knob's turn and press and
  the power button's hold stay.
- **The knob before anything is chosen** (12): the second of the two
  ways offered. Until something has been chosen to listen to (`src` 4),
  the knob stops at 4: it sets the level the first thing starts at, and
  the number on the screen is the one used. Chosen over showing each
  source's level because on Home there is no source yet to show the level
  of, and one rule ("nothing chosen: 4 at most") is easier to hold than a
  number that changes with the row. Still as before: once something has
  played, the knob with nothing playing moves the level of the kind that
  played last, and a kind not used yet still starts at 4 at most.

### toovii-add

- **Parts** (13): every part is written as `.toovii-<pid>-<n>.part` and
  they are renamed when all are whole, the last part first, so "Part 1"
  is there only when the rest are. Each part's header says which part it
  is and of how many (two u16 after `audio_delay_ms`; the player does not
  read them), and "already there" wants them all. Leftover `.part` files
  are removed at the next run.
- **Long names**: the player keeps 127 characters of a name. A part whose
  name would be longer is cut before " (Part n)", so the number is always
  shown and two parts never have the same name on the speaker. The cut
  also keeps the whole name inside the five lines of 25 the list shows
  for the chosen row (`shown_whole`, the player's own line breaking), so
  "(Part n)" is on the screen and not behind the dots (the stock
  scan gives files in directory order, not by name, and the player's own
  sort would have nothing to tell them apart by).
- **Clusters** (15): a note when the card's clusters are under 16 KB
  (`statvfs` of a FAT or exFAT volume; not tried on a real card here).

### The test program

- The watchdog check: `fscan` and `fselect` now check the time since the
  last feed before they count as one (they did not).
- A seek costs 2.5 ms for every 512-byte sector of the FAT walked (128
  clusters; from the file's start for a seek back): 2.56 s to the sound
  of a 2 GiB video with 16 KB clusters, 10.2 s with 4 KB (`HOST_CLUSTER`),
  which the 4 s line stops (`b2-4k`). The longest seek is on each
  script's last line (`seek=`).
- New refusals: a Bluetooth call in the first 2 s or within 2 s of the
  last; the radio's stage made with a saved level other than 0.
- The script file may have 8192 steps (it had 256, and wrote past them).
- The review's own 68 scripts, on five cards each, run clean (340 runs).
- New scripts: r11, r12, r13, v10, v11, v12, v13, k5, b3, `add-test.sh`; new
  checks on r4, r4b, r1, r10; sheet `n-round4.png`. Each of the player's
  fixes was taken out again in a copy and the script for it failed
  (items 3, 5, 6, 7, 8, 9, 10, 11, 12).

## UI round (v27)

Asked for by the owner before any device test: no position counts, icons
for the controls, no black bars, a card icon, no "TOOVII" or hint labels,
Up never Home, and one control scheme. Nothing here calls a stock function
that v26 did not call; the changes are in what is drawn and in which key
does what.

- **Control scheme**: `player/README.md`, "Controls". Checked on every
  screen by `player-test/walk.py` (scripts `x1-walk`, `x2-warn`): on each of
  shelf, Home, episodes, video (playing, paused), albums, tracks, track,
  CAN'T PLAY, radio list, station (on, off), REMOVE?, SAVE?, SCANNING, sleep
  list, sleep sound (playing, stopped), screensaver and INSERT CARD the knob
  turned down and up changes the level by one each and no screen, the knob
  pressed twice mutes and unmutes, and Back gives exactly the screen one
  level up (nothing at Home; on the screensaver it only wakes). Two changes
  to `player.c` made the test fail as it should (the knob's press made a
  joystick press: 92 faults; Back ignored in the radio's list: 30).
- **Changed keys**: Up on the shelf, left / right in lists, "any key" on
  notices and to stop a scan, and the knob's double / triple press as next /
  previous are gone. A notice closes on Back (or after its 3 s); a scan stops
  on Back, with no "STOPPED" notice; "REMOVE?" is yes on the joystick's
  press and no on Back or after 10 s. In the timer's last minute the knob's
  press now mutes as well as keeping the speaker on (before: only kept it
  on), so "the knob's press is the mute" has no exception.
- **Radio**: a list (saved stations, TUNE, SCAN) and a playing screen, like
  music's tracks and track. "RADIO OFF", "TURN RADIO ON" and "SAVE THIS
  STATION" rows are gone: press on the playing screen is off / on, and the
  press held asks "SAVE?" (or "REMOVE?" on a saved one). Saving now asks
  first, because a held press always does.
- **Sleep sounds**: a list (the timer's row, the sounds) and a playing
  screen; up / down there is the previous / next sound.
- **Drawing**: icons are in `font.py` (`ICONS`, nine rows each, drawn as
  characters 0x80.. by `text()`); `hint_strip()` and `panel()` in `toovii.h`
  draw the strip and the message screens, so a change to the look is in one
  place. The loader takes only the first three icons (card, joystick press,
  power) to stay inside its flash regions.
- **Loader screens** changed (icon, no "TOOVII", no "GOODBYE": the power
  icon), so the flash image is new: `toovii-v27-flash.bin`. "Try again"
  on the STOPPED screen is the joystick's press only (it was any click).
- **No black bars**: `toovii-add` fills the screen by default (scale to
  cover, cut the overhang equally from both sides); `--fit` is the old
  behaviour. It also takes a `.tvv` with bars as its source and re-cuts it.
- **Found on the way, with a real 1.5 GiB episode in the test program**
  (making the previews): two skips waiting in the line went 4.2 s without
  the watchdog fed (the test program's limit is 4 s; the chip's is 16.4 s),
  in v26 too. Two causes, both removed. `audio_start` now feeds the watchdog
  before its seek to the sound. And the test program's decoder reads the
  first 44 bytes of the sound and goes back to its start, which on FAT is a
  walk through the file from its beginning, as long as the seek to the
  sound itself (2 s for that episode), with the picture already running:
  the player now keeps the first 256 bytes of the sound when it finds it
  (`ahdl.cache`, which the PCM sleep sounds already had) and gives them from
  memory, so going back there costs nothing. Whether the stock MP3 decoder
  does go back is not proven from the disassembly; if it does not, the
  kept bytes change nothing. Tests: `b4-two-skips` (no "seek back" in the
  log; v26's player has two), `b5-video-sound` (the decoder is given the
  file's sound byte for byte from start to end; a wrong byte in the kept
  part fails it), and "no seek back" on `b2-2gib` and `b3-long-parts`.
- **Not proven without the speaker**: how readable the 9-pixel icons are on
  the real panel. Everything else here is drawing and key handling, which
  the host program runs as the speaker does.

## Hints, v28

The owner could not read v27's icon-only strip ("I have no idea how to read
your control icons so no one else will either"). v28 replaces it:

- The controls, from photos of the speaker and the ixbt.com review: three
  in a row under the screen, the knob at the left (small, ridged), the Back
  button in the middle (small, plain), the joystick at the right (large,
  in a collar).
- A hint is a picture of the control and a word (SEEK, TRACK, EPISODE,
  STATION, TUNE, CHANGE SOUND, BACK, STOP, YES, NO, PRESS: PLAY, HOLD:
  REMOVE ...). One to three lines of 16 px at the bottom; Back at the left
  of the last line, the joystick's press at its right.
- The 28 small icons of v27 are 12: the joystick (plain, left/right,
  up/down), Back, card, power, play, pause, stop, moon, volume, mute. The
  flag for a saved station, the square for "radio off" and the large play /
  stop marks on a sleep sound are words now.
- "POWER OFF IN n S" (it said "OFF IN"); a space between the speaker and
  the level.
- Read cold by fresh readers with the screenshots and one sentence, four
  rounds, two readers each. Round 1 (a ball-on-a-stick joystick, no word
  for press): hints read, but the stick "looks like a pawn" and a bare
  stick did not say press. Round 2 (ring, arrows beside it, PRESS: and
  HOLD:): all read; up/down arrows beside the ring were weak. Round 3
  (arrows above and below; a different, four-pointed mark for press): all
  read; the press mark "looks like move four ways". Round 4, the final
  set (one ring for all three): every hint read correctly by both. Still
  open in every round: nothing in the ring says joystick rather than knob
  (readers put it at 50–70 % from the picture, and got it right), the knob
  has no hint, and browse screens have none.
- The loader's STOPPED screen says "PRESS: TRY AGAIN", so the flash image
  is new again (v28).

## Round 6, v29

A sixth review (a fresh reviewer; scripts and mock-ups kept outside the
repository) found the device side sound and the screens not ready. What
changed:

Behaviour
- The first use of the radio is capped at 4 as every kind is, but turns of
  the knob made while it started (silent) were still in the line and took
  it higher at once: they are dropped when it starts (`drop_ups`). A turn
  up during a scan (silent) is not taken (`knob`). The host counted such
  turns as heard; it does not now. Tests r14-start-ups, r15-scan-ups: with
  either fix taken out the host stops with LOUD CAP.
- Home, Sleep sounds (straight to the sound), down, Back: Back was
  swallowed, because the list looked for the playing sound again. One
  `break`; walk.py now enters every playing screen from its list and from
  Home, and takes this path (with the `break` out it fails).
- Back pressed twice or three times quickly did nothing; it is that many
  levels (k6-back-twice).
- The loader's STOPPED takes the joystick's press however the key scanner
  tells it (held, twice) and any click (l-crash4..7).
- "REMOVE?" / "SAVE?" draw the timer's warning as notices do
  (r16-ask-warn).
- 30 stations saved: the hints do not offer `HOLD: SAVE`, and a held press
  says LIST FULL (r17-list-full).
- toovii-add, a .tvv made again: one that is cut short, or that ffmpeg
  stops on, ends with an error and no video (it made a shorter one, or one
  without sound, with nothing said). add-test.sh.
- The speaker starts at Home.

Screens
- The knob has a picture and a line (`VOLUME`, `PRESS: MUTE`) wherever
  something plays; the joystick is a cross, with arrow heads outside it for
  a direction.
- Which way is next: tried as arrow heads on the joystick's picture (a
  large head above for "prev", below for "next") and as words. Four fresh
  readers, each with one variant, two at the screen's real size (160x128)
  and two at 4x: at 4x both variants read; at real size the reader of the
  arrows could not tell the two pictures apart ("which direction is which
  60 %") and the reader of the words read them at once. Words it is: `UP:
  PREV  DOWN: NEXT`, which costs a fourth hint line on a paused video and
  on a track.
- The radio: up is the next station up the dial (it was down).
- The row that is heard has an orange speaker (a triangle read as "push
  right"); the timer's row says `TIMER:` and, selected, `PRESS: CHANGE`;
  the crash screen says `CODE A`; Home's first row, STOPPED and the
  loader's INSERT CARD say `HOLD: POWER OFF` at the Back arrow; the sleep
  timer's time left is on Home's last line.
- The timer's warning is the whole screen except over a video (see
  README).
- No "10 EPISODES" on the shelf, no "n FOUND" while scanning; a finished
  scan says "n FOUND" once.
- Readers of the final set (three fresh ones, two at real size): every
  hinted action read correctly by all three. Confidence that the right
  control was meant: Back 85–92 %, knob 80–95 % (the picture alone reads as
  a dot or a clock face; the word VOLUME carries it), joystick directions
  80–85 %, and the joystick's press 65, 70 and 80 %: a plain cross is taken
  for the joystick by elimination. A cross in a ring was tried for that and
  read no better (65, 70 %) while making the three joystick pictures harder
  to tell apart, so the plain cross stayed. Below the 75 % aimed for, and
  open.

## v30: the controls come and go

Flip, of v29: "Don't need all those controls displayed on screen all the
time". They show for 4 s on entering a screen that has them and after a
key that is not the knob; a video has them only paused; questions and
errors keep theirs (README, "What the screens show"). The knob's line is
shown once, with the first panel after power on, and is not in the others:
the knob is the same everywhere and the volume answers on screen when it
is turned. The panel lies over the screen, which is laid out for being
without it: the radio has a dial under the frequency, a sleep sound is in
the middle of the screen, a track's name is large.

h9-hints follows the log ("hints on / off t="): on at Home's entry, off
4 s later, not on for the knob's turn or press, on for a key, with the
knob's line on the first track screen only, off when a video starts, not
on for a seek in a video that plays, on when it is paused, off 4 s later
while still paused, not on when it plays again. With the knob made to
bring them, or the "paused" condition taken out, the test fails. The
loader is byte for byte v29's, so v29's flash image stays; only TOOVII.BIN
is new. Not read by fresh readers; the pictures and words are v29's.

## Offline evidence

`player-test/run-all.sh` (all pass), sheets of screens in
`player-test/`: `n-shelf.png`, `n-lists.png`, `n-loader.png` (with the
STOPPED screen and "TOOVII!"), `n-home-music.png`, `n-music2.png`,
`n-sleep.png`, `n-radio.png`, `n-radio2.png`.

`check-wav.py` on what the test decoder was fed: white 0.0, pink -3.5, brown
-6.0 dB per octave, both channels equal (levels: round 3); the PCM
wrap is sample-exact over 3.6 loops. The MP3 loop is byte-exact over 6 turns
(`checks.py`, against the frames the fixture was made from).

The test stand-ins refuse: two streams at once, a stream without a volume
stage or opened above level 0, a step up of more than one level, pausing
while audible, tuning or opening the radio stream unmuted, the radio heard
above its last level, the chip used before power / bus / ID / clock / the
"radio on" mark, a line-in block that differs from Divoom's, power-off with
sound still on or with Divoom's voices on.

## Not proven without the speaker

1. v21's loader and folder scan have still not run on the speaker; now also
   the crash guard: the reset-source bits after a real crash and after the
   USB updater's restart, and the write to the other core's limit registers.
2. Which sleep sound files exist in the speaker's storage, and how loud
   they are against the noise (the trims are 0).
3. The stock WAV decoder accepts our made-up header and a 1 GiB length.
4. The MP3 loop at its seam; that the decoder does not mind a 1 GiB "file".
5. Any music format other than MP3; elapsed/total time values; how far
   three forward/rewind calls really move.
6. Pause/resume of this decoder app from our task (stock does it from its
   wait handler), and stopping it while paused.
7. Two folder scans open at once (the fallback is there if not).
8. Opening `storage/sd0` files while a decoder has the same file open.
9. Radio, all of it: that an RDA5807 is fitted and answers, PG00 is its
   power, the line-in route (source 0x18) carries its sound, that the stage
   "music_linein" appears within the 2 s the player waits, no thump when the
   stream opens (since v26 the stage holds 0 from the start, if the stock
   handler takes the saved level as read at 0x6058c3c), the RSSI bits,
   reception and the antenna. That asking the chip who it is while music
   plays (at level 0) does not disturb the music: power, clock and bus
   change under a running decoder.
10. Writing `TOOVIIFM.TXT` at all (a new 8.3 name with "w+", as Divoom
    writes songlist.txt).
11. That the joystick's press sends a long-press event (type 1, as the
    other keys of the same scanner do); if not, a station cannot be removed
    on the speaker (it can still be edited on the Mac). That its double and
    triple events are 4 and 5 as the knob's are.
12. The voice setting byte staying 0 between our writes. It covers Divoom's
    prompts only (tone ids under 10 and 46–49): tones 10–45 and 240 ignore
    it, which is why the alarm is patched out in v25.
13. That the clock holds the right time; backlight at 10 % readable and not
    flickering; text sizes on the real panel.
14. v25's eight patches and v26's four have not run: that the RTC alarm
    event really comes through 0x602b58a, that nothing needs
    `ble_adv_enable(1)`, the scan bits, Bluetooth commands 0, 1 and 3 or an
    outgoing L2CAP channel to boot, and that the dispatcher's case 1 is
    the only way a stored phone is called at power-on (the senders of
    commands 0 and 1 were listed; the stack's own lower layers were not
    read to the HCI command).
15. Which app id Divoom's task is in under the player ([Divoom+22]); the
    30-minute switch to Bluetooth mode is patched out whatever it is.
16. How long the stock seek takes to the end of a 2 GiB file, against the
    watchdog (it does not feed it): the test program's 2.5 ms a FAT sector
    is a model, and whether the stock seek walks on from where the file
    is, or from its start each time, was not read.
17. That noise at these gains sounds as loud as talk on this speaker: the
    match is by BS.1770 on the samples, not by ear, and a small speaker
    gives brown noise's bass less than the measure assumes.
18. That Divoom's idle power-off does run on the loader's screens (what
    stock counts as idle there, and the setting's value on this speaker).
19. toovii-add's reading of a real card's cluster size.
