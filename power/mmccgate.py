#!/usr/bin/python3
# Lumia 925: gate (off) or ungate (on) MMCC branch clocks that UEFI left running, by name.
#   mmccgate.py off gmem_axi_clk vfe_ahb_clk ...      mmccgate.py on ...
# Only clocks of multimedia blocks Linux never uses are allowed (display MDP/DSI, IMEM, SMMU, AMP
# are refused). Table: /root/mmcc-branches.txt (from mmcc-msm8960.c). Writes /dev/mem (0x04000000).
import mmap, os, struct, sys
ALLOWED = {"gmem_axi_clk", "gfx2d0_ahb_clk", "gfx2d1_ahb_clk", "gfx3d_ahb_clk",
           "vcodec_axi_clk", "vcodec_axi_a_clk", "vcodec_axi_b_clk", "vcodec_ahb_clk",
           "vfe_axi_clk", "vfe_ahb_clk", "csi_ahb_clk", "vpe_axi_clk", "vpe_ahb_clk",
           "ijpeg_axi_clk", "ijpeg_ahb_clk", "jpegd_axi_clk", "jpegd_ahb_clk",
           "rot_axi_clk", "rot_ahb_clk", "tv_enc_ahb_clk"}
tbl = {}
for line in open("/root/mmcc-branches.txt"):
    p = line.split()
    tbl[p[0]] = (int(p[1], 16), int(p[2]))
op, names = sys.argv[1], sys.argv[2:]
assert op in ("on", "off")
f = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
m = mmap.mmap(f, 0x1000, mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=0x04000000)
for n in names:
    if n not in ALLOWED or n not in tbl:
        print("refused:", n); continue
    reg, bit = tbl[n]
    v = struct.unpack_from("<I", m, reg)[0]
    nv = (v | (1 << bit)) if op == "on" else (v & ~(1 << bit))
    struct.pack_into("<I", m, reg, nv)
    print("%s %s: reg 0x%04x %08x -> %08x" % (n, op, reg, v, struct.unpack_from("<I", m, reg)[0]))
