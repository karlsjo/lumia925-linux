#!/usr/bin/python3
# Lumia 925 modem (MSS) bring-up, step 1: supplies + SMD/SMSM for the modem, from ACPI:
#  \_SB.AMSS PEP P-state 0: S7 1.15 V, S8 2.2 V (300 mA), L27 1.05 V and L28 1.05 V (= core_vdd of the
#     modem SW / FW Q6, downstream pil_qdsp6v4.2 / .1), CXO on
#  \_SB.SMD0: modem edge = GIC 69 (SPI 37), IPC APCS 0x02011008 bit 3, SMD edge 0
#  \_SB.SMSM: modem = GIC 70 (SPI 38), IPC bit 4 (qcom,ipc-1 already present)
#   mk-modem-dtb.py in.dts out.dts
import re, sys
src, dst = sys.argv[1], sys.argv[2]
s = open(src).read()

REGS = {
    "s8": (2200000, "qcom,switch-mode-frequency = <1600000>;\n"),
    "l27": (1050000, ""),
    "l28": (1050000, ""),
}
m = re.search(r"\n(\t+)regulators \{\n(\t+)compatible = \"qcom,rpm-pm8921-regulators\";\n", s)
assert m, "rpm regulators"
ind = m.group(2)
add = ""
for name, (uv, extra) in REGS.items():
    assert not re.search(r"\n\t+%s \{\n" % name, s[m.end():m.end() + 20000]), name + " exists"
    add += (f"\n{ind}{name} {{\n"
            f"{ind}\tregulator-min-microvolt = <{uv}>;\n"
            f"{ind}\tregulator-max-microvolt = <{uv}>;\n"
            + (f"{ind}\t{extra}" if extra else "") +
            f"{ind}\tregulator-always-on;\n"
            f"{ind}\tbias-pull-down;\n"
            f"{ind}}};\n")
s = s[:m.end()] + add + s[m.end():]

# SMSM: modem entry (host 1)
m = re.search(r"\n(\t+)smsm \{\n", s)
assert m, "smsm"
i = m.group(1) + "\t"
end = s.index("\n" + m.group(1) + "};", m.end())
assert "modem@1" not in s[m.end():end]
modem_smsm = (f"\n{i}modem@1 {{\n{i}\treg = <0x01>;\n{i}\tinterrupts = <0x00 0x26 0x01>;\n"
              f"{i}\tinterrupt-controller;\n{i}\t#interrupt-cells = <0x02>;\n{i}}};\n")
s = s[:end] + modem_smsm + s[end:]

# SMD: modem edge
m = re.search(r"\n(\t+)smd \{\n(\t+)compatible = \"qcom,smd\";\n", s)
assert m, "smd"
i = m.group(2)
modem_edge = (f"\n{i}modem-edge {{\n{i}\tinterrupts = <0x00 0x25 0x01>;\n{i}\tqcom,ipc = <0x07 0x08 0x03>;\n"
              f"{i}\tqcom,smd-edge = <0x00>;\n{i}\tlabel = \"modem\";\n{i}}};\n")
s = s[:m.end()] + modem_edge + s[m.end():]

# Remote file system shared memory for rmtfs (ACPI \_SB.RFS0: 0x8FB00000, 3 MB; modem = client 1)
m = re.search(r"\n(\t+)reserved-memory \{\n", s)
assert m, "reserved-memory"
i = m.group(1) + "\t"
end = s.index("\n" + m.group(1) + "};", m.end())
assert "rmtfs@" not in s[m.end():end]
rmtfs = (f"\n{i}rmtfs@8fb00000 {{\n{i}\tcompatible = \"qcom,rmtfs-mem\";\n{i}\treg = <0x8fb00000 0x300000>;\n"
         f"{i}\tno-map;\n{i}\tqcom,client-id = <0x01>;\n{i}}};\n")
s = s[:end] + rmtfs + s[end:]

open(dst, "w").write(s)
print("ok")
