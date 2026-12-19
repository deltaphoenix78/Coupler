---
name: mpc-plugin-dsp
description: Write or change the audio code (DSP, voices, MIDI handling, parameters, state) of an MPC plugin using the SDK framework. Use when adding features, fixing sound problems, adding parameters, changing synthesis or effect algorithms, or porting existing DSP to an MPC plugin.
---

# Working on plugin DSP

## Know the framework

Read `framework/mpc_plugin.h` (class `mpc::Plugin`) before editing. Key points:
- Declare parameters in the constructor with `addParam(mpc::floatParam/logParam/intParam/boolParam/choiceParam(...))`; keep the returned index in a member. Order = parameter index = what the MPC sees. Append new parameters at the end; never reorder or rename `id` strings.
- **Effects: the MPC Sample Knob FX mapping uses the same indices.** `knobs` / `shiftKnobs` in `plugin.json` name parameters by 0-based index (`{"parameter": 2, "label": "Time"}`), up to 3 each. Whenever you add, remove or re-purpose a parameter, check the mapping still points at the parameters you mean (`python tools/validate.py plugins/<Name>` prints it). Parameters not on a knob stay at program 0's value on the MPC Sample. See `docs/knob-fx.md`.
- Read values in `process()` with `get(i)` (plain value), `getBool(i)`, `getInt(i)`. Smooth anything audible with `dsp::Smoother`.
- `process(mpc::ProcessContext& ctx)`: `ctx.inputs[ch][i]` (may be null for 0-input instruments), `ctx.outputs[ch][i]` (already zeroed), `ctx.numFrames`, `ctx.midi[0..numMidiEvents)` sorted by `sampleOffset`, `ctx.transport` (bpm, ppqPos, playing), `ctx.sampleRate`.
- `prepare(sampleRate, maxBlock)` allocates and sets coefficients; `reset()` clears state (called on resume and after state load).
- Extra state beyond parameters: `saveExtraState` / `loadExtraState` (byte vector). Built-in presets: `addProgram`.
- **Files shipped with the plugin (samples, wavetables, impulse responses, data tables)**: put them in `plugins/<Name>/Content/` (any subfolders). `build.py` copies that to `Content/` beside `Plugin Skins/`. In code, `#include "dsp/wav.h"` (mpc_plugin.h already pulls in `mpc_resources.h`) and use `mpc::contentPath("Samples/kick.wav")`, `dsp::loadWav(path, wav)` (PCM 8/16/24/32 + float WAV -> float channels), `mpc::readFile` / `mpc::readTextFile` for anything else, `mpc::pluginFolder()` for the plugin folder. The path comes from where the loaded library lives (VST2 gives no other way), never hard-code one. Load in the constructor / `prepare()` / `loadExtraState()`, never in `process()`; keep data in members; if loading fails, fall back to a generated sound. Keep memory small (each instance loads its own copy). Test under `host_sim` works without setup (it finds the project's `Content/`); `MPC_PLUGIN_FOLDER=<dir>` overrides. Only use content you may redistribute and record the licence in the README. See cookbook §11b.
- Custom value text: override `formatValue(index, plain, out)`.

## Patterns

- **Poly synth**: `dsp::VoiceAllocator<8>` + per-voice oscillator/filter/envelopes; render voices into the output, apply master gain. See `examples/SimpleSynth`.
- **Drum instrument**: map notes to voices; one-shot envelopes; multi-out by writing to `ctx.outputs[2..3]`. See `examples/DrumSynth`.
- **Effect**: read `ctx.inputs`, write `ctx.outputs`; dry/wet mix; tempo-sync via `ctx.transport.bpm` and `dsp/tempo.h`. See `examples/StereoDelay`.
- **Sequencer-instrument**: derive the step from `ctx.transport.ppqPos` when `playing`, trigger internal voices; never use wall-clock time.
- **MIDI**: handle `isNoteOn`, `isNoteOff`, `isAllNotesOff`, `isPitchBend` (`pitchBend()` −8192..8191), `isController` (CC 1 mod wheel, 64 sustain). Note-on with velocity 0 is a note-off (`isNoteOff()` already covers it).
- **MPE** (instruments; `docs/mpe.md`): `enableMpe(mpc::MpeOptions)` as the LAST call of the constructor appends the standard MPE parameters (fixed ids and names: never declare them by hand, never put them before other parameters, never rename them). `MpeOptions::destinations` (e.g. `{"Pitch","Cutoff","Reso","Amp","Pan","Vibrato"}`) adds Press/Slide Dest and Depth; leave it empty when the code decides what Press and Slide modulate; `arp = true` adds the Arp rows for a synth with an arpeggiator. In `process()`: `mpe()` (zone, channels, bend range, on) and `mpePerformance()` (Press/Slide on, dest, depth) once per block; `MpeInput` from `dsp/mpe.h` gets every event first (`if (mpeIn.handle(e)) continue;`); `alloc.noteOn(note, vel, nullptr, e.channel())` and `alloc.noteOff(note, m.enabled ? e.channel() : -1)`; per voice `mpeIn.bendSemitones(ch)` + `mpeIn.masterBend() * normalRange`, `mpeIn.pressure(ch)`, `mpeIn.slide(ch)`, smoothed. Start a voice from its channel's current values (the MPC sends them just before the note-on). The MPC sets the MIDI Settings itself through the SDK's extension and never sends the MPE Configuration Message. Adding MPE to a released plugin is fine (the parameters are appended), but it changes the parameter count: check `ui.json` still names what you meant. Whenever you add `enableMpe()`, also add `"supportsMPE": true` to the project's `plugin.json` (JSON `true`, beside `"category"`): it is what shows the **MPE** pill on the plugin's Sounds mode tile and "MPE" in the MPC's plugin browser (`docs/mpe.md`, "The MPE badge"); remove it if you take MPE out. If the plugin has a Sounds mode tile, check that its name keeps out of the top-right corner, where the badge is drawn (rerun `make_tile.py`, or see the `mpc-plugin-images` skill). `examples/SimpleSynth` is the reference.

## Realtime rules

No `new`/`malloc`/`std::vector::push_back`/`std::string` in `process`; no mutex; no `printf`; no file access. Treat `maxBlockSize` as a ceiling. Check array indices (note numbers 0–127, voice indices, delay reads). Avoid per-sample `std::pow`, `std::exp`, `std::sin` in inner loops; compute coefficients per block or use `dsp/math.h` approximations. Denormals are flushed by the framework.

## Performance budget

One instance should use well under 15% of a Cortex-A17 core at 128 frames / 44.1 kHz. Rough costs: a PolyBLEP oscillator ≈ cheap, a TPT SVF ≈ cheap, `std::sin` per sample ≈ expensive, 8 voices × (2 osc + filter + 2 env) ≈ fine, oversampling ≈ multiply everything.

## After changing code

Rebuild and run the host simulator (`mpc-plugin-test` skill). If you added parameters, update `ui.json`, the Knob FX mapping (effects) and the README's parameter list, and bump `version` in `plugin.json`.

More: `docs/dsp-cookbook.md`, `docs/host-contract.md`.
