#!/bin/sh
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
# Build lumia-audio.ko (out of tree) in WSL and stage it plus the ALSA/ASoC core modules it needs into
# $REPO/audio/out/ (flat list + load order in modules.order).
set -e
K=/root/build/linux-7.3
SRC=$REPO/audio
W=/root/lumia-audio
OUT=$SRC/out
MK="make -C $K ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf-"

mkdir -p $W $OUT
cp $SRC/lumia-audio.c $W/
printf 'obj-m += lumia-audio.o\nccflags-y += -I%s/drivers/slimbus\n' $K > $W/Kbuild
$MK M=$W KBUILD_MODPOST_WARN=1 modules 2>&1 | grep -E 'error|warning|WARNING' | grep -v 'undefined!' || true
cp $W/lumia-audio.ko $OUT/

# core sound modules, in dependency order
rm -f $OUT/modules.order
for m in soundcore ac97_bus core/snd core/snd-timer core/snd-pcm core/snd-compress core/snd-pcm-dmaengine soc/snd-soc-core; do
    f=$K/sound/$m.ko
    [ -f "$f" ] || continue
    cp "$f" $OUT/
    echo "$(basename $f) depends: $(modinfo -F depends $f)"
    basename $f >> $OUT/modules.order
done
echo lumia-audio.ko >> $OUT/modules.order
echo "lumia-audio.ko depends: $(modinfo -F depends $W/lumia-audio.ko)"
ls -la $OUT
