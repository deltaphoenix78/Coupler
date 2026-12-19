# Sympathy (example)

A chord resonator for the Akai MPC. The track you put it on rings a bank of up to 24 tuned strings, set to a chord
you choose with Root, Chord, Voicing and Notes: drums turn into chiming harmony, a vocal grows a halo of its key.
With a Progression it moves through a chord sequence in time with the MPC, the strings gliding to each new chord.
Effect, 2 in / 2 out. Runs on every MPC, and on the MPC Sample as a Knob FX.

| | |
|---|---|
| Chord | Root (C .. B), Octave (where the lowest string sits), Chord (Major, Minor, Sus2, Sus4, Maj7, Min7, Dom7, Maj9, Min9, Add9, Power, Octaves), Voicing (Close, Open, Wide), Notes (3 .. 12, two strings each) |
| Strings | Type (String: every harmonic; Hollow: odd harmonics, like a pipe; Metal: stretched, bell-like), Decay (0.1 .. 20 s), Brightness, Detune (the two strings of each note) |
| Input | Excite (drive), Low Cut (keeps kicks from booming the low strings), Width, Duck |
| Changes | Progression (I-V-vi-IV, vi-IV-I-V, I-vi-IV-V, ii-V-I, i-VI-III-VII, i-iv-v-i, I-IV) in the key of Root, Change (every 1/2, 1, 2 or 4 bars), Glide |
| Programs | Sympathetic, Sitar Drone, Minor Hall, Glass Pipes, Pop Changes, Dark Pedal, Metal Bells, Jazz Changes |

## MPC Sample (Knob FX)

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| normal | Decay | Brightness | Mix |
| SHIFT | Root | Chord | Type |

Everything else stays at the "Sympathetic" program's values (program 0): C major, open voicing, six notes.

## How it works

Each string is a Karplus-Strong loop: a delay line one period long, a one-pole lowpass and a gain. The gain
`10^(-3 / (Decay x f))` sets the decay; the lowpass sits Brightness harmonics above the string's own pitch, so
every chord tone rings with the same character in any register. Hollow inverts the loop (half a period long), which
keeps only the odd harmonics; Metal adds a first-order allpass inside the loop, which stretches the overtones.

Tuning: a loop's pitch depends on the total delay round it, including the phase delay of its filters, which
depends on frequency. Sympathy computes those phase delays exactly at each string's pitch (per block) and also
solves for the linear-interpolation fraction that gives exactly the right delay at that pitch (not just at low
frequencies). Measured from impulse responses: within 0.1 cent for Brightness 30 % and above, within 2 cents at
0 %, in every Type and register.

Each note has two strings, Detune cents apart, sitting either side of the note's place in the stereo field: as the
pair drifts in and out of phase, the sound moves across the stereo field. The input is scaled per string by
`sqrt(1 - gain^2)`, which keeps a string's level for broadband input about the same at any Decay, and a slow level
match moves the wet 60 % of the way (in dB) towards the input's loudness. Drums, pads and vocals in any key then
balance well at the same Mix, and a string tuned to a note that is in the input still rings out above the rest.
The match only adapts while there is input, so tails ring out naturally.

The progression follows the transport's position (`ppqPos`), so the chord is always the right one for the bar,
even after a locate or a loop; while the MPC is stopped it holds the current chord. Retuning glides each string's
delay (exponentially, over Glide), which sounds like a pedal steel.

CPU: 24 strings cost about 0.2 to 0.3 % of real time on an Apple M-series computer; strings that are silent and
not part of the chord stop computing.

## Files

- `src/Sympathy.cpp` - the whole plugin (DSP, chords, progressions, parameters, programs).
- `ui.json` - three touch pages, CHORD, STRINGS and CHANGES, in Q-Link columns of four, with pictures (page `art`):
  the circle of fifths with the Root lit (`root_strip.png`) above a keyboard of the chord's tones named by degree
  (`chord_strip.png`), vibrating strings (`strings_anim.png`, animated) and the chords of each Progression in Roman
  numerals (`changes_strip.png`).
- `art.py` - draws them with `tools/skin_art.py`. Needs Pillow; the PNGs are committed.
- `gui_layout.py` - writes the desktop plugin window (`assets/GUI-Popout.json`, 1200 x 542): CHORD, STRINGS and
  CHANGES sections with the same pictures, switches for Voicing, Type and Change, 14 controls in view (the input
  controls are behind STRINGS' "...").
- `plugin.json` - including the MPC Sample Knob FX mapping (`knobs`, `shiftKnobs`).

## Build, test, listen

```
python tools/build.py examples/Sympathy --desktop
.sdk-tools/host_sim examples/Sympathy/build/native/sympathy.dylib test --seconds 3
.sdk-tools/host_sim examples/Sympathy/build/native/sympathy.dylib render --program 4 --input drums --seconds 10 --out changes.wav
.sdk-tools/host_sim examples/Sympathy/build/native/sympathy.dylib render --set Chord=Min9 --set Root=A --input pad --out amin9.wav
python tools/preview_ui.py examples/Sympathy
```

## Licence

MIT, like the rest of the SDK. All DSP and artwork are original to this example. Karplus-Strong synthesis
(Karplus and Strong, 1983; Jaffe and Smith, 1983) is long published; no third-party code is used.
