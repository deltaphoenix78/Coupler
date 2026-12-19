# Designing a plugin's UI

This guide covers how a plugin's screens should look and behave, on the MPC's touch screen and in the MPC
desktop software. The other UI guides cover how to write them:

- `ui-guide.md`: the touch UI from `ui.json`, plus the widget heuristics.
- `ui-reference.md`: the full skin format.
- `desktop-gui.md`: desktop layouts and `tools/gui_builder.py`.

Read this first when you design a new UI, or when someone describes a plugin and leaves the design to you.

The SDK's generators already follow these rules: `tools/gen_ui.py` for the touch UI, `tools/gui_builder.py`
for desktop layouts, and the UI kit. `tools/validate.py`, which every build runs, warns about the rules a
skin file can show: text too small, touch controls too small, and colours with too little contrast in
`ui.json`.

## 1. Decide what you are designing

Answer these before placing anything. If the request doesn't say, ask in one short message. If nobody is
there to ask, choose, and say what you chose.

1. **Surface.**
   - The MPC's touch screen: every plugin has one.
   - The desktop software: only when the plugin is built with `--desktop`.
   - Both: design the touch UI first, then adapt it to the desktop, never the other way round.
2. **Look.**
   - **MPC-like**: the SDK's UI kit in `mpc-red` or another theme, the MPC's dark greys and one accent. This is
     right for utilities and for plugins that should feel built in.
   - **Bespoke**: the plugin's own identity, such as a vintage synth panel or the showcase examples' artwork.
   - A bespoke look still obeys every rule in sections 2 and 3: screen size, touch targets, Q-Link blocks,
     text sizes and contrast. Only the look changes.
3. **Who uses it, and when.**
   - **Performing live**: big, glanceable, few choices.
   - **Shaping a sound**: denser and precise.
   - **Browsing** presets or modes: lists and clear names.
4. **What the hardware already does.** The Q-Link knobs, the data wheel, the cursor keys and the pads may
   already cover part of the job. The screen should complement them, not duplicate them.

## 2. The touch screen

### 2.1 Screens and frame

MPCs have a 7" or a 10" screen. Both are **1280 × 800 px**, so one layout serves both. Check designs at 7"
(about 216 pixels per inch), where everything is physically smallest.

| Region | Size | Notes |
| --- | --- | --- |
| Whole screen | 1280 × 800 | |
| A plugin page (tab) | **1280 × 628**, starting 110 px from the top | The MPC draws its header above and the function-key tabs below. In a skin file, `y = 0` is 110 px down the screen. |
| Overlay (knob editor, menu) | 1280 × 800 | Full screen. |
| Q-Link sidebar | roughly x ≥ 1025 | Can appear over the right edge. Keep important controls to the left of it. |

- Pages are the function keys along the bottom. Keep page names to about 8 characters.
- Every element has explicit pixel bounds. There is no automatic layout.
- Images are drawn at their own size and never scaled, so make every picture at exactly the size it is
  shown.
- A skin has at most 32 tabs, and 8 sub-tabs per function key.

### 2.2 Q-Links shape the layout

The 16 hardware knobs are a 4 × 4 grid and work in groups of four. Touching a control selects its group, and
a focus rectangle wraps the group on screen (`ui-guide.md`, "The screen").

- Lay out every page with parameter controls as **blocks of four**, each block one related set: a filter's
  cutoff, resonance, drive and key tracking, or an envelope's A, D, S and R.
- Use **one** orientation for the whole plugin: columns (the default) or rows. Never mix them.
- Don't split a set across two blocks. Fill a gap with an `empty` slot or a heading, not an unrelated control.
- Put the four controls people touch first at the top of page 1, as knobs or faders, not switches.

### 2.3 Touch targets and hands

- **Size.** **64 × 64 px** is the comfortable size: use it by default. At 7" that is about 7.5 mm.
  **48 × 48 px** is the absolute minimum, for dense secondary controls only. Never go below it, and never use
  it for main or frequently used controls.
