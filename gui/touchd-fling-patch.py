#!/usr/bin/python3
# lumia-touchd: one-finger scrolling with inertia (phone-like). Needs the smooth scroll device from
# touchd-hires-patch.py.
#   tap                         -> click (pressed and released when the finger lifts)
#   drag with one finger        -> smooth scroll; the content follows the finger
#   lift while moving           -> the content keeps gliding and slows down (fling); a touch stops it
#   hold still LONGPRESS, drag  -> ordinary pointer drag (select text, sliders, move windows)
#   two fingers                 -> scroll as before (also with fling)
# touch /etc/lumia-touch-noflingscroll for the old one-finger pointer behaviour.
import sys
p = sys.argv[1] if len(sys.argv) > 1 else "/usr/local/bin/lumia-touchd"
s = open(p).read()
if "FLING_TAU" in s:
    print("already patched"); sys.exit(0)

s = s.replace("import time\n", "import math\nimport time\n", 1)
s = s.replace('SCROLL_STEP = 80      # px of two-finger movement per wheel click (48 felt too fast in Firefox)\n',
              'SCROLL_STEP = 80      # px of two-finger movement per wheel click (48 felt too fast in Firefox)\n'
              'ONE_FINGER_FLAG = "/etc/lumia-touch-noflingscroll"   # exists: one finger = pointer as before\n'
              'LONGPRESS = 0.40      # s holding still before a one-finger drag becomes a pointer drag\n'
              'FLING_MIN_V = 250.0   # px/s finger speed at lift-off that starts a fling\n'
              'FLING_STOP_V = 40.0   # px/s below which the fling stops\n'
              'FLING_TAU = 0.40      # s, exponential slow-down of the fling\n'
              'FLING_TICK = 0.016    # s between fling steps\n'
              'VEL_WINDOW = 0.10     # s of movement used for the lift-off speed\n', 1)

# ---- state ----
old = """    acc = [0.0, 0.0]    # two-finger movement not yet turned into wheel clicks
    last_c = None       # last two-finger centroid
"""
new = """    acc = [0.0, 0.0]    # two-finger movement not yet turned into wheel clicks
    last_c = None       # last two-finger centroid
    one_finger = sw is not None and not os.path.exists(ONE_FINGER_FLAG)
    hold = LONGPRESS if one_finger else PRESS_DELAY   # pending -> pointer press after this
    last_p = None       # last one-finger position while drag-scrolling
    samples = []        # (t, x, y) of the scrolling finger / centroid, for the lift-off speed
    fling = None        # [vx, vy, last_t] while the content glides on after a lift-off
"""
assert old in s, "state"
s = s.replace(old, new, 1)

