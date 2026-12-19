#!/usr/bin/env python3
"""art.py - draws Bloom's artwork into assets/ (touch page backgrounds and film strips).

    python examples/Bloom/art.py          (needs Pillow; the PNGs are committed, so building does not)

Look: a plum night sky with glowing orchid and violet grains.
  page_cloud.png / page_pitch.png / page_space.png   1280 x 628 touch page backgrounds: a panel under each Q-Link
                                                       column (exactly where the MPC draws its focus rectangle) and
                                                       a framed display for the pictures
  cloud_anim.png     12 frames that loop ("animated": true): grains rising from the capture buffer into a drifting
                     cloud. Shown on the CLOUD page.
  harmony_strip.png  8 frames, one per Harmony: a flower whose petals are the intervals the grains may pick
                     (the same sets as kHarmonyMask in src/Bloom.cpp). Follows "Harmony".
  freeze_strip.png   2 frames: flowing streams (Freeze Off) and an ice crystal (Freeze On). Follows "Freeze".
"""

import math
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import skin_art as A                      # noqa: E402
from PIL import ImageDraw                 # noqa: E402

OUT = os.path.join(HERE, "assets")
ROSE = "fff08ad6"
ROSE_DIM = "80f08ad6"
VIOLET = "ffa58bff"
ICE = "ffbfe8ff"
INK = "fff4eaf6"
MUTED = "ff9a8aa6"
BG_TOP, BG_BOT = "ff1e1030", "ff08050e"

CLOUD_W, CLOUD_H = 598, 408        # span of columns 2-3, rows 0-2, less the padding
DISP_W, DISP_H = 598, 559          # span of columns 2-3, all rows

# Harmony sets: semitones within the octave (src/Bloom.cpp kHarmonyMask)
HARMONY = [
    ("FREE", "any pitch within Pitch Rand", None),
    ("OCTAVES", "octaves up and down", [0]),
    ("OCT UP", "octaves up only  ·  shimmer", [0]),
    ("FIFTHS", "roots and fifths", [0, 7]),
    ("MAJOR", "major triad", [0, 4, 7]),
    ("MINOR", "minor triad", [0, 3, 7]),
    ("SUS4", "suspended fourth", [0, 5, 7]),
    ("PENTA", "major pentatonic", [0, 2, 4, 7, 9]),
]
INTERVAL_NAMES = ["R", "m2", "M2", "m3", "M3", "4", "b5", "5", "m6", "M6", "m7", "M7"]


# ---- touch page backgrounds -----------------------------------------------------------------------------------
def page_base(seed=1):
    c = A.Canvas(A.PAGE_W, A.PAGE_H)
    c.gradient(BG_TOP, BG_BOT)
    c.glow(300, 90, 560, "ff6a2a7a", 0.9)
    c.glow(1150, 560, 460, "ff2a2a8a", 0.8)
    # a few faint stars
    rnd = random.Random(seed)
    lay = c.layer()
    d = ImageDraw.Draw(lay)
    for _ in range(90):
        x, y = rnd.uniform(0, A.PAGE_W) * A.SS, rnd.uniform(0, A.PAGE_H) * A.SS
        r = rnd.uniform(0.6, 1.6) * A.SS
        d.ellipse([x - r, y - r, x + r, y + r], fill=(255, 220, 250, rnd.randint(25, 70)))
    c.composite(lay)
    return c


def column_panel(c, col, title, first=0, last=3):
    x, y, w, h = A.column_rect(col, first, last)
    c.panel((x, y, w, h), radius=14, fill="b0140a20", outline="40f08ad6", top_light="22ffffff", shadow=8)
    if title:   # headings sit in the strip above the top row
        c.heading(title, x + 12, 9, ROSE, 17, rule_to=x + w - 4)


def display_frame(c, rect, title):
    x, y, w, h = rect
    c.panel((x, y, w, h), radius=18, fill="ff0a0612", outline="55f08ad6", width=1.5, shadow=10)
    c.panel((x + 6, y + 6, w - 12, h - 12), radius=13, fill="00000000", outline="22f08ad6")
    c.heading(title, x + 14, 9, ROSE, 17, rule_to=x + w - 4)


