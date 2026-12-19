#!/usr/bin/env python3
"""art.py - draws Cathedral's artwork into assets/ (touch page backgrounds and film strips).

    python examples/Cathedral/art.py          (needs Pillow; the PNGs are committed, so building does not)

Look: night-blue stone, pale ice-blue line work and jewel-coloured stained glass.
  page_hall.png / page_light.png / page_out.png   1280 x 628 touch page backgrounds: a panel under each Q-Link
                                                    column and a framed display for the pictures
  nave_strip.png    8 frames: a gothic nave in perspective whose arches recede further as "Size" grows (8, not
                    more: the MPC keeps a picture decoded, and 8 frames of 598 x 559 are 10.7 MB, under the 12 MB limit)
  rose_strip.png    8 frames: a stained-glass rose window that lights up, and casts rays, as "Shimmer" rises
  freeze_strip.png  2 frames: a candle (the hall breathing) and a frosted infinity (Freeze On)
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
ICE = "ff9fd4ff"
ICE_DIM = "709fd4ff"
GOLDEN = "ffffd27a"
INK = "ffe8eef8"
MUTED = "ff8a96ac"
BG_TOP, BG_BOT = "ff121a2e", "ff05070d"
GLASS = ["ffd8344c", "ff2f6bd8", "ff2fb07a", "ffe8b23a", "ff8a3fd0", "ff1fa6c8"]   # ruby, sapphire, emerald...

DW, DH = 598, 559


# ---- touch page backgrounds -----------------------------------------------------------------------------------
def page_base():
    c = A.Canvas(A.PAGE_W, A.PAGE_H)
    c.gradient(BG_TOP, BG_BOT)
    c.glow(320, 100, 540, "ff22407a", 0.9)
    c.glow(1120, 540, 460, "ff3a1a40", 0.7)
    # faint ashlar (stone block) lines
    lay = c.layer()
    d = ImageDraw.Draw(lay)
    s = A.SS
    for row in range(0, A.PAGE_H, 46):
        d.line([(0, row * s), (A.PAGE_W * s, row * s)], fill=(160, 190, 230, 10), width=s)
        off = 0 if (row // 46) % 2 else 60
        for x in range(off, A.PAGE_W, 120):
            d.line([(x * s, row * s), (x * s, (row + 46) * s)], fill=(160, 190, 230, 8), width=s)
    c.composite(lay)
    return c


def column_panel(c, col, title, first=0, last=3):
    x, y, w, h = A.column_rect(col, first, last)
    c.panel((x, y, w, h), radius=14, fill="b00a1020", outline="409fd4ff", top_light="22ffffff", shadow=8)
    if title:
        c.heading(title, x + 12, 9, ICE, 17, rule_to=x + w - 4)


def display_frame(c, rect, title):
    x, y, w, h = rect
    # a pointed (gothic) top edge drawn as a thin rule above the frame's title strip
    c.panel((x, y, w, h), radius=18, fill="ff05080f", outline="559fd4ff", width=1.5, shadow=10)
    c.panel((x + 6, y + 6, w - 12, h - 12), radius=13, fill="00000000", outline="229fd4ff")
    c.heading(title, x + 14, 9, ICE, 17, rule_to=x + w - 4)


def pages():
    disp = A.span_rect(2, 3)
    c = page_base()
    column_panel(c, 0, "Space")
    column_panel(c, 1, "Tone")
    display_frame(c, disp, "Nave")
    c.save(os.path.join(OUT, "page_hall.png"))

    c = page_base()
    column_panel(c, 0, "Shimmer")
    column_panel(c, 1, "Hold", 0, 0)
    display_frame(c, disp, "Rose Window")
    c.save(os.path.join(OUT, "page_light.png"))

    c = page_base()
    column_panel(c, 0, "Output")
    column_panel(c, 1, "Hold", 0, 0)
    display_frame(c, disp, "Freeze")
    c.save(os.path.join(OUT, "page_out.png"))


# ---- helpers ------------------------------------------------------------------------------------------------------
def gothic_arch(xl, xr, ys):
    """Points of an equilateral pointed arch springing at height ys between xl and xr (left to right)."""
    span = xr - xl
    pts = []
    for i in range(25):   # left half: centred on the right springing point
        th = math.radians(180 - 60 * i / 24)
        pts.append((xr + span * math.cos(th), ys - span * math.sin(th)))
    for i in range(25):   # right half: centred on the left springing point
        th = math.radians(60 - 60 * i / 24)
        pts.append((xl + span * math.cos(th), ys - span * math.sin(th)))
    return pts


def glows(c, dots, blur=5.0):
    lay = c.layer()
    d = ImageDraw.Draw(lay)
    s = A.SS
    for x, y, r, col in dots:
        d.ellipse([(x - r) * s, (y - r) * s, (x + r) * s, (y + r) * s], fill=col)
    c.composite(lay.copy(), blur=blur, opacity=0.9)
    c.composite(lay)


# ---- the nave ----------------------------------------------------------------------------------------------------
def nave_frames(n=8):
    frames = []
    W, H = DW, DH
    vx, vy = W / 2, 290          # vanishing point
    for f in range(n):
        size = f / (n - 1)
        c = A.Canvas(W, H)
        c.glow(vx, vy - 20, 140 + 120 * size, "ff3a5aa0", 0.9)
        bays = 3 + int(round(size * 8))
        depth = 1.0 + 6.0 * size      # how far the last bay is
        floor_y = 450
        # floor lines converging on the vanishing point
        for k in range(-5, 6):
            c.line([(vx + k * 130, floor_y + 60), (vx + k * 6, vy + 40)], "18cfe4ff", 1.0)
        # the far window: stained glass, smaller as the hall grows
        sc = 1.0 / depth
        ww = 70 * sc + 18
        wpts = gothic_arch(vx - ww / 2, vx + ww / 2, vy + 30 * sc + 6)
        c.polygon(wpts + [(vx + ww / 2, vy + 60 * sc + 12), (vx - ww / 2, vy + 60 * sc + 12)],
                  fill="ff1a2a50", outline=GOLDEN, width=1.2, glow=6)
        for i, col in enumerate(GLASS[:4]):
            c.dot(vx + (i - 1.5) * ww * 0.2, vy + 10 * sc, max(1.5, 5 * sc + 1), col, glow=4)
        # bays: pairs of columns with a pointed arch, from far to near
        def bay(z):
            k = 1.0 / z
            return vx - 150 * k, vx + 150 * k, vy - 10 * k, vy + (floor_y - vy) * k, k
        for b in range(bays, 0, -1):
            z = 1.0 + (b - 1) * (depth / bays) * 1.2
            xl, xr, spring, base, s = bay(z)
            alpha = int(60 + 190 * s)
            col = A.with_alpha(A.rgba(ICE), alpha)
            c.line([(xl, base), (xl, spring)], col, 1.0 + 2.0 * s, glow=3 * s)
            c.line([(xr, base), (xr, spring)], col, 1.0 + 2.0 * s, glow=3 * s)
            c.line(gothic_arch(xl, xr, spring), col, 1.0 + 2.0 * s, glow=4 * s)
            if b > 1:   # vault ribs to the next bay
                nxl, nxr, nspring, _, _ = bay(1.0 + (b - 2) * (depth / bays) * 1.2)
                rib = A.with_alpha(A.rgba(ICE), alpha // 3)
                c.line([(xl, spring), (nxl, nspring)], rib, 1.0)
                c.line([(xr, spring), (nxr, nspring)], rib, 1.0)
        # dust motes in the light
        rnd = random.Random(f)
        glows(c, [(vx + rnd.gauss(0, 60), vy + rnd.gauss(0, 70), rnd.uniform(0.6, 1.6),
                   (255, 236, 200, rnd.randint(60, 160))) for _ in range(40)], blur=3)
        label = ["CHAPEL", "CHAPEL", "HALL", "HALL", "CHURCH", "CATHEDRAL", "CATHEDRAL", "BASILICA"][f * 8 // n]
        c.text(label, W / 2, H - 52, 32, INK, "Bold", "mm", spacing=5, glow=5)
        frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "nave_strip.png"))


# ---- the rose window -----------------------------------------------------------------------------------------
def rose_frames(n=8):
    frames = []
    W, H = DW, DH
    cx, cy, R = W / 2, 240, 170
    for f in range(n):
        light = f / (n - 1)
        c = A.Canvas(W, H)
        # rays of light falling from the window
        if light > 0:
            lay = c.layer()
            d = ImageDraw.Draw(lay)
            s = A.SS
            for k in range(9):
                a = math.radians(90 + 7 * (k - 4))
                spread = math.radians(2.2)
                x0, y0 = cx, cy
                p1 = (x0 + 330 * math.cos(a - spread), y0 + 330 * math.sin(a - spread))
                p2 = (x0 + 330 * math.cos(a + spread), y0 + 330 * math.sin(a + spread))
                col = A.rgba(GLASS[k % len(GLASS)])
                d.polygon([(x0 * s, y0 * s), (p1[0] * s, p1[1] * s), (p2[0] * s, p2[1] * s)],
                          fill=(col[0], col[1], col[2], int(70 * light)))
            c.composite(lay, blur=12)
        c.glow(cx, cy, R * 1.6, "ff4a6ac0", 0.3 + 0.9 * light)
        # glass: outer ring of 16 lights, inner ring of 8 petals, a centre
        def seg(r0, r1, a0, a1, colour, bright):
            pts = A.arc_points(cx, cy, r1, r1, a0, a1, 12) + list(reversed(A.arc_points(cx, cy, r0, r0, a0, a1, 12)))
            base = A.rgba(colour)
            dark = A.mix(base, (8, 10, 20, 255), 0.82 - 0.75 * bright)
            c.polygon(pts, fill=dark, outline="ff0c0f18", width=2.0)
        for k in range(16):
            seg(R * 0.66, R * 0.98, -90 + k * 22.5 + 1.5, -90 + (k + 1) * 22.5 - 1.5, GLASS[k % 6], light)
        for k in range(8):
            seg(R * 0.28, R * 0.62, -90 + k * 45 + 2, -90 + (k + 1) * 45 - 2, GLASS[(k + 3) % 6], light)
        c.ellipse((cx - R * 0.25, cy - R * 0.25, R * 0.5, R * 0.5), fill=A.mix(A.rgba(GOLDEN), (10, 10, 20, 255), 0.8 - 0.7 * light),
                  outline="ff0c0f18", width=2.0)
        # stone tracery
        for r in (0.26, 0.64, 1.0):
            c.ellipse((cx - R * r, cy - R * r, 2 * R * r, 2 * R * r), outline=ICE_DIM, width=2.0, glow=2 + 4 * light)
        for k in range(16):
            a = math.radians(-90 + k * 22.5)
            c.line([(cx + math.cos(a) * R * 0.64, cy + math.sin(a) * R * 0.64), (cx + math.cos(a) * R, cy + math.sin(a) * R)], ICE_DIM, 1.4)
        # sparks rising (the shimmer)
        rnd = random.Random(11)
        sparks = []
        for _ in range(int(80 * light)):
            x = cx + rnd.gauss(0, 120)
            y = cy - R - rnd.uniform(0, 60) + rnd.gauss(0, 50) + 120
            sparks.append((x, y - rnd.uniform(0, 150), rnd.uniform(0.7, 2.2), (255, 240, 210, rnd.randint(90, 230))))
        if sparks:
            glows(c, sparks, blur=3)
        c.text("SHIMMER", W / 2, H - 82, 32, INK, "Bold", "mm", spacing=5, glow=4 + 4 * light)
        c.text("%d %%" % round(light * 100), W / 2, H - 46, 18, MUTED, "SemiBold", "mm")
        frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "rose_strip.png"))


# ---- freeze ---------------------------------------------------------------------------------------------------
def freeze_frames():
    W, H = DW, DH
    frames = []
    c = A.Canvas(W, H)
    c.glow(W / 2, 230, 220, "ff8a5a20", 0.9)
    # candle
    c.panel((W / 2 - 22, 250, 44, 150), radius=6, fill="ffe8e0cc", outline="ffb8a888", width=1.0)
    c.line([(W / 2, 250), (W / 2, 236)], "ff302820", 2.0)
    flame = [(W / 2 + 18 * math.sin(math.pi * t) * (1 - t) ** 0.6 * (1 if i < 21 else -1),
              236 - 70 * t) for i, t in enumerate([j / 20 for j in range(21)] + [1 - j / 20 for j in range(21)])]
    c.polygon(flame, fill="ffffc860", outline="ffffe8a0", width=1.0, glow=14)
    c.text("RINGING", W / 2, H - 92, 32, INK, "Bold", "mm", spacing=5, glow=5)
    c.text("the hall breathes and fades", W / 2, H - 56, 17, MUTED, "Regular", "mm")
    frames.append(c)

    c = A.Canvas(W, H)
    c.glow(W / 2, 230, 260, "ff2a6aa0", 0.9)
    pts = []
    for i in range(201):   # a lemniscate
        t = 2 * math.pi * i / 200
        d = 1 + math.sin(t) ** 2
        pts.append((W / 2 + 170 * math.cos(t) / d, 230 + 170 * math.sin(t) * math.cos(t) / d))
    c.line(pts, "ffd8f0ff", 5.0, glow=10)
    rnd = random.Random(4)
    glows(c, [(W / 2 + rnd.gauss(0, 150), 230 + rnd.gauss(0, 80), rnd.uniform(0.6, 2.0),
               (210, 236, 255, rnd.randint(70, 200))) for _ in range(110)], blur=3)
    c.text("FROZEN", W / 2, H - 92, 32, "ffe6f6ff", "Bold", "mm", spacing=6, glow=6)
    c.text("the tail holds forever", W / 2, H - 56, 17, MUTED, "Regular", "mm")
    frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "freeze_strip.png"))


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    pages()
    nave_frames()
    rose_frames()
    freeze_frames()
    print("wrote Cathedral artwork to", OUT)
