#!/usr/bin/env python3
"""art.py - draws Orbit's artwork into assets/ and browser_images/.

    python examples/Orbit/art.py          (needs Pillow; the PNGs are committed, so building does not)

Look: a night-sky orrery. Deep indigo, four ring colours (A coral, B gold, C teal, D lilac), fine line art.
  page_orbit.png, page_ring_a..d.png, page_sound.png   1280 x 628 touch page backgrounds
  orbit_anim.png    12 frames that loop ("animated": true): the four rings as orbits, their default patterns as
                    lit beads, planets sweeping round at different speeds (inner rings faster)
  voice_strip.png   6 frames, one per Voice (Bell, Wood, Glass, Kalimba, Drum, Gong): the instrument and its
                    mode spectrum (the same ratios as kVoiceDefs in src/Orbit.cpp); follows "<ring> Voice"
  steps_strip.png   16 frames, one per Steps value: the ring's step positions, its downbeat, and how often it
                    meets a 16-step bar again (the polyrhythm); follows "<ring> Steps"
  echo_strip.png    8 frames: ping-pong echoes bouncing between the speakers, more and louder with "Echo"
  space_strip.png   8 frames: ripples spreading into a starfield, wider with "Space"
  ../browser_images/soundsmode.png (270 x 110), trackedit.png (64 x 64)
"""

import math
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import skin_art as A  # noqa: E402

OUT = os.path.join(HERE, "assets")
CORAL = "ffff6a4d"
RING_COL = ["ffff6a4d", "ffffc24d", "ff4de0d0", "ffb08aff"]   # A, B, C, D
INK = "ffe8e6f4"
MUTED = "ff8f8ab0"
BG_TOP, BG_BOT = "ff141030", "ff05040e"
DISPLAY = A.rgba("ff07061a")   # the display frames' fill: strips are opaque so their glows blend smoothly

# the default patterns (src/Orbit.cpp constructor): steps, hits, rotate
DEFAULT = [(16, 5, 0), (12, 5, 2), (7, 3, 0), (9, 4, 1)]

VOICES = [   # name, caption, ratios, weights (src/Orbit.cpp kVoiceDefs)
    ("BELL", "hum, prime, tierce, quint, nominal", [0.5, 1.0, 1.183, 1.506, 2.0, 2.514], [0.45, 1.0, 0.6, 0.45, 0.5, 0.3]),
    ("WOOD", "a tuned bar  ·  1 : 4 : 10", [1.0, 3.98, 9.92], [1.0, 0.45, 0.22]),
    ("GLASS", "ringing glass  ·  bright and long", [1.0, 2.32, 4.25, 6.63, 9.38, 12.6], [1.0, 0.6, 0.4, 0.28, 0.18, 0.1]),
    ("KALIMBA", "a plucked tine  ·  1 : 5.6 : 14", [1.0, 5.6, 14.2, 2.01], [1.0, 0.32, 0.12, 0.08]),
    ("DRUM", "a tuned head  ·  the pitch drops", [1.0, 1.593, 2.136, 2.296, 2.653, 2.918], [1.0, 0.6, 0.45, 0.35, 0.3, 0.25]),
    ("GONG", "a dense shimmer that blooms", [1.0, 1.52, 2.03, 2.31, 2.89, 3.71], [0.9, 1.0, 0.8, 0.6, 0.5, 0.4]),
]


def euclid(steps, hits, rot):
    hits = min(hits, steps)
    return [hits > 0 and ((i + rot) % steps) * hits % steps < hits for i in range(steps)]


