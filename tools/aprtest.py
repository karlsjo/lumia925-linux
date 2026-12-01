#!/usr/bin/python3
# Lumia 925 debug: talk APR to the LPASS Q6 over /dev/rpmsgN (rpmsg_char bound to apr_audio_svc).
# APR header (20 bytes): u16 hdr_field, u16 pkt_size, u8 src_svc, u8 src_domain, u16 src_port,
#                        u8 dest_svc, u8 dest_domain, u16 dest_port, u32 token, u32 opcode
# hdr_field = msg_type << 8 | hdr_len_in_words << 4 | version (0)
# Domains: ADSP 4, APPS 5. Services (MSM8960 qdsp6 v1): ADSP_CORE 3, AFE 4, ASM 7, ADM 8.
#   aprtest.py /dev/rpmsg0 [opcode_hex [svc]]   default: ADSP_GET_VERSION 0x00011152 to core
import os, select, struct, sys

dev = sys.argv[1] if len(sys.argv) > 1 else "/dev/rpmsg0"
opcode = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0x00011152
svc = int(sys.argv[3]) if len(sys.argv) > 3 else 3
APR_MSG_TYPE_SEQ_CMD = 2   # 0x0250 like Windows qcq6ad8960.sys (1 = CMD_RSP, ignored by most services)
hdr_field = (APR_MSG_TYPE_SEQ_CMD << 8) | (5 << 4) | 0
pkt = struct.pack("<HHBBHBBHII", hdr_field, 20, svc, 5, 0, svc, 4, 0, 0x1234, opcode)

fd = os.open(dev, os.O_RDWR)
os.write(fd, pkt)
print(f"sent opcode 0x{opcode:08x} to svc {svc}: {pkt.hex()}")
p = select.poll(); p.register(fd, select.POLLIN)
while p.poll(3000):
    r = os.read(fd, 4096)
    h = struct.unpack_from("<HHBBHBBHII", r)
    print(f"reply {len(r)} bytes: hdr 0x{h[0]:04x} size {h[1]} src {h[2]}/{h[3]} dst {h[5]}/{h[6]} "
          f"token 0x{h[8]:x} opcode 0x{h[9]:08x}")
    body = r[20:]
    print("  payload:", body[:64].hex())
    if opcode == 0x00011152 and len(body) >= 8:
        print("  as words:", [hex(x) for x in struct.unpack_from("<%dI" % (min(len(body), 64) // 4), body)])
else:
    print("no (more) reply within 3 s")
