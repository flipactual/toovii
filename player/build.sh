#!/bin/sh
# Builds the player into the regions listed in syms.ld. Runs where the Jieli pi32v2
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
$CC -Oz -mllvm -pi32v2-large-program=true -ffreestanding -fno-builtin -fno-common -ffunction-sections -fdata-sections -Wall -Wno-unused-function -c player.c -o "$OUT/player.o"
$CC -c stub.s -o "$OUT/stub.o"
$BIN/ld -T syms.ld -o "$OUT/player.elf" "$OUT/player.o" "$OUT/stub.o"
# one binary per placed section: <address> <file> in parts.txt
: > "$OUT/parts.txt"
rm -f "$OUT"/part-*.bin
$BIN/objdump -h "$OUT/player.elf" | awk '$2 ~ /^\.(t_|r_|text)/ && $3 != "00000000" {print $2, $4}' |
while read sec addr; do
	f="$OUT/part-${sec#.}.bin"
	$BIN/objcopy -O binary -j "$sec" "$OUT/player.elf" "$f"
	echo "0x$addr $(basename "$f")" >> "$OUT/parts.txt"
done
$BIN/nm "$OUT/player.elf" | grep -E " (T|t) (player_main|key_hook|player_key)$" > "$OUT/entry.txt"
$BIN/objdump -d "$OUT/player.elf" > "$OUT/player.dis"
while read a f; do echo "$a $f $(wc -c < "$OUT/$f") bytes"; done < "$OUT/parts.txt"
cat "$OUT/entry.txt"
