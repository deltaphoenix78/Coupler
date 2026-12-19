# Modal (example)

A modal-synthesis instrument for the Akai MPC: every note strikes, plucks or bows a virtual object (a bar, a
marimba bar, a glass, a bell, a metal plate, a string or a drum head) and you hear its natural frequencies ring.
Instrument, 0 in / 2 out, 8 voices, MIDI in. It does not run on the MPC Sample (instruments do not).

| | |
|---|---|
| Objects | Bar, Marimba (tuned 1 : 4 : 10), Glass (split pairs that shimmer), Bell (hum, prime, tierce, quint, nominal), Plate, String, Drum (Bessel modes) |
| Resonator | up to 24 modes per voice; Material (wood .. metal decay), Decay, Inharmonic stretch, Brightness, strike Position, Damping on release |
| Exciters | Mallet (hardness = pulse width), Pluck, Bow (sustained noise, aftertouch = pressure), Brush; Noise "thwack" on any of them |
| Play | velocity to brightness and level, mod wheel to brightness, pitch bend, Pitch Drop for drums and toms, sustain pedal |
| Space | stereo Spread of the modes, a 4-line feedback delay network room |
| Programs | Marimba, Glass Harmonica, Church Bell, Kalimba, Steel Pan, Tabla Tom, Bowed Plate, Koto |

## How it works

Each mode is a damped "magic circle" oscillator (`x = r (x - e y) + in; y = r y + e x`, `e = 2 sin(w/2)`). Unlike a
biquad resonator in single precision it stays exactly in tune at low notes, and retuning it (pitch bend, Pitch Drop)
leaves its amplitude alone. The frequency ratios of each object are physical: the beam equation for the bar, the
undercut 1 : 4 : 10 tuning of a marimba bar, ring bending modes for the glass, a minor-third church bell's partials,
a rectangular plate's (m, n) modes and the zeros of the Bessel functions for the drum head. Material sets how much
faster high modes die (wood loses them quickly, metal rings evenly), plus air damping of very high frequencies.

Four modes are computed at once in one 4-wide vector (`f4`, clang/GCC vector extensions: NEON on the MPC, SSE on a
computer). The four lanes are independent resonators, which also hides the latency of each resonator's feedback.
Coefficients that need `exp`, `pow` or `sin` are computed at note-on, when a sound parameter changes, or every 32
samples while the pitch moves, never per sample. See the comment block at the top of `src/Modal.cpp`.

CPU: about 1 % of a Cortex-A17 core per sounding voice with all 24 modes (fewer with Partials turned down, and
voices stop computing as soon as they have died away). Bowed notes cost a little more for their noise exciter.

## Files

- `src/Modal.cpp` - the whole plugin (DSP, parameters, programs).
- `ui.json` - three touch pages, OBJECT, STRIKE and PLAY, in Q-Link columns of four. Each page has a background
  (`assets/page_*.png`) with a panel under each Q-Link column, and a picture in the free columns that follows a
  parameter: the current object and its real mode spectrum (`model_strip.png`, 7 frames, follows Model), the
  current exciter (`exciter_strip.png`, follows Exciter), and ripples that grow with Room Size (`room_strip.png`).
  These use `ui.json`'s page `art` entries (`docs/ui-guide.md`).
- `art.py` - draws all of that artwork, plus the Sounds mode tile and Track Edit icon in `browser_images/`, with
  `tools/skin_art.py`. Needs Pillow; the PNGs are committed, so building does not.
- `gui_layout.py` - writes the desktop software's layouts with `tools/gui_builder.py`: `assets/GUI-Popout.json`
  (a 1184 x 536 window at 100 %, text at 12 pt: OBJECT and STRIKE sections with their pictures and "..." detail panels, PITCH | SPACE tabs;
  at most 16 of the 24 parameters in view) and `assets/GUI-ProgramEdit.json` (a 13-control front panel).

## Build, test, listen

```
python tools/build.py examples/Modal --desktop
.sdk-tools/host_sim examples/Modal/build/native/modal.dylib test --notes 48,60,64,67 --seconds 3
.sdk-tools/host_sim examples/Modal/build/native/modal.dylib render --program 2 --out bell.wav
python tools/preview_ui.py examples/Modal
```

After changing the parameters, run `python examples/Modal/gui_layout.py` (and `art.py` if a picture should
change), then build again.

## Licence

MIT, like the rest of the SDK. All DSP and artwork are original to this example.
