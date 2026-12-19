# Changelog

All notable changes to the MPC Plugin SDK are recorded here, newest first.

## 1.2

### New

- **MPE instruments.** An instrument can now respond to MPE: each note gets its own pitch bend, pressure and
  slide, from the pads or an MPE controller. It takes one line of code, and the MPC shows an MPE badge on the
  instrument. Simple Synth now plays MPE.
- **Plugins in the MPC desktop software.** Plugins can also be built for MPC 3 on Mac and Windows, and installed
  on your own computer to try them (MPC 3.10.2 or later). They can have their own window there, and their own
  panel in Program Edit.
- **Signing for desktop builds**, so you can share them with other people. Mac notarisation and Windows signing
  have not been tested yet.
- **Presets as MPC preset files**, organised in folders, as an alternative to presets built into the plugin.
- **Pictures on plugin screens**: artwork, pictures that change with a setting, and simple animations.
- **A tile and an icon for instruments**, shown in the MPC's Sounds browser and on the Track Edit button.
- **Five new example plugins** to learn from and play with, each with presets, illustrated screens and its own
  desktop window:
  - **Modal**: struck bells, wooden bars, glass, metal plates and drums.
  - **Orbit**: evolving rhythms and melodies that play themselves, in time with your song.
  - **Bloom**: turns any sound into a shimmering cloud, and can freeze it.
  - **Cathedral**: a large reverb with an optional shimmering, pitched tail.
  - **Sympathy**: makes any sound ring with a chord of strings.

  Bloom, Cathedral and Sympathy also work on the MPC Sample.
- **Guidance on designing plugin screens**, for the MPC and the desktop software, and build warnings when text is
  too small to read, a control too small to touch, or colours too close to read.
- **Install on your MPC without typing its IP address.** Ask your AI agent to "install it on my MPC" and it finds
  the MPC on your network. If you have more than one, it asks which.
- **See a plugin's screens without an MPC**, as pictures on your computer, with problems such as overlapping
  controls pointed out.
- **Listen to a plugin on your computer**: the test tool can save a sound file of it.
- **Works with more AI agents**: GitHub Copilot, Cursor, Gemini CLI and OpenCode, as well as Claude Code and
  Codex.
- **A version number for the SDK.** Every build shows it, and each new plugin records the version it was made with.

### Changed

- **Easier to read and to touch.** Plugin screens on the MPC have bigger buttons and faders and lighter text.
  Desktop windows use larger text, so they stay readable when scaled down. All the examples follow this, and Drum
  Synth now has its own desktop window. Rebuild your plugins to get the new screens.
- **Track Edit icons look like the MPC's own**: round, in the colours of the instrument's tile, with a white
  arrow. The build warns about an icon that does not.
- Shared plugins leave out desktop builds that are not properly signed, because they would not load on other
  people's computers.
- A plugin uses either built-in presets or preset files, never both.
- Your AI agent still asks before installing, updating or removing anything, on your computer or on an MPC.

### Fixed

- Switches, choice buttons and the MPE settings could be hard or impossible to press, on the MPC and in the
  desktop software.
- A picture with an empty name could crash the MPC. The build now checks every picture on a plugin's screens.
- Some text on plugin screens was blank, and a screen with incomplete text settings showed as an empty box.
- Tabs and "…" buttons in a desktop window could ignore clicks.
- Pictures in a desktop window could look cut off or out of place.
- The Stereo Delay example now has presets.
- Smaller fixes to building, presets, packaging, the screen preview and the documentation.

## 1.1

### Added

- **MPC Sample support: ability to build Knob FX.** Effect plugins run on the MPC Sample (firmware
  v1.4.0 or later, *Custom Plug-In Support* on); instruments do not. An effect's `plugin.json`
  gains `shortName`, `knobs` and `shiftKnobs`: the 3 + 3 parameters on the MPC Sample's knobs,
  which are the plugin's whole UI there. The effect template and StereoDelay include a mapping,
  the validator checks and prints it, and the deploy skill installs through the MPC Sample's
  microSD card in SD Card Access mode. See `docs/knob-fx.md`.
- **Optional background image per UI page**: a `ui.json` page can name a PNG (`background`)
  from `assets/`, drawn over the background colour and behind the controls.
- **`ui.json` `qlinkGroups`** (`"columns"` default, or `"rows"`): Q-Link group orientation for
  the whole plugin.
- New validator checks: Q-Link rectangles that cut through a control, run off the tab area or sit
  unevenly (also for hand-written skins).

### Changed

- Q-Link group rectangles are now computed from each group's controls with an equal 10 px gap on
  every side, instead of one fixed tall rectangle on every page that cut into knobs and switches.
- `gen_ui.py` warns, naming each control and the kit widget to use instead, when a UI that uses
  kit widgets still has generic sliders. Long choice lists use `knob` with the overlay `menu`
  (themed). Templates scaffold kit widgets (`knob`, `fader`, `switch`); SimpleSynth and
  StereoDelay no longer use sliders. Guidance now says never to use the plain slider in a themed UI.
- Skills and `AGENTS.md` ask after a clean build whether you want a test install on a standalone MPC,
  and must wait for a yes before installing, updating or removing anything. A clean build or an
  earlier yes is not permission.

### Fixed

- `gen_ui.py` warns when a page `background` image is missing from `assets/`.

## 1.0

First public release. An SDK for building instrument and effect plugins for
Akai MPC standalone hardware from a plain-language description, using an AI coding agent
(Claude Code or Codex), and installing them directly onto the MPC. Requires MPC OS 3.10.1 or
later with *External Plugin Support* enabled. Runs on MPC X, X SE, Live, Live II, One, One+,
Key 61, Key 37, Force (32-bit) and MPC Live III, MPC XL and later (64-bit).

- **Framework** (`framework/`): header-only `mpc_plugin.h` (parameters, MIDI, transport, state,
  programs), `mpc_vst2_abi.h` (clean-room description of the VST 2.4 binary interface),
  `mpc_resources.h`, and `dsp/` building blocks: oscillators, biquad/SVF/one-pole filters, ADSR,
  LFO, delay line, noise, smoothing, voice allocation, tempo helpers, MIDI CC and WAV helpers.
- **Tools** (`tools/`): `build.py` (one-command cross-compile for both MPC CPU families, plus
  native, with Docker support), `host-sim` (command-line host that behaves like the MPC, for
  testing on your computer), `validate.py`, `gen_ui.py` (scripted UI from `ui.json`),
  `package.py`, `mpc_remote.py` (install and manage plugins on an MPC over the network),
  `new_plugin.py`, `make_ui_kit.py` and `make_knob.py` (film-strip knobs, faders, switches).
- **UI**: the `ui.json` scripted UI system with pages, Q-Link mapping and a `ui-kit/` of
  unipolar/bipolar film-strip knobs, faders and switches in several colour themes.
- **Examples** (`examples/`): `SimpleSynth` (8-voice subtractive synth with presets),
  `StereoDelay` (tempo-synced effect) and `DrumSynth` (multi-output drum instrument).
- **Templates** for new instrument and effect projects, and JSON Schemas for `plugin.json` and
  `ui.json`.
- **Docs** (`docs/`): plugin folder format, host contract, building, install and test, DSP
  cookbook, UI guide and reference, presets, troubleshooting, FAQ and legal notes.
- **Agent skills** (`.claude/skills/`, `.agents/skills/`): new, dsp, ui, build, test, package,
  presets, deploy and troubleshoot, plus `AGENTS.md` / `CLAUDE.md`.
