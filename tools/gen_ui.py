#!/usr/bin/env python3
"""gen_ui.py - generate MPC "Plugin Skins" (TUI.json + Q-Links.json) for a plugin.

Usage:
    gen_ui.py --params build/params.json [--ui ui.json] --out "<output folder>/Plugin Skins"
              [--assets-dir skins-assets]

Inputs
    params.json   dumped by host_sim from the native build (parameter names, kinds, choices).
    ui.json       OPTIONAL layout spec. Without it, pages of 16 parameters are generated in
                  index order, named "1", "2", ...
    --kit-cache   OPTIONAL directory where the rendered film-strip kit (tools/make_ui_kit.py) is
                  cached between builds; without it the kit is rendered into the output folder.

Output
    TUI.json      the scripted UI: one tab per page, a 4 x 4 grid of controls per tab.
    Q-Links.json  maps the 16 hardware Q-Link knobs of every tab to parameter indices.
    *.png         the film-strip kit assets used by "knob", "fader" and "switch" widgets.

The JSON written here mirrors the shapes the MPC firmware expects, including the DUPLICATE
"version" keys inside the KnobOverlay / MenuOverlay widget data. Python's json module cannot
write duplicate keys, so this file carries its own tiny ordered-pairs JSON writer.

Standard library only; Python 3.9+.
"""

import argparse
import difflib
import json
import os
import re
import shutil
import sys

# --------------------------------------------------------------------------------------------
# Layout constants (1280 x 628 tab area, 4 x 4 grid, reading order)
# --------------------------------------------------------------------------------------------
SLOT_X = [23, 343, 663, 983]
SLOT_Y = [45, 196, 346, 497]
SLOT_W, SLOT_H = 278, 107
SCREEN_W, SCREEN_H = 1280, 628   # the tab area
QLINK_PAD = 10                   # gap between a Q-Link group's rectangle and the slots it encloses (slots are 42 px apart across, 43 down)
QLINK_GROUPS = ("columns", "rows")
MAX_CONTROLS_PER_PAGE = 16
MAX_PAGES = 32
FONT_NAME = "Titillium Web"

DEFAULT_STYLE = {
    "background": "ff1e1d1e",
    "accent": "ffd31145",
    "text": "ffffffff",
    "muted": "ff9a9a9e",     # names: 6:1 on the background (text needs 4.5:1, docs/ui-design.md)
}
MIN_CONTRAST = 4.5               # text against the page background (docs/ui-design.md)

WIDGETS = ("slider", "knob", "fader", "switch", "empty", "text")
OVERLAYS = ("knob", "menu")
POLARITIES = ("auto", "unipolar", "bipolar")
CONTROL_KEYS = ("param", "widget", "visibleWhen", "text", "overlay", "polarity")
PAGE_KEYS = ("name", "controls", "background", "art")
ART_KEYS = ("image", "x", "y", "w", "h", "param", "frames", "animated", "visibleWhen")
UI_KEYS = ("pages", "style", "kit", "knobImage", "knobFrames", "qlinkGroups", "mpe")
KIT_KEYS = ("theme", "accent")
KIT_WIDGETS = ("knob", "fader", "switch")
MAX_SWITCH_CHOICES = 4
BIPOLAR_ZERO_RE = re.compile(r"^[+-]?0*(\.0+)?\s*[^0-9.]*$")

# Segment buttons for choice switches: (asset width, x positions in the slot) per choice count. They fill the slot's
# width with 8 px between neighbours and are SEGMENT_H tall (the kit's seg<n>_on/off.png, tools/make_ui_kit.py), so
# every segment is at least 56 x 56: above the 48 px minimum touch target (docs/ui-design.md).
SEGMENTS = {2: (120, [15, 143]), 3: (77, [15, 100, 185]), 4: (56, [15, 79, 143, 207])}
SEGMENT_Y, SEGMENT_H = 44, 56


def contrast_ratio(a, b):
    """WCAG contrast ratio of two AARRGGBB colours (alpha ignored): 1 (same) to 21 (black on white)."""
    def lum(c):
        ch = [int(c[i:i + 2], 16) / 255.0 for i in (2, 4, 6)]
        ch = [v / 12.92 if v <= 0.03928 else ((v + 0.055) / 1.055) ** 2.4 for v in ch]
        return 0.2126 * ch[0] + 0.7152 * ch[1] + 0.0722 * ch[2]
    hi, lo = sorted((lum(a), lum(b)), reverse=True)
    return (hi + 0.05) / (lo + 0.05)


def slot_qlink(row, col):
    """Hardware Q-Link number (1..16) for grid slot (row, col), both 0-based."""
    return 13 + col - 4 * row


# --------------------------------------------------------------------------------------------
# Ordered JSON with duplicate keys
# --------------------------------------------------------------------------------------------
class Obj(list):
    """A JSON object as an ordered list of (key, value) pairs. Keys may repeat."""


def obj(*pairs):
    return Obj(pairs)


def dump_json(value, indent=0):
    """Pretty-print like json.dumps(indent=4) but accepting Obj (ordered, duplicate keys)."""
    pad = " " * indent
    inner_pad = " " * (indent + 4)
    if isinstance(value, Obj):
        if not value:
            return "{}"
        parts = [inner_pad + json.dumps(str(k)) + ": " + dump_json(v, indent + 4) for k, v in value]
        return "{\n" + ",\n".join(parts) + "\n" + pad + "}"
    if isinstance(value, dict):
        return dump_json(Obj(value.items()), indent)
    if isinstance(value, (list, tuple)):
        if not value:
            return "[]"
        parts = [inner_pad + dump_json(v, indent + 4) for v in value]
        return "[\n" + ",\n".join(parts) + "\n" + pad + "]"
    if isinstance(value, bool):
        return "true" if value else "false"
    if value is None:
        return "null"
    if isinstance(value, int):
        return str(value)
    if isinstance(value, float):
        return repr(value)
    return json.dumps(value, ensure_ascii=False)


# --------------------------------------------------------------------------------------------
# Errors
# --------------------------------------------------------------------------------------------
class UiError(Exception):
    """A problem in ui.json / params.json, with a message aimed at whoever edits ui.json."""


def fail(where, msg, *hints):
    text = "ERROR in %s: %s" % (where, msg) if where else "ERROR: " + msg
    for h in hints:
        if h:
            text += "\n  " + h
    raise UiError(text)


# --------------------------------------------------------------------------------------------
# params.json
# --------------------------------------------------------------------------------------------
class Param:
    def __init__(self, index, name, kind, choices, default=None, display="", lo=None, hi=None):
        self.index = index
        self.min, self.max = lo, hi  # whole-number range of an "int" parameter, when params.json has it
        self.name = name
        self.kind = kind
        self.choices = choices  # list of labels for choice/bool kinds, else None
        self.default = default  # normalised default (0..1) when known
        self.display = display  # display text at the default value

    @property
    def looks_bipolar(self):
        """A continuous parameter whose default sits at the centre and reads as zero ("0", "0.0 dB", "+0 st")."""
        if self.is_discrete or not isinstance(self.default, (int, float)):
            return False
        return abs(self.default - 0.5) <= 0.01 and bool(BIPOLAR_ZERO_RE.match(self.display.strip()))

    @property
    def handle(self):
        return "Parameter %d" % self.index

    @property
    def is_discrete(self):
        return self.kind in ("choice", "bool")


def load_params(path):
    """The plugin's parameters (a list of Param), as before; load_params_and_mpe() also says whether it is MPE."""
    return load_params_and_mpe(path)[0]


def load_params_and_mpe(path):
    try:
        with open(path, "r", encoding="utf-8") as f:
            data = json.load(f)
    except OSError as e:
        fail(None, "cannot read params.json: %s" % e,
             "params.json is produced by the build (host_sim <native lib> dump). Run tools/build.py first.")
    except ValueError as e:
        fail(path, "not valid JSON (%s)" % e)
    if not isinstance(data, dict) or not isinstance(data.get("params"), list):
        fail(path, 'expected an object with a "params" array (as written by host_sim dump).')
    params = []
    for i, p in enumerate(data["params"]):
        if not isinstance(p, dict) or "name" not in p:
            fail(path, "params[%d] is not an object with a \"name\"" % i)
        index = p.get("index", i)
        if not isinstance(index, int):
            fail(path, "params[%d].index must be an integer" % i)
        kind = p.get("kind") or "float"
        choices = p.get("choices")
        if kind == "bool":
            if not (isinstance(choices, list) and len(choices) == 2):
                choices = ["Off", "On"]
        elif kind == "choice":
            if not (isinstance(choices, list) and len(choices) >= 1):
                fail(path, 'params[%d] ("%s") has kind "choice" but no "choices" list' % (i, p["name"]))
        else:
            choices = None
        default = p.get("default")
        params.append(Param(index, str(p["name"]), kind, [str(c) for c in choices] if choices else None,
                            default if isinstance(default, (int, float)) and not isinstance(default, bool) else None,
                            str(p.get("display", "")), p.get("min"), p.get("max")))
    if not params:
        fail(path, "the plugin reports no parameters; there is nothing to lay out.",
             "Add parameters with addParam() in the plugin source, or use --no-ui in build.py.")
    return params, data.get("mpe") is True


class ParamTable:
    def __init__(self, params):
        self.params = params
        self.by_name = {}
        self.by_lower = {}
        for p in params:
            self.by_name.setdefault(p.name, p)
            self.by_lower.setdefault(p.name.lower(), p)

    def lookup(self, name, where):
        if not isinstance(name, str):
            fail(where, '"param" must be a parameter name (a string), got %s' % json.dumps(name))
        p = self.by_name.get(name)
        if p is None:
            p = self.by_lower.get(name.lower())
        if p is None:
            names = [q.name for q in self.params]
            close = difflib.get_close_matches(name, names, n=3, cutoff=0.5)
            fail(where, 'unknown parameter "%s".' % name,
                 "Available parameter names (from params.json): " + ", ".join('"%s"' % n for n in names),
                 ("Did you mean " + " or ".join('"%s"' % c for c in close) + "?") if close else "")
        return p


# --------------------------------------------------------------------------------------------
# ui.json
# --------------------------------------------------------------------------------------------
class Control:
    def __init__(self, widget, param=None, text=None, visible=None, overlay="knob", polarity="auto"):
        self.widget = widget      # slider | knob | fader | switch | empty | text
        self.param = param        # Param or None
        self.text = text          # for widget "text"
        self.visible = visible    # None or (Param, choiceIndex)
        self.overlay = overlay    # knob | menu
        self.polarity = polarity  # auto | unipolar | bipolar (knob and fader only)

    @property
    def bipolar(self):
        if self.polarity == "bipolar":
            return True
        if self.polarity == "unipolar":
            return False
        return self.param is not None and self.param.looks_bipolar

    @property
    def definition(self):
        """Name of the reusable component definition this control instantiates."""
        if self.widget == "switch":
            return "toggle" if self.param.kind == "bool" or len(self.param.choices) == 1 else "radio%d" % len(self.param.choices)
        pol = "Bi" if self.bipolar else "Uni"
        base = {"slider": "sliderWithFocus", "knob": "knob" + pol, "fader": "fader" + pol}[self.widget]
        return base + ("Menu" if self.overlay == "menu" else "")


class Art:
    """A picture placed anywhere on a page, behind the controls: a still image, a film strip whose frame follows a
    parameter (an illustration of the current mode, a display that follows a value), or an animated film strip."""
    def __init__(self, image, rect, param=None, frames=1, animated=False, visible=None):
        self.image, self.rect, self.param, self.frames, self.animated, self.visible = image, rect, param, frames, animated, visible