def stars(c, w, h, n, seed, alpha=150):
    rnd = random.Random(seed)
    for _ in range(n):
        x, y = rnd.uniform(0, w), rnd.uniform(0, h)
        r = rnd.choice([0.6, 0.8, 0.8, 1.0, 1.4])
        c.dot(x, y, r, A.with_alpha(INK, rnd.randint(alpha // 3, alpha)))


# ---- touch page backgrounds -----------------------------------------------------------------------------------
def page_base(seed):
    c = A.Canvas(A.PAGE_W, A.PAGE_H)
    c.gradient(BG_TOP, BG_BOT)
    c.glow(300, 90, 520, "ff3a2a7a", 0.9)
    c.glow(1120, 560, 440, "ff5a2018", 0.6)
    stars(c, A.PAGE_W, A.PAGE_H, 140, seed, 110)
    return c


def column_panel(c, col, title, colour=CORAL, first=0, last=3):
    x, y, w, h = A.column_rect(col, first, last)
    c.panel((x, y, w, h), radius=14, fill="b00c0a1e", outline=A.with_alpha(colour, 70), top_light="22ffffff", shadow=8)
    if title:
        c.heading(title, x + 12, 9, colour, 17, rule_to=x + w - 4)


def display_frame(c, rect, title, colour=CORAL):
    x, y, w, h = rect
    c.panel((x, y, w, h), radius=18, fill="ff07061a", outline=A.with_alpha(colour, 90), width=1.5, shadow=10)
    c.panel((x + 6, y + 6, w - 12, h - 12), radius=13, fill="00000000", outline=A.with_alpha(colour, 34))
    if title:
        c.heading(title, x + 14, 9, colour, 17, rule_to=x + w - 4)


def pages():
    c = page_base(1)
    column_panel(c, 0, "Clock")
    column_panel(c, 1, "Harmony")
    display_frame(c, A.span_rect(2, 3, 0, 2), "Orbit")
    x, y, w, h = A.span_rect(2, 3, 3, 3)
    c.panel((x, y, w, h), radius=14, fill="b00c0a1e", outline="40ff6a4d")
    for i, (col, name) in enumerate(zip(RING_COL, "ABCD")):
        cx = x + 40 + i * 142
        c.dot(cx, y + h / 2, 9, col, glow=5)
        c.text("RING " + name, cx + 20, y + h / 2, 20, INK, "SemiBold", "lm", spacing=1.5)
    c.save(os.path.join(OUT, "page_orbit.png"))

    for r, name in enumerate("abcd"):
        col = RING_COL[r]
        c = page_base(10 + r)
        column_panel(c, 0, "Rhythm", col)
        column_panel(c, 1, "Sound", col)
        display_frame(c, A.span_rect(2, 3, 0, 1), "Ring " + name.upper() + "  ·  voice", col)
        x, y, w, h = A.span_rect(2, 3, 2, 3)
        c.panel((x, y, w, h), radius=18, fill="ff07061a", outline=A.with_alpha(col, 90), width=1.5, shadow=10)
        c.text("STEPS", x + w - 14, y - 26 + 4, 15, A.with_alpha(col, 200), "SemiBold", "ra", spacing=2)
        c.save(os.path.join(OUT, "page_ring_%s.png" % name))

    c = page_base(20)
    column_panel(c, 0, "Sound")
    column_panel(c, 1, "Output", CORAL, 0, 0)
    display_frame(c, A.span_rect(2, 3, 0, 1), "Echo")
    display_frame(c, A.span_rect(2, 3, 2, 3), None)
    x, y, w, h = A.span_rect(2, 3, 2, 3)
    c.text("SPACE", x + w - 14, y - 22, 15, "c8ff6a4d", "SemiBold", "ra", spacing=2)
    c.save(os.path.join(OUT, "page_sound.png"))


# ---- the orrery (animated) --------------------------------------------------------------------------------------
OW, OH = 598, 408


def orbit_frames(n=12):
    frames = []
    speeds = [1, -1, 2, 3]            # revolutions per loop; B runs the other way
    for f in range(n):
        t = f / n
        c = A.Canvas(OW, OH, DISPLAY)
        cx, cy = OW / 2, OH / 2 + 4
        stars(c, OW, OH, 90, 7, 140)
        c.glow(cx, cy, 90, "ffff8a3d", 0.45)
        c.dot(cx, cy, 13, "ffffd7a0", glow=10)    # the sun
        c.dot(cx, cy, 7, "fffff4e0")
        for r in range(4):
            steps, hits, rot = DEFAULT[r]
            col = RING_COL[r]
            rx = 270 - r * 56
            ry = rx * 0.66
            c.ellipse((cx - rx, cy - ry, 2 * rx, 2 * ry), outline=A.with_alpha(col, 70), width=1.4)
            pat = euclid(steps, hits, rot)
            ang = 360.0 * speeds[r] * t - 90 + r * 37
            # the step that the planet is passing now lights brightly
            now = int(((ang + 90 - r * 37) % 360) / 360.0 * steps) % steps
            for i, hit in enumerate(pat):
                a = math.radians(-90 + r * 37 + 360.0 * i / steps * (1 if speeds[r] > 0 else -1))
                x, y = cx + rx * math.cos(a), cy + ry * math.sin(a)
                if hit:
                    lit = i == now
                    c.dot(x, y, 8 if lit else 5.5, col if lit else A.with_alpha(col, 210), glow=9 if lit else 3)
                    if lit:
                        c.ellipse((x - 16, y - 16, 32, 32), outline=A.with_alpha(col, 140), width=1.6)
                else:
                    c.dot(x, y, 2.2, A.with_alpha(INK, 110))
            # the planet and its trail
            for k in range(14):
                a = math.radians(ang - (14 - k) * 4 * (1 if speeds[r] > 0 else -1))
                c.dot(cx + rx * math.cos(a), cy + ry * math.sin(a), 1.2 + k * 0.18, A.with_alpha(col, 12 + k * 10))
            a = math.radians(ang)
            c.dot(cx + rx * math.cos(a), cy + ry * math.sin(a), 6.5, "fffff4e8", glow=8)
            c.text("ABCD"[r], cx + rx * math.cos(math.radians(-90 + r * 37)) + 10, cy - ry * 1.0 - 4 + (r * 4),
                   15, A.with_alpha(col, 230), "Bold", "lb")
        frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "orbit_anim.png"))


# ---- voices --------------------------------------------------------------------------------------------------------
VW, VH = 598, 258
LW, GL = 2.2, 5.0


def draw_voice(c, idx, cx, cy, col):
    dark = "ff1a1430"
    if idx == 0:      # bell
        top, h, w = cy - 80, 140, 170
        prof = [(0.0, 0.0), (0.30, 0.0), (0.38, 0.06), (0.40, 0.20), (0.43, 0.45), (0.50, 0.70), (0.62, 0.86),
                (0.80, 0.95), (1.0, 1.0)]
        right = [(cx + w / 2 * dx, top + h * dy) for dx, dy in prof]
        left = [(cx - w / 2 * dx, top + h * dy) for dx, dy in reversed(prof)]
        c.polygon(left + right, fill=dark, outline=col, width=LW, glow=GL)
        c.ellipse((cx - w / 2, top + h - 10, w, 20), outline=col, width=LW, glow=GL)
        c.panel((cx - 18, top - 18, 36, 20), radius=6, fill=dark, outline=col, width=1.8)
        c.dot(cx, top + h - 2, 8, INK)
    elif idx == 1:    # wood block on a frame
        c.panel((cx - 110, cy - 20, 220, 44), radius=10, fill=dark, outline=col, width=LW)
        c.line([(cx - 100, cy - 20), (cx + 100, cy - 20)], col, LW, glow=GL)
        for i in range(4):
            yy = cy - 10 + i * 9
            c.line([(cx - 92, yy), (cx + 92, yy + 2 * math.sin(i * 2.1))], A.with_alpha(col, 70), 1.0)
        for f in (0.224, 0.776):
            nx = cx - 110 + 220 * f
            c.line([(nx, cy - 46), (nx, cy + 52)], A.with_alpha(INK, 110), 1.2)
            c.dot(nx, cy + 2, 3, INK)
        c.line([(cx + 60, cy - 90), (cx + 10, cy - 30)], INK, 2.4)                    # mallet
        c.dot(cx + 66, cy - 96, 11, dark)
        c.ellipse((cx + 55, cy - 107, 22, 22), outline=col, width=1.8, glow=3)
    elif idx == 2:    # glass
        rim, bowl, rw = cy - 70, 80, 64
        c.line(A.arc_points(cx, rim, rw, bowl, 0, 180, 60), col, LW, glow=GL)
        c.ellipse((cx - rw, rim - 10, 2 * rw, 20), outline=col, width=LW, glow=GL)
        c.line([(cx, rim + bowl), (cx, rim + bowl + 50)], col, LW, glow=GL)
        c.ellipse((cx - 44, rim + bowl + 44, 88, 16), outline=col, width=LW, glow=GL)
        for k, s in enumerate((1.25, 1.5)):
            c.ellipse((cx - rw * s, rim - 10 * s, 2 * rw * s, 20 * s), outline=A.with_alpha(col, 100 - 35 * k), width=1.2)
    elif idx == 3:    # kalimba
        c.panel((cx - 100, cy - 70, 200, 150), radius=26, fill=dark, outline=col, width=LW)
        c.ellipse((cx - 18, cy + 22, 36, 36), outline=A.with_alpha(col, 160), width=1.6)
        c.line([(cx - 80, cy - 26), (cx + 80, cy - 26)], A.with_alpha(INK, 150), 2.0)
        lengths = [40, 52, 64, 78, 92, 78, 64, 52, 40]
        for i, L in enumerate(lengths):
            x = cx - 64 + i * 16
            c.line([(x, cy - 26), (x, cy - 26 - L * 0.55)], INK if i != 4 else col, 3.0, glow=2 if i == 4 else 0)
            c.line([(x, cy - 26), (x, cy - 10 + 0 * L)], A.with_alpha(INK, 90), 3.0)
    elif idx == 4:    # drum
        rx, ry, depth, top = 100, 30, 76, cy - 40
        c.line([(cx - rx, top), (cx - rx, top + depth)], col, LW, glow=GL)
        c.line([(cx + rx, top), (cx + rx, top + depth)], col, LW, glow=GL)
        c.line(A.arc_points(cx, top + depth, rx, ry, 0, 180), col, LW, glow=GL)
        c.ellipse((cx - rx, top - ry, 2 * rx, 2 * ry), fill=dark, outline=col, width=LW, glow=GL)
        for k in range(6):
            a = math.radians(18 + k * 29)
            x = cx - rx * math.cos(a)
            y = top + depth * 0.15 + ry * 0.4 * math.sin(a)
            c.line([(x, y), (x, y + depth * 0.7)], A.with_alpha(INK, 100), 1.3)
        c.ellipse((cx - rx * 0.55, top - ry * 0.55, rx * 1.1, ry * 1.1), outline=A.with_alpha(col, 130), width=1.3)
    else:             # gong on a stand
        r = 72
        c.line([(cx - 105, cy + 96), (cx - 95, cy - 96), (cx + 95, cy - 96), (cx + 105, cy + 96)], A.with_alpha(INK, 150), 2.4)
        c.line([(cx - 30, cy - 96), (cx - 22, cy - r + 8)], A.with_alpha(INK, 120), 1.2)
        c.line([(cx + 30, cy - 96), (cx + 22, cy - r + 8)], A.with_alpha(INK, 120), 1.2)
        c.ellipse((cx - r, cy - r + 10, 2 * r, 2 * r), fill=dark, outline=col, width=LW, glow=GL)
        c.ellipse((cx - r * 0.82, cy - r * 0.82 + 10, 2 * r * 0.82, 2 * r * 0.82), outline=A.with_alpha(col, 110), width=1.2)
        c.ellipse((cx - 20, cy - 10, 40, 40), fill="ff2a2040", outline=col, width=1.8, glow=3)


def spectrum(c, ratios, weights, x0, x1, base, height, col):
    lo, hi = math.log(0.4), math.log(16.0)
    c.line([(x0, base), (x1, base)], A.with_alpha(col, 90), 1.2)
    for r in (0.5, 1, 2, 4, 8):
        x = x0 + (x1 - x0) * (math.log(r) - lo) / (hi - lo)
        c.line([(x, base + 3), (x, base + 8)], A.with_alpha(INK, 100), 1.0)
        c.text(("%g" % r) + "×", x, base + 10, 12, A.with_alpha(INK, 140), "Regular", "ma")
    for r, w in zip(ratios, weights):
        x = x0 + (x1 - x0) * (math.log(r) - lo) / (hi - lo)
        h = height * w
        c.line([(x, base), (x, base - h)], col, 2.2, glow=3.0)
        c.dot(x, base - h, 2.8, "fffff4e8")


def voice_frames():
    frames = []
    for idx, (name, caption, ratios, weights) in enumerate(VOICES):
        c = A.Canvas(VW, VH, DISPLAY)
        stars(c, VW, VH, 40, 30 + idx, 100)
        cx, cy = 150, VH / 2 + 10
        c.glow(cx, cy, 150, "ff3a2a7a", 0.7)
        draw_voice(c, idx, cx, cy, CORAL)
        c.text(name, 300, 22, 34, CORAL, "Bold", "la", spacing=3.0, glow=4)
        c.text(caption, 302, 66, 16, "c8e8e6f4", "Regular", "la")
        spectrum(c, ratios, weights, 304, VW - 26, VH - 46, 96, CORAL)
        c.text("MODES", VW - 26, VH - 170, 12, "a0ff6a4d", "SemiBold", "ra", spacing=2)
        frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "voice_strip.png"))


