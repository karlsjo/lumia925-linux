#!/bin/sh
# SPDX-License-Identifier: MIT
# Based on rootfs/wifi-start.sh from lumia822-linux, Copyright (c) 2026 msshhp (https://github.com/msshhp/lumia822-linux).
# Modifications Copyright (c) 2026 Karl Sjökvist. MIT license: see LICENSES/MIT-lumia822-linux.txt.
# Wi-Fi bring-up hook (/etc/local.d/start.sh, started by /init). Log: /var/log/wifi.log
exec >> /var/log/wifi.log 2>&1
# /init starts this without PATH; python daemons (subprocess) would then only search /bin:/usr/bin
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin

# Clock: the RTC cannot be set from Linux, so the time comes from RTC + the offset saved at the
# last NTP sync (/usr/local/sbin/lumia-rtctime, /var/lib/lumia-rtc-offset). NTP below corrects it.
[ -x /usr/local/sbin/lumia-rtctime ] && /usr/local/sbin/lumia-rtctime restore

# Crash logging (ramoops in DTB at 0x88c00000): panic on RCU stall/oops so the kernel reboots itself
# (panic=3 on cmdline) and the log survives in /sys/fs/pstore. Settings: /etc/sysctl.d/90-lumia-panic.conf
sysctl -q -p /etc/sysctl.d/90-lumia-panic.conf
mountpoint -q /sys/fs/pstore || mount -t pstore pstore /sys/fs/pstore 2>/dev/null

