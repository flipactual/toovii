# Toovii player

A microSD video player with sound for the Divoom Tiivoo-2, as a patch on
Divoom's firmware v316086. No Divoom logo, menus, clock or pop-ups; the
speaker boots straight into a list of the videos on the card. Bluetooth is
switched off while it runs. How it works: [findings/06](../findings/06-sd-video-player.md).

## Adding videos (Mac)

```sh
brew install ffmpeg
tools/toovii-add "My film.mp4" "Another.mov"
```

Put the card in the Mac first. Each video is converted to 160x128 at 12 fps
with 128 kbit/s sound and added to the end of `VIDEOS/LIBRARY.TXT`; videos
already on the card stay. `--list` shows the library, `--remove N` takes a
video off, `--title` sets the name shown on the speaker, `--card` picks the
card when more than one is in.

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
player/build.sh                                   # -> player/out/player.bin
python3 player/mkplayer.py --jl ~/jl-misctools/firmware \
    --flash stock-flash.bin --out player-flash.bin
```

`mkplayer.py` checks every byte it replaces against v316086 and stops on any
difference. Write `player-flash.bin` at 0 with the JL USB Updater dongle and
`jluboottool.py "write 0 player-flash.bin"` (only the code area, 0–0x1CFFFF;
settings stay). To go back, write the stock dump the same way.

## Offline test (Mac)

```sh
cc -DHOST -O1 -Wall -o /tmp/toovii-host player/host/host.c player/player.c
/tmp/toovii-host <card-folder> <script>
```

The script lists keys, screenshots and the end time; see `player/host/host.c`.
