#!/usr/bin/env python3
"""make_tile.py - draw an instrument plugin's Sounds mode tile and Track Edit icon.

The MPC shows two images for an instrument plugin, if the plugin folder has them (docs/plugin-images.md):

    Plugin Skins/browser_images/soundsmode.png   270 x 110  the plugin's tile in Sounds mode (4 x 4 grid)
    Plugin Skins/browser_images/trackedit.png     64 x 64   the TRACK EDIT button icon in Main mode

This tool draws a starting point for both, in the plugin's own look, into the project's
browser_images/ folder (tools/build.py copies that folder into Plugin Skins/):

  - the background is a zoomed-in slice of the plugin's first UI page: the controls from page 1 of
    ui.json, drawn with the plugin's own kit theme and accent colour, over a glow in the accent
    colour (--style controls, the default when the project has a ui.json with a kit), or
  - a gradient in the accent colour with a few waveform lines (--style gradient), or
  - your own picture, scaled to cover the tile (--background artwork.png): a screenshot of the
    plugin's page, artwork, a photo you have the rights to;
  - the plugin name is drawn bold and centred, with a faint black glow so it reads on any background;
  - the corners are rounded like the MPC's own tiles;
  - the Track Edit icon is the tile's picture (without the name) in a 64 x 64 circle on a transparent background,
    with a white arrow pointing right, given a black outer glow when the picture is light behind it; an icon too
    grey to stand out from the Main mode panel is lit with the accent colour (skin_art.track_edit_icon());
  - for an MPE instrument (plugin.json "supportsMPE": true, or enableMpe() in src/), the name keeps clear of
    the top-right corner, where the MPC draws its MPE badge over the tile; --preview draws the badge too.

Usage:
    make_tile.py plugins/<Name>                       # writes plugins/<Name>/browser_images/*.png
    make_tile.py plugins/<Name> --preview tile-grid.png   # also a mock 4 x 4 Sounds mode grid
    make_tile.py plugins/<Name> --style gradient --accent ff19c6e0
    make_tile.py plugins/<Name> --background art.png --focus 0.5,0.3 --zoom 1.2
    make_tile.py --name "Wobble" --theme cyan --out somewhere/

Needs Pillow (pip install pillow) for anti-aliased text; it is the only SDK tool that does.
Fonts: --font <file.ttf|.otf>, else the MPC_TILE_FONT environment variable, else a bold system font.
"""

import argparse
import hashlib
import json
import math
import os
import sys
import tempfile

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOLS_DIR)

try:
    from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont
except ImportError:  # pragma: no cover - depends on the user's Python
    sys.stderr.write("make_tile.py needs Pillow for text rendering. Install it with:\n"
                     "    python3 -m pip install pillow\n")
    sys.exit(2)

import make_ui_kit  # noqa: E402  (theme colours and the film-strip kit)
import skin_art  # noqa: E402  (the Track Edit icon: track_edit_icon(), shared with the examples' art scripts)

TILE_W, TILE_H = 270, 110          # Sounds mode tile (TouchSoundSelectPage pluginImageWidth/Height)
ICON = 64                          # Track Edit icon (the MPC's own are 64 x 64)
CORNER = 4                         # corner radius of the MPC's tiles
# The MPC's MPE badge (sounds-mpe.png, 42 x 22, an opaque white pill with "MPE" in black), drawn over the tile of
# a plugin whose plugin.json says "supportsMPE": true, 10 px from its top and right edges (TouchSoundSelectPage).
MPE_BADGE = (TILE_W - 42 - 10, 10, 42, 22)     # x, y, w, h in the tile
MPE_CLEAR = 4                                  # keep the name at least this far from the badge
PAGE_BG = "ff1e1d1e"               # default ui.json style.background

BOLD_FONTS = [
    # macOS
    "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
    "/Library/Fonts/Arial Bold.ttf",
    "/System/Library/Fonts/Supplemental/Verdana Bold.ttf",
    # Linux
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
    "/usr/share/fonts/liberation-sans/LiberationSans-Bold.ttf",
    "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
    "/usr/share/fonts/noto/NotoSans-Bold.ttf",
    # Windows
    "C:/Windows/Fonts/arialbd.ttf",
    "C:/Windows/Fonts/segoeuib.ttf",
]
REGULAR_FONTS = [
    "/System/Library/Fonts/Supplemental/Arial.ttf",
    "/Library/Fonts/Arial.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "C:/Windows/Fonts/arial.ttf",
    "C:/Windows/Fonts/segoeui.ttf",
]


