#!/bin/sh
# Measure battery current while switching off unused GCC clocks one by one (lumia-clkoff.ko).
# Usage: clkoff-test.sh [clock...]   (phone unplugged, screen off). Log: /root/clkoff-test.log
F=/sys/kernel/debug/lumia-clkoff
meas() { python3 /root/bms.py 3 5 | awk '/avg/{s+=$5; n++} END{printf "%.1f", s/n}'; }
L="${*:-sdc3_clk usb_fs2_system_clk usb_fs2_xcvr_fs_clk usb_fs2_h_clk gsbi5_uart_clk gsbi5_h_clk gsbi10_qup_clk gsbi10_h_clk adm0_clk adm0_pbus_clk ce1_core_clk prng_clk}"
prev=$(meas); echo "$(date +%T) baseline ${prev} mA"
for c in $L; do
    echo "off $c" > $F || { echo "$c: write failed"; continue; }
    sleep 1; now=$(meas)
    echo "$(date +%T) $c off: ${now} mA (delta $(awk "BEGIN{printf \"%+.1f\", $now-$prev}"))"
    prev=$now
done
grep -c "hw=1" $F | sed 's/^/clocks still on: /'
