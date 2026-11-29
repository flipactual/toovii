#!/usr/bin/env python3
"""Print the Tiivoo-2 hardware map recovered from a decrypted stock app.bin.

Usage: python3 -I tools/hwmap.py <unpack-dir>/files/app.bin
(get app.bin with tools/unpack.sh). Searches by structure shape, not fixed
offsets, but was only checked against firmware v316086.
"""
import struct, sys

TEXT_VA = 0x6000100          # app.bin offset 0 is loaded here (ENTRY)
d = open(sys.argv[1], 'rb').read()

def pin(v):
    if v == 0xFF: return 'none'
    if v < 0x60: return 'P%s%02d' % ('ABCDEG'[v >> 4], v & 15)
    return hex(v)

def u32(o): return struct.unpack_from('<I', d, o)[0]

# 1. LCD init table: _BEGIN_(55555555) cmd args _END_(aaaaaaaa); delay = ff5aa5ff <ms>
B, E, DLY = b'\x55' * 4, b'\xaa' * 4, b'\xff\x5a\xa5\xff'
i = d.find(B + DLY)
print('LCD init table @ app.bin+0x%x (VA 0x%x):' % (i, TEXT_VA + i))
while i >= 0 and d[i:i + 4] == B:
    j = d.find(E, i + 4); seg = d[i + 4:j]
    print('   delay %d ms' % seg[4] if seg.startswith(DLY) else '   ' + seg.hex(' '))
    i = j + 4

# 2. imd_param: scr 0,0,w,h then lcd w,h (128x160 portrait)
o = d.find(struct.pack('<6I', 0, 0, 128, 160, 128, 160))
f = struct.unpack_from('<25I', d, o)
print('imd_param @ app.bin+0x%x: lcd %dx%d drv_type=%d bufs=%d bufsize=%d fps=%d in_format=%d te_en=%d '
      'spi.port=%d spi_mode=0x%x pixel_type=0x%x out_format=%d' %
      (o, f[4], f[5], f[6], f[7], f[8], f[9], f[12], f[16], f[18], f[19], f[21], f[22]))

# 3. SD platform data: port[6] = cmd, clk, dat0, ff, ff, ff; irq; width; prio; det_mode ...
names = {}
for k in range(0, len(d) - 32):
    p = d[k:k + 6]
    if p[3:] == b'\xff\xff\xff' and max(p[:3]) < 0x60 and len(set(p[:3])) == 3 \
            and d[k + 7] in (1, 4) and 400000 <= u32(k + 20) <= 50000000:
        print('SD @0x%x: cmd %s clk %s dat0 %s, %d-bit, detect=%s, %d Hz' %
              (k, pin(p[0]), pin(p[1]), pin(p[2]), d[k + 7],
               ['cmd', 'clk', 'io'][d[k + 9]], u32(k + 20)))
        va = struct.pack('<I', TEXT_VA + k); r = d.find(va)
        if r > 0: print('   device name: %s' % d[u32(r - 8) - TEXT_VA:].split(b'\0')[0].decode())

# 4. AD keys: enable, pin, ext_pullup, channel, 10 x u16 thresholds, 10 x key values
for k in range(0, len(d) - 40, 4):
    v = struct.unpack_from('<10H', d, k + 8)
    if d[k] == 1 and d[k + 1] < 0x60 and d[k + 2] < 2 and v[0] < 0x40 and 0x200 < v[9] <= 0x3FF \
            and all(a < b for a, b in zip(v, v[1:])):
        print('ADKEY @0x%x: pin %s ext_pullup=%d ch=0x%x thresholds=%s keys=%s' %
              (k, pin(d[k + 1]), d[k + 2], u32(k + 4), list(v), list(d[k + 28:k + 38])))

# 5. SPI1 platform data next to the LCD helpers: port[5] = clk, do, di, ff?, mode, role, clk Hz
for k in range(0, len(d) - 12):
    if d[k:k + 3] == bytes([0x07, 0x08, 0xFF]) and u32(k + 8) in (12000000, 24000000, 48000000):
        print('SPI1 @0x%x: clk %s mosi %s miso %s mode=%d %d Hz' %
              (k, pin(d[k]), pin(d[k + 1]), pin(d[k + 2]), d[k + 5], u32(k + 8)))
