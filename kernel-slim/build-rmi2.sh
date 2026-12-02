#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
set -e
cd /root/slim-src
python3 $REPO/kernel-slim/rmi-resume-fix2.py
make O=/root/build-slim ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- -j12 zImage > /root/build-slim/build-rmi2.log 2>&1 || { grep -nE "error|Error" /root/build-slim/build-rmi2.log | head -20; exit 1; }
grep -E "rmi_i2c.*warning" /root/build-slim/build-rmi2.log || true
cp /root/build-slim/arch/arm/boot/zImage $REPO/kernel-slim/zImage-lumia925
f=drivers/input/rmi4/rmi_i2c.c
diff -u $f.pre-lumia $f | sed 's#^--- drivers#--- a/drivers#; s#^+++ drivers#+++ b/drivers#; s#\.pre-lumia##' > $REPO/touch/0002-rmi-i2c-restart-after-powerup.patch || true
sed -n '/restart v2/,/^}/p' $f | head -5
sha256sum /root/build-slim/arch/arm/boot/zImage
