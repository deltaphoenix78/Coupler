#!/usr/bin/env python3
"""gui_layout.py - writes Orbit's layouts for the MPC desktop software into assets/:

    GUI-Popout.json       the plugin window: 2304 x 1192 design pixels, drawn at half size (1152 x 596 on screen)
    GUI-ProgramEdit.json  the Program Edit front panel (1792 x 718, 896 x 359 on screen, 12 controls)
    gui_bg.png, gui_pe_bg.png   their background art, drawn here so it matches the layout

    python examples/Orbit/gui_layout.py        (after a build, so build/params.json exists; needs Pillow)

Structure (docs/desktop-gui.md section 2): 45 parameters, 21 in view at a time.
  header    ORBIT, and the global Volume
  ORBIT     the animated orrery, Root / Scale / Rate menus, a Transport | Hold Key | Always switch, and Swing,
            Humanize, Accent, Mutate
  RINGS     A | B | C | D tabs, each in its own colour: the ring's voice picture (follows its Voice), its Voice
            menu, and its seven knobs in two rows (rhythm: Steps, Hits, Rotate, Chance; sound: Pitch, Level, Pan)
  SOUND     the echo and room pictures (follow Echo and Space), Echo, Space, Decay, Brightness

Grid (design pixels, scale 0.5): text at L.TEXT (32, 16 px = 12 pt on screen), headings in the sections' top 80 px
(L.PANEL_TOP), standard knob cells (200 x 224, 120 px knobs, 216 apart), the bottom row of knob cells at the same
height in all three sections; sections 1048 tall, 848 / 896 / 464 wide, 24 apart. The Program Edit panel keeps the
orrery, Root and Scale, each ring's Voice and Hits (140 px knobs), Decay and Volume.
"""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
from gui_builder import Layout  # noqa: E402
import skin_art as A           # noqa: E402

CORAL, INK, DIM = "ffff6a4d", "ffe8e6f4", "ff8f8ab0"
RING_COL = ["ffff6a4d", "ffffc24d", "ff4de0d0", "ffb08aff"]
ASSETS = os.path.join(HERE, "assets")
PARAMS = os.path.join(HERE, "build", "params.json")


def background(path, w, h, panels, seed=1):
    c = A.Canvas(w, h)
    c.gradient("ff141030", "ff05040e")
    c.glow(w * 0.2, h * 0.12, w * 0.45, "ff3a2a7a", 0.9)
    c.glow(w * 0.9, h * 0.95, w * 0.3, "ff5a2018", 0.6)
    import random
    rnd = random.Random(seed)
    for _ in range(int(w * h / 9000)):
        c.dot(rnd.uniform(0, w), rnd.uniform(0, h), rnd.choice([0.8, 1.0, 1.4]), A.with_alpha(INK, rnd.randint(30, 120)))
    for (x, y, pw, ph, displays) in panels:
        c.panel((x, y, pw, ph), radius=22, fill="b00c0a1e", outline="44ff6a4d", width=2, shadow=14, top_light="22ffffff")
        for (dx, dy, dw, dh) in displays:
            c.panel((dx, dy, dw, dh), radius=18, fill="ff07061a", outline="50ff6a4d", width=2)
    c.save(path)