# ---- steps (follows "<ring> Steps") ------------------------------------------------------------------------------
def steps_frames():
    frames = []
    for n in range(1, 17):
        c = A.Canvas(VW, VH, DISPLAY)
        cx, cy, R = 150, VH / 2 + 4, 92
        c.ellipse((cx - R, cy - R, 2 * R, 2 * R), outline="50ff6a4d", width=1.4)
        for i in range(n):
            a = math.radians(-90 + 360.0 * i / n)
            x, y = cx + R * math.cos(a), cy + R * math.sin(a)
            if i == 0:
                c.dot(x, y, 9, CORAL, glow=8)
                c.ellipse((x - 16, y - 16, 32, 32), outline="a0ff6a4d", width=1.6)
            else:
                c.dot(x, y, 5, "d0e8e6f4", glow=2)
        c.text(str(n), cx, cy, 52, INK, "Bold", "mm", glow=3)
        bars = (n * 16 // math.gcd(n, 16)) // 16
        c.text("%d STEP%s" % (n, "" if n == 1 else "S"), 300, 26, 34, CORAL, "Bold", "la", spacing=2.5, glow=4)
        if bars == 1:
            line1 = "fits a 16-step bar exactly:"
            line2 = "one cycle per bar" if n == 16 else "%d cycles per bar" % (16 // n)
        else:
            line1 = "drifts against the bar,"
            line2 = "meets it again every %d bars" % bars
        c.text(line1, 302, 74, 18, "d0e8e6f4", "Regular", "la")
        c.text(line2, 302, 100, 18, "d0e8e6f4", "Regular", "la")
        # the cycle against four bars of 16
        x0, x1, y = 302, VW - 26, VH - 70
        span = 64
        for k in range(span + 1):
            x = x0 + (x1 - x0) * k / span
            tall = k % 16 == 0
            c.line([(x, y - (14 if tall else 5)), (x, y)], A.with_alpha(INK, 160 if tall else 60), 1.4 if tall else 1.0)
        k = 0
        while k <= span:
            x = x0 + (x1 - x0) * k / span
            c.dot(x, y + 14, 4.5 if k % 16 else 6, CORAL, glow=3)
            k += n
        c.text("4 BARS", x0, y + 30, 12, "a0e8e6f4", "SemiBold", "la", spacing=2)
        c.text("DOWNBEATS", x1, y + 30, 12, "a0ff6a4d", "SemiBold", "ra", spacing=2)
        frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "steps_strip.png"))


