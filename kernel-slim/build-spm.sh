#!/bin/bash
# Enable SPM cpuidle in the existing slim build and rebuild zImage + modules
set -e
cd /root/slim-src
/root/slim-src/scripts/config --file /root/build-slim/.config --enable CPU_IDLE --enable QCOM_SPM --enable ARM_QCOM_SPM_CPUIDLE
make O=/root/build-slim ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- olddefconfig >/dev/null
grep -E "CONFIG_(CPU_IDLE|QCOM_SPM|ARM_QCOM_SPM_CPUIDLE|ARM_CPU_SUSPEND|DT_IDLE_STATES|CPU_IDLE_MULTIPLE_DRIVERS|QCOM_SCM)=" /root/build-slim/.config
make O=/root/build-slim ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- -j12 zImage modules > /root/build-slim/build-spm.log 2>&1 || { grep -nE "error|Error" /root/build-slim/build-spm.log | head; exit 1; }
grep -E "warning:.*(spm|cpuidle)" /root/build-slim/build-spm.log || true
ls -la /root/build-slim/arch/arm/boot/zImage
grep -c "spm_reg_8960_cpu\|qcom_cpu_spc" /root/build-slim/System.map
