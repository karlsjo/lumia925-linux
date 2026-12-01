#!/usr/bin/python3
# Lumia 925 debug: list the SMD channel allocation table (SMEM item 13) from /dev/mem.
# SMEM at 0x80000000 (2 MB). Legacy SMEM header: proc_comm[4] (64 B) + version[32] (128 B) +
# initialized, free_offset, available, reserved, then toc[512] of {allocated, offset, size, aux}.
# Table entries: {char name[20]; u32 cid; u32 flags; u32 ref_count}; edge = flags & 0xff
# (0 = apps-modem, 1 = apps-LPASS Q6, 3 = apps-DSPS, 6 = apps-Riva).
import mmap, os, struct, sys

SMEM, SIZE = 0x80000000, 0x200000
EDGES = {0: "modem", 1: "lpass", 2: "modem-q6", 3: "dsps", 4: "q6-dsps", 6: "wcnss"}

fd = os.open("/dev/mem", os.O_RDONLY | os.O_SYNC)
m = mmap.mmap(fd, SIZE, mmap.MAP_SHARED, mmap.PROT_READ, offset=SMEM)
def u32(off): return struct.unpack_from("<I", m, off)[0]

toc = 208
alloc, off, size, _ = struct.unpack_from("<4I", m, toc + 13 * 16)
if not alloc:
    sys.exit("SMEM item 13 not allocated")
want = sys.argv[1] if len(sys.argv) > 1 else None
for i in range(size // 32):
    name, cid, flags, ref = struct.unpack_from("<20s3I", m, off + i * 32)
    name = name.split(b"\0")[0].decode(errors="replace")
    if not name and not ref:
        continue
    edge = EDGES.get(flags & 0xff, flags & 0xff)
    if want and edge != want:
        continue
    print(f"cid {cid:3d} edge {edge:8} type {(flags >> 8) & 0xff} ref {ref}  {name}")
