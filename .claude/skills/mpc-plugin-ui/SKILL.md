---
name: mpc-plugin-ui
description: Design or change an MPC plugin's touch-screen UI and hardware knob (Q-Link) mapping, via the simple ui.json layout (film-strip knobs, faders and switches from the SDK's UI kit) or the full Plugin Skins JSON format (TUI.json, Q-Links.json). Also the MPC desktop software's own layouts (GUI.json, GUI-Popout.json, GUI-ProgramEdit.json) for its plugin window and Program Edit panel. Use when the user wants pages, knobs, faders, switches, layout, labels, themes, conditional controls, images or custom skins for their plugin, or a better-looking plugin window or Program Edit panel in the MPC desktop software.
---

# Plugin UI on the MPC

The MPC draws plugin UIs from JSON skins in `Plugin Skins/`. Two ways to produce them. Use A unless the user asks for something it cannot do.

**MPC Sample**: it ignores skins and `ui.json`. It loads effects only, and an effect's only UI there is 6 Knob FX parameters: `knobs` (knobs 1–3) and `shiftKnobs` (knobs 1–3 with SHIFT held) in `plugin.json`, each `{"parameter": <0-based index>, "label": "<about 8 chars>"}`, plus `shortName` (≤ 12 chars) for the list. See `docs/knob-fx.md`.

**Design rules: `docs/ui-design.md`.** Read it before designing a new UI or when the user leaves the design to you (decide surface, look and audience; inventory the parameters; group them in fours; consider two or three structures; build at real size). The rules that decide most layouts:
- Touch: targets 64 × 64 px by default, 48 × 48 the absolute minimum (secondary controls only), 8 px between them; values above or beside a control, never only under the finger; text at least 22 px.
- Desktop: text at 12 pt, a font height of 32 at 2× (16 px on screen), never smaller, so the window stays readable scaled to 80 %; controls in proportion to the text; one fixed frame that fits a 13" 1080p laptop (under about 1200 × 750 on screen).
- Text at least 4.5:1 contrast against its background, meaningful graphics 3:1; a dark accent such as MPC red is for arcs and selections, not text; never colour alone; one accent.
- Every control has resting, pressed or selected, focused and disabled states; same widget for the same job.
`validate.py` (run by every build) warns about small text, small touch controls and low-contrast `ui.json` colours: treat those warnings as bugs.

**Always look at what you made.** After every UI change and build, run `python tools/preview_ui.py plugins/<Name>` and **open the PNGs it writes to `plugins/<Name>/build/preview/`** (read the image files): one per touch page, one per desktop layout, and `desktop-fallback.png`. Fix every WARN it prints (blank labels, empty drop-downs, missing images, text too wide, overlaps, controls outside the page), and look for what a tool cannot judge: alignment, spacing, hierarchy, colours. For conditional controls preview each state (`--set "Sync=Off"`); for desktop layouts also `--zoom 2`; `--outline` shows every control's bounds. Show the user the preview PNG paths when you hand over a UI. It needs Pillow (`python3 -m pip install pillow`; ask before installing packages if the user has not agreed to it).

## A. The simple way: `ui.json` with the UI kit (default)

Edit `plugins/<Name>/ui.json`; `tools/build.py` turns it into the skin files. Full format: `docs/ui-guide.md`; schema: `schemas/ui.schema.json`. **Never use the generic `slider` in a themed UI. Every parameter you show gets a kit widget (`knob`, `fader` or `switch`).** A bare parameter name in `controls` and `"widget": "slider"` both give the MPC's plain generic bar, which looks out of place beside film-strip knobs; there is no case that needs it (long choice lists use `knob` with `"overlay": "menu"`). The kit graphics live in `ui-kit/` (look at `ui-kit/preview.png`; `ui-kit/README.md` explains them).

