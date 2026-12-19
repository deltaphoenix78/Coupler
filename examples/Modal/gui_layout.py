#!/usr/bin/env python3
"""gui_layout.py - writes Modal's layouts for the MPC desktop software into assets/:

    GUI-Popout.json       the plugin window: 2368 x 1072 design pixels, drawn at half size (1184 x 536 on screen)
    GUI-ProgramEdit.json  the Program Edit front panel, 1728 x 718 (864 x 359 on screen): the 13 controls that
                          shape the sound
    gui_bg.png, gui_pe_bg.png   their background art (rounded panels, glows), drawn here so it matches the layout

    python examples/Modal/gui_layout.py        (after a build, so build/params.json exists; needs Pillow)

Structure (docs/desktop-gui.md section 2): 24 parameters, at most 16 in view.
  header    MODAL, and the global Volume
  OBJECT    the picture of the current Model (the same film strip as the touch UI) and its main four controls;
            "..." swaps them for Inharmonic, Damping and Partials
  STRIKE    the picture of the current Exciter, the Exciter switch and its three controls; "..." swaps them for
            the velocity amounts
  PITCH | SPACE   tabs: tuning, Pitch Drop and the mod wheel, or the room (with its ripple picture) and stereo spread

Grid (design pixels, drawn at half size by scale 0.5): text at L.TEXT (32, i.e. 16 px = 12 pt on screen), titles at
L.TITLE; 32 px margins, 24 px gutters; three panels 920 tall under a 120 px header, their content L.PANEL_TOP (80)
below the top; knob cells 200 x 224, 16 apart (a 216 px stride).
"""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
from gui_builder import Layout  # noqa: E402
import skin_art as A           # noqa: E402

GOLD, INK, DIM = "ffe9b44c", "fff2f0ea", "ff8d93a6"
ASSETS = os.path.join(HERE, "assets")
PARAMS = os.path.join(HERE, "build", "params.json")
STEP = 216                     # knob cell (200) + 16
FRAME_W, FRAME_H = 598, 559    # a frame of model_strip.png / exciter_strip.png


def background(path, w, h, panels):
    """Window art at design size: gradient, glows and a rounded, outlined panel per section."""
    c = A.Canvas(w, h)
    c.gradient("ff141c2e", "ff070a12")
    c.glow(w * 0.25, h * 0.15, w * 0.45, "ff2a4a8a", 0.9)
    c.glow(w * 0.85, h * 0.9, w * 0.35, "ff3a2a10", 0.7)
    for (x, y, pw, ph, display) in panels:
        c.panel((x, y, pw, ph), radius=22, fill="b00c1220", outline="40e9b44c", width=2, shadow=14, top_light="22ffffff")
        if display:
            dx, dy, dw, dh = display
            c.panel((dx, dy, dw, dh), radius=18, fill="ff070a12", outline="50e9b44c", width=2)
    c.save(path)


def picture(L, path, frames, param, disp, pad=12):
    """A model or exciter film strip centred in its display, keeping the frames' shape."""
    dx, dy, dw, dh = disp
    sh = dh - 2 * pad
    sw = int(sh * FRAME_W / FRAME_H)
    if sw > dw - 2 * pad:
        sw = dw - 2 * pad
        sh = int(sw * FRAME_H / FRAME_W)
    return L.strip(path, dx + (dw - sw) / 2, dy + (dh - sh) / 2, sw, sh, frames, param=param)


def heading(L, title, x, y):
    return L.text(title, x + 24, y + 12, 300, L.ROW, None, GOLD, "SemiBold")


