#!/bin/bash
# WireGuard on the Lumia 925 (2026-12-06). The kernel config already has CONFIG_WIREGUARD=m and all
# dependencies (DST_CACHE, GRO_CELLS, IP_MULTIPLE_TABLES built in); the modules were just never staged.
# 1) WSL: copy the 7 modules from the running kernel's object dir (7.3.0-lumia925p = /root/build-prt)
# 2) phone: /lib/modules/$(uname -r)/extra/net/ + depmod, apk add wireguard-tools
# /dev/fd (needed by wg-quick) is created by start.sh. Usage from Git Bash: bash kernel-slim/install-wireguard.sh [host]
set -e
REPO=$(cd "$(dirname "$0")/.." && pwd)
H=root@${1:-192.168.42.1}
O=${O:-/root/build-prt}
D=$REPO/kernel-slim/wg-modules
MODS="drivers/net/wireguard/wireguard.ko net/ipv4/udp_tunnel.ko net/ipv6/ip6_udp_tunnel.ko lib/crypto/libchacha.ko
      lib/crypto/libchacha20poly1305.ko lib/crypto/libcurve25519.ko lib/crypto/libpoly1305.ko"
mkdir -p "$D"
W=$(echo "$D" | sed 's|^/\([a-z]\)/|/mnt/\1/|')
MSYS_NO_PATHCONV=1 wsl -d Ubuntu-24.04 -u root bash -c "cd $O && cp $(echo $MODS) '$W/' && cat include/config/kernel.release"
ssh $H 'mkdir -p /lib/modules/$(uname -r)/extra/net'
for f in "$D"/*.ko; do ssh $H "cat > /lib/modules/\$(uname -r)/extra/net/${f##*/}" < "$f"; done
ssh $H 'depmod -a && modprobe wireguard && apk add wireguard-tools && wg --version'
