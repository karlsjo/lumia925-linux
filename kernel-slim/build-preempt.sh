#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
# Responsiveness kernel: the slim kernel (/root/build-slim, 7.3.0-lumia925) with HZ 300 + full PREEMPT,
# built in its own object dir /root/build-prt as 7.3.0-lumia925p so the old zImage + modules stay a rollback.
# (ARM32 has no PREEMPT_DYNAMIC/PREEMPT_LAZY; LRU_GEN needs 64BIT or !SPARSEMEM.)
# Run in WSL: bash build-preempt.sh   -> zImage-lumia925p + modules tarball (via build-modules.sh O=...)
set -e
K=/root/slim-src
O=/root/build-prt
WIN=$REPO
[ -d $O ] || cp -a /root/build-slim $O
C="$K/scripts/config --file $O/.config"
$C --set-str LOCALVERSION "-lumia925p"
$C --disable HZ_100 --enable HZ_300 --set-val HZ 300
$C --disable PREEMPT_NONE --disable PREEMPT_VOLUNTARY --enable PREEMPT
cd $K
make O=$O ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- olddefconfig > /dev/null
grep -E '^CONFIG_(HZ|PREEMPT|PREEMPTION|PREEMPT_COUNT|PREEMPT_RCU|LOCALVERSION)=' $O/.config
make O=$O ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- -j12 zImage modules > $O/build-prt.log 2>&1 ||
    { grep -nE "error|Error" $O/build-prt.log | head -20; exit 1; }
cat $O/include/config/kernel.release
cp $O/arch/arm/boot/zImage $WIN/kernel-slim/zImage-lumia925p
cp $O/.config $WIN/kernel-slim/config-7.3.0-lumia925p
sha256sum $O/arch/arm/boot/zImage
