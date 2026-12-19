#!/usr/bin/env python3
"""gui_layout.py - writes Bloom's plugin window for the MPC desktop software into assets/:

    GUI-Popout.json   the plugin window: 2336 x 980 design pixels, drawn at half size (1168 x 490 on screen)
    gui_bg.png        its background art (rounded panels, glows, stars), drawn here so it matches the layout

    python examples/Bloom/gui_layout.py        (after a build, so build/params.json exists; needs Pillow)

Effects have no Program Edit panel (that is for instruments), so this is the only desktop layout.

Structure (docs/desktop-gui.md section 2): 20 parameters, 18 in view.
  header   BLOOM, the FLOW | FREEZE switch, Mix and Output
  CLOUD    the animated grain cloud (the same film strip as the touch UI), Sync, and the five grain controls;
           "..." swaps them for Drift and Width
  PITCH    the harmony flower (follows Harmony), the Harmony menu, Pitch, Pitch Rand, Detune, Reverse
  SPACE    Freeze's picture (flowing or frozen), Diffuse, Feedback, Tone and Duck

Grid (design pixels, drawn at half size by scale 0.5): text at L.TEXT (32, i.e. 16 px = 12 pt on screen), the name at
L.TITLE, 32 px margins, 24 px gutters; a 128 px header, then three panels 820 tall (CLOUD 1112 wide, PITCH 648,
SPACE 464) whose content starts L.PANEL_TOP (80) below their top: a display (460 tall; 228 in SPACE) above the
controls. Knob cells 200 x 224 (16 apart); PITCH's four in 150 px cells with 96 px knobs; Mix and Output 72 px.
"""

import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
from gui_builder import Layout  # noqa: E402
import skin_art as A           # noqa: E402
from PIL import ImageDraw      # noqa: E402

ROSE, INK, DIM = "fff08ad6", "fff4eaf6", "ff9a8aa6"
ASSETS = os.path.join(HERE, "assets")
PARAMS = os.path.join(HERE, "build", "params.json")


def background(path, w, h, panels):
    """Window art at design size: gradient, glows, faint stars, a rounded outlined panel per section."""
    c = A.Canvas(w, h)
    c.gradient("ff1e1030", "ff08050e")
    c.glow(w * 0.22, h * 0.1, w * 0.45, "ff6a2a7a", 0.9)
    c.glow(w * 0.88, h * 0.95, w * 0.35, "ff2a2a8a", 0.8)
    rnd = random.Random(5)
    lay = c.layer()
    d = ImageDraw.Draw(lay)
    for _ in range(160):
        x, y, r = rnd.uniform(0, w) * A.SS, rnd.uniform(0, h) * A.SS, rnd.uniform(0.6, 1.8) * A.SS
        d.ellipse([x - r, y - r, x + r, y + r], fill=(255, 220, 250, rnd.randint(25, 70)))
    c.composite(lay)
    for (x, y, pw, ph, display) in panels:
        c.panel((x, y, pw, ph), radius=22, fill="b0140a20", outline="44f08ad6", width=2, shadow=14, top_light="22ffffff")
        if display:
            dx, dy, dw, dh = display
            c.panel((dx, dy, dw, dh), radius=18, fill="ff0a0612", outline="50f08ad6", width=2)
    c.save(path)


