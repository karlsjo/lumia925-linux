#!/bin/sh
# Lumia 925: clean, ordered speaker test WITHOUT the Q6 (apps SLIMbus port 17 -> ch 138 -> Tabla RX port 10).
# Order: LPASS/SLIMbus up -> BAM init -> Tabla codec init (CDC reset, defaults, MCLK, path) -> Tabla
# interface port config -> clear Tabla port irqs -> amp on -> apps BAM feed -> connect + define channel.
#   spk-test.sh [SECONDS] [apps|q6]
SECS=${1:-30}
MODE=${2:-apps}
A=/lib/modules/7.3.0-lumia/audio
T=/sys/kernel/debug/tablareg
mountpoint -q /sys/kernel/debug || mount -t debugfs none /sys/kernel/debug
# Reset the WCD9310 BEFORE the SLIMbus controller comes up, so both of its devices (PGD 217:60:1:0 and
# interface 217:60:0:0) report present on the first bus boot (otherwise the PGD is sometimes missing, and a
# reset while the bus runs leaves the interface unaddressed). PM8921 GPIO 34 = bank regs 0x171:
# power S4, normal function, enable, out low 50 ms -> high.
if ! grep -q "^qcom_ctrl " /proc/modules; then
    grep -q '^pmpoke ' /proc/modules || insmod $A/pmpoke.ko
    for v in 0x85 0xc0 0xb4 0x98; do echo "0x171 $v" > /sys/kernel/debug/pmpoke; done
    sleep 0.05; echo "0x171 0x99" > /sys/kernel/debug/pmpoke; sleep 0.1
fi
for m in lcc-msm8960 slimbus qcom-ctrl; do
    grep -q "^$(echo $m | tr - _) " /proc/modules || insmod $A/$m.ko || echo "insmod $m failed"
done
echo on > /sys/bus/platform/devices/28080000.slim/power/control
grep -q "^clkon " /proc/modules || insmod $A/clkon2.ko idx=11,23 rate=0,12288000
python3 -c 'import mmap,os,struct;f=os.open("/dev/mem",os.O_RDWR);m=mmap.mmap(f,0x4000,offset=0x900000);struct.pack_into("<I",m,0x2628,7)'
python3 /root/slimbam.py | tail -1
sleep 2
dmesg -c > /tmp/spk-test.dmesg
insmod $A/slimchan.ko && rmmod slimchan
la() { dmesg | grep "slimchan: $1 " | sed -n 's/.*laddr 0x\([0-9a-f]*\).*/\1/p' | tail -1; }
TPGD=$(la 217:60:1:0); TINTF=$(la 217:60:0:0); MPGD=$(la 217:1:5:0)
echo "laddr: tabla pgd=$TPGD intf=$TINTF msm pgd=$MPGD"
[ -n "$TPGD" ] && [ -n "$TINTF" ] && [ -n "$MPGD" ] || { echo "missing SLIMbus device"; exit 1; }

# Tabla codec + interface
grep -q "^tablareg " /proc/modules || insmod $A/tablareg.ko
grep -q "^pcmbuf " /proc/modules || insmod $A/pcmbuf.ko
echo "R 34 3; R 6a 2; R 8a 2" > $T; echo "before init:"; cat $T
tr -d '\r' < /root/tabla-spk.txt | sed 's/^\xef\xbb\xbf//' | grep -v '^r ' > $T; cat $T
tr -d '\r' < /root/tabla-lo245.txt | sed 's/^\xef\xbb\xbf//' | grep -v '^r ' > $T; cat $T
# moderate volume: digital 0 dB, lineout gain 4 (0 = loudest .. 12)
echo "w 2c7 00; w 2cf 00; w 2d7 00; w 2df 00; w 2e7 00; u 1cd 0f 04; u 1d5 0f 04; u 1d1 0f 04; u 1d9 0f 04; u 1dd 0f 04" > $T
# interface: RX port 10 multichannel + watermark/enable; port irqs enabled and cleared
echo "W 1a8 01; W 4a 05; W 30 ff; W 31 ff; W 32 ff; W 38 ff; W 39 ff; W 3a ff; R 34 3; R 6a 2; R 8a 2" > $T
echo "after init:"; cat $T

# speaker amp
sh /root/spk-amp.sh on
pidof gpioset > /dev/null || (setsid nohup gpioset -c gpiochip1 18=1 > /dev/null 2>&1 < /dev/null &)

if [ "$MODE" = q6 ]; then
    # Q6 source: boot the ADSP, APR on /dev/rpmsg0, AFE SLIMBUS_0_RX (Q6 connects its own ports to 138/139),
    # then define/activate the channels (must come AFTER the Q6 connected), then ASM/ADM playback
    grep -q "^rpmsg_char " /proc/modules || insmod $A/rpmsg_char.ko
    grep -q "^adspboot " /proc/modules || insmod $A/adspboot.ko
    sleep 8
    D=smd:lpass-edge.apr_audio_svc.-1.-1
    if [ ! -e /dev/rpmsg0 ]; then
        echo rpmsg_chrdev > /sys/bus/rpmsg/devices/$D/driver_override
        echo $D > /sys/bus/rpmsg/drivers/rpmsg_chrdev/bind
    fi
    python3 /root/afeslim.py stop | tail -1
    python3 /root/afesch.py 138,139 | tail -1
    python3 /root/afeslim.py start | tail -1
    sleep 1
    echo "W 1ac 03; W 4b 05" > $T
    insmod $A/slimchan.ko go=1 tabla_la=0x$TPGD chans=138,139 ports=10,11 off0=20 && rmmod slimchan
    dmesg | grep -E "sat: CONNECT_SRC|RECONFIGURE_NOW|REPORT_INFO"
    setsid nohup python3 -u /root/asmplay.py $SECS > /tmp/asmplay.log 2>&1 < /dev/null &
    sleep 4
    tail -2 /tmp/asmplay.log
    echo "W 39 ff; d 200000; R 34 3; R 6a 2; R 8a 2" > $T; echo "during play:"; cat $T
    exit 0
fi

# apps source feed + channel
setsid nohup python3 -u /root/slimtx.py $SECS > /tmp/slimtx.log 2>&1 < /dev/null &
sleep 1
insmod $A/slimchan.ko go=1 src_la=0x$MPGD src_port=17 tabla_la=0x$TPGD chans=138 ports=10 off0=20 && rmmod slimchan
dmesg | grep -E "CONNECT|RECONFIGURE_NOW|REPORT_INFO"
sleep 3
tail -1 /tmp/slimtx.log
echo "W 39 ff; d 200000; R 34 3; R 6a 2; R 8a 2" > $T; echo "during play:"; cat $T
