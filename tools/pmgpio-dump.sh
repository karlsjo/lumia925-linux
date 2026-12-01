#!/bin/sh
# Lumia 925 debug: dump the 6 config banks of PM8921 GPIOs (1-based numbers) from hardware.
# Bank select = write (bank << 4) without the write flag (bit 7), then read the register back.
#   pmgpio-dump.sh 19 34
A=/lib/modules/7.3.0-lumia/audio
grep -q '^pmpoke ' /proc/modules || insmod $A/pmpoke.ko
mountpoint -q /sys/kernel/debug || mount -t debugfs none /sys/kernel/debug
R=/sys/kernel/debug/regmap/500000.ssbi:pmic/registers
for g in "$@"; do
    reg=$((0x150 + g - 1))
    line="gpio$g (0x$(printf %x $reg)):"
    for b in 0 1 2 3 4 5; do
        echo "$(printf '0x%x 0x%x' $reg $((b << 4)))" > /sys/kernel/debug/pmpoke
        v=$(grep "^$(printf %x $reg):" $R | awk '{print $2}')
        line="$line b$b=$v"
    done
    echo "$line"
done
