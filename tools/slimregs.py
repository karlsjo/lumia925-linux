#!/usr/bin/python3
# Lumia 925 debug: dump MSM8960 SLIMbus (v1 register layout) manager/framer/PGD port state and the
# SLIMbus BAM pipes used by the Q6 (pipe n <-> PGD port n) via /dev/mem.
#   slimregs.py [PORTS] [N] [INTERVAL] [PIPES]   e.g. slimregs.py 0,1 5 0.2 3,4
import mmap, os, struct, sys, time

SLIM, BAM = 0x28080000, 0x28084000
ports = [int(x) for x in (sys.argv[1] if len(sys.argv) > 1 else "0,1").split(",")]
n = int(sys.argv[2]) if len(sys.argv) > 2 else 1
dt = float(sys.argv[3]) if len(sys.argv) > 3 else 0.2
pipes = [int(x) for x in (sys.argv[4] if len(sys.argv) > 4 else "3,4").split(",")]
f = os.open("/dev/mem", os.O_RDONLY | os.O_SYNC)
s = mmap.mmap(f, 0x2000, mmap.MAP_SHARED, mmap.PROT_READ, offset=SLIM)
b = mmap.mmap(f, 0x2000, mmap.MAP_SHARED, mmap.PROT_READ, offset=BAM)
r = lambda m, o: struct.unpack_from("<I", m, o)[0]

for it in range(n):
    print("--- t=%.2f  MGR_STATUS %08x FRM_STAT %08x INTF_STAT %08x PGD_STAT %08x "
          "PGD_IE %08x PGD_VE %08x MGR_VE %08x FRM_IE %08x" %
          (it * dt, r(s, 0x204), r(s, 0x404), r(s, 0x604), r(s, 0x1004),
           r(s, 0x1700), r(s, 0x1710), r(s, 0x300), r(s, 0x430)))
    print("    PGD_PORT_INT_ST EE0 %08x EE1 %08x" % (r(s, 0x1034), r(s, 0x1044)))
    for p in ports:
        o = 0x1080 + 32 * p
        print("    port %d CFG %08x STAT %08x PARAM %08x BLK %08x TRAN %08x MCHAN %08x PSHPLL %08x" %
              (p, *(r(s, o + 4 * i) for i in range(7))))
    # BAM v1.3: P_CTRL 0x0+128n, P_IRQ_STTS 0x10+128n, P_TRUST 0x30+128n; per-pipe block 0x1000+64n
    # (P_SW_OFSTS +0x0, ... P_EVNT_REG +0x18, P_DESC_FIFO_ADDR +0x1c, P_FIFO_SIZES +0x20)
    for p in pipes:
        print("    pipe %d CTRL %08x IRQ_STTS %08x TRUST %08x | blk %s" %
              (p, r(b, 128 * p), r(b, 128 * p + 0x10), r(b, 128 * p + 0x30),
               " ".join("%08x" % r(b, 0x1000 + 64 * p + 4 * i) for i in range(12))))
    if it + 1 < n:
        time.sleep(dt)
