#!/usr/bin/python3
# Scan binaries for Qualcomm ADIE codec profile action lists:
#   struct adie_codec_action_unit { u32 type; u32 action; }
#   type 1 = ENTRY (action = reg<<16 | mask<<8 | val), 2 = DELAY_WAIT (usec), 3 = STAGE_REACHED (stage id)
# Prints runs of >= MINRUN consecutive plausible units (Tabla registers < 0x400).
#   adiescan.py FILE [MINRUN]
import struct, sys

data = open(sys.argv[1], "rb").read()
MINRUN = int(sys.argv[2]) if len(sys.argv) > 2 else 6

def ok(t, a):
    if t == 1:
        return (a >> 16) < 0x400 and (a >> 8) & 0xff != 0
    if t == 2:
        return a < 1000000
    if t == 3:
        return a < 16
    return False

for align in range(0, 4):
    i = align
    while i + 8 <= len(data):
        j = i; n = 0
        while j + 8 <= len(data):
            t, a = struct.unpack_from("<II", data, j)
            if not ok(t, a):
                break
            j += 8; n += 1
        if n >= MINRUN and sum(1 for k in range(n) if struct.unpack_from("<I", data, i + 8 * k)[0] == 1) >= MINRUN // 2:
            print("== off 0x%x, %d units" % (i, n))
            for k in range(n):
                t, a = struct.unpack_from("<II", data, i + 8 * k)
                if t == 1:
                    print("   w %03x mask %02x val %02x" % (a >> 16, (a >> 8) & 0xff, a & 0xff))
                elif t == 2:
                    print("   delay %d" % a)
                else:
                    print("   stage %d" % a)
            i = j
        else:
            i += 4
