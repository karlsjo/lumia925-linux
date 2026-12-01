#!/usr/bin/python3
# ptrfind.py file.sys VA...  -> file offsets (+RVA) where a 32-bit pointer to VA is stored
import sys, struct, pefile
f = sys.argv[1]; d = open(f, "rb").read(); pe = pefile.PE(f, fast_load=True)
for a in sys.argv[2:]:
    v = int(a, 16); p = struct.pack("<I", v); i = d.find(p); hits = []
    while i >= 0:
        hits.append("off 0x%x (rva 0x%x)" % (i, pe.get_rva_from_offset(i))); i = d.find(p, i + 1)
    print("0x%x: %s" % (v, ", ".join(hits) or "none"))
