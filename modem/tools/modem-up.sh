#!/bin/sh
# Lumia 925 modem test: rmtfs (READ-ONLY, -r) on MODEM_FS1/FS2/FSG, then boot both modem Q6 cores and
# QRTR over the IPCROUTER stream channel. Log: /var/log/rmtfs.log, kmsg "modem-up:".
log() { echo "modem-up: $*" > /dev/kmsg; echo "$*"; }
M=/lib/modules/$(uname -r)
for s in /sys/devices/system/cpu/cpu*/cpuidle/state*; do [ "$(cat $s/name)" = spc ] && echo 1 > $s/disable; done
mkdir -p /dev/disk/by-partlabel
ln -sf /dev/mmcblk0p22 /dev/disk/by-partlabel/modemst1
ln -sf /dev/mmcblk0p23 /dev/disk/by-partlabel/modemst2
ln -sf /dev/mmcblk0p2  /dev/disk/by-partlabel/fsg
modprobe qrtr-smd
modprobe rmtfs_mem
log "rmtfs_mem: $(ls /dev/qcom_rmtfs_mem* 2>&1) $(cat /sys/class/rmtfs/qcom_rmtfs_mem1/phys_addr /sys/class/rmtfs/qcom_rmtfs_mem1/size 2>/dev/null | tr '\n' ' ')"
lsmod | grep -q mssboot || insmod $M/modem/mssboot.ko
log "mssboot loaded"
for i in 1 2 3 4 5 6 7 8 9 10; do
    [ -e /sys/bus/rpmsg/devices/smd:modem-edge.IPCROUTER.-1.-1/driver ] && break; sleep 1
done
log "IPCROUTER driver: $(readlink /sys/bus/rpmsg/devices/smd:modem-edge.IPCROUTER.-1.-1/driver)"
setsid /usr/local/bin/rmtfs -r -P -v > /var/log/rmtfs.log 2>&1 < /dev/null &
log "rmtfs started (read-only)"
sleep 20
qrtr-lookup > /tmp/qrtr-lookup.txt 2>&1
while read -r l; do echo "modem-up: $l" > /dev/kmsg; done < /tmp/qrtr-lookup.txt
cat /tmp/qrtr-lookup.txt
echo "--- rmtfs.log"; tail -30 /var/log/rmtfs.log
