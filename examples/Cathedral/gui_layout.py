#!/usr/bin/env python3
"""gui_layout.py - writes Cathedral's plugin window for the MPC desktop software into assets/:

    GUI-Popout.json   the plugin window: 2300 x 960 design pixels, drawn at half size (1150 x 480 on screen)
    gui_bg.png        its background art (rounded panels, glows, stone courses), drawn here so it matches the layout

    python examples/Cathedral/gui_layout.py    (after a build, so build/params.json exists; needs Pillow)

Effects have no Program Edit panel (that is for instruments), so this is the only desktop layout.

Structure (docs/desktop-gui.md section 2): 17 parameters, 14 in view.
  header    CATHEDRAL, the RING | FREEZE switch, Mix and Output
  HALL      the nave (follows Size), Size, Decay, Pre-Delay, Damping, Diffusion; "..." swaps them for Bass and
            the wet Lo Cut / Hi Cut
  SHIMMER   the rose window (follows Shimmer), the Interval menu, Shimmer, Mod Depth, Mod Rate
  OUTPUT    the Freeze picture, Width and Duck

Grid (design pixels, drawn at half size by scale 0.5): text at L.TEXT (32, i.e. 16 px = 12 pt on screen), the title
at L.TITLE; 32 px margins, 24 px gutters; a 120 px header, then three panels 808 tall (HALL 1112, SHIMMER 612,
OUTPUT 520 wide), each with a 460 px framed picture at L.PANEL_TOP and a row of knob cells (200 x 224, 16 apart;
Mod Depth and Mod Rate are small knobs in 170 x 176 cells) under it.
"""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
from gui_builder import Layout  # noqa: E402
import skin_art as A           # noqa: E402
from PIL import ImageDraw      # noqa: E402

ICE, INK, DIM = "ff9fd4ff", "ffe8eef8", "ff8a96ac"
ASSETS = os.path.join(HERE, "assets")
PARAMS = os.path.join(HERE, "build", "params.json")


