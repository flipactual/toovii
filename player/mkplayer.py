#!/usr/bin/env python3
"""Builds a Tiivoo-2 flash image with the Toovii loader, from your own dump.

    python3 mkplayer.py --jl ~/jl-misctools/firmware \
        --flash stock-flash.bin --out player-flash.bin [--build out]

stock-flash.bin is a read of the code area (0 to 0x1CFFFF, 1 900 544 bytes)
of your speaker's flash running Divoom firmware v316086 (the dongle backup).
A longer file is refused: the settings behind the code area are never part
of an image. Nothing from Divoom ships in this repo:
every byte the patch replaces is checked against your dump first, and the
script stops if any differ.

The loader is all that is flashed: it reads the player itself, TOOVII.BIN,
from the card each time the speaker starts (build.sh makes both).

What it changes in app.bin (addresses are virtual, file offset + 0x6000100):
  the loader, in pieces (out/parts.txt), over code that only Divoom's
             display state machine can reach (regions below)
  0x6049a22  Divoom's display state machine returns at once: no boot logo,
             clock, menus or pop-ups ("r0 = 0; rts")
  0x605cff6  the ui task (lvgl_task, created at 0x6022b0a on a normal boot)
             goes to loader_main once it has set up the LCD driver and its
             shared objects ([0x125388..0x125390], made by 0x605cbb6), instead
             of running LVGL
  0x6020eb2  start-up (debug_init, run by each CPU core) sets the RAM range
             code may run in through lim_hook, which starts it at the
             player's code (0x119B90) instead of at Divoom's RAM code
             (0x136340); the end stays 0x144340
  0x6049566  returns at once: it queues a job for the ui task and waits for
             it forever, and the player never runs those jobs
  0x60016ba  the key scanner hands every key event to the player first
  and what Divoom's main task, which still runs, could do by itself (QUIET):
  0x605d2b2  an alarm never becomes active ("rts"; from the RTC's alarm
             event, 0x602b58a)
  0x60688d2  and never starts ringing (tone 44 for 900 s, which no volume
             setting silences): "rts"
  0x604ad3e  the RTC alarm is never set, so the speaker does not switch
             itself on for one: always the "no alarm" branch
  0x60689dc  the sleep aid never starts its sound ("rts")
  0x6069112  no change to Bluetooth mode after 30 minutes without sound:
             always the "not yet" branch
  0x614b570, 0x614211e  hci_discoverable_control and hci_connectable_control
             can only clear their bit, whatever they are asked ("r4 = r2" in
             place of the branch over the "r4 = r2" that follows)
  0x6002344  ble_adv_enable only ever disables
  0x614b72e, 0x614b9b4  the Bluetooth task's commands 0 (connect to the
             stored phones), 1 (connect to an address) and 3 (the same, for
             SPP) do nothing: straight to the dispatcher's own exit
             0x614bfea, where stock goes when 0x61408b2 answers "busy".
             Divoom's power-on reconnect (0x60273e2, 0x60274ae) still counts
             its 60 s per stored phone in 6 s steps, as it does with no
             phone in range, but each step's command 1 sends nothing.
  0x61445d4  no outgoing L2CAP channel: the path stock takes when it has no
             room for one (0x614301a answers 0), which is how every outgoing
             connection to a phone starts
  0x616ea1c  the BLE task's "create connection" sends nothing ("rts"; one
             caller, 0x614cb62, which ignores the result)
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
CODE_AREA = 0x1D0000    # 1 900 544 bytes: all an image may be; settings live behind it
VA = 0x6000100          # virtual address of app.bin offset 0
# Code only the display state machine reaches, and its SHA-1 in v316086.
# flash.ld places the loader in the first two; the rest are as dead and
# stay as they are.
REGIONS = {
    (0x6049A26, 0x604A9EE): "31c01628e85ab56aaa6b9b9d3af92c5d430469e4",
    (0x606CE40, 0x606D194): "0dd82196a953d934e1e2080c3bf91fe5935ff99e",
    (0x6049968, 0x6049A22): "5fce06f5622fcb6123f8f0cffb24e526d0222988",
    (0x6047C7E, 0x6047D7A): "7f96e8757826c6f1bf71cac34c5c4d8c9f983c02",
    (0x6047952, 0x6047A4A): "8a41f42269100bcb3ce33a998f830bcff21051e8",
    (0x606E3EA, 0x606E4D4): "f4ae7fe0fa74b4d4f008eefee16ad8ee8c93d9c0",
    (0x6049802, 0x60498E2): "a7d69356c83b73a08e3b4e59b7583c0cafb6c83e",
    (0x606D378, 0x606D44C): "fcd7a0eb2ef00b180cfe7601b9672ba6d39ae28b",
    (0x60486F2, 0x6048780): "ad767f2ffce667a351d3e46d2bd136522d8f23e3",
    (0x606C44E, 0x606C4CE): "4df3807e6c67650e3dd161e085b61726ca2e8ab1",
    (0x606D7D2, 0x606D852): "d4e70716479b8a6c265d063171eb86b6f01311b8",
    (0x602D8EC, 0x602D95C): "df24555957096ed3996d1ba0ca6cadb7e881f8c5",
}



# Old bytes, new bytes: every encoding here is one Divoom's own code uses
# ("8000" rts; "1497" goto +110 at 0x60072ce; "2487" goto +142 at 0x6007ca4;
# "2416" r4 = r2 at 0x60012be; "4420" r4 = 0 at 0x60002fa; "4020" r0 = 0 at
# 0x6027420; the 4-byte goto as at 0x614b7d6).
QUIET = [
    (0x605D2B2, bytes.fromhex("7504"), bytes.fromhex("8000")),
    (0x60688D2, bytes.fromhex("7904"), bytes.fromhex("8000")),
    (0x604AD3E, bytes.fromhex("1457"), bytes.fromhex("1497")),
    (0x60689DC, bytes.fromhex("7404"), bytes.fromhex("8000")),
    (0x6069112, bytes.fromhex("00ec4620"), bytes.fromhex("24874620")),
    (0x614B570, bytes.fromhex("8041"), bytes.fromhex("2416")),
    (0x614211E, bytes.fromhex("8041"), bytes.fromhex("2416")),
    (0x6002344, bytes.fromhex("0416"), bytes.fromhex("4420")),
    (0x61445D4, bytes.fromhex("bfea21f5"), bytes.fromhex("40204020")),
    (0x616EA1C, bytes.fromhex("1004"), bytes.fromhex("8000")),
]

def goto4(pc, target):
    """4-byte pi32v2 'goto' (pc-relative, +-4 MB)."""
    off = target - (pc + 4)
    assert off % 2 == 0 and -(1 << 22) <= off < (1 << 22), hex(target)
    h = (off // 2) & 0x3FFFFF
    return bytes([0xC0 | (h >> 16), 0xEA]) + struct.pack("<H", h & 0xFFFF)


def call6(pc, target):
    """6-byte pi32v2 'call' (pc-relative, any distance)."""
    return bytes([0x80, 0xFF]) + struct.pack("<i", target - (pc + 6))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--jl", required=True, help="jl-misctools/firmware folder (for jltech)")
    ap.add_argument("--flash", required=True, help="your stock dump of the code area (0x1D0000 bytes)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--build", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "out"),
                    help="folder with parts.txt and entry.txt from build.sh")
    a = ap.parse_args()
    sys.path.insert(0, a.jl)
    from jltech.crc import jl_crc16
    from jltech.cipher import jl_sfc_cipher

    parts = []
    for line in open(os.path.join(a.build, "parts.txt")):
        addr, name = line.split()
        parts.append((int(addr, 16), open(os.path.join(a.build, name), "rb").read()))
    syms = {}
    for line in open(os.path.join(a.build, "entry.txt")):
        addr, _, name = line.split()
        syms[name] = int(addr, 16)
    for va, data in parts:
        if not any(lo <= va and va + len(data) <= hi for lo, hi in REGIONS):
            sys.exit("part at %#x (%d bytes) is outside the dead regions" % (va, len(data)))

    fw = bytearray(open(a.flash, "rb").read())
    end = APP + APPLEN
    # The image is written at 0 as it is. Behind the code area are the
    # speaker's live settings, which must never be in it.
    if len(fw) > CODE_AREA:
        sys.exit("%s is %d bytes: longer than the code area (%d). Use a dump of 0-%#x only, "
                 "so the image cannot write the settings behind it" % (a.flash, len(fw), CODE_AREA, CODE_AREA - 1))
    if len(fw) < end:
        sys.exit("%s is too short to hold the app" % a.flash)
    jl_sfc_cipher(fw, BASE, end - BASE, BASE, KEY)
    if jl_crc16(bytes(fw[APP:end])) != struct.unpack_from("<H", fw, 0x2022)[0]:
        sys.exit("app CRC is wrong after decrypting: not a v316086 dump, or a damaged one")

    def at(va, n):
        o = APP + va - VA
        return fw[o:o + n]

    for (lo, hi), sha in REGIONS.items():
        if sha and hashlib.sha1(bytes(at(lo, hi - lo))).hexdigest() != sha:
            sys.exit("code at %#x is not Divoom v316086's: refusing to patch" % lo)
    edits = [(va, bytes(at(va, len(data))), data) for va, data in parts] + [
        (0x6049A22, bytes.fromhex("7e04e29b"), bytes.fromhex("40208000")),
        (0x605CFF6, bytes.fromhex("52ee58a0"), goto4(0x605CFF6, syms["loader_main"])),
        (0x6020EB2, bytes.fromhex("80ffde5d11fa"), call6(0x6020EB2, syms["lim_hook"])),
        (0x6049566, bytes.fromhex("7904"), bytes.fromhex("8000")),
        (0x60016BA, bytes.fromhex("6888bfea"), goto4(0x60016BA, syms["key_hook"])),
        (0x614B72E, bytes.fromhex("bfeac0a8"), goto4(0x614B72E, 0x614BFEA)),
        (0x614B9B4, bytes.fromhex("bfea7da7"), goto4(0x614B9B4, 0x614BFEA)),
    ] + QUIET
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
    assert len(fw) <= CODE_AREA
    open(a.out, "wb").write(fw)

    # check: decrypt what we wrote and compare
    chk = bytearray(fw)
    jl_sfc_cipher(chk, BASE, end - BASE, BASE, KEY)
    assert bytes(chk) == plain
    assert jl_crc16(bytes(chk[APP:end])) == struct.unpack_from("<H", chk, 0x2022)[0]
    assert jl_crc16(bytes(chk[0x2002:0x2020])) == struct.unpack_from("<H", chk, 0x2000)[0]
    open(a.out + ".app.bin", "wb").write(plain[APP:end])
    print("wrote %s (loader %d bytes in %d parts, entry %#x, key hook %#x, limit hook %#x)" % (
        a.out, sum(len(d) for _, d in parts), len(parts), syms["loader_main"], syms["key_hook"], syms["lim_hook"]))


if __name__ == "__main__":
    main()