- **Spacing.** Keep at least **8 px** between separate targets. Put anything destructive (reset, clear,
  randomise) further from common controls, or ask for confirmation.
- **Size by importance, not by parameter count.** A page of eight large controls beats 16 cramped ones. Move
  rarely used settings to a `MORE` page.
- **Hands cover the screen.** Show a control's value above or beside it, never only below the finger. Make the
  drag direction obvious: vertical for knobs, along the fader for faders.
- **Use the large editor for precision.** Double-tap or Enter opens a full-screen knob or menu overlay. Rely
  on it instead of making controls tiny.
- Avoid gestures that compete with the MPC itself: edge swipes, long multi-finger gestures.

What the SDK does:

- `gen_ui.py` lays every control out in a 278 × 107 slot.
- Its knobs are 90 px.
- Its switches take taps over 84 × 68.
- Segment buttons are at least 56 × 56, with 8 px between them.
- Faders are 48 px tall around the track.
- The MPE button and the MPE page's controls are at least 48 px each way.
- In a hand-written skin, give a small picture a larger invisible button over it (the kit's `hit_area.png`,
  `ui-reference.md` "Buttons with captions"). `validate.py` warns about any touch control smaller than
  48 × 48 that has no larger tap area over it.

### 2.4 Choosing widgets

Use the table in `ui-guide.md` ("Choosing knob, fader, switch or slider") and the same widget for the same
kind of job on every page. In short:

| Parameter | Widget |
| --- | --- |
| On/off | switch |
| A choice of 2 to 4 | segment buttons named with the choices |
| A choice of 5 or more | knob plus menu overlay (a double-tap lists every choice) |
| Tone and character (cutoff, resonance, drive, rate, depth, time, feedback) | knob |
| Centred on zero (pan, fine tune, signed amounts) | bipolar knob |
| Levels, mix, sends, envelope stages | fader (an envelope is four faders in one block) |
| Note names, divisions, ratios | knob plus menu (the text matters) |

Never use the generic slider in a themed UI.

### 2.5 Text