```json
{ "kit": "mpc-red",
  "pages": [ { "name": "FILTER", "controls": [
      { "param": "Cutoff",  "widget": "knob" },
      { "param": "Reso",    "widget": "knob" },
      { "param": "Mode",    "widget": "switch" },
      { "param": "Env Amt", "widget": "knob", "polarity": "bipolar" },
      { "param": "Attack",  "widget": "fader" }, { "param": "Decay", "widget": "fader" },
      { "param": "Sustain", "widget": "fader" }, { "param": "Release", "widget": "fader" },
      { "param": "Shape",   "widget": "knob", "overlay": "menu" },
      { "param": "Rate",    "widget": "knob", "visibleWhen": { "param": "Sync", "choice": "Off" } },
      "empty", { "widget": "text", "text": "Modulation" } ] } ] }
```

- Controls are parameter **names** exactly as declared in code (not ids). `build/params.json` lists them after a native build.
- **Do not cram pages.** A page is one task (the oscillators, the filter, an envelope, the effects); 8–12 controls is typical, 16 the maximum, and an empty slot is better than an unrelated control. When a page would need more, split it into two pages by task, and put rarely used settings on a `MORE` page. Users must find a control by knowing which page it belongs to.
- ≤ 16 controls per page, reading order into a 4 × 4 grid that matches the 16 hardware knobs. The MPC itself does not require a grid (hand-written skins place controls freely), but the knobs work in **groups of four** and the focus rectangle wraps a group, so arrange controls as blocks of four in ONE orientation (see "Q-Link groups" below). Each block should be one coherent set, so the interface looks intentionally aligned; page names ≤ 8 characters; ≤ 32 pages.
- Widgets: `knob`, `fader`, `switch` (kit), `text`, `empty`; `slider` (generic bar) exists only for a plugin with no kit widgets at all, so do not use it. `polarity` (`auto` / `unipolar` / `bipolar`) on knobs and faders. `overlay: "menu"` for long choice lists. `visibleWhen` shows a control only for a given choice/bool value.
- `kit`: `mpc-red` (default), `amber`, `cyan`, `lime`, `violet`, `mono`, or `{ "theme": "...", "accent": "AARRGGBB" }`. One theme per plugin. The build renders it (cached in `build/`) and copies only the PNGs the layout uses.
- `switch` needs a bool or a choice parameter with ≤ 4 choices; the generator fails with a hint otherwise.
- Bool and choice parameters automatically get discrete steps and labels.

### Which widget (apply these, in order)

1. **Bool → `switch`.** Choice with 2–4 options → `switch` (captioned segments). Choice with 5+ → `knob` + `"overlay": "menu"` (themed; double-tap lists every choice).
2. **Levels, mix, dry/wet, sends, envelope stages → `fader`.** Put A, D, S, R as four faders in one row or one column.
3. **Anything centred on zero (pan, tune, pitch offset, signed mod amounts) → `knob`, bipolar.** Auto-detection catches centre-zero defaults; set `"polarity": "bipolar"` when the range is signed but the default is not zero.
4. **Every other continuous parameter (cutoff, resonance, drive, time, feedback, rate, depth, width) → `knob`.**
5. Value text is the point (note names, divisions, ratios) or the list is long → still `knob` + `"overlay": "menu"`, never `slider`.
6. **Design in blocks of four.** One related set per group of four in the plugin's `qlinkGroups` orientation (envelope ADSR, filter cutoff/resonance/drive/tracking, delay time/feedback/tone/mix); never split a set across two blocks; use `empty` or a `text` heading rather than a stray control to complete a block. The orientation is per plugin, never per page or mixed (see below).
7. Same role, same widget on every page. Top row of page 1 = the four controls touched first, knobs or faders, never switches. Group by signal flow; keep a section's mode switch beside the knobs it affects. Rarely used settings go on a `MORE` page; leave them out of the UI if they are rarely touched (still saved and automatable).
8. Theme: `mpc-red` unless the plugin has a character (`amber` drums/analogue, `cyan` delay/reverb/digital, `lime`/`violet` playful, `mono` utilities) or the user names a colour (`accent`).

