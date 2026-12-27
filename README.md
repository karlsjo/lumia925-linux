# Linux on the Nokia Lumia 925

A 2013 Windows Phone running Alpine Linux with a 7.3 kernel, an XFCE desktop adapted for touch, and
a set of small phone programs written in C.

The model is the RM-892 (Qualcomm MSM8960, 1 GB RAM). The project builds on
[lumia822-linux](https://github.com/msshhp/lumia822-linux) by msshhp, which targets another phone
with the same chip.

This is a hobby project and a working notebook, not a ready-made image.

<img src="docs/lumia925.jpg" width="380" alt="A Nokia Lumia 925 running Alpine Linux, with a penguin on a processor chip as wallpaper">

## What works

| Part | Status |
|---|---|
| Display | Framebuffer set up by the firmware, no GPU acceleration |
| Touch and capacitive keys | Multi-touch, one-finger scrolling with inertia, key LEDs |
| Wi-Fi | Yes, with a settings app. WireGuard modules available |
| Both CPU cores | Yes |
| Speaker and headphones | Stereo, own ALSA driver (`audio/lumia-audio.c`), automatic jack switching |
| Buttons | Power and volume keys |
| Battery meter | Coulomb counting with the PMIC |
| Sleep | CPU power collapse and suspend to idle |
| Modem | Both modem cores boot and answer over QMI. No calls or mobile data |
| GPS | The engine runs and gives a rough position. No precise fix recorded yet |

A modem crash resets the whole phone, and a few unexplained reboots have been seen.

## Some numbers

| | Before | After |
|---|---|---|
| Kernel start to finished desktop | 36.6 s | 19.6 s |
| Firmware and boot loader | about 58 s | about 15 s |
| Idle current, screen off | 290 mA | 133 mA |
| Suspended | - | about 51 mA |
| Time to open one of the phone apps | about 4.5 s (Python, GTK) | about 0.4 s (C) |

How they were measured is described in [`kernel-slim/`](kernel-slim/README.md),
[`power/`](power/README.md) and [`c/`](c/README.md).

## Before you try this

- **You can brick the phone.** The boot chain, partitions and power chip are all involved. Back up
  your own partitions first. There is no warranty.
- **There is no password on the USB side.** The USB serial console gives a root shell, and VNC on
  the USB address has no password. Anyone with a cable has full access. Both are meant for
  development.
- **Never run `power/mmccgate.py`.** It hangs the chip and is kept only as a record.
- **Nothing proprietary is included.** Firmware and Windows drivers are not, and have never been,
  part of this repository. Copy the firmware from your own phone.
- Several scripts contain paths and addresses from my own setup. Adjust them to yours.

## Finding your way around

| Directory | What |
|---|---|
| `c/` | The phone programs: Wi-Fi, app switcher, map, media client, input and power daemons |
| `kernel-slim/` | Slim kernel config, build scripts, boot-time work |
| `power/` | Battery measurements, sleep, PMIC and clock tools |
| `audio/` | Speaker and headphone driver (WCD9310 over SLIMbus) |
| `modem/` | Modem boot module, QRTR patches, GPS and QMI tests |
| `touch/` | Device tree fragments, kernel patches, SLIMbus controller |
| `wifi/` | Wi-Fi scripts and the first version of the settings app |
| `gui/` | Desktop setup, theme, on-screen keyboard, VNC, earlier Python programs |
| `phone/` | Snapshot of the phone's own configuration and boot scripts |
| `re/` | Reverse engineering scripts for the phone's Windows drivers |
| `tools/` | Hardware probes and test modules |
| `cpuidle/` | CPU sleep patches |
| `crashlog/` | Streams the kernel log from the phone to a PC |
| `*.ps1` | Windows helpers: boot entry, USB internet sharing, USB monitor |
| `wpinternals-busname-fix.patch` | Fix for "failed to switch to emergency flash mode" in WPinternals |

[`power/SLEEP-RE.md`](power/SLEEP-RE.md) is a good place to start reading. It describes how the
phone's Windows driver puts the CPU to sleep, and how the same settings more than halved the idle
current in Linux. The `re/` scripts need driver files copied from your own phone.

To boot Linux, power on with **Volume Down** held. Then connect with `ssh root@192.168.42.1` over
USB, or use the phone's Wi-Fi address.

## License

Copyright (c) 2026 Karl Sjökvist.

Unless a file says otherwise, everything in this repository is licensed under the
**GNU General Public License v2.0 only** (`GPL-2.0-only`), see [`LICENSE`](LICENSE). The kernel
modules carry `SPDX-License-Identifier: GPL-2.0` headers.

Third-party code:

- **[lumia822-linux](https://github.com/msshhp/lumia822-linux)** by msshhp, MIT license
  ([`LICENSES/MIT-lumia822-linux.txt`](LICENSES/MIT-lumia822-linux.txt)). This project is built on
  its kernel patches, config, UEFI loader and rootfs. `phone/init` and `phone/etc/local.d/start.sh`
  are modified versions of its `rootfs/init` and `rootfs/wifi-start.sh` and remain under the MIT
  license.
- `touch/qcom-ctrl.c.v6.6` is taken from the Linux kernel (`GPL-2.0`), with its original header.
- `wpinternals-busname-fix.patch` is a patch for
  [WPinternals](https://github.com/ReneLergner/WPinternals) (MIT license, Rene Lergner).

- Map data in `lumia-map` comes from [OpenStreetMap](https://www.openstreetmap.org/copyright)
  contributors and is downloaded at run time.

No firmware, FFU images, bootloaders or Windows drivers are included. Get them from your own device.
