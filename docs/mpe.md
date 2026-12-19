# MPE: per-note expression for instruments

MPE (MIDI Polyphonic Expression) gives every note its own pitch bend, pressure and slide. On the MPC that
expression comes from the pads (press, and X/Y on MPCs whose pads sense position) and from MPE controllers
plugged into the MPC. An SDK instrument can take part with one line of code, and gets the same MPE settings, with
the same names and layout, as the MPC's own MPE synths.

Effects get no MIDI on the MPC, so MPE is for instruments only. The MPC Sample loads no instruments.

## What the MPC sends

When a track's MPE output is on, the MPC gives each sounding note a MIDI channel of its own, inside the zone set
up for the track:

| Zone | Master channel | Note channels |
|---|---|---|
| Lower Zone | 1 (0-based 0) | 2 .. 1 + *Channels* |
| Upper Zone | 16 (0-based 15) | 16 − *Channels* .. 15 |

On a note's channel it sends, just **before** the note-on and then while the note sounds:

- **pitch bend**: the note's own bend, scaled by the plugin's *Bend Range +/-*;
- **channel pressure**: *Press*;
- **CC 74**: *Slide*.

Zone-wide pitch bend, pressure and controllers (mod wheel, sustain pedal) arrive on the master channel. The MPC
does **not** send the MPE Configuration Message or pitch bend range RPNs: the zone, number of channels and bend
range come from the plugin's MPE parameters, which the MPC sets itself (next section). A plugin must not wait for
RPN 6 before playing.

## The standard MPE settings

`enableMpe()` adds the standard MPE parameters. Their ids and names are fixed: the MPC's MPE extension and the
generated MPE settings page finds them by these, and saved projects by the ids.

**MIDI Settings** (`mpc::MpeSettings`, read with `mpe()`):

| Name | Id | Values | Default |
|---|---|---|---|
| MPE Parameter Lock | `mpe_lock` | Off / On | Off |
| MPE On | `mpe_on` | Off / On | Off |
| MPE Zone | `mpe_zone` | Lower Zone / Upper Zone | Lower Zone |
| MPE Channels | `mpe_channels` | 1 .. 15 | 15 |
| MPE Bend Range | `mpe_bend_range` | 0 .. 96 semitones | 48 |

**MPE Performance** (`mpc::MpePerformance`, read with `mpePerformance()`):

| Name | Id | Values | When |
|---|---|---|---|
| MPE Perf Param Lock | `mpe_perf_lock` | Off / On | always |
| MPE Press On | `mpe_press_on` | Off / On | always |
| MPE Press Dest | `mpe_press_dest` | the plugin's list | the plugin lets the user choose destinations |
| MPE Press Depth | `mpe_press_depth` | −100 .. 100 % | the plugin lets the user choose destinations |
| MPE Slide On | `mpe_slide_on` | Off / On | always |
| MPE Slide Dest | `mpe_slide_dest` | the plugin's list | the plugin lets the user choose destinations |
| MPE Slide Depth | `mpe_slide_depth` | −100 .. 100 % | the plugin lets the user choose destinations |
| MPE Arp Bend to Oct | `mpe_arp_bend_oct` | Off / 1 Oct Max / 2 Oct Max | the plugin has an arpeggiator |
| MPE Arp Press On, Dest, Depth | `mpe_arp_press_on`, `_dest`, `_depth` | Off / On, the plugin's list, 0 .. 100 % | the plugin has an arpeggiator |
| MPE Arp Slide On, Dest, Depth | `mpe_arp_slide_on`, `_dest`, `_depth` | Off / On, the plugin's list, 0 .. 100 % | the plugin has an arpeggiator |

If the synth does not let the user choose where Press and Slide go, the MPE Performance section is only its Param
Lock and the Press and Slide switches; the code decides what they modulate.

**Param Lock.** While a section's Param Lock is on, loading a preset (a state chunk or a built-in program) leaves
that section's settings, the lock included, as they are. This is how the MPC's MPE setup survives a user browsing
presets. A new instance starts with both locks off, so restoring a project brings everything back.

## Code

```cpp
#include "mpc_plugin.h"
#include "dsp/mpe.h"

MySynth() : mpc::Plugin(makeInfo())
{
    addParam(mpc::floatParam("vol", "Volume", -40.0f, 6.0f, -8.0f, "dB", 1));   // parameter 0: harmless
    // ... all of your parameters ...

    mpc::MpeOptions o;                                   // all optional
    o.destinations = {"Pitch", "Cutoff", "Reso", "Amp", "Pan", "Vibrato"};   // leave empty for fixed destinations
    o.pressDest = 1; o.slideDest = 2;
    enableMpe(o);                                        // LAST: the MPE parameters are appended
}

void process(mpc::ProcessContext& ctx) override
{
    const mpc::MpeSettings m = mpe();                    // once per block
    const mpc::MpePerformance perf = mpePerformance();
    mpeIn_.setSettings(m);
    for (int i = 0; i < ctx.numMidiEvents; ++i)
    {
        const mpc::MidiEvent& e = ctx.midi[i];
        if (mpeIn_.handle(e)) continue;                  // per-note bend / pressure / slide, stored per channel
        if (e.isNoteOn())  { int v = alloc_.noteOn(e.note(), e.velocity(), nullptr, e.channel()); /* start v */ }
        if (e.isNoteOff()) { int v = alloc_.noteOff(e.note(), m.enabled ? e.channel() : -1); /* release v */ }
    }
    // per voice v, ch = alloc_.slot(v).channel:
    //   semitones += mpeIn_.bendSemitones(ch) + mpeIn_.masterBend() * normalBendRange;
    //   if (perf.pressOn) apply mpeIn_.pressure(ch) (0..1) to perf.pressDest by perf.pressDepth (-1..1)
    //   if (perf.slideOn) apply mpeIn_.slide(ch)    (0..1) to perf.slideDest by perf.slideDepth
}
```

