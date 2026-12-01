#!/usr/bin/python3
# List all 4-byte-aligned little-endian words in [lo, hi] in a PE file, with section + RVA.
#   words.py file.sys [lo hi]
import struct, sys, pefile
from collections import Counter
path = sys.argv[1]
lo = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0x00010000
hi = int(sys.argv[3], 16) if len(sys.argv) > 3 else 0x00013fff
p = pefile.PE(path)
c = Counter(); where = {}
for s in p.sections:
    d = s.get_data()
    name = s.Name.rstrip(b"\0").decode()
    for off in range(0, len(d) - 3, 4):
        v = struct.unpack_from("<I", d, off)[0]
        if lo <= v <= hi:
            c[v] += 1
            where.setdefault(v, []).append("%s+0x%x" % (name, s.VirtualAddress + off))
for v in sorted(c):
    print("0x%08x x%-3d %s" % (v, c[v], " ".join(where[v][:6])))
