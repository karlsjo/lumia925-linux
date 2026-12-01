#!/bin/sh
# Battery current with SPM power collapse (cpuidle state1 "spc") per CPU. Phone unplugged, screen off.
meas() { python3 /root/bms.py 3 5 | awk '/avg/{s+=$5; n++} END{printf "%.1f", s/n}'; }
st() { echo $2 > /sys/devices/system/cpu/cpu$1/cpuidle/state1/disable; }
u() { cat /sys/devices/system/cpu/cpu$1/cpuidle/state1/usage; }
st 0 1; st 1 0; sleep 2; a=$(meas); echo "$(date +%T) A cpu1 spc:        $a mA (cpu1 spc usage $(u 1))"
st 1 1; sleep 2; b=$(meas); echo "$(date +%T) B no spc:          $b mA"
st 0 0; st 1 0; sleep 2; c=$(meas); echo "$(date +%T) C cpu0+cpu1 spc:   $c mA (usage cpu0 $(u 0) cpu1 $(u 1))"
echo "saving: cpu1 $(awk "BEGIN{printf \"%.1f\", $b-$a}") mA, both $(awk "BEGIN{printf \"%.1f\", $b-$c}") mA"
