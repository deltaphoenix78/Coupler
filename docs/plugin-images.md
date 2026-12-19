# Plugin images: Sounds mode tile and Track Edit icon

Besides its edit screen (`TUI.json`), an instrument plugin can give the MPC two small pictures, which the MPC shows in places that have nothing to do with the plugin's own screen:

| Image | File | Size | Where the MPC shows it |
| --- | --- | --- | --- |
| **Sounds mode tile** | `soundsmode.png` (or `.jpg`) | 270 × 110 | The plugin's tile in the 4 × 4 grid of plugins in **Sounds** mode |
| **Track Edit icon** | `trackedit.png` (or `.jpg`) | 64 × 64 | The **TRACK EDIT** button on the Main mode panel of a plugin track |

Both are optional. Without them the MPC still lists and uses the plugin: Sounds mode shows a plain grey tile with the plugin name, and the Track Edit button shows the MPC's generic plugin icon. With them your plugin looks like a finished product next to the MPC's own instruments, which all have both.

They are shown for **instruments only**. Effects are not listed in Sounds mode and have no plugin track, so the MPC never looks for an effect's images; in the effect lists (FX Select, Input FX, Knob FX on the MPC Sample) every external plugin gets the same "External plugin" icon, which a plugin cannot change.

> These facts come from reading the MPC firmware source (MPC OS 3.10.x and later, with External Plugin Support on). They have not yet been confirmed on every model; if an image does not appear, see [Troubleshooting](#troubleshooting) below.

## Where the files go

In the built plugin folder:

```
<Manufacturer> - VST - <Name>/
  plugin.json
  version.xml
  VST/...
  Plugin Skins/
    TUI.json
    Q-Links.json
    browser_images/
      soundsmode.png     Sounds mode tile, 270 x 110
      trackedit.png      Track Edit icon, 64 x 64
```

In a plugin project, put them in `plugins/<Name>/browser_images/`. `tools/build.py` copies that folder into `Plugin Skins/browser_images/` on every build, whether the skins are generated from `ui.json`, hand-written in `skins/`, or absent (`--no-ui`: the MPC then shows its generic parameter screen, and still uses the images). `tools/validate.py` checks the names and sizes.

Rules the MPC applies (it does no more than this, so follow them exactly):

- The folder is `browser_images`, inside `Plugin Skins`, in lower case.
- The names are exactly `soundsmode` and `trackedit`, lower case, with the extension `.png` or `.jpg` (not `.jpeg`). The MPC's file system is case-sensitive: `SoundsMode.PNG` is not found.
- If both a `.png` and a `.jpg` exist, the `.png` is used.
- The MPC finds `Plugin Skins` by the plugin's manufacturer and name, exactly as for the skins, so the names in `plugin.json`, the code and the folder must agree (they already must, for the UI).
- Use PNG for anything with transparency (rounded corners, a round icon). JPEG has no transparency; use it only for a photographic tile with square corners.

## The Sounds mode tile

### What Sounds mode is

The **Sounds** button opens a browser for choosing the sound on the current track. Its **Plugins** view lists every installed instrument plugin as a tile, 16 to a page in a 4 × 4 grid: the MPC's own instruments, then external plugins (in a group called "External Plugins"). Tapping a tile opens the plugin's presets; the user picks one and the track plays it. The tile is the first thing a user sees of your plugin, beside instruments made by professional designers, and the thing they look for when they want it again.

### How the MPC draws the tile

The grid cells are 270 × 110 pixels, sized for the MPC's own tiles. When the plugin list is built, the MPC looks for `browser_images/soundsmode.png`, then `browser_images/soundsmode.jpg`. Then:

- **An image that is not square** fills the tile. It is drawn at its own size from the top-left corner, **not scaled**, and **the plugin name is not drawn over it**. So the image must be exactly 270 × 110, and must contain the plugin name itself. A larger image is cropped; a smaller one leaves part of the cell empty.
- **A square image** (any size) is scaled to fit the right half of the tile, and the plugin name is drawn as text on the left: the MPC's standard grey tile with a picture beside the name. This suits a logo or emblem, but is plainer than a full tile.
- **No image** gives the standard grey tile with the plugin name in the middle.

The MPC's own tiles have rounded corners with a radius of about 4 pixels (transparent outside the curve), so a full tile with square corners looks slightly out of place among them.

**MPE instruments get a badge over the tile.** When the plugin's `plugin.json` says `"supportsMPE": true`
(`mpe.md`), the MPC draws an opaque white **MPE** pill, 42 × 22 pixels, over the top-right corner of the tile,
10 pixels in from the top and right edges: x 218–260, y 10–32. It covers whatever is there, on your own image as
on the plain tile. On an MPE instrument's tile keep the name and anything important out of that corner, with a
few pixels to spare (about x 214–264, y 6–36). `tools/make_tile.py` does this by itself for an MPE project, and
draws the badge in its `--preview` grid so you see the tile as the MPC shows it.

### Designing a good tile

The tile is a small poster for the plugin. It sits in a 4 × 4 grid among fifteen others, on a dark purple background, on a screen that is often seen from an arm's length away and at an angle. It has to be recognisable at a glance and say something about the plugin's character.

- **Colourful and interesting.** A rich, saturated colour field or a lively picture, not grey on grey. The MPC's own tiles are each a different strong colour; a dull tile disappears in the grid.
- **Represent the plugin.** Base it on the plugin's own look: usually a part of its main page (a knob, the envelope, the oscillator display, the background artwork), shown close up, in the plugin's own colour scheme (the `ui.json` kit theme and accent, or the colours of its hand-written skin). The tile, the Track Edit icon and the plugin's screen should look like one product.
- **The name, big, bold and centred.** The plugin name is the most important thing on the tile. Centre it both ways and make it big: as a guide, the name should cover **60–80 % of the tile**, spanning about 160–215 of the 270 pixels across (a short name is limited by the height instead: up to about 75 of the 110 pixels, leaving room for the glow). Write it as it is spelled in `plugin.json` (style, such as all capitals, is fine).
- **Any font, as long as it is readable.** The typeface is free: a heavy sans, a script, a stencil, a pixel or retro display face, hand lettering. A distinctive style that suits the plugin's character is encouraged, since it is what makes the tile memorable among the others. The only test is that the name reads instantly at real size on the MPC screen; avoid thin hairline weights and very ornate faces that blur at 110 pixels high.
- **A faint black glow around the name.** A soft, dark halo (a blurred black copy of the text behind it, 3–5 pixels, fairly transparent) keeps white text readable on any background without a hard outline. Most of the MPC's own tiles do this.
- **Not too busy.** One idea, a few large shapes, plenty of calm area behind the name. Fine detail, small text, thin lines and many small controls turn to noise at this size. Soften or darken the background behind the text rather than letting it compete. If in doubt, take things away.
- **Convey personality.** Warm and analogue, cold and digital, playful, aggressive, vintage, cinematic: the colours, typeface and imagery should say which, so a user scanning the grid knows what kind of instrument it is before reading the name.
- **Check it in the grid.** Always look at the tile among others at its real size (`tools/make_tile.py --preview` draws a mock grid), not only enlarged on its own.
- **Your own material only.** Use artwork, photos and fonts you have the rights to use, and do not copy the look, logo or name of another company's product, including Akai Professional's and AIR Music Technology's own instruments.

### Technical checklist

- PNG, 270 × 110 pixels, RGBA, corners rounded with a 4 pixel radius (transparent outside).
- Plugin name included in the image, centred, covering 60–80 % of the tile, in any readable font, with a soft dark glow.
- Under 100 KB (a tile like this is usually 20–60 KB).
- No important detail within 4 pixels of the edges (the corners are cut).
- MPE instrument: nothing important in the top-right corner, about x 214–264, y 6–36, where the MPC draws its MPE
  badge.

## The Track Edit icon

### Where it appears

In Main mode, when the current track plays a plugin, the panel at the top shows the plugin and preset menus and a **TRACK EDIT** button, which jumps to the plugin's edit screen. The button shows a picture of the plugin with an arrow. The MPC looks for `browser_images/trackedit.png`, then `trackedit.jpg`; with neither it uses its generic plugin icon.

### How the MPC draws it

The image is centred in the button, which is 194 × 70 pixels, and **not scaled**; anything larger than the button is cut off. The panel behind it is a neutral dark grey.

The MPC's own icons, and those of most plugins made for the MPC so far, all follow one pattern: 64 × 64, a **circle on a transparent background**, filled with a picture that matches the instrument's Sounds mode tile, with a **white arrow pointing right** on top, in the middle. Where the picture is light enough to swallow the white, the arrow has a black outer glow. The arrow is part of the image; the MPC draws nothing over it.

### Designing it

- **64 × 64 PNG, a circle, transparent outside it.** Not a square or a rounded square.
- **It matches the tile.** The same colours and the same motif, so the icon and the tile obviously belong together. It does not have to be the same picture: the tile's background without the name, cut to a circle, works, and so does a close-up of the tile's main motif (the orbits, the bars, the knob) redrawn to fill the circle.
- **It stands out from the grey panel.** A colourful or bright circle, not a dark grey or muddy one, which disappears into the Main mode background. Do not darken the picture. `tools/validate.py` warns when the rim of the circle is too grey.
- **A white arrow pointing right, in the middle, on top of the picture**, about 25 px long with a 5 px stroke. It makes the icon read as a button that goes somewhere.
- **A black outer glow on the arrow only where it needs one.** On a dark or mid-tone picture a plain white arrow is enough. Where the picture is light, or the arrow crosses bright detail, give the arrow a soft black glow (a blurred, widened black copy of it behind it) so its outline stays clear.
- No text: there is no room for it.

## Making the images

### With `tools/make_tile.py`

The SDK can draw both images in the plugin's own look as a starting point:

```
python tools/make_tile.py plugins/<Name> --preview plugins/<Name>/build/tile-grid.png
```

It reads `plugin.json` and `ui.json` and writes `plugins/<Name>/browser_images/soundsmode.png` and `trackedit.png`. The background is a close-up slice of the plugin's first UI page: page 1's controls, drawn with the plugin's own UI kit theme and accent colour, lit by a glow in the accent colour, softened and darkened a little. The name is drawn bold and centred with a faint black glow, and the corners are rounded. The icon is the tile's picture without the name, cut to a circle, with the white arrow; the arrow gets a black glow only if the picture is light behind it, and if the circle's rim would be too grey to stand out from the Main mode panel the tool lights it with the accent colour (and says so). `--icon-zoom 1.5` cuts the circle closer. `--preview` also writes the tile in a mock Sounds mode grid.

Other backgrounds:

| Option | Background |
| --- | --- |
| *(default with a `ui.json` kit)* `--style controls` | A slice of UI page 1: its knobs, faders and switches in the kit theme, with an accent glow. A page `background` image from `assets/` is used behind the controls. |
| `--style gradient` | A gradient in the accent colour with a few soft waveform lines. The default when the project has no `ui.json` kit. |
| `--background picture.png` | Your own picture (a screenshot of the plugin's page, artwork, a photo you may use), scaled to cover the tile. `--focus 0.5,0.3` picks the centre of the crop (fractions of the picture), `--zoom 1.5` goes closer. |

Adjustments: `--name` (the text, if it should differ from `plugin.json`, for example a shorter form), `--theme` and `--accent AARRGGBB` (colours), `--dim 0..1` and `--blur <px>` (calm a busy background behind the name), `--glow 0..1` and `--glow-radius <px>` (the halo), `--text-colour AARRGGBB`, `--font Display.ttf` (any readable TrueType or OpenType font you have the right to use, and a characterful one is encouraged; the `MPC_TILE_FONT` environment variable sets a default). Without `--font` it uses a plain bold system font (Arial Bold, DejaVu Sans Bold, Liberation Sans Bold...). The name is sized to span up to 80 % of the tile's width and 70 % of its height, and a long name of several words is split over two lines when that makes it clearly bigger; the tool prints how much it covers, with a note if the name is too long to be big or too short to fill 60 % of the width. `--no-icon` leaves `trackedit.png` alone.

For an MPE instrument (`"supportsMPE": true` in `plugin.json`, or `enableMpe()` in `src/`) the name keeps clear
of the MPE badge's corner: if it would run under the badge, it is fitted below it or narrower than it, whichever
leaves it bigger, and the tool says so. `--preview` then draws the badge on the tile. `--mpe` / `--no-mpe`
override the detection.

`make_tile.py` needs Pillow (`python3 -m pip install pillow`); it is the only SDK tool that does.

The result is a sound default, not a design. A tile that really represents the plugin usually needs one more idea: a distinctive font, an illustration of what the instrument is (a drum, a string, a tape reel), a texture from its artwork. Draw it in any image editor at 270 × 110 (or larger, then scale down exactly), following the guidelines above, and save it over `browser_images/soundsmode.png`.

### By hand

Any image editor will do. Start from a 270 × 110 canvas (or 540 × 220, then scale by exactly a half), keep the name centred and large (60–80 % of the tile) with a soft dark glow, round the corners by 4 pixels, export as PNG. For the icon, work at 256 × 256 and scale down to 64 × 64: fill the square with a picture in the tile's colours and motif, mask a circle (transparent outside), add the white arrow, with a black outer glow if the picture is light behind it. Put both in `plugins/<Name>/browser_images/` and rebuild.

In a plugin's own art script (like `examples/Modal/art.py`), `skin_art.track_edit_icon(picture, path)` does the circle and the arrow for you, with the same rules as `make_tile.py`: give it any picture (a `Canvas` or a Pillow image) in the tile's look and it saves `trackedit.png`. `focus=(x, y)` and `zoom=` choose the part of the picture; `glow=True` or `False` overrides the automatic choice.

### Checking

```
python tools/build.py plugins/<Name>       # copies browser_images/ and validates
python tools/validate.py plugins/<Name>    # names, formats, sizes; the icon's shape, colour and arrow (with Pillow)
```

With Pillow installed, the validator also warns when `trackedit.png` is not round, has no white arrow in the middle, or is too grey round its edge to stand out from the Main mode panel. Then look at the images at their real size, and in the grid preview; look at the icon on a dark grey background as well. On the MPC: install the plugin, press **Sounds**, choose the Plugins view, and find the tile; load it on a track and look at the Main mode panel for the icon.

## Other images the MPC does not take from SDK plugins

- **Preset bank images.** The MPC can show a picture for a bank of presets (`bankimage.png` beside the preset files), but only for presets installed by MPC expansions. SDK plugins keep their presets as built-in programs (`docs/presets.md`), which have no banks.
- **Effect icons.** Effects appear in the effect lists with the MPC's generic "External plugin" icon; there is no per-effect image.
- **MPC Sample.** The MPC Sample has no Sounds mode and no skins; its Knob FX list shows the `shortName` only (`docs/knob-fx.md`).

## Troubleshooting

| Symptom | Check |
| --- | --- |
| Plain grey tile with the name | The file is not at `Plugin Skins/browser_images/soundsmode.png` (exact, lower case); or the plugin's reported manufacturer/name do not match the folder name (then the custom UI is missing too); or the plugin is an effect. Run `python tools/validate.py`. |
| Tile shows, but cut off or with a gap | The image is not exactly 270 × 110. |
| Small image on the right, name on the left | The image is square; make it 270 × 110 to fill the tile. |
| No name on the tile | Expected: a full-tile image replaces the name. Put the name in the image. |
| Old image still shown after an update | The MPC keeps images it has loaded until it restarts; restart the MPC. |
| Track Edit button shows the generic icon | `trackedit.png` missing or misnamed; or the track is not a plugin track. |
| Icon hard to see on the Main mode panel | It is too dark or grey; give it the tile's colours, brighter. If the arrow is lost in the picture, give it a black outer glow. |
