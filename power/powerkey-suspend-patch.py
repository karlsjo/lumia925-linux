#!/usr/bin/python3
# Add "short press screen-off -> suspend" to /usr/local/bin/lumia-powerkey (runs on the phone).
import sys
p = sys.argv[1] if len(sys.argv) > 1 else "/usr/local/bin/lumia-powerkey"
s = open(p).read()
if "lumia-nosuspend" in s:
    print("already patched"); sys.exit(0)

s = s.replace(
    "#   SIGUSR2          -> screen off (sent by lumia-autoscreen when the X screensaver timer fires = idle)\n",
    "#   SIGUSR2          -> screen off (sent by lumia-autoscreen when the X screensaver timer fires = idle)\n"
    "#   A short press that turns the screen off also suspends the phone (s2idle, ~51 mA; Wi-Fi/SSH are\n"
    "#   unreachable while suspended); the next press wakes it and turns the screen on. If something else\n"
    "#   wakes it (RTC alarm) while the screen is off, it suspends again after RESUSPEND_S. Idle screen-off\n"
    "#   (SIGUSR2) does not suspend. touch /etc/lumia-nosuspend to disable suspending.\n", 1)
s = s.replace("REBLANK_S = 10.0",
              "REBLANK_S = 10.0\nSUSPEND_DELAY_S = 1.0  # let the panel sleep and X blank first\nRESUSPEND_S = 5.0", 1)

helper = '''
def suspend():
    """Suspend to RAM (blocks until woken). Returns True if the kernel suspended."""
    if os.path.exists("/etc/lumia-nosuspend"):
        return False
    time.sleep(SUSPEND_DELAY_S)
    log("suspend")
    try:
        with open("/sys/power/state", "w") as f:
            f.write("mem")
    except OSError as e:
        log("suspend failed: %s" % e)
        return False
    log("resumed")
    return True

'''
s = s.replace("\ndef main():", helper + "\ndef main():", 1)
s = s.replace("    next_reblank = None\n    # SIGUSR2", "    next_reblank = None\n    resuspend_at = None\n    # SIGUSR2", 1)
s = s.replace("        if next_reblank is not None:\n            deadlines.append(next_reblank)\n",
              "        if next_reblank is not None:\n            deadlines.append(next_reblank)\n"
              "        if resuspend_at is not None:\n            deadlines.append(resuspend_at)\n", 1)

old = """                    if held < HOLD_S:
                        off = not os.path.exists(SCREEN_OFF_FLAG)
                        set_screen(off)
                        next_reblank = now + REBLANK_S if off else None
"""
new = old + """                        resuspend_at = None
                        if off and suspend():
                            # woken: a power key press arrives as an event and turns the screen on;
                            # anything else (RTC) leaves it off -> suspend again in RESUSPEND_S
                            resuspend_at = time.monotonic() + RESUSPEND_S
"""
assert old in s, "short press block"
s = s.replace(old, new, 1)

old = "        if next_reblank is not None and now >= next_reblank:\n"
new = """        if resuspend_at is not None and now >= resuspend_at:
            resuspend_at = None
            if os.path.exists(SCREEN_OFF_FLAG) and pressed_at is None and suspend():
                resuspend_at = time.monotonic() + RESUSPEND_S
""" + old
assert old in s, "reblank block"
s = s.replace(old, new, 1)
open(p, "w").write(s)
print("patched")