# /dev/fd, /dev/stdin etc. (no udev/mdev to create them; bash process substitution needs /dev/fd, e.g. wg-quick)
[ -e /dev/fd ] || ln -s /proc/self/fd /dev/fd
for i in 0:stdin 1:stdout 2:stderr; do [ -e /dev/${i#*:} ] || ln -s /proc/self/fd/${i%%:*} /dev/${i#*:}; done

# Compressed swap in RAM (zram, 448 MB lz4): without swap Firefox could exhaust the 856 MB and the phone
# thrashed to a standstill. /usr/local/sbin/lumia-zram; touch /etc/lumia-nozram to disable.
[ -x /usr/local/sbin/lumia-zram ] && /usr/local/sbin/lumia-zram

# Keep kernel messages off the screen once userspace runs (cmdline has ignore_loglevel loglevel=8 for boot
# debugging; fbcon would otherwise draw e.g. wcn36xx lines over the blanked X screen). dmesg still has them.
echo N > /sys/module/printk/parameters/ignore_loglevel 2>/dev/null; dmesg -n 1

# Power: PS_HOLD power-off/restart (lumia-pshold) + PMIC power key; holding it 2 s powers off
# cleanly via /usr/local/sbin/lumia-shutdown. touch /etc/lumia-nopowerkey to disable the key daemon.
modprobe lumia-pshold; modprobe pmic8xxx-pwrkey
[ -x /usr/local/bin/lumia-powerkey ] && [ ! -e /etc/lumia-nopowerkey ] &&
    setsid /usr/local/bin/lumia-powerkey >> /var/log/lumia-powerkey.log 2>&1 &
# Battery % from the BMS coulomb counter (/usr/local/bin/lumia-gauge -> /run/lumia-gauge, read by the panel
# meter lumia-battery). touch /etc/lumia-nogauge to disable (the panel then shows the voltage estimate).
[ -x /usr/local/bin/lumia-gauge ] && [ ! -e /etc/lumia-nogauge ] &&
    setsid /usr/local/bin/lumia-gauge >> /var/log/lumia-gauge.log 2>&1 &
# Lower the RPM DDR/bus clock votes from maximum (/usr/local/sbin/lumia-busvotes, ~-35 mA idle).
# touch /etc/lumia-nobusvotes to disable.
[ -x /usr/local/sbin/lumia-busvotes ] && [ ! -e /etc/lumia-nobusvotes ] && { echo "=== $(date) bus votes"; /usr/local/sbin/lumia-busvotes; }


# (autoscreen and volkeys start 15 s late so the touch daemon/X get the CPU during boot)
# Automatic screen off after 60 s idle (/usr/local/bin/lumia-autoscreen -> SIGUSR2 to lumia-powerkey).
# Idle seconds in /etc/lumia-autoscreen (0 = never). Restarted when X restarts.
[ -x /usr/local/bin/lumia-autoscreen ] && [ -x /usr/local/bin/lumia-powerkey ] && [ ! -e /etc/lumia-nopowerkey ] &&
    setsid sh -c 'sleep 15; while :; do /usr/local/bin/lumia-autoscreen; sleep 10; done' >> /var/log/lumia-autoscreen.log 2>&1 &
# CPU priority for the active app (/usr/local/bin/lumia-prio): cgroup v2 cpu weights ui/audio 800, foreground
# app 300, background apps 25 (screen off = all apps background). touch /etc/lumia-noprio to disable.
# Log: /var/log/lumia-prio.log. Restarted when X restarts.
[ -x /usr/local/bin/lumia-prio ] && [ ! -e /etc/lumia-noprio ] &&
    setsid sh -c "sleep 15; while :; do /usr/local/bin/lumia-prio; sleep 10; done" >> /var/log/lumia-prio.log 2>&1 &

# Second core (lumia822-linux c181d3d; was 20 s, 2 s since 2026-12-01 for boot time): kernel boots with maxcpus=1, CPU1 is started from the UEFI
# parking-protocol mailbox once userspace is up, so a hang costs a reboot. touch /etc/lumia-nosmp to disable.
C1=/sys/devices/system/cpu/cpu1/online
[ -w $C1 ] && [ ! -e /etc/lumia-nosmp ] && (sleep 2; echo 1 > $C1; echo "=== $(date) CPU1 online") &

# CPU power collapse (SPM, Windows SAW values; power/SLEEP-RE.md): the kernel boots with the cpuidle
# state "spc" disabled; enable it 30 s in, once SSH and CPU1 are up, so a resume problem costs one
# reboot. Idle current 290 -> ~135 mA. touch /etc/lumia-nospc to disable.
[ ! -e /etc/lumia-nospc ] && (sleep 30
    for d in /sys/devices/system/cpu/cpu[0-9]*/cpuidle/state1; do
        [ "$(cat $d/name 2>/dev/null)" = spc ] && echo 0 > $d/disable
    done; echo "=== $(date) power collapse (spc) enabled") &

# Modem (GPS/QMI; no SIM use): both Q6 cores + rmtfs read-only + QRTR, /usr/local/sbin/lumia-modem.
# Started 45 s in, after spc, so a boot problem never blocks SSH. Costs no measurable idle current.
# touch /etc/lumia-nomodem to disable. Log: /var/log/lumia-modem.log
[ -x /usr/local/sbin/lumia-modem ] && [ ! -e /etc/lumia-nomodem ] &&
    setsid sh -c 'sleep 45; exec /usr/local/sbin/lumia-modem start' >> /var/log/lumia-modem.log 2>&1 < /dev/null &

# Speaker audio (ALSA card "Lumia925", /usr/local/bin/lumia-audio-up): started 30 s in, after CPU1 is
# online, then plays the startup chime (/usr/local/share/sounds/lumia-startup.wav; touch
# /etc/lumia-nostartsound to skip it). Log: /var/log/lumia-audio.log. touch /etc/lumia-noaudio to disable.
[ -x /usr/local/bin/lumia-audio-up ] && [ ! -e /etc/lumia-noaudio ] &&
    (sleep 30; echo "=== $(date) audio start"; /usr/local/bin/lumia-audio-up &&
        { [ -e /etc/lumia-nostartsound ] || { sleep 3; aplay -q -D default /usr/local/share/sounds/lumia-startup.wav; }; }
    ) >> /var/log/lumia-audio.log 2>&1 &

# Volume keys (gpio-keys in DT) -> ALSA "Speaker Digital": /usr/local/bin/lumia-volkeys. touch /etc/lumia-novolkeys to disable.
[ -x /usr/local/bin/lumia-volkeys ] && [ ! -e /etc/lumia-novolkeys ] &&
    setsid sh -c 'sleep 15; exec /usr/local/bin/lumia-volkeys' >> /var/log/lumia-volkeys.log 2>&1 &
# Headphone jack (PM8921 GPIO 38) -> ALSA "Output" Speaker/Headphones: /usr/local/bin/lumia-jackd. touch /etc/lumia-nojackd to disable.
[ -x /usr/local/bin/lumia-jackd ] && [ ! -e /etc/lumia-nojackd ] &&
    setsid sh -c "sleep 15; exec /usr/local/bin/lumia-jackd" >/dev/null 2>&1 &

# GUI (lumia-gui: XFCE + x11vnc on USB), started right away, before Wi-Fi. x11vnc also listens on IPv6
# without a password; wlan0 does not exist yet (Riva is started below), so disabling IPv6 for new
# interfaces here keeps VNC off Wi-Fi. touch /etc/lumia-nogui to disable the GUI.
sysctl -q -w net.ipv6.conf.default.disable_ipv6=1; sysctl -q -w net.ipv6.conf.wlan0.disable_ipv6=1 2>/dev/null
[ -x /usr/local/bin/lumia-gui ] && [ ! -e /etc/lumia-nogui ] &&
    (PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin lumia-gui) &
echo "=== $(date) wifi start"
part() { for u in /sys/class/block/mmcblk0p*/uevent; do grep -q "^PARTNAME=$1$" "$u" &&
         echo "/dev/$(sed -n 's/^DEVNAME=//p' "$u")" && return; done; }

# keep the USB route as a low-priority fallback so Wi-Fi becomes the default route
for i in $(seq 1 60); do ip link show usb0 >/dev/null 2>&1 && break; sleep 1; done
ip route del default via 192.168.42.2 dev usb0 2>/dev/null; ip route del default via 192.168.42.2 dev usb0 2>/dev/null
ip route add default via 192.168.42.2 dev usb0 metric 400 2>/dev/null
# Lumia 925: set the clock over USB/Wi-Fi internet. Linux cannot write the Windows-owned RTC;
# lumia-rtctime (top) restores the time from RTC + saved offset, NTP corrects it and saves a new
# offset. Retries for 5 minutes until the network is up.
( for i in $(seq 1 30); do
    ntpd -n -q -p se.pool.ntp.org >/dev/null 2>&1 && { echo "time synced: $(date)"; lumia-rtctime save; break; }
    sleep 10
  done ) &

# Riva firmware is not redistributable: copy it from this phone's own Windows (MainOS, read-only)
FW=/lib/firmware/qcwcnss8960.mbn
if [ ! -s $FW ]; then
    mkdir -p /mnt/mainos
    if mount -t ntfs3 -o ro "$(part MainOS)" /mnt/mainos; then
        cp /mnt/mainos/Windows/System32/qcwcnss8960.mbn $FW && echo "copied Riva firmware from MainOS"
        umount /mnt/mainos
    fi
    [ -s $FW ] || { echo "no Riva firmware ($FW)"; exit 1; }
fi

# Riva does not auto-boot (patched kernel); start it here, after USB/SSH are already up
RP=/sys/class/remoteproc/remoteproc0
[ "$(cat $RP/state 2>/dev/null)" = running ] || echo start > $RP/state
for i in $(seq 1 90); do [ -e /sys/class/net/wlan0 ] && break; sleep 1; done
if [ ! -e /sys/class/net/wlan0 ]; then
    echo "no wlan0 after 90 s"; dmesg | grep -iE "wcnss|riva|wcn36xx|remoteproc|smd|smsm|smem" | tail -30
    exit 1
fi
# The NV carries no MAC address (wlan0 would be 00:00:00:00:00:00): derive a stable, locally
# administered one from the eMMC serial number so every phone gets its own.
SER=$(cat /sys/block/mmcblk0/device/serial 2>/dev/null)
MAC=$(echo "lumia822-wlan-$SER" | md5sum | sed 's/^\(..\)\(..\)\(..\)\(..\)\(..\).*/02:\1:\2:\3:\4:\5/')
ip link set wlan0 address "$MAC"
# Connect: saved networks are in /etc/wpa_supplicant/lumia.conf (managed by the lumia-wifi app);
# a wpa_supplicant.conf dropped in C:\EFIESP\linux\ is merged into it once per change.
# Wi-Fi switched off in the app (/etc/lumia-wifi-off) stays off. Helper: /usr/local/sbin/lumia-wifi-up
lumia-wifi-up import
lumia-wifi-up up

# Watchdog: if the router stops answering 3 checks in a row, reconnect (not while switched off,
# not while not associated - then wpa_supplicant is still looking or no network is known).
FAIL=0
while sleep 60; do
    [ -e /etc/lumia-wifi-off ] && { FAIL=0; continue; }
    pidof wpa_supplicant >/dev/null || { echo "=== $(date) wpa_supplicant gone, restarting"; lumia-wifi-up up; continue; }
    GW=$(ip route show dev wlan0 | sed -n 's/^default via \([0-9.]*\).*/\1/p' | head -1)
    [ -z "$GW" ] && ! iw dev wlan0 link | grep -q '^Connected' && { FAIL=0; continue; }
    if [ -n "$GW" ] && ping -c 2 -W 3 -I wlan0 "$GW" >/dev/null 2>&1; then FAIL=0; continue; fi
    FAIL=$((FAIL + 1))
    if [ $FAIL -ge 3 ]; then echo "=== $(date) no answer from gateway, reconnecting"; lumia-wifi-up up; FAIL=0; fi
done
