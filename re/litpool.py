#!/usr/bin/python3
# List values loaded with PC-relative LDR in .text (literal pools), excluding pointers into the image
# and small numbers, with the loading function and count.  litpool.py file.sys [min]
import struct, sys, pefile
from collections import defaultdict
from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB

p = pefile.PE(sys.argv[1]); img = p.get_memory_mapped_image()
base = p.OPTIONAL_HEADER.ImageBase
lo = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0x10000
md = Cs(CS_ARCH_ARM, CS_MODE_THUMB); md.skipdata = True
uses = defaultdict(list)
for s in p.sections:
    if not (s.Name.startswith(b".text") or s.Name.startswith(b"PAGE") or s.Name.startswith(b"INIT")):
        continue
    for ins in md.disasm(bytes(img[s.VirtualAddress:s.VirtualAddress + s.Misc_VirtualSize]), s.VirtualAddress):
        if ins.mnemonic.startswith("ldr") and "[pc" in ins.op_str:
            try:
                imm = int(ins.op_str.split("#")[-1].rstrip("]"), 0)
            except ValueError:
                continue
            a = ((ins.address + 4) & ~3) + imm
            if 0 <= a < len(img) - 4:
                v = struct.unpack_from("<I", img, a)[0]
                if v >= lo and not (base <= v < base + len(img)):
                    uses[v].append(ins.address)
for v in sorted(uses):
    print("0x%08x x%-3d %s" % (v, len(uses[v]), " ".join("%x" % a for a in uses[v][:8])))
