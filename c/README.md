# Lumia 925 programs in C

All of our own phone programs that used to be Python are C now (2026-12-06). Python + GTK took ~4.5 s to
open a window on the 918 MHz Krait and the daemons held 7-70 MB of RAM each; the C versions open in
~0.4 s and the daemons use ~0.5-1.5 MB.

| Program | Kind | Replaces |
|---|---|---|
| lumia-wifi | GUI (lui) | Wi-Fi settings, Python + GTK |
| lumia-switcher | GUI (lui) | app switcher, Python + GTK + Wnck (was resident, 53 MB) |
| lumia-emby | GUI (lui) | Emby client, Python + GTK |
| lumia-map | GUI (lui) | new (2026-12-08): OpenStreetMap map + GPS via QMI LOC over QRTR (needs the modem running) |
| lumia-maximize | X daemon | Python + Wnck (50 MB) |
| lumia-touchd | input daemon | Python + evdev |
| lumia-powerkey | input daemon | Python + evdev |
| lumia-volkeys | input daemon | Python + evdev + amixer |
| lumia-autoscreen | X daemon | Python + ctypes |
| lumia-prio | X/cgroup daemon | Python + ctypes |
| lumia-gauge | battery daemon | Python |

`lui.c` / `lui.h` (lumia-ui) is the small immediate-mode UI layer for the GUI apps: Xlib + XInput2 +
Cairo + Pango + librsvg, no GTK. Taps, smooth scrolling from lumia-touchd (120 hi-res units = 80 px),
text fields that pop up Onboard over D-Bus, icons from the icon theme, timers, child processes,
work posted from threads. Measured: exec -> first frame ~0.4 s (GTK3 alone needs ~2.4 s).

Build and install: `bash c/deploy.sh` (builds natively on the phone; needs the -dev packages:
gtk+3.0-dev librsvg-dev json-glib-dev curl-dev alsa-lib-dev libxscrnsaver-dev). The Python versions
are kept on the phone in /usr/local/lib/lumia-py; `c/rollback-python.sh` (run on the phone) puts them
back. The Python sources stay in gui/, power/ and audio/ as reference.
