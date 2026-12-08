#!/usr/bin/python3
# Dump both FIFO halves of an SMD channel (default IPCROUTER cid 15: SMEM item 338+15) from /dev/mem.
import mmap, os, struct, binascii, sys
item = int(sys.argv[1]) if len(sys.argv) > 1 else 353
n = int(sys.argv[2]) if len(sys.argv) > 2 else 112
fd = os.open("/dev/mem", os.O_RDONLY | os.O_SYNC)
m = mmap.mmap(fd, 0x200000, mmap.MAP_SHARED, mmap.PROT_READ, offset=0x80000000)
a, o, s, x = struct.unpack_from("<4I", m, 208 + item * 16)
for name, base in (("first half (apps tx)", o), ("second half (remote tx)", o + s // 2)):
    d = m[base:base + n]
    print(name)
    for i in range(0, n, 16):
        print("  %3d: %s" % (i, binascii.hexlify(d[i:i + 16], " ", 4).decode()))
