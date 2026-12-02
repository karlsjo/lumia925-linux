#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
# Put the Lumia 925 Windows (QCpep8960.sys) SAW2 values into the msm8960 SPM entry of the slim tree
# and refresh cpuidle/0001-msm8960-spm-cpuidle.patch from it.
set -e
cd /root/slim-src
f=drivers/soc/qcom/spm.c
python3 - "$f" <<'PY'
import sys, re
p = sys.argv[1]; s = open(p).read()
old_start = s.index("/* SPM register data for MSM8960 (Lumia 925)")
old_end = s.index("};", s.index("static const struct spm_reg_data spm_reg_8960_cpu")) + 2
new = '''/* SPM register data for MSM8960 (Lumia 925). Values are the ones the phone's own Windows driver
 * (QCpep8960.sys, SAW config table for cpu0/cpu1) programs: CFG 0x1F, PMIC_DLY 0x02000204,
 * PMIC_DATA0 0x006000A4 (Krait voltage restored on wake-up, ~1.20 V), PMIC_DATA1 0x00000024.
 * Sequences: WFI + the power-collapse-without-RPM sequence, byte-identical to Windows and to
 * downstream board-8960.c. No set_vdd / VCTL writes: the CPU voltage stays as the firmware set it. */
static const struct spm_reg_data spm_reg_8960_cpu = {
	.reg_offset = spm_reg_offset_v1_1,
	.spm_cfg = 0x1F,
	.pmic_dly = 0x02000204,
	.pmic_data[0] = 0x006000A4,
	.pmic_data[1] = 0x00000024,
	.seq = { 0x03, 0x0F, 0x00, 0x24, 0x54, 0x10, 0x09, 0x03, 0x01,
		0x10, 0x54, 0x30, 0x0C, 0x24, 0x30, 0x0F },
	.start_index[PM_SLEEP_MODE_STBY] = 0,
	.start_index[PM_SLEEP_MODE_SPC] = 2,
};'''
s = s[:old_start] + new + s[old_end:]
open(p, "w").write(s)
PY
grep -n -A6 "static const struct spm_reg_data spm_reg_8960_cpu" $f
{ diff -u drivers/soc/qcom/spm.c.orig drivers/soc/qcom/spm.c; diff -u drivers/cpuidle/cpuidle-qcom-spm.c.orig drivers/cpuidle/cpuidle-qcom-spm.c; } \
    | sed 's#^--- drivers/#--- a/drivers/#; s#^+++ drivers/#+++ b/drivers/#' > $REPO/cpuidle/0001-msm8960-spm-cpuidle.patch || true
wc -l $REPO/cpuidle/0001-msm8960-spm-cpuidle.patch
