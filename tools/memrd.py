#!/usr/bin/python3
# Read 32-bit words from physical memory. memrd.py ADDR [COUNT]
import mmap, os, struct, sys

addr = int(sys.argv[1], 0); n = int(sys.argv[2], 0) if len(sys.argv) > 2 else 1
base = addr & ~0xfff
f = os.open("/dev/mem", os.O_RDONLY | os.O_SYNC)
m = mmap.mmap(f, ((addr - base + 4 * n + 0xfff) & ~0xfff), mmap.MAP_SHARED, mmap.PROT_READ, offset=base)
for i in range(n):
    a = addr + 4 * i
    if i % 4 == 0:
        print("%s%08x:" % ("\n" if i else "", a), end="")
    print(" %08x" % struct.unpack_from("<I", m, a - base)[0], end="")
print()
