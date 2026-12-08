#!/usr/bin/python3
# Send one IPC router v1 HELLO to the modem over the raw IPCROUTER chardev and dump replies.
# header (8 x u32): version 1, type, src_node, src_port, confirm_rx, size, dst_node, dst_port
import os, sys, time, struct, binascii
dev = sys.argv[1] if len(sys.argv) > 1 else "/dev/rpmsg0"
def k(s):
    print(s); f = open("/dev/kmsg", "w"); f.write("ipcr-hello: " + s + "\n"); f.close()
TYPES = {1:"DATA",2:"HELLO",3:"BYE",4:"NEW_SERVER",5:"DEL_SERVER",6:"DEL_CLIENT",7:"RESUME_TX",8:"EXIT",9:"PING",10:"NEW_LOOKUP",11:"DEL_LOOKUP"}
fd = os.open(dev, os.O_RDWR | os.O_NONBLOCK)
CTRL = 0xfffffffe
pkt = struct.pack("<8I", 1, 2, 1, CTRL, 0, 20, 0xffffffff, CTRL) + struct.pack("<5I", 2, 0, 0, 0, 0)
k("tx HELLO " + binascii.hexlify(pkt).decode())
time.sleep(0.5)
os.write(fd, pkt)
t = time.time()
while time.time() - t < 15:
    try:
        d = os.read(fd, 4096)
    except BlockingIOError:
        time.sleep(0.05); continue
    if len(d) >= 32:
        h = struct.unpack_from("<8I", d)
        k("rx %d B ver %d %s src %d:%#x size %d dst %#x:%#x payload %s" % (len(d), h[0], TYPES.get(h[1], h[1]), h[2], h[3], h[5], h[6], h[7], binascii.hexlify(d[32:32+48]).decode()))
    else:
        k("rx %d B %s" % (len(d), binascii.hexlify(d).decode()))
k("done")
