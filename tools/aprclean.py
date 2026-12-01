#!/usr/bin/python3
# Lumia 925 debug: one clean APR session to the LPASS Q6 on a single open /dev/rpmsg0.
# Header as Windows qcq6ad8960.sys builds it: hdr_field 0x250 (SEQ_CMD), src domain 5 (apps),
# dst domain 4 (ADSP), per-destination source service (core<-2, AFE<-3, ADM<-5), global token.
import os, select, struct, sys

fd = os.open(sys.argv[1] if len(sys.argv) > 1 else "/dev/rpmsg0", os.O_RDWR)
poll = select.poll(); poll.register(fd, select.POLLIN)
tok = 0x1000

def send(what, op, body=b"", src=3, dst=3, hf=0x250, port=0):
    global tok
    tok += 1
    pkt = struct.pack("<HHBBHBBHII", hf, 20 + len(body), src, 5, port, dst, 4, port, tok, op) + body
    os.write(fd, pkt)
    print("-> %-34s op 0x%08x hdr 0x%03x src %d dst %d tok 0x%x" % (what, op, hf, src, dst, tok))
    got = False
    while poll.poll(2500):
        r = os.read(fd, 4096)
        h = struct.unpack_from("<HHBBHBBHII", r); b = r[20:]
        st = ""
        if h[9] == 0x000110e8 and len(b) >= 8:
            o, s = struct.unpack_from("<II", b); st = "  BASIC_RSP for 0x%08x status %d%s" % (o, s, " OK" if s == 0 else " ERR")
        print("   <- op 0x%08x tok 0x%x from svc %d to svc %d%s  %s" % (h[9], h[8], h[2], h[5], st, b[:20].hex()))
        got = True
    if not got:
        print("   (no reply)")
    return got

send("core GET_VERSION (known-good 0x150)", 0x00011152, src=3, dst=3, hf=0x150)
send("core GET_VERSION (Windows: 0x250 src2)", 0x00011152, src=2, dst=3)
send("core GET_VERSION (0x250 src3)", 0x00011152, src=3, dst=3)
send("AFE PORT_STOP 0x4000 (Windows hdr)", 0x000100cb, struct.pack("<HH", 0x4000, 0), src=3, dst=4)
send("core GET_VERSION again (alive?)", 0x00011152, src=3, dst=3, hf=0x150)
