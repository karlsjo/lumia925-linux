#!/usr/bin/python3
# Lumia 925 GPS test: QMI LOC (service 16) over QRTR, no libqmi. Prints position reports and NMEA.
#   loctest.py [seconds]
import socket, struct, subprocess, sys, time, select
AF_QIPCRTR = 42
secs = int(sys.argv[1]) if len(sys.argv) > 1 else 120
port = None
for l in subprocess.run(["qrtr-lookup"], capture_output=True, text=True).stdout.splitlines()[1:]:
    f = l.split()
    if f and f[0] == "16": node, port = int(f[3]), int(f[4])
if port is None: sys.exit("LOC service not found")
s = socket.socket(AF_QIPCRTR, socket.SOCK_DGRAM)
txn = 1
def tlv(t, fmt, *v): b = struct.pack("<" + fmt, *v); return struct.pack("<BH", t, len(b)) + b
def req(msg, payload):
    global txn
    s.sendto(struct.pack("<BHHH", 0, txn, msg, len(payload)) + payload, (node, port)); txn += 1
def tlvs(b):
    o = {}
    while len(b) >= 3:
        t, l = struct.unpack_from("<BH", b); o[t] = b[3:3 + l]; b = b[3 + l:]
    return o
req(0x21, tlv(1, "Q", 0x1 | 0x2 | 0x4))                        # position, sv info, nmea
req(0x22, tlv(1, "B", 1) + tlv(0x10, "I", 1) + tlv(0x13, "I", 1000) + tlv(0x12, "I", 1))
end = time.time() + secs; sats = ""
STAT = {0: "fix", 1: "in progress", 2: "general failure", 3: "timeout", 4: "user end", 5: "bad param", 6: "phone offline", 7: "engine locked"}
while time.time() < end:
    r, _, _ = select.select([s], [], [], 1)
    if not r: continue
    d, a = s.recvfrom(8192)
    typ, t, msg, ln = struct.unpack_from("<BHHH", d); p = tlvs(d[7:7 + ln])
    if typ == 2:
        res = struct.unpack_from("<HH", p.get(2, b"\0" * 4)); print("response %#x: %s" % (msg, "ok" if res[0] == 0 else "error %d" % res[1]))
    elif msg == 0x26:
        n = p.get(1, b"").split(b"\0")[0].decode(errors="replace").strip()
        if "GSV" in n or "GGA" in n: print(time.strftime("%H:%M:%S"), n)
    elif msg == 0x24:
        st = struct.unpack("<I", p[1])[0]
        if 0x10 in p:
            lat = struct.unpack("<d", p[0x10])[0]; lon = struct.unpack("<d", p[0x11])[0]
            acc = struct.unpack("<f", p[0x12])[0] if 0x12 in p else -1
            utc = struct.unpack("<Q", p[0x25])[0] / 1000 if 0x25 in p else 0
            print(time.strftime("%H:%M:%S"), "POS %s lat %.6f lon %.6f acc %.0f m utc %s" % (STAT.get(st, st), lat, lon, acc,
                  time.strftime("%Y-%m-%d %H:%M:%S", time.gmtime(utc)) if utc else "-"))
        else:
            print(time.strftime("%H:%M:%S"), "POS", STAT.get(st, st))
req(0x23, tlv(1, "B", 1))
