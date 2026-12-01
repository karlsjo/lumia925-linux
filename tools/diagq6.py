#!/usr/bin/python3
# Lumia 925 debug: read F3 debug messages from the LPASS Q6 over its DIAG SMD channels
# (bound to rpmsg_char by diagdump.py). Masks are enabled ONLY through the control channel with the
# exact MSM8960 downstream format (drivers/char/diag/diagfwd.c diag_send_msg_mask_update):
#   struct diag_ctrl_msg_mask { u32 cmd_type = 11 (DIAG_CTRL_MSG_F3_MASK); u32 data_len = 11 + 4n;
#     u8 stream_id = 1; u8 status = 3 (valid mask); u8 msg_mode = 0; u16 ssid_first; u16 ssid_last;
#     u32 msg_mask_size = n; u32 mask[n]; } __packed
# Nothing is written to the data channel (downstream apps diag only reads peripheral data there).
# Peripheral data is HDLC framed; F3 messages are DIAG_EXT_MSG_F (0x79).
#   diagq6.py SECONDS [cmd ...]
import os, select, struct, subprocess, sys, time

def unhdlc(buf):
    frames, cur, esc = [], bytearray(), False
    for b in buf:
        if b == 0x7e:
            if len(cur) >= 3:
                frames.append(bytes(cur[:-2]))
            cur = bytearray()
        elif b == 0x7d:
            esc = True
        else:
            cur.append(b ^ 0x20 if esc else b); esc = False
    return frames

def node(name):
    d = "/sys/bus/rpmsg/devices/smd:lpass-edge.%s.-1.-1" % name
    if not os.path.exists(d + "/rpmsg"):
        open(d + "/driver_override", "w").write("rpmsg_chrdev")
        open("/sys/bus/rpmsg/drivers/rpmsg_chrdev/bind", "w").write(os.path.basename(d))
    return os.open("/dev/" + os.listdir(d + "/rpmsg")[0], os.O_RDWR)

data, cntl = node("DIAG"), node("DIAG_CNTL")

def cstr(b, off):
    e = b.find(b"\0", off)
    if e < 0:
        e = len(b)
    return b[off:e].decode(errors="replace"), e + 1

def decode(f):
    if f[0] == 0x79 and len(f) >= 20:          # DIAG_EXT_MSG_F
        nargs = f[3]
        line, ssid, mask = struct.unpack_from("<HHI", f, 12)
        args = struct.unpack_from("<%dI" % nargs, f, 20) if len(f) >= 20 + 4 * nargs else ()
        fmt, o = cstr(f, 20 + 4 * nargs)
        fname, _ = cstr(f, o)
        try:
            msg = fmt % tuple(args[:fmt.count("%") - 2 * fmt.count("%%")])
        except Exception:
            msg = fmt + " " + str([hex(a) for a in args])
        return "F3 %s:%d [ssid %d] %s" % (fname, line, ssid, msg)
    return "diag 0x%02x: %s" % (f[0], f[:48].hex())

def pump(secs):
    p = select.poll(); p.register(data, select.POLLIN); p.register(cntl, select.POLLIN)
    end = time.time() + secs
    while time.time() < end:
        for fd, _ in p.poll(200):
            b = os.read(fd, 16384)
            if fd == cntl:
                print("[CNTL] %d bytes: %s" % (len(b), b[:48].hex()))
            else:
                for f in unhdlc(b):
                    print("[Q6] " + decode(f))

RANGES = [(0, 120), (500, 530), (1000, 1050), (2000, 2050), (3000, 3050), (4000, 4050),
          (4500, 4600), (5000, 5050), (6000, 6050), (7000, 7050), (8000, 8050)]
for first, last in RANGES:
    n = last - first + 1
    pkt = struct.pack("<IIBBBHHI", 11, 11 + 4 * n, 1, 3, 0, first, last, n) + b"\xff\xff\xff\xff" * n
    os.write(cntl, pkt)
print("F3 masks sent for SSID ranges %s" % RANGES)
pump(1.0)

secs = float(sys.argv[1]) if len(sys.argv) > 1 else 5
proc = subprocess.Popen(sys.argv[2:]) if len(sys.argv) > 2 else None
pump(secs)
if proc:
    proc.wait()
