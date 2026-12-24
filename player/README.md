# Toovii player

A microSD video player with sound for the Divoom Tiivoo-2, as a patch on
Divoom's firmware v316086. No Divoom logo, menus, clock or pop-ups; the
speaker boots straight into a list of the videos on the card. Bluetooth is
switched off while it runs. How it works: [findings/06](../findings/06-sd-video-player.md).

From v22 it also plays music from the card, Divoom's sleep sounds and
generated noise with a sleep timer, and FM radio, from a home menu, and dims
to a clock when left alone: [findings/07](../findings/07-home-music-sleep-radio.md).
v22 is tested offline only.

## The card

```
TOOVII.BIN                      the player; the speaker loads it at power-on
VIDEOS/
  Time Team/                    a folder per show, named as you like
    Time Team - S12E07 - Going Upmarket With The Romans.tvv
    ...
MUSIC/
  Some Album/                   a folder per album; its files are the tracks
    01 First Track.mp3
TOOVIIFM.TXT                    saved radio stations; the speaker writes it
```

There is no list file. The shows are the folders in `VIDEOS`, in
alphabetical order, and a show's episodes are the `.tvv` files in its folder
(season folders inside it are read too), sorted by name with numbers in
order. The speaker shows the names as they are, in capitals; in the list a
leading "Show - " is left off. Rename, move or delete things in Finder and
the speaker follows.

Without `TOOVII.BIN` the speaker says "INSERT CARD / NO TOOVII.BIN FOUND"
and waits.

Music is copied in Finder: MP3 for certain; WMA, WAV and AAC should play;
FLAC, APE, M4A, AMR and DTS are tried (findings/07). Files loose in `MUSIC`
show as the album "TRACKS".

## Adding videos (Mac)

```sh
brew install ffmpeg
tools/toovii-add ~/Movies/"Time Team" ~/Movies/"Some Show"
```

Put the card in the Mac first. Each folder is a show; its videos (and those
in season folders inside it) are converted to 160x128 at 12 fps with quiet,
evened-out 128 kbit/s sound and written as `VIDEOS/<your folder's
name>/<your file's name>.tvv`. Videos already on the card are skipped.
A video by itself goes in the show its name gives ("Show - S01E02 ...") or
`--show`, else loose in `VIDEOS`. `--list` shows the card, `--install` puts
`player/out/TOOVII.BIN` on it (adding videos does that too when the card
has none or an older one), `--card` picks the card when more than one is in.

## Controls

The knob is always the volume and its press is always mute (held, too). The
joystick's press chooses. Holding the power button (the other button)
switches off; nothing else does.

| Control | Shelf and lists of videos | Video playing |
| --- | --- | --- |
| Turn the knob | volume | volume |
| Press the knob | mute | mute |
| Double / triple press the knob | next / previous | next / previous video |
| Joystick up / down | move (up on the shelf: home) | previous / next video |
| Joystick left / right | previous / next show; in a list: back / play | back / forward 10 s |
| Joystick press | open / play | pause / resume |
| Power button | back (on the shelf: home) | back to the list |
| Power button, held | power off | power off |

Holding up or down while a video or a track plays is one step, not several;
holding left or right goes on skipping.

The bar at the bottom shows play/pause, time and volume; it appears for a
moment after any control and stays while paused.

Home: Videos, Music, Radio, Sleep sounds.

| Control | Home and lists | Music playing | Sleep sounds | Radio |
| --- | --- | --- | --- | --- |
| Joystick up / down | move | previous / next track | move | move |
| Joystick left / right | back / open | back / forward about 9 s | left: back; right: the same as press | radio on: tune 0.1 MHz; off: back / the same as press |
| Joystick press | open | pause / resume | start / stop; first row: timer | first row: radio on / off; station: tune to it (switching on if needed); save; scan |
| Joystick press, held | | | | on a station, radio on: remove it (asks first) |
| Power button | back | back (music goes on) | back (sound goes on) | home (the radio stays as it is) |

