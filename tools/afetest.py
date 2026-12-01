#!/usr/bin/python3
# Lumia 925 debug: configure and start the Q6 AFE SLIMbus RX port (to the WCD9310) over APR.
# Definitions from the MSM8960 kernel's include/sound/apr_audio.h (qdsp6 v1 API):
#   AFE_PORT_AUDIO_SLIM_SCH_CONFIG 0x000100e4: { apr_hdr; u16 port_id; union afe_port_config }
#     slim_sch = { u16 slimbus_dev_id, bit_width, data_format, num_channels, reserved;
#                  u8 slave_ch_mapping[8] }; union size = 46 (largest: afe_port_slimbus_cfg)
#   AFE_PORT_CMD_START 0x000100ca: { apr_hdr; u16 port_id; u16 gain (Q13); u32 sample_rate }
#   AFE_PORT_CMD_STOP  0x000100cb: { apr_hdr; u16 port_id; u16 reserved }
#   SLIMBUS_0_RX 0x4000, AFE_SLIMBUS_DEVICE_1 0; Tabla RX slave channels start at 144.
#   APR_BASIC_RSP_RESULT 0x000110e8: payload { u32 opcode; u32 status }
#   afetest.py [/dev/rpmsg0] [start|stop] [channels]
import os, select, struct, sys

dev = sys.argv[1] if len(sys.argv) > 1 else "/dev/rpmsg0"
action = sys.argv[2] if len(sys.argv) > 2 else "start"
nch = int(sys.argv[3]) if len(sys.argv) > 3 else 2
AFE = 4
PORT = 0x4000
token = 0x100

def hdr(size, opcode):
    global token
    token += 1
    return struct.pack("<HHBBHBBHII", (2 << 8) | (5 << 4), size, AFE, 5, 0, AFE, 4, 0, token, opcode)

def send(body_after_hdr, opcode, what):
    pkt = hdr(20 + len(body_after_hdr), opcode) + body_after_hdr
    os.write(fd, pkt)
    print(f"-> {what} (0x{opcode:08x}, {len(pkt)} bytes)")
    p = select.poll(); p.register(fd, select.POLLIN)
    got = False
    while p.poll(2000):
        r = os.read(fd, 4096)
        h = struct.unpack_from("<HHBBHBBHII", r)
        body = r[20:]
        extra = ""
        if h[9] == 0x000110e8 and len(body) >= 8:
            op, st = struct.unpack_from("<II", body)
            extra = f" BASIC_RSP for 0x{op:08x} status {st}" + (" (OK)" if st == 0 else " (ERROR)")
        print(f"<- opcode 0x{h[9]:08x} token 0x{h[8]:x} src {h[2]}/{h[3]}{extra} payload {body[:32].hex()}")
        got = True
    if not got:
        print("<- no reply in 2 s")

fd = os.open(dev, os.O_RDWR)
if action == "start":
    chmap = bytes([144 + i for i in range(nch)]) + bytes(8 - nch)
    slim_sch = struct.pack("<5H", 0, 16, 0, nch, 0) + chmap      # 18 bytes
    union = slim_sch + bytes(46 - len(slim_sch))
    send(struct.pack("<H", PORT) + union, 0x000100e4, f"SLIM_SCH_CONFIG port 0x{PORT:x} {nch} ch {list(chmap[:nch])}")
    send(struct.pack("<HHI", PORT, 0x2000, 48000), 0x000100ca, "PORT_CMD_START 48 kHz")
else:
    send(struct.pack("<HH", PORT, 0), 0x000100cb, "PORT_CMD_STOP")
