#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
set -e
K=$REPO/kernel-slim
dtc -q -I dtb -O dts -o /root/spm.dts $K/lumia925-spm.dtb
python3 $K/mk-touchpower-dtb.py /root/spm.dts /root/spm2.dts
dtc -q -I dts -O dtb -o $K/lumia925-spm2.dtb /root/spm2.dts
dtc -q -I dtb -O dts -o /root/spm2-rt.dts $K/lumia925-spm2.dtb
diff /root/spm.dts /root/spm2-rt.dts || true
sha256sum $K/lumia925-spm2.dtb