def pages():
    c = page_base(1)
    column_panel(c, 0, "Time")
    column_panel(c, 1, "Grain")
    display_frame(c, A.span_rect(2, 3, 0, 2), "Cloud")
    column_panel(c, 2, None, 3, 3)
    column_panel(c, 3, None, 3, 3)
    c.save(os.path.join(OUT, "page_cloud.png"))

    c = page_base(2)
    column_panel(c, 0, "Pitch")
    column_panel(c, 1, "Direction", 0, 0)
    display_frame(c, A.span_rect(2, 3), "Harmony")
    c.save(os.path.join(OUT, "page_pitch.png"))

    c = page_base(3)
    column_panel(c, 0, "Space")
    column_panel(c, 1, "Output", 0, 2)
    display_frame(c, A.span_rect(2, 3), "Freeze")
    c.save(os.path.join(OUT, "page_space.png"))


# ---- particles: drawn in one layer, then a blurred copy for the glow --------------------------------------------
def particles(c, dots, glow=6.0, glow_opacity=0.9):
    """dots: (x, y, r, (r, g, b, a)). One sharp layer and one blurred halo: fast, and soft like light."""
    lay = c.layer()
    d = ImageDraw.Draw(lay)
    for x, y, r, col in dots:
        s = A.SS
        d.ellipse([(x - r) * s, (y - r) * s, (x + r) * s, (y + r) * s], fill=col)
    c.composite(lay.copy(), blur=glow, opacity=glow_opacity)
    c.composite(lay)


def palette(t):
    """orchid -> violet -> pale ice, t in 0..1."""
    a, b, w = A.rgba(ROSE), A.rgba(VIOLET), A.rgba("fffff0fa")
    if t < 0.6:
        return A.mix(a, b, t / 0.6)
    return A.mix(b, w, (t - 0.6) / 0.4)


def hann_arc(c, x, base, w, h, colour, width=1.6):
    pts = [(x + w * i / 40, base - h * (0.5 - 0.5 * math.cos(2 * math.pi * i / 40))) for i in range(41)]
    c.line(pts, colour, width, glow=3.0)


# ---- the animated cloud ----------------------------------------------------------------------------------------
def cloud_frames(n=12):
    rnd = random.Random(7)
    W, H = CLOUD_W, CLOUD_H
    base = H - 58                                   # the capture buffer's waveform line
    cx, cy = W * 0.5, H * 0.40
    grains = []
    for _ in range(150):
        r = abs(rnd.gauss(0, 1)) ** 0.8
        ang = rnd.uniform(0, 2 * math.pi)
        grains.append(dict(
            x=cx + math.cos(ang) * r * W * 0.27, y=cy + math.sin(ang) * r * H * 0.20,
            orbit=rnd.uniform(4, 18), phase=rnd.uniform(0, 1), speed=rnd.choice((1, 1, 2)),
            size=rnd.uniform(1.2, 4.2) * (1.2 - 0.4 * min(1, r)), hue=rnd.uniform(0, 1),
            blink=rnd.uniform(0, 1)))
    wave = [(14 + (W - 28) * i / 300,
             base + 13 * math.sin(i * 0.31) * math.sin(i * 0.047) * (0.5 + 0.5 * math.sin(i * 0.013)))
            for i in range(301)]
    windows = [(rnd.uniform(0.05, 0.8), rnd.uniform(40, 110), rnd.uniform(0, 1)) for _ in range(6)]
    frames = []
    for f in range(n):
        t = f / n
        c = A.Canvas(W, H)
        c.glow(cx, cy, 250, "ff8a2a9a", 0.55 + 0.1 * math.sin(2 * math.pi * t))
        # the capture buffer: waveform, and the write head on the right
        c.line(wave, "55f08ad6", 1.2)
        c.line([(W - 18, base - 30), (W - 18, base + 30)], "c0fff0fa", 1.6, glow=3.0)
        c.text("NOW", W - 26, base + 22, 12, MUTED, "SemiBold", "ra", spacing=1.5)
        c.text("CAPTURE BUFFER", 16, base + 22, 12, MUTED, "SemiBold", "la", spacing=1.5)
        # grain windows riding the buffer, each rising as it plays
        for (pos, w, ph) in windows:
            life = (t + ph) % 1.0
            x = 14 + (W - 120) * pos
            h = 46 * math.sin(math.pi * life)
            hann_arc(c, x, base, w, h, A.with_alpha(A.rgba(ROSE), int(70 + 150 * math.sin(math.pi * life))))
            # a spark travelling from the window up into the cloud
            sy = base - 50 - (base - 50 - cy) * life
            c.dot(x + w / 2 + 30 * math.sin(6.28 * life), sy, 2.2, "e0fff0fa", glow=3)
        dots = []
        for gr in grains:
            a = 2 * math.pi * (gr["speed"] * t + gr["phase"])
            x = gr["x"] + math.cos(a) * gr["orbit"]
            y = gr["y"] + math.sin(a) * gr["orbit"] * 0.6
            b = 0.5 + 0.5 * math.sin(2 * math.pi * (t + gr["blink"]))     # each grain's envelope
            col = palette(gr["hue"])
            dots.append((x, y, gr["size"] * (0.55 + 0.6 * b), A.with_alpha(col, int(60 + 195 * b))))
        particles(c, dots, glow=5.0)
        frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "cloud_anim.png"))


