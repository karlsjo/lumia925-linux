cd /root/slim-src
sed -n 28,58p drivers/cpuidle/cpuidle-qcom-spm.c
sed -n 290,330p drivers/soc/qcom/spm.c
grep -n "static int spm_register_regulator" -A12 drivers/soc/qcom/spm.c | head -16
cat include/soc/qcom/spm.h | sed -n 1,80p | grep -nE "enum pm_sleep_mode|PM_SLEEP_MODE|void spm_set_low_power_mode|struct spm_driver_data" 
