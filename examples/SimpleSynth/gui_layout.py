#!/usr/bin/env python3
"""gui_layout.py - writes assets/GUI-Popout.json, SimpleSynth's window in the MPC desktop software.

    python examples/SimpleSynth/gui_layout.py        (after a build, so build/params.json exists)

42 parameters (8 of them MPE settings), but never more than 23 on screen: the window is organised for navigation (docs/desktop-gui.md
section 2), with tools/gui_builder.py:

  header      title and the global Volume (always visible)
  SOURCE      tabs OSC 1 | OSC 2: one oscillator at a time; Pulse Width appears only for the Square wave
  FILTER      the four controls used most (mode, cutoff, resonance, envelope amount); "..." swaps them for
              the rarely used Drive and Key Track
  ENVELOPE    tabs AMP | FILTER: one reusable ADSR section, mapped to either envelope
  LFO         shape, sync, then Rate or Division depending on Sync, and the two destinations
  PLAY        glide, bend range, wheel vibrato
  MPE         a header button opens the MPC's standard MPE settings in a pop-up (gui_builder.mpe_popup()), the
              same names and grouping as the touch UI's MPE pages

Grid (design pixels, drawn at half size by scale 0.5): text at L.TEXT (32, i.e. 16 px = 12 pt on screen), 32 px
margins, 24 px gutters, panels 488 tall on the top row and 328 on the bottom, knob cells 200 x 224 (16 apart).
2240 x 992 -> a 1120 x 496 window.
"""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
from gui_builder import Layout  # noqa: E402

L = Layout(os.path.join(HERE, "build", "params.json"), accent="ffd31145")
W, H = 2240, 992
M, G = 32, 24                  # margin, gutter
root = []

# Header: title, the MPE settings and the one global control.
root += L.text("SIMPLE SYNTH", 40, 24, 600, 64, L.TITLE, weight="Bold")
root += L.mpe_button(1574, 28)
root += L.text("VOLUME", 1764, 36, 140, 40, None, L.dim, "SemiBold", just="right verticallyCentred")
root += L.knob("Volume", 1920, 20, "knob_small_uni")
root += L.value("Volume", 2004, 36, 200, 40, just="left verticallyCentred")

TOP, TOP_H = 120, 488          # top row of panels
BOT, BOT_H = TOP + TOP_H + G, 328
C = L.PANEL_TOP                # content starts this far into a panel
SQUARE1, SQUARE2 = L.when("Osc1 Wave", "Square"), L.when("Osc2 Wave", "Square")

# SOURCE: one oscillator at a time (x 32, w 920): the wave (and Pulse Width beside it for the Square wave), then
# the knobs.
SX, SW = M, 920
root += L.panel(SX, TOP, SW, TOP_H, "SOURCE")
root += L.tabs("osc", ["OSC 1", "OSC 2"], SX + SW - 24 - 320, TOP + 6, 160, 56)
ROW2 = 132                     # the knob row, under the wave's 108 px name and segments


def pulse_width(when):
    """Pulse Width beside the wave segments, only for the Square wave."""
    return (L.text("PW", 640, 52, 52, 56, None, L.dim, "SemiBold", when=when) +
            L.knob("Pulse Width", 696, 44, "knob_small_uni", when=when) +
            L.value("Pulse Width", 776, 52, 96, 56, just="left verticallyCentred", when=when))


osc1 = (L.segmented("Osc1 Wave", 0, 0, label="WAVE") + pulse_width(SQUARE1) +
        L.knob_cell("Osc1 Octave", 0, ROW2, label="OCTAVE") + L.knob_cell("Osc1 Level", 216, ROW2, label="LEVEL"))
osc2 = (L.segmented("Osc2 Wave", 0, 0, label="WAVE") + pulse_width(SQUARE2) +
        L.knob_cell("Osc2 Octave", 0, ROW2, label="OCTAVE") +
        L.knob_cell("Osc2 Semi", 216, ROW2, "knob_bi", label="SEMI") +
        L.knob_cell("Osc2 Detune", 432, ROW2, "knob_bi", label="DETUNE") +
        L.knob_cell("Osc2 Level", 648, ROW2, label="LEVEL"))
root += L.group(osc1, SX + 24, TOP + C, SW - 48, TOP_H - C - 16, when=L.on_tab("osc", 0))
root += L.group(osc2, SX + 24, TOP + C, SW - 48, TOP_H - C - 16, when=L.on_tab("osc", 1))

# FILTER: the main four; "..." swaps in the rest, in the same place (x 976, w 680).
FX, FW = SX + SW + G, 680
root += L.panel(FX, TOP, FW, TOP_H, "FILTER")
root += L.more_button("filterMore", FX + FW - 24 - 64, TOP + 12)
main = (L.segmented("Filter Mode", 0, 0, label="MODE") +
        L.knob_cell("Cutoff", 0, ROW2) + L.knob_cell("Resonance", 216, ROW2, label="RESO") +
        L.knob_cell("Env Amount", 432, ROW2, "knob_bi", label="ENV AMT"))
more = (L.text("DRIVE AND KEY TRACKING", 0, 0, 600, L.ROW, None, L.dim) +
        L.knob_cell("Drive", 0, ROW2) + L.knob_cell("Key Track", 216, ROW2))
root += L.group(main, FX + 24, TOP + C, FW - 48, TOP_H - C - 16, when=L.on_tab("filterMore", 0))
root += L.group(more, FX + 24, TOP + C, FW - 48, TOP_H - C - 16, when=L.on_tab("filterMore", 1))

