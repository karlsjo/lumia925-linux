# Linux on the Nokia Lumia 925 (RM-892, MSM8960)

Work directory for running Linux (Alpine, kernel 7.3) on a Lumia 925, based on
[lumia822-linux](https://github.com/msshhp/lumia822-linux) (same SoC; local clone in `src/`, not
versioned here). Only scripts, sources, patches and notes are in git; firmware, FFUs, Windows
drivers, builds and logs are ignored on purpose (see `.gitignore`).

| Directory | What |
|---|---|
| `kernel-slim/` | Slim kernel `7.3.0-lumia925`, module build, boot-time work, LL11.efi build - see its README |
| `power/` | Battery measurements, PMIC/clock tools, findings - see its README |
| `phone/` | Snapshot of the phone's own config/scripts (`start.sh`, `/init`, `lumia-*` daemons, cmdline) |
| `gui/` | XFCE phone UI: lumia-gui, touch daemon, on-screen keyboard, VNC |
| `audio/` | Speaker driver `lumia-audio.c` (WCD9310 over SLIMbus), bring-up script, startup chime generator |
| `touch/` | DT fragments (touch, key LEDs, audio), kernel patches, revived SLIMbus controller |
| `tools/` | Hardware probes and test modules (ADSP, SLIMbus, Tabla, PMIC, SMD table, VNC tool) |
| `re/` | Scripts used to reverse-engineer the Windows audio drivers |
| `cpuidle/` | Untested SPM cpuidle patch (not deployed) |
| `crashlog/` | `kmsg-stream.sh`: live kernel log from the phone to the PC |
| `*.ps1` | Windows helpers: BCD entry for the Linux loader, USB internet sharing, USB monitor |
| `wpinternals-busname-fix.patch` | WPinternals fix for the "failed to switch to emergency flash mode" error |

Booting Linux: power on (or reboot) with **Volume Down** held. SSH: `root@192.168.42.1` (USB) or the
phone's Wi-Fi address.
