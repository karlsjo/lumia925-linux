#!/usr/bin/python3
# Lumia 925 debug: configure + start the Q6 AFE SLIMBUS_0_RX port exactly like Windows
# qcq6ad8960.sys does (fn 0x8894 / payload builder 0x864c, interface type 0x11298):
#   AFE_PORT_AUDIO_IF_CONFIG 0x100d3, packet 0x34 bytes = apr_hdr(20) +
#     { u16 port_id; u16 slimbus_dev_id; u16 slave_dev_pgd_la; u16 slave_dev_intfdev_la;
#       u16 bit_width; u16 data_format; u16 num_channels; u16 slave_port_mapping[8]; u16 reserved }
#   AFE_PORT_CMD_START 0x100ca { u16 port_id; u16 gain (Q13); u32 sample_rate }
#   AFE_PORT_CMD_STOP  0x100cb { u16 port_id; u16 reserved }
# Header: 0x250, src svc 3 (apps) -> dst svc 4 (AFE, ADSP).  Replies have a leading counter word.
#   afeslim.py config PGD_LA INTF_LA PORT[,PORT..] | start | stop
import os, select, struct, sys

fd = os.open("/dev/rpmsg0", os.O_RDWR)
poll = select.poll(); poll.register(fd, select.POLLIN)
tok = 0x2000 + (os.getpid() & 0xfff)

def send(what, op, body):
    global tok
    tok += 1
    os.write(fd, struct.pack("<HHBBHBBHII", 0x250, 20 + len(body), 3, 5, 0, 4, 4, 0, tok, op) + body)
    print("-> %s (op 0x%08x, %d bytes)" % (what, op, 20 + len(body)))
    got = False
    while poll.poll(3000):
        r = os.read(fd, 4096); h = struct.unpack_from("<HHBBHBBHII", r); b = r[20:]
        if h[9] == 0x000110e8 and len(b) >= 12:
            _, o, s = struct.unpack_from("<III", b)
            print("   <- BASIC_RSP for 0x%08x: status %d%s" % (o, s, " (OK)" if s == 0 else " (ERROR)"))
        else:
            print("   <- op 0x%08x tok 0x%x payload %s" % (h[9], h[8], b[:32].hex()))
        got = True
    if not got:
        print("   (no reply)")

cmd = sys.argv[1]
PORT = 0x4000
if cmd == "config":
    pgd, intf = int(sys.argv[2], 0), int(sys.argv[3], 0)
    ports = [int(x, 0) for x in sys.argv[4].split(",")]
    mapping = ports + [0] * (8 - len(ports))
    body = struct.pack("<7H8HH", PORT, 0, pgd, intf, 16, 0, len(ports), *mapping, 0)
    send("AUDIO_IF_CONFIG slimbus pgd_la %d intf_la %d ports %s" % (pgd, intf, ports), 0x000100d3, body)
elif cmd == "start":
    send("PORT_CMD_START 48 kHz", 0x000100ca, struct.pack("<HHI", PORT, 0x2000, 48000))
elif cmd == "stop":
    send("PORT_CMD_STOP", 0x000100cb, struct.pack("<HH", PORT, 0))