def fail(msg):
    sys.stderr.write("make_tile.py: ERROR: %s\n" % msg)
    sys.exit(1)


def note(msg):
    print("make_tile.py: " + msg)


# --------------------------------------------------------------------------------------------
# Colours and fonts
# --------------------------------------------------------------------------------------------
def rgba(argb):
    r, g, b, a = make_ui_kit.parse_argb(argb)
    return (r, g, b, a)


def shade(c, f):
    """f < 1 darkens, f > 1 lightens towards white."""
    if f <= 1.0:
        return tuple(int(c[i] * f) for i in range(3)) + (c[3],)
    t = min(1.0, f - 1.0)
    return tuple(int(c[i] + (255 - c[i]) * t) for i in range(3)) + (c[3],)


def find_font(explicit, candidates):
    for path in (explicit, os.environ.get("MPC_TILE_FONT")):
        if path:
            if not os.path.isfile(path):
                fail("font file not found: %s" % path)
            return path
    for path in candidates:
        if os.path.isfile(path):
            return path
    return None


def load_font(path, size):
    if path:
        return ImageFont.truetype(path, size)
    try:
        return ImageFont.load_default(size=size)   # Pillow 10.1+
    except TypeError:
        fail("no bold font found on this system and this Pillow is too old to scale its built-in font; "
             "pass --font path/to/Bold.ttf")


# --------------------------------------------------------------------------------------------
# Project reading
# --------------------------------------------------------------------------------------------
def read_json(path):
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f)


class Project:
    def __init__(self, path):
        self.path = path
        self.name = None
        self.kind = None
        self.theme = "mpc-red"
        self.accent = None
        self.page_bg = PAGE_BG
        self.page_image = None
        self.controls = []      # (widget, param, polarity, choices-count-or-None)
        self.has_kit = False
        self.knob_image = None
        self.mpe = False
        if not path:
            return
        pj_path = os.path.join(path, "plugin.json")
        if not os.path.isfile(pj_path):
            fail("%s has no plugin.json; pass a plugin project folder, or use --name" % path)
        pj = read_json(pj_path)
        self.name = pj.get("name")
        self.kind = pj.get("kind", "instrument" if pj.get("isInstrument", True) else "effect")
        self.mpe = pj.get("supportsMPE") is True or self._code_enables_mpe()
        ui_path = os.path.join(path, "ui.json")
        if os.path.isfile(ui_path):
            self._read_ui(read_json(ui_path))

    def _code_enables_mpe(self):
        src = os.path.join(self.path, "src")
        for root, _dirs, files in os.walk(src):
            for f in files:
                if f.endswith((".cpp", ".h", ".hpp")):
                    with open(os.path.join(root, f), "r", encoding="utf-8", errors="replace") as fh:
                        if "enableMpe(" in fh.read():
                            return True
        return False

    def _read_ui(self, ui):
        kit = ui.get("kit")
        if kit is not None:
            self.has_kit = True
            if isinstance(kit, str):
                kit = {"theme": kit}
            self.theme = kit.get("theme", "mpc-red")
            self.accent = kit.get("accent")
        style = ui.get("style") or {}
        if not self.accent and style.get("accent"):
            self.accent = style["accent"]
        if style.get("background"):
            self.page_bg = style["background"]
        if ui.get("knobImage"):
            img = os.path.join(self.path, "assets", ui["knobImage"])
            if os.path.isfile(img):
                self.knob_image = (img, int(ui.get("knobFrames", 127)))
        pages = ui.get("pages") or []
        if pages:
            first = pages[0]
            bg = first.get("background")
            if bg and os.path.isfile(os.path.join(self.path, "assets", bg)):
                self.page_image = os.path.join(self.path, "assets", bg)
            for c in first.get("controls", []):
                if isinstance(c, dict) and c.get("widget") in ("knob", "fader", "switch"):
                    self.controls.append((c["widget"], c.get("param", ""), c.get("polarity", "auto")))