class Page:
    def __init__(self, name, controls, background="", art=()):
        self.name = name
        self.background = background  # optional PNG file name (project assets/ folder), drawn behind the controls
        self.controls = controls  # list of Control, at most 16, in reading order
        self.art = list(art)      # list of Art, drawn in order over the background and under the controls


def check_keys(where, d, allowed):
    for k in d:
        if k not in allowed:
            close = difflib.get_close_matches(k, allowed, n=1)
            fail(where, 'unknown key "%s".' % k,
                 "Allowed keys: " + ", ".join('"%s"' % a for a in allowed),
                 ('Did you mean "%s"?' % close[0]) if close else "")


def parse_visible_when(spec, table, where):
    if not isinstance(spec, dict):
        fail(where, '"visibleWhen" must be an object like {"param": "Mode", "choice": "Dual"} or {"param": "Mode", "index": 1}')
    check_keys(where, spec, ("param", "choice", "index"))
    if "param" not in spec:
        fail(where, '"visibleWhen" needs a "param" (the name of the choice/bool parameter it depends on)')
    p = table.lookup(spec["param"], where)
    if not p.is_discrete:
        fail(where, '"visibleWhen" parameter "%s" is kind "%s"; it must be a choice or bool parameter.' % (p.name, p.kind),
             "Only discrete parameters can drive IndexedEnabling. Choice/bool parameters: "
             + (", ".join('"%s"' % q.name for q in table.params if q.is_discrete) or "(none)"))
    if ("choice" in spec) == ("index" in spec):
        fail(where, '"visibleWhen" needs exactly one of "choice" (a label) or "index" (0-based number)')
    if "index" in spec:
        idx = spec["index"]
        if not isinstance(idx, int) or isinstance(idx, bool) or not (0 <= idx < len(p.choices)):
            fail(where, '"visibleWhen".index must be an integer in 0..%d for "%s" (choices: %s)'
                 % (len(p.choices) - 1, p.name, ", ".join('"%s"' % c for c in p.choices)))
        return (p, idx)
    label = spec["choice"]
    if not isinstance(label, str):
        fail(where, '"visibleWhen".choice must be a string label')
    if label in p.choices:
        return (p, p.choices.index(label))
    lowered = [c.lower() for c in p.choices]
    if label.lower() in lowered:
        return (p, lowered.index(label.lower()))
    fail(where, 'parameter "%s" has no choice "%s".' % (p.name, label),
         "Its choices are: " + ", ".join('"%s"' % c for c in p.choices))


def parse_art(spec, table, where):
    if not isinstance(spec, dict):
        fail(where, 'each "art" entry must be an object like {"image": "bell.png", "x": 343, "y": 45, "w": 278, "h": 258}')
    check_keys(where, spec, ART_KEYS)
    image = spec.get("image")
    if not isinstance(image, str) or not image.strip():
        fail(where, '"image" must be a PNG file name in the project\'s assets/ folder')
    rect = []
    for k in ("x", "y", "w", "h"):
        v = spec.get(k)
        if not isinstance(v, (int, float)) or isinstance(v, bool):
            fail(where, '"%s" must be a number (pixels on the 1280 x 628 page)' % k)
        rect.append(v)
    x, y, w, h = rect
    if w <= 0 or h <= 0 or x < 0 or y < 0 or x + w > SCREEN_W or y + h > SCREEN_H:
        fail(where, "the picture %g %g %g %g must lie inside the %d x %d page" % (x, y, w, h, SCREEN_W, SCREEN_H))
    param = table.lookup(spec["param"], where) if "param" in spec else None
    animated = spec.get("animated", False)
    if not isinstance(animated, bool):
        fail(where, '"animated" must be true or false')
    frames = spec.get("frames", 1)
    if not isinstance(frames, int) or isinstance(frames, bool) or frames < 1:
        fail(where, '"frames" must be a whole number >= 1 (frames in the vertical film strip)')
    if (param is not None or animated) and frames < 2:
        fail(where, 'a picture that follows a parameter or is animated needs "frames" (2 or more, stacked vertically)')
    if param is None and not animated and frames != 1:
        fail(where, '"frames" needs "param" (the parameter that picks the frame) or "animated": true')
    if param is not None and param.is_discrete and frames != len(param.choices):
        print('gen_ui: WARNING: %s has %d frames but "%s" has %d choices; give one frame per choice.'
              % (where, frames, param.name, len(param.choices)))
    visible = parse_visible_when(spec["visibleWhen"], table, where) if "visibleWhen" in spec else None
    return Art(os.path.basename(image), (x, y, w, h), param, frames, animated, visible)


def parse_control(spec, table, where):
    if isinstance(spec, str):
        if spec.strip().lower() == "empty" and spec not in table.by_name:
            return Control("empty")
        return Control("slider", param=table.lookup(spec, where))
    if not isinstance(spec, dict):
        fail(where, "each control must be a parameter name (string) or an object, got %s" % json.dumps(spec))
    check_keys(where, spec, CONTROL_KEYS)
    widget = spec.get("widget", "slider")
    if widget not in WIDGETS:
        fail(where, '"widget" must be one of %s, got %s' % (", ".join('"%s"' % w for w in WIDGETS), json.dumps(widget)))
    overlay = spec.get("overlay", "menu" if widget == "switch" else "knob")
    if overlay not in OVERLAYS:
        fail(where, '"overlay" must be "knob" or "menu", got %s' % json.dumps(overlay))
    polarity = spec.get("polarity", "auto")
    if polarity not in POLARITIES:
        fail(where, '"polarity" must be one of %s, got %s' % (", ".join('"%s"' % p for p in POLARITIES), json.dumps(polarity)))
    if "polarity" in spec and widget not in ("knob", "fader"):
        fail(where, '"polarity" only applies to "knob" and "fader" widgets (this control is a "%s")' % widget)
    visible = parse_visible_when(spec["visibleWhen"], table, where) if "visibleWhen" in spec else None
    if widget == "empty":
        return Control("empty", visible=visible)
    if widget == "text":
        text = spec.get("text")
        if not isinstance(text, str):
            fail(where, '"widget": "text" needs a "text" string (the heading to show in this slot)')
        return Control("text", text=text, visible=visible)
    if "param" not in spec:
        fail(where, 'control needs a "param" (parameter name); use "widget": "empty" for a blank slot')
    param = table.lookup(spec["param"], where)
    if widget == "switch":
        if not param.is_discrete:
            fail(where, '"switch" needs a bool or choice parameter; "%s" is kind "%s".' % (param.name, param.kind),
                 'Use "knob" or "fader" for continuous parameters, or make the parameter a choiceParam()/boolParam() in the code.')
        if len(param.choices) > MAX_SWITCH_CHOICES:
            fail(where, '"switch" fits at most %d choices in a slot; "%s" has %d.' % (MAX_SWITCH_CHOICES, param.name, len(param.choices)),
                 'Use {"param": "%s", "widget": "knob", "overlay": "menu"} instead (a themed knob that steps through the choices, with a menu of them on double-tap).' % param.name)
    return Control(widget, param=param, visible=visible, overlay=overlay, polarity=polarity)


LEVEL_WORDS = ("level", "volume", "vol", "mix", "wet", "dry", "send", "gain", "attack", "decay", "sustain", "release")


def themed_suggestion(param):
    """The kit widget to use instead of the generic slider for a parameter, as ui.json text."""
    if param.is_discrete:
        if len(param.choices) <= MAX_SWITCH_CHOICES:
            return '"widget": "switch"'
        return '"widget": "knob", "overlay": "menu"'
    if any(w in param.name.lower() for w in LEVEL_WORDS):
        return '"widget": "fader"'
    return '"widget": "knob"'


def warn_generic_sliders(pages):
    """A UI that uses the kit's knobs, faders and switches should not also have the MPC's plain generic sliders: they
    look out of place. Say which controls to change, and to what."""
    generic = [(pg, c) for pg in pages for c in pg.controls if c.widget == "slider" and c.param is not None]
    if not generic:
        return
    print('gen_ui: WARNING: %d control%s use the MPC\'s plain generic slider, which looks out of place beside the themed '
          'knobs, faders and switches. Give each a kit widget (a plain string entry, or "widget": "slider", is the generic slider):'
          % (len(generic), "" if len(generic) == 1 else "s"))
    for pg, c in generic:
        print('gen_ui:   page "%s": "%s" -> {"param": "%s", %s}' % (pg.name, c.param.name, c.param.name, themed_suggestion(c.param)))


def load_ui(path, table):
    try:
        with open(path, "r", encoding="utf-8") as f:
            data = json.load(f)
    except OSError as e:
        fail(None, "cannot read ui.json: %s" % e)
    except ValueError as e:
        fail(path, "not valid JSON (%s)" % e, "Check for trailing commas or comments; ui.json must be strict JSON.")
    if not isinstance(data, dict):
        fail(path, 'top level must be an object like {"pages": [...]}')
    check_keys(path, data, UI_KEYS)
    pages_spec = data.get("pages")
    if not isinstance(pages_spec, list) or not pages_spec:
        fail(path, '"pages" must be a non-empty array of pages ({"name": "...", "controls": [...]})')
    if len(pages_spec) > MAX_PAGES:
        fail(path, "%d pages given; the MPC supports at most %d tabs." % (len(pages_spec), MAX_PAGES))

    style = dict(DEFAULT_STYLE)
    if "style" in data:
        if not isinstance(data["style"], dict):
            fail(path + ' "style"', "must be an object of ARGB hex colours")
        check_keys(path + ' "style"', data["style"], tuple(DEFAULT_STYLE))
        for k, v in data["style"].items():
            if not (isinstance(v, str) and len(v) == 8 and all(ch in "0123456789abcdefABCDEF" for ch in v)):
                fail(path + ' "style"', '"%s" must be an 8-digit ARGB hex string like "ff1e1d1e", got %s' % (k, json.dumps(v)))
            style[k] = v.lower()
        for k in ("text", "muted"):
            ratio = contrast_ratio(style[k], style["background"])
            if ratio < MIN_CONTRAST:
                print('gen_ui: WARNING: %s "style": "%s" %s is %.1f:1 against the background %s; text needs at least '
                      '%.1f:1 to be read at arm\'s length and at an angle (docs/ui-design.md). Make it lighter.'
                      % (path, k, style[k], ratio, style["background"], MIN_CONTRAST))

    kit = parse_kit(data.get("kit"), path, "accent" in data.get("style", {}), style)

    knob_image = data.get("knobImage")
    if knob_image is not None and (not isinstance(knob_image, str) or not knob_image.strip()):
        fail(path, '"knobImage" must be a file name (a PNG film strip in the project\'s assets/ folder, which build.py copies into Plugin Skins/)')
    frames = data.get("knobFrames", 127)
    if not isinstance(frames, int) or isinstance(frames, bool) or frames < 2:
        fail(path, '"knobFrames" must be an integer >= 2 (number of frames in the film strip), got %s' % json.dumps(frames))

    pages = []
    for pi, pspec in enumerate(pages_spec):
        where = "%s pages[%d]" % (path, pi)
        if not isinstance(pspec, dict):
            fail(where, 'each page must be an object like {"name": "OSC", "controls": [...]}')
        check_keys(where, pspec, PAGE_KEYS)
        name = pspec.get("name", str(pi + 1))
        if not isinstance(name, str) or not name:
            fail(where, '"name" must be a non-empty string (the tab label)')
        if len(name) > 8:
            print('gen_ui: WARNING: %s name "%s" is longer than 8 characters and may be truncated on the tab.' % (where, name))
        controls_spec = pspec.get("controls", [])
        if not isinstance(controls_spec, list):
            fail(where, '"controls" must be an array')
        if len(controls_spec) > MAX_CONTROLS_PER_PAGE:
            fail(where, "has %d controls but a page is a 4 x 4 grid with at most %d slots."
                 % (len(controls_spec), MAX_CONTROLS_PER_PAGE),
                 "Split the controls over more pages (add another entry to \"pages\").")
        controls = [parse_control(c, table, "%s.controls[%d]" % (where, ci)) for ci, c in enumerate(controls_spec)]
        bg = pspec.get("background", "")
        if not isinstance(bg, str):
            fail(where, '"background" must be a PNG file name in the project\'s assets/ folder')
        art_spec = pspec.get("art", [])
        if not isinstance(art_spec, list):
            fail(where, '"art" must be an array of pictures')
        art = [parse_art(a, table, "%s.art[%d]" % (where, ai)) for ai, a in enumerate(art_spec)]
        pages.append(Page(name, controls, os.path.basename(bg), art))

    uses_kit = any(c.widget in KIT_WIDGETS for pg in pages for c in pg.controls)
    if kit is None and uses_kit:
        kit = {"theme": "mpc-red", "accent": style["accent"] if "accent" in data.get("style", {}) else None}
    if uses_kit:
        warn_generic_sliders(pages)
    if kit is not None and not uses_kit:
        print('gen_ui: NOTE: "kit" is set but no control uses "knob", "fader" or "switch"; nothing from the kit is drawn.')
    groups = data.get("qlinkGroups", "columns")
    if groups not in QLINK_GROUPS:
        fail(path, '"qlinkGroups" must be "columns" or "rows", got %s' % json.dumps(groups),
             "It says whether a Q-Link group of four is a column or a row of the 4 x 4 grid.")
    mpe_cfg = parse_mpe_option(data.get("mpe"), pages, path)
    return pages, style, knob_image, frames, kit, groups, mpe_cfg


