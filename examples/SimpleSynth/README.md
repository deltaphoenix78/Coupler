# Simple Synth (example)

An 8-voice subtractive synthesizer for the Akai MPC. Instrument, 0 in / 2 out, MIDI in.

| | |
|---|---|
| Oscillators | 2 x PolyBLEP (sine / triangle / saw / square), octave, semitone, cent detune, pulse width |
| Filter | Cytomic SVF (LP / BP / HP / notch), resonance, drive, key tracking, ADSR with +/- amount |
| Amp | ADSR, velocity sensitivity, master volume |
| Modulation | LFO (5 shapes) to pitch and filter, free Hz or tempo-synced to the MPC sequencer, mod wheel vibrato |
| Performance | glide (portamento), pitch bend with adjustable range, sustain pedal, voice stealing |
| MPE | per-note pitch bend; Press opens the filter and lifts the level; Slide moves the cutoff (fixed destinations, so the MPE settings show only the Press and Slide switches). See `docs/mpe.md`. |
| Presets | Init, Fat Bass, Sub Thump, Soft Pad, Pluck, Bright Pluck (MPC preset files) |

## Files

- `plugin.json` - manifest. `uid` "MxSy" equals `MPC_FOURCC('M','x','S','y')` in the source.
- `src/SimpleSynth.cpp` - the whole plugin (one file, ~330 lines).
- `presets/presets.json` - the factory presets, made into MPC preset files (`Presets/*.xpl`) by the build with `tools/presets.py`. See `docs/presets.md`.
- `ui.json` - four screen pages: OSC, FILTER, AMP, LFO, plus the generated MPE settings sub-page of OSC (its MPE button opens it). The LFO page shows "LFO Rate" only when "LFO Sync" is Off and "LFO Div" only when it is On (`visibleWhen`).
- `gui_layout.py` - writes the MPC desktop software's layouts into `assets/` with `tools/gui_builder.py`: `GUI-Popout.json`, a plugin window organised for navigation (tabbed OSC 1 / OSC 2 and AMP / FILTER sections, a "..." filter detail panel, controls that follow Wave and Sync; at most 23 of the 42 parameters in view, the 8 MPE settings in an MPE pop-up opened by its MPE button), and `GUI-ProgramEdit.json`, a 13-control front panel. `assets/` also holds the kit pieces they use beyond the touch UI's. Run it after a build, then `python tools/preview_ui.py examples/SimpleSynth`. See `docs/desktop-gui.md` section 7.

Build and test with the SDK tools:

```
python tools/build.py examples/SimpleSynth
```

## How the source is structured

1. **Parameters**: an `enum Params { kOsc1Wave, ... kNumParams }` and the constructor adds them in the same order, so `get(kCutoff)` always hits the right one. A `mpc::log()` check warns if the two drift apart.
2. **Presets**: no built-in programs. The factory sounds are MPC preset files made from `presets/presets.json`, and a plugin ships one or the other, never both (`docs/presets.md`). For built-in programs with `addProgram()`, see `examples/StereoDelay` and `examples/DrumSynth`.
3. **Voice**: a `struct Voice` holds two `PolyBlepOsc`, one `SVF`, two `ADSR`, a `Smoother` for glide and the note/velocity. `VoiceAllocator<8>` decides which voice to use (oldest released voice first), handles the sustain pedal and pitch bend.
4. **Sample-accurate MIDI**: `process()` walks the events in order, renders audio up to each event's `sampleOffset`, then applies the event.
5. **Control rate**: pitch, cutoff modulation and the filter's `tan()` run every 16 samples; envelopes, oscillators and the filter core run every sample. This keeps CPU low without audible stepping.
6. **Tempo sync**: when "LFO Sync" is on, `lfo.setTempoSync(ctx.transport.bpm, divisionBeats(div))` and, while the sequencer plays, `lfo.syncToPpq(ctx.transport.ppqPos)` locks the LFO phase to the song.
7. **No allocation in process()**: the only scratch buffer is a fixed 64-sample array; longer blocks are rendered in chunks.
8. **MPE**: `enableMpe()` at the end of the constructor appends the standard MPE parameters. Every event goes to an `MpeInput` first, which keeps per-channel bend, pressure and slide while MPE is on; notes are allocated and released by note and channel, and each voice reads its own channel's values at control rate through two `Smoother`s.

See `docs/dsp-cookbook.md` for the general recipe this follows.
