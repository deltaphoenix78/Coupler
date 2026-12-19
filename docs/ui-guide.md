# Giving your plugin a touch UI (the easy way)

Without any UI files, the MPC already gives your plugin a working screen: pages of 16 parameter sliders, hardware knobs mapped in order. That is enough to test a plugin. A real UI needs three things more: named pages, parameters grouped sensibly, and controls that look like what they do. The SDK's `ui.json` gives you those in a few lines; `tools/gen_ui.py` turns it into the MPC's own skin files (`Plugin Skins/TUI.json` and `Q-Links.json`), which `build.py` runs automatically.

For full control over the look (images, custom widgets, envelopes), read `ui-reference.md` and write the skin files yourself in `plugins/MyPlugin/skins/`; the build copies them verbatim and skips the generator.

How a UI should look and behave (touch target sizes, text sizes, contrast, the desktop's 12 pt text, how to get from a short description to a layout) is in `ui-design.md`. Read it before designing a new UI; the generator already follows it.

## The screen

- Pages are function keys along the bottom of the screen; the page name is the key label (keep it short, 8 characters or fewer).
- Each page offers a 4 × 4 grid of control slots, matching the 16 hardware knobs (Q-Links) in their 4 × 4 arrangement on MPCs. The grid is a convenience of the simple `ui.json` layout, not a limit of the MPC: with a hand-written skin controls can go anywhere (see `ui-reference.md`).
- The hardware knobs work in **groups of four**. Touching a control selects its group, and the MPC draws a focus rectangle around that group on screen. That rectangle looks right only when the four controls it encloses sit together as one block, so lay pages out as blocks of four. A group is a column of four slots by default (controls *n*, *n*+4, *n*+8, *n*+12 in reading order, like the hardware knob columns); set `"qlinkGroups": "rows"` in `ui.json` to make it a row of four consecutive controls instead. The orientation is one choice for the whole plugin: design every related set as one group in that orientation. The generator draws each group's rectangle around its own slots with an equal gap on every side, so it never cuts into a control (`validate.py` warns if a hand-written skin's rectangle does). On products with fewer knobs (Force, MPC X) the mapping still works; the bank buttons select the group.
- Controls are listed in reading order: left to right, top to bottom. Leave a slot empty with `"empty"`.
- **Do not cram a page.** Each page is one task (oscillators, filter, an envelope, effects), so users find a control by knowing where it belongs. Eight to twelve controls is typical and 16 the maximum; an empty slot is better than an unrelated control. Split a crowded page into two by task, and put settings used rarely on a `MORE` page.
- Each control shows the parameter's name and current value text from your code. Double-tap or Enter opens a large edit overlay.
- Every control is a comfortable size for a finger: knobs are 90 px, choice buttons at least 56 × 56 px with 8 px between them, faders 48 px tall around the track (`ui-design.md` 2.3: 48 px is the minimum, 64 px the comfortable size).

## ui.json

```json
{
  "kit": "mpc-red",
  "pages": [
    {
      "name": "OSC",
      "controls": [
        { "param": "Wave",      "widget": "switch" },
        { "param": "Detune",    "widget": "knob" },
        { "param": "Octave",    "widget": "knob" },
        { "param": "Level",     "widget": "fader" },
        { "param": "Sub Level", "widget": "fader" },
        { "param": "PWM Depth", "widget": "knob", "visibleWhen": { "param": "Wave", "choice": "Square" } },
        "empty",
        { "widget": "text", "text": "Oscillator 2" }
      ]
    },
    {
      "name": "FILTER",
      "controls": [
        { "param": "Cutoff",    "widget": "knob" },
        { "param": "Reso",      "widget": "knob" },
        { "param": "Mode",      "widget": "switch" },
        { "param": "Env Amt",   "widget": "knob", "polarity": "bipolar" },
        { "param": "Attack",    "widget": "fader" },
        { "param": "Decay",     "widget": "fader" },
        { "param": "Sustain",   "widget": "fader" },
        { "param": "Release",   "widget": "fader" }
      ]
    },
    {
      "name": "LFO",
      "controls": [
        { "param": "Shape", "widget": "knob", "overlay": "menu" },
        { "param": "Sync",  "widget": "switch" },
        { "param": "Rate",  "widget": "knob", "visibleWhen": { "param": "Sync", "choice": "Off" } },
        { "param": "Div",   "widget": "knob", "overlay": "menu", "visibleWhen": { "param": "Sync", "choice": "On" } }
      ]
    }
  ],
  "style": { "background": "ff1e1d1e" }
}
```

