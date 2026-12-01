#!/bin/bash
# Apply the built-in input/LED change to the existing slim build and rebuild zImage + modules.
set -e
cd /root/slim-src
/root/slim-src/scripts/config --file /root/build-slim/.config --enable INPUT_EVDEV --enable RMI4_CORE --enable RMI4_I2C --enable LEDS_PM8058 --enable INPUT_PMIC8XXX_PWRKEY
make O=/root/build-slim ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- olddefconfig >/dev/null
grep -E "CONFIG_(INPUT_EVDEV|RMI4_CORE|RMI4_I2C|RMI4_F1A|RMI4_F12|LEDS_PM8058|INPUT_PMIC8XXX_PWRKEY)=" /root/build-slim/.config
rm -f /root/build-slim/drivers/input/rmi4/*.o
make O=/root/build-slim ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- -j12 zImage modules > /root/build-slim/build-builtin.log 2>&1 || { grep -nE "error|Error" /root/build-slim/build-builtin.log | head; exit 1; }
ls -la /root/build-slim/arch/arm/boot/zImage
grep -E "rmi|evdev|leds-pm8058|pwrkey" /root/build-slim/modules.builtin
