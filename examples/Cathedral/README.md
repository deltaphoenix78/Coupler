# Cathedral (example)

A shimmer reverb for the Akai MPC, from a stone chapel to a nave that rings for a minute, with a pitch-shifted
shimmer that climbs through octaves and fifths, and a Freeze that holds the tail forever. Effect, 2 in / 2 out.
Runs on every MPC, and on the MPC Sample as a Knob FX.

| | |
|---|---|
| Space | Size (chapel .. basilica), Decay (0.3 .. 60 s RT60, accurate to a few percent), Pre-Delay, Diffusion |
| Tone | Damping (how fast the highs die), Bass (low decay x0.5 .. x2), wet Lo Cut and Hi Cut |
| Shimmer | Shimmer amount and Interval (+Oct, +5th, +Oct+5th, +2 Oct, -Oct, +4th); Mod Depth and Mod Rate (chorus in the tail) |
| Output | Freeze, Mix (equal power), Width (0 .. 150 %), Duck (the tail dips under the input), Output |
| Programs | Cathedral, Shimmer Heaven, Infinite Nave, Stone Chapel, Fifth Choir, Dark Crypt, Ducked Hall, Ambient Wash |

## MPC Sample (Knob FX)

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| normal | Decay | Shimmer | Mix |
| SHIFT | Size | Damping | Freeze (turn past halfway) |

Everything else stays at the "Cathedral" program's values (program 0).

## How it works

The heart is an 8-line feedback delay network (FDN). The lines (37 to 98 ms, scaled 0.4x to 2.6x by Size) are mixed
by an 8 x 8 Hadamard matrix after every trip, computed as a fast Walsh-Hadamard transform (24 additions). The
matrix is orthogonal, so it neither adds nor loses energy: all of the decay comes from each line's gain,
`10^(-3 * length / (RT60 * sampleRate))`, which makes Decay exact. Each line splits at 250 Hz so the lows can decay
at Bass x Decay, then passes a one-pole lowpass (Damping). Every line's length is gently modulated by its own slow
sine (a little faster for each line), which keeps the tail from ringing metallic. Freeze turns every gain to 1 and
mutes the input: the loop holds what it has, forever.

Before the network, a pre-delay and four allpasses per side (Diffusion) turn transients into a dense wash. The two
outputs read the eight lines with two orthogonal sign patterns, so left and right are decorrelated (Width works in
mid/side after that).

Shimmer: the tail is pitch-shifted by a classic two-head delay shifter (85 ms window, the heads crossfaded with
sin^2 windows), band-limited to 220 Hz .. 5.5 kHz, softly limited, and fed back into the network. Every trip round
the loop moves it up another interval, so +Oct climbs into a choir of octaves that fade away as they pass 5 kHz.
The feedback is kept just under unity even at 100 % with a 60 s Decay (tested), so shimmer never runs away.

Measured with impulse responses: RT60 within 3 % of Decay from 1 s to 15 s (a fixed 1.15x correction makes up for
the small loss in the loop's interpolation and filters). A tail's energy grows with its length, so the wet level
falls gently (Decay^-1/4) as Decay rises, and long settings are not much louder than short ones.

CPU: about the same at any setting (the network always runs): about 0.3 % of real time on an Apple M-series
computer, which suggests a few percent of an MPC's Cortex-A17 core.

## Files

- `src/Cathedral.cpp` - the whole plugin (DSP, parameters, programs).
- `ui.json` - three touch pages, HALL, SHIMMER and OUTPUT, in Q-Link columns of four, each with a picture (page
  `art`): a gothic nave whose arches recede further as Size grows (`nave_strip.png`, 8 frames, also says
  "chapel" .. "basilica"), a stained-glass rose window that lights up and casts coloured rays with Shimmer
  (`rose_strip.png`), and a candle or a frosted infinity for Freeze (`freeze_strip.png`).
- `art.py` - draws the backgrounds and pictures with `tools/skin_art.py`. Needs Pillow; the PNGs are committed.
- `gui_layout.py` - writes the desktop plugin window (`assets/GUI-Popout.json`, 1150 x 480 on screen): RING | FREEZE switch,
  nave, rose window, Freeze picture and 14 controls in view (Bass, Lo Cut and Hi Cut behind HALL's "...").
- `plugin.json` - including the MPC Sample Knob FX mapping (`knobs`, `shiftKnobs`).

## Build, test, listen

```
python tools/build.py examples/Cathedral --desktop
.sdk-tools/host_sim examples/Cathedral/build/native/cathedral.dylib test --seconds 3
.sdk-tools/host_sim examples/Cathedral/build/native/cathedral.dylib render --program 1 --input pluck --seconds 12 --out shimmer.wav
.sdk-tools/host_sim examples/Cathedral/build/native/cathedral.dylib render --input pad --at 3:Freeze=On --seconds 10 --out frozen.wav
python tools/preview_ui.py examples/Cathedral
```

## Licence

MIT, like the rest of the SDK. All DSP and artwork are original to this example. The FDN structure follows the
published literature (Jot and Chaigne, 1991; Stautner and Puckette, 1982); no third-party code is used.
