#!/bin/sh
# Lumia 925 audio bring-up test sequence (after a fresh boot). Not used at boot; run by hand.
#   1) LPASS clocks, SLIMbus core + (revived, satellite-aware) qcom-ctrl, kept awake
#   2) SLIMbus BAM: SPS clock on, GCC SLIMbus XO source like downstream, BAM init (slimbam.py)
#   3) boot the LPASS Q6 with the Windows firmware (adspboot), APR channel as /dev/rpmsg0
#   4) list SLIMbus devices with logical addresses (slimchan without go=1)
# Then by hand: slimchan go=1 (channels + Tabla sinks), afeslim.py config/start.
A=/lib/modules/7.3.0-lumia/audio
mountpoint -q /sys/kernel/debug || mount -t debugfs none /sys/kernel/debug
for m in lcc-msm8960 slimbus qcom-ctrl rpmsg_char; do
    grep -q "^$(echo $m | tr - _) " /proc/modules || insmod $A/$m.ko || echo "insmod $m failed"
done
echo on > /sys/bus/platform/devices/28080000.slim/power/control
# LCC 11 sps_slimbus_clk (SLIMbus BAM), LCC 23 codec_i2s_spkr_osr_clk = WCD9310 MCLK 12.288 MHz (GPIO 59)
grep -q "^clkon " /proc/modules || insmod $A/clkon2.ko idx=11,23 rate=0,12288000
# GCC SLIMBUS_XO_SRC_CLK_CTL (0x902628): source from SLIMbus ref clock + branch enable (downstream: 0x3)
python3 -c 'import mmap,os,struct;f=os.open("/dev/mem",os.O_RDWR|os.O_SYNC);m=mmap.mmap(f,0x4000,offset=0x900000);struct.pack_into("<I",m,0x2628,7)'
python3 /root/slimbam.py
sleep 2
grep -q "^adspboot " /proc/modules || insmod $A/adspboot.ko
sleep 8
D=smd:lpass-edge.apr_audio_svc.-1.-1
if [ ! -e /dev/rpmsg0 ]; then
    echo rpmsg_chrdev > /sys/bus/rpmsg/devices/$D/driver_override
    echo $D > /sys/bus/rpmsg/drivers/rpmsg_chrdev/bind
fi
dmesg -c > /tmp/audio-up.dmesg
insmod $A/slimchan.ko && rmmod slimchan
dmesg | grep slimchan
grep -E "report present" /tmp/audio-up.dmesg