def background(path, w, h, panels):
    c = A.Canvas(w, h)
    c.gradient("ff121a2e", "ff05070d")
    c.glow(w * 0.22, h * 0.1, w * 0.45, "ff22407a", 0.9)
    c.glow(w * 0.88, h * 0.95, w * 0.35, "ff3a1a40", 0.7)
    lay = c.layer()
    d = ImageDraw.Draw(lay)
    s = A.SS
    for row in range(0, h, 60):   # stone courses
        d.line([(0, row * s), (w * s, row * s)], fill=(160, 190, 230, 10), width=s)
        off = 0 if (row // 60) % 2 else 80
        for x in range(off, w, 160):
            d.line([(x * s, row * s), (x * s, (row + 60) * s)], fill=(160, 190, 230, 8), width=s)
    c.composite(lay)
    for (x, y, pw, ph, display) in panels:
        c.panel((x, y, pw, ph), radius=22, fill="b00a1020", outline="449fd4ff", width=2, shadow=14, top_light="22ffffff")
        if display:
            dx, dy, dw, dh = display
            c.panel((dx, dy, dw, dh), radius=18, fill="ff05080f", outline="509fd4ff", width=2)
    c.save(path)


def popout():
    L = Layout(PARAMS, accent=ICE, text=INK, dim=DIM, background="ff080b14", panel="00000000", rule="449fd4ff")
    W, H = 2300, 960
    M, G = 32, 24                                # margin, gutter
    TOP = 120                                    # panels start under the header
    PH = H - TOP - M                             # 808
    C = L.PANEL_TOP                              # content starts this far into a panel
    DISP_H = 460                                 # the framed pictures
    CELL_Y = TOP + C + DISP_H + G                # the knob row, under the pictures
    CELL_H = L.cell_height(120)                  # 224
    HALL = (M, TOP, 1112, PH)                    # five knob cells: 5 x 200 + 4 x 16, + 24 either side
    SHIM = (HALL[0] + HALL[2] + G, TOP, 612, PH)
    OUTP = (SHIM[0] + SHIM[2] + G, TOP, W - M - (SHIM[0] + SHIM[2] + G), PH)

    def display(panel):
        x, y, w, h = panel
        return (x + 24, y + C, w - 48, DISP_H)

    hall_disp, shim_disp, out_disp = display(HALL), display(SHIM), display(OUTP)
    background(os.path.join(ASSETS, "gui_bg.png"), W, H,
               [HALL + (hall_disp,), SHIM + (shim_disp,), OUTP + (out_disp,)])
    root = L.image("gui_bg.png", 0, 0, W, H)

    def picture(path, disp, frames, param):
        dx, dy, dw, dh = disp
        sh = dh - 16
        sw = int(sh * 598 / 559)
        return L.strip(path, dx + (dw - sw) / 2, dy + 8, sw, sh, frames, param=param)

    # Header: title, the RING | FREEZE switch, then Mix and Output against the right edge.
    root += L.text("CATHEDRAL", 40, 26, 320, 68, L.TITLE, ICE, "Bold")
    root += L.text("shimmer reverb  \u00b7  8-line FDN", 370, 34, 460, 52, None, DIM)
    root += L.segmented("Freeze", 1000, 32, seg_w=180, seg_h=56, labels=["RING", "FREEZE"], title=False)
    ov = W - M - 140                             # Output's value
    root += L.value("Output", ov, 38, 140, L.ROW, just="left verticallyCentred")
    root += L.knob("Output", ov - 84, 24, "knob_small_uni")
    root += L.text("OUTPUT", ov - 84 - 12 - 140, 38, 140, L.ROW, None, DIM, "SemiBold", just="right verticallyCentred")
    mv = ov - 84 - 12 - 140 - 40 - 120           # Mix's value
    root += L.value("Mix", mv, 38, 120, L.ROW, just="left verticallyCentred")
    root += L.knob("Mix", mv - 84, 24, "knob_small_uni")
    root += L.text("MIX", mv - 84 - 12 - 80, 38, 80, L.ROW, None, DIM, "SemiBold", just="right verticallyCentred")

    # HALL: the nave, five knobs; "..." swaps them for the low decay and the wet filters
    x, y, w, h = HALL
    root += L.text("HALL", x + 24, y + 12, 300, L.ROW, None, ICE, "SemiBold")
    root += L.more_button("hallMore", x + w - 24 - 64, y + 12)
    root += picture("nave_strip.png", hall_disp, 8, "Size")
    main = (L.knob_cell("Size", 0, 0) + L.knob_cell("Decay", 216, 0) + L.knob_cell("Pre-Delay", 432, 0) +
            L.knob_cell("Damping", 648, 0) + L.knob_cell("Diffusion", 864, 0))
    more = (L.knob_cell("Bass", 0, 0) + L.knob_cell("Lo Cut", 216, 0) + L.knob_cell("Hi Cut", 432, 0) +
            L.text("LOW DECAY, WET FILTERS", 664, (CELL_H - L.ROW) / 2, 400, L.ROW, None, DIM, "SemiBold"))
    root += L.group(main, x + 24, CELL_Y, w - 48, CELL_H, when=L.on_tab("hallMore", 0))
    root += L.group(more, x + 24, CELL_Y, w - 48, CELL_H, when=L.on_tab("hallMore", 1))

    # SHIMMER: the rose window, the Interval menu in the heading, Shimmer and the modulation
    x, y, w, h = SHIM
    root += L.text("SHIMMER", x + 24, y + 12, 260, L.ROW, None, ICE, "SemiBold")
    root += L.combo("Interval", x + w - 24 - 240, y + 10, 240, 56)
    root += picture("rose_strip.png", shim_disp, 8, "Shimmer")
    small_y = (CELL_H - L.cell_height(72)) / 2   # the small knobs centred on the big one
    root += L.group(L.knob_cell("Shimmer", 0, 0) +
                    L.small_knob_cell("Mod Depth", 216, small_y, w=170, label="MOD DEPTH") +
                    L.small_knob_cell("Mod Rate", 394, small_y, w=170, label="MOD RATE"),
                    x + 24, CELL_Y, w - 48, CELL_H)

    # OUTPUT: the Freeze picture, Width and Duck
    x, y, w, h = OUTP
    root += L.text("OUTPUT", x + 24, y + 12, 260, L.ROW, None, ICE, "SemiBold")
    root += picture("freeze_strip.png", out_disp, 2, "Freeze")
    root += L.group(L.knob_cell("Width", 0, 0) + L.knob_cell("Duck", 216, 0),
                    x + (w - 416) / 2, CELL_Y, 416, CELL_H)

    L.save(os.path.join(ASSETS, "GUI-Popout.json"), "Cathedral", root, W, H, scale=0.5)


if __name__ == "__main__":
    popout()
