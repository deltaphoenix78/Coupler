#!/usr/bin/env python3
"""art.py - draws Modal's artwork into assets/ (touch page backgrounds, film strips, desktop background).

    python examples/Modal/art.py          (needs Pillow; the PNGs are committed, so building does not)

Look: midnight blue with gold line art, like an engraved instrument plate.
  page_object.png / page_strike.png / page_play.png   1280 x 628 touch page backgrounds: a panel under each Q-Link
                                                        column (exactly where the MPC draws its focus rectangle) and
                                                        a framed display in the free columns
  model_strip.png     7 frames, one per Model: a drawing of the object and its real mode spectrum (the frequency
                      ratios Modal.cpp uses), shown in the OBJECT page's display; the frame follows "Model"
  exciter_strip.png   4 frames, one per Exciter, with the shape of the excitation underneath
  room_strip.png      16 frames of ripples that grow with "Room Size"
  gui_bg.png          the desktop window background (2x)
"""

import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import skin_art as A  # noqa: E402

OUT = os.path.join(HERE, "assets")
GOLD = "ffe9b44c"
GOLD_DIM = "80e9b44c"
INK = "ffd8dce6"
BG_TOP, BG_BOT = "ff141c2e", "ff070a12"
PANEL = "140c1830"

# ---- the mode ratios of each model (same tables as src/Modal.cpp) ---------------------------------------------
def models():
    beta = [4.7300, 7.8532, 10.9956, 14.1372] + [(2 * n + 3) * math.pi / 2 for n in range(4, 24)]
    bar = [(b / beta[0]) ** 2 for b in beta]
    mar = [1.0, 3.98, 9.92] + [9.92 * (b / beta[2]) ** 2 for b in beta[3:]]
    glass = []
    f2 = 2 * 3 / math.sqrt(5)
    for i in range(12):
        k = i + 2
        r = (k * (k * k - 1) / math.sqrt(k * k + 1)) / f2
        glass += [r, r * 1.0011]
    bell_p = [0.5, 1.0, 1.183, 1.506, 2.0, 2.514, 2.662, 3.011, 4.166, 5.433, 6.796, 8.215, 9.81, 11.52, 13.37, 15.38]
    bell_w = [0.8, 1.0, 0.85, 0.45, 0.9, 0.55, 0.5, 0.45, 0.55, 0.45, 0.4, 0.34, 0.28, 0.22, 0.18, 0.14]
    plate = sorted(m * m + 1.988 * n * n for m in range(1, 9) for n in range(1, 9))[:24]
    plate = [p / plate[0] for p in plate]
    drum = [1.000, 1.593, 2.136, 2.296, 2.653, 2.918, 3.156, 3.501, 3.600, 3.652, 4.060, 4.154,
            4.480, 4.601, 4.832, 4.903, 5.131, 5.412, 5.494, 5.540, 5.556, 5.976, 6.040, 6.153]
    return [
        ("BAR", "free bar  ·  1 : 2.76 : 5.40", bar, [1.0] * 24),
        ("MARIMBA", "tuned bar  ·  1 : 4 : 10", mar, [1.0, 0.7, 0.6] + [0.35] * 21),
        ("GLASS", "ringing glass  ·  split pairs", glass[:24], [0.75 / math.sqrt(i // 2 + 1) for i in range(24)]),
        ("BELL", "minor-third bell  ·  hum, prime, tierce", bell_p, bell_w),
        ("PLATE", "metal plate  ·  1 : 1.41", plate, [0.8] * 24),
        ("STRING", "string  ·  harmonics", [n + 1.0 for n in range(24)], [1.0 / (n + 1) ** 0.5 for n in range(24)]),
        ("DRUM", "drum head  ·  Bessel modes", drum, [1 / math.sqrt(1 + 0.6 * i) for i in range(24)]),
    ]


# ---- touch page backgrounds -----------------------------------------------------------------------------------
def page_base():
    c = A.Canvas(A.PAGE_W, A.PAGE_H)
    c.gradient(BG_TOP, BG_BOT)
    c.glow(330, 120, 520, "ff2a4a8a", 0.9)
    c.glow(1100, 520, 420, "ff3a2a10", 0.7)
    return c


def column_panel(c, col, title, first=0, last=3):
    x, y, w, h = A.column_rect(col, first, last)
    c.panel((x, y, w, h), radius=14, fill="b00c1220", outline="38e9b44c", top_light="22ffffff", shadow=8)
    c.heading(title, x + 12, 9, GOLD, 17, rule_to=x + w - 4)


def display_frame(c, rect, title):
    x, y, w, h = rect
    c.panel((x, y, w, h), radius=18, fill="ff070a12", outline="55e9b44c", width=1.5, shadow=10)
    c.panel((x + 6, y + 6, w - 12, h - 12), radius=13, fill="00000000", outline="22e9b44c")
    c.heading(title, x + 14, 9, GOLD, 17, rule_to=x + w - 4)


def pages():
    disp = A.span_rect(2, 3)
    c = page_base()
    column_panel(c, 0, "Resonator")
    column_panel(c, 1, "Tone")
    display_frame(c, disp, "Object")
    c.save(os.path.join(OUT, "page_object.png"))

    c = page_base()
    column_panel(c, 0, "Exciter")
    column_panel(c, 1, "Velocity", 0, 1)
    display_frame(c, disp, "Strike")
    c.save(os.path.join(OUT, "page_strike.png"))

    c = page_base()
    column_panel(c, 0, "Pitch")
    column_panel(c, 1, "Perform", 0, 1)
    column_panel(c, 2, "Space")
    display_frame(c, A.column_rect(3), "Room")
    c.save(os.path.join(OUT, "page_play.png"))


# ---- the model drawings ---------------------------------------------------------------------------------------
DW, DH = 598, 559          # display area inside the frame (span_rect(2, 3) less the padding)
LW, GL = 2.2, 5.0          # line width, glow radius


def wave(c, x0, x1, y, amp, lobes, colour=GOLD_DIM, phase=0.0, dashed=False):
    pts = [(x0 + (x1 - x0) * i / 120, y + amp * math.sin(math.pi * lobes * i / 120 + phase)) for i in range(121)]
    if dashed:
        for i in range(0, 120, 6):
            c.line(pts[i:i + 4], colour, 1.4)
    else:
        c.line(pts, colour, 1.4)


def draw_bar(c, cx, cy, tuned=False):
    x0, x1, top, h = cx - 210, cx + 210, cy - 30, 56
    if tuned:   # undercut arch
        pts = [(x0, top), (x1, top), (x1, top + h)]
        pts += [(x1 - (x1 - x0) * i / 40, top + h - 26 * math.sin(math.pi * i / 40) ** 1.6 * (1 if 6 < i < 34 else 0.6)) for i in range(41)]
        c.polygon(pts, fill="ff1d1710", outline=GOLD, width=LW, glow=GL)
    else:
        c.panel((x0, top, x1 - x0, h), radius=8, fill="ff1d1710", outline=GOLD, width=LW)
        c.line([(x0 + 8, top), (x1 - 8, top)], GOLD, LW, glow=GL)
    for i in range(5):   # grain
        yy = top + 10 + i * 8
        c.line([(x0 + 20 + 30 * math.sin(i), yy), (x1 - 30, yy + 2 * math.sin(i * 2))], "40e9b44c", 1.0)
    for f in (0.224, 0.776):   # support cords at the nodes
        nx = x0 + (x1 - x0) * f
        c.line([(nx, top - 30), (nx, top + h + 30)], "70d8dce6", 1.2)
        c.dot(nx, top + h / 2, 3.5, INK)
    if tuned:   # resonator tube
        c.panel((cx - 34, top + h + 22, 68, 150), radius=10, fill="ff0d1220", outline=GOLD_DIM, width=1.6)
        c.ellipse((cx - 34, top + h + 14, 68, 18), outline=GOLD_DIM, width=1.4)
    wave(c, x0, x1, top - 54, 16, 2, dashed=True)


def draw_glass(c, cx, cy):
    rim_y, bowl_h, rw = cy - 150, 170, 120
    pts = A.arc_points(cx, rim_y, rw, bowl_h, 0, 180, 80)
    c.line(pts, GOLD, LW, glow=GL)
    c.ellipse((cx - rw, rim_y - 16, 2 * rw, 32), outline=GOLD, width=LW, glow=GL)
    c.line([(cx, rim_y + bowl_h), (cx, rim_y + bowl_h + 120)], GOLD, LW, glow=GL)
    c.ellipse((cx - 80, rim_y + bowl_h + 110, 160, 26), outline=GOLD, width=LW, glow=GL)
    for i, s in enumerate((1.18, 1.36, 1.56)):   # vibration rings around the rim
        c.ellipse((cx - rw * s, rim_y - 16 * s, 2 * rw * s, 32 * s), outline=A.with_alpha(GOLD, 110 - 30 * i), width=1.2)
    c.line(A.arc_points(cx, rim_y + 40, rw * 0.8, 70, 25, 155, 40), "50ffffff", 1.4)   # liquid highlight


def bell_profile(cx, top, h, w):
    # half profile from crown to lip, as (dx, dy) fractions
    prof = [(0.0, 0.0), (0.30, 0.0), (0.38, 0.06), (0.40, 0.20), (0.43, 0.45), (0.50, 0.70), (0.62, 0.86), (0.80, 0.95), (1.0, 1.0)]
    right = [(cx + w / 2 * dx, top + h * dy) for dx, dy in prof]
    left = [(cx - w / 2 * dx, top + h * dy) for dx, dy in reversed(prof)]
    return left + right


def draw_bell(c, cx, cy):
    top, h, w = cy - 190, 300, 380
    pts = bell_profile(cx, top, h, w)
    c.polygon(pts, fill="ff1d1710", outline=GOLD, width=LW, glow=GL)
    c.ellipse((cx - w / 2, top + h - 18, w, 36), outline=GOLD, width=LW, glow=GL)
    c.panel((cx - 40, top - 34, 80, 36), radius=10, fill="ff1d1710", outline=GOLD, width=LW)   # crown
    c.line([(cx, top + 30), (cx, top + h - 10)], "90d8dce6", 2.0)                              # clapper
    c.dot(cx, top + h - 10, 14, "ff1d1710")
    c.ellipse((cx - 14, top + h - 24, 28, 28), outline=INK, width=1.6)
    for k in (0.35, 0.62):    # sound bow lines
        c.line(A.arc_points(cx, top + h * k, w / 2 * (0.40 + 0.25 * k), 10, 0, 180, 40), "40e9b44c", 1.2)


def draw_plate(c, cx, cy):
    quad = [(cx - 230, cy - 40), (cx + 120, cy - 150), (cx + 250, cy + 40), (cx - 100, cy + 150)]
    c.polygon(quad, fill="ff131a28", outline=GOLD, width=LW, glow=GL)
    # Chladni nodal lines of a (3, 2) mode, mapped onto the plate in perspective
    def P(u, v):
        a, b, cc, d = quad
        top = (a[0] + (b[0] - a[0]) * u, a[1] + (b[1] - a[1]) * u)
        bot = (d[0] + (cc[0] - d[0]) * u, d[1] + (cc[1] - d[1]) * u)
        return (top[0] + (bot[0] - top[0]) * v, top[1] + (bot[1] - top[1]) * v)
    for k in range(1, 4):
        u = k / 4 + 0.05 * math.sin(k)
        c.line([P(u + 0.06 * math.sin(math.pi * v * 2), v) for v in [i / 40 for i in range(41)]], "80e9b44c", 1.4)
    for k in range(1, 3):
        v = k / 3
        c.line([P(u, v + 0.05 * math.sin(math.pi * u * 3)) for u in [i / 40 for i in range(41)]], "80e9b44c", 1.4)
    for (u, v) in ((0.12, 0.17), (0.88, 0.83), (0.5, 0.5)):
        x, y = P(u, v)
        c.dot(x, y, 2.5, INK)


def draw_string(c, cx, cy):
    x0, x1 = cx - 240, cx + 240
    for x in (x0, x1):     # bridges
        c.polygon([(x - 14, cy + 40), (x + 14, cy + 40), (x + 5, cy), (x - 5, cy)], fill="ff1d1710", outline=GOLD, width=1.8)
    c.line([(x0, cy), (x1, cy)], GOLD, LW, glow=GL)
    for n, a in ((1, 60), (2, 34), (3, 22)):
        wave(c, x0, x1, cy, a, n, A.with_alpha(GOLD, 150 - 35 * n))
        wave(c, x0, x1, cy, -a, n, A.with_alpha(GOLD, 150 - 35 * n))
    c.panel((cx - 300, cy + 70, 600, 26), radius=6, fill="ff1d1710", outline=GOLD_DIM, width=1.4)   # body


def draw_drum(c, cx, cy):
    rx, ry, depth = 200, 60, 150
    top = cy - 90
    c.line([(cx - rx, top), (cx - rx, top + depth)], GOLD, LW, glow=GL)
    c.line([(cx + rx, top), (cx + rx, top + depth)], GOLD, LW, glow=GL)
    c.line(A.arc_points(cx, top + depth, rx, ry, 0, 180), GOLD, LW, glow=GL)
    c.ellipse((cx - rx, top - ry, 2 * rx, 2 * ry), fill="ff131a28", outline=GOLD, width=LW, glow=GL)
    for k in range(7):     # tension rods
        a = math.radians(15 + k * 25)
        x = cx - rx * math.cos(a)
        y = top + depth * 0.15 + ry * 0.4 * math.sin(a)
        c.line([(x, y), (x, y + depth * 0.7)], "60d8dce6", 1.4)
    c.ellipse((cx - rx * 0.55, top - ry * 0.55, rx * 1.1, ry * 1.1), outline="80e9b44c", width=1.4)   # (0,2) node
    c.line([(cx - rx * 0.97, top - ry * 0.25), (cx + rx * 0.97, top + ry * 0.25)], "80e9b44c", 1.4)  # (1,1) node


def spectrum(c, ratios, weights, x0, x1, base, height):
    lo, hi = math.log(0.4), math.log(26.0)
    c.line([(x0, base), (x1, base)], "60e9b44c", 1.2)
    for r in (0.5, 1, 2, 4, 8, 16):
        x = x0 + (x1 - x0) * (math.log(r) - lo) / (hi - lo)
        c.line([(x, base + 4), (x, base + 10)], "60d8dce6", 1.0)
        c.text(("%g" % r) + "×", x, base + 12, 13, "90d8dce6", "Regular", "ma")
    for r, w in zip(ratios, weights):
        if r > 26:
            continue
        x = x0 + (x1 - x0) * (math.log(r) - lo) / (hi - lo)
        h = height * min(1.0, w) * (0.35 + 0.65 * min(1.0, 1.0 / r ** 0.25))
        c.line([(x, base), (x, base - h)], GOLD, 2.0, glow=3.0)
        c.dot(x, base - h, 2.6, "ffffe3a8")


def model_frames():
    frames = []
    for idx, (name, caption, ratios, weights) in enumerate(models()):
        c = A.Canvas(DW, DH)
        cx, cy = DW / 2, 240
        c.glow(cx, cy, 300, "ff3a5a9a", 0.6)
        [lambda: draw_bar(c, cx, cy), lambda: draw_bar(c, cx, cy - 40, True), lambda: draw_glass(c, cx, cy + 10),
         lambda: draw_bell(c, cx, cy + 20), lambda: draw_plate(c, cx, cy), lambda: draw_string(c, cx, cy),
         lambda: draw_drum(c, cx, cy + 10)][idx]()
        c.text(name, 26, 26, 34, GOLD, "Bold", "la", spacing=3.0, glow=4)
        c.text(caption, 28, 70, 17, "c0d8dce6", "Regular", "la")
        spectrum(c, ratios, weights, 30, DW - 30, DH - 52, 92)
        c.text("MODES", DW - 30, DH - 170, 13, "90e9b44c", "SemiBold", "ra", spacing=2)
        frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "model_strip.png"))


# ---- exciters ---------------------------------------------------------------------------------------------------
def exciter_frames():
    frames = []
    names = [("MALLET", "a smooth push: soft is dark, hard is bright"), ("PLUCK", "a sharp release with a click"),
             ("BOW", "noise that keeps feeding the object"), ("BRUSH", "a burst of noise that fades")]
    for idx, (name, caption) in enumerate(names):
        c = A.Canvas(DW, DH)
        cx, cy = DW / 2, 230
        c.glow(cx, cy, 300, "ff3a5a9a", 0.6)
        if idx == 0:    # mallet: stick and ball head
            c.line([(cx - 190, cy + 130), (cx + 40, cy - 40)], GOLD, 4.0, glow=GL)
            c.ellipse((cx + 20, cy - 110, 110, 110), fill="ff1d1710", outline=GOLD, width=LW, glow=GL)
            c.line(A.arc_points(cx + 75, cy - 55, 38, 38, 200, 290), "60ffffff", 2.0)
        elif idx == 1:  # pick
            pts = [(cx - 90, cy - 100), (cx + 90, cy - 100), (cx + 20, cy + 110), (cx - 20, cy + 110)]
            c.polygon(pts, fill="ff1d1710", outline=GOLD, width=LW, glow=GL)
            c.line([(cx - 260, cy + 60), (cx + 260, cy + 60)], "90d8dce6", 1.6)
        elif idx == 2:  # bow
            c.line([(cx - 250, cy - 60), (cx + 250, cy - 100)], GOLD, 4.0, glow=GL)
            c.line([(cx - 240, cy - 40), (cx + 240, cy - 78)], "c0d8dce6", 1.4)
            c.panel((cx - 270, cy - 74, 40, 46), radius=6, fill="ff1d1710", outline=GOLD, width=1.8)
            c.line([(cx - 120, cy + 40), (cx + 120, cy + 40)], "70d8dce6", 1.2)
        else:           # brush
            c.line([(cx - 200, cy + 120), (cx - 20, cy)], GOLD, 5.0, glow=GL)
            for k in range(-7, 8):
                a = math.radians(-35 + k * 6)
                c.line([(cx - 20, cy), (cx - 20 + 190 * math.cos(a), cy + 190 * math.sin(a) - 60)], "b0e9b44c", 1.2)
        c.text(name, 26, 26, 34, GOLD, "Bold", "la", spacing=3.0, glow=4)
        c.text(caption, 28, 70, 17, "c0d8dce6", "Regular", "la")
        # the excitation signal
        x0, x1, base = 40, DW - 40, DH - 90
        c.line([(x0, base), (x1, base)], "40e9b44c", 1.0)
        pts = []
        import random
        rnd = random.Random(idx)
        for i in range(301):
            t = i / 300
            if idx == 0:
                v = math.exp(-((t - 0.12) / 0.045) ** 2)
            elif idx == 1:
                v = math.exp(-((t - 0.1) / 0.008) ** 2) + 0.25 * rnd.uniform(-1, 1) * math.exp(-(t - 0.1) * 60) * (t > 0.1)
            elif idx == 2:
                v = rnd.uniform(-1, 1) * 0.5 * min(1, t / 0.3) * (1 if t < 0.85 else (1 - t) / 0.15)
            else:
                v = rnd.uniform(-1, 1) * math.exp(-max(0, t - 0.05) * 5) * (t > 0.05)
            pts.append((x0 + (x1 - x0) * t, base - 60 * v))
        c.line(pts, GOLD, 1.6, glow=2.5)
        c.text("EXCITATION", DW - 40, DH - 175, 13, "90e9b44c", "SemiBold", "ra", spacing=2)
        frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "exciter_strip.png"))


