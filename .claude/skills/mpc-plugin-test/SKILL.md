---
name: mpc-plugin-test
description: Test an MPC plugin on the computer with the SDK's host simulator before putting it on hardware: load sequence, audio rendering to WAV, MIDI, state round trip, parameter sweeps, stability and CPU. Use after every build, when the user reports no sound, noise, crashes, glitches or lost settings, or asks to verify a plugin.
---

# Test with the host simulator

The simulator imitates the MPC's host (same load sequence, 44.1 kHz, small blocks, concurrent-looking parameter writes, the parameter-0 nudge). It cannot replace a test on the real MPC, but it catches most crashes and DSP bugs.

```
.sdk-tools/host_sim plugins/<Name>/build/native/<slug>.dylib dump      # what the MPC will see: name, uid, params, kinds
.sdk-tools/host_sim plugins/<Name>/build/native/<slug>.dylib test --seconds 3 --wav plugins/<Name>/build/test.wav
   # instruments: --notes 48,52,55 ; --playing simulates transport ; effects get a sine + noise burst
   # --block 32 / --block 512 for extreme block sizes ; --verbose logs every opcode
```
To listen to particular settings, `render` writes a WAV (not a test; it prints peak/RMS per second and CPU):
```
.sdk-tools/host_sim <lib> render --program 3 --out build/p3.wav                     # a built-in program
.sdk-tools/host_sim <lib> render --set Decay=4 --set Model=Bell --notes 0:60:110:2 --out build/bell.wav
.sdk-tools/host_sim <lib> render --input drums --at 4:Freeze=On --seconds 8 --out build/fx.wav   # effects
   # --set/--at take screen names; choices by label, switches On/Off ; --notes t:note:vel:dur,... in seconds
   # --input drums|pluck|pad|tone|noise|silence|file.wav ; --bpm ; --stopped ; --sr 96000 ; --block 32 ; --24bit
```
Render every built-in program and compare levels (peaks around -6 to -12 dBFS, similar loudness between
programs), and render at `--sr 96000` and `--block 32` to catch rate- and block-size-dependent bugs.

(On Linux the native library is `.so`, on Windows `.dll` and the simulator is `host_sim.exe`.)

Read the report:
- `FAIL` lines must be fixed: NaN/Inf output, crash (exit 2, with the phase named), state not round-tripping, parameter get/set mismatch.
- `WARN`: silence from an instrument (no voice triggered?), clipping (reduce gain), denormals, high CPU, effect not passing silence.
- Timing: the simulator reports CPU on your machine; the MPC is 10–40× slower. Keep the simulator's average under a few percent.

For effects, `python tools/validate.py plugins/<Name>` prints the MPC Sample Knob FX mapping, one line per knob (`knob 1 -> [2] "Time", label "Time", value "350 ms"`). Check every knob names the intended parameter and that the value text is short.

For an MPE instrument the report has a section "Check: MPE settings extension and MPE MIDI": every line must PASS. A FAIL about the standard parameters means MPE was not added with `enableMpe()`; a WARN that notes keep sounding usually means note-offs are not matched by channel (`alloc.noteOff(note, channel)`); see `docs/mpe.md`.

Then listen to the WAV (ask the user to, or describe what to expect). For "no sound" problems: check `isNoteOn` handling, envelope attack/gate, output gain, and that `ctx.outputs` is written. For "clicks": smooth parameters, add short attack/release, avoid resetting phase on every block.

When the tests pass, ASK whether they want it installed for a real test (never install without a yes): in the MPC software on this computer (built with `--desktop`; needs desktop software 3.10.2 or later) and on a standalone MPC over the network (find it with `python3 tools/mpc_discover.py --json`, skill `mpc-plugin-find`, and offer it by name; ask for an IP address only if none is found). For an effect, also ask whether they want it installed on an MPC Sample through its microSD card. See `mpc-plugin-local` section 1a and `mpc-plugin-deploy`.

Finally remind the user to test on the MPC itself (`docs/install-and-test.md`): copy the folder into `VST2 Plugins`, enable Preferences → Enhancements (Beta) → External Plugin Support, load it, save and reload a project. On an MPC Sample (effects only): install it through the microSD card in SD Card Access mode (`mpc-plugin-deploy`), pick it at the bottom of the FX Select list, turn each knob with and without SHIFT, and check labels and values.