# ENVELOPE: one reusable ADSR section for the amp or the filter envelope (x 1680, w 528).
EX, EW = FX + FW + G, W - M - (FX + FW + G)
adsr = L.define("adsr", L.fader_cell("@A", 0, 0, label="ATT") + L.fader_cell("@D", 120, 0, label="DEC") +
                L.fader_cell("@S", 240, 0, label="SUS") + L.fader_cell("@R", 360, 0, label="REL"))
FADER_H = L.cell_height(200)   # 304
root += L.panel(EX, TOP, EW, TOP_H, "ENVELOPE")
root += L.tabs("env", ["AMP", "FILTER"], EX + EW - 24 - 300, TOP + 6, 150, 56)
root += L.use(adsr, EX + 24, TOP + TOP_H - 16 - FADER_H, 480, FADER_H,
              {"A": "Amp Attack", "D": "Amp Decay", "S": "Amp Sustain", "R": "Amp Release"}, when=L.on_tab("env", 0))
root += L.use(adsr, EX + 24, TOP + TOP_H - 16 - FADER_H, 480, FADER_H,
              {"A": "Filt Attack", "D": "Filt Decay", "S": "Filt Sustain", "R": "Filt Release"}, when=L.on_tab("env", 1))
root += L.group(L.text("VELOCITY", 0, 14, 170, L.ROW, None, L.dim, "SemiBold") +
                L.knob("Velocity", 180, 0, "knob_small_uni") +
                L.value("Velocity", 264, 14, 200, L.ROW, just="left verticallyCentred"),
                EX + 24, TOP + C, 480, 72, when=L.on_tab("env", 0))

# LFO: Rate or Division, whichever Sync calls for (x 32, w 1224).
LW = 1224
root += L.panel(M, BOT, LW, BOT_H, "LFO")
lfo = (L.combo_cell("LFO Shape", 0, 0, 240, label="SHAPE") + L.toggle_cell("LFO Sync", 264, 0, label="SYNC") +
       L.knob_cell("LFO Rate", 488, 0, label="RATE", when=L.when("LFO Sync", "Off")) +
       L.combo_cell("LFO Div", 488, 0, 200, label="DIVISION", when=L.when("LFO Sync", "On")) +
       L.knob_cell("LFO>Pitch", 712, 0, "knob_bi", label="TO PITCH") +
       L.knob_cell("LFO>Filter", 936, 0, "knob_bi", label="TO FILTER"))
root += L.group(lfo, M + 24, BOT + C, LW - 48, BOT_H - C - 16)

# PLAY: performance settings (x 1280, w 928).
PX = M + LW + G
root += L.panel(PX, BOT, W - M - PX, BOT_H, "PLAY")
root += L.group(L.knob_cell("Glide", 0, 0) + L.knob_cell("Bend Range", 216, 0, label="BEND") +
                L.knob_cell("Wheel Vib", 432, 0, label="WHEEL VIB"), PX + 24, BOT + C, 640, BOT_H - C - 16)

# MPE settings: last, so the pop-up is drawn over everything.
root += L.mpe_popup(W, H)

L.save(os.path.join(HERE, "assets", "GUI-Popout.json"), "Simple Synth", root, W, H, scale=0.5)

# ---- Program Edit panel (GUI-ProgramEdit.json): a compact "front panel" ---------------------------------
# The desktop's Program Edit strip is about 359 px tall (718 design px at 0.5). Without this file it would show
# the touch pages side by side, at 0.57, where their text is smaller than the desktop's 12 pt. Instead: the
# controls that shape the sound, in three sections; everything else is one click away in the plugin window.
P = Layout(os.path.join(HERE, "build", "params.json"), accent="ffd31145")
pe = []
pe += P.panel(16, 16, 672, 686, "SOURCE")
pe += P.group(P.segmented("Osc1 Wave", 0, 0, label="OSC 1 WAVE") +
              P.knob_cell("Osc2 Detune", 0, 124, "knob_bi", label="DETUNE") +
              P.knob_cell("Osc2 Level", 216, 124, label="OSC 2") +
              P.knob_cell("Glide", 0, 364) + P.knob_cell("Volume", 216, 364), 40, 16 + P.PANEL_TOP, 624, 600)
pe += P.panel(704, 16, 464, 686, "FILTER")
pe += P.group(P.knob_cell("Cutoff", 0, 0) + P.knob_cell("Resonance", 216, 0, label="RESO") +
              P.knob_cell("Env Amount", 0, 240, "knob_bi", label="ENV AMT") +
              P.knob_cell("LFO>Filter", 216, 240, "knob_bi", label="LFO"), 728, 16 + P.PANEL_TOP, 416, 600)
pe += P.panel(1184, 16, 528, 686, "AMP ENVELOPE")
pe += P.group(P.fader_cell("Amp Attack", 0, 0, label="ATT") + P.fader_cell("Amp Decay", 120, 0, label="DEC") +
              P.fader_cell("Amp Sustain", 240, 0, label="SUS") +
              P.fader_cell("Amp Release", 360, 0, label="REL"), 1208, 16 + P.PANEL_TOP, 480, 320)
P.save(os.path.join(HERE, "assets", "GUI-ProgramEdit.json"), "Simple Synth", pe, 1728, 718, scale=0.5)
