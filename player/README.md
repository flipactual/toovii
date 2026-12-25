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
order. The speaker shows the names as they are; in the list a
leading "Show - " is left off. Rename, move or delete things in Finder and
the speaker follows.

Without `TOOVII.BIN` the speaker shows the card's icon and "Insert card /
With TOOVII.BIN on it" and waits.

Music is copied in Finder: MP3 for certain; WMA, WAV and AAC should play;
FLAC, APE, M4A, AMR and DTS are tried (findings/07). Files loose in `MUSIC`
show as the album "Tracks".

## Adding videos (Mac)

```sh
brew install ffmpeg
tools/toovii-add ~/Movies/"Time Team" ~/Movies/"Some Show"
```

Put the card in the Mac first. Each folder is a show; its videos (and those
in season folders inside it) are converted to 160x128 at 12 fps (the picture
fills the screen: it is scaled until it covers it and the overhang is cut
off equally from both sides, so there are no black bars; `--fit` keeps the
whole picture, with bars, as before v27) with quiet,
evened-out 128 kbit/s sound and written as `VIDEOS/<your folder's
name>/<your file's name>.tvv`. Videos already on the card are skipped.
A video by itself goes in the show its name gives ("Show - S01E02 ...") or
`--show`, else loose in `VIDEOS`. `--list` shows the card, `--install` puts
`player/out/TOOVII.BIN` on it (adding videos does that too when the card
has none or an older one), `--card` picks the card when more than one is in.
A `.tvv` made with bars can be given as the source: its bars are found and
cut off and the picture enlarged to fill, the sound kept as it is. That is
softer than converting the original again (the picture was already small),
so use the original when you have it.

## Controls

This table is the one place the control scheme is written down
(findings/06 and 07 point here; `player-test/walk.py` checks it on every
screen). It has no exceptions.

| Control | What it does, on every screen |
| --- | --- |
| Knob, turned | Volume. Also on notices, on "Delete?" and on the screensaver (where it wakes the screen too). One exception to "what is turned is taken": a turn up while the radio is silent (it is starting, or a scan runs) is dropped, since it cannot be heard. |
| Knob, pressed | Mute / unmute (a turn also unmutes). Held, the same. |
| Back (the other button), short | Back one level. At Home: nothing. Closes a notice, answers no to a question, stops a scan. It is the only way back. Pressed twice or three times quickly: two or three levels. |
| Back, held | Power off. |
| Joystick on a browse screen (Home, the shelf, lists) | Moves the selection the way the screen is laid out: up / down in a list, left / right on the shelf. The other two directions do nothing. Press opens or plays. |
| Joystick on a playing screen | Left / right: seek. Up / down: previous / next item. Press: play / pause. |
| Joystick press, held | The item's second action, and it always asks first (press: yes, Back: no). |
| Any key on the screensaver | Wakes the screen. The knob also does what the knob does; no other key does anything else. |
| Any key but a turn of the knob in the sleep timer's last minute | Keeps the speaker on (and does nothing else; the knob's press also mutes). |

What "seek", "item" and "play / pause" are on each playing screen:

| Playing screen | Left / right | Up / down | Press | Press, held |
| --- | --- | --- | --- | --- |
| Video | back / forward 10 s, repeating while held | previous / next episode | pause / resume | |
| Music track | back / forward about 9 s, repeating while held | previous / next track | pause / resume | |
| Radio | tune down / up 0.1 MHz | up: the next saved station up the dial; down: the next one down | radio off / on | saved station: "Delete?"; any other: "Save?" |
| Sleep sound | nothing | previous / next sound (it starts) | stop / start | |

The screens, and where Back leads:

```
Home ─ Videos ─ shelf ─ (a show's) episodes ─ video
     ─ Music ─ albums ─ tracks ─ track
     ─ Radio ─ list (stations, Tune, Scan) ─ station
     ─ Sleep sounds ─ list (timer, sounds) ─ sound
```

The speaker starts at Home, whatever is on the card. Up and down on the
shelf do nothing. A loose video opens straight from the shelf. Choosing Music, Radio or Sleep sounds at Home while that is
what plays opens its playing screen; Back from it is its list.

Holding up or down on a playing screen is one step, not several. Pressing
the knob twice quickly is a mute and an unmute (nothing); three times is
one press.

### What the screens show

No titles, no counts ("3/12", "10 EPISODES"; a finished scan says how many
it found, once). Lines along the bottom say what the controls do, the way
game consoles do: a picture of the control in white, then words in grey.
What to do with the control is white too ("Press", "Hold", "Up"), what it
does grey: `Press: Pause` in the code, drawn without the colon.