# ---- frame(): replace the whole function ----
a = s.index("    def frame():\n")
b = s.index("    light = KeyLight()\n")
frame = '''    def sample(x, y):
        t = time.monotonic()
        samples.append((t, x, y))
        while len(samples) > 2 and samples[0][0] < t - VEL_WINDOW:
            samples.pop(0)

    def start_fling():
        nonlocal fling
        fling = None
        if sw is None or len(samples) < 2:
            return
        (t0, x0, y0), (t1, x1, y1) = samples[0], samples[-1]
        if t1 - t0 < 0.02 or time.monotonic() - t1 > 0.05:   # too short, or finger had stopped
            return
        vx, vy = (x1 - x0) / (t1 - t0), (y1 - y0) / (t1 - t0)
        if math.hypot(vx, vy) >= FLING_MIN_V:
            fling = [vx, vy, time.monotonic()]

    def fling_step():
        nonlocal fling
        now = time.monotonic()
        vx, vy, t = fling
        dt = now - t
        smooth_scroll((vx * dt, vy * dt))
        k = math.exp(-dt / FLING_TAU)
        vx, vy = vx * k, vy * k
        fling = [vx, vy, now] if math.hypot(vx, vy) >= FLING_STOP_V else None

    def frame():
        nonlocal mode, pending_since, start, last_c, last_p, fling
        fingers = list(slots.values())
        n = len(fingers)
        if n and fling is not None:
            fling = None                 # a touch stops the glide
        if n == 0:
            if mode == "pending":        # quick tap: press and release now
                press(True); ui.syn()
            elif mode in ("drag", "scroll"):
                start_fling()
            press(False)
            mode, last_c, last_p = "idle", None, None
            acc[0] = acc[1] = 0.0
            samples.clear()
        elif n == 1 and mode in ("idle", "pending", "pointer", "drag"):
            x, y = fingers[0]
            if mode == "idle":
                emit_pos(x, y)           # the widget under the finger gets the click / scroll
                mode, pending_since, start = "pending", time.monotonic(), (x, y)
                samples.clear(); sample(x, y)
            elif mode == "pending" and (abs(x - start[0]) > MOVE_SLOP or abs(y - start[1]) > MOVE_SLOP):
                if one_finger:
                    mode, last_p = "drag", (x, y)
                    hires[0] = hires[1] = 0.0
                    notch[0] = notch[1] = 0
                    smooth_scroll((x - start[0], y - start[1]))
                    sample(x, y)
                else:
                    emit_pos(x, y)
                    mode = "pointer"
                    press(True)
            elif mode == "drag":
                smooth_scroll((x - last_p[0], y - last_p[1]))
                last_p = (x, y)
                sample(x, y)
            elif mode == "pointer":
                emit_pos(x, y)
        elif n >= 2:
            cx = sum(f[0] for f in fingers) / n
            cy = sum(f[1] for f in fingers) / n
            if mode != "scroll":
                press(False)             # no click/selection from the first finger
                mode, last_c = "scroll", (cx, cy)
                acc[0] = acc[1] = 0.0
                hires[0] = hires[1] = 0.0
                notch[0] = notch[1] = 0
                samples.clear()
                if last_p is None:
                    emit_pos(int(cx), int(cy))   # scroll the widget under the fingers
                last_p = None
            else:
                acc[0] += cx - last_c[0]
                acc[1] += cy - last_c[1]
                last_c = (cx, cy)
                sample(cx, cy)
                # fingers move up (dy < 0) -> content moves up -> scroll down (wheel -1)
                if sw is not None:
                    smooth_scroll(acc)
                    acc[0] = acc[1] = 0.0
                while acc[1] >= SCROLL_STEP:
                    ui.write(e.EV_REL, e.REL_WHEEL, 1); acc[1] -= SCROLL_STEP
                while acc[1] <= -SCROLL_STEP:
                    ui.write(e.EV_REL, e.REL_WHEEL, -1); acc[1] += SCROLL_STEP
                while acc[0] >= SCROLL_STEP:
                    ui.write(e.EV_REL, e.REL_HWHEEL, -1); acc[0] -= SCROLL_STEP
                while acc[0] <= -SCROLL_STEP:
                    ui.write(e.EV_REL, e.REL_HWHEEL, 1); acc[0] += SCROLL_STEP
        # n == 1 after a scroll: stay in scroll mode until every finger is up
        ui.syn()

'''
s = s[:a] + frame + s[b:]

# ---- check_screen: stop a fling ----
old = """    def check_screen():
        nonlocal screen_off, mode, last_c
        off = os.path.exists(SCREEN_OFF_FLAG)
        if off and not screen_off:
            press(False)
            mode, last_c = "idle", None"""
new = """    def check_screen():
        nonlocal screen_off, mode, last_c, fling
        off = os.path.exists(SCREEN_OFF_FLAG)
        if off and not screen_off:
            press(False)
            fling = None
            mode, last_c = "idle", None"""
assert old in s, "check_screen"
s = s.replace(old, new, 1)

# ---- main loop: deadlines + timeouts ----
old = """            if mode == "pending":
                deadlines.append(pending_since + PRESS_DELAY)
"""
new = """            if mode == "pending":
                deadlines.append(pending_since + hold)
            if fling is not None:
                deadlines.append(fling[2] + FLING_TICK)
"""
assert old in s, "deadlines"
s = s.replace(old, new, 1)

old = """            if real.fd not in r:
                if mode == "pending" and time.monotonic() >= pending_since + PRESS_DELAY:
                    mode = "pointer"     # no second finger came: it is a press
                    press(True); ui.syn()
"""
new = """            if fling is not None and time.monotonic() >= fling[2] + FLING_TICK and not screen_off:
                fling_step()
            if real.fd not in r:
                if mode == "pending" and time.monotonic() >= pending_since + hold:
                    mode = "pointer"     # held still (long press) / no second finger came: a press
                    press(True); ui.syn()
"""
assert old in s, "timeout block"
s = s.replace(old, new, 1)

s = s.replace("# Lumia 925: touchscreen -> X pointer translator with two-finger scrolling.\n",
              "# Lumia 925: touchscreen -> X pointer translator with one- and two-finger scrolling (with inertia).\n"
              "# One finger: tap = click, drag = scroll + fling, hold LONGPRESS then drag = pointer drag\n"
              "# (see touchd-fling-patch.py; touch /etc/lumia-touch-noflingscroll for the old pointer behaviour).\n", 1)
open(p, "w").write(s)
print("patched")
