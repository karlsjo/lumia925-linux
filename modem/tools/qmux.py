#!/usr/bin/python3
# Minimal QMUX/QMI over a raw SMD control channel (DATA5_CNTL via rpmsg_char) for the Lumia 925 modem.
#   qmux.py /dev/rpmsgN      -> CTL version info, DMS client, DMS get revision / model / msisdn
import os, sys, struct, time, select
dev = sys.argv[1]
fd = os.open(dev, os.O_RDWR)
txn = 1

def tlvs(pairs):
    return b"".join(struct.pack("<BH", t, len(v)) + v for t, v in pairs)

def parse_tlvs(b):
    out = {}
    while len(b) >= 3:
        t, l = struct.unpack_from("<BH", b); out[t] = b[3:3 + l]; b = b[3 + l:]
    return out

def send(svc, cid, msg, payload=b""):
    global txn
    if svc == 0:
        sdu = struct.pack("<BBHH", 0, txn & 0xff, msg, len(payload)) + payload
    else:
        sdu = struct.pack("<BHHH", 0, txn, msg, len(payload)) + payload
    qmux = struct.pack("<BHBBB", 1, 5 + len(sdu), 0, svc, cid) + sdu
    os.write(fd, qmux); txn += 1

def recv(svc, msg, timeout=5):
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], end - time.time())
        if not r: break
        d = os.read(fd, 8192)
        if len(d) < 6 or d[0] != 1: print("junk", d.hex()); continue
        _, ln, fl, s, c = struct.unpack_from("<BHBBB", d)
        b = d[6:]
        if s == 0: ctl, t, m, l = struct.unpack_from("<BBHH", b); p = b[6:6 + l]
        else: ctl, t, m, l = struct.unpack_from("<BHHH", b); p = b[7:7 + l]
        if s == svc and m == msg:
            return parse_tlvs(p)
        print("other msg svc %d msg %#x" % (s, m))
    return None

def result(t):
    if t is None: return "no reply"
    r, e = struct.unpack_from("<HH", t.get(2, b"\0\0\0\0")); return "ok" if r == 0 else "error %d" % e

send(0, 0, 0x0021)                       # CTL get version info
t = recv(0, 0x0021); print("CTL version info:", result(t))
if t and 1 in t:
    n = t[1][0]; v = t[1][1:]
    print("  services:", ", ".join("%d v%d.%d" % struct.unpack_from("<BHH", v, 5 * i) for i in range(n)))
send(0, 0, 0x0022, tlvs([(1, bytes([2]))]))   # CTL get client id, service DMS
t = recv(0, 0x0022); print("DMS client id:", result(t))
if not t or 1 not in t: sys.exit(1)
cid = t[1][1]
for msg, name in ((0x0023, "revision"), (0x0022, "model"), (0x0021, "manufacturer")):
    send(2, cid, msg)
    t = recv(2, msg)
    print("DMS %s: %s %s" % (name, result(t), t.get(1, b"").decode(errors="replace") if t else ""))
send(0, 0, 0x0023, tlvs([(1, bytes([2, cid]))]))   # release client id
recv(0, 0x0023)
