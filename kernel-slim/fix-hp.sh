#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
set -e
cd /root/slim-src
f=arch/arm/mach-qcom/platsmp.c
grep -q "linux/platform_device.h" $f || sed -i 's|^#include <linux/of_platform.h>$|#include <linux/of_platform.h>\n#include <linux/platform_device.h>|' $f
grep -n "of_platform.h\|platform_device.h" $f
make O=/root/build-slim ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- -j12 zImage modules > /root/build-slim/build-hotplug.log 2>&1 || { grep -nE "error|Error" /root/build-slim/build-hotplug.log | head -20; exit 1; }
grep -E "platsmp.*warning" /root/build-slim/build-hotplug.log || true
ls -la /root/build-slim/arch/arm/boot/zImage
diff -u $f.pre-hotplug $f | sed 's#^--- arch#--- a/arch#; s#^+++ arch#+++ b/arch#; s#\.pre-hotplug##' > $REPO/cpuidle/0002-lumia-park-cpu-hotplug.patch || true
wc -l $REPO/cpuidle/0002-lumia-park-cpu-hotplug.patch
