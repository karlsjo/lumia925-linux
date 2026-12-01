#!/usr/bin/python3
# Linear Thumb-2 sweep of a Windows ARM driver: rebuild 32-bit constants made with MOVW/MOVT
# (and plain MOVW / MOV immediates) and list those in the APR opcode range 0x00010000-0x00013fff,
# plus references to given string RVAs.  consts.py file.sys [lo hi]
import sys, pefile
from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
from capstone.arm import ARM_OP_IMM, ARM_OP_REG

path = sys.argv[1]
lo = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0x00010000
hi = int(sys.argv[3], 16) if len(sys.argv) > 3 else 0x00013fff
p = pefile.PE(path)
base = p.OPTIONAL_HEADER.ImageBase
text = next(s for s in p.sections if s.Name.startswith(b".text"))
code = text.get_data()
va0 = base + text.VirtualAddress

md = Cs(CS_ARCH_ARM, CS_MODE_THUMB); md.detail = True; md.skipdata = True
low = {}          # reg -> (value, addr) from last movw
hits = []
for ins in md.disasm(code, va0):
    m = ins.mnemonic
    if m in ("movw", "mov", "movs", "mov.w") and len(ins.operands) == 2 and ins.operands[1].type == ARM_OP_IMM:
        r = ins.operands[0].reg; v = ins.operands[1].imm & 0xffffffff
        low[r] = (v, ins.address)
        if lo <= v <= hi:
            hits.append((ins.address, v, "imm"))
    elif m == "movt" and ins.operands[0].type == ARM_OP_REG:
        r = ins.operands[0].reg
        if r in low:
            v = ((ins.operands[1].imm & 0xffff) << 16) | (low[r][0] & 0xffff)
            if lo <= v <= hi:
                hits.append((low[r][1], v, "movw/movt"))
            low[r] = (v, low[r][1])
for a, v, how in sorted(hits):
    print("0x%08x  0x%08x  %s" % (a, v, how))
