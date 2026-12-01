#!/usr/bin/python3
# Lumia 925: list MMCC (multimedia clock controller, 0x04000000) branch clocks that are enabled.
# Linux has no MMCC driver here, so these are exactly what UEFI left running. Read-only.
# Table: mmcc-branches.txt "name enable_reg enable_bit halt_reg halt_bit" (from mmcc-msm8960.c).
import mmap, os, struct, sys
tbl = sys.argv[1] if len(sys.argv) > 1 else "/root/mmcc-branches.txt"
f = os.open("/dev/mem", os.O_RDONLY | os.O_SYNC)
m = mmap.mmap(f, 0x1000, mmap.MAP_SHARED, mmap.PROT_READ, offset=0x04000000)
rd = lambda o: struct.unpack_from("<I", m, o)[0]
on = []
for line in open(tbl):
    p = line.split()
    n, er, eb = p[:3]; hr, hb = (p[3], p[4]) if len(p) == 5 else ("", "0")
    en = (rd(int(er, 16)) >> int(eb)) & 1
    # halt bit: 1 = clock halted (not running) for most MMCC branches
    halted = (rd(int(hr, 16)) >> int(hb)) & 1 if hr else -1
    if en or halted == 0:
        on.append("%s(en=%d,halt=%d)" % (n, en, halted))
print("%d of %d branches enabled/running:" % (len(on), sum(1 for _ in open(tbl))))
print(" ".join(on))
