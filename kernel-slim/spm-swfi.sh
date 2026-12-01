#!/bin/bash
# msm8960: keep the SPM disabled except while a CPU enters power collapse (Windows "SWFI" behaviour),
# so plain WFI and the boot never depend on an SPM sequence.
set -e
cd /root/slim-src
f=drivers/soc/qcom/spm.c
grep -n "^struct spm_reg_data {" -A14 $f | head -16
python3 - "$f" <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
if "stby_spm_off" in s:
    print("already patched"); sys.exit(0)
# 1) field in struct spm_reg_data
i = s.index("struct spm_reg_data {")
j = s.index("};", i)
s = s[:j] + "\tbool stby_spm_off;	/* STBY = SPM disabled (plain WFI), SPM only for power collapse */\n" + s[j:]
# 2) the 8960 entry sets it
s = s.replace("\t.start_index[PM_SLEEP_MODE_SPC] = 2,\n};\n\nstatic inline void spm_register_write",
              "\t.start_index[PM_SLEEP_MODE_SPC] = 2,\n\t.stby_spm_off = true,\n};\n\nstatic inline void spm_register_write", 1)
assert "\t.stby_spm_off = true," in s
# 3) spm_set_low_power_mode honours it
old = "\tstart_index = drv->reg_data->start_index[mode];\n"
new = old + """
	if (mode == PM_SLEEP_MODE_STBY && drv->reg_data->stby_spm_off) {
		ctl_val = spm_register_read(drv, SPM_REG_SPM_CTL) & ~SPM_CTL_EN;
		spm_register_write_sync(drv, SPM_REG_SPM_CTL, ctl_val);
		return;
	}
"""
assert s.count(old) == 1
s = s.replace(old, new)
open(p, "w").write(s)
print("patched")
PY
grep -n "stby_spm_off" $f
