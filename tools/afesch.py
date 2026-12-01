#!/usr/bin/python3
# Lumia 925 debug: AFE SLIMBUS_0_RX with the shared-channel config, as the MSM8960 downstream
# Linux stack does (msm-dai-q6 + q6afe, include/sound/apr_audio.h):
#   AFE_PORT_AUDIO_SLIM_SCH_CONFIG 0x100e4: { apr_hdr; u16 port_id; union afe_port_config }
#     slim_sch = { u16 slimbus_dev_id, bit_width, data_format, num_channels, reserved;
#                  u8 slave_ch_mapping[8] }   (union padded to 46 bytes)
# The codec side (apps) defines/activates the SLIMbus channels; the Q6 only connects its port.
# Header: 0x250, src svc 3 -> AFE svc 4 (Windows qcq6ad8960.sys style).
#   afesch.py CH[,CH..] [devid]   then: afeslim.py start
import os, select, struct, sys

fd = os.open("/dev/rpmsg0", os.O_RDWR)
poll = select.poll(); poll.register(fd, select.POLLIN)
chans = [int(x, 0) for x in sys.argv[1].split(",")]
devid = int(sys.argv[2], 0) if len(sys.argv) > 2 else 0
sch = struct.pack("<5H", devid, 16, 0, len(chans), 0) + bytes(chans + [0] * (8 - len(chans)))
body = struct.pack("<H", 0x4000) + sch + bytes(46 - len(sch))
os.write(fd, struct.pack("<HHBBHBBHII", 0x250, 20 + len(body), 3, 5, 0, 4, 4, 0, 0x3101, 0x000100e4) + body)
print("-> SLIM_SCH_CONFIG dev %d ch %s" % (devid, chans))
while poll.poll(3000):
    r = os.read(fd, 4096); b = r[20:]
    if struct.unpack_from("<I", r, 16)[0] == 0x000110e8 and len(b) >= 12:
        _, o, s = struct.unpack_from("<III", b)
        print("   <- BASIC_RSP for 0x%08x: status %d" % (o, s))
    else:
        print("   <- %s" % r[:40].hex())
