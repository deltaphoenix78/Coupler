#!/usr/bin/env python3
"""gui_layout.py - writes Sympathy's plugin window for the MPC desktop software into assets/:

    GUI-Popout.json   the plugin window: 2400 x 1084 design pixels, drawn at half size (1200 x 542 on screen)
    gui_bg.png        its background art, drawn here so it matches the layout

    python examples/Sympathy/gui_layout.py     (after a build, so build/params.json exists; needs Pillow)

Effects have no Program Edit panel (that is for instruments), so this is the only desktop layout.

Structure (docs/desktop-gui.md section 2): 18 parameters, 14 in view.
  header    SYMPATHY, Mix and Output
  CHORD     the circle of fifths (follows Root) and the keyboard of chord tones (follows Chord); the Root and
            Chord menus, a Close | Open | Wide switch, Notes and Octave
  STRINGS   the vibrating strings (animated), a String | Hollow | Metal switch, Decay, Brightness, Detune;
            "..." swaps them for Excite, Low Cut, Width and Duck
  CHANGES   the progression chart (follows Progression), its menu, the Change switch and Glide

Grid (design pixels, drawn at half size by scale 0.5): text at L.TEXT (32, i.e. 16 px = 12 pt on screen), the title
at 64; 32 px margins, 24 px gutters; a 120 px header, then three panels 932 tall (CHORD 880 wide, STRINGS 800,
CHANGES 608) with their content L.PANEL_TOP below the top; the pictures' displays are 280 (CHORD), 480 (STRINGS) and
440 (CHANGES) tall; knob cells 200 x 224 (120 px knobs) on one row 676 into every panel; 56 px segments and menus;
Mix and Output are 72 px knobs in the header.
"""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
from gui_builder import Layout  # noqa: E402
import skin_art as A           # noqa: E402
from PIL import ImageDraw      # noqa: E402

MINT, INK, DIM = "ff6fe0b4", "ffeaf6f0", "ff86a59a"
ASSETS = os.path.join(HERE, "assets")
PARAMS = os.path.join(HERE, "build", "params.json")


