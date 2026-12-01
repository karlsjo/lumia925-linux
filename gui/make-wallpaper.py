#!/usr/bin/python3
# Lumia 925 wallpaper (768x1280): night sky with a moon (the sleep / power-collapse work), an MSM8960
# chip with circuit traces, and an original penguin silhouette sitting on the chip looking at the moon.
# Original artwork; no Nokia/Microsoft logos. Drawn at 2x and scaled down for smooth edges.
#   make-wallpaper.py out.png
import math, random, sys
from PIL import Image, ImageDraw, ImageFilter, ImageFont

W, H, S = 768, 1280, 2
w, h = W * S, H * S
random.seed(925)


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))


def font(size, bold=False):
    for f in (("DejaVuSans-Bold.ttf" if bold else "DejaVuSans.ttf"),):
        for d in ("/usr/share/fonts/truetype/dejavu/", "/usr/share/fonts/dejavu/", "/usr/share/fonts/TTF/"):
            try:
                return ImageFont.truetype(d + f, size)
            except OSError:
                pass
    return ImageFont.load_default()


# --- sky gradient ---
img = Image.new("RGB", (w, h))
px = img.load()
top, mid, bot = (6, 12, 34), (12, 38, 74), (10, 74, 84)
for y in range(h):
    t = y / h
    c = lerp(top, mid, t / 0.55) if t < 0.55 else lerp(mid, bot, (t - 0.55) / 0.45)
    for x in range(w):
        px[x, y] = c
d = ImageDraw.Draw(img, "RGBA")

# --- stars ---
for _ in range(260):
    x, y = random.randrange(w), random.randrange(int(h * 0.62))
    r = random.choice((1, 1, 1, 2, 2, 3)) * S / 2
    a = random.randint(90, 230)
    d.ellipse((x - r, y - r, x + r, y + r), fill=(220, 235, 255, a))

# --- moon with glow (upper right) ---
mx, my, mr = int(w * 0.72), int(h * 0.20), 70 * S
glow = Image.new("RGBA", (w, h), (0, 0, 0, 0))
gd = ImageDraw.Draw(glow)
for i in range(12, 0, -1):
    rr = mr + i * 14 * S
    gd.ellipse((mx - rr, my - rr, mx + rr, my + rr), fill=(150, 200, 255, 9))
glow = glow.filter(ImageFilter.GaussianBlur(18 * S))
img.paste(glow, (0, 0), glow)
# crescent = moon disc minus an offset disc, as a mask (no visible cutting disc over the glow)
mask = Image.new("L", (w, h), 0)
md = ImageDraw.Draw(mask)
md.ellipse((mx - mr, my - mr, mx + mr, my + mr), fill=255)
cx, cy = mx - int(mr * 0.45), my - int(mr * 0.18)
md.ellipse((cx - mr, cy - mr, cx + mr, cy + mr), fill=0)
img.paste((236, 240, 228), (0, 0), mask)
d = ImageDraw.Draw(img, "RGBA")

# --- chip ---
chip_w, chip_h = 300 * S, 210 * S
chx, chy = w // 2, int(h * 0.58)
x0, y0, x1, y1 = chx - chip_w // 2, chy - chip_h // 2, chx + chip_w // 2, chy + chip_h // 2

# circuit traces from the chip pins, mostly downwards (behind the chip)
trace = (90, 220, 210, 120)
via = (140, 240, 230, 200)
for side in range(4):
    for k in range(9):
        f = (k + 1) / 10
        if side == 0:   px0, py0, dx, dy = x0 + f * chip_w, y1, 0, 1      # bottom
        elif side == 1: px0, py0, dx, dy = x0 + f * chip_w, y0, 0, -1     # top
        elif side == 2: px0, py0, dx, dy = x0, y0 + f * chip_h, -1, 0     # left
        else:           px0, py0, dx, dy = x1, y0 + f * chip_h, 1, 0      # right
        if side == 1:          # no traces into the sky (penguin and moon live there)
            continue
        pts = [(px0, py0)]
        x, y = px0, py0
        L = random.randint(60, 260 if side == 0 else 140) * S
        x, y = x + dx * L, y + dy * L
        pts.append((x, y))
        for _ in range(random.randint(1, 3)):
            if dx == 0:
                nx = x + random.choice((-1, 1)) * random.randint(30, 120) * S
                pts.append((nx, y + (nx - x) * 0 + abs(nx - x) * dy))
                x, y = pts[-1]
                L = random.randint(40, 200) * S
                y = y + dy * L
            else:
                ny = y + random.choice((-1, 1)) * random.randint(30, 120) * S
                pts.append((x + abs(ny - y) * dx, ny))
                x, y = pts[-1]
                L = random.randint(40, 160) * S
                x = x + dx * L
            pts.append((x, y))
        d.line(pts, fill=trace, width=3 * S, joint="curve")
        vr = 6 * S
        d.ellipse((x - vr, y - vr, x + vr, y + vr), outline=via, width=2 * S, fill=(10, 40, 50, 255))