def popout():
    L = Layout(PARAMS, accent=ROSE, text=INK, dim=DIM, background="ff0c0714", panel="00000000", rule="44f08ad6")
    W, H = 2336, 980
    M, G = 32, 24                    # margin, gutter
    TOP, PH = 128, 820               # the panels' top and height
    C = L.PANEL_TOP                  # content starts this far into a panel
    CLD = (M, TOP, 1112, PH)         # 5 knob cells of 200, 16 apart, + 24 either side
    PIT = (M + 1112 + G, TOP, 648, PH)
    SPC = (M + 1112 + G + 648 + G, TOP, 464, PH)
    cld_disp = (CLD[0] + 24, TOP + C, CLD[2] - 48, 460)
    pit_disp = (PIT[0] + 24, TOP + C, PIT[2] - 48, 460)
    spc_disp = (SPC[0] + 24, TOP + C, SPC[2] - 48, 228)
    background(os.path.join(ASSETS, "gui_bg.png"), W, H,
               [CLD + (cld_disp,), PIT + (pit_disp,), SPC + (spc_disp,)])
    root = L.image("gui_bg.png", 0, 0, W, H)

    # Header: name, the big FLOW | FREEZE switch, Mix and Output.
    root += L.text("BLOOM", 40, 26, 220, 64, L.TITLE, ROSE, "Bold")
    root += L.text("granular clouds  ·  freeze  ·  harmony", 260, 36, 600, L.ROW, None, DIM)
    root += L.segmented("Freeze", 1000, 30, seg_w=170, labels=["FLOW", "FREEZE"], title=False)
    root += L.text("MIX", 1500, 36, 90, L.ROW, None, DIM, "SemiBold", just="right verticallyCentred")
    root += L.knob("Mix", 1604, 22, "knob_small_uni")
    root += L.value("Mix", 1688, 36, 110, L.ROW, just="left verticallyCentred")
    root += L.text("OUTPUT", 1830, 36, 130, L.ROW, None, DIM, "SemiBold", just="right verticallyCentred")
    root += L.knob("Output", 1974, 22, "knob_small_uni")
    root += L.value("Output", 2058, 36, 140, L.ROW, just="left verticallyCentred")

    # CLOUD
    x, y, w, h = CLD
    root += L.text("CLOUD", x + 24, y + 14, 240, L.ROW, None, ROSE, "SemiBold")
    root += L.text("SYNC", x + w - 448, y + 12, 96, 56, None, DIM, "SemiBold", just="right verticallyCentred")
    root += L.combo("Sync", x + w - 344, y + 12)
    root += L.more_button("cloudMore", x + w - 88, y + 18)
    dx, dy, dw, dh = cld_disp
    sh = dh - 24
    sw = int(sh * 598 / 408)
    root += L.strip("cloud_anim.png", dx + (dw - sw) / 2, dy + 12, sw, sh, 12, animated=True)
    ch = L.cell_height(120)          # 224
    main = (L.knob_cell("Position", 0, 0) + L.knob_cell("Spray", 216, 0) + L.knob_cell("Size", 432, 0) +
            L.knob_cell("Density", 648, 0) + L.knob_cell("Shape", 864, 0))
    more = (L.knob_cell("Drift", 0, 0) + L.knob_cell("Width", 216, 0) +
            L.text("POSITION WANDER, STEREO SPREAD", 456, (ch - L.ROW) / 2, 600, L.ROW, None, DIM, "SemiBold"))
    ky = y + h - 24 - ch
    root += L.group(main, x + 24, ky, w - 48, ch, when=L.on_tab("cloudMore", 0))
    root += L.group(more, x + 24, ky, w - 48, ch, when=L.on_tab("cloudMore", 1))

    # PITCH
    x, y, w, h = PIT
    root += L.text("PITCH", x + 24, y + 14, 200, L.ROW, None, ROSE, "SemiBold")
    root += L.combo("Harmony", x + w - 24 - 240, y + 12)
    dx, dy, dw, dh = pit_disp
    sh = dh - 16
    sw = int(sh * 598 / 559)
    root += L.strip("harmony_strip.png", dx + (dw - sw) / 2, dy + 8, sw, sh, 8, param="Harmony")
    L.kit_strip("knob_96_uni", "knob_uni", 96, 96)       # four 96 px knobs in 150 px cells fill the 600 px row
    L.kit_strip("knob_96_bi", "knob_bi", 96, 96)
    sch = L.cell_height(96)          # 200
    root += L.group(L.knob_cell("Pitch", 0, 0, "knob_96_bi", w=150) +
                    L.knob_cell("Pitch Rand", 150, 0, "knob_96_uni", w=150, label="RAND") +
                    L.knob_cell("Detune", 300, 0, "knob_96_uni", w=150) +
                    L.knob_cell("Reverse", 450, 0, "knob_96_uni", w=150),
                    x + 24, ky + (ch - sch) / 2, 600, sch)

    # SPACE
    x, y, w, h = SPC
    root += L.text("SPACE", x + 24, y + 14, 200, L.ROW, None, ROSE, "SemiBold")
    dx, dy, dw, dh = spc_disp
    sh = dh - 12
    sw = int(sh * 598 / 559)
    root += L.strip("freeze_strip.png", dx + (dw - sw) / 2, dy + 6, sw, sh, 2, param="Freeze")
    root += L.group(L.knob_cell("Diffuse", 0, 0) + L.knob_cell("Feedback", 216, 0) +
                    L.knob_cell("Tone", 0, ch + 16, "knob_bi") + L.knob_cell("Duck", 216, ch + 16),
                    x + 24, y + h - 24 - 2 * ch - 16, 416, 2 * ch + 16)

    L.save(os.path.join(ASSETS, "GUI-Popout.json"), "Bloom", root, W, H, scale=0.5)


if __name__ == "__main__":
    popout()
