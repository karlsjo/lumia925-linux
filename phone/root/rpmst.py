#!/usr/bin/python3
# rpmst.py: dump the MSM8960 RPM *aggregated* status (what the RPM actually runs, all masters).
import mmap, os, struct
f = os.open("/dev/mem", os.O_RDONLY | os.O_SYNC)
m = mmap.mmap(f, 0x1000, mmap.MAP_SHARED, mmap.PROT_READ, offset=0x108000)
s = lambda i: struct.unpack_from("<I", m, i * 4)[0]
print("fw %d.%d.%d" % (s(0), s(1), s(2)))
for n, i in [("cxo",9),("pxo",10),("afab",11),("sfab",12),("mmfab",13),("daytona",14),("sfpb",15),("cfpb",16),("mmfpb",17),("ebi1",18)]:
    print("%-8s %d kHz" % (n, s(i)))
names = ["S%d" % k for k in range(1, 9)] + ["L%d" % k for k in range(1, 30)] + ["CLK1", "CLK2"]
for k, n in enumerate(names):
    a, b = s(31 + 2 * k), s(32 + 2 * k)
    print("%-5s %08x %08x  uV=%d" % (n, a, b, a & 0x7fffff))
for k in range(7):
    print("LVS%d %08x" % (k + 1, s(109 + k)))
print("NCP %08x %08x  CXO_BUF %08x  DDR_DMM %08x %08x" % (s(116), s(117), s(118), s(121), s(122)))
