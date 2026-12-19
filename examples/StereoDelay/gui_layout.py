#!/usr/bin/env python3
"""gui_layout.py - writes assets/GUI-Popout.json, Stereo Delay's window in the MPC desktop software.

    python examples/StereoDelay/gui_layout.py        (after a build, so build/params.json exists)

A small effect on one canvas (docs/desktop-gui.md section 7.2): 8 parameters, all in view, in three sections,
with tools/gui_builder.py:

  TIME      Sync, then Division (Sync on) or Time (Sync off) in the same place, Feedback, Ping Pong
  TONE      Low Cut, High Cut
  OUTPUT    Mix, on the same horizontal fader as the touch UI

Grid (design pixels, drawn at half size by scale 0.5): text at L.TEXT (32, i.e. 16 px = 12 pt on screen), 32 px
margins, 24 px gutters, cells 200 x 224 (16 apart), panels 328 tall. 1840 x 472 -> a 920 x 236 window.
Effects have no Program Edit panel, so this is the only desktop layout.
"""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
from gui_builder import Layout  # noqa: E402

L = Layout(os.path.join(HERE, "build", "params.json"), accent="ff19c6e0")
W, H = 1840, 472
M, G = 32, 24
TOP, PH = 112, 328
C = L.PANEL_TOP
root = []

root += L.text("STEREO DELAY", 40, 24, 700, 64, L.TITLE, weight="Bold")

# TIME (x 32, w 936): Division and Time share a place; Sync decides which shows.
TW = 936
root += L.panel(M, TOP, TW, PH, "TIME")
root += L.group(L.toggle_cell("Sync", 0, 0) +
                L.combo_cell("Division", 216, 0, 240, when=L.when("Sync", "On")) +
                L.knob_cell("Time", 216, 0, when=L.when("Sync", "Off")) +
                L.knob_cell("Feedback", 472, 0) +
                L.toggle_cell("Ping Pong", 688, 0), M + 24, TOP + C, TW - 48, PH - C - 16)

# TONE (x 992, w 464)
NX, NW = M + TW + G, 464
root += L.panel(NX, TOP, NW, PH, "TONE")
root += L.group(L.knob_cell("Low Cut", 0, 0) + L.knob_cell("High Cut", 216, 0), NX + 24, TOP + C, NW - 48, PH - C - 16)

# OUTPUT (x 1480, w 328): name and value on the same lines as the knob cells', the fader level with the knobs.
OX = NX + NW + G
OW = W - M - OX
root += L.panel(OX, TOP, OW, PH, "OUTPUT")
knob_top = L.ROW + L.GAP                       # where a knob cell's 120 px knob starts
root += L.group(L.name("Mix", 0, 0, 280, L.ROW) + L.fader("Mix", 0, knob_top + 60 - 24) +
                L.value("Mix", 0, knob_top + 120 + L.GAP, 280, L.ROW), OX + 24, TOP + C, OW - 48, PH - C - 16)

L.save(os.path.join(HERE, "assets", "GUI-Popout.json"), "Stereo Delay", root, W, H, scale=0.5)
