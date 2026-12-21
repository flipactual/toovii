#!/usr/bin/env python3
"""Makes TOOVII.BIN: the header the loader checks (struct bin_hdr in
toovii.h), then the player's code as linked by ram.ld.

    mkbin.py player.body player.sym version TOOVII.BIN
    mkbin.py --check TOOVII.BIN
"""
import struct
import sys

MAGIC = 0x4E425654      # "TVBN"
ABI = 1
BASE = 0x119B90         # CODE_BASE
MAX = 0x8FF0            # CODE_MAX
HDR = struct.Struct("<8I")


def fnv1a(data):
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def check(path):
    data = open(path, "rb").read()
    if len(data) < HDR.size:
        return "too short"
    magic, abi, base, size, total, entry, not_size, version = HDR.unpack_from(data)
    body = data[HDR.size:]
    if magic != MAGIC:
        return "not a TOOVII.BIN"
    if abi != ABI or base != BASE:
        return "made for another loader (abi %d, base %#x)" % (abi, base)
    if size != len(body) or size != (~not_size & 0xFFFFFFFF) or size > MAX - HDR.size:
        return "wrong length: header says %d, file has %d" % (size, len(body))
    if fnv1a(body) != total:
        return "wrong sum"
    if entry >= size or entry & 1:
        return "wrong entry"
    return "ok: version %d, %d bytes of %d, entry %#x" % (version, size, MAX - HDR.size, BASE + HDR.size + entry)


def main():
    if sys.argv[1] == "--check":
        r = check(sys.argv[2])
        print(sys.argv[2] + ": " + r)
        sys.exit(0 if r.startswith("ok") else 1)
    body_path, sym_path, version, out = sys.argv[1:5]
    body = open(body_path, "rb").read()
    body += b"\0" * (-len(body) % 4)
    syms = {}
    for line in open(sym_path):
        f = line.split()
        if len(f) == 3:
            syms[f[2]] = int(f[0], 16)
    if syms["__body"] != BASE + HDR.size:
        sys.exit("the code is linked at %#x, the loader puts it at %#x" % (syms["__body"], BASE + HDR.size))
    entry = syms["player_main"] - (BASE + HDR.size)
    if len(body) > MAX - HDR.size:
        sys.exit("the player is %d bytes: over the %d that fit" % (len(body), MAX - HDR.size))
    if not 0 <= entry < len(body):
        sys.exit("player_main is outside the image")
    hdr = HDR.pack(MAGIC, ABI, BASE, len(body), fnv1a(body), entry, ~len(body) & 0xFFFFFFFF, int(version))
    open(out, "wb").write(hdr + body)
    print(out + ": " + check(out))


if __name__ == "__main__":
    main()
