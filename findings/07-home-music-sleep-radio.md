# 07 — Home menu, music, sleep sounds, radio, screensaver (v22)

2026-12-23. Built and tested offline (player/host, `player-test/run-all.sh`).
**Not yet run on the speaker.** Everything is in `TOOVII.BIN`; the loader in
flash is byte-for-byte the v21 one (same `part-text.bin` and `part-r_main.bin`
from a build of commit 8bef76c and of this one), so the device step is a card
copy. `TOOVII.BIN` is 17 092 bytes of the 36 816 that fit; the player's task
is Divoom's `ui` task, whose stack is 2048 words (task table entry at
0x60b2abc), and the deepest new call chain adds a few hundred bytes.

Addresses are in stock v316086 (`app.bin`, address = file offset + 0x6000100).

## What it does

Power-on goes to the video shelf when the card has videos, as before, and to
the home menu otherwise (no card needed for radio and sleep sounds).

| Screen | Up / down | Left / right | Press (joystick or knob) | Other button |
| --- | --- | --- | --- | --- |
| Video shelf | **up: home** | previous / next show | open / play | home |
| Home | move | right: open | open | |
| Music: albums, tracks | move | left: back, right: open | open / play | back |
| Music: playing | previous / next track | back / forward 10 s | joystick: pause; knob: mute | back to the list (music goes on) |
| Sleep sounds | move | left: back | start / stop the sound; on the first row: timer off, 15, 30, 60, 90 min | back (sound goes on) |
| Radio | move through saved stations (tunes) | down / up 0.1 MHz | joystick: save or drop this frequency, or the row's action (scan, off); knob: mute | home (radio goes on) |

The knob is the volume everywhere, a long press switches off everywhere.
Home is "up from the shelf" (the shelf moves left and right, so up was free
and the menu is drawn above it in the mind's eye) or the other button; in
every list, left or the other button goes one level back. On the radio left
and right tune, so only the other button leaves.

One sound at a time: music, a sleep sound or the radio. It keeps playing in
the menus (the home menu marks its row and names it at the bottom) and stops
when a video starts. Music also stops when the videos are opened, because
the library holds one folder tree at a time.

Sleep timer: over its last 16 s the level goes down one step a second, then
the speaker **switches off** (GOODBYE, Divoom's own power-off). It is a
battery speaker and the point is to fall asleep. The timer also ends a video.

Screensaver: after 2 minutes without a key on any menu or sound screen the
backlight goes to 10 % and the screen shows the time and date, what is
playing and the sleep timer's minutes, moved to another place each minute.
Any key brings the screen back and does nothing else. The time is only shown
when the clock's year is 2024–2099; otherwise "TOOVII" or the playing title.
A video (playing or paused) never dims.

Volume: unchanged rules. The start level is Divoom's saved one capped at 4;
every decoder stream gets our own volume stage, opened at level 0 with a
fade; switching sound sets the old stream to 0 first; the radio chip is muted
while its stream opens and while it tunes.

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
| decoder op +24 / +28 `(priv, seconds)` | via [dec+20+56], priv [dec+20+68] | `audio_decoder_forward` / `_rewind` 0x61923b8 / 0x61923ce do exactly this with 3 s; we pass 10. AAC has neither: the keys do nothing there |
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
  Played as Divoom plays them: the decoder gets the path and reads the file
  itself; our only additions are the volume stage and the "music" flag. At
  the end it is started again (a short gap).
- 8 raw PCM loops, `1_fengce.pcm` .. `8_song_bowl.pcm` (table 0x60c1018),
  which Divoom's mixer (`divoom_white_noise_ctrl_init` 0x60259f8) reads in
  1024-byte blocks and feeds to a 16 000 Hz, 1-channel PCM decoder
  (0x6025fe2). We wrap them as a WAV file that does not exist: 44 bytes of
  header, then 16 kHz 16-bit stereo made from the file as the decoder reads,
  over and over, an hour long (then started again).

The list shows only the files that open on this speaker. Three generated
ones are always there: white, pink (Voss, 8 rows) and brown noise, 32 kHz,
made in the same made-up WAV, about 16 dB below full scale before the volume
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
7. 300 ms later `app_audio_set_volume(1, level)` again and `mute(dev, 0)`.

Off: mute, `linein_dec_close` (0x605410e, callers 0x6054500, 0x6054a3c),
chip close, amplifier back, power off. Tuning mutes the chip around
`set_fre`. Scan steps 87.5–108.0 in 0.1 MHz and keeps what `set_fre` calls a
station; any key stops it. The bars are the status byte >> 1 (RSSI by the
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

## Offline evidence

`player-test/run-all.sh` (all pass), sheets of screens in `player-test/`:

- `n-home-music.png`: h1 (shelf, home, albums, tracks in number order,
  playing, skip, pause, volume, list with the mark, home naming the track,
  auto-advance, screensaver with clock, wake without acting), h2 (AAC without
  skip, WAV, a bad file passed over, three bad files, card out and in).
- `n-sleep.png`: z1 (list, white noise, PCM, MP3 loop, timer, home,
  screensaver with timer, fade and power-off at 15:00 after the timer was
  set), z2 (no card: home, noise, "INSERT CARD").
- `n-radio.png`: r1 (on, tune, scan finds the three test stations, saved to
  the card file, save a fourth, mute), r2 (stations read back, a card that
  cannot be written, a video stops the radio, long press with the radio on),
  r3 (chip does not answer), v1 (screensaver without a clock; a paused video
  never dims).
- `check-wav.py` on what the test decoder was fed: white 0.0, pink -3.5,
  brown -6.0 dB per octave, both channels equal, no clipping; the PCM wrap is
  sample-exact over 3.6 loops.

The test stand-ins refuse: two streams at once, a stream without a volume
stage, pausing while audible, tuning or opening the radio stream unmuted,
using the chip before power/bus/ID, power-off with sound still on.

## Not proven without the speaker

1. v21 itself (loader, folder scan) has still not run on the speaker.
2. Which sleep sound files exist in the speaker's storage.
3. The stock WAV decoder accepts our made-up header and a 1-hour length
   (generated noise and the PCM sounds depend on it; the MP3 sounds do not).
4. Any music format other than MP3; elapsed/total time values; that fast
   forward/rewind with 10 s behaves like stock's 3 s.
5. Pause/resume of this decoder app from our task (stock does it from its
   wait handler), and stopping it while paused.
6. Opening `storage/sd0` files while a decoder has the same file open (only
   when a PCM sound plays with no card in and it is the only sound file).
7. Radio, all of it: that an RDA5807 is fitted and answers, PG00 is its
   power, the line-in route (source 0x18) carries its sound, no thump when
   the stream opens, the RSSI bits, reception and the antenna.
8. Writing `TOOVIIFM.TXT` ("w+" on a name that does not exist yet).
9. That the clock holds the right time (it does if Divoom's app ever set it
   and the battery never went fully flat since).
10. Backlight at 10 % is visible and not flickering.
11. Sound level of the generated noise against a video at the same knob step.
