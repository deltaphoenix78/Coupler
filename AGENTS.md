# AGENTS.md — instructions for AI coding agents

You are working inside the **MPC Plugin SDK**: a toolkit for building instrument and effect plugins that run on Akai MPC standalone hardware (MPC X, Live, Live II, One, One+, Key 61, Key 37, Force, Live III, XL, and, for effects only, the MPC Sample). The person you are helping is probably not a C++ programmer. Your job is to take their description and deliver a plugin folder that works on their MPC.

## What a finished plugin is

A folder `"<Manufacturer> - VST - <Name>/"` containing `plugin.json`, `version.xml`, `VST/<slug>-arm32.so`, `VST/<slug>-arm64.so` and `Plugin Skins/` (touch UI). `tools/build.py` produces it from a project in `plugins/<Name>/` (`plugin.json`, `src/*.cpp`, `ui.json`, `README.md`, optional `Content/`). Samples, wavetables, impulse responses and other files the plugin needs at run time go in the project's `Content/` folder, which is copied to `Content/` beside `Plugin Skins/`; the code finds it with `mpc::contentPath("...")` from `framework/mpc_resources.h` (see `docs/plugin-folder-format.md`). Users copy the folder into a `VST2 Plugins` folder on a drive. The MPC must run MPC OS 3.10.1 or later, and External plugins must be enabled on the device (Preferences → Enhancements (Beta) → Enable Enhancements and External Plugin Support). Always tell the user both of these when handing over a plugin. For an **effect**, also tell them it runs on the MPC Sample as Knob FX (firmware v1.4.0 or later; MIDI Config → Dev Enhancements (Beta), then Custom Plug-In Support), installed through the MPC Sample's microSD card in SD Card Access mode (steps in `docs/knob-fx.md`; the `mpc-plugin-deploy` skill walks through them). For an **instrument**, tell them it does not run on the MPC Sample.

## Skills

The skills live in `.agents/skills/`, the shared Agent Skills folder that OpenAI Codex, GitHub Copilot, Cursor, Gemini CLI and OpenCode read. Claude Code reads only `.claude/skills/`, which is a generated copy of it. **To change a skill, edit `.agents/skills/` and then run `python3 tools/sync_skills.py`**; never edit `.claude/skills/` by hand (CI fails when the two differ).

| Skill | When |
|---|---|
| `mpc-plugin-new` | Start a plugin from a description (scaffold → code → UI → build → test) |
| `mpc-plugin-dsp` | Write or change the audio code, parameters, MIDI, state |
| `mpc-plugin-ui` | Pages, knobs, layout, custom skins |
| `mpc-plugin-images` | An instrument's Sounds mode tile and Track Edit icon (`browser_images/`) |
| `mpc-plugin-build` | Compile for native + arm32 + arm64, fix build/validation errors |
| `mpc-plugin-test` | Run the host simulator, interpret the report, render WAVs |
| `mpc-plugin-package` | Zip with install instructions for sharing |
| `mpc-plugin-find` | Find the MPCs on the local network (`tools/mpc_discover.py`) so nobody types an IP address; say which are ready for installs |
| `mpc-plugin-deploy` | Install/list/update/remove/export plugins on an MPC over the network (`tools/mpc_remote.py`, which finds the MPC itself), and set the MPC up for it; install effects on an MPC Sample through its microSD card (SD Card Access mode) |
| `mpc-plugin-local` | Build for the MPC desktop software (macOS/Windows, Intel/ARM) and install it on this computer (`tools/mpc_local.py`) |
| `mpc-plugin-presets` | Built-in programs or MPC preset files (one or the other, never both) (`.xpl`, numbered, in folders; `tools/presets.py`) |
| `mpc-plugin-troubleshoot` | Problems on the MPC or with the tools |

## The workflow, every time

