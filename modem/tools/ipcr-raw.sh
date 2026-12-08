#!/bin/sh
# Modem IPCROUTER raw test: open the channel with rpmsg_char (no QRTR) and dump what the modem sends.
log() { echo "ipcr-raw: $*" > /dev/kmsg; echo "$*"; }
for s in /sys/devices/system/cpu/cpu*/cpuidle/state*; do [ "$(cat $s/name)" = spc ] && echo 1 > $s/disable; done
log "spc disabled"
M=/lib/modules/$(uname -r)
lsmod | grep -q rpmsg_char || insmod $M/audio/rpmsg_char.ko
lsmod | grep -q mssboot || insmod $M/modem/mssboot.ko
sleep 3
D=/sys/bus/rpmsg/devices/smd:modem-edge.IPCROUTER.-1.-1
[ -e $D ] || { log "no IPCROUTER device"; exit 1; }
log "modem up, binding IPCROUTER to rpmsg_chrdev"
echo rpmsg_chrdev > $D/driver_override
echo smd:modem-edge.IPCROUTER.-1.-1 > /sys/bus/rpmsg/drivers/rpmsg_chrdev/bind
log "bound: $(readlink $D/driver) $(ls $D | grep rpmsg)"
N=$(ls $D/rpmsg 2>/dev/null | head -1); log "chardev $N"
[ -n "$N" ] || exit 1
log "opening /dev/$N"
timeout 20 python3 - /dev/$N <<'PY'
import os, sys, time, binascii
fd = os.open(sys.argv[1], os.O_RDWR | os.O_NONBLOCK)
open("/dev/kmsg","w").write("ipcr-raw: opened\n")
t = time.time()
while time.time() - t < 15:
    try:
        d = os.read(fd, 4096)
        line = "ipcr-raw: rx %d: %s" % (len(d), binascii.hexlify(d[:64]).decode())
        print(line); open("/dev/kmsg","w").write(line + "\n")
    except BlockingIOError:
        time.sleep(0.05)
open("/dev/kmsg","w").write("ipcr-raw: done\n")
PY
log "exit $?"
