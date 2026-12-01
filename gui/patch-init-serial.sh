#!/bin/sh
# Fix: after switch_root the USB gadget is already bound by stage 1, so /init's main loop never
# starts the root shell on /dev/ttyGS0 (COM port opens on Windows but writes time out).
# Inserts a start of the serial shell before the main loop. Original kept as /init.orig.
set -e
grep -q 'serial-shell-after-switch_root' /init && { echo "already patched"; exit 0; }
cp -n /init /init.orig
awk '
/^STATE="waiting for USB controller"/ {
  print "# serial-shell-after-switch_root: stage 1 already bound the gadget, so the bind branch"
  print "# below never fires here; start the root shell on ttyGS0 anyway"
  print "[ -n \"$(cat $G/UDC 2>/dev/null)\" ] &&"
  print "    setsid sh -c \x27while true; do sh -l </dev/ttyGS0 >/dev/ttyGS0 2>&1; sleep 1; done\x27 &"
}
{ print }' /init.orig > /init.new
sh -n /init.new
cat /init.new > /init
rm /init.new
diff /init.orig /init || true
