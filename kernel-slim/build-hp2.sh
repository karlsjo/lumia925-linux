#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
set -e
cd /root/slim-src
grep -n "qcom,msm-qgic2\|arm,cortex-a15-gic\|interrupt-controller@2000000" /root/cur.dts | head -3
python3 $REPO/kernel-slim/hotplug-fix1.py
make O=/root/build-slim ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- -j12 zImage > /root/build-slim/build-hp2.log 2>&1 || { grep -nE "error|Error" /root/build-slim/build-hp2.log | head -20; exit 1; }
grep -E "platsmp.*warning" /root/build-slim/build-hp2.log || true
cp /root/build-slim/arch/arm/boot/zImage $REPO/kernel-slim/zImage-lumia925
f=arch/arm/mach-qcom/platsmp.c
diff -u $f.pre-hotplug $f | sed 's#^--- arch#--- a/arch#; s#^+++ arch#+++ b/arch#; s#\.pre-hotplug##' > $REPO/cpuidle/0002-lumia-park-cpu-hotplug.patch || true
sha256sum /root/build-slim/arch/arm/boot/zImage
