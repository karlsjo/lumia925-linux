#!/bin/bash
# Downstream CAF msm-3.0 sources for the MSM8960 sleep path (reference only) -> /root/ref/sleep/
set -e
D=/root/ref/sleep; mkdir -p $D; cd $D
B=https://raw.githubusercontent.com/gp-b2g/gp-peak-kernel/master/arch/arm/mach-msm
for f in pm-8x60.c pm.h spm_devices.c spm.c spm.h mpm.c mpm.h rpm_resources.c rpm_resources.h rpm-8960.c rpm.c \
         idle-v7.S idle.h scm-boot.c scm-boot.h hotplug.c platsmp.c lpm_levels.c rpm-regulator-8960.c \
         include/mach/rpm.h include/mach/rpm-8960.h include/mach/mpm.h include/mach/msm_iomap-8960.h \
         msm_watchdog.c timer.c; do
    o=$(basename $f)
    curl -fsSL -A "Mozilla/5.0" -o "$o" "$B/$f" && echo "ok   $f ($(wc -l < "$o") lines)" || echo "miss $f"
done