def popout():
    L = Layout(PARAMS, accent=GOLD, text=INK, dim=DIM, background="ff0a0e18", panel="00000000", rule="40e9b44c")
    W, H = 2368, 1072
    M, G = 32, 24
    TOP, PH = 120, 920
    C = L.PANEL_TOP
    KH = L.cell_height(120)                                  # 224
    OBJ = (M, TOP, 896, PH)                                  # 4 knob cells + 24 px padding either side
    STR = (OBJ[0] + OBJ[2] + G, TOP, 680, PH)                # 3 knob cells
    PLY = (STR[0] + STR[2] + G, TOP, W - M - (STR[0] + STR[2] + G), PH)
    KNOBS_Y = TOP + PH - 24 - KH                             # the knob row along the bottom of OBJECT and STRIKE
    obj_disp = (OBJ[0] + 24, TOP + C, OBJ[2] - 48, KNOBS_Y - 24 - (TOP + C))
    seg_y = KNOBS_Y - 24 - 56
    str_disp = (STR[0] + 24, TOP + C, STR[2] - 48, seg_y - 24 - (TOP + C))
    background(os.path.join(ASSETS, "gui_bg.png"), W, H,
               [OBJ + (obj_disp,), STR + (str_disp,), PLY + (None,)])
    root = L.image("gui_bg.png", 0, 0, W, H)

    # Header
    root += L.text("MODAL", 40, 24, 300, 72, L.TITLE, GOLD, "Bold")
    root += L.text("modal synthesis  ·  struck, plucked and bowed objects", 232, 36, 900, L.ROW, None, DIM)
    root += L.text("VOLUME", W - M - 440, 36, 140, L.ROW, None, DIM, "SemiBold", just="right verticallyCentred")
    root += L.knob("Volume", W - M - 284, 22, "knob_small_uni")
    root += L.value("Volume", W - M - 200, 36, 200, L.ROW, just="left verticallyCentred")

    # OBJECT: the model picture, the Model menu, four main controls; "..." for the rest.
    x, y, w, h = OBJ
    root += heading(L, "OBJECT", x, y)
    root += L.combo("Model", x + w - 24 - 64 - 24 - 240, y + 10, 240, 56)
    root += L.more_button("objMore", x + w - 24 - 64, y + 16)
    root += picture(L, "model_strip.png", 7, "Model", obj_disp)
    main = (L.knob_cell("Material", 0, 0) + L.knob_cell("Decay", STEP, 0) +
            L.knob_cell("Brightness", 2 * STEP, 0) + L.knob_cell("Position", 3 * STEP, 0))
    more = (L.knob_cell("Inharmonic", 0, 0, "knob_bi") + L.knob_cell("Damping", STEP, 0) +
            L.knob_cell("Partials", 2 * STEP, 0))
    root += L.group(main, x + 24, KNOBS_Y, w - 48, KH, when=L.on_tab("objMore", 0))
    root += L.group(more, x + 24, KNOBS_Y, w - 48, KH, when=L.on_tab("objMore", 1))

    # STRIKE: the exciter picture, a segmented Exciter switch, three controls; "..." for velocity.
    x, y, w, h = STR
    root += heading(L, "STRIKE", x, y)
    root += L.more_button("strMore", x + w - 24 - 64, y + 16)
    root += picture(L, "exciter_strip.png", 4, "Exciter", str_disp)
    root += L.segmented("Exciter", x + 24, seg_y, seg_w=(w - 48) // 4, title=False)
    strike = L.knob_cell("Hardness", 0, 0) + L.knob_cell("Noise", STEP, 0) + L.knob_cell("Exc Time", 2 * STEP, 0)
    vel = (L.knob_cell("Vel>Bright", 0, 0, label="TO BRIGHT") + L.knob_cell("Vel>Level", STEP, 0, label="TO LEVEL") +
           L.text("VELOCITY", 2 * STEP, 0, 200, KH, None, DIM, "SemiBold",
                  just="horizontallyCentred verticallyCentred"))
    root += L.group(strike, x + 24, KNOBS_Y, w - 48, KH, when=L.on_tab("strMore", 0))
    root += L.group(vel, x + 24, KNOBS_Y, w - 48, KH, when=L.on_tab("strMore", 1))

    # PITCH | SPACE
    x, y, w, h = PLY
    root += L.tabs("play", ["PITCH", "SPACE"], x + w - 24 - 300, y + 10, 150, 56)
    inner = w - 48                                           # 632: three knob cells
    pitch = (L.text("TUNING", 0, 0, inner, L.ROW, None, DIM, "SemiBold") +
             L.knob_cell("Coarse", 0, 56, "knob_bi") + L.knob_cell("Fine", STEP, 56, "knob_bi") +
             L.knob_cell("Bend Range", 2 * STEP, 56, label="BEND") +
             L.text("PITCH DROP  ·  MOD WHEEL", 0, 400, inner, L.ROW, None, DIM, "SemiBold") +
             L.knob_cell("Pitch Drop", 0, 456, label="DROP") +
             L.knob_cell("Drop Time", STEP, 456, label="DROP TIME") +
             L.knob_cell("Wheel>Bright", 2 * STEP, 456, label="WHEEL"))
    root += L.group(pitch, x + 24, y + C + 56, inner, 680, when=L.on_tab("play", 0))
    # the room picture's frames are 278 x 559 on the touch page: keep that shape, as tall as the column of knobs
    rh = 3 * KH + 2 * 24                                     # 720
    rw = rh * 278 // 559
    kx = rw + 56
    space = (L.strip("room_strip.png", 0, 0, rw, rh, 16, param="Room Size") +
             L.knob_cell("Space", kx, 0) + L.knob_cell("Room Size", kx, KH + 24, label="ROOM SIZE") +
             L.knob_cell("Spread", kx, 2 * (KH + 24)))
    root += L.group(space, x + 24 + (inner - kx - 200) // 2, y + C + 48, kx + 200, rh, when=L.on_tab("play", 1))

    L.save(os.path.join(ASSETS, "GUI-Popout.json"), "Modal", root, W, H, scale=0.5)


def program_edit():
    """The Program Edit strip is about 359 px tall (718 design px at 0.5): a front panel."""
    P = Layout(PARAMS, accent=GOLD, text=INK, dim=DIM, background="ff0a0e18", panel="00000000", rule="40e9b44c")
    W, H = 1728, 718
    C = P.PANEL_TOP
    OBJ, STR, OUT = (16, 16, 728, 686), (760, 16, 680, 686), (1456, 16, 256, 686)
    KH = P.cell_height(120)                                  # 224
    disp = (40, 16 + C, 432, 344)                            # ends at 440
    background(os.path.join(ASSETS, "gui_pe_bg.png"), W, H, [OBJ + (disp,), STR + (None,), OUT + (None,)])
    pe = P.image("gui_pe_bg.png", 0, 0, W, H)

    # MODAL: the model picture and menu, and the four main object controls.
    x, y, w, h = OBJ
    pe += P.text("MODAL", x + 24, y + 6, 300, 60, P.TITLE, GOLD, "Bold")
    pe += picture(P, "model_strip.png", 7, "Model", disp, pad=10)
    col = x + w - 24 - 220                                   # the right-hand column, 220 wide
    pe += P.combo_cell("Model", col, y + C, 220, label="MODEL")
    pe += P.knob_cell("Material", col + 10, y + C + 124)
    pe += P.knob_cell("Decay", col + 10, y + h - 16 - KH)
    pe += P.group(P.knob_cell("Brightness", 0, 0) + P.knob_cell("Position", STEP, 0),
                  disp[0], y + h - 16 - KH, 416, KH)

    # STRIKE: the Exciter switch and five controls.
    x, y, w, h = STR
    pe += heading(P, "STRIKE", x, y)
    pe += P.segmented("Exciter", x + 24, y + C, seg_w=(w - 48) // 4, title=False)
    pe += P.group(P.knob_cell("Hardness", 0, 0) + P.knob_cell("Noise", STEP, 0) + P.knob_cell("Exc Time", 2 * STEP, 0) +
                  P.knob_cell("Damping", 0, KH + 24) + P.knob_cell("Vel>Bright", STEP, KH + 24, label="VEL > BRIGHT"),
                  x + 24, y + h - 16 - 2 * KH - 24, w - 48, 2 * KH + 24)

    # SPACE and Volume.
    x, y, w, h = OUT
    pe += heading(P, "SPACE", x, y)
    pe += P.group(P.knob_cell("Space", 0, 0) + P.knob_cell("Volume", 0, KH + 24),
                  x + (w - 200) // 2, y + h - 16 - 2 * KH - 24, 200, 2 * KH + 24)
    P.save(os.path.join(ASSETS, "GUI-ProgramEdit.json"), "Modal", pe, W, H, scale=0.5)


if __name__ == "__main__":
    popout()
    program_edit()