def parse_kit(spec, path, accent_in_style, style):
    """Returns None or {"theme": name, "accent": ARGB-or-None}. Also aligns the focus-ring accent with the kit."""
    if spec is None:
        return None
    try:
        import make_ui_kit
    except ImportError:
        fail(path, '"kit" needs tools/make_ui_kit.py next to gen_ui.py')
    where = path + ' "kit"'
    if isinstance(spec, str):
        spec = {"theme": spec}
    if not isinstance(spec, dict):
        fail(where, 'must be a theme name like "mpc-red" or an object like {"theme": "amber"} / {"accent": "ff19c6e0"}')
    check_keys(where, spec, KIT_KEYS)
    theme = spec.get("theme", "mpc-red")
    if theme not in make_ui_kit.THEMES:
        fail(where, 'unknown theme %s.' % json.dumps(theme), "Themes: " + ", ".join('"%s"' % t for t in sorted(make_ui_kit.THEMES)))
    accent = spec.get("accent")
    if accent is not None:
        if not (isinstance(accent, str) and len(accent) == 8 and all(ch in "0123456789abcdefABCDEF" for ch in accent)):
            fail(where, '"accent" must be an 8-digit ARGB hex string like "ff19c6e0", got %s' % json.dumps(accent))
        accent = accent.lower()
    elif accent_in_style:
        accent = style["accent"]
    if not accent_in_style:
        # The focus ring follows the kit colour unless style.accent was set explicitly.
        style["accent"] = accent or make_ui_kit.THEMES[theme].lower()
    return {"theme": theme, "accent": accent}


def auto_pages(params):
    pages = []
    for start in range(0, len(params), MAX_CONTROLS_PER_PAGE):
        chunk = params[start:start + MAX_CONTROLS_PER_PAGE]
        pages.append(Page(str(len(pages) + 1), [Control("slider", param=p) for p in chunk]))
    if len(pages) > MAX_PAGES:
        fail(None, "the plugin has %d parameters, which needs %d pages; the MPC supports at most %d tabs."
             % (len(params), len(pages), MAX_PAGES), "Write a ui.json that lays out only the parameters you need.")
    return pages


# --------------------------------------------------------------------------------------------
# TUI.json building blocks (shapes mirror the firmware's generic skins)
# --------------------------------------------------------------------------------------------
def action(on_action, handler, handle_name, additional=""):
    return obj(("version", 1), ("onAction", on_action), ("handler", handler),
               ("handleName", handle_name), ("additionalData", additional))


def background_data(colour, image=""):
    def side():
        return obj(("version", 1), ("colour", colour), ("image", image))
    return obj(("version", 1), ("focussed", side()), ("unfocussed", side()))


def component_definition(actions, children, bg_colour, ignore_mouse=False, bg_image=""):
    return obj(("version", 2), ("actions", actions), ("backgroundData", background_data(bg_colour, bg_image)),
               ("ignoreMousePresses", ignore_mouse), ("disableCoarseDataWheel", False),
               ("componentsData", children))


def entry(name, type_name, data, bounds, accepts_focus, show_invalid, when_visible, remap=(), invalidating=None):
    bounds_pairs = [("version", 2 if invalidating else 1), ("acceptsHWFocus", accepts_focus),
                    ("showWhenDataModelInvalid", show_invalid), ("whenVisible", when_visible),
                    ("boundsType", "Absolute"), ("bounds", bounds)]
    if invalidating:
        bounds_pairs.append(("additionalInvalidatingHandles", list(invalidating)))
    return obj(("version", 2),
               ("componentData", obj(("version", 1), ("name", name), ("type", type_name), ("data", data))),
               ("handle remapping", obj(("version", 1), ("map", [obj(("key", k), ("value", v)) for k, v in remap]))),
               ("bounds", Obj(bounds_pairs)))


def slider_data():
    return obj(("version", 1), ("handleName", "Data"))


def knob_filmstrip_data(image, frames, drag=None):
    pairs = [("version", 3 if drag else 2), ("knobType", "FilmStrip"), ("filmStrip", image), ("numFrames", frames),
             ("invert", False)]
    if drag:
        pairs.append(("dragOrientation", drag))
    pairs.append(("handleName", "Data"))
    return Obj(pairs)


def button_data(on_image, off_image, button_id, group_size):
    return obj(("version", 2), ("onImage", on_image), ("offImage", off_image), ("buttonId", button_id),
               ("numButtonsInGroup", group_size), ("handleName", "Data"), ("gestureBehaviour", "Instant"))


HIT_IMAGE = "hit_area.png"      # the kit's fully transparent picture


def hit_button(name, button_id, group_size, bounds, remap=(), invalidating=None, show_invalid="Show"):
    """An invisible button placed LAST over a button and its caption. Every entry takes the taps inside its
    rectangle, and a later entry is on top of an earlier one, so a Label (or Image) drawn over a button makes that
    part of the button dead. The visible button and its text go first; this takes the taps for both. Its images are
    the kit's transparent hit_area.png: a touch Button with no images draws a default box with its name in it."""
    return entry(name, "Button", button_data(HIT_IMAGE, HIT_IMAGE, button_id, group_size), bounds, "No", show_invalid,
                 "Always", remap, invalidating)


def label_data(label_type, colour, height=30.0, justification="left", text=None, weight="Regular"):
    pairs = [("version", 1),
             ("textStyle", obj(("version", 1),
                               ("font", obj(("version", 1), ("name", FONT_NAME), ("style", weight), ("height", float(height)))),
                               ("colour", colour), ("justification", justification), ("case", "Original"))),
             ("type", label_type), ("handleName", "Data")]
    if text is not None:
        pairs.append(("text", text))
    return Obj(pairs)


def focus_data(accent):
    return obj(("version", 1), ("backgroundColour", "19ffffff"), ("outlineColour", accent),
               ("backgroundInset", 4.0), ("outlineThickness", 1.0))


def focus_lost_action():
    return action("Focus Lost", "Focus Lost", "Focus Lost", "")


def knob_overlay_data(bipolar=False):
    return obj(("version", 2), ("version", 1), ("actions", [focus_lost_action()]),
               ("overlayType", "Knob With Header"), ("scaleType", "Linear"),
               ("polarityType", "Bipolar" if bipolar else "Unipolar"),
               ("showMinusSign", True), ("handleName", "Data"))


def menu_overlay_data():
    return obj(("version", 1), ("version", 1), ("actions", [focus_lost_action()]),
               ("withNumbers", False), ("handleName", "Data"))


def control_actions(overlay_name, double_click=True):
    acts = [action("Mouse Down", "Q-Link", "Data", "")]
    if double_click:
        acts.append(action("Double Click", "Show Overlay", "Data", overlay_name))
    acts.append(action("Enter Pressed", "Show Overlay", "Data", overlay_name))
    return acts


def slot_bounds_str():
    return "0 0 %d %d" % (SLOT_W, SLOT_H)


def focus_child(style, size=None):
    bounds = "0 0 %d %d" % size if size else slot_bounds_str()
    return entry("focus", "Focus", focus_data(style["accent"]), bounds, "No", "Show", "WhenFocussed")


def slider_component(style, overlay_name):
    children = [focus_child(style),
                entry("slider", "Slider", slider_data(), "15 15 248 77", "No", "Show", "Always")]
    return component_definition(control_actions(overlay_name), children, "00000000")


def knob_component(style, overlay_name, knob_image, frames, bipolar=False):
    """A knob slot. knob_image: (file, frames, size) for a film strip, or None for the generic knob."""
    if knob_image:
        image, frames, size = knob_image
        knob = knob_filmstrip_data(image, frames)
        kx = ky = (107 - size) // 2 if size <= 107 else 0
        tx, tw = kx + size + 12, 266 - kx - size - 12
        children = [focus_child(style),
                    entry("knob", "Knob", knob, "%d %d %d %d" % (kx, ky, size, size), "No", "Show", "Always"),
                    entry("name", "Label", label_data("Name", style["muted"], 26.0), "%d 12 %d 36" % (tx, tw), "No", "Show", "Always"),
                    entry("value", "Label", label_data("Value", style["text"], 30.0), "%d 52 %d 42" % (tx, tw), "No", "Show", "Always")]
    else:
        knob = obj(("version", 5), ("knobType", "GenericLegacy"), ("polarity", "BiPolar" if bipolar else "UniPolar"),
                   ("dragOrientation", "Vertical"), ("handleName", "Data"))
        children = [focus_child(style),
                    entry("knob", "Knob", knob, "15 15 77 77", "No", "Show", "Always"),
                    entry("name", "Label", label_data("Name", style["muted"], 26.0), "104 14 160 38", "No", "Show", "Always"),
                    entry("value", "Label", label_data("Value", style["text"], 30.0), "104 54 160 40", "No", "Show", "Always")]
    return component_definition(control_actions(overlay_name), children, "00000000")


def fader_component(style, overlay_name, image, frames):
    """A horizontal film-strip fader (248 x 48: the track and cap with room round them, so it is a 48 px touch target)
    under a name / value header. Drawn by the Knob widget with a horizontal drag."""
    children = [focus_child(style),
                entry("name", "Label", label_data("Name", style["muted"], 24.0), "15 6 135 34", "No", "Show", "Always"),
                entry("value", "Label", label_data("Value", style["text"], 26.0, "right"), "150 6 113 34", "No", "Show", "Always"),
                entry("fader", "Knob", knob_filmstrip_data(image, frames, "Horizontal"), "15 50 248 48", "No", "Show", "Always")]
    return component_definition(control_actions(overlay_name), children, "00000000")


def toggle_component(style, overlay_name):
    """A bool switch: name and value text on the left, a pill toggle (Button widget) on the right."""
    children = [focus_child(style),
                entry("name", "Label", label_data("Name", style["muted"], 26.0), "15 12 170 36", "No", "Show", "Always"),
                entry("value", "Label", label_data("Value", style["text"], 30.0), "15 52 170 42", "No", "Show", "Always"),
                entry("toggle", "Button", button_data("toggle_on.png", "toggle_off.png", 1, 1), "186 20 84 68", "No", "Show", "Always")]
    return component_definition(control_actions(overlay_name, double_click=False), children, "00000000")