Opening Radio does not switch it on: what plays goes on until you press
"TURN RADIO ON", a station or the scan. With no station saved, "SCAN FOR
STATIONS" is the first row. A scan that you stop, or that finds nothing,
leaves the radio as it was before it: off, if the scan switched it on.
The knob still works during a scan and while it asks "REMOVE?".

Music, a sleep sound or the radio plays on in the menus and while you look
through the videos; it stops when a video starts. Videos, music, radio and
sleep sounds each keep their own level until the speaker is switched off;
the first time you start each of them it is never louder than level 4,
whatever the knob was at. Before you have started anything, the knob
stops at level 4: it sets where the first thing starts. Every sound comes
up from silence a level at a time.

A video longer than about 70 minutes (2 GiB on the card) is put on the card
in parts, "Name (Part 1)" and so on, which play one after the other. (A
very long name is cut so that the part's number still shows on the
speaker.) If a conversion is stopped, nothing of that video is on the card;
run it again. `toovii-add` says so when the card is formatted with small
clusters (under 16 KB), which make the speaker slow to find its place in a
long video.

The sleep timer (off, 15, 30, 60, 90 minutes) shows its time left on the
screens. In its last minute the screen says so and the sound fades; a key
then keeps the speaker on and wakes the screen (a turn of the knob is only
the volume). Otherwise
it switches off, also during a video.
After two minutes without a key, outside a video, the screen dims and shows
the time; the knob still works there, any other key only wakes the screen.

If the screen says STOPPED / THE PLAYER CRASHED, the speaker restarted
because of a fault and is waiting: press a key to try again, or hold the
other button to switch off (it also switches off by itself after two
minutes). This can also show once, right after the loader was flashed.

## Building and flashing

Needs the Jieli pi32v2 toolchain (`build/setup-arm64-vm.sh`), a checkout of
[jl-misctools](https://github.com/kagaimiq/jl-misctools) and a dump of your own
speaker's flash (`restore/` in the build folder: the dongle backup).

```sh
player/build.sh                                   # -> player/out/TOOVII.BIN and the loader's parts
python3 player/mkplayer.py --jl ~/jl-misctools/firmware \
    --flash stock-flash.bin --out player-flash.bin
```

Two halves. `loader.c` is flashed once: it takes Divoom's screen task and the
keys, reads `TOOVII.BIN` from the card into RAM, checks it and runs it.
`player.c` is `TOOVII.BIN`: to change the player, build and copy the file to
the card (`tools/toovii-add --install`).

`mkplayer.py` checks every byte it replaces against v316086 and stops on any
difference, and on a dump longer than the code area (0x1D0000 bytes): the
image never holds the settings behind it. Write `player-flash.bin` at 0 with the JL USB Updater dongle and
`jluboottool.py "write 0 player-flash.bin"` (only the code area, 0–0x1CFFFF;
settings stay). To go back, write the stock dump the same way.

## Offline test (Mac)

```sh
cc -DHOST -O1 -Wall -Wno-unused-function -o /tmp/toovii-host \
    player/loader.c player/player.c player/host/host.c
/tmp/toovii-host <card-folder> <script>
```

The card folder needs the real `TOOVII.BIN` (the loader checks it) and a
`VIDEOS` folder. `env NAME value` lines in a script set up the rest: `HOST_SD0`
(a folder for the speaker's own storage), `HOST_FM` (stations), `HOST_NO_FM`,
`HOST_RTC`, `HOST_READ_ONLY`, `HOST_WAV_DUMP`, `HOST_MP3_DUMP`, `HOST_W_KEEPS`,
`HOST_ONE_SCAN`, `HOST_ONE_DHEAP`, `HOST_LINEIN_FAILS`, `HOST_RESET`. The script lists keys, screenshots, card out/in and the end
time; see `player/host/host.c`.
