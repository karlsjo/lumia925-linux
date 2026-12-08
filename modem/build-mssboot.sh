#!/bin/bash
# Build modem/mssboot.ko against the running kernel tree (/root/build-prt = 7.3.0-lumia925p). Run in WSL.
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}
set -e
O=${O:-/root/build-prt}
W=/root/mssmod
rm -rf $W; mkdir -p $W
tr -d '\r' < $REPO/modem/mssboot.c > $W/mssboot.c
echo 'obj-m += mssboot.o' > $W/Kbuild
make -C $O ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- M=$W KBUILD_MODPOST_WARN=1 modules 2>&1 | grep -E "error|warning|WARNING|LD" || true
mkdir -p $REPO/modem/out; cp $W/mssboot.ko $REPO/modem/out/
md5sum $REPO/modem/out/mssboot.ko
