#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
# Build every module the Lumia 925 uses against the slim kernel (/root/build-slim) and stage them with the
# same layout as the old /lib/modules/7.3.0-lumia (extra/, extra/power/, extra/sound/, audio/).
# Output: /root/slim-stage/lib/modules/<release>/ (+ depmod), tarball /root/slim-stage/modules.tar.gz
set -e
K=/root/slim-src
O=${O:-/root/build-slim}
WIN=$REPO
REL=$(cat $O/include/config/kernel.release)
ST=/root/slim-stage/lib/modules/$REL
W=/root/slimmod
MK="make -C $O ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf-"
rm -rf /root/slim-stage $W; mkdir -p $ST/extra/power $ST/extra/sound $ST/audio $W

ext() {   # ext NAME "objs" "extra ccflags" src-files...
    local n=$1 objs=$2 cfl=$3; shift 3
    mkdir -p $W/$n; cp "$@" $W/$n/
    printf 'obj-m += %s\n' "$objs" > $W/$n/Kbuild
    [ -n "$cfl" ] && printf 'ccflags-y += %s\n' "$cfl" >> $W/$n/Kbuild
    $MK M=$W/$n KBUILD_MODPOST_WARN=1 modules > $W/$n.log 2>&1 || { echo "BUILD FAILED: $n"; tail -20 $W/$n.log; return 1; }
    grep -E 'error|WARNING' $W/$n.log | grep -v 'undefined!' || true
}

# in-tree modules
# (rmi, evdev, leds-pm8058 and pmic8xxx-pwrkey are built in since 2026-12-01; copy whatever is still =m)
for f in drivers/input/rmi4/rmi_core.ko drivers/input/rmi4/rmi_i2c.ko drivers/input/evdev.ko \
         drivers/leds/leds-pm8058.ko drivers/i2c/i2c-dev.ko; do
    grep -qx "${f%.ko}.o" $O/modules.order && cp $O/$f $ST/extra/ || true   # only if still =m (stale .ko files stay in $O)
done
grep -qx drivers/input/misc/pmic8xxx-pwrkey.o $O/modules.order && cp $O/drivers/input/misc/pmic8xxx-pwrkey.ko $ST/extra/power/ || true
cp $O/drivers/clk/qcom/lcc-msm8960.ko $O/drivers/slimbus/slimbus.ko $O/drivers/rpmsg/rpmsg_char.ko $ST/audio/
: > $ST/extra/sound/modules.order
for m in soundcore ac97_bus core/snd core/snd-timer core/snd-pcm core/snd-compress core/snd-pcm-dmaengine soc/snd-soc-core; do
    cp $O/sound/$m.ko $ST/extra/sound/; basename $m.ko >> $ST/extra/sound/modules.order
done

# out-of-tree modules (sources from the Windows side / existing WSL work dirs)
ext lumia-audio lumia-audio.o "-I$K/drivers/slimbus" $WIN/audio/lumia-audio.c
cp $W/lumia-audio/lumia-audio.ko $ST/extra/sound/; echo lumia-audio.ko >> $ST/extra/sound/modules.order
ext power lumia-pshold.o "" $WIN/power/lumia-pshold.c
ext bms "lumia-bms.o lumia-rpmvote.o lumia-panel.o" "" $WIN/power/bms/lumia-bms.c $WIN/power/bms/lumia-rpmvote.c $WIN/power/bms/lumia-panel.c
cp $W/power/lumia-pshold.ko $W/bms/*.ko $ST/extra/power/
ext qcom-ctrl qcom-ctrl.o "-I$K/drivers/slimbus" /root/slim/qcom-ctrl.c
ext pmpoke pmpoke.o "" /root/pmpoke/pmpoke.c
ext clkon clkon.o "" /root/clkon/clkon.c
cp $W/qcom-ctrl/qcom-ctrl.ko $W/pmpoke/pmpoke.ko $ST/audio/
cp $W/clkon/clkon.ko $ST/audio/clkon.ko; cp $W/clkon/clkon.ko $ST/audio/clkon2.ko
# debug tools (best effort)
for t in adspboot tablaprobe tablareg pcmbuf slimchan; do
    [ -f /root/$t/$t.c ] || continue
    ext $t $t.o "-I$K/drivers/slimbus" /root/$t/$t.c && cp $W/$t/$t.ko $ST/audio/ || echo "(skipped $t)"
done

cp $O/modules.builtin $O/modules.builtin.modinfo $O/modules.order $ST/
depmod -b /root/slim-stage -F $O/System.map $REL
for f in $(find $ST -name '*.ko'); do
    v=$(modinfo -F vermagic $f); case "$v" in "$REL "*) ;; *) echo "VERMAGIC MISMATCH $f: $v"; exit 1;; esac
done
echo "staged $(find $ST -name '*.ko' | wc -l) modules for $REL"
tar -C /root/slim-stage/lib/modules -czf /root/slim-stage/modules.tar.gz $REL
ls -la /root/slim-stage/modules.tar.gz