They are not there all the time (v30). On a playing screen (a track, the
radio, a sleep sound) they come for 4 s when the screen is entered and
after any key but the knob, as a dark panel over the lower part of the
screen; the screen is laid out without them and nothing on it moves when
they come. A video has them only while it is paused, over the picture just
above its bar, for 4 s after the key; a video that plays never has them.
Home's first row says what the Back button does there for those 4 s and
is the date otherwise. Screens that are a question or an error ("Delete?",
"Save?", "Stopped", "Insert card", "No radio", "List full", the timer's warning)
keep their line or two: there it is the point. `hint_touch()`, `hints()`
in `player.c`; the test is h9-hints.

- the knob is a solid disc with a nick in its rim: `Volume`, and again
  before `Press: Mute`. It does the same everywhere, so its line is shown
  once: with the first panel after power on
- the joystick is a cross when it is followed by `Press:` or `Hold:`. Two
  arrows with the stick between them are a push: left or right (`Seek`,
  `Tune`), or up or down, which is spelled out, `Up: Prev  Down: Next` (on
  the radio `Station`: up is up the dial)
- Back is an arrow that turns back: `Back`, `No`, `Stop`, and on Home's
  first row and the loader's screens `Hold: Power off`
- the last line has Back at its left and the joystick's press or hold at its right,
  as the two controls are under the screen (the knob, the Back button, the
  joystick, from left to right)

What stands in front of a label has a column of its own, so labels start at
the same x in every row and on every screen (v31): a track's number (set to
the right, without leading zeros), the speaker on the row that is heard (in
place of its number), the sleep timer's moon, and the pictures of the hint
lines, whose right-hand side is a second column. "01 Name", "1. Name",
"1-02 Name" and "S05E03 - Name" are taken apart when most of the list's
names start with a number; the column is wider, for the whole list, where
the numbers are. Sizes:
`COL_...` in `toovii.h`, `list_cols()` and `row()` in `player.c`.

The letters (v33) are Old Wake by Antimagic, CC0
(https://antimagic-software.itch.io/old-wake), 12 px high, small letters
and accents too, each as wide as it is. `fonts/` has the Playdate font file
as it comes and `font.py` makes `font.h` from it; `FONT=other.fnt sh
build.sh` builds with another one. So nothing is laid out in characters:
`text()` with no picture to draw in measures, `fits()`, `wrapx()` and
`text_cut()` take pixels. A name that is cut keeps a "(Part 2)" at its end.
The loader has only the characters of its own messages, which `font.py`
reads from `loader.c`.

Large text (v34) is not the 12 px letters with fat pixels but two sizes of
their own: 24 px (messages, a track's name, a sleep sound) and 48 px digits
(the radio, the clock). `fonts/enlarge.py` drew them from Old Wake: slopes
and curves are smooth, square ends stay square, and the digits are drawn
anew. They are Playdate fonts too, so a glyph can be touched up in them by
hand; the build reads the `.fnt` files, not the script. Every glyph is
exactly twice (four times) as wide as the small one. `font.h` holds only
the pixels that differ from the smaller size doubled (2 KB for both).

Browse screens (the shelf, lists) have no hint lines; the sleep timer's row
says `Press: Change` while it is the selected one. Without the panel the
radio's screen has, under the frequency, the dial: the band, a tick for
each saved station and a mark where it is tuned. A track's name is large
when it fits (three lines; two under a title of two). The
pictures are in `font.py` (one list, all of them 11x11; the card on a
whole-screen message is the same one, three times as large); the lines are strings
in `player.c` (`HINT_...`) drawn by `hint_strip()` in `toovii.h`. How they
were read by people who were told nothing: findings/07, "Hints, v28" and
"Round 6, v29".

In the sleep timer's last minute a key only keeps the speaker on, so the
screen behind is not shown as if it could be used: the warning is the whole
screen (`Power off in 45 s`, `Any button: Stay on`, `(Nothing else
happens)`, and that the knob is still the volume). Over a video that plays
it is two lines at the top and the video goes on.

Status marks: play / pause by the time, a moon for the sleep timer, a
speaker with the level for the volume (struck out: mute) and, in orange, on
the row or line of what is heard now; the microSD card wherever a message
is about the card. The radio says "Saved" and "Radio off" in words, a sleep
sound "Playing" and "Stopped". A crash says `Code A` (or W, E: the kind of
reset).

The volume shows as an icon and the level for a moment after the knob
moves; mute as its icon for as long as it lasts. The bar of a video or a
track shows play/pause and the time; it appears for a moment after any
control and stays while paused, with the strip under it.

The radio's list is its saved stations, then Tune (the radio at the
frequency it was last on, to tune by hand) and Scan. Opening the list does
not switch the radio on: what plays goes on until a row is pressed. A scan
that Back stops, or that finds nothing, leaves the stations and the radio
as they were before it.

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

If the screen says "Stopped / The player crashed", the speaker restarted
because of a fault and is waiting: press the joystick to try again, or hold
Back to switch off (it also switches off by itself after two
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
`HOST_RTC`, `HOST_READ_ONLY`, `HOST_WAV_DUMP`, `HOST_MP3_DUMP`, `HOST_VIDEO_DUMP`, `HOST_W_KEEPS`,
`HOST_ONE_SCAN`, `HOST_ONE_DHEAP`, `HOST_LINEIN_FAILS`, `HOST_RESET`. The script lists keys, screenshots, card out/in and the end
time; see `player/host/host.c`. The log names each screen as it comes
(`screen shelf`, `screen DELETE?`) and each thing the knob does (`knob
mute=0 level=3`); `player-test/walk.py` uses those to check the control
scheme on every screen.
