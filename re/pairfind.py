#!/usr/bin/python3
# Find register/value tables in a binary by looking for known (reg, val) pairs in several encodings.
#   pairfind.py FILE
import struct, sys

data = open(sys.argv[1], "rb").read()
pairs = [(0x1a6, 0x57), (0x1a7, 0x56), (0x1ba, 0xa6), (0x12c, 0x24), (0x3ae, 0xaa), (0x1aa, 0x60)]
encs = {
    "u16 reg,u8 val": lambda r, v: struct.pack("<HB", r, v),
    "u16 reg,u16 val": lambda r, v: struct.pack("<HH", r, v),
    "u32 reg,u32 val": lambda r, v: struct.pack("<II", r, v),
    "u16 reg,u8 mask,u8 val(ff)": lambda r, v: struct.pack("<HBB", r, 0xff, v),
    "u32 reg,u32 mask(ff),u32 val": lambda r, v: struct.pack("<III", r, 0xff, v),
    "packed reg<<16|mask<<8|val": lambda r, v: struct.pack("<I", (r << 16) | (0xff << 8) | v),
    "u16 reg,u16 mask,u16 val": lambda r, v: struct.pack("<HHH", r, 0xff, v),
}
for name, f in encs.items():
    for r, v in pairs:
        pat = f(r, v)
        i = data.find(pat)
        hits = []
        while i >= 0 and len(hits) < 5:
            hits.append(i); i = data.find(pat, i + 1)
        if hits:
            print("%-30s reg %03x val %02x: %s" % (name, r, v, " ".join("0x%x" % h for h in hits)))
