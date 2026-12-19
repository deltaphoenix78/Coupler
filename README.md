# Lanes

An Akai MPC plugin by deltaphoenix78 that hosts up to four other MPC plugins on **one track**, with an internal MIDI
bus, so a sequencer plugin can play a synth plugin and the result records into clips like any instrument.

- The plugin: [plugins/Lanes](plugins/Lanes) (README there: how to use it, what works, limits).
- Install: unzip a release, copy `deltaphoenix78 - VST - Lanes` into `VST2 Plugins` on the MPC drive, next to the
  plugins you want to host. MPC OS 3.10.1+, Preferences → Enhancements (Beta) → Enable Enhancements + External Plugin Support.
- Build: `python3 tools/build.py plugins/Lanes` (fetches the zig cross compiler on first run).
- Test (Linux): `sh plugins/Lanes/tests/run_tests.sh`

This repository is a copy of Akai's MIT-licensed [MPC Plugin SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk)
(commit 0e1866d, SDK 1.2; its README is [SDK-README.md](SDK-README.md)) with Lanes added and two optional hooks
(`formatName`, `formatLabel`) added to `framework/mpc_plugin.h`.
