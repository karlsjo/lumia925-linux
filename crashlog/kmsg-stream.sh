#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
# Stream the Lumia's kernel log to the PC in real time (pstore/ramoops does not survive a reset on
# this phone). Reconnects after every reboot. Output: crashlog/kmsg-<date>.log
# Each line from the phone is prefixed with the PC time; every 30 s a STAT line (uptime, load,
# battery mV/temp, free memory) is interleaved so the last moments before a crash are visible.
OUT=$REPO/crashlog/kmsg-$(date +%Y%m%d).log
PHONE=root@192.168.0.139
while :; do
    echo "=== $(date '+%F %T') connecting" >> "$OUT"
    ssh -o ConnectTimeout=5 -o ServerAliveInterval=5 -o ServerAliveCountMax=3 -o BatchMode=yes $PHONE '
        echo "=== connected: $(uname -r), uptime $(cut -d" " -f1 /proc/uptime)"
        dmesg | tail -n 5 | sed "s/^/OLD /"
        ( while :; do
            echo "STAT up=$(cut -d" " -f1 /proc/uptime) load=$(cut -d" " -f1-3 /proc/loadavg) \
batt=$(cat /sys/class/power_supply/*/voltage_now 2>/dev/null | head -1) temp=$(cat /sys/class/power_supply/*/temp 2>/dev/null | head -1) \
memfree=$(awk "/MemAvailable/{print \$2}" /proc/meminfo)kB"
            sleep 30
          done ) &
        exec cat /proc/kmsg' 2>&1 | while IFS= read -r l; do printf '%s %s\n' "$(date '+%T')" "$l"; done >> "$OUT"
    echo "=== $(date '+%F %T') disconnected" >> "$OUT"
    sleep 5
done