# pins
pin = (170, 180, 190, 255)
for k in range(12):
    f = (k + 0.5) / 12
    for (ax, ay, bx, by) in ((x0 + f * chip_w - 6 * S, y1, x0 + f * chip_w + 6 * S, y1 + 16 * S),
                             (x0 + f * chip_w - 6 * S, y0 - 16 * S, x0 + f * chip_w + 6 * S, y0)):
        d.rectangle((ax, ay, bx, by), fill=pin)
for k in range(8):
    f = (k + 0.5) / 8
    for (ax, ay, bx, by) in ((x0 - 16 * S, y0 + f * chip_h - 6 * S, x0, y0 + f * chip_h + 6 * S),
                             (x1, y0 + f * chip_h - 6 * S, x1 + 16 * S, y0 + f * chip_h + 6 * S)):
        d.rectangle((ax, ay, bx, by), fill=pin)
# body
d.rounded_rectangle((x0, y0, x1, y1), radius=14 * S, fill=(28, 32, 40, 255), outline=(80, 90, 105, 255), width=3 * S)
d.rounded_rectangle((x0 + 18 * S, y0 + 18 * S, x1 - 18 * S, y1 - 18 * S), radius=8 * S, outline=(55, 62, 75, 255), width=2 * S)
d.ellipse((x0 + 30 * S, y1 - 46 * S, x0 + 44 * S, y1 - 32 * S), fill=(70, 78, 92, 255))   # pin-1 dot
f1, f2 = font(44 * S, True), font(20 * S)
for txt, f, yy in (("MSM8960", f1, chy - 30 * S), ("Krait · 2 cores", f2, chy + 28 * S)):
    tw = d.textlength(txt, font=f)
    d.text((chx - tw / 2, yy - f.size / 2), txt, font=f, fill=(190, 200, 210, 255))

# --- penguin (original silhouette) sitting on the chip, looking up-right at the moon ---
pxc, base = chx - 40 * S, y0 + 4 * S        # feet on the chip's top edge
black, white, orange = (18, 20, 26, 255), (240, 242, 238, 255), (244, 160, 40, 255)
bw, bh = 120 * S, 170 * S
body = (pxc - bw // 2, base - bh, pxc + bw // 2, base)
d.ellipse(body, fill=black)
d.ellipse((pxc - bw // 2 + 26 * S, base - bh + 52 * S, pxc + bw // 2 - 22 * S, base - 6 * S), fill=white)  # belly
hr = 50 * S
hx, hy = pxc + 10 * S, base - bh - 18 * S
d.ellipse((hx - hr, hy - hr, hx + hr, hy + hr), fill=black)                                        # head
d.ellipse((hx - 4 * S, hy - 26 * S, hx + 34 * S, hy + 18 * S), fill=white)                       # face
d.ellipse((hx + 10 * S, hy - 14 * S, hx + 22 * S, hy - 2 * S), fill=black)                       # eye, looking up
d.ellipse((hx + 15 * S, hy - 13 * S, hx + 19 * S, hy - 9 * S), fill=white)
d.polygon([(hx + 30 * S, hy - 4 * S), (hx + 64 * S, hy - 22 * S), (hx + 32 * S, hy + 10 * S)], fill=orange)  # beak up
d.ellipse((pxc - bw // 2 - 14 * S, base - bh + 50 * S, pxc - bw // 2 + 22 * S, base - 40 * S), fill=black)    # flipper
for fx in (pxc - 34 * S, pxc + 14 * S):                                                          # feet
    d.ellipse((fx, base - 12 * S, fx + 44 * S, base + 10 * S), fill=orange)

# --- caption ---
cap = "Lumia 925 · Alpine Linux"
f3 = font(22 * S)
tw = d.textlength(cap, font=f3)
ty = h * 0.79
d.rounded_rectangle((w / 2 - tw / 2 - 22 * S, ty - 12 * S, w / 2 + tw / 2 + 22 * S, ty + f3.size + 14 * S),
                    radius=22 * S, fill=(6, 22, 30, 200))
d.text((w / 2 - tw / 2, ty), cap, font=f3, fill=(170, 210, 215, 230))

out = img.resize((W, H), Image.LANCZOS)
out.save(sys.argv[1] if len(sys.argv) > 1 else "lumia925-wallpaper.png", optimize=True)
print("ok")
