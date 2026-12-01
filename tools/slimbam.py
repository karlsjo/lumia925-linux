#!/usr/bin/python3
# Lumia 925 debug: initialize the LPASS SLIMbus BAM (0x28084000, BAM v1.3 register layout) the way
# the MSM8960 downstream kernel does (slim-msm-ctrl.c msm_slim_sps_init + sps bam.c
# bam_security_init / bam_init, SPS_BAM_MGR_LOCAL + SPS_BAM_SEC_DO_CONFIG). Nobody initializes it on
# our Linux (BAM_CTRL read 0), and the LPASS Q6 then fails every SLIMbus AFE port start.
# Needs the BAM clocks on (LCC sps_slimbus_clk via tools/clkon, SLIMbus controller awake).
import mmap, os, struct, sys

BAM = 0x28084000
fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
m = mmap.mmap(fd, 0x2000, mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=BAM)
def rd(o): return struct.unpack_from("<I", m, o)[0]
def wr(o, v): struct.pack_into("<I", m, o, v & 0xffffffff)
def field(o, mask, val):
    shift = (mask & -mask).bit_length() - 1
    wr(o, (rd(o) & ~mask) | ((val << shift) & mask))

CTRL, REVISION, DESC_CNT_TRSHLD, IRQ_EN, NUM_PIPES, CNFG_BITS = 0xf80, 0xf84, 0xf88, 0xf9c, 0xfbc, 0xffc
def IRQ_SRCS_MSK_EE(n): return 0x1804 + 128 * n
def P_TRUST_REG(n): return 0x30 + 128 * n
BAM_SW_RST, BAM_EN = 0x1, 0x2
BAM_P_EE, BAM_P_VMID = 0x3, 0x1f00
BAM_IRQ = 0x80000000

rev = rd(REVISION); npipes = rd(NUM_PIPES) & 0xff
print("REVISION 0x%08x (rev 0x%x, secured %d), pipes %d, CTRL 0x%08x" %
      (rev, rev & 0xff, bool(rev & 0x10000), npipes, rd(CTRL)))
if not (2 <= (rev & 0xff) <= 0x2f):
    sys.exit("BAM not accessible")

# 1) security: pipe -> execution environment (downstream sec_props for the SLIMbus BAM)
EES = [(0, 0, 0x00FFFF98), (1, 1, 0x3F000007), (2, 2, 0x00000060)]   # (ee, vmid, pipe_mask)
for ee, vmid, mask in EES:
    for pipe in range(npipes):
        if mask & (1 << pipe):
            field(P_TRUST_REG(pipe), BAM_P_EE, ee)
            field(P_TRUST_REG(pipe), BAM_P_VMID, vmid)

# 2) bam_init for the apps EE (1)
field(CTRL, BAM_SW_RST, 1)
field(CTRL, BAM_SW_RST, 0)
field(CTRL, BAM_EN, 1)
wr(DESC_CNT_TRSHLD, 0x8000)
wr(CNFG_BITS, 0xffffffff & ~(1 << 11))
field(IRQ_SRCS_MSK_EE(1), BAM_IRQ, 1)
wr(IRQ_EN, 0x6)                       # BAM_ERROR_EN | BAM_HRESP_ERR_EN

print("after init: CTRL 0x%08x CNFG 0x%08x TRSHLD 0x%x" % (rd(CTRL), rd(CNFG_BITS), rd(DESC_CNT_TRSHLD)))
print("pipe EEs:", " ".join("%d:%d" % (p, rd(P_TRUST_REG(p)) & 3) for p in range(npipes)))
