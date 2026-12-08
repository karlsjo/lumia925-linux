#!/bin/bash
# Build the modem DTB from the installed one (modem/dt/current.dtb): run in WSL.
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}
set -e
D=$REPO/modem/dt
dtc -q -I dtb -O dts -o /root/m925.dts $D/current.dtb
python3 $REPO/modem/mk-modem-dtb.py /root/m925.dts /root/m925-modem.dts
dtc -q -I dts -O dtb -o $D/lumia925-modem.dtb /root/m925-modem.dts
dtc -q -I dtb -O dts -o /root/m925-modem-rt.dts $D/lumia925-modem.dtb
diff /root/m925.dts /root/m925-modem-rt.dts || true
sha256sum $D/lumia925-modem.dtb
