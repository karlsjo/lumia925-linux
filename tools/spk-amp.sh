#!/bin/sh
# Lumia 925: bottom speaker amp enable = PM8921 GPIO 19 (ACPI ACHW GPIO id 6, pin 0xD2; downstream
# msm8960 bottom_spk_pamp_gpio). Banked config reg 0x150 + 18 = 0x162 via the pmpoke debug module:
#   bank0 0x85 power source, bank4 0xc0 normal function, bank1 0x99 out high / 0x98 out low, bank3 0xb4 enable
#   spk-amp.sh on|off
A=/lib/modules/7.3.0-lumia/audio
grep -q '^pmpoke ' /proc/modules || insmod $A/pmpoke.ko
P=/sys/kernel/debug/pmpoke
if [ "$1" = off ]; then
    echo "0x162 0x98" > $P
else
    for v in 0x85 0xc0 0x99 0xb4; do echo "0x162 $v" > $P; done
fi