def popout():
    L = Layout(PARAMS, accent=CORAL, text=INK, dim=DIM, background="ff07061a", panel="00000000", rule="44ff6a4d")
    T, C, G = L.TEXT, L.PANEL_TOP, 16
    KH = L.cell_height(120)                     # a knob cell: 224 tall
    W, H = 2304, 1192
    TOP, PH = 120, 1048
    ORB = (24, TOP, 848, PH)
    RNG = (896, TOP, 896, PH)
    SND = (1816, TOP, 464, PH)
    bottom = TOP + PH - 24 - KH                 # the bottom row of knob cells, the same in every section
    middle = bottom - 16 - L.ROW - KH           # the ring's rhythm row (its heading is above it)
    play = bottom - 24 - 108                   # the Play switch, above the ORBIT knobs
    orb_disp = (48, TOP + C, 800, play - 24 - (TOP + C))
    rng_disp = (920, TOP + C, 848, middle - L.ROW - 16 - (TOP + C))
    snd_h = (middle - 16 - (TOP + C)) // 2
    echo_disp = (1840, TOP + C, 416, snd_h - 8)
    space_disp = (1840, TOP + C + snd_h + 8, 416, snd_h - 8)
    background(os.path.join(ASSETS, "gui_bg.png"), W, H,
               [ORB + ([orb_disp],), RNG + ([rng_disp],), SND + ([echo_disp, space_disp],)])
    root = L.image("gui_bg.png", 0, 0, W, H)

    # header
    root += L.text("ORBIT", 40, 28, 220, 64, L.TITLE, CORAL, "Bold")
    root += L.text("generative polyrhythms  ·  four Euclidean rings of tuned percussion", 232, 28, 1100, 64, None, DIM)
    root += L.text("VOLUME", 1880, 28, 140, 64, None, DIM, "SemiBold", just="right verticallyCentred")
    root += L.knob("Volume", 2036, 24, "knob_small_uni")
    root += L.value("Volume", 2120, 28, 160, 64, just="left verticallyCentred")

    # ORBIT: the orrery, Root / Scale / Rate in the heading row, Play, then the four feel controls
    x, y, w, h = ORB
    root += L.text("ORBIT", x + 24, y + 12, 140, L.ROW, None, CORAL, "SemiBold")
    root += L.combo("Root", x + w - 24 - 548, y + 6, 128)
    root += L.combo("Scale", x + w - 24 - 408, y + 6, 248)
    root += L.combo("Rate", x + w - 24 - 148, y + 6, 148)
    dx, dy, dw, dh = orb_disp
    sh = dh - 12
    sw = int(sh * 598 / 408)
    if sw > dw - 12:
        sw = dw - 12
        sh = int(sw * 408 / 598)
    root += L.strip("orbit_anim.png", dx + (dw - sw) / 2, dy + (dh - sh) / 2, sw, sh, 12, animated=True)
    root += L.segmented("Play", x + 24, play, seg_w=264, labels=["TRANSPORT", "HOLD KEY", "ALWAYS"],
                        label="PLAY")
    knobs = (L.knob_cell("Swing", 0, 0) + L.knob_cell("Humanize", 200, 0) +
             L.knob_cell("Accent", 400, 0) + L.knob_cell("Mutate", 600, 0))
    root += L.group(knobs, x + 24, bottom, 800, KH)

    # RINGS: A | B | C | D tabs, the ring's Voice in the heading row, its picture, then rhythm and sound rows
    x, y, w, h = RNG
    root += L.text("RING", x + 24, y + 12, 100, L.ROW, None, CORAL, "SemiBold")
    root += L.tabs("ring", ["A", "B", "C", "D"], x + 132, y + 6, 88, 56)
    dx, dy, dw, dh = rng_disp
    sh = dh - 12
    sw = int(sh * 598 / 258)
    if sw > dw - 12:
        sw = dw - 12
        sh = int(sw * 258 / 598)
    for r, name in enumerate("ABCD"):
        on = L.on_tab("ring", r)
        col = RING_COL[r]
        root += L.combo(name + " Voice", x + w - 24 - 264, y + 6, 264, when=on)
        root += L.strip("voice_strip.png", dx + (dw - sw) / 2, dy + (dh - sh) / 2, sw, sh, 6, param=name + " Voice",
                        when=on)
        rhythm = (L.text("RING %s  ·  RHYTHM" % name, 0, 0, 500, L.ROW, None, col, "SemiBold") +
                  L.knob_cell(name + " Steps", 0, L.ROW, label="STEPS") +
                  L.knob_cell(name + " Hits", 216, L.ROW, label="HITS") +
                  L.knob_cell(name + " Rotate", 432, L.ROW, label="ROTATE") +
                  L.knob_cell(name + " Chance", 648, L.ROW, label="CHANCE"))
        sound = (L.text("RING %s  ·  SOUND" % name, 0, 0, 500, L.ROW, None, col, "SemiBold") +
                 L.knob_cell(name + " Pitch", 0, L.ROW, "knob_bi", label="PITCH") +
                 L.knob_cell(name + " Level", 216, L.ROW, label="LEVEL") +
                 L.knob_cell(name + " Pan", 432, L.ROW, "knob_bi", label="PAN"))
        root += L.group(rhythm, x + 24, middle - L.ROW, 848, L.ROW + KH, when=on)
        root += L.group(sound, x + 24, bottom - L.ROW, 848, L.ROW + KH, when=on)

    # SOUND: the echo and room pictures follow Echo and Space; Echo, Space, Decay, Brightness below
    x, y, w, h = SND
    root += L.text("SOUND", x + 24, y + 12, 200, L.ROW, None, CORAL, "SemiBold")
    for (dx, dy, dw, dh), strip, param in ((echo_disp, "echo_strip.png", "Echo"), (space_disp, "space_strip.png", "Space")):
        sh = dh - 8
        sw = int(sh * 598 / 258)
        if sw > dw - 8:
            sw = dw - 8
            sh = int(sw * 258 / 598)
        root += L.strip(strip, dx + (dw - sw) / 2, dy + (dh - sh) / 2, sw, sh, 8, param=param)
    root += L.group(L.knob_cell("Echo", 0, 0) + L.knob_cell("Space", 216, 0), x + 16, middle, 416, KH)
    root += L.group(L.knob_cell("Decay", 0, 0) + L.knob_cell("Brightness", 216, 0), x + 16, bottom, 416, KH)

    L.save(os.path.join(ASSETS, "GUI-Popout.json"), "Orbit", root, W, H, scale=0.5)


