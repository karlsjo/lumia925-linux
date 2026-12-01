#!/bin/bash
# showcfg.sh SYM...  -> value of each CONFIG_SYM in old (/root/build/linux-7.3) and slim (/root/build-slim) configs
for s in "$@"; do
    o=$(grep -E "^(# )?CONFIG_$s[= ]" /root/build/linux-7.3/.config | sed -E "s/^# CONFIG_$s is not set/n/; s/^CONFIG_$s=//")
    n=$(grep -E "^(# )?CONFIG_$s[= ]" /root/build-slim/.config | sed -E "s/^# CONFIG_$s is not set/n/; s/^CONFIG_$s=//")
    [ "$o" = "$n" ] && m=" " || m="*"
    printf "%s %-28s old=%-12s slim=%s\n" "$m" "$s" "${o:--}" "${n:--}"
done