**Q-Link groups and their rectangles.** The 16 knobs work in groups of four, and the MPC draws a rectangle around the active group. `ui.json` has ONE group orientation for the whole plugin, `"qlinkGroups"`: `"columns"` (default: a group is a column of four slots, i.e. controls *n*, *n*+4, *n*+8, *n*+12 in reading order, matching the hardware knob columns) or `"rows"` (a group is a row: four consecutive controls). Pick the orientation first, then design every related set (envelope, filter, delay) as exactly one group in THAT orientation, so the rectangle encloses one coherent set. Never mix orientations (a set laid out as a row under `"columns"` is sliced by four column rectangles). The generator sizes each rectangle to enclose its group's slots with an equal gap on every side, so a rectangle cannot cut into a control; `validate.py` warns ("cuts through", "runs off", "sits unevenly") if one does, which is mainly a risk in hand-written skins and with `background` artwork: keep art out of the gaps between groups, or aligned to them.

Regenerate by rebuilding (`python tools/build.py plugins/<Name>`), or run the generator alone for a quick check:
`python tools/gen_ui.py --params plugins/<Name>/build/params.json --ui plugins/<Name>/ui.json --out "plugins/<Name>/build/<Manufacturer> - VST - <Name>/Plugin Skins" --kit-cache plugins/<Name>/build`. Read its output: **a `WARNING` about generic sliders is a defect: change every control it lists to the widget it suggests and rebuild until it is gone** (the build shows it too). Read its NOTE lines (bipolar auto-detection) and fix any ERROR (it names the control and the allowed values).

### MPE instruments: the MPE settings page

