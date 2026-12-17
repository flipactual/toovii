#!/usr/bin/env python3
"""Builds a Tiivoo-2 flash image with the Toovii player, from your own dump.

    python3 mkplayer.py --jl ~/jl-misctools/firmware \
        --flash stock-flash.bin --out player-flash.bin [--build out]

stock-flash.bin is a full 2 MB read of your speaker's flash running Divoom
firmware v316086 (the dongle backup). Nothing from Divoom ships in this repo:
every byte the patch replaces is checked against your dump first, and the
script stops if any differ.

What it changes in app.bin (addresses are virtual, file offset + 0x6000100):
  0x606c870  the player (player.bin), over Divoom's GIF player and game
             screens, which nothing can reach once the display is off
  0x6049a22  Divoom's display state machine returns at once: no boot logo,
             clock, menus or pop-ups ("r0 = 0; rts")
  0x6097dfa  the screen task "dm_lcd_queue" starts player_main instead
  0x60b2b76  that task's stack: 256 -> 768 words
  0x60016ba  the key scanner hands every key event to the player first
Then it fixes the app and header CRCs and re-encrypts, like Divoom's tools.
"""
import argparse
import hashlib
import os
import struct
import sys

KEY = 0x3496            # chip key, from the firmware's isd_config.ini
BASE = 0x2000           # encrypted area starts here
APP = 0x2100            # app.bin in flash
APPLEN = 1855416
HEADLEN = 1855640
VA = 0x6000100          # virtual address of app.bin offset 0
CAVE, CAVE_END = 0x606C864, 0x6070022
LOAD = 0x606C870         # player.bin goes here (16-aligned, as syms.ld links it)
CAVE_SHA1 = "64c1f3d0bfbaf4ff626c2778ff229aa6adebf67f"   # Divoom v316086


def goto4(pc, target):
    """4-byte pi32v2 'goto' (pc-relative, +-4 MB)."""
    off = target - (pc + 4)
    assert off % 2 == 0 and -(1 << 22) <= off < (1 << 22), hex(target)
    h = (off // 2) & 0x3FFFFF
    return bytes([0xC0 | (h >> 16), 0xEA]) + struct.pack("<H", h & 0xFFFF)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--jl", required=True, help="jl-misctools/firmware folder (for jltech)")
    ap.add_argument("--flash", required=True, help="your stock 2 MB flash dump")
    ap.add_argument("--out", required=True)
    ap.add_argument("--build", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "out"),
                    help="folder with player.bin and entry.txt from build.sh")
    a = ap.parse_args()
    sys.path.insert(0, a.jl)
    from jltech.crc import jl_crc16
    from jltech.cipher import jl_sfc_cipher

    player = open(os.path.join(a.build, "player.bin"), "rb").read()
    syms = {}
    for line in open(os.path.join(a.build, "entry.txt")):
        addr, _, name = line.split()
        syms[name] = int(addr, 16)
    assert LOAD + len(player) <= CAVE_END, "player too big for the cave"

    fw = bytearray(open(a.flash, "rb").read())
    end = APP + APPLEN
    jl_sfc_cipher(fw, BASE, end - BASE, BASE, KEY)
    if jl_crc16(bytes(fw[APP:end])) != struct.unpack_from("<H", fw, 0x2022)[0]:
        sys.exit("app CRC is wrong after decrypting: not a v316086 dump, or a damaged one")

    def at(va, n):
        o = APP + va - VA
        return fw[o:o + n]

    cave_old = bytes(at(CAVE, CAVE_END - CAVE))
    edits = [
        (LOAD, cave_old[LOAD - CAVE:LOAD - CAVE + len(player)], player),
        (0x6049A22, bytes.fromhex("7e04e29b"), bytes.fromhex("40208000")),
        (0x6097DFA, bytes.fromhex("718a49e0"), goto4(0x6097DFA, syms["player_main"])),
        (0x60B2B76, bytes.fromhex("0001"), bytes.fromhex("0003")),
        (0x60016BA, bytes.fromhex("6888bfea"), goto4(0x60016BA, syms["key_hook"])),
    ]
    if hashlib.sha1(cave_old).hexdigest() != CAVE_SHA1:
        sys.exit("the code at the cave is not Divoom v316086's: refusing to patch")
    for va, old, new in edits:
        o = APP + va - VA
        if bytes(fw[o:o + len(old)]) != old:
            sys.exit("bytes at %#x are %s, expected %s: not v316086" % (va, fw[o:o + len(old)].hex(), old.hex()))
        fw[o:o + len(new)] = new

    struct.pack_into("<H", fw, 0x2022, jl_crc16(bytes(fw[APP:end])))
    struct.pack_into("<H", fw, 0x2020, jl_crc16(bytes(fw[0x2022:0x2040])))
    struct.pack_into("<H", fw, 0x2002, jl_crc16(bytes(fw[0x2020:0x2020 + HEADLEN])))
    struct.pack_into("<H", fw, 0x2000, jl_crc16(bytes(fw[0x2002:0x2020])))
    plain = bytes(fw)
    jl_sfc_cipher(fw, BASE, end - BASE, BASE, KEY)
    open(a.out, "wb").write(fw)

    # check: decrypt what we wrote and compare
    chk = bytearray(fw)
    jl_sfc_cipher(chk, BASE, end - BASE, BASE, KEY)
    assert bytes(chk) == plain
    assert jl_crc16(bytes(chk[APP:end])) == struct.unpack_from("<H", chk, 0x2022)[0]
    assert jl_crc16(bytes(chk[0x2002:0x2020])) == struct.unpack_from("<H", chk, 0x2000)[0]
    open(a.out + ".app.bin", "wb").write(plain[APP:end])
    print("wrote %s (player %d bytes at %#x, entry %#x, key hook %#x)" % (
        a.out, len(player), LOAD, syms["player_main"], syms["key_hook"]))


if __name__ == "__main__":
    main()
