#!/usr/bin/env python3
"""Rebuild Divoom's update loader (raw ota.bin format) from the stock tiivoo.ufw.

The stock firmware hangs on an update whose loader differs from its own (2024-01-05 build);
the SDK ships a 2023-08-03 loader. Usage:
  stock_loader.py <jl-misctools/firmware dir> <tiivoo-stock.ufw> <out ota.bin>
The raw format (3 enciphered 32-byte entries, 64-byte version block, body) was checked by
rebuilding the SDK's own ota.bin byte-for-byte from its .ufw entry. The 4-byte tag in the
version block is not recoverable; only the .ufw's v_ota.bin entry differs from stock.
"""
import sys, struct
sys.path.insert(0, sys.argv[1])
from jltech.crc import jl_crc16
from jltech.cipher import jl_enc_cipher

def enc(b):
    b = bytearray(b); jl_enc_cipher(b, 0, len(b), key=0xffff); return bytes(b)

def ufw_entry(path, want):
    b = bytearray(open(path, 'rb').read())
    h = bytearray(b[:0x40]); jl_enc_cipher(h, 0, 0x40, key=0xffff)
    n = struct.unpack_from('<H', h, 8)[0]
    for off in range(0x40, 0x40 + n * 0x50, 0x50):
        e = bytearray(b[off:off + 0x50]); jl_enc_cipher(e, 0, 0x50, key=0xffff)
        t, i, c, w1, o, s, s2, w2, name = struct.unpack_from('<HHHHIII44s16s', e)
        if name.split(b'\0')[0] == want:
            return bytes(b[o:o + s])
    raise SystemExit(f'{want} not found')

def build(vb, body):
    size = (0xa0 + len(body) + 15) // 16 * 16
    e1 = bytearray(32); struct.pack_into('<HHII', e1, 0, 0, jl_crc16(vb), 0x60, 64); e1[16:23] = b'version'
    e2 = bytearray(32); struct.pack_into('<HHIIB', e2, 0, 1, jl_crc16(body), 0xa0, len(body), 1); e2[16:21] = b'uboot'
    e12 = enc(bytes(e1)) + enc(bytes(e2))
    e0 = bytearray(32); struct.pack_into('<HHHHIB', e0, 0, 0, 0, 0, jl_crc16(e12), size, 2)
    struct.pack_into('<H', e0, 4, jl_crc16(bytes(e0[6:])))
    out = enc(bytes(e0)) + e12 + vb + body
    return out + b'\xff' * (size - len(out))

body = ufw_entry(sys.argv[2], b'ota.bin')
vb = struct.pack('<I', 0x0f11b187) + b'OTA_LOADER-$-@20240105-$43835b0'
open(sys.argv[3], 'wb').write(build(vb + b'\0' * (64 - len(vb)), body))