# --------------------------------------------------------------------------------------------
# Kit graphics (the same PNGs the plugin's page uses)
# --------------------------------------------------------------------------------------------
class Kit:
    def __init__(self, project, theme, accent):
        self.dir = None
        # Same cache folder name as gen_ui.py, so a built project's kit is reused.
        tag = "ui-kit-%s%s" % (theme, ("-" + accent.lower()) if accent else "")
        if project.path:
            cand = os.path.join(project.path, "build", tag)
            if os.path.isfile(os.path.join(cand, "kit.json")):
                self.dir = cand
        if self.dir is None:
            self.tmp = tempfile.mkdtemp(prefix="mpc-tile-kit-")
            make_ui_kit.render_kit(self.tmp, theme, accent,
                                   only=["knob_uni", "knob_bi", "fader_h_uni", "fader_h_bi", "toggle_on",
                                         "seg2_on", "seg3_on", "seg4_on"], quiet=True)
            self.dir = self.tmp
        self.cache = {}
        self.knob_image = project.knob_image

    def strip(self, name):
        if name not in self.cache:
            self.cache[name] = Image.open(os.path.join(self.dir, name + ".png")).convert("RGBA")
        return self.cache[name]

    def frame(self, name, t, frames=127):
        if name == "custom_knob":
            path, frames = self.knob_image
            img = self.cache.get(path) or Image.open(path).convert("RGBA")
            self.cache[path] = img
        else:
            img = self.strip(name)
        if frames <= 1:
            return img
        fh = img.height // frames
        i = max(0, min(frames - 1, int(round(t * (frames - 1)))))
        return img.crop((0, i * fh, img.width, (i + 1) * fh))


def value_for(param, i):
    """A stable, lively-looking setting for a control (so the slice looks like a patch, not all zeros)."""
    h = int(hashlib.md5(("%s/%d" % (param, i)).encode("utf-8")).hexdigest()[:6], 16)
    return 0.3 + 0.55 * (h % 1000) / 999.0


def widget_image(kit, widget, param, polarity, i):
    t = value_for(param, i)
    if widget == "knob":
        if kit.knob_image:
            return kit.frame("custom_knob", t)
        return kit.frame("knob_bi" if polarity == "bipolar" else "knob_uni", t)
    if widget == "fader":
        return kit.frame("fader_h_bi" if polarity == "bipolar" else "fader_h_uni", t)
    return kit.frame("seg2_on", 0, 1)


# --------------------------------------------------------------------------------------------
# Backgrounds (all drawn at 2x then reduced, for smooth edges)
# --------------------------------------------------------------------------------------------
SS = 2


def radial_glow(w, h, colour, cx, cy, rx, ry, strength):
    """An elliptical glow: colour at the centre fading to transparent."""
    small = Image.new("L", (64, 64), 0)
    px = small.load()
    for y in range(64):
        for x in range(64):
            d = math.hypot((x - 31.5) / 31.5, (y - 31.5) / 31.5)
            px[x, y] = int(255 * strength * max(0.0, 1.0 - d) ** 1.6)
    mask = small.resize((int(rx * 2), int(ry * 2)), Image.BILINEAR)
    layer = Image.new("RGBA", (w, h), colour[:3] + (0,))
    full = Image.new("L", (w, h), 0)
    full.paste(mask, (int(cx - rx), int(cy - ry)))
    layer.putalpha(full)
    return layer


def vertical_gradient(w, h, top, bottom):
    col = Image.new("RGBA", (1, h))
    for y in range(h):
        t = y / max(1, h - 1)
        col.putpixel((0, y), tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3)) + (255,))
    return col.resize((w, h))


def diagonal_gradient(w, h, a, b):
    small = Image.new("RGBA", (32, 32))
    for y in range(32):
        for x in range(32):
            t = (x / 31.0) * 0.65 + (y / 31.0) * 0.35
            small.putpixel((x, y), tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3)) + (255,))
    return small.resize((w, h), Image.BILINEAR)


