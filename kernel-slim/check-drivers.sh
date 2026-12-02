#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
# Check that every driver bound on the running phone (bound-drivers.txt, "bus driver mod=NAME") exists
# in the slim kernel: built in (modules.builtin) or as a staged module.
REL=$(cat /root/build-slim/include/config/kernel.release); ST=/root/slim-stage/lib/modules/$REL
find $ST -name '*.ko' -exec /usr/bin/arm-linux-gnueabihf-strip --strip-debug {} \;
tar -C /root/slim-stage/lib/modules -czf /root/slim-stage/modules.tar.gz $REL
missing=0
for m in $(sed -n 's/.*mod=\([a-z0-9_]\+\)$/\1/p' $REPO/kernel-slim/bound-drivers.txt | sort -u); do
    if sed 's|.*/||; s|\.ko$||; s|-|_|g' $ST/modules.builtin | grep -qx "$m"; then where=builtin
    elif find $ST -name '*.ko' | sed 's|.*/||; s|\.ko$||; s|-|_|g' | grep -qx "$m"; then where=module
    else where=MISSING; missing=1; fi
    printf "%-22s %s\n" $m $where
done
ls -la /root/slim-stage/modules.tar.gz; exit $missing
