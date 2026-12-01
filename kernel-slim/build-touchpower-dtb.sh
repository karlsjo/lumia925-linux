#!/bin/bash
set -e
K=/mnt/c/Users/karls/Lumia925/kernel-slim
dtc -q -I dtb -O dts -o /root/spm.dts $K/lumia925-spm.dtb
python3 $K/mk-touchpower-dtb.py /root/spm.dts /root/spm2.dts
dtc -q -I dts -O dtb -o $K/lumia925-spm2.dtb /root/spm2.dts
dtc -q -I dtb -O dts -o /root/spm2-rt.dts $K/lumia925-spm2.dtb
diff /root/spm.dts /root/spm2-rt.dts || true
sha256sum $K/lumia925-spm2.dtb
