# Coupler

Akai MPC plugins by deltaphoenix78 that host other MPC plugins on **one track**, so a sequencer plugin can play a synth
plugin and the result records into clips like any instrument.

- **Coupler** (current): [plugins/Coupler](plugins/Coupler). Two slots, Sequencer and Sound Source; the sequencer
  always plays the sound source; favorite plugins show their own touch panels.
- **Lanes** (1.0.x, kept for projects made with it): [plugins/Lanes](plugins/Lanes). Four slots with MIDI routing.
- Install: unzip a release and copy the `deltaphoenix78 - VST - <Name>` folder into `VST2 Plugins` on any MPC drive.
  MPC OS 3.10.1+, Preferences → Enhancements (Beta) → Enable Enhancements + External Plugin Support.
- Build: `python3 tools/build.py plugins/Coupler` (fetches the zig cross compiler on first run).
- Test (Linux): `sh plugins/Coupler/tests/run_tests.sh` (and `plugins/Lanes/tests/run_tests.sh`).

This repository is a copy of Akai's MIT-licensed [MPC Plugin SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk)
(commit 0e1866d, SDK 1.2; its README is [SDK-README.md](SDK-README.md)) with these plugins added and two optional hooks
(`formatName`, `formatLabel`) added to `framework/mpc_plugin.h`.
