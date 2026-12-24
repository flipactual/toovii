#!/bin/sh
# Builds the two halves of the player. Runs where the Jieli pi32v2 toolchain
# is installed (/opt/jieli).
#   out/TOOVII.BIN   the player, for the card (player.c, linked by ram.ld)
#   out/parts.txt    the loader's pieces for mkplayer.py (loader.c, stub.s, flash.ld)
set -e
cd "$(dirname "$0")"
export QEMU_LD_PREFIX=${QEMU_LD_PREFIX:-/opt/jieli/x86_64-sysroot}
CC="/opt/jieli/common/bin/clang -target pi32v2 -mcpu=r3"
CFLAGS="-Oz -mllvm -pi32v2-large-program=true -ffreestanding -fno-builtin -fno-common -ffunction-sections -fdata-sections -Wall -Wno-unused-function"
BIN=/opt/jieli/pi32v2/bin
OUT=${OUT:-out}
VERSION=${VERSION:-31}
mkdir -p "$OUT"
python3 font.py "$OUT/font.h"
cp "$OUT/font.h" font.h
cp "$OUT/icons.h" icons.h

# the loader, in flash
$CC $CFLAGS -c loader.c -o "$OUT/loader.o"
$CC -c stub.s -o "$OUT/stub.o"
$BIN/ld -T flash.ld -o "$OUT/loader.elf" "$OUT/loader.o" "$OUT/stub.o"
# one binary per placed section: <address> <file> in parts.txt
: > "$OUT/parts.txt"
rm -f "$OUT"/part-*.bin
$BIN/objdump -h "$OUT/loader.elf" | awk '$2 ~ /^\.(r_|text)/ && $3 != "00000000" {print $2, $4}' |
while read sec addr; do
	f="$OUT/part-${sec#.}.bin"
	$BIN/objcopy -O binary -j "$sec" "$OUT/loader.elf" "$f"
	echo "0x$addr $(basename "$f")" >> "$OUT/parts.txt"
done
$BIN/nm "$OUT/loader.elf" | grep -E " (T|t) (loader_main|key_hook|lim_hook)$" > "$OUT/entry.txt"
$BIN/objdump -d "$OUT/loader.elf" > "$OUT/loader.dis"
while read a f; do echo "loader: $a $f $(wc -c < "$OUT/$f") bytes"; done < "$OUT/parts.txt"
cat "$OUT/entry.txt"

# the player, for RAM
$CC $CFLAGS -c player.c -o "$OUT/player.o"
$BIN/ld -T ram.ld -o "$OUT/player.elf" "$OUT/player.o"
$BIN/objcopy -O binary -j .text "$OUT/player.elf" "$OUT/player.body"
$BIN/objdump -d "$OUT/player.elf" > "$OUT/player.dis"
$BIN/nm "$OUT/player.elf" > "$OUT/player.sym"
python3 mkbin.py "$OUT/player.body" "$OUT/player.sym" "$VERSION" "$OUT/TOOVII.BIN"
