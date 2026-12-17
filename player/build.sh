#!/bin/sh
# Builds player.bin for the cave at 0x606c864. Runs where the Jieli pi32v2
# toolchain is installed (/opt/jieli).
set -e
cd "$(dirname "$0")"
export QEMU_LD_PREFIX=${QEMU_LD_PREFIX:-/opt/jieli/x86_64-sysroot}
CC="/opt/jieli/common/bin/clang -target pi32v2 -mcpu=r3"
BIN=/opt/jieli/pi32v2/bin
OUT=${OUT:-out}
mkdir -p "$OUT"
python3 font.py "$OUT/font.h"
cp "$OUT/font.h" font.h
$CC -Oz -mllvm -pi32v2-large-program=true -ffreestanding -fno-builtin -fno-common -Wall -Wno-unused-function -c player.c -o "$OUT/player.o"
$CC -c stub.s -o "$OUT/stub.o"
$BIN/ld -T syms.ld -o "$OUT/player.elf" "$OUT/player.o" "$OUT/stub.o"
$BIN/objdump -h "$OUT/player.elf" | grep -q " \.text .* 000000000606c870 " || { echo ".text is not at 0x606c870"; exit 1; }
$BIN/objcopy -O binary -j .text "$OUT/player.elf" "$OUT/player.bin"
$BIN/nm "$OUT/player.elf" | grep -E " (T|t) (player_main|key_hook|player_key)$" > "$OUT/entry.txt"
$BIN/objdump -d "$OUT/player.elf" > "$OUT/player.dis"
echo "player.bin: $(wc -c < "$OUT/player.bin") bytes"
cat "$OUT/entry.txt"
