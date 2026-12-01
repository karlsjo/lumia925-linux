#!/bin/sh
# Builds input/I2C modules for the running 7.3.0-lumia kernel natively on the phone.
# Same kernel.org source + lumia822 patches + config, only modules that are =m are built.
set -e
export KBUILD_MODPOST_WARN=1
cd /root/kbuild
echo "== deps $(date)"
apk add -q build-base bc bison flex openssl-dev elfutils-dev perl linux-headers xz
[ -f linux-7.3.tar.xz ] || wget -q https://cdn.kernel.org/pub/linux/kernel/v7.x/linux-7.3.tar.xz
if [ ! -d linux-7.3 ]; then
  echo "== extract $(date)"
  tar -xf linux-7.3.tar.xz
  for p in patches/*.patch; do echo "applying $p"; patch -d linux-7.3 -p1 -s < "$p"; done
fi
cd linux-7.3
cp ../lumia822.config .config
# touch + input as modules; RMI4 as fallback in case the 925 is Synaptics after all
./scripts/config -m TOUCHSCREEN_ATMEL_MXT -m INPUT_EVDEV -m I2C_CHARDEV \
  -m RMI4_CORE -m RMI4_I2C -e RMI4_F11 -e RMI4_F12 -e RMI4_2D_SENSOR
make olddefconfig >/dev/null
grep -E "CONFIG_(TOUCHSCREEN_ATMEL_MXT|INPUT_EVDEV|I2C_CHARDEV|RMI4_CORE|RMI4_I2C)=" .config
echo "== modules_prepare $(date)"
make -s modules_prepare
echo "== build $(date)"
make -s M=drivers/input/touchscreen atmel_mxt_ts.ko 2>&1 || make -s drivers/input/touchscreen/atmel_mxt_ts.ko
make -s drivers/input/evdev.ko drivers/i2c/i2c-dev.ko
make -s M=drivers/input/rmi4 modules || echo "rmi4 failed (non-fatal)"
mkdir -p /root/kbuild/out
find drivers/input drivers/i2c -name "*.ko" -exec cp {} /root/kbuild/out/ \;
ls -l /root/kbuild/out
for m in /root/kbuild/out/*.ko; do modinfo -F vermagic "$m"; done | sort -u
echo "== DONE $(date)"
