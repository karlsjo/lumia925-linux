#!/usr/bin/python3
# lumia-gui: libinput needs (1) a udev database entry for the scroll device (no udevd here) and
# (2) the real event node in the Xorg "scroll" section: xf86-input-libinput's open_restricted() matches
# the path libinput opens (the real /dev/input/eventN) literally against the Device option.
p = "/usr/local/bin/lumia-gui"
s = open(p).read()
old = '" > /run/udev/data/c$(cat /sys/class/input/$SC/dev)\n'   # end of the (multi-line) printf
assert old in s, "udev db line"
if "real node" not in s:
    new = old + '''    # xf86-input-libinput matches the node libinput opens (the real eventN, not the symlink) literally
    # against the Device option: put the current node into the "scroll" section of the Xorg config
    sed -i "/Identifier \\"scroll\\"/,/EndSection/s#Option     \\"Device\\" \\".*\\"#Option     \\"Device\\" \\"/dev/input/$SC\\"#" \\
        /etc/X11/xorg.conf.d/10-lumia-fbdev.conf
'''
    s = s.replace(old, new, 1)
    open(p, "w").write(s)
print("ok")
