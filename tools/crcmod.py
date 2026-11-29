# Minimal pure-Python crcmod.mkCrcFun shim (crcmod-compatible semantics)
def mkCrcFun(poly, initCrc=0xFFFFFFFF, rev=True, xorOut=0):
    width = poly.bit_length() - 1
    topbit = 1 << (width - 1)
    mask = (1 << width) - 1
    gpoly = poly & mask

    def _reflect(v, n):
        r = 0
        for _ in range(n):
            r = (r << 1) | (v & 1)
            v >>= 1
        return r

    def crc(data, crc=initCrc):
        c = crc & mask
        if rev:
            rp = _reflect(gpoly, width)
            for byte in data:
                c ^= byte
                for _ in range(8):
                    c = (c >> 1) ^ rp if (c & 1) else (c >> 1)
            return (c ^ xorOut) & mask
        else:
            for byte in data:
                c ^= (byte << (width - 8)) & mask
                for _ in range(8):
                    c = ((c << 1) ^ gpoly) & mask if (c & topbit) else (c << 1) & mask
            return (c ^ xorOut) & mask
    return crc
