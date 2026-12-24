# Coupler

An MPC instrument by deltaphoenix78 that puts a **Sequencer** plugin and a **Sound Source** plugin on one track. The
sequencer always plays the sound source, and both play out of this track, so what they make records into clips like
any instrument. It replaces Lanes (four slots with MIDI routing), which stays available for projects made with it.

Needs MPC OS 3.10.1 or later with Preferences → Enhancements (Beta) → Enable Enhancements and External Plugin Support
on. Instrument only: it does not run on the MPC Sample.

## Using it

1. Copy `deltaphoenix78 - VST - Coupler` into a `VST2 Plugins` folder on any drive, and restart the MPC.
2. Add **Coupler** to a track. On **RACK** (F1) turn **Sequencer** and **Sound Source** to pick plugins. The lists
   hold every instrument in the `VST2 Plugins` folder of every drive, A to Z. All the way down reads `None (N) v2.7.7`:
   N plugins found, and the version that is running.
3. Press play. The sequencer's notes go to the sound source, whether the sequencer sends them as VST MIDI or on its own
   ALSA MIDI port (STROBE, Euclid, Acid, Sixteen04...).
4. **Pads**: the track's notes (pads, keys, a recorded clip) go to the sequencer, which many use to transpose or
   trigger. With no sequencer loaded, or **Pads to Sound** on, they go to the sound source instead.
