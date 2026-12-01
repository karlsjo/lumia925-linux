# Lumia 925 startup chime v3 (v2 shortened: 20 % faster, shorter ring-out) (original composition): bell melody over a soft pad progression C - F - G - C,
# ending on a sparkling C major chord that rings out. 48 kHz, S16, mono (the speaker is mono).
#   python make-startup-sound.py [out.wav]
import math, struct, wave, sys

RATE = 48000
TOTAL = 2.6
S = 0.8                                   # time scale of all note starts/lengths
out = sys.argv[1] if len(sys.argv) > 1 else "sounds/lumia-startup.wav"
N = int(TOTAL * RATE)
mix = [0.0] * N

BELL = [(1.0, 1.0, 1.8), (2.0, 0.35, 2.8), (3.0, 0.12, 4.5), (4.2, 0.05, 7.0)]   # (mult, amp, decay/s)
PAD = [(1.0, 1.0, 0.9), (2.0, 0.25, 1.4), (3.0, 0.06, 2.0)]

def note(name):
    names = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}
    return 440.0 * 2 ** ((names[name[0]] + 12 * (int(name[1]) + 1) - 69) / 12)

def add(freq, start, dur, amp, partials, attack, detune=0.0):
    o, n = int(start * RATE), int(dur * RATE)
    rel = int(0.08 * RATE)                                # short release at the note end, no clicks
    for k in ([0.0] if not detune else [-detune, detune]):
        f = freq * (1 + k)
        a0 = amp / (1 if not detune else 2)
        for i in range(min(n, N - o)):
            t = i / RATE
            env = min(1.0, t / attack) * (min(1.0, (n - i) / rel))
            v = 0.0
            for mult, a, decay in partials:
                v += a * math.exp(-decay * t) * math.sin(2 * math.pi * f * mult * t)
            mix[o + i] += a0 * env * v

def pad(chord, start, dur, amp=0.16):
    for nm in chord:
        add(note(nm), start * S, min(dur * S, TOTAL - start * S), amp, PAD, 0.05, detune=0.0025)   # slow attack + slight chorus

def bell(nm, start, dur=1.4, amp=0.5):
    add(note(nm), start * S, min(dur * S, TOTAL - start * S), amp, BELL, 0.005)

# harmony
pad(["C3", "E4", "G4"], 0.00, 0.75)
pad(["F3", "A4", "C5"], 0.55, 0.65)
pad(["G3", "B4", "D5"], 1.05, 0.65)
pad(["C3", "G3", "E4", "C5"], 1.55, 2.15, amp=0.18)
# melody
for nm, st, a in [("E5", 0.00, 0.45), ("G5", 0.15, 0.45), ("C6", 0.30, 0.50),
                  ("A5", 0.55, 0.42), ("C6", 0.70, 0.45), ("F6", 0.85, 0.40),
                  ("D6", 1.05, 0.45), ("B5", 1.20, 0.40), ("G5", 1.35, 0.38)]:
    bell(nm, st, 1.0, a)
# resolution: C6 then a quick sparkle up the chord, ringing out
bell("C6", 1.55, 2.15, 0.60)
bell("E6", 1.70, 2.0, 0.30)
bell("G6", 1.82, 1.85, 0.25)
bell("C7", 1.94, 1.75, 0.18)

fade = int(0.35 * RATE)
for i in range(fade):
    mix[N - fade + i] *= 1 - i / fade
g = 0.5 / max(abs(v) for v in mix)                        # -6 dBFS peak
with wave.open(out, "wb") as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(RATE)
    w.writeframes(b"".join(struct.pack("<h", int(v * g * 32767)) for v in mix))
print(out, TOTAL, "s")
