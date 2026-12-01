#!/usr/bin/python3
# Add SAW2/SPM nodes and the SPC idle state to the Lumia 925 DTB (decompiled dts in, dts out).
#   mk-spm-dtb.py in.dts out.dts
# Nodes follow upstream qcom-apq8064.dtsi (saw0/saw1, idle-states/spc), compatible
# "qcom,msm8960-saw2-cpu" matches the msm8960 entry (Windows SAW values) in drivers/soc/qcom/spm.c.
import re, sys
src, dst = sys.argv[1], sys.argv[2]
s = open(src).read()
assert "idle-states" not in s and "msm8960-saw2-cpu" not in s, "already has SPM nodes"
ph = max(int(x, 16) for x in re.findall(r"phandle = <(0x[0-9a-f]+)>", s))
SAW0, SAW1, SPC = ph + 1, ph + 2, ph + 3

# idle state + per-cpu properties
s = s.replace("\t\tl2-cache {", """\t\tidle-states {
\t\t\tspc {
\t\t\t\tcompatible = "qcom,idle-state-spc";
\t\t\t\tentry-latency-us = <400>;
\t\t\t\texit-latency-us = <900>;
\t\t\t\tmin-residency-us = <3000>;
\t\t\t\tphandle = <%#x>;
\t\t\t};
\t\t};

\t\tl2-cache {""" % SPC, 1)
for cpu, saw in (("cpu@0", SAW0), ("cpu@1", SAW1)):
    pat = "\t\t%s {\n" % cpu
    i = s.index(pat); j = s.index("\t\t};", i)
    s = s[:j] + "\t\t\tqcom,saw = <%#x>;\n\t\t\tcpu-idle-states = <%#x>;\n" % (saw, SPC) + s[j:]

# SAW nodes under /soc (first "soc {" at depth 1)
m = re.search(r"\n\tsoc \{\n", s)
assert m, "no /soc node"
i = s.index("\n", m.end() - 1)
k = s.index("\t\t", m.end())          # insert before the first child of /soc (after its properties)
k = s.index("\n\n", m.end()) + 1      # end of the property block of /soc
s = s[:k] + """
\t\tpower-controller@2089000 {
\t\t\tcompatible = "qcom,msm8960-saw2-cpu\\0qcom,saw2";
\t\t\treg = <0x2089000 0x1000>;   /* global address only: spm.c maps resource 0 */
\t\t\tphandle = <%#x>;
\t\t};

\t\tpower-controller@2099000 {
\t\t\tcompatible = "qcom,msm8960-saw2-cpu\\0qcom,saw2";
\t\t\treg = <0x2099000 0x1000>;
\t\t\tphandle = <%#x>;
\t\t};
""" % (SAW0, SAW1) + s[k:]
open(dst, "w").write(s)
print("phandles: saw0 %#x saw1 %#x spc %#x" % (SAW0, SAW1, SPC))