def radio_component(style, overlay_name, n):
    """An n-way choice switch: name on top, n segment buttons below (their captions are added by the tab)."""
    width, xs = SEGMENTS[n]
    children = [focus_child(style),
                entry("name", "Label", label_data("Name", style["muted"], 24.0), "15 4 248 34", "No", "Show", "Always")]
    for i, x in enumerate(xs):
        children.append(entry("seg %d" % i, "Button", button_data("seg%d_on.png" % n, "seg%d_off.png" % n, i, n),
                              "%d %d %d %d" % (x, SEGMENT_Y, width, SEGMENT_H), "No", "Show", "Always"))
    return component_definition(control_actions(overlay_name, double_click=False), children, "00000000")


def overlay_component(type_name, data, bg_colour):
    child = entry("overlay", type_name, data, "0 0 1280 800", "No", "Show", "Always")
    return component_definition([], [child], bg_colour, ignore_mouse=True)


# --------------------------------------------------------------------------------------------
# MPE settings page (plugins that call enableMpe(): params.json has "mpe": true)
#
# One sub-page, "MPE", on the function key of a host page (the first page unless ui.json "mpe" says otherwise), laid
# out like the desktop MPE pop-up (gui_builder.mpe_popup()) and the MPC's own MPE synths: a header with Back and the
# title; then MIDI Settings (MPE On and Param Lock in its heading row, the lock keeping both; Lower / Upper Zone boxed
# on the left, Channels and Bend Range +/- on the right) and MPE Performance (Param Lock; Press and Slide side by side, or one row per expression for a synth
# with an arpeggiator, then Arp Bend to Octave). Sub-tab 0 is the host page, 1 the MPE page; the host page's "MPE"
# button and the Back button switch between them through the MPC's "CurrentSubTab" handle, and pressing the function
# key again also does.
# --------------------------------------------------------------------------------------------
MPE_NAMES = {   # role -> the fixed parameter name enableMpe() gives it (framework/mpc_mpe.h)
    "lock": "MPE Parameter Lock", "on": "MPE On", "zone": "MPE Zone", "channels": "MPE Channels",
    "bend": "MPE Bend Range", "perfLock": "MPE Perf Param Lock",
    "pressOn": "MPE Press On", "pressDest": "MPE Press Dest", "pressDepth": "MPE Press Depth",
    "slideOn": "MPE Slide On", "slideDest": "MPE Slide Dest", "slideDepth": "MPE Slide Depth",
    "arpBend": "MPE Arp Bend to Oct",
    "arpPressOn": "MPE Arp Press On", "arpPressDest": "MPE Arp Press Dest", "arpPressDepth": "MPE Arp Press Depth",
    "arpSlideOn": "MPE Arp Slide On", "arpSlideDest": "MPE Arp Slide Dest", "arpSlideDepth": "MPE Arp Slide Depth",
}
MPE_REQUIRED = ("lock", "on", "zone", "channels", "bend", "perfLock")
MPE_ROWS = (("Press", "press", True), ("Slide", "slide", True), ("Arp Press", "arpPress", False),
            ("Arp Slide", "arpSlide", False))      # title, role prefix, bipolar depth
MPE_KEYS = ("page", "button")
MPE_BUTTON_KEYS = ("x", "y")
MPE_BUTTON_SIZE = (120, 32)
MPE_BUTTON_POS = (1141, 2)      # top right, above the slot grid (which starts at y 45; Q-Link rectangles at 35)
MPE_TAB_NAME = "MPE"
MPE_SUBTABS = 2                 # the host page (sub-tab 0) and the MPE page (1)
MPE_FIELD = {"blocks": (588, 58, "mpe_field.png"), "rows": (462, 48, "mpe_field_row.png")}   # Dest. / Depth boxes
MPE_INT_RANGES = {"channels": (1, 15), "bend": (0, 96)}   # when params.json predates "min"/"max"
MPE_MUTED = "ffa8a8ac"          # field captions ("Dest.", "Depth") on the lighter field boxes


class MpeSpec:
    """The MPE parameters a plugin has: role -> Param, and the Performance rows that exist."""
    def __init__(self, by_role):
        self.p = by_role
        self.rows = []   # (title, on, dest or None, depth or None, bipolar)
        for title, pre, bipolar in MPE_ROWS:
            if pre + "On" in by_role:
                self.rows.append((title, by_role[pre + "On"], by_role.get(pre + "Dest"), by_role.get(pre + "Depth"), bipolar))
        self.arp_bend = by_role.get("arpBend")
        # Press and Slide fit side by side as blocks (like the desktop pop-up); a synth with an arpeggiator has four
        # expressions, which only fit the touch page as one row each.
        self.layout = "rows" if len(self.rows) > 2 else "blocks"

    @property
    def params(self):
        return list(self.p.values())


def detect_mpe(params, flag):
    """MpeSpec when the plugin has the standard MPE parameters (params.json "mpe": true), else None."""
    by_name = {p.name: p for p in params}
    by_role = {role: by_name[name] for role, name in MPE_NAMES.items() if name in by_name}
    missing = [MPE_NAMES[r] for r in MPE_REQUIRED if r not in by_role]
    if flag and missing:
        print('gen_ui: WARNING: params.json says the plugin supports MPE but it lacks the standard MPE parameters %s; '
              'no MPE settings page is generated. Call enableMpe() rather than declaring them by hand.'
              % ", ".join('"%s"' % n for n in missing))
        return None
    if missing:
        return None
    return MpeSpec(by_role)


def parse_mpe_option(spec, pages, path):
    """ui.json "mpe": false, or {"page": <name or 0-based index>, "button": true | false | {"x": .., "y": ..}}.
    Returns {"enabled", "page" (index), "button" (x, y) or None, "given"}."""
    where = path + ' "mpe"'
    cfg = {"enabled": True, "page": 0, "button": MPE_BUTTON_POS, "given": spec is not None}
    if spec is None or spec is True:
        return cfg
    if spec is False:
        cfg["enabled"] = False
        return cfg
    if not isinstance(spec, dict):
        fail(where, 'must be false (no MPE settings page) or an object like {"page": "OSC", "button": {"x": 1141, "y": 2}}')
    check_keys(where, spec, MPE_KEYS)
    page = spec.get("page", 0)
    names = [pg.name for pg in pages]
    if isinstance(page, bool) or not isinstance(page, (int, str)):
        fail(where, '"page" must be a page name or a 0-based page index')
    if isinstance(page, int):
        if not 0 <= page < len(pages):
            fail(where, '"page" %d is out of range: there are %d pages (0..%d)' % (page, len(pages), len(pages) - 1))
        cfg["page"] = page
    elif page in names:
        cfg["page"] = names.index(page)
    else:
        lowered = [n.lower() for n in names]
        if page.lower() not in lowered:
            close = difflib.get_close_matches(page, names, n=1)
            fail(where, 'no page named "%s".' % page, "Pages: " + ", ".join('"%s"' % n for n in names),
                 ('Did you mean "%s"?' % close[0]) if close else "")
        cfg["page"] = lowered.index(page.lower())
    button = spec.get("button", True)
    if button is False:
        cfg["button"] = None
    elif isinstance(button, dict):
        check_keys(where + ' "button"', button, MPE_BUTTON_KEYS)
        pos = []
        for k, d in zip(("x", "y"), MPE_BUTTON_POS):
            v = button.get(k, d)
            if not isinstance(v, (int, float)) or isinstance(v, bool):
                fail(where + ' "button"', '"%s" must be a number (pixels on the 1280 x 628 page)' % k)
            pos.append(v)
        x, y = pos
        w, h = MPE_BUTTON_SIZE
        if x < 0 or y < 0 or x + w > SCREEN_W or y + h > SCREEN_H:
            fail(where + ' "button"', "the %d x %d button at %g, %g must lie inside the %d x %d page" % (w, h, x, y, SCREEN_W, SCREEN_H))
        cfg["button"] = (x, y)
    elif button is not True:
        fail(where, '"button" must be true (top right), false (no button: the function key still cycles to the MPE '
                    'pages) or {"x": .., "y": ..}')
    return cfg


def mpe_stepped_strings(role, p):
    """Value names for an MPE whole-number parameter shown as a menu (Channels, Bend Range)."""
    lo, hi = MPE_INT_RANGES[role]
    if p.kind == "int" and isinstance(p.min, int) and isinstance(p.max, int):
        lo, hi = p.min, p.max
    return [str(v) for v in range(lo, hi + 1)]


def mpe_replacements(mpe):
    """replacementStrings for the MPE parameters the pages show: choices, switches, and Channels / Bend Range as
    numbered steps (so the menu overlay lists them and the Q-Link knob steps through them)."""
    out = {}
    for role, p in mpe.p.items():
        if p.is_discrete:
            out[p.index] = list(p.choices)
        elif role in MPE_INT_RANGES:
            out[p.index] = mpe_stepped_strings(role, p)
    return out


