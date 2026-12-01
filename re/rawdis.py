#!/usr/bin/python3
# rawdis.py file.sys RVA LEN -> Thumb-2 disassembly of raw bytes (for stubs without .pdata)
import sys, pefile, capstone
f, rva, n = sys.argv[1], int(sys.argv[2], 16), int(sys.argv[3], 16)
pe = pefile.PE(f, fast_load=True); d = open(f, "rb").read(); o = pe.get_offset_from_rva(rva)
md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB)
for i in md.disasm(d[o:o + n], rva):
    print("  %06x: %-8s %s" % (i.address, i.mnemonic, i.op_str))