5. The picker loads a plugin once you stop turning it (two seconds), so scrolling the list stays smooth.
6. **Seq Preset / Sound Preset** (RACK) step through the loaded plugin's own presets by name: its VST programs if it
   has them, otherwise the `.xpl` files in its `Presets/` folder (the MPC's preset bar at the top only lists
   Coupler's presets, which save the whole pairing). Presets a player saved on the MPC for that plugin are not listed.
7. **Seq Level / Sound Level** and **Mute** set each plugin's own volume (only a few sequencers make sound). **Seq Mute**
   also pauses the sequencer: its notes stop reaching the sound source (and Coupler Seq Out) until you turn it off.

## MIDI effects (RACK, sub-pages FX 1 and FX 2)

Press **F1** again for **FX 1**, and again for **FX 2**. These change the sequencer's notes on the way to the sound
source, so they work with any sequencer. What they make is also what Coupler Seq Out sends, so a recorded clip holds
what you heard. Every default leaves the notes alone, so older projects play as before.

- **FX On**: all of the effects on or bypassed. **FX Input**: **Sequencer**, or **Seq + Pads** (the pads' notes for the
  sound source go through the effects too, with Pads to Sound; then Coupler Seq Out sends nothing in Live mode, so the
  notes can't come back around).
- **Chance**: the share of notes that play (100 % = all). Steady hats stop sounding robotic.
- **Chord** (Octave, Fifth, Major, Minor, Sus2, Sus4, Maj7, Min7, Dom7, Dim, Aug, **In Scale**, **In Scale 7**: stacked
  in the Scale), **Voicing** (Close, Inv 1, Inv 2, Open, Bass Oct), **Strum** (ms between the chord's notes).
- **Oct Chance / Oct Range**: now and then a note jumps +1, -1, +/-1 or +/-2 octaves (acid lines).
- **Scale / Scale Root**: every note moves to the nearest note of the scale (Major, Minor, modes, pentatonics, Blues).
- **Ratchet** (chance), **Rat Count** (2-8 hits), **Rat Rate** (1/64-1/16), **Rat Fade** (the last hit's velocity drop):
  a note turns into a burst (trap hats, snare fills).
- **Hum Time** (0-30 ms late, never early) and **Hum Vel** (+/- %): small random timing and velocity changes.
- **Delay** (Off, 1/32-1/2, tempo synced), **Dly Repeats** (1-8), **Dly Decay** (velocity drop per repeat), **Dly Pitch**
  (0, +12, -12, +7, +5, -5 per repeat): MIDI echoes.
- **Arp** (Up, Down, Up/Down, Random, As Played), **Arp Rate**, **Arp Octaves** (1-4), **Arp Gate**: the notes held
  (a sequencer step, or the chord Chord made from it) are played one by one, on the beat. A step only gives the arp
  notes while it is held, so a short step gate plays only one or two notes: use a longer gate, or Chord.

Order: Chance, Chord, Octave, Scale, Arp, Ratchet, Humanize, Delay. A key that overlaps itself (echoes) is ended and
started again, so nothing hangs. After an update, the FX pages sit on RACK after the MPC restarts once (before that they
show on their own function key).

## Recording the sequencer as a clip (Clip Mode, Coupler Seq Out)

The MPC records a track's MIDI input, not what a plugin plays inside itself. So Coupler sends the sequencer's notes
out of its own MIDI port, **Coupler Seq Out**, which the MPC lists as a MIDI input.

By default the sequencer plays only Coupler's sound source: nothing leaves Coupler unless **Clip Mode** is
**Record** or **Send Seq to MPC** (SETUP page, F4) is on. The SETUP page's **Seq Out** says whether the MPC is
listening ("MPC listening") or not yet ("Off: Prefs > MIDI"). A plugin cannot change the MPC's own MIDI preferences,
so step 1 is done on the MPC.

1. Once: **Menu → Preferences → MIDI**, find **Coupler Seq Out** and turn on **Enable Track**.
2. On the Coupler track, set the **MIDI input** to **Coupler Seq Out**.
3. On RACK set **Clip Mode** to **Record** (the track's MIDI is ignored, so the notes coming back in don't play
   twice) and record a clip as usual. The clip gets the sequencer's notes.
4. Set **Clip Mode** to **Play**: the sequencer rests and the clip plays the sound source.
5. **Live** (the default) is the normal mode: pads go to the sequencer.

The notes leave once per audio block, so they can be a few milliseconds off the grid; quantise the clip if needed.
Several Couplers each open a port called "Coupler Seq Out".

**Notes leaking to other tracks?** Sequencers such as Sunflower, πClidean, STROBE and Euclid send on their own MIDI
ports, which Coupler reads directly. If one of those ports also has **Enable Track** on in Preferences → MIDI, the MPC
plays its notes on the selected track (or any track whose input is "All") as well. Turn Enable Track off for those
ports and leave it on only for Coupler Seq Out.

## SETUP page (F4)

- **Seq Lock / Sound Lock** (on RACK): while on, that slot's picker can't change the plugin (it springs back), so nobody swaps a
  plugin by accident while it plays. Projects and Coupler presets still load their plugins.
- **Seq List**: **Sequencers** (default) lists only plugins that can send MIDI; **All Plugins** lists every
  instrument. Coupler can't read "sequencer" from a plugin's files, so it looks inside each plugin's library for an
  ALSA MIDI port (`snd_seq_open` or `/dev/snd/seq`), which every MIDI-sending sequencer in the Open MPC catalog opens
  and plain synths don't. A few synths with their own MIDI out (Acid, Daemon) are listed too; a plugin that makes
  only sound (Sunflower) isn't. Each plugin is checked once, when Coupler is added, and remembered in
  `Coupler plugin check.txt` beside the favorites (a new or updated plugin is checked the next time Coupler loads).
  2.5.0-2.5.3 checked in the background and changed the list while a sequencer played, which silenced it on the MPC.
- **Sound List**: **All Plugins** (default), or **Hide Sequencers**: the Sound Source picker leaves out the plugins
  that can send MIDI (by the same check, so synths with their own MIDI out, such as Acid and Daemon, are hidden too).
- **Seq Favorites Only / Sound Favorites Only**: that slot's picker steps through None and its favorites only
  (a plugin already loaded stays in the list, so projects still open as saved).
- **Send Seq to MPC**: also send the sequencer's notes out of Coupler Seq Out in Live mode.
- **Seq Out**: the port's status. **Clip Mode**: as on RACK.

**coupler-log.txt** in Coupler's folder records what it found and did (plugins, loads, ALSA ports linked, how many
notes went where). If something goes wrong, send that file.

## Panels and favorites

**F2** (SEQ 1–8) and **F3** (SOUND 1–8) show the loaded plugin; press the key again for the next page, so a
plugin's whole interface (up to 8 pages) sits on one key:

- its **own touch panel** if it is one of that slot's favorites, or
- **16 knobs per page** that follow its parameters (names and values come from the plugin) otherwise.

**Q-Links** follow the page: on a favorite's own panel they turn the controls that plugin's own Q-Link map puts on
that page, and the MPC draws its outline around them; on the knob pages they turn the 16 knobs. (2.5.0-2.5.2 tried
Q-Links that follow the last control moved, without the outline; that worked worse on the MPC and was taken back in
2.5.3.)

A favorite with **more than 8 pages** continues on **F5** (Sequencer, pages 9–16) and **F6** (Sound Source), as far as
the MPC's limit of 32 pages per screen allows. Their Q-Links follow the first favorite that has that page.

Big panels work: Coupler connects the parameters a favorite's panel actually uses, up to 2560 for the Sequencer
(πClideaN uses 1126 of its 4096) and 1024 for the Sound Source. Every sequencer in the Open MPC catalog fits (checked
offline, 2026-12-20, with `tests/panel_sweep`).

Turn **Favorite** on with a plugin loaded to make it a favorite. The MPC reads a plugin's screen once per run, so the
panel appears **after the next MPC restart**; **Seq Panel / Sound Panel** on RACK say where things stand ("Own panel",
"Own panel after restart", "Knobs"...). Turn Favorite off to remove it.

Limits: 12 favorites per slot, and all favorites' pictures together at most about 1200 MB once decoded (400 MB until 2.5.2, 800 MB until 2.7.1; the refusal shows the total, e.g. "Too much art (1310/1200 MB)") (the MPC keeps
every picture of a screen in memory, hidden or not; putting all 48 installed panels in one screen froze an MPC). A
favorite that would go over says "Too much art" with the total. The favorites list is `Coupler favorites.txt` in the `VST2 Plugins` folder, beside Coupler's own folder, so it survives
replacing the folder with an update.

Coupler rewrites its own `Plugin Skins/TUI.json` and `Q-Links.json` from the favorites (the ones the build made are
kept as `TUI.base.json` and `Q-Links.base.json`). If its screen ever comes up empty, delete `Coupler favorites.txt` and
restart.

## What works / what doesn't (2.5)

- Works: any MPC SDK or open-mpc instrument as sequencer or sound source; VST MIDI out and ALSA-port sequencers;
  project save/restore of both plugins and their state; a plugin's own preset pages and buttons on its panel (the
  plugin's value changes are passed on to the MPC so they update).
- Known limits (2.5): tapping a control inside Coupler doesn't always move the MPC's Q-Link outline to it (use the
  Q-Link bank button); one set of outline boxes per page (from 2.6.2 the favorite last loaded in the slot gets its own, after the next
  MPC restart; others on that page use them); pages 9–16 (F5/F6) follow the first favorite's Q-Link map; a new favorite's panel appears after an MPC restart;
- A panel's choice lists show the plugin's live value text; a panel that relied on its own fixed replacement lists
  for discrete steps turns smoothly instead of in steps on the data wheel (the plugin still snaps to its choices).
- The MPC's own preset browser lists Coupler presets, not the hosted plugins'.
- After a Coupler preset loads, Coupler's program name shows the pairing ("Sixteen04 + BBrigadier"), not the name you
  saved the preset under: the MPC doesn't pass that name to the plugin.
- A second Coupler on another track takes a while to open (the MPC decodes the favorites' artwork again); its port is
  named "Coupler Seq Out (2)".
  Two Couplers work, but the screen can pause for a moment now and then: it is a lot for the MPC.
- Heavy effect settings (big chords with ratchets and delay repeats) raise the CPU meter, because the sound source
  plays many more notes; the effects themselves cost almost nothing (tested: 20 % normal, 35–40 % heavy, Live 3).
- Plugins on a drive attached after Coupler loaded appear the next time it is loaded.
- Standalone MPCs (Linux) only.
- CPU: Coupler itself costs almost nothing; the two hosted plugins cost what they cost on their own tracks.

## Tests

`sh plugins/Coupler/tests/run_tests.sh` (from the repository root, Linux) builds Coupler, a VST MIDI-out test
sequencer (Pulse Seq), the SDK's Simple Synth and, with `libasound2-dev`, an ALSA-port sequencer (Port Seq, run
against a stand-in ALSA library), and checks the chain, the proxies, favorites and the skin they build, save/restore,
the pads routing and plugin swaps under audio. `COUPLER_EXTRA_SEQ` / `COUPLER_EXTRA_SYNTH` run the chain with real
community plugins built for the computer.

## Licence

MIT. Built on Akai's MIT-licensed MPC Plugin SDK.
