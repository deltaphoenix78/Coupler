# Bloom (example)

A granular cloud and freeze effect for the Akai MPC. Bloom keeps the last ~11 seconds of the track in a buffer and
plays it back as a cloud of up to 32 short grains, each with its own position, length, pitch, direction, envelope
and place in the stereo field. Turn on **Freeze** and the cloud keeps playing what it holds, forever, while the
track carries on underneath. Effect, 2 in / 2 out. Runs on every MPC, and on the MPC Sample as a Knob FX.

| | |
|---|---|
| Cloud | Position (how far back), Size (10 ms .. 1 s), Density (1 .. 100 grains per second), Spray (random extra distance), Drift (Position slowly wanders), Shape (percussive .. smooth .. swell), Width (random stereo placement) |
| Pitch | Pitch (-24 .. +24 st), Harmony (Free, Octaves, Oct Up, Fifths, Major, Minor, Sus4, Penta) with Pitch Rand (how far the random intervals reach), Detune, Reverse (chance a grain plays backwards) |
| Space | Diffuse (allpass smearing into a haze), Feedback (the cloud back into the buffer: with Oct Up it climbs into shimmer), Tone (dark .. thin), Duck (the cloud dips while the input is loud) |
| Time | Sync: Free, or grains on a note grid (1/32 .. 1/1) locked to the MPC's transport |
| Programs | Cloud, Shimmer Bloom, Frozen Fields, Glitch Grid, Reverse Swell, Dust Octave, Grain Chorus, Major Halo |

## MPC Sample (Knob FX)

| | Knob 1 | Knob 2 | Knob 3 |
|---|---|---|---|
| normal | Size | Density | Mix |
| SHIFT | Freeze (turn past halfway) | Pitch | Feedback |

Everything else stays at the "Cloud" program's values (program 0), a rounded general-purpose cloud.

## How it works

The input (plus feedback) is written into a stereo ring buffer whose length is a power of two, so wrapping is a bit
mask. A scheduler starts grains at Density per second, with the interval randomised between 0.5x and 1.5x so the
cloud never ticks, or exactly on the tempo grid when Sync is set. Each grain reads the buffer with 4-point Hermite
interpolation (clean when pitched up two octaves), through a raised-cosine envelope whose peak Shape moves, and
through a 2 x 2 matrix that keeps (1 - Width) of the original stereo image and pans the rest at random.

Harmony picks each grain's interval at random from the allowed set within +-Pitch Rand (Oct Up only upwards), so
Major with Pitch Rand 12 gives a shimmering triad over an octave either side. The sum is scaled by the expected
overlap (Density x Size), so changing either keeps the level steady, then smeared by four allpasses per side and
filtered by Tone. Feedback is high-passed at 90 Hz and soft-limited before it goes back into the buffer, so even 95 %
cannot run away.

Grains start at least one 32-sample chunk behind the write head: the cloud for a chunk is rendered before that
chunk is written. A grain that would run past the end of the recording (pitched up, or Freeze just switched on)
is moved back or faded out first, so Freeze never clicks. See the comment block at the top of `src/Bloom.cpp`.

CPU: grains are rendered in an outer loop per grain with all their state in registers. About 1 % of a
Cortex-A17 core per 8 overlapping grains (an estimate from desktop measurements: the busiest settings,
32 grains with Diffuse and Feedback, take under 1 % of one core on an Apple M-series computer).

## Files

- `src/Bloom.cpp` - the whole plugin (DSP, parameters, programs).
- `ui.json` - three touch pages, CLOUD, PITCH and SPACE, in Q-Link columns of four. Pictures (page `art`):
  an animated cloud of grains rising from the capture buffer (`cloud_anim.png`, `"animated": true`), a flower
  whose petals are the current Harmony's intervals (`harmony_strip.png`, follows Harmony) and Freeze's state
  (`freeze_strip.png`: flowing streams or an ice crystal).
- `art.py` - draws the page backgrounds and pictures with `tools/skin_art.py`. Needs Pillow; the PNGs are committed.
- `gui_layout.py` - writes the desktop software's plugin window (`assets/GUI-Popout.json`, 1168 x 490): a FLOW |
  FREEZE switch, the animated cloud, the harmony flower and every control but two (Drift and Width are behind
  the CLOUD section's "..." button).
- `plugin.json` - including the MPC Sample Knob FX mapping (`knobs`, `shiftKnobs`).

## Build, test, listen

```
python tools/build.py examples/Bloom --desktop
.sdk-tools/host_sim examples/Bloom/build/native/bloom.dylib test --seconds 3
.sdk-tools/host_sim examples/Bloom/build/native/bloom.dylib render --program 1 --input pad --out shimmer.wav
.sdk-tools/host_sim examples/Bloom/build/native/bloom.dylib render --input pluck --at 2.5:Freeze=On --seconds 8 --out freeze.wav
python tools/preview_ui.py examples/Bloom
```

## Licence

MIT, like the rest of the SDK. All DSP and artwork are original to this example.
