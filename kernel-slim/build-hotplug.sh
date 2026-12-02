#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
set -e
cd /root/slim-src
grep -n "^#include" arch/arm/mach-qcom/platsmp.c | head -20
python3 $REPO/kernel-slim/hotplug-patch.py
grep -E "CONFIG_HOTPLUG_CPU=" /root/build-slim/.config
make O=/root/build-slim ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- -j12 zImage modules > /root/build-slim/build-hotplug.log 2>&1 || { grep -nE "error|Error" /root/build-slim/build-hotplug.log | head -20; exit 1; }
grep -E "platsmp.*warning" /root/build-slim/build-hotplug.log || true
ls -la /root/build-slim/arch/arm/boot/zImage
diff -u arch/arm/mach-qcom/platsmp.c.pre-hotplug arch/arm/mach-qcom/platsmp.c | sed 's#^--- arch#--- a/arch#; s#^+++ arch#+++ b/arch#; s#\.pre-hotplug##' > $REPO/cpuidle/0002-lumia-park-cpu-hotplug.patch || true
wc -l $REPO/cpuidle/0002-lumia-park-cpu-hotplug.patch
