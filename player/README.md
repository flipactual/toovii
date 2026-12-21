# Toovii player

A microSD video player with sound for the Divoom Tiivoo-2, as a patch on
Divoom's firmware v316086. No Divoom logo, menus, clock or pop-ups; the
speaker boots straight into a list of the videos on the card. Bluetooth is
switched off while it runs. How it works: [findings/06](../findings/06-sd-video-player.md).

## The card

```
TOOVII.BIN                      the player; the speaker loads it at power-on
VIDEOS/
  Time Team/                    a folder per show, named as you like
    Time Team - S12E07 - Going Upmarket With The Romans.tvv
    ...
```

There is no list file. The shows are the folders in `VIDEOS`, in
alphabetical order, and a show's episodes are the `.tvv` files in its folder
(season folders inside it are read too), sorted by name with numbers in
order. The speaker shows the names as they are, in capitals; in the list a
leading "Show - " is left off. Rename, move or delete things in Finder and
the speaker follows.

Without `TOOVII.BIN` the speaker says "INSERT CARD / NO TOOVII.BIN FOUND"
and waits.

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

| Control | In the list | Playing |
| --- | --- | --- |
| Turn the knob | move | volume |
| Press the knob | play | pause / resume |
| Double / triple press the knob | next / previous | next / previous video |
| Joystick up / down | move | previous / next video |
| Joystick left / right | page up / play | back / forward 10 s |
| Joystick press | play | pause / resume |
| Other button | | back to the list |
| Long press | power off | power off |

The bar at the bottom shows play/pause, time and volume; it appears for a
moment after any control and stays while paused.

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
difference. Write `player-flash.bin` at 0 with the JL USB Updater dongle and
`jluboottool.py "write 0 player-flash.bin"` (only the code area, 0–0x1CFFFF;
settings stay). To go back, write the stock dump the same way.

## Offline test (Mac)

```sh
cc -DHOST -O1 -Wall -Wno-unused-function -o /tmp/toovii-host \
    player/loader.c player/player.c player/host/host.c
/tmp/toovii-host <card-folder> <script>
```

The card folder needs the real `TOOVII.BIN` (the loader checks it) and a
`VIDEOS` folder. The script lists keys, screenshots, card out/in and the end
time; see `player/host/host.c`.
