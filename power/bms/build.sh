#!/bin/sh
REPO=${REPO:-$(cd "$(dirname "$0")/../.." && pwd)}   # repo root, from this script's location
set -e
K=/root/build/linux-7.3
SRC=$REPO/power/bms
W=/root/lumia-bms
mkdir -p $W
cp $SRC/lumia-bms.c $SRC/lumia-rpmvote.c $SRC/lumia-panel.c $W/
printf "obj-m += lumia-bms.o lumia-rpmvote.o lumia-panel.o
" > $W/Kbuild
make -C $K ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- M=$W modules
cp $W/*.ko $SRC/
modinfo -F vermagic $SRC/lumia-bms.ko
