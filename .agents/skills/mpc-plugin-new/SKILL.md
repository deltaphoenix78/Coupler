---
name: mpc-plugin-new
description: Create a new MPC plugin project from a plain-language description (a synth, drum machine, sequencer-instrument or audio effect for Akai MPC standalone hardware). Use when the user asks to make, start, scaffold or build a new plugin, or describes an instrument or effect they want on their MPC.
---

# Create a new MPC plugin

You turn a description into a complete plugin project under `plugins/<Name>/` that builds, tests and packages with the SDK tools. Work in this order; do not skip the build and test steps.

## 1. Decide the shape (ask only if truly ambiguous)

From the description, settle:
- **Kind**: `instrument` (makes sound from MIDI notes: synths, drum machines, samplers, sequencer-instruments) or `effect` (processes the track's audio; receives NO MIDI). An arpeggiator or step sequencer must be an instrument that makes its own sound, because plugins cannot send MIDI to the MPC.
- **Name** (short, 1–3 words) and **manufacturer** (the user's name or brand). See "Confirm the manufacturer and plugin name" below; never invent a generic manufacturer such as "MPC Vibecoder".
- **Parameters**: 6–24 is typical. Each gets a short screen name (≤ 12 chars), a kind (float / int / bool / choice), range, unit, default. Group them into pages of ≤ 16 for the UI.
- **Where it will run**: ask once, in plain words: *standalone MPCs only*, or *standalone and the MPC desktop software on this computer too* (builds Mac + Windows libraries so they can test it locally). Default to standalone only if they decline to choose. See the `mpc-plugin-local` skill.
- **MPE (synths)**: when the description is a synth (any pitched instrument played from notes), ask once, in plain words, whether it should support MPE: *each note gets its own pitch bend, pressure (Press) and slide, from the MPC's pads or an MPE controller*. Also ask, if it is a yes, whether Press and Slide should have selectable destinations (Dest. and Depth controls, e.g. Pitch / Cutoff / Reso / Amp / Pan / Vibrato) or go to fixed places you choose. Mention it with the other questions, not separately. Default to no MPE if they do not answer. Drum machines and effects do not get the question (effects get no MIDI). See `docs/mpe.md`.
- **Channels**: instruments 0 in / 2 out (multi-out: 4, 6 or 8 outs as stereo pairs); effects 2 in / 2 out.
- **MPC Sample Knob FX (effects only)**: choose the 3 parameters for the knobs and the 3 for SHIFT + knobs, each with a label of about 8 characters, and a `shortName` (≤ 12 characters). On the MPC Sample these 6 are the plugin's whole UI. Put the most-played controls (character, amount) on the knobs and the next most useful on SHIFT; leave SHIFT knobs empty rather than filling them with filler. Show the choice to the user with the parameter list. Instruments do not run on the MPC Sample. See `docs/knob-fx.md`.

### Confirm the manufacturer and plugin name

The manufacturer name appears on the MPC, in the folder name and in the plugin's permanent identity, so it must be a real, deliberate choice.

- If the user's prompt already gives their name or brand (e.g. "by Acme Audio"), use it and do not ask again.
- If it does not, **stop and ask before scaffolding**: "What name should appear as the manufacturer of this plugin? This is usually your name or your brand."
- In the same message, show the plugin name you propose (e.g. "I'd call the plugin **Wobble Bass**") and invite the user to change it. If they gave a name, show that instead and still allow changes.
- Wait for the answer. Only continue once both names are settled. If the user declines to give a manufacturer, ask once more explaining that it is shown on the device and is hard to change later; only then accept their stated preference.
- Do not rename after the build: `uid`, folder and `plugin.json` are derived from these names (see the "Identity is permanent" rule in AGENTS.md).

## 2. Scaffold

```
python tools/new_plugin.py "<Name>" --vendor "<Manufacturer>" --kind instrument|effect [--mpe]
```

`--mpe` (instruments) puts `enableMpe()` at the end of the constructor and `"supportsMPE": true` in `plugin.json`: that key is what makes the MPC show an **MPE** pill on the plugin's Sounds mode tile and "MPE" beside its name in the plugin browser (`docs/mpe.md`, "The MPE badge").

This creates `plugins/<Name>/` with `plugin.json`, `src/<Class>.cpp`, `ui.json`, `README.md`. The printed `uid` is already written into both `plugin.json` and the C++ `MPC_FOURCC(...)`; they must stay equal.

## 3. Write the plugin

Edit `src/<Class>.cpp`. Read `framework/mpc_plugin.h` once (it is short) and follow `docs/dsp-cookbook.md`. Use the helpers in `framework/dsp/` (`oscillator.h`, `svf.h`, `adsr.h`, `delay_line.h`, `smoother.h`, `voice.h`, `lfo.h`, `biquad.h`, `tempo.h`, `math.h`) rather than writing filters and envelopes from scratch. Study `examples/SimpleSynth`, `examples/StereoDelay` and `examples/DrumSynth` for structure.

Rules that are not negotiable:
- No allocation, locks, logging or file I/O inside `process()`. Allocate in `prepare()`.
- Treat `maxBlockSize` as a maximum; `ctx.numFrames` varies between 32 and 512.
- Parameter 0 gets nudged by the host on every load: make it harmless (master volume) and keep `parameterChanged()` side-effect free.
- Clamp everything that feeds a filter or a divide. Reset state in `reset()`.
- Keep CPU modest: the MPC is far slower than a laptop. Per-block coefficient updates, per-sample arithmetic only.
- Parameter `id` strings and the `uid` are permanent once users have projects.

For an **MPE** instrument: keep `enableMpe()` after every other parameter; for selectable destinations pass them in `mpc::MpeOptions` (`o.destinations = {...}`; `o.arp = true` adds the Arp rows for a synth with an arpeggiator). Feed every MIDI event to an `mpc::dsp::MpeInput` first, allocate and release notes by note **and channel**, and apply each voice's per-note bend, Press and Slide (smoothed) as `docs/mpe.md` and `examples/SimpleSynth` show. Do not hand-write the MPE parameters or their page: the build generates the MPE settings page. Keep `"supportsMPE": true` in the project's `plugin.json` (a JSON boolean; the build also writes it into the output from the code and the validator stops on a mismatch). host_sim's MPE check must pass. Its tile (below) must keep the top-right corner clear for the MPC's MPE badge; `make_tile.py` does that by itself.

For an effect, set `shortName`, `knobs` and `shiftKnobs` in `plugin.json`: each knob is `{"parameter": <0-based index from ParamIndex>, "label": "..."}`, in knob order 1, 2, 3. The effect template maps its Gain/Tone/Mix; replace that with your own parameters. Always give a label (without one the MPC Sample shows `Param <index + 1>`).

Then edit `ui.json` using the `mpc-plugin-ui` skill: give every control a kit widget (`knob`, `fader` or `switch`, see its heuristics) instead of the generic slider, and pick one theme. Then write `README.md` (what it does, the parameter list, tips). If the plugin needs sample, wavetable or other data files, put them in `plugins/<Name>/Content/` and load them with `mpc::contentPath(...)` / `dsp::loadWav` (see the `mpc-plugin-dsp` skill); never use absolute paths.

For an **instrument**, after the UI is settled and the first build is clean, make its Sounds mode tile and Track Edit icon with the `mpc-plugin-images` skill (`python tools/make_tile.py plugins/<Name> --preview plugins/<Name>/build/tile-grid.png`), look at them, and rebuild. Effects do not have these images.

## 4. Build, test, iterate

```
python tools/build.py plugins/<Name>             # add --desktop if they want desktop builds
.sdk-tools/host_sim "plugins/<Name>/build/native/<slug>.dylib" test --seconds 3 --wav plugins/<Name>/build/test.wav
```
(`.so` on Linux, `.dll` on Windows.) For effects, read the validator's Knob FX lines (`knob 1 -> [2] "Time" ...`) and check each knob names the parameter you meant. Fix every compiler error and every `FAIL` in the report; take `WARN` lines seriously (silence, clipping, CPU). Rebuild until clean. See the `mpc-plugin-build` and `mpc-plugin-test` skills.

## 5. Hand over

Always ASK (never install without a yes: the user decides what is installed where) whether they want both test installs (see `mpc-plugin-local` section 1a): in the MPC software on this computer if built with `--desktop` (the desktop software must be **3.10.2 or later**, say so), and on a standalone MPC over the network: look for it first with `python3 tools/mpc_discover.py --json` (`mpc-plugin-find`) and offer it by name ("your MPC XL"); do not ask for an IP address unless none is found (`mpc-plugin-deploy`). For an effect, also ask whether they want it installed on an MPC Sample through its microSD card (`mpc-plugin-deploy`, MPC Sample section).


Tell the user: the output folder path (`plugins/<Name>/build/<Manufacturer> - VST - <Name>/`), how to copy it to `VST2 Plugins` on a drive, that the MPC needs MPC OS 3.10.1 or later, and that External plugins must be enabled on the device (Preferences → Enhancements (Beta) → Enable Enhancements and External Plugin Support), and offer to package it (`mpc-plugin-package` skill). For an effect, add that it also runs on the MPC Sample as Knob FX (firmware v1.4.0 or later; MIDI Config → Dev Enhancements (Beta), then Custom Plug-In Support) and list its 3 + 3 knobs. For an MPE instrument, say how to play MPE: turn MPE on for the track in the MPC's MPE settings (the MPC then sets the plugin's zone and bend range when the plugin is put on a track; otherwise set them on the plugin's **MPE** page, opened with its MPE button). For an instrument, say it does not run on the MPC Sample, and show its Sounds mode tile (where to find it: **Sounds** → Plugins). If they chose desktop builds (or want to try it on their computer), install it with `tools/mpc_local.py` and tell them to use **Tools > Rescan 'External' Plugins** if MPC 3 is running, or that it appears when MPC 3 next starts (`mpc-plugin-local` skill). Summarise the parameters and pages you created.
