#!/bin/sh
# Modem soak test log (one CSV line per minute):
#   epoch,uptime,current_mA,voltage_mV,capacity,usb,screen_off,load1,qrtr_services,smsm_modem,rmtfs,spc_ms,qmi
# current_mA from lumia-gauge (negative = discharging); spc_ms = CPU0 time in power collapse this minute;
# qmi = DMS revision query every 5 min (ok/FAIL/-). Start: setsid nohup /root/modem-watch.sh >/dev/null 2>&1 &
LOG=/root/modem-watch.csv
[ -s $LOG ] || echo "epoch,uptime,current_mA,voltage_mV,capacity,usb,screen_off,load1,qrtr_services,smsm_modem,rmtfs,spc_ms,qmi" > $LOG
SPC=$(for s in /sys/devices/system/cpu/cpu0/cpuidle/state*; do [ "$(cat $s/name)" = spc ] && echo $s; done)
last=$(cat $SPC/time); n=0
while :; do
    g() { sed -n "s/^$1=//p" /run/lumia-gauge; }
    smsm=$(python3 -c 'import mmap,os,struct
m=mmap.mmap(os.open("/dev/mem",os.O_RDONLY|os.O_SYNC),0x200000,mmap.MAP_SHARED,mmap.PROT_READ,offset=0x80000000)
a,o,s,x=struct.unpack_from("<4I",m,208+85*16); print(hex(struct.unpack_from("<I",m,o+4)[0]))')
    t=$(cat $SPC/time); spc=$(( (t - last) / 1000 )); last=$t
    qmi=-
    if [ $((n % 5)) = 0 ]; then
        if timeout 15 python3 /root/qmux.py /dev/rpmsg0 2>/dev/null | grep -q "DMS revision: ok"; then qmi=ok; else qmi=FAIL; fi
    fi
    echo "$(date +%s),$(cut -d' ' -f1 /proc/uptime),$(g current_ma),$(g voltage_mv),$(g capacity),$(g usb),$([ -e /run/lumia-screen-off ] && echo 1 || echo 0),$(cut -d' ' -f1 /proc/loadavg),$(qrtr-lookup 2>/dev/null | tail -n +2 | wc -l),$smsm,$(pidof rmtfs >/dev/null && echo up || echo DOWN),$spc,$qmi" >> $LOG
    sync $LOG 2>/dev/null
    n=$((n + 1))
    sleep 60
done
