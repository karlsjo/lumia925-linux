# Boot time and slim kernel (Lumia 925, 2026-12-01)

Everything here runs in WSL (`wsl -d Ubuntu-24.04 -u root`) unless noted. From Git Bash, prefix calls
with `MSYS_NO_PATHCONV=1` and pass work through script files (quoting through `wsl --` breaks).

## Result

| Step | Before | After |
|---|---|---|
| Firmware + LL11.efi (reset -> kernel start) | ~58 s | ~15 s |
| Kernel -> `/init` | 4.2 s | 0.8 s |
| Kernel -> Xorg | 21.6 s | 5.6 s |
| Kernel -> desktop complete (Onboard up) | 36.6 s | 19.6 s |
| zImage / initramfs | 14.4 MB / 7.1 MB | 9.3 MB (LZ4) / 1.6 MB |
| RAM visible | 841 MB | 856 MB |

Measured with process start times (`/proc/PID/stat` field 22) and, for the firmware part, the
`shutdown.log` reset time vs. kernel start (`date - uptime` after NTP sync).

## What changed and why

* **LL11.efi** paused 1 s per screen line plus 8 s + 2 s + 3 s: ~45 s per boot. Fixed in
  `src/lumia822-linux` branch `lumia925-fast-loader` (`loader/loader.c`, `LOADER_CFLAGS=-DVERBOSE`
  for the old debug build). Build: `build-loader.sh` (needs `loader-tools.sh` once: llvm-mingw
  20260922 in `/opt/llvm-mingw`, apt `osslsigncode`). Old loader on EFIESP as `\LL11.efi.prev`.
* **startx waited 10 s**: `xauth` resolved the hostname `lumia822` over DNS before the network was
  up. Added to `/etc/hosts`.
* **Kernel console**: `loglevel=8 ignore_loglevel keep_bootcon` drew ~400 lines on efifb at ~12 ms
  each. cmdline now `... quiet loglevel=3 ...` (`../phone/mnt/efiesp/linux/cmdline.txt`).
* **start.sh**: CPU1 online after 2 s (was 20); autoscreen/volkeys start 15 s late so touchd/X get
  the CPU; `export PATH` (python daemons started from `/init` had no PATH -> lumia-powerkey crashed
  on `modprobe`).
* **XFCE**: xfce4-power-manager hidden (no upower), Thunar daemon removed from the Failsafe session
  (still D-Bus activated on demand).
* **Slim kernel `7.3.0-lumia925`** (`mkconfig.sh`): only ARCH_QCOM; no PCI/SCSI/ATA/DRM/media/
  ethernet/other Wi-Fi/BT/staging/watchdog/virtio/most filesystems; LZ4; no ftrace. Touch (RMI4),
  evdev, leds-pm8058 and pmic8xxx-pwrkey built in. `HID_RMI` must stay off: it selects `RMI4_F03`,
  which needs `serio`.
* **Small initramfs** (`mk-small-initramfs.sh`, runs on the phone from the unpacked full one):
  busybox, regdump, dropbear, dnsmasq + libs, same `/init`. RAM fallback keeps USB SSH and the
  serial shell, no Wi-Fi. Full one kept as `/root/efiesp-backup/initramfs.gz.full-925`.

## Building the kernel

```sh
rsync of /root/build/linux-7.3 -> /root/slim-src (clean copy: O= builds refuse a dirty tree;
                                  restore-vmlinux-src.sh if vmlinux*.lds.S went missing)
bash mkconfig.sh                  # /root/build-slim/.config from the old config
cd /root/slim-src && make O=/root/build-slim ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- -j12 zImage modules
bash build-modules.sh             # all modules incl. out-of-tree ones, layout extra/ extra/power extra/sound audio/
bash check-drivers.sh             # every driver bound on the phone (bound-drivers.txt) must be built in or staged
```

`showcfg.sh SYM...` and `diffcfg.sh filter.txt` compare old and slim configs.
`config-7.3.0-lumia925` is the deployed config.

## Install and roll back

Install from Linux on the phone (verify sha256 before every copy to EFIESP, `mmcblk0p21`):
modules tar to `/lib/modules/7.3.0-lumia925/`, zImage to `/mnt/efiesp/linux/zImage`.
The old kernel's modules stay in `/lib/modules/7.3.0-lumia` and `lumia-audio-up` uses `$(uname -r)`,
so **rolling back = copying back a zImage**:

* `/root/efiesp-backup/zImage.pre-slim` (original, 3e130f15) - also `zImage-old-lumia` here
* `/root/efiesp-backup/zImage.slim1` + `/root/modules-7.3.0-lumia925.slim1` (slim, touch as modules)

Rebooting into Linux needs Volume Down held; `lumia-shutdown reboot` alone lands in Windows.