def cover(img, w, h, focus=(0.5, 0.5), zoom=1.0):
    """Scale img to cover w x h (times zoom) and crop around focus (fractions of the source)."""
    s = max(w / img.width, h / img.height) * zoom
    sw, sh = max(w, int(round(img.width * s))), max(h, int(round(img.height * s)))
    big = img.resize((sw, sh), Image.LANCZOS)
    x = int(round(focus[0] * sw - w / 2))
    y = int(round(focus[1] * sh - h / 2))
    x = max(0, min(sw - w, x))
    y = max(0, min(sh - h, y))
    return big.crop((x, y, x + w, y + h))


def bg_controls(project, kit, accent, page_bg, zoom):
    """A slice of UI page 1, scaled down: its controls on their 4 x 4 grid in the plugin's own kit,
    lit by a glow in the accent colour."""
    w, h = TILE_W * SS, TILE_H * SS
    s = 0.45 * zoom * SS                          # page pixels -> tile pixels
    cell_w, cell_h = 320 * s, 157 * s              # one slot of the 1280 x 628 tab area
    controls = project.controls or [("knob", "a", "auto"), ("knob", "b", "auto"), ("fader", "c", "auto"),
                                    ("knob", "d", "bipolar")]
    while len(controls) < 8:                       # at least two full rows, so the slice is never empty
        controls = controls + controls
    page_w, rows = int(4 * cell_w), (len(controls) + 3) // 4
    page_h = int(rows * cell_h)
    base_c = rgba(page_bg)
    if project.page_image:
        page = cover(Image.open(project.page_image).convert("RGBA"), page_w, page_h)
    else:
        page = vertical_gradient(page_w, page_h, shade(base_c, 1.2), shade(base_c, 0.6))
    knobs = []
    for i, (widget, param, polarity) in enumerate(controls):
        im = widget_image(kit, widget, param, polarity, i)
        im = im.resize((max(1, int(im.width * s)), max(1, int(im.height * s))), Image.LANCZOS)
        cx = (i % 4 + 0.5) * cell_w
        cy = (i // 4 + 0.5) * cell_h
        page.alpha_composite(im, (int(cx - im.width / 2), int(cy - im.height / 2)))
        if widget == "knob":
            knobs.append((cx, cy))
    # The slice: centred across the page, over the first two rows.
    x0 = max(0, int((page_w - w) / 2))
    y0 = max(0, int(cell_h - h / 2))
    img = Image.new("RGBA", (w, h), shade(base_c, 0.6)[:3] + (255,))
    img.alpha_composite(page.crop((x0, y0, x0 + w, y0 + h)))
    img = Image.alpha_composite(img, radial_glow(w, h, accent, w * 0.5, h * 0.5, w * 0.7, h * 1.2, 0.95))
    return img


def bg_gradient(accent, page_bg):
    w, h = TILE_W * SS, TILE_H * SS
    img = diagonal_gradient(w, h, shade(accent, 1.15), shade(rgba(page_bg), 0.9))
    img.alpha_composite(radial_glow(w, h, shade(accent, 1.3), w * 0.3, h * 0.35, w * 0.6, h * 1.0, 0.6))
    light = shade(accent, 1.6)[:3]
    for amp, freq, phase, alpha in ((0.22, 1.5, 0.0, 110), (0.14, 2.5, 1.3, 80), (0.3, 1.0, 2.2, 60)):
        layer = Image.new("RGBA", (w, h), light + (0,))
        pts = [(x, h * (0.6 + amp * math.sin(2 * math.pi * freq * x / w + phase))) for x in range(0, w + 1, 4)]
        ImageDraw.Draw(layer).line(pts, fill=light + (alpha,), width=3 * SS, joint="curve")
        img.alpha_composite(layer)
    return img


def bg_image(path, focus, zoom):
    if not os.path.isfile(path):
        fail("background image not found: %s" % path)
    return cover(Image.open(path).convert("RGBA"), TILE_W * SS, TILE_H * SS, focus, zoom)


def dim_and_soften(img, dim, blur):
    out = img.copy()
    if blur > 0:
        out = out.filter(ImageFilter.GaussianBlur(blur * SS))
    if dim > 0:
        out.alpha_composite(Image.new("RGBA", out.size, (0, 0, 0, int(255 * dim))))
    return out


# --------------------------------------------------------------------------------------------
# Title, corners, icon
# --------------------------------------------------------------------------------------------
NAME_MAX_W = 0.80   # the name spans up to 80 % of the tile's width (guideline: 60-80 %)
NAME_MAX_H = 0.70   # and up to 70 % of its height, leaving room for the glow


LINE_SPACING = 0.08  # gap between two lines of a wrapped name, as a fraction of the font size


def text_box(font, lines):
    """(left, top, right, bottom) of the lines drawn centred, one under the other, from y = 0."""
    boxes = [font.getbbox(line) for line in lines]
    asc, desc = font.getmetrics()
    step = int((asc + desc) * (1 + LINE_SPACING))
    width = max(r - l for l, t, r, b in boxes)
    top = boxes[0][1]
    bottom = step * (len(lines) - 1) + boxes[-1][3]
    return width, top, bottom, step


def fit_font(font_path, lines, max_w, max_h, start=110, minimum=14):
    size = start * SS
    while size >= minimum * SS:
        f = load_font(font_path, size)
        width, top, bottom, _ = text_box(f, lines)
        if width <= max_w and bottom - top <= max_h:
            return f
        size -= SS
    return load_font(font_path, minimum * SS)


def layouts(text):
    """The name on one line, and (if it has spaces) split into the two most even lines."""
    out = [[text]]
    words = text.split()
    if len(words) > 1:
        splits = [(" ".join(words[:i]), " ".join(words[i:])) for i in range(1, len(words))]
        out.append(list(min(splits, key=lambda p: abs(len(p[0]) - len(p[1])))))
    return out


def choose_title(font_path, text, max_w, max_h):
    """(lines, font): one line unless two lines make the name clearly bigger (a long name in one line is small)."""
    best = None
    for lines in layouts(text):
        f = fit_font(font_path, lines, max_w, max_h)
        if best is None or f.size > best[1].size * 1.25:
            best = (lines, f)
    return best


def title_mask(size, lines, font):
    w, h = size
    width, top, bottom, step = text_box(font, lines)
    y0 = (h - (bottom - top)) / 2 - top
    mask = Image.new("L", size, 0)
    d = ImageDraw.Draw(mask)
    for i, line in enumerate(lines):
        l, t, r, b = font.getbbox(line)
        d.text(((w - (r - l)) / 2 - l, y0 + i * step), line, font=font, fill=255)
    return mask, (width / float(w), (bottom - top) / float(h))


def overlaps(box, rect):
    """box (l, t, r, b) from getbbox() against rect (x, y, w, h)."""
    if box is None:
        return False
    x, y, rw, rh = rect
    return box[0] < x + rw and box[2] > x and box[1] < y + rh and box[3] > y


def draw_title(img, text, font_path, colour, glow, glow_radius, keep_clear=None):
    """Draws the name centred. keep_clear (x, y, w, h, in img pixels): a corner the name must stay out of
    (the MPC's MPE badge); the name is then fitted either below it or narrower than it, whichever is bigger."""
    w, h = img.size
    lines, font = choose_title(font_path, text, w * NAME_MAX_W, h * NAME_MAX_H)
    mask, coverage = title_mask(img.size, lines, font)
    if keep_clear and overlaps(mask.getbbox(), keep_clear):
        x, y, rw, rh = keep_clear
        options = []
        below = 2 * (h / 2.0 - (y + rh))          # centred vertically, its top under the badge
        beside = 2 * (x - w / 2.0)                # centred, its right edge left of the badge
        if below > 0:
            options.append(choose_title(font_path, text, w * NAME_MAX_W, min(h * NAME_MAX_H, below)))
        if beside > 0:
            options.append(choose_title(font_path, text, min(w * NAME_MAX_W, beside), h * NAME_MAX_H))
        for lines_, font_ in sorted(options, key=lambda o: -o[1].size):
            mask_, coverage_ = title_mask(img.size, lines_, font_)
            if not overlaps(mask_.getbbox(), keep_clear):
                lines, font, mask, coverage = lines_, font_, mask_, coverage_
                break
    if glow > 0:
        halo = mask.filter(ImageFilter.MaxFilter(3)).filter(ImageFilter.GaussianBlur(glow_radius * SS))
        halo = halo.point(lambda v: int(v * glow))
        shadow = Image.new("RGBA", img.size, (0, 0, 0, 0))
        shadow.putalpha(halo)
        img.alpha_composite(shadow)
        img.alpha_composite(shadow)
    fill = Image.new("RGBA", img.size, colour[:3] + (0,))
    fill.putalpha(mask.point(lambda v: v * colour[3] // 255))
    img.alpha_composite(fill)
    return font.size // SS, coverage, len(lines), mask.getbbox()


def round_corners(img, radius):
    w, h = img.size
    big = Image.new("L", (w * 4, h * 4), 0)
    ImageDraw.Draw(big).rounded_rectangle((0, 0, w * 4 - 1, h * 4 - 1), radius=radius * 4, fill=255)
    mask = big.resize((w, h), Image.LANCZOS)
    out = img.copy()
    out.putalpha(ImageChops.multiply(out.getchannel("A"), mask))
    return out


# --------------------------------------------------------------------------------------------
# Preview: the tile in a mock Sounds mode grid
# --------------------------------------------------------------------------------------------
NEIGHBOURS = ["Mellow Keys", "Bass Unit", "Pad Lab", "Drum Kit", "Choir", "Pluck Box", "Organ",
              "Brass Section", "Lead", "Strings", "FM Bells", "Sub Bass", "Arp Machine", "Tape Flute", "Grand"]


def mpe_badge():
    """A stand-in for the MPC's MPE badge: a white pill with "MPE" in black, 42 x 22."""
    n = 4
    _, _, bw, bh = MPE_BADGE
    big = Image.new("RGBA", (bw * n, bh * n), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    d.rounded_rectangle((0, 0, bw * n - 1, bh * n - 1), radius=3 * n, fill=(0, 0, 0, 255))
    d.rounded_rectangle((n, n, bw * n - 1 - n, bh * n - 1 - n), radius=2 * n, fill=(255, 255, 255, 255))
    font = load_font(find_font(None, BOLD_FONTS), 13 * n)
    l, t, r, b = font.getbbox("MPE")
    d.text(((bw * n - (r - l)) / 2 - l, (bh * n - (b - t)) / 2 - t), "MPE", font=font, fill=(0, 0, 0, 255))
    return big.resize((bw, bh), Image.LANCZOS)


def make_preview(tile, path, font_regular, slot=5, mpe=False):
    gap_x, gap_y, margin = 14, 29, 22
    W = margin * 2 + 4 * TILE_W + 3 * gap_x
    H = margin * 2 + 4 * TILE_H + 3 * gap_y
    sheet = vertical_gradient(W, H, (76, 18, 62, 255), (23, 0, 13, 255))
    font = load_font(font_regular, 34)
    names = iter(NEIGHBOURS)
    for i in range(16):
        x = margin + (i % 4) * (TILE_W + gap_x)
        y = margin + (i // 4) * (TILE_H + gap_y)
        if i == slot:
            sheet.alpha_composite(tile, (x, y))
            if mpe:
                sheet.alpha_composite(mpe_badge(), (x + MPE_BADGE[0], y + MPE_BADGE[1]))
            continue
        cell = Image.new("RGBA", (TILE_W, TILE_H), (0, 0, 0, 0))
        d = ImageDraw.Draw(cell)
        d.rounded_rectangle((0, 0, TILE_W - 1, TILE_H - 1), radius=CORNER, fill=(255, 255, 255, 26))
        name = next(names)
        l, t, r, b = font.getbbox(name)
        d.text(((TILE_W - (r - l)) / 2 - l, (TILE_H - (b - t)) / 2 - t), name, font=font, fill=(255, 255, 255, 255))
        sheet.alpha_composite(cell, (x, y))
    sheet.convert("RGB").save(path)


# --------------------------------------------------------------------------------------------
def parse_pair(text, what):
    try:
        a, b = (float(v) for v in text.split(","))
    except ValueError:
        fail("%s must be two numbers like 0.5,0.4" % what)
    return (a, b)


def main(argv=None):
    ap = argparse.ArgumentParser(description="Draw an instrument plugin's Sounds mode tile (270x110) and Track Edit icon (64x64).")
    ap.add_argument("project", nargs="?", help="plugin project folder (reads plugin.json and ui.json)")
    ap.add_argument("--name", help="text on the tile (default: the plugin name from plugin.json)")
    ap.add_argument("--style", choices=["controls", "gradient", "image"],
                    help="background: controls (a slice of UI page 1, default with a ui.json kit), gradient, or image (with --background)")
    ap.add_argument("--background", metavar="IMAGE", help="your own picture for the background (implies --style image)")
    ap.add_argument("--focus", default="0.5,0.5", help="centre of the background crop, as fractions x,y (default 0.5,0.5)")
    ap.add_argument("--zoom", type=float, default=1.0, help="zoom into the background (default 1.0)")
    ap.add_argument("--theme", help="kit theme (default: from ui.json, else mpc-red): " + ", ".join(sorted(make_ui_kit.THEMES)))
    ap.add_argument("--accent", help="accent colour AARRGGBB (default: from ui.json or the theme)")
    ap.add_argument("--dim", type=float, help="darken the background 0..1 so the name stands out (default 0.15; 0.25 for --background)")
    ap.add_argument("--blur", type=float, default=None, help="soften the background, in pixels (default 0.8 controls, 1.2 image, 0 gradient)")
    ap.add_argument("--text-colour", default="ffffffff", help="name colour AARRGGBB (default white)")
    ap.add_argument("--glow", type=float, default=0.75, help="strength of the black glow around the name, 0..1 (default 0.75)")
    ap.add_argument("--glow-radius", type=float, default=4.0, help="size of the glow in pixels (default 4)")
    ap.add_argument("--font", help="bold TrueType/OpenType font for the name (default: MPC_TILE_FONT, else a system bold font)")
    ap.add_argument("--out", help="output folder (default: <project>/browser_images)")
    ap.add_argument("--mpe", action=argparse.BooleanOptionalAction, default=None,
                    help="the plugin supports MPE, so the MPC draws its MPE badge in the tile's top-right corner: keep "
                         "the name clear of it and draw it in --preview (default: plugin.json \"supportsMPE\", or "
                         "enableMpe() in src/)")
    ap.add_argument("--no-icon", action="store_true", help="do not write trackedit.png")
    ap.add_argument("--icon-zoom", type=float, default=1.0,
                    help="how close the Track Edit icon's circle is cut from the tile's picture (default 1: the "
                         "tile's full height)")
    ap.add_argument("--preview", metavar="PNG", help="also write the tile in a mock 4 x 4 Sounds mode grid, to judge it in context")
    args = ap.parse_args(argv)

    project = Project(args.project)
    name = args.name or project.name
    if not name:
        fail("no name: pass a project folder or --name")
    if project.kind == "effect":
        note("NOTE: %s is an effect. The MPC shows Sounds mode tiles and Track Edit icons for instruments only "
             "(docs/plugin-images.md); the images are written anyway." % name)
    out = args.out or (os.path.join(args.project, "browser_images") if args.project else None)
    if not out:
        fail("pass --out when not using a project folder")

    theme = args.theme or project.theme
    if theme not in make_ui_kit.THEMES:
        fail("unknown theme %r (choose from %s)" % (theme, ", ".join(sorted(make_ui_kit.THEMES))))
    accent_text = args.accent or project.accent or make_ui_kit.THEMES[theme]
    try:
        accent = rgba(accent_text)
        text_colour = rgba(args.text_colour)
        page_bg = project.page_bg
        rgba(page_bg)
    except ValueError as e:
        fail(str(e))

    style = args.style or ("image" if args.background else ("controls" if project.has_kit or project.controls else "gradient"))
    if style == "image" and not args.background:
        fail("--style image needs --background <picture>")
    focus = parse_pair(args.focus, "--focus")
    if style == "controls":
        kit = Kit(project, theme, args.accent or project.accent)
        bg = bg_controls(project, kit, accent, page_bg, args.zoom)
        dim = 0.15 if args.dim is None else args.dim
        blur = 0.8 if args.blur is None else args.blur
    elif style == "gradient":
        bg = bg_gradient(accent, page_bg)
        dim = 0.15 if args.dim is None else args.dim
        blur = 0.0 if args.blur is None else args.blur
    else:
        bg = bg_image(args.background, focus, args.zoom)
        dim = 0.25 if args.dim is None else args.dim
        blur = 1.2 if args.blur is None else args.blur

    font_path = find_font(args.font, BOLD_FONTS)
    if not font_path:
        note("no bold system font found; using Pillow's built-in font (pass --font for a better one)")

    mpe = project.mpe if args.mpe is None else args.mpe
    keep_clear = None
    if mpe:
        x, y, bw, bh = MPE_BADGE
        keep_clear = tuple(v * SS for v in (x - MPE_CLEAR, y - MPE_CLEAR, bw + 2 * MPE_CLEAR, bh + 2 * MPE_CLEAR))
    tile = dim_and_soften(bg, dim, blur)
    tile_picture = tile.copy()          # the tile without its name: the Track Edit icon's picture
    size, (cov_w, cov_h), nlines, ink = draw_title(tile, name, font_path, text_colour, args.glow, args.glow_radius,
                                                   keep_clear)
    tile = round_corners(tile.resize((TILE_W, TILE_H), Image.LANCZOS), CORNER)

    os.makedirs(out, exist_ok=True)
    tile_path = os.path.join(out, "soundsmode.png")
    tile.save(tile_path, optimize=True)
    note("wrote %s (%dx%d, %s background, name %d px%s, %d%% of the width x %d%% of the height%s)"
         % (tile_path, TILE_W, TILE_H, style, size, " on 2 lines" if nlines == 2 else "",
            round(cov_w * 100), round(cov_h * 100),
            ", " + os.path.basename(font_path) if font_path else ""))
    if mpe:
        if overlaps(ink, keep_clear):
            note("WARNING: the name runs under the MPE badge the MPC draws in the tile's top-right corner "
                 "(x %d-%d, y %d-%d); a shorter --name avoids it" % (MPE_BADGE[0], MPE_BADGE[0] + MPE_BADGE[2],
                                                                    MPE_BADGE[1], MPE_BADGE[1] + MPE_BADGE[3]))
        else:
            note("MPE instrument: the name keeps clear of the MPE badge in the top-right corner")
    if size < 24:
        note("NOTE: the name had to shrink to %d px to fit; a shorter --name would be bigger and read better "
             "in the 4 x 4 grid" % size)
    elif cov_w < 0.6:
        note("NOTE: a short name: it is as tall as fits but spans only %d%% of the width (60-80%% is the guide); "
             "a wider or bolder --font fills more" % round(cov_w * 100))
    if not args.no_icon:
        icon_path = os.path.join(out, "trackedit.png")
        icon, info = skin_art.track_edit_icon(tile_picture, icon_path, zoom=args.icon_zoom)
        boosted = False
        if not info["edge_ok"]:
            # Too grey round the edge: it would merge into the Main mode panel. Light it with the accent.
            w, h = tile_picture.size
            lit = Image.alpha_composite(tile_picture, radial_glow(w, h, shade(accent, 1.2), w / 2, h / 2,
                                                                  h * 0.9, h * 0.9, 0.9))
            icon, info = skin_art.track_edit_icon(lit, icon_path, zoom=args.icon_zoom)
            boosted = True
        note("wrote %s (%dx%d, the tile's picture in a circle%s; arrow %s)"
             % (icon_path, ICON, ICON, ", lit with the accent so it stands out from the grey Main mode panel"
                if boosted else "", "with a black glow (the picture is light behind it)" if info["glow"]
                else "plain white"))
        if not info["edge_ok"]:
            note("WARNING: trackedit.png is grey round its edge and will merge into the grey Main mode panel; "
                 "use a brighter --accent or a more colourful tile background")
    if args.preview:
        make_preview(tile, args.preview, find_font(None, REGULAR_FONTS), mpe=mpe)
        note("wrote %s (the tile in a mock Sounds mode grid)" % args.preview)
    return 0


if __name__ == "__main__":
    sys.exit(main())