0. **Manufacturer name**: if the user has not given their name or brand in their prompt, ask for it before doing anything else (it becomes the plugin manufacturer). In the same message, show the plugin name you propose and let them change it. Never fall back to a generic default such as "MPC Vibecoder".
0b. **MPE?** When the user describes a synth (a pitched instrument played from notes), ask whether it should support MPE (each note with its own pitch bend, pressure and slide, from the pads or an MPE controller), and if so whether Press and Slide get selectable destinations. Ask it with the step 0 / 2b questions, not on its own. Default: no MPE. See `docs/mpe.md`.
1. `python tools/new_plugin.py "<Name>" --vendor "<Manufacturer>" --kind instrument|effect` (add `--mpe` for an MPE instrument)
2. Write `src/<Class>.cpp` against `framework/mpc_plugin.h` using `framework/dsp/*.h`; write `ui.json`; write `README.md`.
2b. **Where will it run?** Ask: standalone MPCs only, or standalone plus the MPC desktop software on this computer (`--desktop`)? Offer it once; default to standalone only.
3. `python tools/build.py plugins/<Name>` (add `--desktop` if they want desktop builds) until it is clean. For desktop builds follow the signing questions in the `mpc-plugin-local` skill and relay the build's signing summary (it says whether the plugin will work on this computer, and why not if it will not).
4. `.sdk-tools/host_sim plugins/<Name>/build/native/<slug>.<dylib|so|dll> test --wav plugins/<Name>/build/test.wav` until no FAIL and the WARNs are understood.
4b. `python tools/preview_ui.py plugins/<Name>` and look at the PNGs in `build/preview/` (touch pages, desktop layouts) until it reports no problems and the UI looks right.
5. Always ASK whether they want a test install, and install only if they say yes: in the MPC software on this computer (if built with `--desktop`; it must be version **3.10.2 or later**, warn the user) and on a standalone MPC over the network: first look for MPCs with `python3 tools/mpc_discover.py --json` (`mpc-plugin-find`; read-only, no need to ask) and offer the ones found by name ("your MPC XL (mpc-xl.local)"); never ask for an IP address unless none is found. Tell the user where the output folder is and how to install it; offer `python tools/package.py plugins/<Name>`. When they say yes, or ask in the first place ("install it on my MPC"), install it with the `mpc-plugin-deploy` skill without further questions unless there are several MPCs and you cannot tell which they mean. For an effect and an MPC Sample, offer the same skill's SD card install instead (install only on a yes; it also asks before ejecting the card). For the desktop software on their own computer, build with `--desktop` and install with `tools/mpc_local.py` (`mpc-plugin-local` skill), then tell them: if MPC 3 is running, use **Tools > Rescan 'External' Plugins**; if not, the plugin appears the next time they start it.

When the user wants to **share** a plugin, try to sign the desktop builds properly (Developer ID + notarization on macOS, `mpc-plugin-local` section 1b); if no signing certificate is available the share is for standalone MPCs only (`package.py` leaves unsigned desktop libraries out) and you must tell the user that and why.

Never report a plugin as done without steps 3 and 4 passing.

Commands here say `python`; on macOS and some Linux systems only `python3` exists, so use that if `python` is not found.

## Hard rules

- **Realtime**: no allocation, locks, logging or I/O in `process()`. Load files from `Content/` in the constructor or `prepare()` only; never hard-code absolute paths. Block size is a maximum; frames per call vary (32–512). Clamp inputs to filters and divisions.
- **Identity is permanent**: `uid` (plugin.json and `MPC_FOURCC` in code must match), parameter `id` strings, and parameter order must not change once a user has projects. Append new parameters at the end.
- **Ask for the manufacturer name** when the prompt does not contain one, and show the proposed plugin name for confirmation. Do not invent a generic default.
- **Names must agree**: `plugin.json` `name`/`manufacturer` == `PluginInfo` `name`/`vendor` == folder name parts. The UI is found by those strings.
- **Effects get no MIDI; plugins cannot send MIDI to the MPC.** Sequencers and arpeggiators are instruments that make their own sound.
- **MPE goes through `enableMpe()`**, called last in the constructor, with `"supportsMPE": true` in the project's `plugin.json` (the MPC's MPE badge on the Sounds mode tile and in the plugin browser). Never declare the MPE parameters or MPE settings page by hand: their ids, names and layout are a fixed convention the MPC and the generated UI rely on (`docs/mpe.md`).
- **Every effect ships an MPC Sample Knob FX mapping**: `shortName`, `knobs` and `shiftKnobs` in `plugin.json`, at most 3 knobs each, each with a 0-based `parameter` index and a short `label`. On the MPC Sample those 6 parameters are the plugin's entire UI (no skins, no edit screen), and it loads no instruments. The mapping is as permanent as parameter order. See `docs/knob-fx.md`.
- **Parameter 0 is nudged by the host on every load.** Make it harmless (master volume) with no side effects.
- **CPU**: the MPC is a slow ARM device. Aim for a few percent of one core per instance; no per-sample transcendental functions in inner loops.
- **Nothing proprietary**: do not fetch, copy or depend on files from MPC firmware, Steinberg's VST SDK, or code with licences incompatible with the user's intent. Note the licence of any DSP you borrow in the project README.
- **User stays in control of installs.** The user decides what is installed, updated or removed, and where. Never run `mpc_local.py install`/`remove` or `mpc_remote.py add`/`update`/`import`/`remove`/`restart` unless the user has explicitly asked for that action on that target (this computer, or a named MPC), in this conversation. A request such as "install it on my MPC" or "update it when you're done" covers exactly what it names ("my MPC" is the MPC `tools/mpc_discover.py` finds when there is exactly one; with several, the one they name, else ask which); a yes to one install does not cover the next build, another computer or another MPC, unless they said so ("update it every time you rebuild"). Otherwise finish the build, then ASK what they want (install here? install on an MPC? neither?) and wait for the answer. Silence, a clean build or a passing test is not permission.
- **No system modification**: never suggest rooting, firmware patches or editing MPC system files. The official route is the `VST2 Plugins` folder and the preference switch. The one remote route is `tools/mpc_remote.py` (skill `mpc-plugin-deploy`), which uses the MPC's official developer mode and only ever writes inside a drive's `VST2 Plugins` folder. Do not run other commands on the device over SSH, and do not hand-write SSH/scp commands to copy plugins.

