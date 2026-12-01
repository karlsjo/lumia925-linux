#!/usr/bin/python3
# Lumia 925 debug: play the pcmbuf sine tone through the LPASS Q6 (qdsp6 v1 API, MSM8960):
#   ADM_CMD_COPP_OPEN on AFE SLIMBUS_0_RX -> ASM_STREAM_CMD_OPEN_WRITE (LINEAR_PCM) ->
#   ASM_DATA_CMD_MEDIA_FORMAT_UPDATE -> ADM_CMD_MATRIX_MAP_ROUTINGS -> ASM_SESSION_CMD_MEMORY_MAP ->
#   ASM_SESSION_CMD_RUN -> ASM_DATA_CMD_WRITE (re-queued on WRITE_DONE) for SECONDS.
# Structures/opcodes: downstream include/sound/apr_audio.h + q6asm.c/q6adm.c; header style
# (0x250, per-service source svc) from Windows qcq6ad8960.sys: ASM src 4 -> 7, ADM src 5 -> 8.
# The AFE port (0x4000) must already be started (afesch.py + afeslim.py start).
#   asmplay.py [SECONDS]
import os, select, struct, sys, time

CLOSE_ONLY = len(sys.argv) > 1 and sys.argv[1] == "close"     # asmplay.py close: free leaked sessions
SECS = float(sys.argv[1]) if len(sys.argv) > 1 and not CLOSE_ONLY else 5
P = "/sys/module/pcmbuf/parameters/"
phys = int(open(P + "phys").read()); bufsize = int(open(P + "bufsize").read())
nbufs = int(open(P + "nbufs").read())
AFE_PORT, SESSION = 0x4000, 1
ASM_PORT = (SESSION << 8) | 1

fd = os.open("/dev/rpmsg0", os.O_RDWR)
poll = select.poll(); poll.register(fd, select.POLLIN)
tok = [0x5000]
NAMES = {0x110e8: "BASIC_RSP", 0x1030a: "ADM_CMDRSP_COPP_OPEN", 0x10bdf: "ASM_WRITE_DONE",
         0x10bdd: "ASM_EOS", 0x10c17: "ASM_RX_UNDERFLOW"}

def send(src, dst, port_s, port_d, op, body, what):
    tok[0] += 1
    os.write(fd, struct.pack("<HHBBHBBHII", 0x250, 20 + len(body), src, 5, port_s, dst, 4, port_d,
                             tok[0], op) + body)
    print("-> %-26s op 0x%05x (%d B)" % (what, op, 20 + len(body)))

def recv(timeout_ms=1500, want=None):
    out = []
    while poll.poll(timeout_ms):
        r = os.read(fd, 4096)
        h = struct.unpack_from("<HHBBHBBHII", r); b = r[24:]     # skip the leading counter word
        op = h[9]; name = NAMES.get(op, "0x%05x" % op)
        if op == 0x110e8 and len(b) >= 8:
            o, s = struct.unpack_from("<II", b)
            print("   <- %s for 0x%05x: status %d%s" % (name, o, s, "" if s == 0 else "  <-- ERROR"))
        elif op == 0x1030a and len(b) >= 6:
            s, copp = struct.unpack_from("<IH", b)
            print("   <- %s: status %d copp_id %d" % (name, s, copp))
        elif op != 0x10bdf:
            print("   <- %s port 0x%x: %s" % (name, h[7], b[:24].hex()))
        out.append((op, b))
        if want and op == want:
            break
        timeout_ms = 300
    return out

def cleanup(copps):
    # ASM_STREAM_CMD_CLOSE (session) + ADM_CMD_COPP_CLOSE (dest port = copp id), header-only packets
    send(4, 7, ASM_PORT, ASM_PORT, 0x10bcd, b"", "ASM_STREAM_CMD_CLOSE"); recv(1000)
    for c in copps:
        send(5, 8, AFE_PORT, c, 0x10305, b"", "ADM_CMD_COPP_CLOSE %d" % c); recv(1000)

if CLOSE_ONLY:
    cleanup(range(8))
    sys.exit(0)

# 1) COPP on the AFE port
send(5, 8, AFE_PORT, AFE_PORT, 0x10304,
     struct.pack("<HHHHIHHI", 0, 1, AFE_PORT, 0xffff, 0x10be3, 2, 0, 48000), "ADM_CMD_COPP_OPEN")
copp = None
for op, b in recv(3000):
    if op == 0x1030a and len(b) >= 6:
        copp = struct.unpack_from("<IH", b)[1]
if copp is None:
    sys.exit("no COPP")
# 2) ASM stream
send(4, 7, ASM_PORT, ASM_PORT, 0x10bca, struct.pack("<IHHII", 2, 0, 0, 0x10be4, 0x10be5),
     "ASM_STREAM_CMD_OPEN_WRITE"); recv()
send(4, 7, ASM_PORT, ASM_PORT, 0x10bdc, struct.pack("<IIHHIHH", 0x10be5, 12, 2, 16, 48000, 1, 1),
     "ASM_MEDIA_FORMAT_UPDATE"); recv()
# 3) routing session -> COPP (8 session slots of {id, num_copps, copp_id[6]})
sess = struct.pack("<HH6H", SESSION, 1, copp, 0, 0, 0, 0, 0) + bytes(16 * 7)
send(5, 8, copp, copp, 0x10301, struct.pack("<II", 0, 1) + sess, "ADM_MATRIX_MAP_ROUTINGS"); recv()
# 4) shared memory, run, data
send(4, 7, 0, 0, 0x10c32, struct.pack("<IIHH", phys, bufsize * nbufs, 0, 0), "ASM_MEMORY_MAP"); recv()
send(4, 7, ASM_PORT, ASM_PORT, 0x10bd2, struct.pack("<III", 0, 0, 0), "ASM_SESSION_CMD_RUN"); recv()

def write(i):
    send(4, 7, ASM_PORT, ASM_PORT, 0x10bd9,
         struct.pack("<IIIIII", phys + i * bufsize, bufsize, i, 0, 0, 0), "ASM_DATA_CMD_WRITE %d" % i)

for i in range(nbufs):
    write(i)
# re-queue each buffer as soon as its WRITE_DONE arrives (not after a quiet period)
start = time.time(); end = start + SECS; done = 0; first = last = None
while time.time() < end:
    if not poll.poll(500):
        continue
    r = os.read(fd, 4096)
    op = struct.unpack_from("<I", r, 16)[0]; b = r[24:]
    if op != 0x10bdf or len(b) < 8:
        print("   <- op 0x%05x %s" % (op, b[:24].hex()))
        continue
    addr, st = struct.unpack_from("<II", b)
    done += 1; last = time.time(); first = first or last
    if done <= 4 or done % 50 == 0:
        print("   <- ASM_WRITE_DONE #%d buf 0x%08x status %d" % (done, addr, st))
    i = (addr - phys) // bufsize
    os.write(fd, struct.pack("<HHBBHBBHII", 0x250, 44, 4, 5, ASM_PORT, 7, 4, ASM_PORT,
                             0x6000 + done, 0x10bd9) +
             struct.pack("<IIIIII", addr, bufsize, i, 0, 0, 0))
cleanup([copp])
rate = (done - 1) / (last - first) if done > 1 else 0
print("WRITE_DONE events: %d, steady %.2f buffers/s = %.0f frames/s (expect %.1f buffers/s)" %
      (done, rate, rate * bufsize / 4, 48000.0 / (bufsize / 4)))
