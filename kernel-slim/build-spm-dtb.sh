#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
set -e
K=$REPO/kernel-slim
dtc -q -I dtb -O dts -o /root/cur.dts $K/lumia925-current.dtb
sed -n '/^\tsoc {/,+6p' /root/cur.dts
python3 $K/mk-spm-dtb.py /root/cur.dts /root/spm.dts
dtc -q -I dts -O dtb -o $K/lumia925-spm.dtb /root/spm.dts
dtc -q -I dtb -O dts -o /root/spm-rt.dts $K/lumia925-spm.dtb
diff /root/cur.dts /root/spm-rt.dts | grep -E "^[<>]" | sed 's/^/  /'
ls -l $K/lumia925-current.dtb $K/lumia925-spm.dtb; sha256sum $K/lumia925-spm.dtb | cut -c1-16
sed -n '/^\tcpus {/,/^\t};/p' /root/spm-rt.dts