def mpe_definitions(style, mpe, overlays=""):
    """The reusable components of the MPE page (those the plugin's MPE parameters need). overlays: a prefix for the
    overlay definitions they open ("mpe " when added to a hand-written skin, whose own overlays may differ)."""
    acc, text = style["accent"], style["text"]
    q_link = action("Mouse Down", "Q-Link", "Data", "")
    toggle = action("Enter Pressed", "Toggle Switch", "Data", "")

    def menu_actions():
        # A tap selects the control's Q-Link bank and opens the menu (several actions per event run in order).
        return [q_link, action("Mouse Down", "Show Overlay", "Data", overlays + "menu overlay"),
                action("Enter Pressed", "Show Overlay", "Data", overlays + "menu overlay")]

    def show(name, type_, data, bounds, remap=()):
        return entry(name, type_, data, bounds, "No", "Show", "Always", remap)

    def caption(text_, bounds, height=26.0, colour=None, weight="Regular", just="horizontallyCentred verticallyCentred"):
        return show(text_, "Label", label_data("Text", colour or text, height, just, text_, weight), bounds)

    defs = []
    defs.append(("mpeToggle", component_definition(     # MPE On and each expression's on/off (rows are 52 px apart)
        [q_link, toggle],
        [focus_child(style, (96, 48)),
         show("switch", "Button", button_data("mpe_switch_on.png", "mpe_switch_off.png", 1, 1), "4 2 88 44"),
         hit_button("switch tap", 1, 1, "0 0 96 48")], "00000000")))     # a 96 x 48 tap area round the 88 x 44 picture
    # Buttons with a caption: the button (it shows the state), the caption over it, then an invisible button over
    # both that takes the taps (a caption on top would otherwise swallow them: hit_button()).
    defs.append(("mpeLock", component_definition(
        [toggle],
        [focus_child(style, (213, 58)),
         show("lock", "Button", button_data("mpe_lock_on.png", "mpe_lock_off.png", 1, 1), "4 2 205 54"),
         caption("Param Lock", "24 2 130 54", 24.0, weight="SemiBold", just="left verticallyCentred"),
         hit_button("lock tap", 1, 1, "0 0 213 58")], "00000000")))
    zone = [focus_child(style, (480, 124)),
            show("box", "Image", obj(("version", 2), ("imageType", "Regular"), ("colour", "0"), ("image", "mpe_zonebox.png")),
                 "0 0 480 124")]
    for i, y in enumerate((8, 62)):
        zone.append(show("zone %d" % i, "Button", button_data("mpe_zonev_on.png", "mpe_zonev_off.png", i, 2), "8 %d 464 54" % y))
    for label, y in (("Lower Zone", 8), ("Upper Zone", 62)):
        zone.append(caption(label, "8 %d 464 54" % y, 26.0, weight="SemiBold"))
    for i, y in enumerate((8, 62)):
        zone.append(hit_button("zone %d tap" % i, i, 2, "8 %d 464 54" % y))
    defs.append(("mpeZone", component_definition([q_link], zone, "00000000")))
    octs = [focus_child(style, (814, 62))]
    for i, x in enumerate((4, 275, 546)):
        octs.append(show("oct %d" % i, "Button", button_data("mpe_oct_on.png", "mpe_oct_off.png", i, 3), "%d 4 264 54" % x))
    for label, x in (("Off", 4), ("1 Oct Max", 275), ("2 Oct Max", 546)):
        octs.append(caption(label, "%d 4 264 54" % x, 26.0, weight="SemiBold"))
    for i, x in enumerate((4, 275, 546)):
        octs.append(hit_button("oct %d tap" % i, i, 3, "%d 4 264 54" % x))
    if mpe.arp_bend is not None:
        defs.append(("mpeOct", component_definition([], octs, "00000000")))

    def chevron(x, h):
        return show("chevron", "Image", obj(("version", 2), ("imageType", "Regular"), ("colour", "0"), ("image", "mpe_chevron.png")),
                    "%d %d 24 14" % (x, (h - 14) // 2))

    def box(image, w, h):
        return show("box", "Image", obj(("version", 2), ("imageType", "Regular"), ("colour", "0"), ("image", image)),
                    "0 0 %d %d" % (w, h))

    # Channels / Bend Range +/-: a boxed row (its caption is a Label on the page), the value and a chevron at the right.
    defs.append(("mpeMenuBox", component_definition(
        menu_actions(),
        [focus_child(style, (696, 58)), box("mpe_menubox.png", 696, 58),
         show("value", "Label", label_data("Value", text, 28.0, "right verticallyCentred"), "300 0 330 58"),
         chevron(650, 58)], "00000000")))
    fw, fh, field = MPE_FIELD[mpe.layout]
    if any(r[2] is not None for r in mpe.rows):
        defs.append(("mpeDest", component_definition(
            menu_actions(),
            [focus_child(style, (fw, fh)), box(field, fw, fh),
             caption("Dest.", "20 0 100 %d" % fh, 26.0, MPE_MUTED, just="left verticallyCentred"),
             show("value", "Label", label_data("Value", text, 28.0, "right verticallyCentred"), "120 0 %d %d" % (fw - 176, fh)),
             chevron(fw - 44, fh)], "00000000")))
    depths = {("mpeDepthBi" if r[4] else "mpeDepthUni") for r in mpe.rows if r[3] is not None}
    for name, strip, overlay in (("mpeDepthBi", "mpe_depth_bi.png", "knob overlay bipolar"),
                                 ("mpeDepthUni", "mpe_depth_uni.png", "knob overlay")):
        if name not in depths:
            continue
        defs.append((name, component_definition(
            control_actions(overlays + overlay),
            [focus_child(style, (fw, fh)), box(field, fw, fh),
             caption("Depth", "20 0 100 %d" % fh, 26.0, MPE_MUTED, just="left verticallyCentred"),
             show("depth", "Knob", knob_filmstrip_data(strip, 127, "Horizontal"), "120 %d 180 48" % ((fh - 48) // 2)),
             show("value", "Label", label_data("Value", text, 26.0, "right verticallyCentred"), "310 0 %d %d" % (fw - 330, fh))],
            "00000000")))
    return defs


def mpe_text(text, bounds, height, colour, weight="Regular", just="left verticallyCentred"):
    """Fixed text on an MPE page (a Label at the tab root, bound to Parameter 0 so it draws)."""
    return entry("text " + text, "Label", label_data("Text", colour, height, just, text, weight), bounds, "No", "Show",
                 "Always", remap=[("Data", "Parameter 0")])


def mpe_image(name, image, bounds):
    return entry(name, "Image", obj(("version", 2), ("imageType", "Regular"), ("colour", "0"), ("image", image)), bounds,
                 "No", "Show", "Always")


def mpe_control(name, definition, param, bounds):
    return entry(name, definition, obj(("version", 1), ("handleName", "Data")), bounds, "Yes", "Hide", "Always",
                 remap=[("Data", param.handle)])


def mpe_dimmer(name, image, on_param, bounds):
    """A translucent cover shown while a switch is off; tapping it turns the switch on (as on the AIR synths)."""
    return entry(name, "Button", button_data(image, image, 1, 1), bounds, "No", "Show", "Always",
                 remap=[("Data", on_param.handle)], invalidating=["IndexedEnabling/0/2/%s" % on_param.handle])


def mpe_nav(n_subtabs=MPE_SUBTABS):
    """The MPE page's way back: a Back button to the host page (sub-tab 0 of n_subtabs on its function key)."""
    return [entry("Back", "Button", button_data("mpe_back.png", "mpe_back.png", 0, n_subtabs), "7 0 76 76", "No",
                  "Show", "Always", remap=[("Data", "CurrentSubTab")])]


def mpe_button_entries(mpe, style, pos, sub=1, n_subtabs=MPE_SUBTABS, obstacles=()):
    """The "MPE" button on the host page: opens the MPE sub-page (sub-tab `sub` of n_subtabs); its lamp shows
    whether MPE is on. The picture, lamp and caption are drawn first and an invisible button over them takes the
    taps, over a slightly larger area (mpe_button_hit_area())."""
    x, y = pos
    w, h = MPE_BUTTON_SIZE
    hx, hy, hw, hh = mpe_button_hit_area(pos, obstacles)
    return [mpe_image("MPE button", "mpe_open_off.png", "%g %g %d %d" % (x, y, w, h)),
            entry("MPE lamp", "Image", obj(("version", 2), ("imageType", "FilmStrip"), ("colour", "0"), ("image", "mpe_led.png"),
                                           ("numFrames", 2), ("handleName", "Data")),
                  "%g %g 16 16" % (x + 16, y + (h - 16) / 2.0), "No", "Show", "Always", remap=[("Data", mpe.p["on"].handle)]),
            mpe_text("MPE", "%g %g 70 %d" % (x + 42, y, h), 22.0, style["text"], "Bold"),
            hit_button("MPE button tap", sub, n_subtabs, "%g %g %g %g" % (hx, hy, hw, hh), remap=[("Data", "CurrentSubTab")])]


# left, top, right, bottom: the MPE button takes taps beyond its picture, down to the slot grid, so its tap area is at
# least 48 px tall (the minimum touch target, docs/ui-design.md) though the 32 px picture fits above the grid.
MPE_BUTTON_PAD = (10, 4, 10, 16)
FOCUS_INSET = 4                     # a slot's outer 4 px: inside its focus ring, nothing there to tap


def mpe_button_hit_area(pos, obstacles=()):
    """The MPE button's tap area: its picture plus up to MPE_BUTTON_PAD, kept on the screen and, side by side, clear
    of the page's controls (obstacles: "x y w h" strings or tuples)."""
    x, y = pos
    w, h = MPE_BUTTON_SIZE
    boxes = [tuple(float(v) for v in (o.split() if isinstance(o, str) else o)) for o in obstacles]

    def clear(x0, y0, x1, y1):
        return not any(min(x1, bx + bw) - max(x0, bx) > 0 and min(y1, by + bh) - max(y0, by) > 0
                       for bx, by, bw, bh in boxes)
    x0, y0, x1, y1 = x, y, x + w, y + h
    for side, pad in enumerate(MPE_BUTTON_PAD):
        for d in range(int(pad), 0, -1):       # as far as it stays clear, up to the full pad
            nx0, ny0, nx1, ny1 = (max(0, x0 - d) if side == 0 else x0, max(0, y0 - d) if side == 1 else y0,
                                  min(SCREEN_W, x1 + d) if side == 2 else x1, min(SCREEN_H, y1 + d) if side == 3 else y1)
            if clear(nx0, ny0, nx1, ny1):
                x0, y0, x1, y1 = nx0, ny0, nx1, ny1
                break
    return x0, y0, x1 - x0, y1 - y0


def warn_mpe_button(page, pos, groups):
    """The MPE button must not cover a control slot or cut into a Q-Link rectangle of its page."""
    x, y = pos
    w, h = MPE_BUTTON_SIZE
    for r in qlink_rects(page, groups):
        rx, ry, rw, rh = [float(v) for v in r.split()]
        if min(x + w, rx + rw) - max(x, rx) > 0 and min(y + h, ry + rh) - max(y, ry) > 0:
            print('gen_ui: WARNING: the MPE button at %g, %g (%d x %d) overlaps a Q-Link rectangle (%s) on page "%s"; '
                  'move it with "mpe": {"button": {"x": .., "y": ..}} (above the grid: y 2 fits)' % (x, y, w, h, r, page.name))
            return


def rect_around(bounds_list, pad=QLINK_PAD):
    """A Q-Link rectangle enclosing the given "x y w h" strings with the same gap on every side."""
    boxes = [[float(v) for v in b.split()] for b in bounds_list]
    x0, y0 = min(b[0] for b in boxes) - pad, min(b[1] for b in boxes) - pad
    x1, y1 = max(b[0] + b[2] for b in boxes) + pad, max(b[1] + b[3] for b in boxes) + pad
    x0, y0, x1, y1 = max(x0, 2), max(y0, 2), min(x1, SCREEN_W - 2), min(y1, SCREEN_H - 2)
    return "%d %d %d %d" % (x0, y0, x1 - x0, y1 - y0)


def bounds_of(e):
    return dict(dict(e)["bounds"])["bounds"]


def mpe_tab(mpe, style, n_subtabs=MPE_SUBTABS):
    """The MPE page, laid out like the desktop pop-up (all y values on the 1280 x 628 page):
        0..76     Back, "MPE"
        80..618   panel: MIDI Settings (heading, MPE On and Param Lock; zone box left, Channels / Bend Range right),
                  a rule, MPE Performance (heading and Param Lock; the expressions; Arp Bend to Octave)
    Everything below the MIDI Settings heading row is dimmed while MPE is off (a tap on the cover turns it on), and an expression's Dest. /
    Depth while its switch is off. Returns (children, Q-Link rectangles, {Q-Link number: Param})."""
    p, text = mpe.p, style["text"]
    L, R = 40, 1240                                  # content edges inside the panel
    head = [mpe_text("MPE", "92 0 400 76", 40.0, text, "Bold")]
    midi = [mpe_control("MPE Zone", "mpeZone", p["zone"], "%d 148 480 124" % L),
            mpe_control("MPE Channels", "mpeMenuBox", p["channels"], "544 148 696 58"),
            mpe_control("MPE Bend Range", "mpeMenuBox", p["bend"], "544 214 696 58")]
    # MIDI Settings' Param Lock also keeps MPE On, so MPE On sits in the same heading row, beside it.
    lock_x = R + 4 - 213
    on_x = lock_x - 28 - 88                          # the switch (88 x 44) ends 28 px before the Param Lock
    body = [mpe_text("MIDI Settings", "%d 86 400 50" % L, 30.0, text, "Bold"),
            mpe_text("MPE On", "%d 82 170 58" % (on_x - 182), 28.0, text, "SemiBold", "right verticallyCentred"),
            mpe_control("MPE On", "mpeToggle", p["on"], "%d 87 96 48" % (on_x - 4)),
            mpe_control("MPE Parameter Lock", "mpeLock", p["lock"], "%d 82 213 58" % lock_x)] + midi
    body += [mpe_text("Channels", "564 148 260 58", 28.0, text),
             mpe_text("Bend Range +/-", "564 214 260 58", 28.0, text),
             mpe_image("rule", "mpe_rule.png", "%d 281 %d 2" % (L, R - L)),
             mpe_text("MPE Performance", "%d 286 500 50" % L, 30.0, text, "Bold"),
             mpe_control("MPE Perf Param Lock", "mpeLock", p["perfLock"], "%d 282 213 58" % (R + 4 - 213))]
    # Q-Link rectangles enclose the knob-controlled parts only (not the headings and Param Locks), evenly.
    rects = [rect_around([bounds_of(e) for e in midi], pad=6)]
    qlinks = {13: p["on"], 9: p["zone"], 5: p["channels"], 1: p["bend"]}

    def switch(param, x, y):
        # mpeToggle draws its switch 4, 2 into a 96 x 48 control: the switch itself lands at x, y (88 x 44).
        return mpe_control(param.name, "mpeToggle", param, "%d %d 96 48" % (x - 4, y - 2))

    y0 = 348
    groups = []                                      # the controls of each expression, for its Q-Link rectangle
    if mpe.layout == "blocks":
        bw = (R - L - 24) // 2                       # 588: Press and Slide side by side
        for i, (title, on, dest, depth, bipolar) in enumerate(mpe.rows):
            bx = L + i * (bw + 24)
            block = [switch(on, bx, y0 + 2), mpe_text(title, "%d %d 300 48" % (bx + 104, y0), 28.0, text, "SemiBold")]
            fy = y0 + 54
            if dest is not None:
                block.append(mpe_control(dest.name, "mpeDest", dest, "%d %d %d 58" % (bx, fy, bw)))
                fy += 64
            if depth is not None:
                block.append(mpe_control(depth.name, "mpeDepthBi" if bipolar else "mpeDepthUni", depth,
                                         "%d %d %d 58" % (bx, fy, bw)))
            groups.append([(on, dest, depth)])
            rects.append(rect_around([bounds_of(e) for e in block], pad=8))
            if dest is not None or depth is not None:
                block.append(mpe_dimmer(title + " off", "mpe_dim_block.png", on, "%d %d %d 122" % (bx, y0 + 54, bw)))
            body += block
    else:
        fw, fh = MPE_FIELD["rows"][:2]               # 462 x 48: Dest. at 300, Depth at 778
        for i, (title, on, dest, depth, bipolar) in enumerate(mpe.rows):
            y = y0 + i * (fh + 4)
            row = [switch(on, L, y + 2), mpe_text(title, "%d %d 160 %d" % (L + 96, y, fh), 28.0, text, "SemiBold")]
            if dest is not None:
                row.append(mpe_control(dest.name, "mpeDest", dest, "300 %d %d %d" % (y, fw, fh)))
            if depth is not None:
                row.append(mpe_control(depth.name, "mpeDepthBi" if bipolar else "mpeDepthUni", depth,
                                       "%d %d %d %d" % (R - fw, y, fw, fh)))
            if i < 2 or len(groups) < 3:             # the arpeggiator's two rows share the last Q-Link column
                groups.append([])
                group_bounds = []
            groups[-1].append((on, dest, depth))
            group_bounds += [bounds_of(e) for e in row]
            if i < 2 or i == len(mpe.rows) - 1:
                rects.append(rect_around(group_bounds, pad=2))   # rows are 4 px apart: rectangles must not overlap
            if dest is not None or depth is not None:
                row.append(mpe_dimmer(title + " off", "mpe_dim_rowfields.png", on, "300 %d %d %d" % (y, R - 300, fh)))
            body += row
        if mpe.arp_bend is not None:
            y = y0 + len(mpe.rows) * (fh + 4) + 4
            body += [mpe_text("Arp Bend to Octave", "%d %d 360 54" % (L, y), 28.0, text),
                     mpe_control(mpe.arp_bend.name, "mpeOct", mpe.arp_bend, "%d %d 814 62" % (R + 4 - 818, y - 4))]
    # Q-Links: column 1 MPE On / Zone / Channels / Bend Range; then a column per expression (On, Dest., Depth
    # top-down); the arpeggiator's two rows share column 4 (On and Depth of each; their Dest. is on the screen only).
    for col, members in enumerate(groups[:3]):
        knobs = [p_ for on, dest, depth in members for p_ in (on, dest, depth) if p_ is not None]
        if len(knobs) > 4:
            knobs = [p_ for on, dest, depth in members for p_ in (on, depth) if p_ is not None]
        for r, p_ in enumerate(knobs[:4]):
            qlinks[(14 + col) - 4 * r] = p_
    # While MPE is off everything under the MIDI Settings row is dimmed (MPE On and its Param Lock stay usable).
    children = ([mpe_image("panel", "mpe_panel.png", "10 80 1260 538")] + mpe_nav(n_subtabs) + head + body +
                [mpe_dimmer("MPE off", "mpe_dim_settings.png", p["on"], "11 143 1258 474")])
    return children, rects, qlinks


# --------------------------------------------------------------------------------------------
# Assembling the two files
# --------------------------------------------------------------------------------------------
def qlink_rects(page, groups="columns"):
    """The Q-Link group rectangles for a tab ("x y w h" strings): one per group of four knobs that has a control. Each
    encloses the slots of its own controls with the same gap (QLINK_PAD) on every side, so it never cuts through a
    control and sits evenly around them (an empty slot at the end of a group is left outside).

    groups: "columns" (a group is a column of four slots) or "rows" (a row of four slots)."""
    used = [(i // 4, i % 4) for i, c in enumerate(page.controls) if c.param is not None]
    if not used:
        return []
    pad = QLINK_PAD
    rects = []
    if groups == "rows":
        for r in sorted({r for r, _c in used}):
            cs = [c for rr, c in used if rr == r]
            left, right = SLOT_X[min(cs)] - pad, SLOT_X[max(cs)] + SLOT_W + pad
            rects.append((left, SLOT_Y[r] - pad, right - left, SLOT_H + 2 * pad))
    else:
        for c in sorted({c for _r, c in used}):
            rs = [r for r, cc in used if cc == c]
            top, bottom = SLOT_Y[min(rs)] - pad, SLOT_Y[max(rs)] + SLOT_H + pad
            rects.append((SLOT_X[c] - pad, top, SLOT_W + 2 * pad, bottom - top))
    out = []
    for x, y, w, h in rects:
        x2, y2 = min(x + w, SCREEN_W - 2), min(y + h, SCREEN_H - 2)
        x, y = max(x, 2), max(y, 2)
        out.append("%d %d %d %d" % (x, y, x2 - x, y2 - y))
    return out


def art_entry(i, art):
    """An Image entry for a page picture: still, following a parameter (film strip), or animated."""
    x, y, w, h = art.rect
    invalidating = None
    if art.visible:
        vp, idx = art.visible
        invalidating = ["IndexedEnabling/%d/%d/%s" % (idx, len(vp.choices), vp.handle)]
    if art.param is None and not art.animated:
        data = obj(("version", 2), ("imageType", "Regular"), ("colour", "0"), ("image", art.image))
        remap = [("Data", "Parameter 0")] if invalidating else []
    else:
        pairs = [("version", 2), ("imageType", "FilmStrip"), ("colour", "0"), ("image", art.image),
                 ("numFrames", art.frames), ("handleName", "Data")]
        if art.animated:
            pairs.append(("animated", True))
        data = Obj(pairs)
        # An animated strip still needs a valid handle to be drawn; Parameter 0 exists in every plugin.
        remap = [("Data", art.param.handle if art.param is not None else "Parameter 0")]
    return entry("art %d %s" % (i, art.image), "Image", data, "%g %g %g %g" % (x, y, w, h), "No", "Show", "Always",
                 remap=remap, invalidating=invalidating)


def tab_component(page, style, extra=()):
    """extra: entries drawn over the page's controls (the MPE button)."""
    children = [art_entry(i, a) for i, a in enumerate(page.art)]
    for i, ctl in enumerate(page.controls):
        row, col = divmod(i, 4)
        bounds = "%d %d %d %d" % (SLOT_X[col], SLOT_Y[row], SLOT_W, SLOT_H)
        invalidating = None
        if ctl.visible:
            vp, idx = ctl.visible
            invalidating = ["IndexedEnabling/%d/%d/%s" % (idx, len(vp.choices), vp.handle)]
        if ctl.widget == "empty":
            continue
        if ctl.widget == "text":
            # A Label draws its text only while its handle is valid, even a "Text" label, and "Data" is not a
            # parameter at the tab root; bind it to Parameter 0, which every plugin has.
            children.append(entry("text %d" % i, "Label", label_data("Text", style["text"], 30.0, "left", ctl.text),
                                  bounds, "No", "Show", "Always", remap=[("Data", "Parameter 0")],
                                  invalidating=invalidating))
            continue
        children.append(entry(ctl.param.name, ctl.definition, obj(("version", 1), ("handleName", "Data")), bounds,
                              "Yes", "Hide", "Always", remap=[("Data", ctl.param.handle)], invalidating=invalidating))
        if ctl.definition.startswith("radio"):
            # Segment captions live in the tab (the definition is shared by every n-way switch).
            # A caption on top of a segment button would take its taps, so invisible buttons go over the captions.
            n = len(ctl.param.choices)
            width, xs = SEGMENTS[n]
            segs = ["%d %d %d %d" % (SLOT_X[col] + x, SLOT_Y[row] + SEGMENT_Y, width, SEGMENT_H) for x in xs]
            for ci, choice in enumerate(ctl.param.choices):
                children.append(entry("%s seg %d" % (ctl.param.name, ci), "Label",
                                      label_data("Text", style["text"], 22.0, "horizontallyCentred verticallyCentred", choice),
                                      segs[ci], "No", "Hide", "Always", remap=[("Data", ctl.param.handle)],
                                      invalidating=invalidating))
            for ci in range(n):
                children.append(hit_button("%s seg %d tap" % (ctl.param.name, ci), ci, n, segs[ci],
                                           remap=[("Data", ctl.param.handle)], invalidating=invalidating,
                                           show_invalid="Hide"))
    children += list(extra)
    return component_definition([], children, style["background"], bg_image=page.background)


def build_tui(pages, params, style, knob_image, frames, kit_assets, groups="columns", mpe=None):
    """kit_assets: dict asset name -> (file, frames, (w, h)) for the kit files available, or {} without a kit.
    mpe: None, or {"spec": MpeSpec, "page": host page index, "button": (x, y) or None} for the MPE sub-page."""
    used = []
    for page in pages:
        for ctl in page.controls:
            if ctl.param is not None and ctl.definition not in used:
                used.append(ctl.definition)
    if "sliderWithFocus" not in used:
        used.insert(0, "sliderWithFocus")  # always present, so hand edits have a template to copy

    def kit(name):
        if name not in kit_assets:
            fail(None, "the UI kit has no asset %s (tools/make_ui_kit.py --list shows them)" % name)
        return kit_assets[name]

    defs = []
    for name in used:
        menu = name.endswith("Menu")
        overlay = "menu overlay" if menu else ("knob overlay bipolar" if "Bi" in name else "knob overlay")
        base = name[:-4] if menu else name
        if base == "sliderWithFocus":
            comp = slider_component(style, overlay)
        elif base in ("knobUni", "knobBi"):
            if knob_image:
                comp = knob_component(style, overlay, (knob_image, frames, 77), frames, bipolar=(base == "knobBi"))
            elif kit_assets:
                f, n, size = kit("knob_uni" if base == "knobUni" else "knob_bi")
                comp = knob_component(style, overlay, (f, n, size[0]), n, bipolar=(base == "knobBi"))
            else:
                comp = knob_component(style, overlay, None, frames, bipolar=(base == "knobBi"))
        elif base in ("faderUni", "faderBi"):
            f, n, _ = kit("fader_h_uni" if base == "faderUni" else "fader_h_bi")
            comp = fader_component(style, overlay, f, n)
        elif base == "toggle":
            kit("toggle_on"), kit("toggle_off")
            comp = toggle_component(style, overlay)
        elif base.startswith("radio"):
            n = int(base[5:])
            kit("seg%d_on" % n), kit("seg%d_off" % n)
            comp = radio_component(style, overlay, n)
        else:
            fail(None, "internal error: no builder for component %s" % name)
        defs.append((name, comp))
    if mpe:
        for name in make_ui_kit_mpe_assets():
            kit(name)
        defs += mpe_definitions(style, mpe["spec"])
    defs.append(("knob overlay", overlay_component("KnobOverlay", knob_overlay_data(False), style["background"])))
    defs.append(("knob overlay bipolar", overlay_component("KnobOverlay", knob_overlay_data(True), style["background"])))
    defs.append(("menu overlay", overlay_component("MenuOverlay", menu_overlay_data(), style["background"])))

    # replacementStrings: every discrete parameter referenced by a control or a visibleWhen.
    referenced = {}
    for page in pages:
        for ctl in page.controls:
            if ctl.param is not None:
                referenced[ctl.param.index] = ctl.param
            if ctl.visible:
                referenced[ctl.visible[0].index] = ctl.visible[0]
    strings = {i: list(p.choices) for i, p in referenced.items() if p.is_discrete}
    if mpe:
        strings.update(mpe_replacements(mpe["spec"]))
    replacements = [obj(("key", "Parameter %d" % i), ("value", v)) for i, v in sorted(strings.items())]

    tabs = []
    for ti, page in enumerate(pages):
        host = mpe is not None and mpe["page"] == ti
        extra = ()
        if host and mpe["button"]:
            # Q-Link rectangles are outlines that take no taps, and a slot's outer FOCUS_INSET px hold nothing to
            # tap, so the tap area may reach into both.
            slots = [(SLOT_X[i % 4] + FOCUS_INSET, SLOT_Y[i // 4] + FOCUS_INSET, SLOT_W - 2 * FOCUS_INSET,
                      SLOT_H - 2 * FOCUS_INSET) for i, c in enumerate(page.controls) if c.widget != "empty"]
            extra = mpe_button_entries(mpe["spec"], style, mpe["button"], obstacles=slots)
        tabs.append(obj(("version", 1), ("tabName", page.name), ("fnKeyIndex", ti), ("fnKeySubIndex", 0),
                        ("componentDefinition", tab_component(page, style, extra) if extra else tab_component(page, style)),
                        ("qlinkBoundsData", qlink_rects(page, groups))))
        if host:
            children, rects, _q = mpe_tab(mpe["spec"], style)
            tabs.append(obj(("version", 1), ("tabName", MPE_TAB_NAME), ("fnKeyIndex", ti), ("fnKeySubIndex", 1),
                            ("componentDefinition", component_definition([], children, style["background"])),
                            ("qlinkBoundsData", rects)))

    page_data = obj(
        ("version", 1),
        ("componentDefinitions", obj(("version", 2), ("importFiles", []),
                                     ("localComponentDefinitions", [obj(("key", k), ("value", v)) for k, v in defs]))),
        ("replacementStrings", replacements),
        ("info", obj(("version", 1), ("type", "CompleteDescription"))),
        ("tabs", tabs))
    return obj(("pageData", page_data))


def build_qlinks(pages, params, groups="columns", mpe=None):
    entries = []
    for ti, page in enumerate(pages):
        assigned = {}
        for i, ctl in enumerate(page.controls):
            if ctl.param is not None:
                row, col = divmod(i, 4)
                assigned[slot_qlink(row, col)] = ctl.param.index
        qmap = Obj(("Q-Link %d" % q, assigned.get(q, -1)) for q in range(1, 17))
        entries.append(obj(("Tab", ti + 1), ("SubTab", 1), ("Bank Direction", "RowTopDown" if groups == "rows" else "Column"), ("Q-Links", qmap)))
        if mpe is not None and mpe["page"] == ti:
            # The MPE sub-page: a column of knobs per group (MIDI Settings: On, Zone, Channels, Bend Range top-down;
            # then one column per expression: On, Dest., Depth top-down).
            _c, _r, q = mpe_tab(mpe["spec"], {"accent": "0", "text": "0", "background": "0", "muted": "0"})
            qmap = Obj(("Q-Link %d" % n, q[n].index if n in q else -1) for n in range(1, 17))
            entries.append(obj(("Tab", ti + 1), ("SubTab", 2), ("Bank Direction", "Column"), ("Q-Links", qmap)))
    by_index = {p.index: p for p in params}
    first16 = sorted(by_index)[:16]
    program = Obj(("Q-Link %d" % (q + 1), first16[q] if q < len(first16) else -1) for q in range(16))
    return obj(("version", 4),
               ("info", obj(("version", 1), ("type", "CompleteDescription"))),
               ("Screen Mode Q-Links", obj(("version", 4), ("map", entries))),
               ("Program Mode Q-Links", program))


def make_ui_kit_mpe_assets():
    import make_ui_kit
    return make_ui_kit.MPE_ASSETS


def kit_dir_for(kit, cache_dir, out_dir, extra=()):
    """Render (or reuse) the kit and return (directory holding the PNGs, assets dict from kit.json).
    extra: optional kit assets needed as well (the MPE pieces), rendered on demand."""
    import make_ui_kit
    tag = "ui-kit-%s%s" % (kit["theme"], ("-" + kit["accent"]) if kit["accent"] else "")
    target = os.path.join(cache_dir, tag) if cache_dir else out_dir
    manifest_path = os.path.join(target, "kit.json")
    fresh = False
    if cache_dir and os.path.isfile(manifest_path):
        try:
            with open(manifest_path, "r", encoding="utf-8") as f:
                m = json.load(f)
            want_accent = (kit["accent"] or make_ui_kit.THEMES[kit["theme"]]).lower()
            fresh = (m.get("kitVersion") == make_ui_kit.KIT_VERSION and m.get("theme") == kit["theme"]
                     and m.get("colours", {}).get("accent") == want_accent
                     and all(os.path.isfile(os.path.join(target, a["file"])) for a in m.get("assets", {}).values()))
        except (OSError, ValueError):
            fresh = False
    if not fresh:
        make_ui_kit.render_kit(target, kit["theme"], kit["accent"], quiet=True)
    with open(manifest_path, "r", encoding="utf-8") as f:
        m = json.load(f)
    missing = [n for n in extra if n not in m.get("assets", {}) or not os.path.isfile(os.path.join(target, n + ".png"))]
    if missing:
        make_ui_kit.render_kit(target, kit["theme"], kit["accent"], only=missing, quiet=True, keep_listed=True)
        with open(manifest_path, "r", encoding="utf-8") as f:
            m = json.load(f)
    assets = {name: (a["file"], a["frames"], (a["width"], a["height"])) for name, a in m["assets"].items()}
    return target, assets


def referenced_images(value, acc):
    """Collect every image file name used in the generated TUI (filmStrip / onImage / offImage / image keys)."""
    if isinstance(value, Obj):
        for k, v in value:
            if k in ("filmStrip", "onImage", "offImage", "image") and isinstance(v, str) and v:
                acc.add(v)
            referenced_images(v, acc)
    elif isinstance(value, (list, tuple)):
        for v in value:
            referenced_images(v, acc)
    return acc


def desktop_images(assets_dir):
    """Image file names the project's desktop layouts (assets/GUI*.json) use: kit images among them are shipped too,
    so a desktop layout can draw with kit pieces the touch pages do not use (the MPE pop-up's zone buttons)."""
    acc = set()
    if not assets_dir or not os.path.isdir(assets_dir):
        return acc

    def walk(v):
        if isinstance(v, dict):
            for k, x in v.items():
                if k in ("filmStrip", "onImage", "offImage", "image") and isinstance(x, str) and x:
                    acc.add(x)
                walk(x)
        elif isinstance(v, list):
            for x in v:
                walk(x)
    for name in sorted(os.listdir(assets_dir)):
        if name.startswith("GUI") and name.endswith(".json"):
            try:
                with open(os.path.join(assets_dir, name), "r", encoding="utf-8") as f:
                    walk(json.load(f))
            except (OSError, ValueError):
                pass
    return acc


def generate(params_path, ui_path, out_dir, assets_dir=None, quiet=False, kit_cache=None):
    params, mpe_flag = load_params_and_mpe(params_path)
    table = ParamTable(params)
    spec = detect_mpe(params, mpe_flag)
    if ui_path:
        pages, style, knob_image, frames, kit, groups, mpe_cfg = load_ui(ui_path, table)
    else:
        # The MPE parameters have their own pages, so the automatic pages leave them out.
        shown = [p for p in params if spec is None or p not in spec.params] or params
        pages, style, knob_image, frames, kit, groups = auto_pages(shown), dict(DEFAULT_STYLE), None, 127, None, "columns"
        mpe_cfg = parse_mpe_option(None, pages, "ui.json")
    mpe = None
    if spec is not None and mpe_cfg["enabled"]:
        if len(pages) + 1 > MAX_PAGES:
            fail(ui_path, "%d pages and the MPE settings page make %d tabs; the MPC supports at most %d."
                 % (len(pages), len(pages) + 1, MAX_PAGES))
        mpe = {"spec": spec, "page": mpe_cfg["page"], "button": mpe_cfg["button"]}
        if mpe["button"]:
            warn_mpe_button(pages[mpe["page"]], mpe["button"], groups)
        if kit is None:
            # The MPE pages are drawn with the kit's art; follow the page's accent colour.
            kit = {"theme": "mpc-red", "accent": style["accent"] if style["accent"] != DEFAULT_STYLE["accent"] else None}
    elif spec is not None:
        print('gen_ui: WARNING: ui.json has "mpe": false, so this MPE plugin gets no MPE settings page: its users cannot '
              'turn MPE on or set its zone, channels and bend range on the MPC. Remove "mpe": false unless the plugin '
              'shows those settings on its own pages.')
    elif mpe_cfg["given"] and mpe_cfg["enabled"] and not quiet:
        print('gen_ui: NOTE: ui.json has "mpe", but the plugin has no MPE parameters (it does not call enableMpe()), '
              'so there is no MPE settings page; "mpe" is ignored.')
    if knob_image:
        knob_image = os.path.basename(knob_image)
        if assets_dir and not os.path.isfile(os.path.join(assets_dir, knob_image)):
            print('gen_ui: WARNING: knobImage "%s" not found in %s; the knob will render blank on the MPC.'
                  ' (tools/make_knob.py can generate one.)' % (knob_image, assets_dir))
    if assets_dir:
        for pg in pages:
            if pg.background and not os.path.isfile(os.path.join(assets_dir, pg.background)):
                print('gen_ui: WARNING: page "%s" background "%s" not found in %s; the page will have a plain background on the MPC.'
                      % (pg.name, pg.background, assets_dir))
            for a in pg.art:
                if not os.path.isfile(os.path.join(assets_dir, a.image)):
                    print('gen_ui: WARNING: page "%s" art "%s" not found in %s; it will be missing on the MPC.'
                          % (pg.name, a.image, assets_dir))
    if len(pages) > 6 and not quiet:
        print("gen_ui: NOTE: %d pages; the MPC screen has six function keys, so tabs beyond the sixth are untested." % len(pages))

    os.makedirs(out_dir, exist_ok=True)
    kit_dir, kit_assets = (kit_dir_for(kit, kit_cache, out_dir, make_ui_kit_mpe_assets() if mpe else ())
                           if kit else (None, {}))
    tui = build_tui(pages, params, style, knob_image, frames, kit_assets, groups, mpe)
    qlinks = build_qlinks(pages, params, groups, mpe)
    shipped = referenced_images(tui, set()) | desktop_images(assets_dir)
    if kit_dir and os.path.abspath(kit_dir) != os.path.abspath(out_dir):
        for img in sorted(shipped):
            src = os.path.join(kit_dir, img)
            if os.path.isfile(src):
                shutil.copy2(src, os.path.join(out_dir, img))
    elif kit_dir:
        # Rendered straight into the output: drop the files no control uses.
        keep = shipped
        for name in list(kit_assets):
            f = kit_assets[name][0]
            if f not in keep and os.path.isfile(os.path.join(out_dir, f)):
                os.remove(os.path.join(out_dir, f))
        if os.path.isfile(os.path.join(out_dir, "kit.json")):
            os.remove(os.path.join(out_dir, "kit.json"))
    tui_path = os.path.join(out_dir, "TUI.json")
    q_path = os.path.join(out_dir, "Q-Links.json")
    with open(tui_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(dump_json(tui) + "\n")
    with open(q_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(dump_json(qlinks) + "\n")
    if not quiet:
        n_controls = sum(1 for pg in pages for c in pg.controls if c.param is not None)
        print("gen_ui: wrote %s and %s (%d page%s, %d bound control%s, %s%s)"
              % (tui_path, q_path, len(pages), "" if len(pages) == 1 else "s",
                 n_controls, "" if n_controls == 1 else "s",
                 "layout from " + ui_path if ui_path else "auto layout",
                 ", kit " + kit["theme"] + (" accent " + kit["accent"] if kit["accent"] else "") if kit else ""))
        if mpe:
            print('gen_ui: MPE settings page "MPE" on the function key of page "%s"%s'
                  % (pages[mpe["page"]].name, " (its MPE button opens it)" if mpe["button"] else
                     " (no MPE button: press the function key again to reach it)"))
        bip = [c.param.name for pg in pages for c in pg.controls if c.widget in ("knob", "fader") and c.polarity == "auto" and c.bipolar]
        if bip:
            print('gen_ui: NOTE: drawn bipolar (centre-zero) by auto-detection: %s. Set "polarity" to override.'
                  % ", ".join('"%s"' % n for n in bip))
    return tui_path, q_path


# --------------------------------------------------------------------------------------------
# The MPE page for a hand-written skin (a project with skins/): tools/build.py calls this on the copied
# Plugin Skins, so the convention stays the same whoever drew the plugin's own pages.
# --------------------------------------------------------------------------------------------
MPE_SKIN_KEYS = ("page", "button", "kit")


class _TabName:
    def __init__(self, name):
        self.name = name


def add_mpe_to_skins(skins_dir, params_path, config_path=None, kit_cache=None, quiet=False, assets_dir=None):
    """Add the standard MPE page (and the MPE button on its host page) to a hand-written TUI.json / Q-Links.json in
    skins_dir, for a plugin that calls enableMpe(). config_path: optional JSON {"page": <main page name or index>,
    "button": true | false | {"x": .., "y": ..}, "kit": <as in ui.json>}, or false for no MPE page. Leaves a skin
    that already has a tab named "MPE" alone. Returns True when it added the page."""
    params, flag = load_params_and_mpe(params_path)
    spec = detect_mpe(params, flag)
    tui_path, q_path = os.path.join(skins_dir, "TUI.json"), os.path.join(skins_dir, "Q-Links.json")
    if spec is None or not os.path.isfile(tui_path):
        return False
    cfg_spec, where = None, config_path or "mpe_ui.json"
    if config_path and os.path.isfile(config_path):
        try:
            with open(config_path, "r", encoding="utf-8") as f:
                cfg_spec = json.load(f)
        except ValueError as e:
            fail(config_path, "is not valid JSON: %s" % e)
        if isinstance(cfg_spec, dict):
            check_keys(where, cfg_spec, MPE_SKIN_KEYS)
    with open(tui_path, "r", encoding="utf-8") as f:
        tui = json.load(f)
    pd = tui["pageData"]
    tabs = pd["tabs"]
    if any(t.get("tabName") == MPE_TAB_NAME for t in tabs):
        if not quiet:
            print('gen_ui: the hand-written skin has its own "MPE" tab; no MPE page added')
        return False
    mains = sorted((t for t in tabs if t.get("fnKeySubIndex", 0) == 0), key=lambda t: t["fnKeyIndex"])
    opt = parse_mpe_option({k: v for k, v in cfg_spec.items() if k != "kit"} if isinstance(cfg_spec, dict) else cfg_spec,
                           [_TabName(t["tabName"]) for t in mains], where)
    if not opt["enabled"]:
        print('gen_ui: WARNING: %s is false, so this MPE plugin gets no MPE settings page: its users cannot turn MPE '
              'on or set its zone, channels and bend range on the MPC.' % where)
        return False
    if len(tabs) + 1 > MAX_PAGES:
        fail(tui_path, "%d tabs and the MPE settings page make %d; the MPC supports at most %d." % (len(tabs), len(tabs) + 1, MAX_PAGES))
    host = mains[opt["page"]]
    fn = host["fnKeyIndex"]
    sub = max(t["fnKeySubIndex"] for t in tabs if t["fnKeyIndex"] == fn) + 1
    n_subtabs = sub + 1
    style = dict(DEFAULT_STYLE)
    kit = parse_kit(cfg_spec.get("kit") if isinstance(cfg_spec, dict) else None, where, False, style) or \
        {"theme": "mpc-red", "accent": None}
    if kit_cache is None:
        import tempfile
        kit_cache = tempfile.mkdtemp(prefix="mpe-kit-")
    kit_dir, kit_assets = kit_dir_for(kit, kit_cache, skins_dir, make_ui_kit_mpe_assets())
    for name in make_ui_kit_mpe_assets():
        if name not in kit_assets:
            fail(None, "the UI kit has no asset %s" % name)

    # Definitions: the MPE components and overlays of their own (the skin's overlays may be drawn differently).
    defs = mpe_definitions(style, spec, "mpe ")
    defs += [("mpe knob overlay", overlay_component("KnobOverlay", knob_overlay_data(False), style["background"])),
             ("mpe knob overlay bipolar", overlay_component("KnobOverlay", knob_overlay_data(True), style["background"])),
             ("mpe menu overlay", overlay_component("MenuOverlay", menu_overlay_data(), style["background"]))]
    local = pd["componentDefinitions"]["localComponentDefinitions"]
    taken = {d["key"] for d in local}
    clash = [k for k, _v in defs if k in taken]
    if clash:
        fail(tui_path, "already defines %s; the MPE page needs these names for its own components."
             % ", ".join('"%s"' % k for k in clash))
    local += [obj(("key", k), ("value", v)) for k, v in defs]

    strings = mpe_replacements(spec)
    keep = [r for r in pd.get("replacementStrings", []) if r.get("key") not in {"Parameter %d" % i for i in strings}]
    pd["replacementStrings"] = keep + [obj(("key", "Parameter %d" % i), ("value", v)) for i, v in sorted(strings.items())]

    children, rects, q = mpe_tab(spec, style, n_subtabs)
    new_tab = obj(("version", 1), ("tabName", MPE_TAB_NAME), ("fnKeyIndex", fn), ("fnKeySubIndex", sub),
                  ("componentDefinition", component_definition([], children, style["background"])),
                  ("qlinkBoundsData", rects))
    last = max(i for i, t in enumerate(tabs) if t["fnKeyIndex"] == fn)
    tabs.insert(last + 1, new_tab)
    if opt["button"]:
        x, y = opt["button"]
        w, h = MPE_BUTTON_SIZE
        for r in host.get("qlinkBoundsData", []):
            rx, ry, rw, rh = [float(v) for v in str(r).split()]
            if min(x + w, rx + rw) - max(x, rx) > 0 and min(y + h, ry + rh) - max(y, ry) > 0:
                print('gen_ui: WARNING: the MPE button at %g, %g (%d x %d) overlaps a Q-Link rectangle (%s) on page "%s"; '
                      'move it with "button": {"x": .., "y": ..} in %s' % (x, y, w, h, r, host["tabName"], where))
                break
        # Keep the button's wider tap area clear of the page's controls (anything that takes taps, but not a
        # background or panel that covers most of the page).
        obstacles = []
        for e in host["componentDefinition"]["componentsData"]:
            try:
                b = e["bounds"]
                t = e["componentData"]["type"]
                bx, by, bw, bh = [float(v) for v in str(b["bounds"]).split()]
            except (KeyError, TypeError, ValueError):
                continue
            if t in ("Label", "Image", "Path") or bw * bh > 0.5 * SCREEN_W * SCREEN_H:
                continue
            obstacles.append((bx, by, bw, bh))
        host["componentDefinition"]["componentsData"] += mpe_button_entries(spec, style, opt["button"], sub, n_subtabs,
                                                                            obstacles)

    if os.path.isfile(q_path):
        with open(q_path, "r", encoding="utf-8") as f:
            qlinks = json.load(f)
        entries = qlinks["Screen Mode Q-Links"]["map"]
        qmap = Obj(("Q-Link %d" % k, q[k].index if k in q else -1) for k in range(1, 17))
        new = obj(("Tab", fn + 1), ("SubTab", sub + 1), ("Bank Direction", "Column"), ("Q-Links", qmap))
        at = max([i for i, e in enumerate(entries) if e.get("Tab") == fn + 1] or [len(entries) - 1]) + 1
        entries.insert(at, new)
        with open(q_path, "w", encoding="utf-8", newline="\n") as f:
            f.write(dump_json(qlinks) + "\n")

    used = referenced_images(Obj([("tabs", [new_tab]), ("defs", [v for _k, v in defs])]), set())
    if opt["button"]:
        used |= {"mpe_open_off.png", "mpe_led.png"}
    # Kit images the desktop layouts use (the MPE pop-up's), wherever those layouts live.
    used |= {i for i in desktop_images(skins_dir) | desktop_images(assets_dir)
             if os.path.isfile(os.path.join(kit_dir, i)) and not os.path.isfile(os.path.join(skins_dir, i))}
    for img in sorted(used):
        src = os.path.join(kit_dir, img)
        if os.path.isfile(src) and os.path.abspath(kit_dir) != os.path.abspath(skins_dir):
            shutil.copy2(src, os.path.join(skins_dir, img))
    with open(tui_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(dump_json(tui) + "\n")
    if not quiet:
        print('gen_ui: added the MPE settings page to the hand-written skin: sub-page %d of page "%s"%s'
              % (sub, host["tabName"], " (its MPE button opens it)" if opt["button"] else ""))
    return True


def main(argv=None):
    ap = argparse.ArgumentParser(description="Generate MPC Plugin Skins (TUI.json + Q-Links.json) from params.json and an optional ui.json.")
    ap.add_argument("--params", required=True, help="build/params.json written by host_sim dump")
    ap.add_argument("--add-mpe-to", metavar="SKINS_DIR",
                    help="add the standard MPE page to the hand-written skin in SKINS_DIR (TUI.json, Q-Links.json) "
                         "instead of generating a skin; with --mpe-config for its placement")
    ap.add_argument("--mpe-config", help="with --add-mpe-to: the project's mpe_ui.json (optional)")
    ap.add_argument("--ui", help="ui.json layout spec (omit for an automatic layout of all parameters)")
    ap.add_argument("--out", help='output directory, normally "<plugin folder>/Plugin Skins"')
    ap.add_argument("--assets-dir", help="folder holding knobImage (only used to warn when the file is missing)")
    ap.add_argument("--kit-cache", help="directory to cache the rendered UI kit between builds (e.g. the project's build/)")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args(argv)
    try:
        if args.add_mpe_to:
            add_mpe_to_skins(args.add_mpe_to, args.params, args.mpe_config, args.kit_cache, args.quiet, args.assets_dir)
            return 0
        if not args.out:
            ap.error("--out is required")
        generate(args.params, args.ui, args.out, args.assets_dir, args.quiet, args.kit_cache)
    except UiError as e:
        print("gen_ui: " + str(e), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
