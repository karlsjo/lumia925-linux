#!/usr/bin/python3
# Smooth scrolling, GUI side: lumia-gui links /dev/input/lumia-scroll to lumia-touchd's scroll device
# and exports MOZ_USE_XINPUT2=1; Xorg reads the device with xf86-input-libinput (XI2 smooth scroll).
import sys
gui = "/usr/local/bin/lumia-gui"
xconf = "/etc/X11/xorg.conf.d/10-lumia-fbdev.conf"

s = open(gui).read()
if "lumia-scroll" not in s:
    old = """if [ -n "$TS" ]; then ln -sf $TS /dev/input/touchscreen; else echo "no touchscreen found (continuing, VNC only)"; fi
"""
    assert old in s, "lumia-gui anchor"
    s = s.replace(old, old + """# smooth scrolling: lumia-touchd's high-resolution wheel device, read by Xorg through libinput
SC=$(awk '/^N: Name="Lumia scroll/{f=1} f && /^H: Handlers=/{match($0,/event[0-9]+/); print substr($0,RSTART,RLENGTH); exit}' \\
    /proc/bus/input/devices)
if [ -n "$SC" ]; then ln -sf $SC /dev/input/lumia-scroll; else rm -f /dev/input/lumia-scroll; fi
""", 1)
    old = "export GNOME_ACCESSIBILITY=1\n"
    assert old in s, "lumia-gui env anchor"
    s = s.replace(old, old + "# Firefox: use XInput2 so the smooth (high-resolution) scroll events are used instead of wheel clicks\nexport MOZ_USE_XINPUT2=1\n", 1)
    open(gui, "w").write(s)
    print("lumia-gui patched")

x = open(xconf).read()
if "lumia-scroll" not in x:
    old = """Section "ServerLayout"
    Identifier  "lumia"
    Screen      "screen"
    InputDevice "touchscreen" "CorePointer"
EndSection"""
    assert old in x, "xorg layout anchor"
    x = x.replace(old, """# Two-finger scrolling from lumia-touchd as high-resolution wheel events on a separate device. libinput
# (not evdev) turns them into XI2 smooth scrolling, so GTK3 and Firefox scroll pixel by pixel.
# No such device (touch /etc/lumia-touch-legacywheel): Xorg just skips this entry.
Section "InputDevice"
    Identifier "scroll"
    Driver     "libinput"
    Option     "Device" "/dev/input/lumia-scroll"
EndSection

Section "ServerLayout"
    Identifier  "lumia"
    Screen      "screen"
    InputDevice "touchscreen" "CorePointer"
    InputDevice "scroll" "SendCoreEvents"
EndSection""", 1)
    open(xconf, "w").write(x)
    print("xorg conf patched")
