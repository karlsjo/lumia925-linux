#!/bin/sh
# Build a small initramfs on the phone from the full one (unpacked in /tmp/ird) -> /tmp/initramfs-small.gz
# Stage 1 of /init only needs busybox (+ ntfs3/loop, built into the kernel). The RAM fallback (no
# rootfs.img) keeps USB RNDIS + SSH (dropbear, dnsmasq) and the USB serial shell; Wi-Fi, e2fsck, apk,
# avahi etc. are only in the persistent root now.
set -e
S=/tmp/ird
D=/tmp/irs
rm -rf $D; mkdir -p $D
cd $S
for d in bin sbin usr/bin usr/sbin lib usr/lib dev proc sys run tmp mnt root var/log var/run etc; do mkdir -p $D/$d; done
cp -a dev/. $D/dev/
# busybox and every applet link pointing at it
cp -a bin/busybox $D/bin/
find bin sbin usr/bin usr/sbin -type l | while read -r l; do
    case "$(readlink "$l")" in *busybox) cp -a "$l" "$D/$l";; esac
done
# fallback services + the USB clock fix tool used by /init
cp -a bin/regdump $D/bin/
cp -a usr/sbin/dropbear usr/sbin/dnsmasq $D/usr/sbin/
# shared libraries they need (musl loader + libc link, zlib, utmps and its deps)
cp -a lib/ld-musl-armhf.so.1 lib/libc.musl-armv7.so.1 $D/lib/
for pat in libz.so libutmps.so libskarnet.so; do
    for f in lib/$pat* usr/lib/$pat*; do [ -e "$f" ] && cp -a "$f" "$D/$f"; done
done
# config the fallback uses
for f in passwd group shadow shells profile hosts hostname fstab nsswitch.conf protocols services \
         securetty issue motd os-release alpine-release dnsmasq.conf; do
    [ -e etc/$f ] && cp -a etc/$f $D/etc/
done
[ -d etc/dropbear ] && cp -a etc/dropbear $D/etc/
[ -d etc/profile.d ] && cp -a etc/profile.d $D/etc/
cp -a init $D/init
# every NEEDED library must be present
for b in $D/bin/busybox $D/usr/sbin/dropbear $D/usr/sbin/dnsmasq $D/lib/libutmps.so* $D/usr/lib/libutmps.so*; do
    [ -f "$b" ] || continue
    for n in $(readelf -d "$b" 2>/dev/null | sed -n 's/.*Shared library: \[\(.*\)\]/\1/p'); do
        [ -e $D/lib/$n ] || [ -e $D/usr/lib/$n ] || { echo "MISSING $n (needed by $b)"; exit 1; }
    done
done
cd $D && find . | cpio -o -H newc 2>/dev/null | gzip -9 > /tmp/initramfs-small.gz
du -sh $D; ls -la /tmp/initramfs-small.gz; sha256sum /tmp/initramfs-small.gz
