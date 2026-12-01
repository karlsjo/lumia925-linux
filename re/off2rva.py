#!/usr/bin/python3
# off2rva.py file.sys OFFSET...  -> RVA/VA for file offsets (and the reverse with --rva)
import sys, pefile
pe = pefile.PE(sys.argv[1], fast_load=True)
rev = sys.argv[2] == "--rva"
for a in sys.argv[3 if rev else 2:]:
    v = int(a, 16)
    if rev:
        print("rva 0x%x -> off 0x%x" % (v, pe.get_offset_from_rva(v)))
    else:
        r = pe.get_rva_from_offset(v)
        print("off 0x%x -> rva 0x%x va 0x%x" % (v, r, r + pe.OPTIONAL_HEADER.ImageBase))
