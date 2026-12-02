#!/usr/bin/python3
# Look for SAW2/SPM related constants in the Windows PEP driver: SAW base addresses (as 32-bit
# literals), the downstream MSM8960 SPM sequences, and the downstream PMIC_DATA/PMIC_DLY values.
import os, sys, struct
F = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "win-power", "QCpep8960.sys")
d = open(F, "rb").read()

def find_all(pat):
    i, out = d.find(pat), []
    while i >= 0:
        out.append(i)
        i = d.find(pat, i + 1)
    return out

lits = {
    "SAW cpu0 0x02089000": 0x02089000, "SAW cpu1 0x02099000": 0x02099000,
    "SAW L2 0x02012000": 0x02012000, "APCS GCC 0x02011000": 0x02011000,
    "ACC0 0x02088000": 0x02088000, "ACC1 0x02098000": 0x02098000,
    "QGIC dist 0x02000000": 0x02000000, "MPM 0x00801000": 0x00801000,
    "RPM msg RAM 0x00108000": 0x00108000, "IMEM 0x2a03f000": 0x2A03F000,
    "PMIC_DLY 0x02020204": 0x02020204, "PMIC_DATA0 0x0060009c": 0x0060009C,
    "PMIC_DATA1 0x0000001c": 0x0000001C, "warm boot magic?": 0x2A03F65C,
}
for name, v in lits.items():
    hits = find_all(struct.pack("<I", v))
    print("%-24s %d hit(s) %s" % (name, len(hits), " ".join("0x%x" % h for h in hits[:8])))

seqs = {
    "WFI seq 03 0f": bytes([0x03, 0x0F]),
    "SPC seq (downstream)": bytes([0x00, 0x24, 0x54, 0x10, 0x09, 0x03, 0x01, 0x10, 0x54, 0x30, 0x0C, 0x24, 0x30, 0x0F]),
    "SPC seq head 00 24 54 10": bytes([0x00, 0x24, 0x54, 0x10]),
    "L2 seq head 00 20 03 22": bytes([0x00, 0x20, 0x03, 0x22]),
}
for name, p in seqs.items():
    hits = find_all(p)
    print("%-24s %d hit(s) %s" % (name, len(hits), " ".join("0x%x" % h for h in hits[:8])))