- Fonts: **Titillium Web** (the MPC's own) and **Roboto** are the only ones the MPC draws. Any other name
  silently becomes Titillium Web.
- **22 px is the floor** for anything someone must read at arm's length. The generated pages use:

| Role | Size and style |
| --- | --- |
| Value text | 30 px Regular, the text colour |
| Control name | 24 to 26 px, the muted colour |
| Section heading | 26 px SemiBold, upper case |
| Segment captions | 22 px |

- Put units in value text: `1.2 kHz`, `-6.0 dB`, `1/8T`. Short names beat graphics, and the screen is often
  seen at an angle.

### 2.6 Colour

When the plugin has no colours of its own, use the kit's palette (`ui-kit/`, `tools/make_ui_kit.py`):

| Role | ARGB | Use |
| --- | --- | --- |
| background | `ff1e1d1e` | page background |
| body | `ff2a2a2d` (light `ff3c3c40`, dark `ff171718`) | control bodies, panels |
| track | `ff434347` | slider and knob tracks |
| text | `ffffffff` | values, main text |
| muted | `ff9a9a9e` | control names, secondary text |
| accent (MPC red) | `ffd31145` (dark `ff8e1032`, glow `46d31145`) | value arcs, focus, selection |

- **One accent per plugin.**
- **Contrast.** Text needs at least **4.5:1** against what is behind it, and graphics that carry meaning (an
  arc, a selected segment, a lamp) at least **3:1**. Check the muted colour and the accent against the
  background and the panels.
  - The MPC red accent is about 3.2:1 on the kit's background: fine for arcs and selections, too dark for
    text. Don't write text in a dark accent.
  - `gen_ui.py` warns when a `ui.json` `"style"` colour for text or names has less than 4.5:1 against its
    background.
  - `gui_builder.py` draws headings in the accent only when the accent passes, otherwise in the text colour.
- **Never rely on colour alone.** Pair it with position, shape or text, because the screen is small and seen
  at an angle.
- Skin files write colours as `AARRGGBB`, alpha first.

## 3. The desktop software

The desktop software shows a plugin in a window, used with a mouse and keyboard. `desktop-gui.md` explains
the files and the structure (pages, tabs, "…" panels). These are the design rules.

### 3.1 One fixed frame that scales

A desktop layout is a **fixed-size frame**. Nothing reflows, and there are no window sizes to design for.
The whole layout scales as one with the window's Scale menu (50 % to 200 %).

- Design one frame. No responsive variants, no resize rules.
- **It must fit comfortably on a 13" 1920 × 1080 laptop at 100 %**, with the host's toolbar and the operating
  system's menus included. Keep the plugin window under about **1200 × 750 on screen**, and leave room rather
  than filling the screen.

### 3.2 Size everything from the text

- **Design body text at 12 pt: 16 px on screen at 100 %.** The point is that a user on a small screen can
  scale a large window to 80 % and still read it: 12 pt at 80 % is about 13 px, the floor.
- **Never set desktop text smaller.** Titles can be larger.
- **Proportion controls, spacing and pictures to that text.** Don't pick control sizes first and fit the text
  afterwards.

### 3.3 Drawn at 2×, shown at half size

Desktop layouts are written at **2×** with `"scale": 0.5`, so their pictures stay sharp on Retina and other
high-density screens.

- Plan at 1× (on-screen size).
- Make every picture at 2×: knob film strips, buttons, backgrounds.
- Write every size, position and font height in the file at 2×. 12 pt text is a font height of **32**.
- When you describe a layout, give both sizes, for example "knob 60 × 60 (120 × 120 at 2×)".

At 2×, `gui_builder.py` uses these sizes:

| Item | Size at 2× (on screen) |
| --- | --- |
| Text: names, values, captions, headings (`L.TEXT`) | 32 (16 px) |
| Title (`L.TITLE`) | 48 (24 px) |
| A line of text (`L.ROW`) | 44 tall |
| Knob, in a knob cell | 120 (60 px), cell 200 × 224 |
| Small knob (`small_knob_cell`) | 72 (36 px), cell 150 × 176 |
| Large knob (`large_knob_cell`) | 150 (75 px) |
| Faders | 280 × 48 horizontal, 48 × 200 vertical |
| Switch | 80 × 40 |
| Segments, drop-downs, tabs | 56 tall |
| "…" button | 64 × 44 |
| Panel content | starts 80 below the panel's top (`L.PANEL_TOP`) |

The builder draws the kit pictures at exactly these sizes, in the plugin's kit colours, next to the layout
file. `validate.py` warns about any text smaller than 16 px on screen.

**Without a desktop layout**, the desktop shows the touch pages at 0.57 of their size, where text drawn
22 to 30 px high on the MPC comes out at 13 to 17 px. That is fine for trying a plugin. A plugin that people
will use in the desktop software should have its own layout (`desktop-gui.md` section 6).

### 3.4 Mouse and keyboard

- Targets can be smaller than on touch, but proportion them to the 12 pt text. Where a screen is shared with
  the hardware, keep touch-sized spacing.
- Write names in full where they fit. A scripted layout has no hover text for names: `GuiKnob`'s
  `showsTooltip` only shows the value while dragging. So use abbreviations only where they are conventional
  (ATT, DEC, SUS, REL; LFO; FX), and keep the full name in the touch UI and in the parameter's own name.
- Knobs drag up and down and faders along their length. Drop-downs and segments make choices visible
  without an overlay.

### 3.5 Same content, adapted

Keep the touch UI's groups (the same sets of controls together), names and value formats in the desktop
layout, so people recognise the plugin. Change the density and the navigation (`desktop-gui.md` section 2),
not the meaning.

## 4. Principles

These come from general interface design (Material Design among others), adapted to a dark, dense,
hardware-led instrument.

- **An 8 px grid.** Align to multiples of 8, or 4 for fine detail.
- **Hierarchy.**
  - One main action or control per page, emphasised by size, position or the accent.
  - Secondary controls are quieter.
  - Destructive actions are set apart and confirmed.
- **Depth in a dark UI.** Show depth with lighter surfaces, not shadows: background, then panel, then a
  lighter surface for overlays and selected items.
- **States.** Every control has a resting, a pressed or selected, a focused and a disabled look, plus hover
  on the desktop. The focused look matters more than usual, because MPC users move between controls with the
  cursor keys and the data wheel. What the format gives you:
  - Focus: the touch UI's focus rings (`Focus` widget; the generator adds one to every control).
  - Pressed or selected: on and off images for buttons and segments.
  - Disabled: hiding with `IndexedEnabling`, or a translucent cover over a switched-off section
    (`desktop-gui.md` 2.3).
- **Feedback.** Every touch or click gets an immediate visual response, and values update while dragging.
  The MPC does this for every widget.
- **Motion.** Keep it short and useful. No decorative motion on the hardware. An animated film strip
  (`ui-guide.md`, "Pictures on a page") should show something real, such as a texture that follows the
  sound's character, not just decoration.
- **Progressive disclosure.** Show the essentials. Put the rest behind a `MORE` page, a sub-page, a tab or
  a "…" panel, instead of shrinking everything to fit.
- **Consistency.** The same pattern for the same job everywhere.

## 5. Working from a short description

Most plugins start as one sentence ("a tape delay with wow and flutter"). Turn it into a UI like this:

1. **Restate the brief** in three lines: who plays it, in what moment, to do what. List what you assume.
2. **Inventory the parameters**: each one's kind (continuous, centred on zero, on/off, a choice of *n*) and how
   important it is (main, secondary, rare).
3. **Group them** by signal flow or task into sets of four.
4. **Choose** the surfaces and the look (section 1).
5. **Consider two or three layouts that differ in structure**, not just styling: one dense page against two
   focused ones, columns against rows. Pick one and say why in a line.
6. **Build it at real size, with real names and realistic values**, never placeholder text: `ui.json` for the
   touch UI, `gui_layout.py` for the desktop. Look at it with `tools/preview_ui.py`.
7. **Check it** against section 6, and tell the user any assumptions they should confirm.

When the design is handed to someone else to build (a designer's mockup, or a spec for a hand-written skin),
include:

- frame size; grid and slot bounds
- fonts and sizes
- colours as `AARRGGBB`
- every picture with its pixel size, its scale (1× or 2×) and its frame count
- each parameter and its control
- the Q-Link groups
- the states

## 6. Checklist

- [ ] Surfaces, look and audience decided; assumptions listed.
- [ ] Touch: content fits 1280 × 628; nothing important under the Q-Link sidebar (x ≥ about 1025).
- [ ] Parameter controls in blocks of four, one related set each, in one orientation for the whole plugin.
- [ ] Touch targets 64 px (48 px only for secondary controls) with at least 8 px between them; values not
      hidden under the finger.
- [ ] Touch text at least 22 px; units in values; page names about 8 characters or fewer.
- [ ] Desktop: one fixed frame that fits a 13" 1080p screen with its toolbar (under about 1200 × 750 on
      screen); text at least 12 pt (font height 32 at 2×) with controls proportioned to it; still readable at
      80 %.
- [ ] Contrast at least 4.5:1 for text and 3:1 for graphics that carry meaning; colour never the only signal;
      one accent.
- [ ] Every control has resting, pressed or selected, focused and disabled states.
- [ ] The same widget for the same job throughout; kit widgets, no generic sliders; Titillium Web or Roboto.
- [ ] Pictures made at the size they are shown (desktop: at 2× for `scale` 0.5).
- [ ] `validate.py` shows no design warnings, and the `preview_ui.py` pictures look right.
