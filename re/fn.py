#!/usr/bin/python3
# Disassemble the function(s) of a Windows ARM (Thumb-2) PE that contain given RVAs, using .pdata
# for function bounds, and annotate PC-relative literal loads with their values (and strings).
#   fn.py file.sys rva [rva ...]        (rva = address inside the function or of a literal)
#   fn.py file.sys lit 0x11130          (find functions whose literal pool contains this value)
import struct, sys, pefile
from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB

p = pefile.PE(sys.argv[1])
base = p.OPTIONAL_HEADER.ImageBase
img = p.get_memory_mapped_image()

def u32(rva): return struct.unpack_from("<I", img, rva)[0]

# ARM .pdata: {BeginAddress, UnwindData}; packed unwind data: FunctionLength = bits 2..12 * 2
funcs = []
pd = p.OPTIONAL_HEADER.DATA_DIRECTORY[3]
for off in range(pd.VirtualAddress, pd.VirtualAddress + pd.Size, 8):
    begin, unw = struct.unpack_from("<II", img, off)
    begin &= ~1
    if unw & 3:                       # packed
        length = ((unw >> 2) & 0x7ff) * 2
    else:                             # .xdata record
        x = u32(unw)
        length = (x & 0x3ffff) * 2
    funcs.append((begin, begin + length))
funcs.sort()

def func_of(rva):
    for b, e in funcs:
        if b <= rva < e + 0x400:      # literal pools follow the function body
            if rva < e or True:
                pass
        if b <= rva < e:
            return (b, e)
    # literal: belongs to the closest function before it
    prev = [f for f in funcs if f[0] <= rva]
    return prev[-1] if prev else None

def string_at(rva):
    try:
        s = img[rva:rva + 80].split(b"\0")[0]
        if len(s) >= 4 and all(32 <= c < 127 for c in s):
            return s.decode()
        w = img[rva:rva + 160].decode("utf-16-le", "ignore").split("\0")[0]
        if len(w) >= 4 and w.isprintable():
            return "L" + w
    except Exception:
        pass
    return None

md = Cs(CS_ARCH_ARM, CS_MODE_THUMB); md.skipdata = True

def dump(b, e):
    print("=== function 0x%x..0x%x (va 0x%x)" % (b, e, base + b))
    for ins in md.disasm(bytes(img[b:e]), b):
        note = ""
        if ins.mnemonic.startswith("ldr") and "[pc" in ins.op_str:
            try:
                imm = int(ins.op_str.split("#")[-1].rstrip("]"), 0)
            except ValueError:
                imm = 0
            lit = ((ins.address + 4) & ~3) + imm
            if 0 <= lit < len(img) - 4:
                v = u32(lit)
                note = "    ; =0x%08x" % v
                if base <= v < base + len(img):
                    s = string_at(v - base)
                    note += " (rva 0x%x%s)" % (v - base, (' "%s"' % s) if s else "")
        print("  %06x: %-8s %s%s" % (ins.address, ins.mnemonic, ins.op_str, note))

args = sys.argv[2:]
if args and args[0] == "lit":
    want = int(args[1], 16)
    seen = set()
    for off in range(0, len(img) - 4, 4):
        if u32(off) == want:
            f = func_of(off)
            if f and f not in seen:
                seen.add(f); print("literal 0x%x at rva 0x%x -> function 0x%x..0x%x" % (want, off, *f))
else:
    for a in args:
        f = func_of(int(a, 16))
        if f:
            dump(*f)
