# Desktop layouts: GUI.json, GUI-Popout.json, GUI-ProgramEdit.json

The MPC desktop software (MPC 3 on macOS and Windows, 3.10.2 or later) draws a plugin's controls from the same
scripted-UI JSON format as the standalone MPC's touch screen, but it reads separate files that are designed for
a mouse and a resizable window. This guide covers those files: what the desktop shows when they are absent, how
to design and write one, how to share images and components with the touch UI, and when a Program Edit layout
is worth making.

You only need this when the plugin runs in the MPC desktop software (built with `--desktop`, see
`building.md`). The standalone MPCs never read these files. Read `ui-reference.md` first: the file format
(`pageData`, `componentDefinitions`, tabs, entries, bounds, handles) is the same, and this guide only covers
what differs.

## 1. What the desktop shows, and where it comes from

The desktop software has two places that show a plugin's controls:

| Place | What it is | Instruments | Effects |
| --- | --- | --- | --- |
| **Plugin window** (the "popout") | The floating window that opens when you open the plugin: an instrument's track, or an insert effect's slot. It has a toolbar with a menu whose **Scale** item zooms the layout from 50 % to 200 % (remembered per plugin). | yes | yes |
| **Program Edit panel** | The strip along the bottom of Program Edit mode when the current track plays a plugin program. | yes | no (effects have no program) |

For each, the software looks in the plugin's `Plugin Skins/` folder and uses the first file that exists:

| | Plugin window | Program Edit panel |
| --- | --- | --- |
| 1 | `GUI-Popout.json` | `GUI-ProgramEdit.json` |
| 2 | `GUI.json` | `GUI.json` |
| 3 | `TUI.json`, scaled to 0.57 | `TUI.json`, scaled to 0.57 |
| 4 | a generic list of parameter sliders | the standard plugin panel (no scripted layout) |

So `GUI.json` is the shared fallback for both places, and the two specific names override it for one place
each. A plugin that opens its own VST editor window would use that instead of any of these, but SDK plugins do
not have one.

When a hardware MPC or Force is connected to the computer in controller mode, each name is first tried with that
product's suffix, most specific first, exactly as for `TUI` and `Q-Links` on the hardware
(`ui-reference.md` 8.4): `GUI-Popout - MPC Live II.json`, `GUI - MPC Live II.json`, `GUI-Popout - MPC.json`,
`GUI - MPC.json`, `GUI-Popout - 4by4.json`, `GUI - 4by4.json`, then the plain names. You will rarely need these.

`TUI.json` and `Q-Links.json` are still loaded on the desktop (they supply the tab names and the Q-Link
mapping of a connected controller), so a desktop layout is always an addition to the touch UI, never a
replacement.

### 1.1 The default: the touch UI, scaled

Every SDK plugin has a `TUI.json` (the build generates one from `ui.json`), so with no GUI files the desktop
shows the touch UI at 0.57 of its size, in both places:

- Each 1280 × 628 touch page becomes a **730 × 358** panel. Text drawn 22 to 30 px high on the MPC becomes 13 to
  17 px: mostly under the 16 px (12 pt) the desktop design rules ask for (`ui-design.md` 3.2).
- There are no function keys on the desktop, so **all pages are laid side by side, left to right**, as one
  long strip. A four-page plugin is a 2920 px strip.
- The plugin window opens at the width of the **first** page with a horizontal scroll bar for the rest, and can
  be widened up to the whole strip. The Program Edit panel shows the whole strip.
- Touch-only behaviour does nothing with a mouse: double-click does not open the knob overlay (and its large
  value readout), touching a control does not select a Q-Link bank, and there is no hardware focus. The menu
  overlay still works: it opens as an ordinary pop-up menu. Knobs, faders and switches respond to dragging and
  clicking.