# ---- the harmony flower ---------------------------------------------------------------------------------------
def petal(c, cx, cy, angle, length, width, fill, outline, glow=6.0):
    a = math.radians(angle)
    ux, uy = math.cos(a), math.sin(a)
    px, py = -uy, ux
    pts = []
    for i in range(41):
        s = i / 40
        r = length * s
        wd = width * math.sin(math.pi * s) ** 0.8 * (1 - 0.25 * s)
        pts.append((cx + ux * r + px * wd, cy + uy * r + py * wd))
    for i in range(40, -1, -1):
        s = i / 40
        r = length * s
        wd = width * math.sin(math.pi * s) ** 0.8 * (1 - 0.25 * s)
        pts.append((cx + ux * r - px * wd, cy + uy * r - py * wd))
    c.polygon(pts, fill=fill, outline=outline, width=1.6, glow=glow)


def harmony_frames():
    frames = []
    W, H = DISP_W, DISP_H
    cx, cy, R = W / 2, 228, 138
    for name, desc, notes in HARMONY:
        c = A.Canvas(W, H)
        c.glow(cx, cy, 260, "ff7a2a8a", 0.7)
        # the chromatic ring
        c.ellipse((cx - R - 30, cy - R - 30, 2 * R + 60, 2 * R + 60), outline="30f08ad6", width=1.0)
        for k in range(12):
            ang = -90 + 30 * k
            a = math.radians(ang)
            lit = notes is not None and k in notes
            lx, ly = cx + math.cos(a) * (R + 58), cy + math.sin(a) * (R + 58)
            c.text(INTERVAL_NAMES[k], lx, ly, 17, INK if lit else "60f4eaf6", "SemiBold" if lit else "Regular", "mm")
            tx, ty = cx + math.cos(a) * (R + 30), cy + math.sin(a) * (R + 30)
            c.dot(tx, ty, 3.2 if lit else 1.8, ROSE if lit else "50f08ad6", glow=3 if lit else 0)
        if notes is None:
            # Free: a continuous halo, every direction possible
            for i in range(3):
                rr = R * (0.55 + 0.2 * i)
                c.ellipse((cx - rr, cy - rr, 2 * rr, 2 * rr), outline=A.with_alpha(A.rgba(ROSE), 170 - 40 * i), width=2.0, glow=6)
            for k in range(24):
                petal(c, cx, cy, -90 + 15 * k, R * 0.9, 9, "30a58bff", "60f08ad6", glow=0)
        else:
            for k in range(12):
                if k not in notes:
                    petal(c, cx, cy, -90 + 30 * k, R * 0.55, 10, "10a58bff", "22f08ad6", glow=0)
            for k in notes:
                length = R if k == 0 else R * 0.86
                petal(c, cx, cy, -90 + 30 * k, length, 30 if k == 0 else 25, "b0602a8a", ROSE)
            if name in ("OCTAVES", "OCT UP"):
                # octave arrows on the root petal
                for i, dy in enumerate((-1, 1) if name == "OCTAVES" else (-1,)):
                    y0 = cy - R - 2 if dy < 0 else cy + 40
                    for j in range(2):
                        yy = y0 + dy * (8 + 12 * j) if dy < 0 else y0 + 12 * j
                        c.line([(cx - 12, yy + 8 * (-dy)), (cx, yy), (cx + 12, yy + 8 * (-dy))], ICE, 2.0, glow=3)
                c.text("+12  +24" if name == "OCT UP" else "±12  ±24", cx + 40, cy - R + 8, 15, ICE, "SemiBold", "la")
        c.dot(cx, cy, 9, "fffff0fa", glow=8)
        c.text(name, cx, H - 82, 34, INK, "Bold", "mm", spacing=4, glow=5)
        c.text(desc, cx, H - 48, 17, MUTED, "Regular", "mm")
        frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "harmony_strip.png"))


