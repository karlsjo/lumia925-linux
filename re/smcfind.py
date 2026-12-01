#!/usr/bin/python3
# Find Thumb-2 SMC instructions (smc #imm4: F7Fx 8000) in a driver's .text and report their RVA.
import sys, struct, pefile
f = sys.argv[1]; pe = pefile.PE(f, fast_load=True); d = open(f, "rb").read()
for s in pe.sections:
    if not s.Name.startswith(b".text") and not s.Name.startswith(b"PAGE"): continue
    raw = d[s.PointerToRawData:s.PointerToRawData + s.SizeOfRawData]
    for i in range(0, len(raw) - 4, 2):
        hw1, hw2 = struct.unpack_from("<HH", raw, i)
        if (hw1 & 0xFFF0) == 0xF7F0 and hw2 == 0x8000:
            print("smc #%d at rva 0x%x (%s)" % (hw1 & 0xF, s.VirtualAddress + i, s.Name.rstrip(b"\0").decode()))
