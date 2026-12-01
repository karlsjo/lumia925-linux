# Lumia 925 startup chime (original): rising C major arpeggio C5-E5-G5-C6 with a soft bell timbre,
# the last note ringing out over a quiet C-major chord. 48 kHz, S16, mono (the speaker is mono).
import math, struct, wave, sys

RATE = 48000
out = sys.argv[1] if len(sys.argv) > 1 else "sounds/lumia-startup.wav"

def bell(freq, start, dur, amp):
    """(start sample, samples) of a bell-like tone: harmonics with their own exponential decays"""
    partials = [(1.0, 1.0, 1.6), (2.0, 0.35, 2.6), (3.0, 0.12, 4.0), (4.2, 0.05, 6.0)]
    n = int(dur * RATE)
    s = [0.0] * n
    for i in range(n):
        t = i / RATE
        env = min(1.0, t / 0.006)                         # 6 ms attack, no click
        v = 0.0
        for mult, a, decay in partials:
            v += a * math.exp(-decay * t) * math.sin(2 * math.pi * freq * mult * t)
        s[i] = amp * env * v
    return int(start * RATE), s

notes = [  # (Hz, start s, duration s, amplitude)
    (523.25, 0.00, 1.2, 0.55),   # C5
    (659.26, 0.16, 1.2, 0.50),   # E5
    (783.99, 0.32, 1.4, 0.50),   # G5
    (1046.50, 0.52, 2.0, 0.60),  # C6, rings out
    (261.63, 0.52, 2.0, 0.25),   # C4 underneath for warmth
    (392.00, 0.52, 2.0, 0.15),   # G4
]
total = int(2.6 * RATE)
mix = [0.0] * total
for f, st, d, a in notes:
    o, s = bell(f, st, d, a)
    for i, v in enumerate(s):
        if o + i < total:
            mix[o + i] += v
# fade the last 0.3 s, normalize to -6 dBFS
fade = int(0.3 * RATE)
for i in range(fade):
    mix[total - fade + i] *= 1 - i / fade
peak = max(abs(v) for v in mix)
g = 0.5 / peak
with wave.open(out, "wb") as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(RATE)
    w.writeframes(b"".join(struct.pack("<h", int(v * g * 32767)) for v in mix))
print(out, total / RATE, "s")