- `MpeInput` (`framework/dsp/mpe.h`) does nothing while MPE is off, so the same code plays ordinary MIDI.
- Smooth Press and Slide per voice (`dsp/smoother.h`): they arrive as steps.
- Slide is CC 74: most synths use it around its centre (`slide * 2 - 1`). `MpeInput` starts every channel at
  the neutral 64, so a controller that sends no CC 74 leaves the sound alone.
- Start a voice from its channel's values (the MPC sends them just before the note-on); do not reset them at the
  note-on.
- `examples/SimpleSynth` is a complete MPE synth with fixed destinations: per-note bend, Press opens the filter
  and lifts the level, Slide moves the cutoff.
- For an existing plugin that users already have projects with, `enableMpe()` must still come after every
  existing parameter: parameter order is permanent.
- `tools/new_plugin.py "<Name>" --vendor "<You>" --mpe` starts a new instrument with `enableMpe()` in place.

## The MPC's MPE settings extension

The MPC sets the MIDI Settings through a small private VST2 extension, defined in `framework/mpc_mpe.h`. The
framework implements the plugin side; you do not call it.

| | |
|---|---|
| Discovery | `effCanDo("mpcMPESettings")` returns 1 (and `effCanDo("MPE")` returns 1). |
| Get | `effVendorSpecific`, index `'MPEs'` (`0x4D504573`), value 1, ptr = `MpcMpeSettingsData*` (64 bytes; the host sets `structSize`). Returns 1. |
| Set | the same with value 2. The plugin writes its MPE parameters and reports each change with `audioMasterAutomate`. Turning MPE on also turns *MPE Parameter Lock* on (and off turns it off), as the MPC's own MPE synths do. Returns 1. |

`MpcMpeSettingsData` holds `enabled`, `channelMode` (0 Lower Zone, 1 Upper Zone, 2 Multi Channel), 0-based
`firstNoteChannel` and `lastNoteChannel`, and `bendRange` in semitones. The Lower Zone uses `lastNoteChannel`
(channels = last), the Upper Zone `firstNoteChannel` (channels = 15 − first). Multi Channel has no master channel
and no place in the standard settings; the plugin treats it as the Lower Zone.

The MPC sends these settings when a plugin is put on a track without saved settings (from the track's MPE
settings and the MPE preferences), and when a program is duplicated. Changing the track's MPE settings later does
not send them again, and loading a project restores the plugin's own saved settings. On MPC software without the
extension nothing calls it, and users set the plugin's MPE settings on its MPE settings page.

## The MPE badge: `"supportsMPE"` in plugin.json

The MPC marks the instruments that play MPE, so users can find them:

- **Sounds mode**: a white **MPE** pill in the top-right corner of the plugin's tile, 42 × 22 pixels, 10 pixels
  in from the top and right edges (x 218–260, y 10–32 of the 270 × 110 tile). It is drawn over the tile, on a
  plain tile and on the plugin's own `soundsmode.png` alike (`plugin-images.md`).
- **Plugin browser lists** (choosing a plugin for a track, on the MPC and in the desktop software): **MPE** beside
  the plugin's name.

The MPC takes this from one key in the plugin's `plugin.json`, the one in the installed plugin folder:

```json
"supportsMPE": true
```

It is a JSON boolean: `true`, not `"true"` or `1`. Leave it out (or `false`) for a plugin without MPE. The
MPC reads it when it builds its plugin lists, not from the running plugin, so it is the plugin folder's promise:
it must agree with the code.

The SDK keeps the two in step:

- `tools/new_plugin.py --mpe` puts `"supportsMPE": true` in the new project's `plugin.json`.
- When you add MPE to an existing plugin (`enableMpe()`), add `"supportsMPE": true` to the project's
  `plugin.json` yourself; when you take MPE out, remove it.
- `tools/build.py` writes the output `plugin.json` from the code whatever the project says: it adds the key
  when the code calls `enableMpe()` and leaves it out when it does not, and warns if the project's `plugin.json`
  says otherwise.
- `tools/validate.py` stops the build if an installed folder's key and the code disagree, or if the value is not
  `true` or `false`.
- `tools/make_tile.py` keeps an MPE instrument's name clear of the badge's corner, and draws the badge in its
  `--preview` grid.

Effects never get the badge: the MPC gives effects no MIDI. MPC software that does not know the key ignores it,
and shows the plugin without a badge.

## The MPE settings page

The touch UI gets the MPE settings on one page, **MPE**, a sub-page of the first page's function key opened by an
**MPE** button on that page: MIDI Settings above (with MPE On beside its Param Lock, which keeps it too), MPE
Performance below, with its own Param Lock. The desktop
plugin window can show the same settings, laid out the same way, as a pop-up. Both are generated: `ui-guide.md`
("MPE settings page") and `desktop-gui.md` (7.3) say how to place or move them. A plugin with a hand-written skin
(`skins/`) gets the same page: the build adds it to the skin (`mpe_ui.json` places it; `ui-guide.md`).

In the desktop software, a plugin without a desktop layout shows its touch pages side by side, so the MPE page
appears as a panel next to its host page; give it a desktop layout with the pop-up (`gui_builder.mpe_popup()`)
for the proper look.

## Testing

`host_sim <lib> test` runs an MPE check for every plugin that answers the extension: it plays the MPC's part (Get,
Set, a struct that is too small, Multi Channel), checks Param Lock across a state load, and plays three notes on
their own channels with per-note bend, pressure and slide, then checks that their note-offs stop them.