def program_edit():
    """The Program Edit strip (1792 x 718 design px at 0.5), 12 controls: the orrery, the key and scale, each ring's
    Voice and Hits, Decay and Volume. The rings' Level, Steps and the rest are in the plugin window."""
    P = Layout(PARAMS, accent=CORAL, text=INK, dim=DIM, background="ff07061a", panel="00000000", rule="44ff6a4d")
    W, H = 1792, 718
    ORB, RNG, SND = (16, 16, 600, 686), (632, 16, 896, 686), (1544, 16, 232, 686)
    disp = (40, 16 + P.PANEL_TOP, 552, 380)
    background(os.path.join(ASSETS, "gui_pe_bg.png"), W, H, [ORB + ([disp],), RNG + ([],), SND + ([],)], seed=2)
    pe = P.image("gui_pe_bg.png", 0, 0, W, H)

    x, y, w, h = ORB
    pe += P.text("ORBIT", x + 24, y + 12, 300, P.ROW, None, CORAL, "SemiBold")
    sw = disp[2] - 12
    sh = int(sw * 408 / 598)
    pe += P.strip("orbit_anim.png", disp[0] + 6, disp[1] + (disp[3] - sh) / 2, sw, sh, 12, animated=True)
    cy = disp[1] + disp[3] + 24
    pe += P.combo_cell("Root", x + 24, cy, 160, label="ROOT")
    pe += P.combo_cell("Scale", x + 208, cy, 344, label="SCALE")
    pe += P.text("more in the plugin window", x + 24, y + h - 16 - P.ROW, w - 48, P.ROW, None, DIM,
                 just="horizontallyCentred verticallyCentred")

    KNOB = P.kit_strip("knob_pe", "knob_uni", 140, 140)    # a size between the standard 120 and the large 160
    x, y, w, h = RNG
    top = y + P.PANEL_TOP + 40                  # each ring: its letter, Voice, then Hits
    knobs = top + 72 + 108 + 32
    pe += P.text("RINGS", x + 24, y + 12, 300, P.ROW, None, CORAL, "SemiBold")
    for r, name in enumerate("ABCD"):
        cx = x + 24 + r * 216
        pe += P.text(name, cx, top, 200, 64, P.TITLE, RING_COL[r], "Bold",
                     just="horizontallyCentred verticallyCentred")
        pe += P.combo_cell(name + " Voice", cx, top + 72, 200, label="VOICE")
        pe += P.knob_cell(name + " Hits", cx, knobs, KNOB, label="HITS")

    x, y, w, h = SND
    pe += P.text("SOUND", x + 24, y + 12, 200, P.ROW, None, CORAL, "SemiBold")
    pe += P.knob_cell("Decay", x + 16, top - 8)
    pe += P.knob_cell("Volume", x + 16, knobs + 28)     # its value in line with the rings' Hits values
    P.save(os.path.join(ASSETS, "GUI-ProgramEdit.json"), "Orbit", pe, W, H, scale=0.5)


if __name__ == "__main__":
    popout()
    program_edit()