| Field | Meaning |
|---|---|
| `pages[].name` | Function-key label. Up to 32 pages. |
| `pages[].background` | Optional: a PNG from the project's `assets/` folder (copied into `Plugin Skins/` by the build) drawn behind that page's controls, over the background colour. Size it to the 1280-wide touch screen area of the tab. |
| `pages[].art[]` | Optional pictures placed anywhere on the page, over the background and under the controls (see "Pictures on a page" below). |
| `pages[].controls[]` | Up to 16 entries. A plain string is a parameter **name** exactly as declared in code (`floatParam("cutoff", "Cutoff", ...)` → `"Cutoff"`), shown as a generic slider (so use the object form with a `widget` instead); the string `"empty"` leaves the slot blank. |
| `widget` | `"knob"` (film-strip knob with name and value), `"fader"` (horizontal film-strip fader under a name / value header), `"switch"` (toggle for bool parameters, 2–4 captioned segment buttons for choice parameters), `"slider"` (the default when no widget is given: the MPC's generic name + value bar, which looks plain beside kit widgets, so avoid it in a themed UI), `"text"` (a static heading; needs `text`), `"empty"`. |
| `polarity` | For `knob` and `fader`: `"auto"` (default), `"unipolar"` or `"bipolar"`. Bipolar strips fill from the centre. Auto picks bipolar when the parameter's default is the centre of its range and its value text reads as zero. |
| `overlay` | What double-tap / Enter opens: `"knob"` (big knob editor, default) or `"menu"` (a list; the default for `switch`, and the right choice for any long choice list). |
| `visibleWhen` | Show this control only while another parameter has a given value: `{"param": "Wave", "choice": "Square"}` or `{"param": "Sync", "index": 1}`. Works with choice and bool parameters. |
| `kit` | The film-strip theme for `knob` / `fader` / `switch`: `"mpc-red"` (assumed when absent), `"amber"`, `"cyan"`, `"lime"`, `"violet"`, `"mono"`, or `{ "theme": "...", "accent": "AARRGGBB" }`. See `ui-kit/README.md` and `ui-kit/preview.png`. |
| `style` | Optional ARGB colours: `background`, `accent` (focus ring; follows the kit colour unless set), `text`, `muted` (control names, default `ff9a9a9e`). `text` and `muted` need at least 4.5:1 contrast against `background`; the generator warns otherwise (`ui-design.md` 2.6). |
| `qlinkGroups` | `"columns"` (default) or `"rows"`: whether a Q-Link group of four (and its on-screen rectangle) is a column or a row of the 4 × 4 grid. One setting for the whole plugin. |
| `knobImage`, `knobFrames` | Optional: your own film-strip PNG from the project's `assets/` folder for `"knob"` widgets instead of the kit's. `tools/make_knob.py` can generate a plain one. |
| `mpe` | Only for MPE instruments: where the generated MPE settings page goes. Leave it out for the defaults, or see "MPE settings page" below. |

Every bool and choice parameter you reference is given discrete steps on the data wheel and the overlay, using the choice labels from your code.

Parameters you leave out of `ui.json` are still reachable through automation and still saved; they are simply not on screen. A common pattern is to put rarely used settings on a last page called `MORE`.

## Pictures on a page

A page's free slots (columns or rows you do not fill with controls) can hold pictures: an illustration of the
current mode, a display that follows a value, or a looping animation. Each entry of a page's `"art"` array is:

```json
"art": [
  { "image": "model_strip.png", "x": 663, "y": 45, "w": 598, "h": 559, "param": "Model", "frames": 7 },
  { "image": "cloud_anim.png",  "x": 663, "y": 45, "w": 598, "h": 408, "frames": 12, "animated": true },
  { "image": "logo.png",        "x": 23,  "y": 497, "w": 278, "h": 107 }
]
```

| Field | Meaning |
|---|---|
| `image` | A PNG in the project's `assets/` folder. With `frames`, a vertical film strip: frame 0 at the top, every frame `w` x `h` (or the same shape at 2x for sharpness). |
| `x`, `y`, `w`, `h` | Where it goes on the 1280 x 628 page. The slot grid starts at x 23, 343, 663, 983 and y 45, 196, 346, 497 (slots are 278 x 107): columns 2 and 3 over all four rows are `663, 45, 598, 559`; two rows are `h` 258. |
| `param` + `frames` | The frame follows this parameter: frame i for choice i of a choice or bool parameter (give one frame per choice; the build warns otherwise), or the value spread over the frames for a float or int. |
| `animated` + `frames` | The frames cycle by themselves, continuously. |
| `visibleWhen` | As for controls: show the picture only while a choice/bool parameter has a given value. |

Pictures take no touches and do not move the Q-Link rectangles. Keep each strip modest: the MPC holds it
decoded in memory (width x height x 4 bytes x frames), so stay under about 12 MB per strip (for example 12
frames of 598 x 408). Draw them with your own tools, or in Python with `tools/skin_art.py` (gradients, glows,
panels, line art and text in the MPC's font, supersampled, plus `film_strip()` and the slot geometry); the five
showcase examples (`examples/Modal`, `Bloom`, `Cathedral`, `Sympathy`, `Orbit`) each draw theirs in `art.py`.

## Choosing knob, fader, switch or slider

The kit exists so a page reads at a glance: a knob says "dial this in", a fader says "how much", a switch says "pick one". Use the same widget for the same kind of job on every page.

| Parameter | Widget | Why |
|---|---|---|
| On/off (bool) | `switch` | A pill toggle; the value text still says On / Off. |
| Mode with 2–4 options (filter type, waveform, routing) | `switch` | Segment buttons captioned with the choice names; one tap selects. |
| Mode with 5 or more options (note divisions, long wave lists) | `knob` + `"overlay": "menu"` | Segments would not fit; the themed knob steps through the choices with the Q-Link and a double-tap opens a menu that lists them all. |
| Tone and character: cutoff, resonance, drive, tune, detune, rate, depth, width | `knob` | Dialled by feel; the arc shows where you are in the range. |
| Anything centred on zero: pan, fine tune, pitch offsets, modulation amounts that go negative | `knob` (bipolar) | The arc grows from the centre, so zero is obvious. Auto-detected for centre-zero defaults; set `"polarity": "bipolar"` otherwise. |
| Levels and mixes: volume, level, mix, dry/wet, send | `fader` | "How much" reads best as a bar filling from the left. |
| Envelope stages (A, D, S, R) | four `fader`s in one row | A row of faders looks like the envelope it controls. |
| Time, size, feedback on delays and reverbs | `knob` | Range-y parameters that are dialled, not set. |
| Values where the text matters more than the position (note names, ratios, divisions) | `knob` + `"overlay": "menu"` | The knob shows the value text too, and the menu lists every value. |

Rules of thumb:

- **Do not use the generic `slider` in a themed UI.** The plain MPC bar (what a bare parameter name, or `"widget": "slider"`, gives you) looks out of place next to film-strip knobs, faders and switches. Every parameter you show gets a kit widget; the table above has one for every case, including long choice lists. `gen_ui.py` prints a WARNING naming each generic slider it finds and the widget to use instead. Keep the generic slider only for a plugin with no kit widgets at all.

- Top row of page 1: the four controls someone touches first (cutoff and resonance on a synth; time, feedback and mix on a delay), as knobs or faders, never switches.
- Group by signal flow: oscillators, filter, envelopes, modulation, effects, output. Put a section's switch (its mode) in the same row as the knobs it changes.
- Make each block of four mean something. The four knobs of a Q-Link group drive its four controls and the focus rectangle wraps them, so put one related set in each block: the four stages of an envelope, the cutoff / resonance / drive / key-tracking of a filter, the time / feedback / tone / mix of a delay. A block of four is a column under the default `"qlinkGroups": "columns"` and a row under `"rows"`; pick one for the whole plugin. Avoid splitting a section across two blocks, and avoid blocks that mix unrelated controls just to fill space; a deliberate `empty` slot or a `text` heading is better than a stray control.
- One theme per plugin. `mpc-red` matches the MPC; `amber` suits drums and analogue-style synths, `cyan` delays, reverbs and digital effects, `lime` and `violet` playful instruments, `mono` utilities. An `accent` colour makes the kit match a brand.
- Do not rely on colour alone; the MPC screen is small and often viewed from an angle. Short names and unit-bearing value text (`1.2 kHz`, `-6.0 dB`, `1/8T`) matter more than the graphics.

## Looking at it without an MPC

`python tools/preview_ui.py plugins/MyPlugin` draws each page of the built plugin to `plugins/MyPlugin/build/preview/` (1280 × 628 PNGs with the real fonts, kit graphics and default values), plus what the MPC desktop software shows. It lists problems such as text wider than its box. `--set "Wave=Saw"` draws the pages with a parameter changed, to check conditional controls. Needs Pillow.

## Regenerating

`build.py` regenerates the skins on every full build unless `plugins/MyPlugin/skins/` exists. For a quick check without cross-compiling, run the generator directly:

```
python tools/gen_ui.py --params plugins/MyPlugin/build/params.json --ui plugins/MyPlugin/ui.json --out "plugins/MyPlugin/build/<Manufacturer> - VST - <Name>/Plugin Skins" --kit-cache plugins/MyPlugin/build
```

To go from generated to hand-written, copy `build/<folder>/Plugin Skins/` to `plugins/MyPlugin/skins/` and edit from there; the kit PNGs come with it.

## The Sounds mode tile and Track Edit icon

Outside its own screen, an instrument appears as a tile in the MPC's Sounds mode browser and as an icon on the Main mode TRACK EDIT button. Give it both, in the same colours as this UI: `python tools/make_tile.py plugins/MyPlugin` draws them from `ui.json` into `plugins/MyPlugin/browser_images/`, which the build copies into `Plugin Skins/`. Guidelines and details: `plugin-images.md`.

## In the MPC desktop software

The desktop software (when the plugin is built with `--desktop`) shows this same touch UI at 0.57 of its size, in the plugin window and, for instruments, in Program Edit, with all pages side by side because there are no function keys. That works for one or two pages. For a window designed for the mouse (sections with tabs and "…" detail panels, any size, drop-downs, values always visible) or a compact Program Edit panel, add a desktop layout (`GUI-Popout.json`, `GUI-ProgramEdit.json` or `GUI.json`) in `plugins/MyPlugin/assets/`; it can use the same kit images. See `desktop-gui.md`.

## MPE settings page

An instrument that calls `enableMpe()` (see `mpe.md`) gets its MPE settings page from the generator. You write
nothing for it in `ui.json`, and you leave the `MPE ...` parameters out of your own pages. The page copies the
names and grouping of the MPC's own instruments, laid out like the desktop pop-up (`desktop-gui.md` 7.3), so users
find the settings where they expect them. It is one page, **MPE**:

- At the top: Back and the title.
- **MIDI Settings**: MPE On and Param Lock at the right of its heading (the lock keeps MPE On too, as well as the
  rest of the section); Lower Zone / Upper Zone as a boxed pair on the left, Channels and Bend Range +/- (menus)
  on the right.
- **MPE Performance**: Param Lock at the right; Press and Slide side by side, each an on/off switch with, when the
  plugin offers destinations, Dest. and Depth below it. A plugin with an arpeggiator has four expressions (Press,
  Slide, Arp Press, Arp Slide), shown as one row each (switch, Dest., Depth), and then Arp Bend to Octave (Off,
  1 Oct Max, 2 Oct Max).
- Everything below the MIDI Settings heading is dimmed while MPE is off; tapping the dimmed area turns MPE on. An
  expression's Dest. and Depth are dimmed while its switch is off.
- Every switch and button is tapped directly: MPE On and the expression switches, Param Lock (a tap switches it),
  the zone and octave buttons.

The page is a sub-page of one of your pages: it shares that page's function key and has no key of its own. That
page gets an **MPE** button at its top right (with a lamp that is lit while MPE is on), which opens the MPE page;
its Back button returns. The host page is sub-page 0 and MPE is 1. The Q-Links follow the page on screen: knob
column 1 is MPE on/off, Zone, Channels and Bend Range; column 2 is Press (on/off, Dest., Depth), column 3 Slide;
in a plugin with an arpeggiator column 4 is Arp Press on/off and Depth, then Arp Slide on/off and Depth.

The `mpe` key in `ui.json` moves it:

| Value | Meaning |
|---|---|
| left out | The first page holds the MPE page; the button sits at x 1141, y 2, above the control grid. |
| `{"page": "OSC"}` | Another page holds it: its name, or its 0-based index. |
| `{"button": {"x": 1000, "y": 2}}` | The button's top-left corner on the 1280 × 628 page (the button is 120 × 32). The build warns if it overlaps a Q-Link rectangle; y 2 stays above the grid. |
| `{"button": false}` | No button. Only for a hand-written skin that opens the page some other way. |
| `false` | No MPE page at all. The build warns, because users then have no page for the MPE settings. |

**Hand-written skins.** A project with `skins/` (no `ui.json` generation) gets the same MPE page: the build adds it
to the copied `TUI.json` and `Q-Links.json` (`gen_ui.py --add-mpe-to`), so never draw it yourself. It becomes the
next sub-page of the host page's function key (after any sub-pages the skin already has there), and the MPE button
is added to the host page. An optional `mpe_ui.json` beside `plugin.json` places it, with the keys of `"mpe"` above
plus `"kit"` as in `ui.json` for its colours: `{"page": "VCO", "button": {"x": 1000, "y": 2}, "kit": {"theme":
"amber"}}`; `false` leaves it out (the build warns). A skin that already has a tab named `MPE` is left alone. Its
components and overlays have names of their own (`mpe...`, `mpe menu overlay`), which the skin must not use.

The MPE page counts towards the limit of 32 pages. Their graphics (`mpe_*.png`) are drawn in the kit's colours
and copied with the kit; nothing comes from the MPC firmware.

In the desktop software, with no desktop layout, the MPE page appears as an extra panel to the right of its host
page (see `desktop-gui.md`, section 1.1). A desktop layout made with `tools/gui_builder.py` shows the settings as a
pop-up instead (`mpe_button()` and `mpe_popup()`).

## What the generator cannot do

Vertical faders, live displays (an envelope drawn from its values, a pattern that changes with two parameters; a picture can follow only one parameter), XY pads and sub-tabs of your own (the generator makes a sub-page only for the MPE settings). All are possible in the full format; see `ui-reference.md` and the hand-written section of `ui-kit/README.md`.
