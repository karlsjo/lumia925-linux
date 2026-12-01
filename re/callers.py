#!/usr/bin/python3
# For each call site of a target function (bl/blx #target) print the preceding instructions that
# set r0-r3, with literal values resolved, and the containing function.
#   callers.py file.sys 0x85c4 [more targets]
import struct, sys, pefile
from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB

p = pefile.PE(sys.argv[1]); img = p.get_memory_mapped_image()
targets = {int(a, 16) for a in sys.argv[2:]}
md = Cs(CS_ARCH_ARM, CS_MODE_THUMB); md.skipdata = True
def u32(a): return struct.unpack_from("<I", img, a)[0]
for s in p.sections:
    if not (s.Name.startswith(b".text") or s.Name.startswith(b"PAGE")):
        continue
    insns = list(md.disasm(bytes(img[s.VirtualAddress:s.VirtualAddress + s.Misc_VirtualSize]), s.VirtualAddress))
    for i, ins in enumerate(insns):
        if ins.mnemonic in ("bl", "blx") and ins.op_str.startswith("#"):
            t = int(ins.op_str[1:], 0)
            if t in targets:
                print("call 0x%x at %06x:" % (t, ins.address))
                for prev in insns[max(0, i - 10):i]:
                    note = ""
                    if prev.mnemonic.startswith("ldr") and "[pc" in prev.op_str:
                        try:
                            imm = int(prev.op_str.split("#")[-1].rstrip("]"), 0)
                            note = "  ; =0x%08x" % u32(((prev.address + 4) & ~3) + imm)
                        except ValueError:
                            pass
                    print("     %06x %-7s %s%s" % (prev.address, prev.mnemonic, prev.op_str, note))
