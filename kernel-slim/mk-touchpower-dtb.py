#!/usr/bin/python3
# Keep the touch controller powered through suspend: regulator-always-on on its supplies L9 (vdd) and
# LVS4 (vio). rmi_i2c_suspend() switches them off; after the cold power-up the Synaptics chip stays in
# its bootloader (F01 status 0x44, config CRC error) and touch is dead until a reboot.
#   mk-touchpower-dtb.py in.dts out.dts
import re, sys
src, dst = sys.argv[1], sys.argv[2]
s = open(src).read()
for node in ("l9", "lvs4"):
    m = re.search(r"\n(\t+)%s \{\n" % node, s)
    assert m, node
    ind = m.group(1) + "\t"
    end = s.index("\n" + m.group(1) + "};", m.end())
    body = s[m.end():end]
    if "regulator-always-on" not in body:
        s = s[:m.end()] + ind + "regulator-always-on;\n" + s[m.end():]
open(dst, "w").write(s)
print("ok")