- **Sub-pages are panels too.** Every tab in `TUI.json` becomes a panel, sub-pages included, in function-key
  order with each sub-page right after its main page. An MPE instrument's generated MPE page (`ui-guide.md`,
  "MPE settings page") therefore appears right after its host page: OSC, MPE, FILTER, ... for SimpleSynth. The
  MPE button and the MPE page's Back button switch sub-pages on the MPC; on the desktop they probably do nothing,
  since every sub-page is already on screen. (Read from the
  software's source; not yet checked in the desktop software.)

That is usable for trying a one- or two-page plugin, and it costs nothing. A plugin people will use in the desktop
software should have a layout of its own, with 12 pt text (section 6 says when it matters most).

## 2. Structure first: a window people can find their way around

The most common failure of a desktop layout is the **sea of knobs**: every parameter on one canvas, nicely
drawn and grouped, and unusable, because nobody can find anything among 60 identical controls. Good scripted
layouts (the AIR instruments that ship with the MPC software are the reference) show **a subset of the
parameters at a time** and let the user move between subsets: page buttons, tabbed sections, "…" detail panels
and content that follows a mode. Design that structure before placing a single control.

### 2.1 The rule: one task per view

- **A view** is what the user sees without clicking a tab or "…": everything visible at once.
- **Show at most about 24 parameters in a view** (30 is a hard ceiling: `preview_ui.py` warns above it; a
  Program Edit panel: about 12, at most 16).
- **Each section shows at most 8 controls**, the ones used most. The rest go behind a "…" detail panel or a tab.
- **Every parameter is at most two clicks away**: a page button, then a section tab or "…". No deeper nesting.
- **The first view is the one people need first**: what most users touch in their first minute with the plugin
  (the sound-shaping controls of a synth, time / feedback / mix of a delay).
- **Two to five tabs per tab strip, two to five pages.** More than that is another sea, just of tabs.
- Leave nothing out to make it fit; give it a place instead. (Rarely used settings still need a home, on a
  detail panel or a settings page.)

How the structure scales with the number of parameters:

| Parameters | Structure | Shipping examples |
| --- | --- | --- |
| up to about 12 | One canvas, all visible, in labelled sections. | AIR Delay, AIR Chorus, `examples/StereoDelay` |
| 13 to 30 | One canvas of sections. Similar things share one tabbed section (OSC 1 / OSC 2, AMP / FILTER envelope); secondary settings behind "…". | `examples/SimpleSynth` (34) |
| 30 to 80 | Sections with tabs and detail panels everywhere; or two or three pages. | TubeSynth's tabbed LFO / MOD / ENV 3 / CTRL area, Stage EP |
| 80 and more | **Pages** in a header (for example MAIN / EDIT / FX), each page built from sections with tabs and "…". MAIN is a front panel of about 8 to 12 macro controls. | Vintage Jup (246): SYNTH / EDIT / FX+ARP / settings |

### 2.2 Plan it before you place anything

1. **List the parameters** (`build/params.json`) and mark each **primary** (shapes the sound, touched often),
   **secondary** (refines it) or **rare** (set once: ranges, modes, utilities).
2. **Group them by task and signal flow**: source, filter, envelopes, modulation, effects, global.
3. **Find the repeats**: two oscillators, two envelopes, two LFOs are one section with a tab each, drawn by one
   reusable component (2.3).
4. **Pick the content model** from the table above: canvas, tabbed sections, pages.
5. **Place the primary controls** in the always-visible part of each section; secondary and rare behind "…",
   tabs or a page. Only then think about pixels.
6. **Count**: after building, `preview_ui.py` prints "shows up to N of its M parameters at once" and draws
   every tab state. If N is over about 24, go back to step 4.

### 2.3 The patterns

Every pattern below switches what is visible with a **selector**: a UI-only value `Local/<n>/<id>` with states
`0 .. n-1`. It is not a plugin parameter: it is not saved, not automatable, and starts at state 0 when the
window opens. A button sets it; content is shown for one state by giving its entry
`"additionalInvalidatingHandles": ["IndexedEnabling/<state>/<n>/Local/<n>/<id>"]`. `tools/gui_builder.py` writes
all of this for you (section 7); the raw mechanics are given so you can read and hand-edit a layout.

**A group takes every click inside its rectangle.** An entry that places a component definition (a section, a
tab's content, a page) takes the mouse presses anywhere inside its bounds, even where it draws nothing, and an
entry later in the list is on top of an earlier one. So a content group whose rectangle reaches over its own tab
or "…" buttons, placed after them, makes those buttons dead: they draw, but clicks never reach them. Give each
content group bounds that start below (or beside) the buttons that switch it, or place the buttons after the
group, or set `"ignoreMousePresses": true` in the group's definition (its own controls still work).
`tools/validate.py` and `tools/preview_ui.py` report controls covered this way.

**A caption takes the clicks of the button under it.** The same goes for a `Label` or `Image` entry: it takes the
clicks inside its rectangle, even where it draws nothing. So a button's caption (or lamp) placed after the button,
over it, makes that part of the button dead; a caption across the middle of a small button leaves almost nothing
to click. Either place the caption before the button, with button art that is transparent where the caption shows
(the kit's tab art; `gui_builder.tabs()` and `segmented()` do this), or, when the button's art is opaque, draw the
button, then its caption, then an invisible button over both: a `GuiButton` bound like the first one, with
`"onImage": "hit_area.png"` and `"offImage": "hit_area.png"` (the kit's fully transparent picture), which draws
nothing and takes every click in its bounds (`gui_builder`'s MPE
button, Param Lock and zone buttons do this). `tools/validate.py` reports captions and pictures placed over buttons.

**Pages.** For big plugins. A header row that is always visible holds the title, the page buttons and global
controls (output level, meters); below it, one full-size panel per page, each shown for one state. Page
buttons: a `Text` label per caption, and over each a `GuiButton` with `"handleName": "Local/3/page"`,
`"numButtonsInGroup": 3`, `"buttonId"` 0, 1, 2 and the kit's `tab_on.png` / `tab_off.png` (transparent when
off, so the caption shows). Put each caption *before* its button in the entry list, so the button is drawn on
top of it: the caption then shows through the transparent image and cannot get in the way of a click. Builder:
`tabs("page", [...])` plus `group(page_content, ..., when=L.on_tab("page", i))`.

**Tabbed section.** Several things of the same kind share one area of the window: OSC 1 / OSC 2, AMP / FILTER
envelope, LFO 1 / LFO 2, DELAY / REVERB. Tab buttons in the section's header, one content group per tab. The
section keeps its place and size; only its contents change. This is the pattern that most often turns a sea of
knobs into a calm window.

**Detail panel ("…").** A section shows its few primary controls; a "…" button (`more_on.png` / `more_off.png`,
a `GuiButton` with `"numButtonsInGroup": 1`, `"buttonId": 1` on `Local/2/<id>`) swaps them for the secondary
ones, in the same place. Compact content is shown for state 0, detail for state 1. Builder: `more_button(id)`.

**Content that follows a mode.** Show only what the current setting uses: the pulse width for a square wave,
Division instead of Rate when Sync is on, the controls of the selected filter type or effect algorithm.
`"additionalInvalidatingHandles": ["IndexedEnabling/<choice>/<choices>/Parameter N"]` (the parameter needs
`replacementStrings`, 4.0). Builder: `when=L.when("LFO Sync", "On")`. Place alternatives in the same spot.

**Reusable section.** One component definition for every copy of a section (each envelope, each LFO), with named
handles (`Attack`, `Rate`, …) inside it, mapped to different parameters by each entry's `"handle remapping"`
(`{"key": "Rate", "value": "Parameter 18"}`). The copies stay identical, and a tabbed section of them is two
entries of the same component. Builder: `define("adsr", ... "@A" ...)` and `use("adsr", ..., handles={...})`.

**Section switched off.** When a section has an on/off parameter, dim it while it is off: as the section's last
entry, a full-section `GuiButton` bound to the on/off parameter, with a semi-transparent dark image, shown only
while the parameter is 0 (`IndexedEnabling/0/2/Parameter N`). It dims the section, and clicking anywhere on it
switches the section on.

**Front panel.** A first page (or the Program Edit panel, section 6) with the 8 to 12 controls that matter
most, large and with room around them, ideally on the plugin's own artwork; the full editor is on the other
pages. Players live on the front panel; sound designers go deeper.

### 2.4 How a desktop layout differs from a touch page

| | Touch UI (`TUI.json`) | Desktop layout (`GUI*.json`) |
| --- | --- | --- |
| Input | A finger; big targets; double-tap opens a full-screen overlay to edit precisely. | A mouse pointer; small targets are fine; edit in place. |
| Navigation | Pages on the function keys. | **No function keys**: navigation is built into the layout with selectors (2.3). The file has **one tab**; several tabs would be laid side by side, not paged. |
| Size | Fixed: 1280 × 628 per page. | **Whatever suits the content** (`initialSize`), within the limits in section 3. |
| Hardware knobs | Groups of four controls, Q-Link rectangles, focus rings. | None. Lay out by task and signal flow; `qlinkBoundsData` is `[]`. |
| Values | Shown in the overlay while editing. | Always visible: a value label, or a widget that shows its own value. |
| Choices | Menu overlay or segmented switch. | A drop-down (`GuiComboBox`) or a segmented switch. |

### 2.5 Other rules

1. **Size to the content**, not to the MPC screen: one fixed frame, no variants for other window sizes (the Scale
   menu scales it as a whole). Stay within about 1200 × 750 on screen so the window fits comfortably on a 13"
   1920 × 1080 laptop at 100 %, with the host's toolbar and the system's menus.
2. **Size from the text**: body text at 12 pt, 16 px on screen (a font height of 32 at 2×), never smaller, so the
   window stays readable when it is scaled to 80 %; controls, spacing and pictures in proportion to it
   (`ui-design.md` section 3; `gui_builder.py` does this).
3. **Edit in place.** Knobs drag vertically, faders along their length, buttons click, choices drop down,
   numbers can be typed (`EditNumberSlider`). Nothing needs an overlay.
4. **Show values** under or beside every control.
5. **Draw at 2×** and set `"scale": 0.5` (section 3).
6. **Keep the plugin's look**: the touch UI's colours, kit and fonts, the same groups of controls, names and value
   formats (section 5).
7. **No Q-Link behaviour**: no `Q-Link` actions or `Focus` rings; they do nothing on the desktop.
8. **Hide and show the same things as the touch UI** (conditional controls, `ui-reference.md` 7.4).
9. **Write names in full** where they fit: there is no hover text for a name, so an abbreviation stays
   unexplained. Keep to conventional ones (ATT, DEC, SUS, REL; LFO).

### 2.6 Making it look finished

A desktop window is looked at closely, on a large screen, next to commercial plugins. What separates a
finished-looking layout from a page of controls:

- **A grid.** Pick one cell size and gutter (for example 200 × 224 cells, 16 px gutters, at 2×) and put every
  control on it. Equal spacing between sections, equal margins round the window.
- **Hierarchy.** A title (48 px at 2×, bold), then one size, 32 px at 2× (12 pt on screen), for everything else:
  section headings (SemiBold, in the accent when it has 4.5:1 contrast against the panel, else the text colour),
  control names (a muted grey, upper case), values (bright text). Use the accent for the selected tab or segment
  and the kit's arcs, not for running text: a dark accent such as MPC red is too dark to read as text. Never more
  than three text sizes plus the title, and none under 32 at 2×.
- **Sections as panels.** A slightly lighter rectangle behind each section (an `Image` with only a `colour`),
  its heading inside the panel's top edge, a hairline rule under the heading. Panels make groups obvious
  without any artwork.
- **The plugin's colours.** The window background and panels from the kit's background, the accent from its
  accent; the same film strips as the touch UI. Do not introduce a second accent.
- **Controls of a kind look alike.** Same knob size for the same role, names and values centred on their
  control, toggles aligned on the same line as the knobs' centres.
- **Optional artwork.** A full-window background image drawn at 2× (a logo, panel textures, printed legends)
  lifts a layout from tidy to polished; draw it in an image editor at exactly `initialSize` and put it first
  in the root's `componentsData`. Keep text that changes (values) as Labels, not in the image.
- **Check it at 100 % and 200 %** with `tools/preview_ui.py` (section 8). Nothing clipped, nothing touching a
  panel edge, text readable at 100 % (and so at 80 %).

## 3. Size and scale

A desktop layout's tab is a version 3 tab (`ui-reference.md` 3.5) with a named root component:

```json
{
  "version": 3,
  "tabName": "Stereo Delay",
  "fnKeyIndex": 0,
  "fnKeySubIndex": 0,
  "qlinkBoundsData": [],
  "componentName": "Stereo Delay",
  "initialSize": "0 0 1400 400",
  "scale": 0.5
}
```

- `initialSize` is the root component's size in **design pixels**: every bound inside it uses those pixels.
- `scale` multiplies it to give the size on screen. `"0 0 1400 400"` at `0.5` is a 700 × 200 window.
- The window's **Scale** menu multiplies again (50 % to 200 %). With a 0.5 design, 200 % draws your images
  1:1, so they never blur.
- Images are **not** scaled to the bounds you give them, only by the total scale: a `GuiButton`'s images and a
  Regular `Image` are drawn at their own size (a button's "on" image centred, its "off" image from the top-left
  corner; an `Image` from the top-left corner), clipped to the bounds. Only a FilmStrip `Image`'s frame is
  stretched to its bounds. So make every picture exactly the size of the entry it is drawn in: a 160 × 56 tab
  image in a 120 × 48 button looks cut off, and shifts when it is clicked. Draw them at 2× their on-screen size
  and give them bounds equal to their pixel size. `gui_builder.py` makes its tab, "…" and button art at the size
  each one is placed at; `validate.py` reports pictures whose size differs from their bounds.
- `fnKeyIndex` / `fnKeySubIndex` still have to be present and unique per tab (`0`, `0` for a one-tab file).
- The plugin window takes its width from the first tab and its height from the tallest. With one tab its size
  is fixed (apart from the Scale menu). With several, the user can widen it to show more tabs.

| Place | Height on screen | Width |
| --- | --- | --- |
| Plugin window | free (aim for 250 to 750) | free (aim for 450 to 1200) |
| Program Edit panel | **about 359** (the touch page's 628 × 0.57); taller is clipped, shorter leaves a gap | free; a wide panel scrolls with the Program Edit area |

For a Program Edit panel use `"0 0 <w> 718"` at `0.5` (or `"0 0 <w> 359"` at `1.0`).

Text sizes at 2×: 32 for names, values, captions and headings (16 px, 12 pt on screen), never less; 48 for a
title. `validate.py` warns about text under 16 px on screen. The fonts are the
same two as on the MPC: `Titillium Web` and `Roboto` (`ui-reference.md` 1.5).

## 4. Widgets

Every widget in `ui-reference.md` section 6 loads on the desktop. These work well with a mouse:

| Widget | Use on the desktop |
| --- | --- |
| `Label` | Names (`Name`), values (`Value`), headings (`Text`). Same as on the MPC. |
| `Image` | Backgrounds, panels, rules (an `Image` with a colour and no image), film-strip indicators. |
| `Knob`, `Slider` | The touch knob and slider also drag with a mouse; fine to reuse. |
| `Meter`, `Plotter`, `Envelope`, `XYPad` | Displays; `Envelope` and `XYPad` drag with the mouse. |
| `GuiKnob` | Desktop film-strip knob or fader. |
| `GuiButton` | Desktop image button: a toggle, or one button of a radio group. |
| `GuiComboBox` | Desktop drop-down for choice parameters. |
| `EditNumberSlider` | A value you drag up and down or (with `editable`) type into. |
| `Decorator` | A small drop-down arrow drawn beside a value. |

Avoid on the desktop: `Show Overlay` actions other than `"menu overlay"` (ignored), the overlay widgets
themselves (`KnobOverlay`, `NumericOverlay`, `TextEditOverlay`, `EnvelopeOverlay`), `Q-Link` actions, and
`Focus` rings.

The desktop widgets are written like any other component (`{"version": 1, "name": ..., "type": "GuiKnob",
"data": {...}}`), and their `data` keys must be in the order shown.

### 4.0 Two bindings that fail silently

Neither of these produces an error anywhere: the control is simply drawn empty. `validate.py` (run by every
build) warns about both.

1. **Every Label needs a valid handle, even a `Text` heading.** A Label draws nothing while its handle is
   invalid, whatever its type. `"Invalid"` is never valid, and `"Data"` is not a parameter at the root of a
   tab. For a heading or title, set `"handleName": "Data"` and give the entry
   `"handle remapping": {"version": 1, "map": [{"key": "Data", "value": "Parameter 0"}]}` (every SDK plugin
   has parameter 0). Inside a reusable cell whose `Data` is already remapped to a parameter, `"Data"` is fine.
2. **Choices need `replacementStrings` in the same file.** A VST2 parameter is a plain 0 to 1 number with no
   steps, so a `GuiComboBox` lists nothing, and a `GuiButton` radio group has nothing to select, unless the
   file maps that parameter to its choice names (`ui-reference.md` 3.3). Each skin file has its **own**
   `replacementStrings`; they are not shared with `TUI.json`. Copy the array from the touch UI (with `ui.json`,
   from `build/<folder>/Plugin Skins/TUI.json`) into `pageData`, between `componentDefinitions` and `info`.
   Include bool parameters (`["Off", "On"]`) too, so their switches step cleanly.

### 4.1 GuiKnob

```json
{"version": 3, "sliderStyle": "Vertical", "sensitivityScale": 1, "filmStrip": "knob_uni.png",
 "numFrames": 127, "showsTooltip": false, "handleName": "Data"}
```

| Key | Values | Meaning |
| --- | --- | --- |
| `version` | `1` to `3`; use `3` | Version 1 has no `sliderStyle` (vertical drag); version 2 adds `sliderStyle`; version 3 adds `sensitivityScale`. |
| `sliderStyle` | `"Vertical"`, `"Horizontal"`, `"HorizontalVertical"`, `"LinearVertical"`, `"LinearHorizontal"` | How the mouse drags it: up/down, left/right, either, or (the `Linear` ones) jump to where you click along a fader. Knobs: `Vertical`. Horizontal faders: `Horizontal`. |
| `sensitivityScale` | integer, `1` | Multiplies the drag distance for a full turn; `2` makes it twice as fine. |
| `filmStrip` | image path | A vertical strip of frames, first frame = minimum (the kit's `knob_*.png` and `fader_*.png` are). |
| `numFrames` | integer | Number of frames in the strip. |
| `showsTooltip` | bool | Show the value in a tooltip while dragging. Not needed when a value label is beside it. |
| `handleName` | handle | Usually `"Data"`, remapped to `Parameter N` by the entry. |

### 4.2 GuiButton

```json
{"version": 2, "onImage": "toggle_on.png", "offImage": "toggle_off.png", "buttonId": 1,
 "numButtonsInGroup": 1, "handleName": "Data", "gestureBehaviour": "Instant"}
```

| Key | Values | Meaning |
| --- | --- | --- |
| `version` | `1` or `2`; use `2` | Version 2 adds `gestureBehaviour`. |
| `onImage`, `offImage` | image paths | Drawn when the button is on / off, at their own size (on: centred; off: from the top-left corner), not scaled: make them exactly the button's size. `hit_area.png` (the kit's transparent picture) for an invisible button (below); not `""`, which the touch screen draws as a box with the button's name. |
| `numButtonsInGroup` | `1`, or the number of choices | `1`: a toggle for a bool parameter (on = 1). More: the parameter is split into that many steps and this button selects one. |
| `buttonId` | `1` for a toggle; `0` to `n - 1` in a group | The step this button selects; it is lit while the parameter is at that step. |
| `gestureBehaviour` | `"Instant"`, `"Hold"` | `Hold` keeps the automation gesture open while the mouse is down. |

A radio group for a three-way `Mode` choice is three `GuiButton` entries bound to the same parameter, with
`numButtonsInGroup: 3` and `buttonId` 0, 1 and 2.

### 4.3 GuiComboBox

```json
{"version": 1,
 "textStyle": {"version": 1, "font": {"version": 1, "name": "Titillium Web", "style": "Regular", "height": 26},
               "colour": "ff19c6e0", "justification": "horizontallyCentred verticallyCentred", "case": "Original"},
 "style": "outlined", "backgroundColour": "0", "gap": 0, "handleName": "Data"}
```

`style` is `"standard"`, `"simple"` or `"outlined"`. Clicking it lists the choices from the file's
`replacementStrings` entry for that parameter; **without one it is empty** (4.0). Use it for choice parameters
with more than about four options.

### 4.4 EditNumberSlider

```json
{"version": 2, "textStyle": { ...TextStyleData... }, "editable": true, "handleName": "Data"}
```

Shows the value as text; dragging up and down changes it; with `editable: true` a double-click lets the user
type a value. Good for numbers that read better than they look (semitones, BPM, steps).

### 4.5 Decorator

```json
{"version": 2, "type": "Down Arrow", "foregroundColour": "ff19c6e0", "backgroundColour": "0", "handleName": "Data"}
```

A small arrow, usually beside a value that opens a menu. Hidden when its handle is invalid.

## 5. Sharing resources with the touch UI

All skin files sit side by side in `Plugin Skins/`, so a desktop layout can use anything the touch UI uses.

**Images.** Refer to the same file names. The touch UI draws kit images at 1:1 on the MPC's screen, so a desktop
layout drawn at 2× (`scale` 0.5) can use the same PNGs at their pixel size and they come out sharp at half size.
Share pictures that suit the desktop's proportions: illustrations, film-strip displays, backgrounds. The touch
kit's controls are sized for touch text, so its 90 px knob shows as a 45 px knob, small beside 12 pt text;
`gui_builder.py` draws the kit's knobs, faders and switches again at desktop sizes (120 px knobs, section 7), in
the same colours.

**Component definitions.** Put components both files need in their own file, for example
`Plugin Skins/Components.json`, shaped like `componentDefinitions` itself:

```json
{"version": 2, "importFiles": [], "localComponentDefinitions": [ {"key": "logo", "value": { ... }} ]}
```

and list it in each file's `componentDefinitions`: `"version": 2, "importFiles": ["Components.json"]`.
Paths are relative to the importing file, and image paths inside the imported file are relative to that
file. Share what means the same on both: static art, film-strip indicators, labels, panels. Keep touch
controls (with their overlay and Q-Link actions) in `TUI.json`, and mouse controls (`Gui*`) in the GUI
files: the MPC loads everything a `TUI.json` imports, so shared files should stay small and contain nothing
desktop-only.

**Whole touch pages.** A hand-written `TUI.json` that names its pages (version 3 tabs, the root components
defined in `Components.json`) lets a desktop file show a chosen page as a 0.57 panel:
`{"version": 3, "tabName": "Main", ..., "componentName": "mainPage", "initialSize": "0 0 1280 628", "scale": 0.57}`.
That is the quickest custom Program Edit panel: the page you want, not the whole strip. (Pages generated from
`ui.json` are defined inside their tabs and cannot be imported this way; share their images instead.)

### 5.1 Where the files go in a project

| Project uses | Put desktop layouts in | Images available |
| --- | --- | --- |
| `ui.json` (generated touch UI) | `assets/` (copied into `Plugin Skins/` by the build) | the kit PNGs the touch UI uses (see `build/<folder>/Plugin Skins/`), plus anything you put in `assets/` |
| `skins/` (hand-written) | `skins/`, beside `TUI.json` | everything in `skins/` |

The build copies the kit PNGs that the generated touch UI uses, and every kit PNG a `GUI*.json` in `assets/`
names. A layout made with `gui_builder.py` needs nothing more: `save()` draws the kit pictures it places (knobs,
faders, switches, tabs, "…" buttons, the MPE pieces) at their size into `assets/`. For a hand-written layout,
render kit pieces with `python tools/make_ui_kit.py --out plugins/<Name>/assets --theme <theme> --only ...` and
delete what you do not use.

## 6. Program Edit layouts: when one is worth making

On a standalone MPC, a plugin program's edit screen **is** the touch UI. On the desktop, Program Edit shows a
panel at the bottom of the window, and for a plugin it comes from `GUI-ProgramEdit.json`, else `GUI.json`, else
the touch UI at 0.57 with every page side by side (section 1.1). Effects are not programs and have no panel:
an effect only needs `GUI-Popout.json` (or `GUI.json`).

**Leave it to the touch UI** only while trying a plugin: at 0.57 the touch UI's text is 13 to 17 px, under the
desktop's 12 pt (`ui-design.md` 3.2). A plugin shared for the desktop should have a layout of its own, even a
small one; the reasons below make it more pressing.

**Make one** when any of these hold:

- The touch UI has three or more pages: the strip becomes very wide (2190 px for three), and the controls
  people reach for first are spread along it.
- You want a compact "front panel" in Program Edit (the eight or so controls that shape the sound) and the full
  editor in the plugin window.
- The touch UI relies on overlays (envelope editing, knob overlays for fine values) or on small text that
  becomes hard to read at 0.57.
- You already made a `GUI-Popout.json` and the plugin window's design is too large for a 359 px strip.

**How:**

1. Choose the controls: the main page's, or a hand-picked set, by signal flow.
2. Write `GUI-ProgramEdit.json` with one version 3 tab, `"initialSize": "0 0 <w> 718"`, `"scale": 0.5`.
   Width is free; 1000 to 1600 design pixels (500 to 800 on screen) shows well beside the pads.
3. Or, for sections that read better as separate panels, use several tabs of the same height: the desktop
   places them side by side, one after another (this is the one place where several tabs help).
4. Or reuse a touch page directly (section 5, "Whole touch pages").
5. Validate and try it (section 8).

`examples/SimpleSynth/assets/GUI-ProgramEdit.json` is an example: the 13 controls that shape the sound (wave,
detune, oscillator 2 level, glide, volume, cutoff, resonance, envelope amount, LFO to filter, and the amp
envelope), in three panels, 864 × 359 on screen. `examples/DrumSynth` has one too: its eight levels, Master and
Routing, 656 × 359.

If one design suits both places (a short plugin window), write it once as `GUI.json`. Otherwise write
`GUI-Popout.json` and `GUI-ProgramEdit.json`, and no `GUI.json`.

## 7. Building a layout: tools/gui_builder.py, and two worked examples

Hand-written layout JSON runs to thousands of lines, and that effort pushes layouts towards one flat page.
`tools/gui_builder.py` writes it from a short Python script instead, with the patterns of 2.3 as functions:

| Function | Makes |
| --- | --- |
| `panel(x, y, w, h, "TITLE")` | a section: lighter rectangle, heading, hairline rule |
| `knob_cell`, `small_knob_cell`, `large_knob_cell`, `fader_cell`, `toggle_cell`, `combo_cell` | a control with its name above and value below; `label="ATTACK"` replaces the parameter's name. A knob cell is 200 × 224 with a 120 px knob; `small_knob_cell` 150 × 176 (72 px); `large_knob_cell` a 150 px knob, for a front panel; `cell_height(h)` is a cell's height round a control `h` tall |
| `L.TEXT`, `L.TITLE`, `L.ROW`, `L.GAP`, `L.PANEL_TOP` | the sizes everything is built from: 32 px text (12 pt on screen), 48 px titles, 44 px text rows, 8 px gaps, panel content 80 below the panel's top. `text()`, `name()` and `value()` use `L.TEXT` unless given a size |
| `kit_strip("knob_96", "knob_uni", 96, 96)` | a kit knob or fader at a size of its own, used as a kind: `knob_cell(..., kind="knob_96")` |
| `add_strip("dial", "dial.png", 180, 180)` then `knob_cell(..., kind="dial")` | your own knob or fader film strip at any size (`tools/make_knob.py --size 180`); it is drawn at its own size |
| `segmented(param, ...)` | a 2- to 5-way choice as a row of clickable segments; `columns=1` stacks them, `columns=2` or more makes a grid of up to 12 (a waveform picker); `gap=` spaces them; `on_image=`/`off_image=` for your own segment art |
| `tabs(id, ["A", "B"], ...)` + `group(content, ..., when=L.on_tab(id, i))` | tab buttons and the content of each tab (tabbed sections, pages); `vertical=True` stacks them, `on_image=`/`off_image=` use your own tab art, a label of `None` draws no caption (for tab images with their own text or icon) |
| `more_button(id, ...)` + `group(..., when=L.on_tab(id, 0 or 1))` | a "…" detail panel; `on_image=`/`off_image=`, `w=`, `h=` for your own button |
| `when=L.when(param, "Square")` | content that follows a mode |
| `define("adsr", ... "@A" ...)` + `use("adsr", ..., handles={"A": "Amp Attack"})` | reusable sections |
| `strip(path, x, y, w, h, frames, param="Model")` or `animated=True` | a picture from a film strip whose frame follows a parameter, or loops by itself (the same strips as a touch page's `art`, see ui-guide.md) |
| `text`, `name`, `value`, `knob`, `fader`, `toggle`, `combo`, `rect`, `image` | single pieces |
| `mpe_button(x, y)` + `mpe_popup(W, H)` | for an MPE instrument: an "MPE" button (with a lamp lit while MPE is on) and the MPE settings as a pop-up over the whole window, with the same settings and names as the touch UI's MPE pages. Put `mpe_popup` last in the root list so it is drawn on top. See 7.3 |
| `save(path, title, pieces, w, h, scale=0.5)` | the file, with `replacementStrings` for every choice and bool parameter it shows; `background_image="panel.png"` puts a picture of `w` x `h` design pixels behind everything |

Every function returns a list of pieces; combine them with `+`. Parameters are named as in `params.json`.
Text labels are bound so that they draw (4.0). Put the script in the project (for example
`plugins/<Name>/gui_layout.py`) and write into `assets/`. Images of your own (a background, tab art, a dial) go
in `assets/` too; like every image they are drawn at their own size, so make each one at the size it is placed
at. The kit's pictures (knobs, faders, switches, tabs, "…" and button art, the MPE pieces) are made for you at
each size they are placed at, in the project's kit colours (its `ui.json` `"kit"`; `Layout(..., kit=...)` to
choose): `save()` writes `knob_uni_120x120.png`, `tab_on_160x56.png` and the like next to the layout file (keep
them with it, and delete ones a changed layout no longer names). A script that writes the JSON
itself and only borrows pieces (an MPE button and pop-up added to a hand-written layout) calls
`L.write_art(<folder>)` instead.
The builder's last line lists the images the layout uses.

### 7.1 SimpleSynth: 42 parameters, at most 23 in view

`examples/SimpleSynth/gui_layout.py` writes `assets/GUI-Popout.json` (1120 × 496 on screen) and
`assets/GUI-ProgramEdit.json` (864 × 359). The plugin window is planned as in 2.2:

| Section | Always visible | Behind a selector |
| --- | --- | --- |
| header | title, Volume | |
| SOURCE | wave, octave, level | tabs OSC 1 / OSC 2; Pulse Width only for the Square wave; OSC 2's semi and detune |
| FILTER | mode, cutoff, resonance, envelope amount | "…": drive, key tracking |
| ENVELOPE | attack, decay, sustain, release (one reusable ADSR section) | tabs AMP / FILTER; velocity on the AMP tab |
| LFO | shape, sync, rate or division (by Sync), to pitch, to filter | |
| PLAY | glide, bend range, wheel vibrato | |

`preview_ui.py` reports "shows up to 23 of its 42 parameters at once, over 5 views" and draws each view (the
fifth is the MPE pop-up, 7.3). The Program Edit panel is a front panel of 13 controls in three sections (section 6);
without it, the desktop would show the six touch pages (four, plus the MPE page) side by side, 3650 px wide.

### 7.2 Stereo Delay: a small effect on one canvas

`examples/StereoDelay/gui_layout.py` writes `assets/GUI-Popout.json`, a complete desktop window for the
example effect: a 1840 × 472 design drawn at `scale` 0.5, so a 920 × 236 window. It has a title and three
sections in one row: TIME (Sync, Division or Time, Feedback, Ping Pong), TONE (Low Cut, High Cut) and OUTPUT
(Mix). Eight parameters is few enough to show at once, so it needs no tabs.

```python
L = Layout("examples/StereoDelay/build/params.json", accent="ff19c6e0")
root = L.text("STEREO DELAY", 40, 24, 700, 64, L.TITLE, weight="Bold")
root += L.panel(32, 112, 936, 328, "TIME")
root += L.group(L.toggle_cell("Sync", 0, 0) +
                L.combo_cell("Division", 216, 0, 240, when=L.when("Sync", "On")) +
                L.knob_cell("Time", 216, 0, when=L.when("Sync", "Off")) +
                L.knob_cell("Feedback", 472, 0) + L.toggle_cell("Ping Pong", 688, 0),
                56, 112 + L.PANEL_TOP, 888, 232)
...
L.save("examples/StereoDelay/assets/GUI-Popout.json", "Stereo Delay", root, 1840, 472, scale=0.5)
```

What the builder writes:

- Each panel is an `Image` with only a `colour`, with a heading and a rule. The title and headings are Text
  labels remapped to `Parameter 0` so they draw (4.0).
- `pageData` has `replacementStrings` for Sync, Division and Ping Pong, so the Division drop-down lists its
  choices and the switches step on and off.
- Each section's content is a group, a component definition placed once. Each cell inside it is a name
  `Label`, a mouse widget and a value `Label`, all bound to the parameter.
- Division and Time share a place, and the same `IndexedEnabling` handles the generated touch UI uses decide
  which shows. The Time knob:

```json
{"version": 2, "componentData": {"version": 1, "name": "knob", "type": "GuiKnob", "data": {"version": 3,
   "sliderStyle": "Vertical", "sensitivityScale": 1, "filmStrip": "knob_uni_120x120.png", "numFrames": 127,
   "showsTooltip": false, "handleName": "Data"}},
 "handle remapping": {"version": 1, "map": [{"key": "Data", "value": "Parameter 2"}]},
 "bounds": {"version": 2, "acceptsHWFocus": "No", "showWhenDataModelInvalid": "Hide", "whenVisible": "Always",
            "boundsType": "Absolute", "bounds": "256 52 120 120",
            "additionalInvalidatingHandles": ["IndexedEnabling/0/2/Parameter 0"]}}
```

The 120 px knob film strip (`knob_uni_120x120.png`), the 80 × 40 switch and the 280 × 48 fader are drawn by
`save()` in the kit's cyan, next to the layout. All text is 32 at 2×, which is 12 pt on screen.

The build copies `assets/` into `Plugin Skins/`. `validate.py` reports the layout as
`GUI-Popout.json: 1 tab, 920 x 236 px on screen (plugin window)`. Stereo Delay is an effect, so it has no
Program Edit panel and needs no other file.

### 7.3 MPE settings as a pop-up

An MPE instrument's touch UI has a generated MPE page (`ui-guide.md`, "MPE settings page"). A desktop
layout shows the same settings, laid out the same way, as a pop-up, which `gui_builder` makes:

```python
root += L.mpe_button(1060, 22)       # in the header: opens the pop-up
...
root += L.mpe_popup(W, H)            # last, so it is drawn over everything
L.save(path, "Simple Synth", root, W, H)
```

- `mpe_button(x, y, selector="mpe", w=160, h=56)` sets the selector `Local/2/mpe` to 1. `mpe_popup` is shown while
  it is 1, and its X button sets it back to 0. Call `mpe_button` first; give both the same `selector` if you
  change it.
- The pop-up is a group the size of the whole window with a translucent black background, holding a centred panel
  (1176 design px wide by default, `width=` to change it). The full-window group takes every click, so the controls
  under it cannot be reached until it is closed. `preview_ui.py` and `validate.py` treat such a group as a view of its
  own, and do not report the controls under it as covered.
- It holds MIDI Settings (MPE On and Param Lock in its heading row: the lock keeps MPE On as well as the rest of
  the section; Lower Zone / Upper Zone, Channels and Bend Range +/- as drop-downs) and MPE Performance (Param Lock,
  Press and Slide, with Dest. and Depth when the plugin has destinations, and Arp Press, Arp Slide and Arp Bend to
  Octave in a plugin with an arpeggiator). Everything under the MIDI Settings heading row is dimmed while MPE is
  off; a click on the dimmed area turns it on. Its height follows from what the plugin has; it raises an error if
  it does not fit the window.
- Images: `save()` draws the pop-up's pictures (switches, lamp, Param Lock, zone and octave buttons, close button,
  depth faders) at the sizes it places them, with text at 12 pt like the rest of the window. As always, the
  builder's last line lists every image the layout needs.
- Check it with `python tools/preview_ui.py plugins/<Name>`, which draws it as `GUI-Popout@mpe=1.png` (MPE is off by
  default, so dimmed); add `--set "MPE On=On"` to see it switched on.

## 8. Checking and trying a layout

- `python tools/build.py plugins/<Name>` validates every `GUI*.json` it finds: the structure, that each tab's
  `componentName` exists (locally or in an import), that imports and images exist, that parameter handles are
  in range, the on-screen size and which place the file is used for, the Program Edit height, actions the
  desktop ignores, Text labels that would be blank, and drop-downs or radio buttons with no `replacementStrings`. Problems in these files are warnings, because the standalone MPCs never read them.
- **Look at it**: `python tools/preview_ui.py plugins/<Name>` draws every skin file of the built plugin to
  `build/preview/`: each touch page, each GUI layout at its on-screen size (all tabs side by side, as the
  desktop places them), and `desktop-fallback.png` (the touch pages at 0.57) for any place that has no GUI
  file. It uses the real fonts, images and film strips, the parameters' default values and display text, and
  the MPC's visibility rules, and it prints what it finds wrong: blank labels, empty drop-downs, missing
  images, text too wide for its box, overlapping controls, controls outside the page, and views showing more
  than 30 parameters. It also draws **every state of every selector** (each tab, each "…" panel, one at a
  time) as `<file>@<selector>=<n>.png`, and prints "shows up to N of its M parameters at once, over V views":
  look at every picture, and keep N at about 24 or below (2.1). Options:
  `--set Sync=Off` (a choice by name, or any parameter as a 0..1 value) to see conditional controls,
  `--zoom 2` for Retina / the 200 % Scale setting, `--outline` to draw every control's bounds and problems in
  red, `--file GUI-Popout.json` for one file. Generic MPC widgets (generic knobs and sliders, meters,
  envelopes) are drawn as simple stand-ins; everything made of images is drawn as it is.
- Then try it in the MPC software: build with `--desktop`, install with `tools/mpc_local.py` (skill
  `mpc-plugin-local`, only when the user asks), open the plugin window and Program Edit. After changing a
  layout, reinstall and restart the MPC software if the change does not appear.
- Check: the window size at 100 %, the Scale menu at 200 % (images sharp), every control drags or clicks, the
  values update while the plugin plays, conditional controls appear and disappear with their switch, and (for
  instruments) the Program Edit panel fits the strip.

## 9. Checklist

- [ ] `pageData.version` 1, `componentDefinitions.version` 2, version 3 tabs with `componentName`,
      `initialSize` and `scale`; the key order of `ui-reference.md`.
- [ ] A structure planned first (2.2): at most about 24 parameters per view, 8 per section, every parameter
      within two clicks; the first view is the most used one.
- [ ] Plugin window: one file tab, designed at 2× with `scale` 0.5, under about 1200 × 750 on screen (fits a 13"
      1080p laptop with its toolbar).
- [ ] Text at 12 pt: font height 32 or more at 2× (`validate.py` warns below 16 px on screen); controls and
      pictures in proportion to it (`ui-design.md` section 3).
- [ ] Program Edit (instruments only, when worth it): 718 design pixels tall at 0.5.
- [ ] Navigation with selectors (tabs, "…", pages), no overlays, no Q-Link actions or focus rings; every value visible.
- [ ] Every Text label (title, headings) remapped to `Parameter 0`; `replacementStrings` for every choice and
      bool parameter shown, copied from `TUI.json`.
- [ ] A grid, three text sizes plus a title, sections as panels, the plugin's own colours (2.6).
- [ ] Images shared with the touch UI by file name; shared components in a small imported file.
- [ ] Files in `assets/` (with `ui.json`) or `skins/` (hand-written skins).
- [ ] `validate.py` clean, `preview_ui.py` reports no problems and the PNGs look right (also with `--set` for
      each conditional control and `--zoom 2`), and tried in the MPC software.