def background(path, w, h, panels):
    c = A.Canvas(w, h)
    c.gradient("ff0d2220", "ff030908")
    c.glow(w * 0.22, h * 0.1, w * 0.45, "ff1a5a4a", 0.9)
    c.glow(w * 0.88, h * 0.95, w * 0.35, "ff4a3a10", 0.7)
    lay = c.layer()
    d = ImageDraw.Draw(lay)
    s = A.SS
    for k in range(h // 48 + 1):
        y = 40 + k * 48
        d.line([(0, y * s), (w * s, (y + 8) * s)], fill=(111, 224, 180, 9), width=s)
    c.composite(lay)
    for (x, y, pw, ph, displays) in panels:
        c.panel((x, y, pw, ph), radius=22, fill="b0081614", outline="446fe0b4", width=2, shadow=14, top_light="22ffffff")
        for (dx, dy, dw, dh) in displays:
            c.panel((dx, dy, dw, dh), radius=18, fill="ff040b0a", outline="506fe0b4", width=2)
    c.save(path)


def popout():
    L = Layout(PARAMS, accent=MINT, text=INK, dim=DIM, background="ff061210", panel="00000000", rule="446fe0b4")
    W, H = 2400, 1084
    M, G = 32, 24                      # margin, gutter
    TOP, PH = 120, 932                 # the three panels
    C = L.PANEL_TOP                    # content starts this far into a panel
    KR = 676                           # the knob row, the same in every panel
    CH = (M, TOP, 880, PH)
    ST = (M + 880 + G, TOP, 800, PH)
    CG = (M + 880 + G + 800 + G, TOP, 608, PH)
    root_disp = (CH[0] + 24, TOP + C, 832, 280)
    chord_disp = (CH[0] + 24, TOP + C + 292, 832, 280)
    str_disp = (ST[0] + 24, TOP + C, 752, 480)
    chg_disp = (CG[0] + 24, TOP + C, 560, 440)
    background(os.path.join(ASSETS, "gui_bg.png"), W, H,
               [CH + ([root_disp, chord_disp],), ST + ([str_disp],), CG + ([chg_disp],)])
    root = L.image("gui_bg.png", 0, 0, W, H)

    def heading(text, x, y):
        return L.text(text, x + 24, y + 12, 260, L.ROW, None, MINT, "SemiBold")

    # Header: title, and the two global controls at the right.
    root += L.text("SYMPATHY", 40, 20, 360, 80, 64, MINT, "Bold")
    root += L.text("chord resonator  ·  24 tuned strings", 400, 38, 600, L.ROW, None, DIM)
    root += L.text("MIX", 1616, 38, 92, L.ROW, None, DIM, "SemiBold", just="right verticallyCentred")
    root += L.knob("Mix", 1720, 24, "knob_small_uni")
    root += L.value("Mix", 1804, 38, 140, L.ROW, just="left verticallyCentred")
    root += L.text("OUTPUT", 1976, 38, 148, L.ROW, None, DIM, "SemiBold", just="right verticallyCentred")
    root += L.knob("Output", 2136, 24, "knob_small_uni")
    root += L.value("Output", 2220, 38, 148, L.ROW, just="left verticallyCentred")

    # CHORD
    x, y, w, h = CH
    root += heading("CHORD", x, y)
    root += L.combo("Root", x + w - 24 - 240 - 16 - 160, y + 6, 160, 56)
    root += L.combo("Chord", x + w - 24 - 240, y + 6, 240, 56)
    for (dx, dy, dw, dh), strip, frames, param in ((root_disp, "root_strip.png", 12, "Root"),
                                                    (chord_disp, "chord_strip.png", 12, "Chord")):
        sh = dh - 12
        sw = int(sh * 598 / 258)
        root += L.strip(strip, dx + (dw - sw) / 2, dy + 6, sw, sh, frames, param=param)
    # Voicing's segments centred on the knobs beside it (knob centre KR + ROW + GAP + 60)
    root += L.segmented("Voicing", x + 24, y + KR + 32, seg_w=140, label="VOICING")
    root += L.group(L.knob_cell("Notes", 0, 0, w=180) + L.knob_cell("Octave", 180, 0, w=180),
                    x + w - 24 - 360, y + KR, 360, 224)

    # STRINGS
    x, y, w, h = ST
    root += heading("STRINGS", x, y)
    root += L.more_button("strMore", x + w - 24 - 64, y + 12)
    dx, dy, dw, dh = str_disp
    sh = dh - 12
    sw = int(sh * 598 / 559)
    root += L.strip("strings_anim.png", dx + (dw - sw) / 2, dy + 6, sw, sh, 8, animated=True)
    root += L.segmented("Type", x + (w - 600) / 2, y + 584, seg_w=200, title=False, when=L.on_tab("strMore", 0))
    main = L.knob_cell("Decay", 25, 0) + L.knob_cell("Brightness", 276, 0) + L.knob_cell("Detune", 527, 0)
    more = (L.knob_cell("Excite", 0, 0, "knob_bi", w=188) + L.knob_cell("Low Cut", 188, 0, w=188) +
            L.knob_cell("Width", 376, 0, w=188) + L.knob_cell("Duck", 564, 0, w=188))
    root += L.group(main, x + 24, y + KR, 752, 224, when=L.on_tab("strMore", 0))
    root += L.group(more, x + 24, y + 630, 752, 224, when=L.on_tab("strMore", 1))

    # CHANGES
    x, y, w, h = CG
    root += heading("CHANGES", x, y)
    root += L.combo("Progression", x + w - 24 - 280, y + 6, 280, 56)
    dx, dy, dw, dh = chg_disp
    sh = dh - 12
    sw = int(sh * 598 / 559)
    root += L.strip("changes_strip.png", dx + (dw - sw) / 2, dy + 6, sw, sh, 8, param="Progression")
    root += L.segmented("Change", x + (w - 520) / 2, y + 544, seg_w=130, labels=["1/2", "1 BAR", "2", "4"],
                        label="CHANGE EVERY")
    root += L.group(L.knob_cell("Glide", 0, 0), x + (w - 200) / 2, y + KR, 200, 224)

    L.save(os.path.join(ASSETS, "GUI-Popout.json"), "Sympathy", root, W, H, scale=0.5)


if __name__ == "__main__":
    popout()
