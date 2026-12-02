#!/bin/sh
# Battery run-down log for the Lumia 925. One CSV line every INTERVAL s:
#   epoch,uptime_s,capacity_pct,voltage_mV,temp_dC,usb_online,cc_raw,screen_off,load1
# cc_raw = BMS coulomb counter (/sys/kernel/debug/lumia-bms, 2nd field); µAh = cc*86.8056*55/32768/3600*1000/10.
# Gaps in uptime vs epoch = time spent suspended. Start detached:
#   setsid nohup /root/battery-log.sh [interval] [logfile] >/dev/null 2>&1 &
INTERVAL=${1:-60}
LOG=${2:-/root/battery-log.csv}
B=/sys/class/power_supply/battery
F=/sys/kernel/debug/lumia-bms
mountpoint -q /sys/kernel/debug || mount -t debugfs none /sys/kernel/debug
lsmod | grep -q lumia_bms || modprobe lumia-bms
[ -s "$LOG" ] || echo "epoch,uptime_s,capacity_pct,voltage_mV,temp_dC,usb_online,cc_raw,screen_off,load1" > "$LOG"
while :; do
	cc=$(cut -d' ' -f2 $F 2>/dev/null)
	echo "$(date +%s),$(cut -d' ' -f1 /proc/uptime),$(cat $B/capacity),$(( $(cat $B/voltage_now) / 1000 )),$(cat $B/temp),$(cat /sys/class/power_supply/usb/online),$cc,$([ -e /run/lumia-screen-off ] && echo 1 || echo 0),$(cut -d' ' -f1 /proc/loadavg)" >> "$LOG"
	sync "$LOG" 2>/dev/null
	sleep "$INTERVAL"
done
