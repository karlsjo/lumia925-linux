#!/bin/bash
set -e
C="/root/slim-src/scripts/config --file /root/build-slim/.config"
$C --disable HID_RMI --disable RMI4_F03 --disable RMI4_F03_SERIO
cd /root/slim-src
make O=/root/build-slim ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- olddefconfig >/dev/null
grep -E "CONFIG_(RMI4_F03|RMI4_F03_SERIO|SERIO|HID_RMI|RMI4_F1A|RMI4_F12)[ =]" /root/build-slim/.config || true
rm -f /root/build-slim/drivers/input/rmi4/*.o /root/build-slim/drivers/input/rmi4/*.ko
make O=/root/build-slim ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- -j12 modules > /root/build-slim/build-rmi.log 2>&1
modinfo -F depends /root/build-slim/drivers/input/rmi4/rmi_core.ko
