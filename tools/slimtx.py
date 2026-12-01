#!/usr/bin/python3
# Lumia 925 debug: play PCM to SLIMbus from the APPS side, bypassing the Q6. Uses an apps-owned MSM PGD
# port (default 17, PGD_OWN_EE1 = ports 17..22) and its SLIMbus BAM pipe (PGD_PORT_STAT bits 11:4) in
# BAM system mode (consumer, memory -> peripheral), like downstream slim-msm-ctrl msm_slim_connect_pipe_port
# + sps bam_pipe_init. Data = pcmbuf buffers 0..2 (sine, sent as a mono 16-bit stream, PGD port PACK mode);
# descriptor FIFO = start of pcmbuf buffer 3.
# Run after the SLIMbus BAM init (slimbam.py). Then connect the port to a channel:
#   insmod slimchan.ko go=1 src_la=<MSM PGD la> src_port=17 tabla_la=<Tabla PGD la> chans=138 ports=10
#   slimtx.py [SECONDS] [PORT]
import mmap, os, struct, sys, time

SECS = float(sys.argv[1]) if len(sys.argv) > 1 else 10
PORT = int(sys.argv[2]) if len(sys.argv) > 2 else 17
SLIM, BAM = 0x28080000, 0x28084000
P = "/sys/module/pcmbuf/parameters/"
phys = int(open(P + "phys").read()); bufsize = int(open(P + "bufsize").read())
DESC = phys + 3 * bufsize
DESC = (DESC + 0xff) & ~0xff
DESC_SIZE = 0x100                    # 32 descriptors
CHUNK = 4800                         # bytes per descriptor (50 ms of mono 16-bit 48 kHz)
NCHUNK = (3 * bufsize) // CHUNK

fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
s = mmap.mmap(fd, 0x2000, mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=SLIM)
b = mmap.mmap(fd, 0x2000, mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=BAM)
dbase = DESC & ~0xfff
d = mmap.mmap(fd, ((DESC - dbase) + DESC_SIZE + 0xfff) & ~0xfff, mmap.MAP_SHARED,
              mmap.PROT_READ | mmap.PROT_WRITE, offset=dbase)
rd = lambda m, o: struct.unpack_from("<I", m, o)[0]
def wr(m, o, v): struct.pack_into("<I", m, o, v & 0xffffffff)

PCFG, PSTAT = 0x1080 + 32 * PORT, 0x1084 + 32 * PORT
pipe = (rd(s, PSTAT) >> 4) & 0xff
print("PGD port %d: STAT %08x -> BAM pipe %d; own EE1 %08x" % (PORT, rd(s, PSTAT), pipe, rd(s, 0x1024)))
P_CTRL, P_RST, P_IRQ_EN, P_TRUST = 128 * pipe, 128 * pipe + 4, 128 * pipe + 0x18, 128 * pipe + 0x30
blk = 0x1000 + 64 * pipe
P_SW_OFSTS, P_EVNT_REG, P_DESC_ADDR, P_FIFO_SIZES, P_EVNT_TRSHLD = blk, blk + 0x18, blk + 0x1c, blk + 0x20, blk + 0x28
print("pipe %d trust %08x ctrl %08x" % (pipe, rd(b, P_TRUST), rd(b, P_CTRL)))

# pipe init (system mode, consumer)
wr(b, P_RST, 1); wr(b, P_RST, 0)
wr(b, P_IRQ_EN, 0)
wr(b, P_CTRL, 0x20)                  # P_SYS_MODE, direction 0 = consumer
wr(b, P_EVNT_TRSHLD, 0x200)
wr(b, P_DESC_ADDR, DESC)
wr(b, P_FIFO_SIZES, DESC_SIZE)
for i in range(DESC_SIZE // 4):
    wr(d, DESC - dbase + 4 * i, 0)
wr(b, P_CTRL, 0x22)                  # + P_EN
# PGD port: watermark 8, pack, enable (downstream msm_slim_connect_endp)
wr(s, PCFG, (8 << 1) | (1 << 6) | 1)
print("port CFG %08x STAT %08x; pipe CTRL %08x desc %08x sizes %08x" %
      (rd(s, PCFG), rd(s, PSTAT), rd(b, P_CTRL), rd(b, P_DESC_ADDR), rd(b, P_FIFO_SIZES)))

w = 0; k = 0; queued = 0
def push():
    global w, k, queued
    addr = phys + (k % NCHUNK) * CHUNK
    struct.pack_into("<IHH", d, DESC - dbase + w, addr, CHUNK, 0)
    w = (w + 8) % DESC_SIZE; k += 1; queued += 1

end = time.time() + SECS; last = 0; t0 = time.time()
while time.time() < end:
    r = rd(b, P_SW_OFSTS) & 0xffff
    while (w + 8) % DESC_SIZE != r:      # keep one slot free
        push()
    wr(b, P_EVNT_REG, w)
    if time.time() - last > 1:
        last = time.time()
        print("t=%4.1f read ofs 0x%03x write 0x%03x queued %d (%.1f desc/s, expect %.1f) STAT %08x IRQ %08x" %
              (last - t0, r, w, queued, (queued - 31) / max(last - t0, 1e-3), 48000 * 2 / CHUNK,
               rd(s, PSTAT), rd(b, 128 * pipe + 0x10)))
    time.sleep(0.01)
wr(s, PCFG, rd(s, PCFG) & ~1)
wr(b, P_CTRL, 0x20)
print("stopped")
