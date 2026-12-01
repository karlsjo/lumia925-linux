#!/bin/bash
cd /root/slim-src
grep -n -A16 "spm_reg_offset_v1_1\[" drivers/soc/qcom/spm.c | head -20
grep -n -B2 -A14 "spm_reg_8960_cpu = " drivers/soc/qcom/spm.c
grep -n "spm_set_low_power_mode\|SPM_CTL_EN\|static int spm_dev_probe" drivers/soc/qcom/spm.c | head
grep -n "qcom_scm_set_warm_boot_addr\|qcom_scm_cpu_power_down\|CPUIDLE_FLAG_OFF\|spc_default_on" drivers/cpuidle/cpuidle-qcom-spm.c
