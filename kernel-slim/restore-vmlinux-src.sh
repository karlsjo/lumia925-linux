#!/bin/bash
# The slim source copy was made with rsync --exclude="vmlinux*", which also dropped real sources
# (vmlinux.lds.S, vmlinux.lds.h, ...). Copy those back, skipping build products of the old tree.
cd /root/build/linux-7.3
find . -name 'vmlinux*' -type f | while read -r f; do
    case "$f" in ./vmlinux|./vmlinux.*|./arch/arm/kernel/vmlinux.lds|./arch/arm/boot/compressed/vmlinux|./arch/arm/boot/compressed/vmlinux.lds|*.o|*.cmd) continue;; esac
    [ -e "/root/slim-src/$f" ] || { cp --parents "$f" /root/slim-src/; echo "restored $f"; }
done
