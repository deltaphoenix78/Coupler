#!/usr/bin/env python3
"""gui_layout.py - writes Drum Synth's layouts for the MPC desktop software into assets/:

    GUI-Popout.json       the plugin window: a mixer of eight drum strips (Tune, Decay, Level), Routing and Master
    GUI-ProgramEdit.json  the Program Edit panel: the eight levels, Master and Routing

    python examples/DrumSynth/gui_layout.py        (after a build, so build/params.json exists)

Without these the desktop shows the two touch pages at 0.57 of their size, where the text is 13 to 17 px high:
below the 12 pt (16 px) the desktop design rules ask for (docs/ui-design.md).

Plugin window (docs/desktop-gui.md section 2): 26 parameters, all in view, because a drum machine reads best as a
mixer: one strip per drum, the same three controls in each, so the eye finds a control by its drum and its row.
  header   title, Routing (three segments), Master
  strips   KICK ... PERC: Tune and Decay (small knob cells), Level (a vertical fader)

Grid (design pixels, drawn at half size by scale 0.5): text at L.TEXT (32, i.e. 16 px = 12 pt on screen), 32 px
margins, strips 198 wide and 16 apart, small knob cells 150 x 176, fader cells 120 x 304.
1960 x 912 -> a 980 x 456 window. Program Edit: 1312 x 718 -> 656 x 359.
"""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
from gui_builder import Layout  # noqa: E402

PARAMS = os.path.join(HERE, "build", "params.json")
ASSETS = os.path.join(HERE, "assets")
DRUMS = [("KICK", "Kick"), ("SNARE", "Snare"), ("CLAP", "Clap"), ("CL HAT", "CHat"), ("OP HAT", "OHat"),
         ("LO TOM", "LTom"), ("HI TOM", "HTom"), ("PERC", "Perc")]
ACCENT = "ffffa21a"            # the kit's amber


def popout():
    L = Layout(PARAMS, accent=ACCENT)
    W, H = 1960, 912
    M = 32
    TOP = 112
    PH = H - TOP - M                                  # 768
    SW, SG = 198, 16                                  # strip width, gap
    root = []
    root += L.text("DRUM SYNTH", 40, 24, 500, 64, L.TITLE, weight="Bold")
    root += L.text("ROUTING", 760, 28, 160, 56, None, L.dim, "SemiBold", just="right verticallyCentred")
    root += L.segmented("Routing", 936, 28, title=False)

    fader_top = L.PANEL_TOP + 2 * (176 + 8)           # under the two knob cells
    for i, (title, d) in enumerate(DRUMS):
        x = M + i * (SW + SG)
        root += L.panel(x, TOP, SW, PH, title)
        root += L.group(L.small_knob_cell(d + " Tune", 0, 0, bipolar=True, label="TUNE") +
                        L.small_knob_cell(d + " Decay", 0, 184, label="DECAY") +
                        L.fader_cell(d + " Level", 15, fader_top - L.PANEL_TOP, label="LEVEL"),
                        x + 24, TOP + L.PANEL_TOP, 150, PH - L.PANEL_TOP - 8)
    # MASTER: the last strip, with only its fader, level with the drums' faders.
    x = M + len(DRUMS) * (SW + SG)
    root += L.panel(x, TOP, W - M - x, PH, "MASTER")
    root += L.group(L.fader_cell("Master", 0, 0, label="LEVEL"), x + 24, TOP + fader_top, W - M - x - 48, 304)
    L.save(os.path.join(ASSETS, "GUI-Popout.json"), "Drum Synth", root, W, H, scale=0.5)


def program_edit():
    """The Program Edit strip (718 design px tall): the levels, as a mixer, and Routing."""
    L = Layout(PARAMS, accent=ACCENT)
    W, H = 1312, 718
    pe = []
    pe += L.panel(16, 16, 1080, 686, "LEVELS")
    faders = []
    for i, (title, d) in enumerate(DRUMS):
        faders += L.fader_cell(d + " Level", i * 130, 0, label=title)
    pe += L.group(faders, 40, 16 + L.PANEL_TOP + 24, 1032, 304)
    pe += L.group(L.segmented("Routing", 0, 0), 40, 16 + L.PANEL_TOP + 24 + 304 + 40, 1032, 108)
    pe += L.panel(1112, 16, 184, 686, "MASTER")
    pe += L.group(L.fader_cell("Master", 0, 0, label="LEVEL"), 1144, 16 + L.PANEL_TOP + 24, 120, 304)
    L.save(os.path.join(ASSETS, "GUI-ProgramEdit.json"), "Drum Synth", pe, W, H, scale=0.5)


if __name__ == "__main__":
    popout()
    program_edit()
