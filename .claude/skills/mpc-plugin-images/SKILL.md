---
name: mpc-plugin-images
description: Create an instrument plugin's Sounds mode tile (soundsmode.png, 270x110, the plugin's tile in the MPC's 4x4 Sounds browser) and Track Edit icon (trackedit.png, 64x64, Main mode), in the plugin's own look, with tools/make_tile.py or by hand, and check them. Use when the user asks for a tile, thumbnail, icon, logo, artwork or "how it looks in Sounds mode / the browser", and offer it when finishing a new instrument.
---

# Sounds mode tile and Track Edit icon

Read `docs/plugin-images.md` first: it is the reference for what the MPC does with these images, the rules, and the design guidelines. This skill is the workflow.

Facts to keep in mind:
- **Instruments only.** Effects are never shown in Sounds mode and have no Track Edit button; tell the user so if they ask for an effect, and do not make images for one.
- Files: `plugins/<Name>/browser_images/soundsmode.png` (270 × 110) and `trackedit.png` (64 × 64). `tools/build.py` copies them to `Plugin Skins/browser_images/`. Exact lower-case names; `.png` (or `.jpg`, no transparency).
- A non-square tile is drawn **unscaled, filling the cell, with no name drawn over it**: the image must be exactly 270 × 110 and must contain the plugin name. A square image is drawn small beside the name (plainer; use only if the user wants that).
- The icon is drawn unscaled, centred in the 194 × 70 TRACK EDIT button, on the grey Main mode panel. Like the MPC's own icons it is 64 × 64, **a circle on a transparent background**, in the tile's colours and motif (not necessarily the same picture), bright or colourful enough not to merge into the grey, with a **white arrow pointing right** in the middle. The arrow gets a black outer glow only where the picture is light behind it. `make_tile.py` makes it from the tile's picture; in an art script use `skin_art.track_edit_icon(picture, path)`.
- **MPE instruments** (`"supportsMPE": true` in `plugin.json`, `enableMpe()` in the code): the MPC draws an opaque white **MPE** pill, 42 × 22, over the tile's top-right corner (x 218–260, y 10–32), on top of your image. Keep the name and anything important out of about x 214–264, y 6–36. `make_tile.py` detects an MPE project and does this itself (`--mpe` / `--no-mpe` to override), and its `--preview` grid shows the badge. If the project has MPE but `plugin.json` lacks the key, add `"supportsMPE": true` to it: without it the MPC shows no badge.

## 1. Understand the plugin's identity

Before drawing, collect:
- The name exactly as in `plugin.json` (and whether a shorter display form is wanted; the user decides).
- Its colour scheme: `ui.json` `kit` theme and `accent` (or the colours of a hand-written `skins/`), `style.background`, any page `background` art in `assets/`.
- Its main page: page 1 of `ui.json` (which controls, which look), and what part of it is most characteristic (a big filter knob, an envelope, a step grid, background artwork).
- Its character, from the README and the user's description: warm/analogue, digital/cold, playful, aggressive, vintage, cinematic, lo-fi... This drives colours, typeface and imagery.

If the user has their own artwork, logo or font, use it (and only material they have the rights to). Never imitate another company's product, logo or tile, including the MPC's built-in instruments.

## 2. Make a first version

Build once first (`python tools/build.py plugins/<Name>`) so the kit graphics are cached in `build/`, then:

```
python tools/make_tile.py plugins/<Name> --preview plugins/<Name>/build/tile-grid.png
```

It needs Pillow (`python3 -m pip install pillow`; ask before installing packages if the user has not agreed to it). It writes both images into `browser_images/` and a mock 4 × 4 Sounds grid. Default background: a close-up slice of UI page 1 in the plugin's kit colours with an accent glow; the name bold, centred, with a faint black glow; rounded corners. Alternatives: `--style gradient`, or `--background <picture>` with `--focus x,y` and `--zoom`. Tuning: `--name`, `--accent`, `--theme`, `--dim`, `--blur`, `--glow`, `--glow-radius`, `--text-colour`, `--font` (see `python tools/make_tile.py --help` and `docs/plugin-images.md`).

## 3. Look at it, judge it, improve it

Always open and look at `soundsmode.png`, `trackedit.png` and the grid preview (read the PNG files; view them enlarged as well as at real size). Judge against the guidelines, honestly:

- **Colourful and interesting?** Would it stand out among fifteen other tiles on a dark purple page? If it is grey or murky, raise the accent (`--accent`), lower `--dim`, or change the background.
- **Represents the plugin?** Is it recognisably from this plugin's page and colour scheme? Does it say what kind of instrument it is?
- **MPE badge clear?** For an MPE instrument, look at the preview: nothing important under the MPE pill in the top-right corner. The tool prints a WARNING if the name runs under it.
- **Name clear and big?** Centred, covering roughly 60–80 % of the tile (about 160–215 of the 270 px across; a short name as tall as fits, up to about 75 px), readable at real size, with a soft dark glow, not a hard outline. The tool prints the coverage; if it notes the name is small, suggest a shorter display name to the user.
- **Font with character?** Any font works if the name reads instantly at real size; a distinctive face that suits the plugin (script, stencil, retro, pixel, hand-lettered...) is encouraged over the default plain bold. Try `--font` with fonts the user has the right to use; avoid hairline weights and over-ornate faces.
- **Not busy?** One idea, calm area behind the text. If controls or detail fight the name, raise `--blur`/`--dim`, `--zoom` in, or use `--style gradient`.
- **Icon:** round (not a square or rounded square), obviously the tile's sibling (same colours, same motif), standing out from a dark grey background, white arrow clearly visible (black glow only if the picture is light behind it). Look at it on dark grey, at real size. The validator warns about a square, grey or arrowless icon; fix every such warning.

Try two or three variations (different style, accent, crop or font) when the first is not convincing, and show the user the best ones (the grid previews) to choose from. The tool's output is a solid default; when the plugin deserves more (a distinctive illustration, texture or lettering), compose the image yourself with Pillow in a short script under `build/` or the scratchpad: draw at 2× (540 × 220), keep the name centred and covering 60–80 % of the tile (for an MPE instrument, out of the badge's corner), with a blurred black copy behind it (radius 3–5 px, about 70 % opacity), round the corners by 4 px, scale down to exactly 270 × 110, save as PNG. Keep the icon in step with the tile: draw its picture in the same colours and motif (at 128 × 128 or more, filling the square), then pass it to `skin_art.track_edit_icon(picture, "plugins/<Name>/browser_images/trackedit.png")`, which cuts the circle and adds the arrow (`examples/Modal/art.py` and `examples/Orbit/art.py` do this).

## 4. Build and check

```
python tools/build.py plugins/<Name>
```

The build copies `browser_images/` and the validator reports the images (`OK browser_images/soundsmode.png: 270x110 Sounds mode tile`). Fix any WARN about names or sizes. Mention the images in the project README (what they show).

## 5. Tell the user

Show the tile (grid preview) and icon, say where they are, and how to see them on the MPC: after installing, press **Sounds** → Plugins view to find the tile; load the plugin on a track and the Main mode TRACK EDIT button shows the icon. If an older image is still shown after an update, restarting the MPC refreshes it. Do not install on an MPC unless the user asks (AGENTS.md rule).
