#!/usr/bin/env python3
"""art.py - draws Sympathy's artwork into assets/ (touch page backgrounds and film strips).

    python examples/Sympathy/art.py          (needs Pillow; the PNGs are committed, so building does not)

Look: deep teal, luminous mint and gold strings, like a zither by lamplight.
  page_chord.png / page_strings.png / page_changes.png   1280 x 628 touch page backgrounds
  root_strip.png      12 frames: the circle of fifths with the Root lit (follows "Root")
  chord_strip.png     12 frames: two octaves of keys from the root, the chord's tones lit and named by degree
                      (follows "Chord"; the same intervals as kChords in src/Sympathy.cpp)
  strings_anim.png    8 frames that loop ("animated": true): strings vibrating in different modes
  changes_strip.png   8 frames: the chords of each Progression, in Roman numerals (follows "Progression")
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
MINT = "ff6fe0b4"
MINT_DIM = "706fe0b4"
GOLD = "ffe8d27a"
INK = "ffeaf6f0"
MUTED = "ff86a59a"
BG_TOP, BG_BOT = "ff0d2220", "ff030908"

NOTES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]
CHORDS = [   # name, intervals, description (src/Sympathy.cpp kChords)
    ("MAJOR", [0, 4, 7], "root, major third, fifth"),
    ("MINOR", [0, 3, 7], "root, minor third, fifth"),
    ("SUS2", [0, 2, 7], "root, second, fifth"),
    ("SUS4", [0, 5, 7], "root, fourth, fifth"),
    ("MAJ7", [0, 4, 7, 11], "major triad + major seventh"),
    ("MIN7", [0, 3, 7, 10], "minor triad + minor seventh"),
    ("DOM7", [0, 4, 7, 10], "major triad + minor seventh"),
    ("MAJ9", [0, 4, 7, 11, 14], "major seventh + ninth"),
    ("MIN9", [0, 3, 7, 10, 14], "minor seventh + ninth"),
    ("ADD9", [0, 4, 7, 14], "major triad + ninth"),
    ("POWER", [0, 7], "root and fifth"),
    ("OCTAVES", [0], "the root in every octave"),
]
DEGREE = {0: "R", 2: "2", 3: "m3", 4: "3", 5: "4", 7: "5", 10: "m7", 11: "7", 14: "9"}
PROGS = [   # name, steps (roman numerals), description (src/Sympathy.cpp kProgs)
    ("OFF", ["R"], "the chord as set, held"),
    ("I-V-vi-IV", ["I", "V", "vi", "IV"], "the four-chord song"),
    ("vi-IV-I-V", ["vi", "IV", "I", "V"], "the same, starting minor"),
    ("I-vi-IV-V", ["I", "vi", "IV", "V7"], "fifties doo-wop"),
    ("ii-V-I", ["ii", "V7", "I", "I"], "the jazz cadence"),
    ("i-VI-III-VII", ["i", "VI", "III", "VII"], "epic minor"),
    ("i-iv-v-i", ["i", "iv", "v", "i"], "natural minor"),
    ("I-IV", ["I", "IV"], "two-chord vamp"),
]
DW, DH = 598, 559


# ---- touch page backgrounds -----------------------------------------------------------------------------------
def page_base():
    c = A.Canvas(A.PAGE_W, A.PAGE_H)
    c.gradient(BG_TOP, BG_BOT)
    c.glow(300, 90, 560, "ff1a5a4a", 0.9)
    c.glow(1150, 560, 460, "ff4a3a10", 0.7)
    # faint horizontal "strings" across the whole page
    lay = c.layer()
    d = ImageDraw.Draw(lay)
    s = A.SS
    for k in range(14):
        y = 30 + k * 44
        d.line([(0, y * s), (A.PAGE_W * s, (y + 6) * s)], fill=(111, 224, 180, 9), width=s)
    c.composite(lay)
    return c


def column_panel(c, col, title, first=0, last=3):
    x, y, w, h = A.column_rect(col, first, last)
    c.panel((x, y, w, h), radius=14, fill="b0081614", outline="406fe0b4", top_light="22ffffff", shadow=8)
    if title:
        c.heading(title, x + 12, 9, MINT, 17, rule_to=x + w - 4)


def display_frame(c, rect, title, heading=True):
    x, y, w, h = rect
    c.panel((x, y, w, h), radius=18, fill="ff040b0a", outline="556fe0b4", width=1.5, shadow=10)
    c.panel((x + 6, y + 6, w - 12, h - 12), radius=13, fill="00000000", outline="226fe0b4")
    if heading:
        c.heading(title, x + 14, 9, MINT, 17, rule_to=x + w - 4)


def pages():
    c = page_base()
    column_panel(c, 0, "Chord")
    column_panel(c, 1, "Register", 0, 2)
    display_frame(c, A.span_rect(2, 3, 0, 1), "Root")
    display_frame(c, A.span_rect(2, 3, 2, 3), "", heading=False)
    c.save(os.path.join(OUT, "page_chord.png"))

    c = page_base()
    column_panel(c, 0, "Strings")
    column_panel(c, 1, "Input")
    display_frame(c, A.span_rect(2, 3), "Resonance")
    c.save(os.path.join(OUT, "page_strings.png"))

    c = page_base()
    column_panel(c, 0, "Progression", 0, 2)
    display_frame(c, A.span_rect(2, 3), "Changes")
    c.save(os.path.join(OUT, "page_changes.png"))


def glows(c, dots, blur=4.0):
    lay = c.layer()
    d = ImageDraw.Draw(lay)
    s = A.SS
    for x, y, r, col in dots:
        d.ellipse([(x - r) * s, (y - r) * s, (x + r) * s, (y + r) * s], fill=col)
    c.composite(lay.copy(), blur=blur, opacity=0.9)
    c.composite(lay)


# ---- root: circle of fifths ----------------------------------------------------------------------------------
def root_frames():
    W, H = 598, 258          # rows 0-1 of columns 2-3
    cx, cy, R = W / 2 - 110, H / 2 + 4, 96
    fifths = [(i * 7) % 12 for i in range(12)]
    frames = []
    for root in range(12):
        c = A.Canvas(W, H)
        c.glow(cx, cy, 150, "ff1a6a54", 0.7)
        c.ellipse((cx - R, cy - R, 2 * R, 2 * R), outline="306fe0b4", width=1.0)
        for i, pc in enumerate(fifths):
            a = math.radians(-90 + 30 * i)
            x, y = cx + math.cos(a) * R, cy + math.sin(a) * R
            lit = pc == root
            near = pc in ((root + 7) % 12, (root + 5) % 12)   # its neighbours on the circle
            if lit:
                c.dot(x, y, 19, "ff12392e", glow=0)
                c.ellipse((x - 19, y - 19, 38, 38), outline=MINT, width=2.0, glow=6)
            c.text(NOTES[pc], x, y + 1, 21 if lit else 16, INK if lit else (GOLD if near else "70eaf6f0"),
                   "Bold" if lit else "SemiBold", "mm")
        c.text(NOTES[root], W - 150, cy - 14, 84, INK, "Bold", "mm", glow=6)
        c.text("ROOT  ·  KEY", W - 150, cy + 50, 15, MUTED, "SemiBold", "mm", spacing=2)
        frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "root_strip.png"))


# ---- chord: a keyboard of degrees ---------------------------------------------------------------------------
def chord_frames():
    W, H = 598, 258          # rows 2-3 of columns 2-3
    frames = []
    x0, y0, kw, kh = 26, 64, 546 / 15, 120   # 15 white keys = two octaves + the next root
    white_pc = [0, 2, 4, 5, 7, 9, 11]
    for name, ivs, desc in CHORDS:
        c = A.Canvas(W, H)
        c.text(name, 26, 22, 30, INK, "Bold", "lm", spacing=3, glow=4)
        c.text(desc, W - 26, 24, 15, MUTED, "Regular", "rm")
        lit = set(ivs) | ({i + 12 for i in ivs if i < 12} if name == "OCTAVES" else set())
        if name == "OCTAVES":
            lit = {0, 12, 24}
        # white keys
        for k in range(15):
            semi = 12 * (k // 7) + white_pc[k % 7]
            x = x0 + k * kw
            on = semi in lit
            c.panel((x + 1, y0, kw - 2, kh), radius=4, fill="ffd9efe6" if not on else "ffb8f5dc",
                    outline="ff0a1a16", width=1.0)
            if on:
                c.panel((x + 4, y0 + kh - 34, kw - 8, 28), radius=5, fill=MINT)
                c.text(DEGREE.get(semi % 12 if semi != 14 else 14, ""), x + kw / 2, y0 + kh - 20, 14, "ff06201a", "Bold", "mm")
        # black keys
        for k in range(14):
            if k % 7 in (2, 6):
                continue
            semi = 12 * (k // 7) + white_pc[k % 7] + 1
            x = x0 + (k + 1) * kw - kw * 0.32
            on = semi in lit
            c.panel((x, y0, kw * 0.64, kh * 0.6), radius=3, fill="ff10221e" if not on else "ff2f9f7a",
                    outline="ff050c0a", width=1.0)
            if on:
                c.text(DEGREE.get(semi % 12, ""), x + kw * 0.32, y0 + kh * 0.6 - 14, 12, INK, "Bold", "mm")
        # the strings rising from the lit keys
        for semi in sorted(lit):
            pc_pos = None
            for k in range(15):
                if 12 * (k // 7) + white_pc[k % 7] == semi:
                    pc_pos = x0 + k * kw + kw / 2
            if pc_pos is None:
                for k in range(14):
                    if 12 * (k // 7) + white_pc[k % 7] + 1 == semi:
                        pc_pos = x0 + (k + 1) * kw
            if pc_pos is not None:
                c.line([(pc_pos, y0 - 4), (pc_pos, y0 - 22)], GOLD, 1.6, glow=3)
        c.text("lit keys = the tones the strings are tuned to, repeating up the octaves", W / 2, H - 28, 14, MUTED, "Regular", "mm")
        frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "chord_strip.png"))


# ---- vibrating strings (animated) ----------------------------------------------------------------------------
def strings_frames(n=8):
    W, H = DW, DH
    rnd = random.Random(2)
    strings = []
    for k in range(12):
        strings.append(dict(y=70 + k * 34, mode=rnd.choice((1, 2, 3, 1, 2)), amp=rnd.uniform(5, 14) * (1.1 - k / 16),
                            speed=rnd.choice((1, 1, 2)), phase=rnd.uniform(0, 1), gold=k in (0, 4, 7, 11)))
    frames = []
    for f in range(n):
        t = f / n
        c = A.Canvas(W, H)
        c.glow(W / 2, 260, 260, "ff1a5a4a", 0.7)
        # bridges
        for bx in (40, W - 40):
            c.panel((bx - 6, 46, 12, 420), radius=4, fill="ff3a2e14", outline="80e8d27a", width=1.0)
        for s in strings:
            pts = []
            for i in range(81):
                x = 46 + (W - 92) * i / 80
                disp = s["amp"] * math.sin(math.pi * s["mode"] * i / 80) * math.cos(2 * math.pi * (s["speed"] * t + s["phase"]))
                pts.append((x, s["y"] + disp))
            col = GOLD if s["gold"] else MINT
            c.line(pts, col, 1.8, glow=4)
            c.dot(46, s["y"], 2.5, col)
            c.dot(W - 46, s["y"], 2.5, col)
        c.text("SYMPATHETIC STRINGS", W / 2, H - 60, 26, INK, "Bold", "mm", spacing=4, glow=4)
        c.text("the track makes the chord ring", W / 2, H - 28, 16, MUTED, "Regular", "mm")
        frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "strings_anim.png"))


# ---- progressions ----------------------------------------------------------------------------------------------
def changes_frames():
    W, H = DW, DH
    frames = []
    for name, steps, desc in PROGS:
        c = A.Canvas(W, H)
        c.glow(W / 2, 240, 260, "ff1a5a4a", 0.6)
        n = len(steps)
        if n == 1:
            boxes = [(W / 2 - 110, 120, 220, 220)]
        elif n == 2:
            boxes = [(70, 140, 200, 200), (W - 270, 140, 200, 200)]
        else:
            boxes = [(80, 60, 190, 170), (W - 270, 60, 190, 170), (W - 270, 270, 190, 170), (80, 270, 190, 170)]
        for i, (bx, by, bw, bh) in enumerate(boxes):
            minor = steps[i][0].islower()
            c.panel((bx, by, bw, bh), radius=16, fill="ff0a2a22" if not minor else "ff0a1e26",
                    outline=GOLD if i == 0 else MINT_DIM, width=2.0, shadow=6)
            c.text(steps[i], bx + bw / 2, by + bh / 2 - 8, 60 if len(steps[i]) < 3 else 48,
                   INK if i == 0 else "ffcfe8de", "Bold", "mm", glow=4 if i == 0 else 0)
            if n > 1:
                c.text(str(i + 1), bx + 16, by + 12, 15, MUTED, "SemiBold", "la")
        # arrows between the steps
        if n == 2:
            c.line([(290, 240), (W - 290, 240)], GOLD, 2.0, glow=3)
            c.line([(W - 302, 230), (W - 290, 240), (W - 302, 250)], GOLD, 2.0)
        elif n == 4:
            for (x1, y1, x2, y2) in ((282, 145, W - 282, 145), (W - 175, 242, W - 175, 258),
                                     (W - 282, 355, 282, 355), (175, 258, 175, 242)):
                c.line([(x1, y1), (x2, y2)], GOLD, 2.0, glow=3)
        c.text(name if name != "OFF" else "NO PROGRESSION", W / 2, H - 82, 28, INK, "Bold", "mm", spacing=3, glow=4)
        c.text(desc + ("" if name == "OFF" else "  ·  one chord per Change, in the key of Root"), W / 2, H - 48, 15,
               MUTED, "Regular", "mm")
        frames.append(c)
    A.film_strip(frames, os.path.join(OUT, "changes_strip.png"))


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    pages()
    root_frames()
    chord_frames()
    strings_frames()
    changes_frames()
    print("wrote Sympathy artwork to", OUT)
