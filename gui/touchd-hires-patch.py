#!/usr/bin/python3
# lumia-touchd: smooth two-finger scrolling. Scroll events go to a second uinput device
# ("Lumia scroll (lumia-touchd)") as high-resolution wheel events (REL_WHEEL_HI_RES, 120 = one
# classic notch = SCROLL_STEP px of finger movement) emitted for every finger move, plus the classic
# notches. Xorg reads that device with xf86-input-libinput, which turns them into XI2 smooth
# scrolling (GTK3 and Firefox with MOZ_USE_XINPUT2=1 scroll pixel by pixel instead of 80 px jumps).
# touch /etc/lumia-touch-legacywheel for the old behaviour (wheel notches on the pointer device).
import sys
p = sys.argv[1] if len(sys.argv) > 1 else "/usr/local/bin/lumia-touchd"
s = open(p).read()
if "SCROLL_NAME" in s:
    print("already patched"); sys.exit(0)

s = s.replace('NAME = "Lumia touch (lumia-touchd)"\n',
              'NAME = "Lumia touch (lumia-touchd)"\nSCROLL_NAME = "Lumia scroll (lumia-touchd)"   # smooth wheel device, read by libinput\n'
              'LEGACY_WHEEL_FLAG = "/etc/lumia-touch-legacywheel"\n'
              'REL_WHEEL_HI_RES = getattr(e, "REL_WHEEL_HI_RES", 0x0b)\nREL_HWHEEL_HI_RES = getattr(e, "REL_HWHEEL_HI_RES", 0x0c)\n', 1)

s = s.replace("#   two fingers  -> scroll wheel (REL_WHEEL / REL_HWHEEL), no button press; the content follows the\n",
              "#   two fingers  -> smooth scrolling on a second device (high-resolution wheel, see SCROLL_NAME), no\n"
              "#                   button press; the content follows the\n", 1)

old = """    ui = UInput(caps, name=NAME, input_props=[e.INPUT_PROP_DIRECT])
"""
new = """    ui = UInput(caps, name=NAME, input_props=[e.INPUT_PROP_DIRECT])
    legacy = os.path.exists(LEGACY_WHEEL_FLAG)
    # REL_X/REL_Y/BTN_LEFT are never sent; libinput only accepts a pointer-like device
    sw = None if legacy else UInput({e.EV_KEY: [e.BTN_LEFT],
                                     e.EV_REL: [e.REL_X, e.REL_Y, e.REL_WHEEL, e.REL_HWHEEL,
                                                REL_WHEEL_HI_RES, REL_HWHEEL_HI_RES]}, name=SCROLL_NAME)
    hires = [0.0, 0.0]   # fractional high-resolution units not sent yet (h, v)
    notch = [0, 0]       # high-resolution units sent since the last classic notch (h, v)
"""
assert old in s
s = s.replace(old, new, 1)

old = """                # fingers move up (dy < 0) -> content moves up -> scroll down (wheel -1)
                while acc[1] >= SCROLL_STEP:"""
new = """                # fingers move up (dy < 0) -> content moves up -> scroll down (wheel -1)
                if sw is not None:
                    smooth_scroll(acc)
                    acc[0] = acc[1] = 0.0
                while acc[1] >= SCROLL_STEP:"""
assert old in s
s = s.replace(old, new, 1)

old = """    def press(on):"""
new = """    def smooth_scroll(d):
        # d = finger movement (x, y) in px; 120 high-resolution units per SCROLL_STEP px
        for i, (hr, legacy_code, sign) in enumerate(((REL_HWHEEL_HI_RES, e.REL_HWHEEL, -1),
                                                     (REL_WHEEL_HI_RES, e.REL_WHEEL, 1))):
            hires[i] += sign * d[i] * 120.0 / SCROLL_STEP
            v = int(hires[i])
            if not v:
                continue
            hires[i] -= v
            sw.write(e.EV_REL, hr, v)
            notch[i] += v
            while abs(notch[i]) >= 120:
                step = 1 if notch[i] > 0 else -1
                sw.write(e.EV_REL, legacy_code, step)
                notch[i] -= step * 120
        sw.syn()

    def press(on):"""
assert old in s
s = s.replace(old, new, 1)

# reset the fractional state when a scroll gesture starts
old = """                mode, last_c = "scroll", (cx, cy)
                acc[0] = acc[1] = 0.0"""
new = """                mode, last_c = "scroll", (cx, cy)
                acc[0] = acc[1] = 0.0
                hires[0] = hires[1] = 0.0
                notch[0] = notch[1] = 0"""
assert old in s
s = s.replace(old, new, 1)

s = s.replace("""        ui.close()


if __name__""", """        ui.close()
        if sw is not None:
            sw.close()


if __name__""", 1)
open(p, "w").write(s)
print("patched")
