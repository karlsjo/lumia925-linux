#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
set -e
W=/root/slimmod/clkoff; mkdir -p $W
cp $REPO/power/bms/lumia-clkoff.c $W/
echo 'obj-m += lumia-clkoff.o' > $W/Kbuild
make -C /root/build-slim ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- M=$W modules 2>&1 | grep -E "error|warning" || true
arm-linux-gnueabihf-strip --strip-debug $W/lumia-clkoff.ko
cp $W/lumia-clkoff.ko $REPO/power/bms/
modinfo -F vermagic $W/lumia-clkoff.ko
