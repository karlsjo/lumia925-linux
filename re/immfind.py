#!/usr/bin/python3
# Find Thumb-2 instructions using a given immediate (any form) and report their function (via .pdata).
#   immfind.py file.sys 0x150 [0x151 ...]
import struct, sys, pefile
from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
from capstone.arm import ARM_OP_IMM

p = pefile.PE(sys.argv[1]); img = p.get_memory_mapped_image()
want = {int(a, 16) for a in sys.argv[2:]}
funcs = []
pd = p.OPTIONAL_HEADER.DATA_DIRECTORY[3]
for off in range(pd.VirtualAddress, pd.VirtualAddress + pd.Size, 8):
    b, u = struct.unpack_from("<II", img, off); b &= ~1
    ln = ((u >> 2) & 0x7ff) * 2 if u & 3 else (struct.unpack_from("<I", img, u)[0] & 0x3ffff) * 2
    funcs.append((b, b + ln))
funcs.sort()
def fof(a):
    for b, e in funcs:
        if b <= a < e: return "%x..%x" % (b, e)
    return "?"
md = Cs(CS_ARCH_ARM, CS_MODE_THUMB); md.detail = True; md.skipdata = True
for s in p.sections:
    if not s.Name.startswith(b".text") and not s.Name.startswith(b"PAGE"):
        continue
    d = bytes(img[s.VirtualAddress:s.VirtualAddress + s.Misc_VirtualSize])
    for ins in md.disasm(d, s.VirtualAddress):
        if ins.id == 0:            # skipped data
            continue
        for op in ins.operands:
            if op.type == ARM_OP_IMM and (op.imm & 0xffffffff) in want:
                print("%06x [fn %s] %s %s" % (ins.address, fof(ins.address), ins.mnemonic, ins.op_str))