## Where to read

| Need | File |
|---|---|
| Mental model | `docs/overview.md` |
| Which MPCs are supported and how they differ (32-bit, 64-bit, MPC Sample) | `docs/supported-devices.md` |
| Folder, plugin.json, version.xml | `docs/plugin-folder-format.md` |
| What the MPC host does | `docs/host-contract.md` |
| MPC Sample: effects as Knob FX, the 3 + 3 knob mapping | `docs/knob-fx.md` |
| Writing DSP | `docs/dsp-cookbook.md`, `framework/mpc_plugin.h`, `framework/dsp/` |
| MPE instruments: settings, per-note expression, the MPC's MPE extension, the MPE settings page | `docs/mpe.md`, `framework/mpc_mpe.h`, `framework/dsp/mpe.h`, `examples/SimpleSynth` |
| Samples, wavetables, any file in the plugin folder | `framework/mpc_resources.h`, `framework/dsp/wav.h`, cookbook §11b, `docs/plugin-folder-format.md` |
| How a UI should look and behave: touch target and text sizes, contrast, desktop 12 pt text, designing from a short description | `docs/ui-design.md` |
| Simple UI | `docs/ui-guide.md`, `schemas/ui.schema.json` |
| Knob / fader / switch graphics | `ui-kit/README.md`, `ui-kit/preview.png`, `tools/make_ui_kit.py` |
| Pictures on a page (illustrations that follow a parameter, animations) and drawing them | `docs/ui-guide.md` "Pictures on a page", `tools/skin_art.py`, the showcase examples' `art.py` |
| Sounds mode tile and Track Edit icon (instruments) | `docs/plugin-images.md`, `tools/make_tile.py` |
| Full UI format | `docs/ui-reference.md` |
| Desktop layouts: plugin window and Program Edit panel in the MPC software (`GUI*.json`) | `docs/desktop-gui.md` |
| Seeing a UI without an MPC (PNG previews of touch pages and desktop layouts) | `tools/preview_ui.py` |
| Writing a desktop layout (panels, tabs, "..." detail panels, reusable sections) | `tools/gui_builder.py`, `examples/SimpleSynth/gui_layout.py` |
| Toolchains, flags, desktop builds | `docs/building.md` |
| Testing and installing | `docs/install-and-test.md` |
| Finding MPCs on the network (mDNS) | `tools/mpc_discover.py`, skill `mpc-plugin-find` |
| Presets (programs, `.xpl` files, numbering, folders, how a preset names its plugin) | `docs/presets.md` |
| Problems | `docs/troubleshooting.md` |
| Legal, JUCE question, community | `docs/faq-and-legal.md` |
| Worked examples | `examples/SimpleSynth` (also MPE), `examples/StereoDelay`, `examples/DrumSynth` |
| Showcase examples (sound quality, pictures, desktop windows) | `examples/Modal` (modal synthesis), `examples/Orbit` (generative Euclidean rhythms), `examples/Bloom` (granular), `examples/Cathedral` (FDN shimmer reverb), `examples/Sympathy` (chord resonator) |

## Style for generated plugins

- One `.cpp` per plugin unless it grows past ~800 lines; then split DSP into headers under `src/`.
- Comment the signal flow at the top of the file and each parameter's purpose. The user will read it.
- Short, unit-bearing parameter names and sensible defaults; a master volume parameter first; 3–8 built-in programs (`addProgram`), unless the plugin ships MPC preset files (`.xpl`); then no `addProgram` at all, as the two must never be combined.
- A `ui.json` that uses the UI kit: `knob`, `fader` and `switch` widgets (heuristics in the `mpc-plugin-ui` skill), not pages of generic sliders: never use the plain `slider` widget or a bare parameter name in a themed UI (long choice lists use `knob` with `"overlay": "menu"`), and treat the build's "generic slider" WARNING as a bug to fix. Arrange controls in blocks of four, one related set each, all in the plugin's single `"qlinkGroups"` orientation (columns by default, or rows; never mixed), so the Q-Link rectangle encloses each set cleanly.
- Follow `docs/ui-design.md`: touch controls at least 48 px (64 preferred) with 8 px gaps, touch text at least 22 px, desktop text at 12 pt (a font height of 32 at 2×), text at 4.5:1 contrast. Treat the build's design warnings (small text, small touch controls, low contrast) as bugs to fix.
- For an instrument, a Sounds mode tile and Track Edit icon in `browser_images/` (skill `mpc-plugin-images`): colourful, in the plugin's own colours, based on its main page, with the name big, bold and centred; the icon a circle in the tile's colours with a white arrow pointing right, like the MPC's own.
- Keep the project README honest: what works, what is not implemented, CPU expectations.