# ---- room ripples (follow "Room Size") ----------------------------------------------------------------------------
RW, RH = 278, 559
def room_frames(n=16):
    frames = []
    for f in range(n):
        size = f / (n - 1)
        c = A.Canvas(RW, RH)
        cx, cy = RW / 2, RH / 2 - 10
        c.glow(cx, cy, 240, "ff3a5a9a", 0.4 + 0.4 * size)
        rings = 3 + int(size * 6)
        for k in range(rings):
            r = 18 + (k + 1) * (10 + 16 * size)
            alpha = int(200 * (1 - k / (rings + 1)) ** 1.5)
            c.ellipse((cx - r, cy - r * 0.92, 2 * r, 2 * r * 0.92), outline=A.with_alpha(GOLD, alpha), width=1.6, glow=2.0 if k < 2 else 0)
        c.dot(cx, cy, 5, "ffffe3a8", glow=4)
        c.text("ROOM SIZE", cx, RH - 34, 13, "90e9b44c", "SemiBold", "ma", spacing=2)
        frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "room_strip.png"))


# ---- Sounds mode tile (270 x 110) and Track Edit icon (64 x 64) ---------------------------------------------------
def browser_images():
    from PIL import Image, ImageDraw
    out = os.path.join(HERE, "browser_images")
    c = A.Canvas(270, 110)
    c.gradient("ff2450b0", "ff0b1534")
    c.glow(70, 20, 160, "ff5a8ae0", 0.8)
    c.glow(230, 110, 120, "ff6a4a10", 0.9)
    ratios = models()[1][2]
    base = 100
    for i, r in enumerate([0.5, 1.0, 1.5, 2.0, 2.5, 3.0, 4.0, 5.0, 6.0, 8.0, 10.0, 12.0]):
        x = 18 + 234 * (math.log(r) - math.log(0.5)) / (math.log(12) - math.log(0.5))
        h = 22 + 40 * abs(math.sin(i * 1.7))
        c.line([(x, base), (x, base - h)], "70e9b44c", 2.0, glow=2.5)
    c.text("MODAL", 135, 57, 50, "ff000000", "Black", "mm", spacing=3, glow=4)   # dark halo
    c.text("MODAL", 135, 55, 50, "fffff1cf", "Black", "mm", spacing=3)
    tile = c.image()
    mask = Image.new("L", tile.size, 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, 269, 109], 4, fill=255)
    tile.putalpha(Image.composite(tile.getchannel("A"), mask, mask))
    os.makedirs(out, exist_ok=True)
    tile.save(os.path.join(out, "soundsmode.png"), optimize=True)

    # Track Edit icon: the tile's blue field and amber partials, close up, cut to a circle with the white arrow
    # (skin_art.track_edit_icon; docs/plugin-images.md).
    c = A.Canvas(128, 128)
    c.gradient("ff2450b0", "ff0b1534")
    c.glow(36, 20, 100, "ff5a8ae0", 0.8)
    c.glow(110, 128, 80, "ff6a4a10", 0.9)
    for i, (x, h) in enumerate(((20, 70), (38, 44), (56, 84), (74, 30), (92, 60), (110, 40))):
        c.line([(x, 112), (x, 112 - h)], "ffe9b44c", 5.0, glow=4.0)
        c.dot(x, 112 - h, 4.0, "fffff1cf")
    A.track_edit_icon(c, os.path.join(out, "trackedit.png"))


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    browser_images()
    pages()
    model_frames()
    exciter_frames()
    room_frames()
    print("wrote Modal artwork to", OUT)