# ---- echo and space ------------------------------------------------------------------------------------------------
def echo_frames(n=8):
    frames = []
    for f in range(n):
        amt = f / (n - 1)
        c = A.Canvas(VW, VH, DISPLAY)
        stars(c, VW, VH, 30, 50, 90)
        xl, xr, top = 70, VW - 70, 40
        for x in (xl, xr):   # speakers
            c.panel((x - 26, top + 40, 52, 120), radius=10, fill="ff1a1430", outline="a0ff6a4d", width=1.6)
            c.ellipse((x - 16, top + 56, 32, 32), outline="c0e8e6f4", width=1.4)
            c.ellipse((x - 10, top + 112, 20, 20), outline="90e8e6f4", width=1.2)
        repeats = 1 + int(amt * 7)
        pts = []
        for k in range(repeats + 1):
            x = xl + 40 if k % 2 == 0 else xr - 40
            y = top + 30 + k * (150 / 8)
            pts.append((x, y))
        for k in range(len(pts) - 1):
            alpha = int(230 * (0.42 ** (k * 0.5)) * (0.4 + 0.6 * amt))
            c.line([pts[k], pts[k + 1]], A.with_alpha(CORAL, alpha), 2.0, glow=3 if k < 2 else 0)
            c.dot(pts[k + 1][0], pts[k + 1][1], 5 - k * 0.4, A.with_alpha("fffff4e8", alpha), glow=4)
        c.dot(pts[0][0], pts[0][1], 6, "fffff4e8", glow=5)
        c.text("PING-PONG  ·  3/16 NOTE", VW / 2, VH - 26, 13, "a0e8e6f4", "SemiBold", "ma", spacing=2)
        frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "echo_strip.png"))


