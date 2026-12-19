---
name: mpc-plugin-troubleshoot
description: Diagnose an MPC plugin that does not appear, fails to load, shows no UI tabs, crashes the MPC, sounds wrong, glitches, or loses settings. Use when the user reports a problem on the MPC hardware or with the build/test tools.
---

# Troubleshooting checklist

Work top-down; stop when the cause is found. Full list in `docs/troubleshooting.md`.

1. **Not listed on the MPC** → MPC OS 3.10.1 or later (Preferences → Info)? Older firmware ignores the folder. Preferences → Enhancements (Beta): both *Enable Enhancements* and *External Plugin Support* on? Folder inside `VST2 Plugins` at the drive root? `plugin.json` valid, `numOutputs > 0`, correct `file32`/`file64` for that MPC's architecture? Run `python tools/validate.py plugins/<Name>`.
2. **"VST2 failed to load"** → wrong architecture, glibc too new, extra library dependency, crash in `VSTPluginMain`. Validator + `host_sim ... test --verbose`. Try the internal drive instead of USB.
3. **Loads, no tabs on the edit screen** → `TUI.json` failed to parse (version numbers, missing keys, trailing commas). Validate; regenerate from `ui.json` if hand edits broke it.
4. **Knobs move the wrong thing** → `Q-Links.json` uses 0-based parameter indices and 1-based `Tab`; compare with `build/params.json`.
5. **Default UI shown instead of the skin** → folder name, `plugin.json` name/manufacturer and `PluginInfo` name/vendor disagree.
6. **No sound / wrong sound** → host simulator with `--wav`; check MIDI handling, envelopes, gain, filter stability.
7. **Glitches / dropouts** → CPU or a lock/allocation in `process`. Simplify; raise the MPC's block size in audio preferences to confirm.
8. **Crash / freeze** → remove the folder to recover; reproduce in the simulator with `--block 32 --seconds 30`; look for out-of-range indices and uninitialised state.
9. **Settings lost after update** → `uid` or parameter `id` strings changed. Restore the originals.
10. **Click on load** → parameter 0 is nudged by the host; make it harmless and smoothed.
11. **MPC Sample: not in the Knob FX list** → firmware v1.4.0 or later? Dev Enhancements (Beta) and Custom Plug-In Support on in MIDI Config? Is it an effect (instruments are not supported)? `file64` present? Folder directly inside `VST2 Plugins` at the top level of the microSD card? Card ejected on the computer before leaving SD Card Access mode? Look at the bottom of the FX Select list.
12. **MPC Sample: knobs show `Param 1`, `-` or the wrong parameter** → `knobs` / `shiftKnobs` in `plugin.json` missing, unlabelled or off by one: `parameter` is 0-based, `Param <n>` counts from 1. `validate.py` prints the mapping; see `docs/knob-fx.md`.
13. **Plain grey tile in Sounds mode / generic Track Edit icon** → instrument? `Plugin Skins/browser_images/soundsmode.png` and `trackedit.png`, exact lower-case names, 270 × 110 and 64 × 64? Restart the MPC after replacing an image. `docs/plugin-images.md`, skill `mpc-plugin-images`.

When reporting back, say what was checked, what was found, and what changed.
