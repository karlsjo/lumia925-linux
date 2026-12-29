#!/bin/bash
# Build the C programs on the phone and install them (from C:\Users\karls\karls repo\Lumia925, Git Bash):
#   bash c/deploy.sh [host]          (default 192.168.42.1 = USB)
# The phone has no scp/sftp: files go over ssh "cat >". Sources land in /root/lumia-c, binaries in
# /usr/local/bin. Running daemons keep the old binary until they restart; lumia-touchd only takes effect
# with the next X start (X binds the virtual touch devices at start). Rollback: c/rollback-python.sh.
# make -B: the phone clock is 1970 until NTP (no Wi-Fi), then make sees the new sources as older than
# the old binaries and silently rebuilds nothing.
set -e
H=root@${1:-192.168.42.1}
cd "$(dirname "$0")"
ssh $H 'mkdir -p /root/lumia-c'
for f in Makefile *.c *.h; do ssh $H "cat > /root/lumia-c/$f" < "$f"; done
ssh $H 'cd /root/lumia-c && make -B 2>&1 | grep -E "error|warning" ; for p in $(sed -n "s/^PROGS = //p" Makefile); do
    [ -x $p ] || { echo "missing $p"; exit 1; }
    install -m 755 $p /usr/local/bin/$p.new && mv /usr/local/bin/$p.new /usr/local/bin/$p; done; echo installed'
