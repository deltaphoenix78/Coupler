# Lanes

An MPC instrument that hosts up to four other MPC plugins on **one track**, with an internal MIDI bus between them.

The point: a MIDI sequencer plugin and a synth plugin can live on the same track. The MPC discards MIDI that plugins
send, so today a sequencer plugin can't play another plugin without workarounds. Inside Lanes, Lanes is the
sequencer's host, so it catches the sequencer's notes and passes them to the synth. The track's audio is the result,
so you can record it into clips like any other instrument.

## Using it

1. Copy `deltaphoenix78 - VST - Lanes` into a `VST2 Plugins` folder on any drive. Lanes lists the instruments (synths and sequencers) from the `VST2 Plugins` folder of every drive attached when it loads, A to Z.
2. MPC OS 3.10.1 or later, with Preferences → Enhancements (Beta) → **Enable Enhancements** and **External Plugin
   Support** on.
3. Load **Lanes** on a plugin track (External Plugins).
4. **RACK** page: pick a plugin for each slot (A–D) by touching its **Plugin** knob and turning the Q-Link or the
   data wheel (the name shows under the knob), then set its level, pan and mute.
5. **ROUTE** page: set where each slot's MIDI comes from:
   - `Track`: the track's own notes (pads, keyboard, sequence)
   - `Slot A`…`Slot D`: the MIDI that plugin sends out (a sequencer)
   - `Off`
   plus a channel filter, a transpose, and **Ctl Bank** (which 16 of the plugin's controls show on its page).
6. **SLOT A**…**SLOT D** pages: the hosted plugin's own controls, with its names and values.

Typical chain: slot A = sequencer (MIDI From `Track` or `Off`, Level `-inf` if it makes sound you don't want),
slot B = synth (MIDI From `Slot A`).

The project saves which plugin is in each slot and that plugin's full state.

### Updating Lanes

Replace the whole `deltaphoenix78 - VST - Lanes` folder, keep only one copy of it across your drives, then restart the
MPC (it keeps the old version in memory until then). Turn a slot's Plugin knob all the way down: it reads
`None (N) v1.0.3`, where N is how many synths and sequencers Lanes found and the version is the one running.

## What works / what doesn't (v1)

- Hosts **instrument** plugins built with the MPC Plugin SDK (or any Linux VST2 for the MPC's CPU). Built-in AIR
  instruments can't be loaded.
- The sequencer has to send MIDI one of two ways, and Lanes catches both:
  - **VST MIDI out** (`sendMidi()` in the SDK), which the MPC itself throws away;
  - **its own ALSA MIDI port**, which is what Euclid, STROBE, Sixteen04, πClideaN and other community sequencers do.
    Lanes finds the port the hosted sequencer opens and listens to it (`src/alsa_bridge.h`). Notes arrive within a
    millisecond or two, not sample-exact. If a track in your project also listens to that sequencer's port, it will
    hear the notes too: set that track's MIDI input to something else.
  Sequencers that only make their own sound can't drive another plugin.
- Slots run A→D. MIDI from an earlier slot arrives in the same audio block; from a later slot, one block later.
- Hosted plugins' own custom touch screens are not shown. Their controls appear as knobs on the slot page.
- Effects and utilities (such as the Plugin Manager) are not listed. A drive attached after Lanes loads is seen the next time Lanes is loaded. Up to 500 plugins are listed; with many plugins, each one takes a smaller turn of the knob.
- No effect plugins in slots yet (use the MPC track's insert effects).
- Standalone MPCs only; the MPC desktop software build doesn't host plugins yet.
- A crashing hosted plugin crashes the MPC, as it would on its own. Save often.
- Output: one stereo pair (slots are mixed).

CPU: Lanes itself is negligible; the total is the sum of the hosted plugins.

## Framework change

Lanes needs parameter names that change at run time (the slot controls take the hosted plugin's names), so this
repository adds two optional hooks to `framework/mpc_plugin.h`: `formatName()` and `formatLabel()`. They default to
the old behaviour, so other plugins are unaffected.

## Tests

`tests/run_tests.sh` (Linux) builds Lanes, `tests/PulseSeq` (a tiny MIDI-out test sequencer) and the SDK's
Simple Synth (plus `tests/PortSeq`, an ALSA-port sequencer, with a stand-in ALSA library) into a fake `VST2 Plugins`
folder and checks: the plugin menu, sequencer → synth makes sound with no track
MIDI, slot controls follow the synth's names and values, save/restore, silence when unrouted, 40 plugin swaps
while audio runs, and the ALSA-port sequencer driving the synth. The real ALSA path can only be confirmed on an MPC. It also passes `host_sim test` and ThreadSanitizer.

## Licence

MIT.
