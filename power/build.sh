#!/bin/sh
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
# Build lumia-pshold.ko (out of tree) and the in-tree pmic8xxx-pwrkey.ko in WSL; stage in power/out/.
set -e
K=/root/build/linux-7.3
SRC=$REPO/power
W=/root/lumia-power
OUT=$SRC/out
MK="make -C $K ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf-"

mkdir -p $W $OUT
cp $SRC/lumia-pshold.c $W/
printf 'obj-m += lumia-pshold.o\n' > $W/Kbuild
$MK M=$W modules
$MK drivers/input/misc/pmic8xxx-pwrkey.ko
cp $W/lumia-pshold.ko $K/drivers/input/misc/pmic8xxx-pwrkey.ko $OUT/
for f in $OUT/*.ko; do echo "$(basename $f): $(modinfo -F vermagic $f) depends=$(modinfo -F depends $f)"; done
