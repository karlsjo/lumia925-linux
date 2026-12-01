#!/bin/sh
# s2idle ("freeze") test with RTC wake-up; average battery current during the suspend from the BMS
# coulomb counter (keeps counting in hardware). Usage: suspend-test.sh [seconds]  (run detached: SSH
# and Wi-Fi go away while suspended). Log: /root/suspend-test.log
N=${1:-60}; L=/root/suspend-test.log; F=/sys/kernel/debug/lumia-bms; W=/sys/class/rtc/rtc0/wakealarm
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
lsmod | grep -q lumia_bms || modprobe lumia-bms
cc() { cut -d' ' -f2 $F; }
rtc() { cat /sys/class/rtc/rtc0/since_epoch; }
# the screen must be off for a fair measurement: ask lumia-powerkey for an idle screen-off (SIGUSR2)
SCREEN_OFF=/run/lumia-screen-off
if [ ! -e $SCREEN_OFF ]; then
    for p in /proc/[0-9]*; do
        case "$(tr '\000' ' ' < $p/cmdline 2>/dev/null)" in
            "python3 /usr/local/bin/lumia-powerkey"*) kill -USR2 ${p#/proc/};;
        esac
    done
    sleep 3
fi
scr=$( [ -e $SCREEN_OFF ] && echo off || echo ON )
sync
c0=$(cc); r0=$(rtc)
echo 0 > $W; echo +$N > $W
echo "=== $(date +%T) suspend (freeze) for $N s, screen $scr, cc0=$c0, spc disable: $(cat /sys/devices/system/cpu/cpu*/cpuidle/state1/disable | tr '\n' ' ')" >> $L
echo freeze > /sys/power/state; rc=$?
c1=$(cc); r1=$(rtc)
python3 -c "
cc=lambda c: c*86.8056*55/32768/3600*1000/10
dt=$r1-$r0
print('%s resumed rc=$rc after %d s (rtc): avg %.1f mA over the whole cycle' % ('$(date +%T)', dt, (cc($c1)-cc($c0))/(dt/3600)/1000))" >> $L
dmesg | grep -iE "PM:|suspend|resume|freez|wake|error|fail" | tail -20 >> $L