A plugin that calls `enableMpe()` gets its MPE settings UI generated; never lay it out by hand and never put `MPE ...` parameters on your own pages. The convention (the same names, grouping and layout as the MPC's own MPE synths): an **MPE** button (with a lamp lit while MPE is on) at the top right of the first page opens one sub-page of that page's function key, **MPE**, laid out like the desktop pop-up: Back and title; **MIDI Settings** (MPE On and Param Lock in its heading row, the lock keeping both; Lower Zone / Upper Zone boxed on the left, Channels and Bend Range +/- on the right); **MPE Performance** (Param Lock; Press and Slide side by side, each on/off plus Dest. and Depth when the plugin offers destinations; with an arpeggiator one row each for Press, Slide, Arp Press, Arp Slide, then Arp Bend to Octave). Sections dim while switched off. Only move it, with `"mpe": {"page": "<name>"}` or `"mpe": {"button": {"x": .., "y": ..}}` in `ui.json` (`docs/ui-guide.md` "MPE settings page"); keep the button clear of the control grid. A hand-written skin (`skins/`) gets the same page added by the build, as the next sub-page of its host page; place it and match its colours with an optional `mpe_ui.json` (`{"page": .., "button": {"x": .., "y": ..}, "kit": {"theme": .., "accent": ..}}`) beside `plugin.json`, put the button where the skin's art leaves room, and never draw the MPE page into the skin yourself. In a desktop layout made with `gui_builder.py`, add the same settings as a pop-up with `L.mpe_button(x, y)` in the header and `L.mpe_popup(W, H)` as the LAST child (`docs/desktop-gui.md` 7.3; `examples/SimpleSynth/gui_layout.py`). Preview the MPE page with `--set "MPE On=On"` and Off, and check `TUI-*-MPE.png` and `GUI-Popout@mpe=1.png`.

## B. Full control: hand-written skins

Create `plugins/<Name>/skins/` containing `TUI.json`, `Q-Links.json` and any images; the build copies it verbatim and does not run the generator. Start from the generated files in `build/<folder>/Plugin Skins/` (they already contain the kit PNGs and the component definitions for knobs, faders, toggles and segments) and edit. `python tools/make_ui_kit.py --out plugins/<Name>/skins --theme cyan` renders a full kit there, including vertical faders, small knobs and LED buttons that `ui.json` does not use; `ui-kit/README.md` gives the TUI.json snippet for each. The complete format, every widget and every key, is in `docs/ui-reference.md`; read the relevant sections before editing. Critical facts:
- Every object has an integer `version` the MPC checks; wrong versions or a missing key make the **whole file fail**, and the plugin then shows no tabs at all.
- `"Parameter N"` handles are 0-based parameter indices; `Q-Links.json` `Tab`/`SubTab` are 1-based; knob values are 0-based indices or -1.
- Overlay widgets need the documented duplicate `version` keys; do not "fix" them.
- Button images and Regular `Image` pictures are drawn at their native pixel size, never scaled (only a FilmStrip `Image` frame is stretched to its bounds): size the entry bounds to the asset. On the desktop a mismatched button image looks cut off and jumps when clicked; `validate.py` warns.
- Every entry, a `Label` or `Image` too, takes the taps and clicks in its rectangle, and later entries sit on top. So a caption or lamp placed AFTER its button makes the button dead under it. Put the caption before its button (the button drawn over it, with art that is transparent where the caption shows), or draw button, caption, then an invisible button over both (same binding, `"onImage": "hit_area.png"`, `"offImage": "hit_area.png"`: the kit's transparent picture; never `""`, which the touch screen draws as an outlined box with the button's name). Both work on the touch screen and in the desktop software; `validate.py` warns about captions over buttons, and that warning is a bug to fix.
- Tab area is 1280 × 628; overlays 1280 × 800; fonts Titillium Web / Roboto only; images PNG/JPEG relative to the file; colours `AARRGGBB`.
- Run `python tools/validate.py plugins/<Name>` after editing; it checks versions, indices, image presence and JSON validity.

## C. The MPC desktop software: GUI layouts (plugin window, Program Edit)

Only for plugins built with `--desktop`. Read `docs/desktop-gui.md` (section 2 before anything else) and build the layout with `tools/gui_builder.py`, following `examples/SimpleSynth/gui_layout.py`.

**Structure before pixels. Never make a sea of knobs.** The commonest failure is every parameter on one canvas, nicely grouped and unusable. A good layout shows a *subset* of the parameters at a time and lets the user move between subsets:
- **At most about 24 parameters in a view** (what is visible without clicking a tab or "…"; 30 is the ceiling `preview_ui.py` warns at), **at most 8 controls per section**, **every parameter within two clicks**, **the first view = what people touch first**; 2–5 tabs per strip, 2–5 pages.
- **Plan first** (`docs/desktop-gui.md` 2.2): rank each parameter primary / secondary / rare, group by task and signal flow, find repeats (two oscillators, envelopes, LFOs = one tabbed section of a reusable component), then choose the content model by size: ≤ 12 parameters one canvas; 13–30 sections with tabbed sections and "…" detail panels; 30–80 tabs and detail panels everywhere or 2–3 pages; 80+ pages (MAIN front panel of 8–12 macros / EDIT / FX …) in an always-visible header.
- **Patterns** (2.3; builder function in brackets): pages and tabbed sections (`tabs` + `group(..., when=L.on_tab(id, i))`), "…" detail panel swapping primary for secondary controls in place (`more_button`), content that follows a mode, e.g. Division instead of Rate when Sync is on (`when=L.when(param, choice)`), reusable sections with named handles (`define` / `use`), a dimming overlay for switched-off sections, a front panel. They all work by a UI-only selector `Local/<n>/<id>` (not saved, not automatable, starts at 0) set by `GuiButton`s and `IndexedEnabling/<i>/<n>/Local/<n>/<id>` on the content.
- Own artwork without hand-writing JSON: `save(..., background_image=)`, `tabs(..., on_image=, off_image=, vertical=True)`, `more_button(..., on_image=, off_image=)`, `segmented(..., columns=)` for a stacked or grid picker, `large_knob_cell` or `add_strip()` for bigger dials (`docs/desktop-gui.md` 7).
- Never leave parameters out to make a page fit: give each a place on a detail panel, tab or page.
- **A group takes every click inside its rectangle** (2.3), and later entries sit on top: a tab's content group placed after its tab or "…" buttons must not overlap them, or they go dead. Start the group below the buttons, place the buttons after it, or set `"ignoreMousePresses": true` in its definition. The validator and `preview_ui.py` flag covered controls; treat that as a bug.

Facts that decide the rest:
- Files: `GUI-Popout.json` (plugin window), `GUI-ProgramEdit.json` (Program Edit panel, **instruments only**), `GUI.json` (fallback for both). Without them the desktop shows `TUI.json` at **0.57** with **all touch pages side by side** in a strip. Standalone MPCs never read GUI files.
- Mouse, not finger: edit in place, values always visible, `GuiComboBox` for long choices, `segmented` for 2–5; no overlays (only `"menu overlay"` works), no Q-Link actions, rectangles or focus rings. The file has **one tab**: navigation is built from selectors, not file tabs. **Custom size** for the content (aim ≤ 1200 × 750 on screen); **design at 2× with `"scale": 0.5`**.
- Program Edit panel: about **359 px tall on screen** (`"0 0 <w> 718"` at 0.5): a front panel of about 12 controls (at most 16). Without one the panel shows the touch pages at 0.57, where their text is under 12 pt: make one for an instrument people will use in the desktop software; never for effects. Example: `examples/SimpleSynth/assets/GUI-ProgramEdit.json`.
- **Two silent failures** (the control draws empty, no error; the builder avoids both, the validator warns): every Label needs a valid handle, even a `Text` heading (remap `Data` -> `Parameter 0`); each GUI file needs its own `replacementStrings` for every choice and bool parameter it shows.
- **Size from the text**: the builder's sizes are built on `L.TEXT` (32 at 2× = 12 pt): use `L.TEXT`, `L.TITLE`, `L.ROW`, `L.PANEL_TOP` and the standard cells (knob cell 200 × 224 with a 120 px knob) rather than smaller numbers; `kit_strip()` makes a kit knob at another size.
- **Look finished** (`docs/desktop-gui.md` 2.6): one grid; title + at most three text sizes, none under 32 at 2×; names in a muted grey, values in bright text, the accent for the selected tab or segment and for headings only when it reads as text (the builder checks); each section a lighter panel with heading and rule; the kit's background and accent.
- Files go in `plugins/<Name>/assets/` (with `ui.json`) or `skins/` (hand-written). `gui_builder.py`'s `save()` draws the kit pictures it places (knobs, faders, switches, tabs, "…", MPE pieces) into `assets/` at their size; after changing a layout delete the ones it no longer names.
- **Check every view**: `python tools/preview_ui.py plugins/<Name>` draws each tab and "…" state (`GUI-Popout@osc=1.png` …) and prints "shows up to N of its M parameters at once": open every picture, fix every WARN, and if N is above about 24, restructure. Then the validator's selector, binding and size checks must be clean. Install in the MPC software (`mpc-plugin-local`) only when the user says so.

When a plugin is built with `--desktop`, offer a desktop layout (the touch fallback's text is under 12 pt), and always when it has more than one touch page or the user mentions the desktop window looking small or cramped (plugin window, and for instruments say whether a Program Edit layout is worth it and why).

An instrument's **Sounds mode tile and Track Edit icon** (`browser_images/soundsmode.png`, `trackedit.png`) are not part of the skin: use the `mpc-plugin-images` skill. Keep them in the same colours as the UI; if you change the theme or accent, offer to regenerate them.

Own knob artwork instead of the kit: `python tools/make_knob.py plugins/<Name>/assets/knob.png --frames 127 --size 90` then `"knobImage": "knob.png"` in `ui.json` (files in `assets/` are copied into `Plugin Skins/`).