def space_frames(n=8):
    frames = []
    for f in range(n):
        amt = f / (n - 1)
        c = A.Canvas(VW, VH, DISPLAY)
        stars(c, VW, VH, 30 + int(amt * 140), 60, 150)
        cx, cy = VW / 2, VH / 2 - 6
        c.glow(cx, cy, 70 + 150 * amt, "ff5a2a7a", 0.35 + 0.45 * amt)
        rings = 2 + int(amt * 7)
        for k in range(rings):
            r = 10 + (k + 1) * (7 + 8 * amt)
            alpha = int(210 * (1 - k / (rings + 1)) ** 1.4)
            c.ellipse((cx - r * 1.6, cy - r * 0.62, 3.2 * r, 1.24 * r), outline=A.with_alpha(CORAL, alpha), width=1.5,
                      glow=2.0 if k < 2 else 0)
        c.dot(cx, cy, 5, "fffff4e8", glow=5)
        c.text("ROOM", VW / 2, VH - 26, 13, "a0e8e6f4", "SemiBold", "ma", spacing=2)
        frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "space_strip.png"))


# ---- Sounds mode tile and Track Edit icon --------------------------------------------------------------------------
def browser_images():
    from PIL import Image, ImageDraw
    out = os.path.join(HERE, "browser_images")
    os.makedirs(out, exist_ok=True)
    c = A.Canvas(270, 110)
    c.gradient("ff3a2370", "ff0d0826")
    c.glow(220, 20, 150, "ffff6a4d", 0.75)
    c.glow(40, 110, 120, "ff4de0d0", 0.45)
    stars(c, 270, 110, 40, 3, 170)
    cx, cy = 135, 55
    for r in range(4):
        rx = 128 - r * 26
        ry = rx * 0.36
        c.ellipse((cx - rx, cy - ry, 2 * rx, 2 * ry), outline=A.with_alpha(RING_COL[r], 120), width=1.2)
        a = math.radians(-30 + r * 75)
        c.dot(cx + rx * math.cos(a), cy + ry * math.sin(a), 3.5, RING_COL[r], glow=4)
    c.text("ORBIT", cx, cy + 2, 50, "ff000000", "Black", "mm", spacing=4, glow=5)
    c.text("ORBIT", cx, cy, 50, "fffff0e8", "Black", "mm", spacing=4)
    tile = c.image()
    mask = Image.new("L", tile.size, 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, 269, 109], 4, fill=255)
    tile.putalpha(Image.composite(tile.getchannel("A"), mask, mask))
    tile.save(os.path.join(out, "soundsmode.png"), optimize=True)

    # Track Edit icon: the tile's night sky and orbits, close up, cut to a circle with the white arrow
    # (skin_art.track_edit_icon; docs/plugin-images.md).
    c = A.Canvas(128, 128)
    c.gradient("ff3a2370", "ff0d0826")
    c.glow(100, 24, 90, "ffff6a4d", 0.75)
    c.glow(20, 120, 80, "ff4de0d0", 0.5)
    stars(c, 128, 128, 14, 7, 170)
    for r in range(3):
        R = 58 - r * 17
        c.ellipse((64 - R, 64 - R * 0.62, 2 * R, 2 * R * 0.62), outline=A.with_alpha(RING_COL[r], 210), width=2.4)
        a = math.radians(-40 + r * 110)
        c.dot(64 + R * math.cos(a), 64 + R * 0.62 * math.sin(a), 6.0, RING_COL[r], glow=4)
    A.track_edit_icon(c, os.path.join(out, "trackedit.png"))


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    browser_images()
    pages()
    orbit_frames()
    voice_frames()
    steps_frames()
    echo_frames()
    space_frames()
    print("wrote Orbit artwork to", OUT)
