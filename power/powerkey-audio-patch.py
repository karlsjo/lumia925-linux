#!/usr/bin/python3
# lumia-powerkey: do not suspend while audio plays (music with the screen off). Applies on top of
# powerkey-suspend-patch.py. Screen off + audio -> check every AUDIO_POLL_S; suspend once playback has
# been quiet for QUIET_S.
import sys
p = sys.argv[1] if len(sys.argv) > 1 else "/usr/local/bin/lumia-powerkey"
s = open(p).read()
if "def audio_playing" in s:
    print("already patched"); sys.exit(0)
assert "def suspend():" in s, "needs powerkey-suspend-patch.py first"

s = s.replace(
    "#   (SIGUSR2) does not suspend. touch /etc/lumia-nosuspend to disable suspending.\n",
    "#   (SIGUSR2) does not suspend. touch /etc/lumia-nosuspend to disable suspending.\n"
    "#   While audio plays (an ALSA playback stream RUNNING/DRAINING) the phone stays awake with the screen\n"
    "#   off (music); it suspends once playback has been quiet for QUIET_S.\n", 1)
s = s.replace("RESUSPEND_S = 5.0", "RESUSPEND_S = 5.0\nAUDIO_POLL_S = 10.0\nQUIET_S = 30.0\nlast_audio = 0.0   # monotonic time audio was last seen playing", 1)

helpers = '''
def audio_playing():
    """True if any ALSA playback substream is running (or draining its last buffer)."""
    import glob
    for st in glob.glob("/proc/asound/card*/pcm*p/sub*/status"):
        try:
            with open(st) as f:
                first = f.readline()
        except OSError:
            continue
        if first.startswith("state:") and first.split()[1] in ("RUNNING", "DRAINING"):
            return True
    return False


def try_suspend():
    """Screen is off: suspend unless audio plays or played less than QUIET_S ago.
    Returns the seconds until the next check, or None."""
    global last_audio
    if os.path.exists("/etc/lumia-nosuspend"):
        return None
    now = time.monotonic()
    if audio_playing():
        if now - last_audio > AUDIO_POLL_S * 1.5:
            log("audio playing: screen off, staying awake")
        last_audio = now
        return AUDIO_POLL_S
    if last_audio and now - last_audio < QUIET_S:
        return AUDIO_POLL_S
    return RESUSPEND_S if suspend() else None

'''
s = s.replace("\ndef main():", helpers + "\ndef main():", 1)

old = """                        resuspend_at = None
                        if off and suspend():
                            # woken: a power key press arrives as an event and turns the screen on;
                            # anything else (RTC) leaves it off -> suspend again in RESUSPEND_S
                            resuspend_at = time.monotonic() + RESUSPEND_S
"""
new = """                        resuspend_at = None
                        if off:
                            # after a wake-up a power key press arrives as an event and turns the screen
                            # on; anything else (RTC, audio) is re-checked via resuspend_at
                            d = try_suspend()
                            resuspend_at = time.monotonic() + d if d else None
"""
assert old in s, "short press block"
s = s.replace(old, new, 1)

old = """            if os.path.exists(SCREEN_OFF_FLAG) and pressed_at is None and suspend():
                resuspend_at = time.monotonic() + RESUSPEND_S
"""
new = """            if os.path.exists(SCREEN_OFF_FLAG) and pressed_at is None:
                d = try_suspend()
                resuspend_at = time.monotonic() + d if d else None
"""
assert old in s, "resuspend block"
s = s.replace(old, new, 1)
open(p, "w").write(s)
print("patched")
