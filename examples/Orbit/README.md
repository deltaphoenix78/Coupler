# Orbit (example)

A generative polyrhythm instrument for the Akai MPC. Four rings, each a Euclidean rhythm (Hits spread as evenly as
possible over Steps, turned by Rotate), strike small modal instruments (bells, wood, glass, kalimbas, tuned drums,
gongs) tuned to a scale. Rings of different lengths drift against each other and realign every few bars, so a
handful of numbers makes music that keeps unfolding. Mutate, Chance and Humanize keep it alive; everything locks to
the MPC's tempo and song position. Instrument, 0 in / 2 out. Runs on every standalone MPC and in the MPC desktop
software; it does not run on the MPC Sample (which loads effects only).

| | |
|---|---|
| Clock | Rate (1/8, 1/16, 1/16T, 1/32), Swing, Humanize (timing and velocity looseness), Accent (each ring's first step louder than the rest) |
| Harmony | Root, Scale (Major, Minor, Dorian, Lydian, Penta, Min Penta, Hirajoshi, Pelog, Whole Tone), Mutate (hits wander to nearby scale notes), Play (Transport, Hold Key, Always) |
| Each ring, A to D | Steps (1 .. 16), Hits ("5 of 16"), Rotate, Chance; Pitch (a scale degree, shown as the note it plays), Voice (Bell, Wood, Glass, Kalimba, Drum, Gong), Level, Pan |
| Sound | Decay (25 .. 300 % of each voice's natural ring), Brightness (mallet hardness and overtones), Echo (ping-pong, a dotted 1/8 at the MPC's tempo), Space (a room), Volume |
| Programs | Orbit, Gamelan, Tresillo Drums, Glass Rain, Kalimba Lullaby, Polymeter 5:7, Deep Gongs, Clockwork |

## Playing it

- **Play = Transport** (default): the rings run while the MPC plays, locked to the song position: step n of the song
  is always the same step, so loops and locates always land on the same pattern. While the MPC is stopped, holding a
  pad runs the rings from the top, so you can audition sounds in the browser.
- **Hold Key**: the rings run only while a key or pad is held, from the top each time.
- **Always**: like Transport, but free-runs at the MPC's tempo while stopped too.
- In every mode the last key you play transposes the scale (C3 = as set). Play a sequence of pads or keys in a
  track and Orbit follows your chords.

Things to try: give one ring 16 steps and another 12, 7 or 5, and listen to them meet again (the STEPS picture on
each ring page says how often). Raise Mutate for melodies that never quite repeat; lower a ring's Chance for sparse,
breathing parts. Rotate shifts a ring's pattern against the others without changing its feel.

## How it works

Patterns: ring step `i = (songStep + Rotate) mod Steps` is a hit when `(i x Hits) mod Steps < Hits` (the Bresenham
form of the Euclidean algorithm: for Hits 3 of Steps 8 it gives the tresillo). The song step is
`floor(ppqPos / stepLength)`, so the pattern is a pure function of the song position.

Voices: each hit strikes one of three voices per ring (12 in all; when all three are busy, the quietest fades out
over 1 ms and restarts). A voice is up to six resonant modes, each a "magic circle" oscillator (two multiplies and
adds per sample, stable at any frequency, no transcendental functions per sample), tuned to the voice's mode ratios:
the minor-third bell's hum, prime, tierce, quint and nominal; a marimba bar's 1 : 4 : 10; a glass's stretched
partials; a kalimba tine's 1 : 5.6 : 14; a drum head's Bessel modes (with a pitch drop); a gong's dense cluster.
Each mode's decay time falls with its ratio, so overtones die first, as in real objects. The mallet is a half-sine
force pulse (0.15 to 2 ms, never longer than half the note's period): short pulses excite the upper modes, long
ones only the lowest; together with a velocity- and Brightness-dependent spectral tilt that is where the hard and
soft strikes come from. A short noise click marks the contact.

After the voices: a ping-pong echo (3/16 of a bar, band-limited 150 Hz to 4.2 kHz in its feedback so repeats get
darker and thinner), a 4-line feedback-delay-network room (the same design as examples/Modal), and a soft limiter
with a ceiling of -0.45 dBFS.

CPU: about 0.3 to 0.4 % of real time for the programs on an Apple M-series computer, 0.5 % in the worst case
(every ring 16 of 16 at 1/32, gongs, Decay 300 %). Silent voices cost nothing.

Known limits: the Hits readout ("5 of 16") updates the next time Hits is shown or changed, not the moment Steps
changes (asking the MPC to refresh the display rebuilds the whole page, so Orbit does not do it while a knob
turns). The touch-screen pictures of each ring show its voice and its length, not its exact pattern: a picture can
follow only one parameter.

## Files

- `src/Orbit.cpp` - the whole plugin (sequencer, voices, echo, room, parameters, programs).
- `ui.json` - six touch pages in Q-Link columns of four, with pictures (page `art`): ORBIT (the animated orrery,
  `orbit_anim.png`), RING A .. D (the ring's voice and its spectrum, `voice_strip.png`, following its Voice; its
  length against the bar, `steps_strip.png`, following its Steps), SOUND (`echo_strip.png`, `space_strip.png`).
- `art.py` - draws all of these and the Sounds mode tile and Track Edit icon (`browser_images/`) with
  `tools/skin_art.py`. Needs Pillow; the PNGs are committed.
- `gui_layout.py` - writes the desktop layouts: the plugin window (`assets/GUI-Popout.json`, 1152 x 596 on screen) with
  ORBIT, RING A | B | C | D tabs in the rings' colours and SOUND sections, 21 controls in view; and the Program Edit
  panel (`assets/GUI-ProgramEdit.json`, 896 x 359) with the 12 controls that shape the sound most (Root, Scale, each
  ring's Voice and Hits, Decay, Volume).

## Build, test, listen

```
python tools/build.py examples/Orbit --desktop
.sdk-tools/host_sim examples/Orbit/build/native/orbit.dylib test --seconds 3 --playing
.sdk-tools/host_sim examples/Orbit/build/native/orbit.dylib render --program 1 --notes 0:60:100:0.1 --seconds 12 --out gamelan.wav
.sdk-tools/host_sim examples/Orbit/build/native/orbit.dylib render --stopped --set Play="Hold Key" --notes 0.5:60:100:4 --out hold.wav
python tools/preview_ui.py examples/Orbit
```

`test --playing` reports one WARN: the instrument is still sounding after all-notes-off. That is by design: with
Play = Transport the rings keep running for as long as the MPC plays.

## Licence

MIT, like the rest of the SDK. All DSP and artwork are original to this example. Euclidean rhythms (Toussaint,
2005; Bjorklund's algorithm) and modal synthesis are long published; no third-party code is used.