# ---- freeze: flowing vs frozen --------------------------------------------------------------------------------
def snowflake(c, cx, cy, r, colour):
    for k in range(6):
        a = math.radians(-90 + 60 * k)
        ux, uy = math.cos(a), math.sin(a)
        c.line([(cx, cy), (cx + ux * r, cy + uy * r)], colour, 2.6, glow=6)
        for f, s in ((0.45, 0.32), (0.7, 0.22)):
            bx, by = cx + ux * r * f, cy + uy * r * f
            for side in (-1, 1):
                b = a + side * math.radians(55)
                c.line([(bx, by), (bx + math.cos(b) * r * s, by + math.sin(b) * r * s)], colour, 2.0, glow=4)
    c.polygon([(cx + math.cos(math.radians(-90 + 60 * k)) * r * 0.2, cy + math.sin(math.radians(-90 + 60 * k)) * r * 0.2)
               for k in range(6)], fill="40bfe8ff", outline=colour, width=1.6)


def freeze_frames():
    W, H = DISP_W, DISP_H
    rnd = random.Random(3)
    frames = []
    # Off: streams flowing left to right, carrying grains
    c = A.Canvas(W, H)
    c.glow(W / 2, 250, 280, "ff7a2a8a", 0.6)
    for k in range(9):
        y0 = 110 + k * 32
        amp = 18 + 10 * math.sin(k)
        pts = [(30 + (W - 60) * i / 120, y0 + amp * math.sin(i * 0.09 + k * 0.7)) for i in range(121)]
        c.line(pts, A.with_alpha(A.rgba(ROSE if k % 2 else VIOLET), 110), 1.6, glow=3)
        dots = []
        for i in range(10):
            j = rnd.randint(0, 120)
            x, y = pts[j]
            dots.append((x, y, rnd.uniform(1.5, 3.5), A.with_alpha(palette(rnd.random()), 220)))
        particles(c, dots, glow=4)
    for k in range(3):   # arrows
        x = 150 + 150 * k
        c.line([(x, 432), (x + 50, 432)], "90f4eaf6", 2.0)
        c.line([(x + 40, 424), (x + 50, 432), (x + 40, 440)], "90f4eaf6", 2.0)
    c.text("RECORDING", W / 2, H - 92, 34, INK, "Bold", "mm", spacing=4, glow=5)
    c.text("new sound flows into the cloud", W / 2, H - 56, 17, MUTED, "Regular", "mm")
    frames.append(c)

    # On: an ice crystal holding the cloud still
    c = A.Canvas(W, H)
    c.glow(W / 2, 250, 300, "ff2a6a9a", 0.8)
    dots = []
    for _ in range(140):
        a = rnd.uniform(0, 2 * math.pi)
        r = 60 + abs(rnd.gauss(0, 1)) * 110
        dots.append((W / 2 + math.cos(a) * r * 1.3, 250 + math.sin(a) * r * 0.85, rnd.uniform(0.8, 2.6),
                     A.with_alpha(A.mix(A.rgba(ICE), A.rgba(VIOLET), rnd.random() * 0.6), rnd.randint(90, 230))))
    particles(c, dots, glow=4)
    snowflake(c, W / 2, 250, 150, ICE)
    c.text("FROZEN", W / 2, H - 92, 34, "ffe6f6ff", "Bold", "mm", spacing=6, glow=6)
    c.text("the cloud plays what it holds, forever", W / 2, H - 56, 17, MUTED, "Regular", "mm")
    frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "freeze_strip.png"))


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    pages()
    cloud_frames()
    harmony_frames()
    freeze_frames()
    print("wrote Bloom artwork to", OUT)
