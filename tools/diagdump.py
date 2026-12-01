#!/usr/bin/python3
# Lumia 925 debug: dump traffic from the LPASS Q6 DIAG / DIAG_CNTL SMD channels (rpmsg_char)
# for N seconds, optionally running a command meanwhile.  diagdump.py SECONDS [cmd ...]
import os, select, subprocess, sys, time

devs = {}
for name in ("DIAG", "DIAG_CNTL"):
    d = "/sys/bus/rpmsg/devices/smd:lpass-edge.%s.-1.-1" % name
    if not os.path.exists(d + "/rpmsg"):
        if not os.path.exists(d + "/driver"):
            open(d + "/driver_override", "w").write("rpmsg_chrdev")
            open("/sys/bus/rpmsg/drivers/rpmsg_chrdev/bind", "w").write(os.path.basename(d))
    node = [n for n in os.listdir(d + "/rpmsg")][0]
    devs[name] = os.open("/dev/" + node, os.O_RDWR)
    print("%s -> /dev/%s" % (name, node))

secs = float(sys.argv[1]) if len(sys.argv) > 1 else 5
p = select.poll()
for fd in devs.values():
    p.register(fd, select.POLLIN)
names = {fd: n for n, fd in devs.items()}
proc = subprocess.Popen(sys.argv[2:]) if len(sys.argv) > 2 else None
end = time.time() + secs
while time.time() < end:
    for fd, _ in p.poll(200):
        b = os.read(fd, 8192)
        txt = "".join(chr(c) if 32 <= c < 127 else "." for c in b)
        print("[%s] %d bytes: %s" % (names[fd], len(b), b[:96].hex()))
        print("        %s" % txt[:160])
if proc:
    proc.wait()
