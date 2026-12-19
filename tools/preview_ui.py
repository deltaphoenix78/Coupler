#!/usr/bin/env python3
"""preview_ui.py - draw a plugin's skins to PNG files, so you can look at a layout without an MPC.

Usage:
    python tools/preview_ui.py plugins/<Name>                     every skin file of the built plugin
    python tools/preview_ui.py plugins/<Name> --file GUI-Popout.json
    python tools/preview_ui.py plugins/<Name> --set Sync=Off --set "Mix=0.8"
    python tools/preview_ui.py plugins/<Name> --zoom 2 --outline

What it draws (into <project>/build/preview/ unless --out is given):
  * TUI.json            one PNG per touch page, 1280 x 628, as on the MPC screen (no Q-Link sidebar or focus)
  * GUI-Popout.json,    the MPC desktop software's plugin window and Program Edit panel: all tabs side by side,
    GUI-ProgramEdit.json, at their on-screen size (tab scale x --zoom; --zoom 2 shows Retina / the 200 % Scale)
    GUI.json
  * desktop-fallback-*.png  when a plugin has no GUI file for a place, what the desktop shows instead: the touch
                        pages at 0.57, side by side

UI-only selectors (Local/<n>/<id> handles, used for tab buttons and panels that switch in place) start at 0.
Each other state of each selector is also drawn, one selector at a time, as <file>@<id>=<n>.png, so every
panel gets looked at (--no-states skips them). A selector whose buttons only show in another selector's state (a
section's tabs on the second page) is drawn with that state too, as <file>@page=1@<id>=<n>.png. --local <id>=<n>
sets a selector for every picture; those pictures have "@<id>=<n>" in their names, so the default ones stay.

Values: every parameter starts at its default (from build/params.json, written by the build). --set changes one:
a choice or bool by its choice name ("Sync=Off", "Wave=Saw"), any parameter by a normalised 0..1 number
("Mix=0.8"), by name or by index ("3=0.5"). Use it to see conditional controls. Value labels show the plugin's
display text at the default value; after --set a continuous parameter shows its 0..1 value instead.

It follows the MPC's rules: handle remapping, replacementStrings, IndexedEnabling / RangedEnabling / NonZero
visibility, showWhenDataModelInvalid, and a Label drawing nothing while its handle is invalid. It is an
approximation: fonts are the real Titillium Web and Roboto (bundled in tools/fonts, SIL OFL), images and film
strips are the real files, but the MPC's generic widgets (generic knob and slider, meters, envelopes) are drawn as
simple stand-ins, and touch-only overlays and focus rings are not drawn.

Problems found while drawing are printed as WARN lines: labels that come out blank, drop-downs with no choices,
missing images, unknown component types, text wider than its box, controls overlapping each other, controls
that cannot be clicked because a group placed after them covers them, and controls outside the page. --outline also draws every control's bounds, and problems in red.

Needs Pillow (pip install Pillow). Python 3.9+.
"""

import argparse
import json
import math
import os
import re
import sys

try:
    from PIL import Image, ImageDraw, ImageFont
except ImportError:
    print("ERROR  preview_ui.py needs Pillow: python3 -m pip install Pillow")
    sys.exit(1)

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOLS_DIR)
import validate  # noqa: E402  (locate(), load_json_last_wins())

FONT_DIR = os.path.join(TOOLS_DIR, "fonts")
TUI_SIZE = (1280, 628)
TUI_DESKTOP_SCALE = 0.57          # the desktop draws a touch page at this scale when there is no GUI file
# Most parameters one view should show at once (docs/desktop-gui.md 2.1); more is a "sea of knobs".
VIEW_LIMIT = {"GUI-ProgramEdit": 16, "GUI-Popout": 30, "GUI": 30}
INTERACTIVE = {"GuiKnob", "Knob", "Slider", "GuiButton", "Button", "GuiComboBox", "ComboBox", "EditNumberSlider",
               "XYPad", "Envelope"}
PLACEHOLDER = {"Meter", "Plotter", "HaloDisplay", "Indicator", "Path", "XYPad", "Envelope", "ComboBox", "Separator"}
OVERLAYS = {"KnobOverlay", "MenuOverlay", "NumericOverlay", "TextEditOverlay", "EnvelopeOverlay", "Focus"}


# --------------------------------------------------------------------------------------------
# Small helpers
# --------------------------------------------------------------------------------------------
def colour(text, default=None):
    """'AARRGGBB' (or '0') -> RGBA tuple, or default."""
    if not isinstance(text, str) or not text or text == "0":
        return default
    t = text.strip().lower()
    try:
        v = int(t, 16)
    except ValueError:
        return default
    if len(t) <= 6:
        return ((v >> 16) & 255, (v >> 8) & 255, v & 255, 255)
    return ((v >> 16) & 255, (v >> 8) & 255, v & 255, (v >> 24) & 255)


def parse_rect(text):
    try:
        vals = [float(v) for v in str(text).replace(",", " ").split()]
        return tuple(vals) if len(vals) == 4 else None
    except ValueError:
        return None


_REL_OK = re.compile(r"^[\d\s.+\-*/()]*$")


def relative_rect(text, pw, ph):
    """'left, top, right, bottom' with parent.width / parent.height -> (x, y, w, h)."""
    parts = [p.strip() for p in str(text).split(",")]
    if len(parts) != 4:
        return None
    vals = []
    for p in parts:
        expr = p.replace("parent.width", repr(pw)).replace("parent.height", repr(ph))
        expr = expr.replace("parent.right", repr(pw)).replace("parent.bottom", repr(ph))
        if not _REL_OK.match(expr):
            return None
        try:
            vals.append(float(eval(expr, {"__builtins__": {}}, {})))   # digits and operators only (checked above)
        except Exception:
            return None
    return (vals[0], vals[1], vals[2] - vals[0], vals[3] - vals[1])


class Fonts:
    """Titillium Web and Roboto at a JUCE-style height (ascent + descent), cached."""
    TITILLIUM = {"thin": "Light", "light": "Light", "book": "Regular", "regular": "Regular", "medium": "Regular",
                 "semibold": "SemiBold", "bold": "Bold", "black": "Black", "italic": "Italic"}

    def __init__(self):
        self.cache = {}
        self.missing = False

    def get(self, name, style, height):
        style = (style or "Regular").replace(" ", "")
        key = (name, style, round(height, 1))
        if key in self.cache:
            return self.cache[key]
        font = self._load(name, style, 100)
        if font is None:
            self.missing = True
            f = ImageFont.load_default(size=max(6, int(height * 0.8)))
            self.cache[key] = f
            return f
        asc, desc = font.getmetrics()
        size = max(4, int(round(height * 100.0 / max(1, asc + desc))))
        f = self._load(name, style, size)
        self.cache[key] = f
        return f

    def _load(self, name, style, size):
        low = style.lower()
        base = low.replace("italic", "") or "regular"
        try:
            if name == "Roboto":
                f = ImageFont.truetype(os.path.join(FONT_DIR, "Roboto.ttf"), size)
                weight = {"thin": b"Thin", "light": b"Light", "book": b"Regular", "regular": b"Regular",
                          "medium": b"Medium", "semibold": b"SemiBold", "bold": b"Bold",
                          "black": b"Black"}.get(base, b"Regular")
                try:
                    f.set_variation_by_name(weight)
                except Exception:
                    pass
                return f
            fname = self.TITILLIUM.get(base, "Regular")
            if low == "italic":
                fname = "Italic"
            return ImageFont.truetype(os.path.join(FONT_DIR, "TitilliumWeb-%s.ttf" % fname), size)
        except OSError:
            return None


# --------------------------------------------------------------------------------------------
# Parameter values and handles
# --------------------------------------------------------------------------------------------
class Element:
    __slots__ = ("valid", "value", "steps", "name", "display")

    def __init__(self, valid, value=0.0, steps=None, name="", display=""):
        self.valid, self.value, self.steps, self.name, self.display = valid, value, steps, name, display

    def step(self, n=None):
        n = n or self.steps or 2
        return int(round(max(0.0, min(1.0, self.value)) * (n - 1)))


INVALID = Element(False)


class Model:
    """Resolves handle strings to Elements, like the MPC's data model for a plugin."""

    def __init__(self, params, overrides, replacements, qlinks, locals_=None):
        self.params = params            # list of dicts from params.json
        self.values = {}
        for p in params:
            self.values[p["index"]] = float(p.get("default") or 0.0)
        self.changed = set()
        self.replacements = replacements
        self.qlinks = qlinks or {}
        self.tab = 1
        for k, v in overrides.items():
            self.values[k] = v
            self.changed.add(k)
        self.locals = dict(locals_ or {})
        self.subtab = None              # (sub-tab index, sub-tabs on this function key) of the tab being drawn

    def param_element(self, index):
        if not self.params and index >= 0:
            # No params.json: assume the parameter exists, with a placeholder name and value.
            p = {"index": index, "name": "Param %d" % (index + 1), "display": "", "default": 0.0, "choices": []}
        elif not (0 <= index < len(self.params)):
            return INVALID
        else:
            p = self.params[index]
        v = self.values.get(index, 0.0)
        key = "Parameter %d" % index
        rep = self.replacements.get(key)
        choices = p.get("choices") or []
        if rep:
            steps = len(rep)
            disp = rep[int(round(v * (steps - 1)))] if steps > 1 else rep[0]
        elif choices and index in self.changed:
            steps = None
            disp = choices[int(round(v * (len(choices) - 1)))] if len(choices) > 1 else choices[0]
        elif index in self.changed and p.get("kind") == "int" and isinstance(p.get("min"), int) \
                and isinstance(p.get("max"), int):
            # A whole-number parameter (params.json from a current host_sim has its range): show the number the
            # plugin would, assuming the usual linear mapping of 0..1 onto min..max.
            steps = None
            disp = str(int(round(p["min"] + v * (p["max"] - p["min"])))) + ((" " + p["label"]) if p.get("label") else "")
        elif index in self.changed:
            steps = None
            disp = "%.2f" % v
        else:
            steps = None
            disp = (p.get("display") or "") + ((" " + p["label"]) if p.get("label") else "")
        return Element(True, v, steps, p.get("name", ""), disp)

    def resolve(self, handle):
        h = (handle or "").strip()
        if not h or h in ("Invalid", "Data") or h.startswith("Data"):
            return INVALID
        m = re.match(r"^Parameter (\d+)$", h)
        if m:
            return self.param_element(int(m.group(1)))
        if h.startswith("Parameter/Named/"):
            name = h[len("Parameter/Named/"):]
            for p in self.params:
                if p.get("name") == name:
                    return self.param_element(p["index"])
            return INVALID
        m = re.match(r"^PageIndex (\d+), (?:(\d+), )?(\d+)$", h)
        if m:
            tab = self.tab + int(m.group(1)) - 1
            sub = int(m.group(2) or 1)
            for e in self.qlinks.get("map", []):
                if e.get("Tab") == tab and e.get("SubTab", 1) == sub:
                    idx = (e.get("Q-Links") or {}).get("Q-Link %s" % m.group(3), -1)
                    return self.param_element(idx) if isinstance(idx, int) and idx >= 0 else INVALID
            return INVALID
        if h == "CurrentSubTab":
            # The MPC's handle for the sub-tab shown on the current function key (buttons that switch sub-pages).
            if not self.subtab:
                return INVALID
            sub, n = self.subtab
            return Element(True, sub / max(1, n - 1), max(2, n), "Sub-page", str(sub))
        m = re.match(r"^Local/(\d+)/(.+)$", h)
        if m:
            n = int(m.group(1))
            v = self.locals.get(m.group(2), 0)
            return Element(True, v / max(1, n - 1), n, m.group(2), str(v))
        if h.startswith("Fixed/"):
            vm = re.search(r"\bvalue ([\d.\-]+)", h)
            dm = re.search(r"displayString '([^']*)'", h)
            nm = re.search(r"name '([^']*)'", h)
            return Element(True, float(vm.group(1)) if vm else 0.0, None, nm.group(1) if nm else "",
                           dm.group(1) if dm else "")
        m = re.match(r"^(Max|Min)\[(.+), (.+)\]$", h)
        if m:
            a, b = self.resolve(m.group(2)), self.resolve(m.group(3))
            if not a.valid:
                return b
            if not b.valid:
                return a
            return a if (a.value >= b.value) == (m.group(1) == "Max") else b
        m = re.match(r"^IndexedEnabling/(\d+)/(\d+)/(.+)$", h)
        if m:
            e = self.resolve(m.group(3))
            return e if e.valid and e.step(int(m.group(2))) == int(m.group(1)) else INVALID
        m = re.match(r"^RangedEnabling/(\d+)/(\d+)/(\d+)/(.+)$", h)
        if m:
            e = self.resolve(m.group(4))
            return e if e.valid and int(m.group(1)) <= e.step(int(m.group(3))) <= int(m.group(2)) else INVALID
        m = re.match(r"^NonZero/(.+)$", h)
        if m:
            e = self.resolve(m.group(1))
            return e if e.valid and e.value > 1e-6 else INVALID
        m = re.match(r"^FilterEmptyStrings/(.+)$", h)
        if m:
            e = self.resolve(m.group(1))
            return e if e.valid and e.display else INVALID
        m = re.match(r"^Invert/(.+)$", h)
        if m:
            e = self.resolve(m.group(1))
            return Element(e.valid, 1.0 - e.value, e.steps, e.name, e.display) if e.valid else e
        m = re.match(r"^With(Prefix|Suffix)\[([^\]]*)\]/(.+)$", h)
        if m:
            e = self.resolve(m.group(3))
            if not e.valid:
                return e
            d = m.group(2) + e.display if m.group(1) == "Prefix" else e.display + m.group(2)
            return Element(True, e.value, e.steps, e.name, d)
        m = re.match(r"^WithName\[([^\]]*)\]/(.+)$", h)
        if m:
            e = self.resolve(m.group(2))
            return Element(True, e.value, e.steps, m.group(1), e.display) if e.valid else e
        m = re.match(r"^TabLimited/\d+/\d+/\d+/(.+)$", h)
        if m:
            return self.resolve(m.group(1))
        m = re.match(r"^(?:[A-Za-z]+(?:\[[^\]]*\])?|CommandGroup\d+\[[^\]]*\])/(.+)$", h)
        if m:   # display-only and behaviour modifiers: Hold, AsDB, AffineMap, DisplayValue, FromGesture, ...
            return self.resolve(m.group(1))
        return INVALID


def is_modal(bounds, rect, parent):
    """A group shown only for a UI selector state (Local/<n>/<id>) that covers (nearly) all of its parent: a pop-up
    such as gui_builder.mpe_popup(). Covering the controls under it is its purpose."""
    gated = any(isinstance(h, str) and "/Local/" in h for h in bounds.get("additionalInvalidatingHandles") or [])
    if not gated or not rect or not parent or parent[2] <= 0 or parent[3] <= 0:
        return False
    ox = min(rect[0] + rect[2], parent[0] + parent[2]) - max(rect[0], parent[0])
    oy = min(rect[1] + rect[3], parent[1] + parent[3]) - max(rect[1], parent[1])
    return ox > 0 and oy > 0 and ox * oy >= 0.9 * parent[2] * parent[3]


def remap(handle, maps):
    """Resolve a component's handle name through the remapping of every enclosing entry (innermost first)."""
    h = handle
    for mp in maps:
        if h in mp:
            h = mp[h]
        elif "Data" in mp and re.search(r"(^|/)Data$", h):
            h = h[: len(h) - 4] + mp["Data"]
    return h


# --------------------------------------------------------------------------------------------
# The renderer
# --------------------------------------------------------------------------------------------
class Renderer:
    def __init__(self, skin_file, page, defs, model, fonts, outline):
        self.skin_file = skin_file
        self.folder = os.path.dirname(skin_file)
        self.page = page
        self.defs = defs                # name -> (definition, folder its images are relative to)
        self.model = model
        self.fonts = fonts
        self.outline = outline
        self.images = {}
        self.problems = []              # (message, rect or None)
        self.leaves = []                # (label, type, rect) of drawn interactive controls
        self.boxes = []                 # (rect, problem) to outline
        self.visible = set()            # parameter handles with a visible control in the current view
        self.view_counts = []

    def problem(self, msg, rect=None):
        if msg not in [p[0] for p in self.problems]:
            self.problems.append((msg, rect))
        if rect is not None:
            self.boxes.append((rect, True))

    def image(self, path, folder):
        full = os.path.normpath(os.path.join(folder, path))
        if full not in self.images:
            try:
                self.images[full] = Image.open(full).convert("RGBA")
            except (OSError, ValueError):
                self.images[full] = None
        return self.images[full]

    # ---- one tab ------------------------------------------------------------------------
    def render_tab(self, tab, tab_number):
        self.model.tab = tab_number
        if isinstance(tab.get("componentDefinition"), dict):
            root, folder, size = tab["componentDefinition"], self.folder, TUI_SIZE
        else:
            name = tab.get("componentName")
            if name not in self.defs:
                self.problem('tab "%s": componentName "%s" is not defined' % (tab.get("tabName"), name))
                return Image.new("RGBA", TUI_SIZE, (0, 0, 0, 255))
            root, folder = self.defs[name]
            r = parse_rect(tab.get("initialSize")) or (0, 0) + TUI_SIZE
            size = (max(1, int(round(r[2]))), max(1, int(round(r[3]))))
        canvas = Image.new("RGBA", size, (0, 0, 0, 255))
        self.tab_rect = (0, 0, size[0], size[1])
        self.visible = set()
        self.draw_definition(canvas, root, folder, (0, 0, size[0], size[1]), [], 0)
        self.check_overlaps()
        base = os.path.basename(self.skin_file).split(" - ")[0].replace(".json", "")
        limit = VIEW_LIMIT.get(base)
        if limit and len(self.visible) > limit:
            self.problem("shows %d parameters at once (more than %d): too many to take in. Group them into tabbed "
                         "sections, \"...\" detail panels or pages so each view shows one task "
                         "(docs/desktop-gui.md section 2)" % (len(self.visible), limit))
        self.view_counts.append(len(self.visible))
        if self.outline:
            d = ImageDraw.Draw(canvas)
            for (x, y, w, h), bad in self.boxes:
                d.rectangle([x, y, x + w - 1, y + h - 1], outline=(255, 40, 40, 255) if bad else (255, 0, 255, 160),
                            width=3 if bad else 1)
        return canvas

    def draw_definition(self, canvas, definition, folder, rect, maps, depth):
        if depth > 24:
            return
        bg = definition.get("backgroundData") or {}
        side = bg.get("unfocussed") or {}
        self.fill(canvas, rect, colour(side.get("colour")))
        if side.get("image"):
            self.draw_image(canvas, side["image"], folder, rect)
        start = len(self.leaves)
        for entry in definition.get("componentsData") or []:
            if isinstance(entry, dict):
                before = len(self.leaves)
                group = self.draw_entry(canvas, entry, folder, rect, maps, depth)
                if group:
                    self.check_covered(group, self.leaves[start:before])

    def check_covered(self, group, earlier):
        """A drawn group takes every mouse press inside its rectangle (unless its definition has
        "ignoreMousePresses": true), so a control drawn before it in the same component, under its rectangle, is
        dead on the desktop: the classic case is a tab button under its own content group."""
        gname, (gx, gy, gw, gh) = group
        for label, _bound, (x, y, w, h) in earlier:
            ox = min(x + w, gx + gw) - max(x, gx)
            oy = min(y + h, gy + gh) - max(y, gy)
            if ox > 4 and oy > 4:
                self.problem('control "%s" cannot be clicked: the group "%s", placed after it, covers it and takes its '
                             'mouse presses. Start the group below it, place the control after the group, or set '
                             '"ignoreMousePresses": true in the group\'s definition (docs/desktop-gui.md 2.3)'
                             % (label, gname), (x, y, w, h))

    def entry_rect(self, bounds, parent):
        px, py, pw, ph = parent
        kind = bounds.get("boundsType", "Absolute")
        if kind == "Relative":
            r = relative_rect(bounds.get("relativeBounds"), pw, ph)
        else:
            r = parse_rect(bounds.get("bounds"))
            if r and kind == "Proportional":
                r = (r[0] * pw, r[1] * ph, r[2] * pw, r[3] * ph)
        if r is None:
            return None
        return (px + r[0], py + r[1], r[2], r[3])

    def draw_entry(self, canvas, entry, folder, parent, maps, depth):
        comp = entry.get("componentData") or {}
        bounds = entry.get("bounds") or {}
        ctype, data = comp.get("type"), comp.get("data") if isinstance(comp.get("data"), dict) else {}
        label = comp.get("name") or ctype
        rect = self.entry_rect(bounds, parent)
        if rect is None:
            self.problem('"%s": bounds could not be read' % label)
            return
        if bounds.get("whenVisible") == "WhenFocussed" or ctype in OVERLAYS:
            return
        emap = {}
        for m in (entry.get("handle remapping") or {}).get("map") or []:
            if isinstance(m, dict):
                emap[m.get("key")] = m.get("value")
        inner = [emap] + maps
        for h in bounds.get("additionalInvalidatingHandles") or []:
            if not self.model.resolve(remap(h, inner)).valid:
                return
        main = data.get("handleName", "Data")
        element = self.model.resolve(remap(main, inner))
        # A cover that dims a switched-off section (a Button shown only while its own switch is off) overlaps the
        # section's controls on purpose: draw it, but leave it out of the overlap checks.
        dimmer = ctype in ("Button", "GuiButton") and "IndexedEnabling/0/2/" + remap(main, inner) in \
            [remap(h, inner) for h in bounds.get("additionalInvalidatingHandles") or []]
        if bounds.get("showWhenDataModelInvalid", "Show") != "Show" and not element.valid and \
                ("handleName" in data or ctype in self.defs):
            return
        if ctype in self.defs:
            definition, dfolder = self.defs[ctype]
            modal = is_modal(bounds, rect, parent)
            if modal:
                # A pop-up over the whole window (shown for a selector state): what is under it cannot be reached
                # while it is open, so it is a view of its own.
                self.leaves, self.visible = [], set()
            self.draw_definition(canvas, definition, dfolder, rect, inner, depth + 1)
            return None if definition.get("ignoreMousePresses") or modal else (label, rect)
        self.draw_widget(canvas, ctype, data, label, rect, element, folder, inner, dimmer)
        return None

    # ---- widgets -----------------------------------------------------------------------
    def draw_widget(self, canvas, ctype, data, label, rect, el, folder, maps, dimmer=False):
        x, y, w, h = rect
        d = ImageDraw.Draw(canvas)
        if ctype in INTERACTIVE and not dimmer:
            bound = remap(data.get("handleName", "Data"), maps)
            self.leaves.append((label, bound, rect))
            if el.valid and not bound.startswith("Local/"):
                self.visible.add(bound)
            self.boxes.append((rect, False))
        if ctype == "Label":
            ltype = data.get("type")
            if not el.valid:
                what = 'text "%s"' % data.get("text") if ltype == "Text" else "%s label" % (ltype or "")
                self.problem('%s ("%s") is blank: its handle is invalid' % (what, label), rect)
                return
            text = el.display if ltype == "Value" else el.name if ltype == "Name" else data.get("text", "")
            self.text(canvas, text, data.get("textStyle") or {}, rect, label)
        elif ctype == "Image":
            # The MPC (touch and desktop) stretches a film strip's frame to the entry's bounds, but draws a Regular
            # picture at its own size from the top-left corner, clipped to the entry.
            self.fill(canvas, rect, colour(data.get("colour")))
            if data.get("image"):
                if data.get("imageType") == "FilmStrip":
                    self.film_strip(canvas, data["image"], folder, int(data.get("numFrames") or 1), el, rect, label,
                                    False, stretch=True)
                else:
                    self.draw_image(canvas, data["image"], folder, rect, label, mode="own")
        elif ctype in ("GuiKnob",) or (ctype == "Knob" and data.get("knobType") == "FilmStrip"):
            if not el.valid:
                return
            self.film_strip(canvas, data.get("filmStrip", ""), folder, int(data.get("numFrames") or 1), el, rect,
                            label, bool(data.get("invert")))
        elif ctype == "Knob":
            if not el.valid:
                return
            kt = data.get("knobType", "GenericLegacy")
            if kt == "ValueSlider":
                self.text(canvas, el.display, data.get("textStyle") or {}, rect, label)
            elif kt == "RotatingImage":
                if data.get("backgroundImage"):
                    self.draw_image(canvas, data["backgroundImage"], folder, rect, label)
                fg = self.image(data.get("foregroundImage", ""), folder) if data.get("foregroundImage") else None
                if fg is not None:
                    rot = fg.resize((int(w), int(h))).rotate(135 - 270 * el.value, resample=Image.BICUBIC)
                    canvas.alpha_composite(rot, (int(x), int(y)))
            else:
                self.generic_knob(d, rect, el, data.get("polarity") == "BiPolar", kt == "GenericLegacy")
        elif ctype == "Slider":
            if el.valid:
                self.slider(canvas, d, data, rect, el, folder, label)
        elif ctype in ("GuiButton", "Button"):
            if not el.valid:
                return
            n = int(data.get("numButtonsInGroup") or 1)
            on = (el.value >= 0.5) if n <= 1 else (el.step(n) == int(data.get("buttonId", 0)))
            img = data.get("onImage") if on else data.get("offImage")
            if not img and ctype == "Button":
                # The touch screen draws a button without an image as an outlined box with the entry's name.
                d.rectangle([x, y, x + w - 1, y + h - 1], outline=(200, 200, 205, 255), width=2)
                self.text(canvas, label, {"font": {"name": "Roboto", "style": "Regular", "height": min(22, h * 0.5)},
                                          "colour": "ffc8c8cd", "justification": "horizontallyCentred verticallyCentred"},
                          rect, label, check=False)
                self.problem('button "%s" has no image, so the MPC draws a box with its name: use the kit\'s '
                             'transparent hit_area.png for an invisible button' % label, rect)
            if img:
                # Both at their own size, not scaled: touch centred; desktop the "on" image centred and the "off"
                # image from the top-left corner (as the MPC software draws them).
                mode = "own_centred" if (ctype == "Button" or on) else "own"
                self.draw_image(canvas, img, folder, rect, label, mode=mode)
            if n > 1 and not el.steps:
                self.problem('radio button "%s": its parameter has no replacementStrings, so it selects nothing'
                             % label, rect)
        elif ctype == "GuiComboBox":
            style = data.get("textStyle") or {}
            col = colour(style.get("colour"), (230, 230, 230, 255))
            self.fill(canvas, rect, colour(data.get("backgroundColour")))
            if data.get("style", "standard") in ("outlined", "standard"):
                d.rounded_rectangle([x, y, x + w - 1, y + h - 1], radius=min(8, h / 4), outline=col, width=2)
            ah = min(h * 0.25, 10)
            ax, ay = x + w - ah * 2.6, y + h / 2 - ah / 2
            d.polygon([(ax, ay), (ax + ah * 1.6, ay), (ax + ah * 0.8, ay + ah)], fill=col)
            if not el.valid:
                self.problem('drop-down "%s" is bound to a parameter the plugin does not have' % label, rect)
                return
            if not el.steps:
                self.problem('drop-down "%s" lists no choices: its parameter has no replacementStrings in this file'
                             % label, rect)
                return
            self.text(canvas, el.display, style, (x + 12, y, w - 12 - ah * 3, h), label)
        elif ctype == "EditNumberSlider":
            if el.valid:
                self.text(canvas, el.display, data.get("textStyle") or {}, rect, label)
        elif ctype == "Decorator":
            if el.valid:
                col = colour(data.get("foregroundColour"), (230, 230, 230, 255))
                d.polygon([(x, y + h * 0.3), (x + w, y + h * 0.3), (x + w / 2, y + h * 0.75)], fill=col)
        elif ctype in PLACEHOLDER:
            d.rectangle([x, y, x + w - 1, y + h - 1], fill=(120, 120, 140, 50), outline=(160, 160, 180, 160))
            self.text(canvas, ctype, {"font": {"name": "Roboto", "style": "Regular", "height": min(22, h * 0.6)},
                                      "colour": "ffa0a0b4", "justification": "horizontallyCentred verticallyCentred"},
                      rect, label, check=False)
        else:
            self.problem('"%s": component type "%s" is not a widget or a defined component, so nothing is drawn'
                         % (label, ctype), rect)

    def fill(self, canvas, rect, rgba):
        if rgba and rgba[3]:
            x, y, w, h = rect
            layer = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
            ImageDraw.Draw(layer).rectangle([x, y, x + w - 1, y + h - 1], fill=rgba)
            canvas.alpha_composite(layer)

    def draw_image(self, canvas, path, folder, rect, label="", mode="stretch"):
        """mode: stretch (to the bounds), fit (scaled to fit, proportions kept, centred), own (own size from the
        top-left corner) or own_centred (own size, centred); "own" modes are clipped to the bounds."""
        if path == "Invalid":           # the MPC's own name for "no picture": nothing is drawn
            return
        img = self.image(path, folder)
        if img is None:
            self.problem('image "%s" not found (used by "%s")' % (path, label), rect)
            return
        x, y, w, h = rect
        if int(w) <= 0 or int(h) <= 0:
            return
        bw, bh = int(round(w)), int(round(h))
        ox = oy = 0
        if mode == "stretch":
            if img.size != (bw, bh):
                img = img.resize((max(1, bw), max(1, bh)), Image.LANCZOS)
        elif mode == "fit":
            if img.size != (bw, bh):
                sc = min(w / img.width, h / img.height)
                img = img.resize((max(1, int(round(img.width * sc))), max(1, int(round(img.height * sc)))), Image.LANCZOS)
            ox, oy = (bw - img.width) // 2, (bh - img.height) // 2
        else:
            if mode == "own_centred":
                ox, oy = (bw - img.width) // 2, (bh - img.height) // 2
            # clip to the bounds
            img = img.crop((max(0, -ox), max(0, -oy), min(img.width, bw - ox), min(img.height, bh - oy)))
            ox, oy = max(0, ox), max(0, oy)
            if img.width <= 0 or img.height <= 0:
                return
        self.paste(canvas, img, int(round(x)) + ox, int(round(y)) + oy)

    @staticmethod
    def paste(canvas, img, x, y):
        """alpha_composite that tolerates pictures reaching past the canvas edges."""
        l, t = max(0, -x), max(0, -y)
        r, b = min(img.width, canvas.width - x), min(img.height, canvas.height - y)
        if r > l and b > t:
            canvas.alpha_composite(img.crop((l, t, r, b)) if (l, t, r, b) != (0, 0, img.width, img.height) else img,
                                   (x + l, y + t))

    def film_strip(self, canvas, path, folder, frames, el, rect, label, invert, fit=False, stretch=False):
        img = self.image(path, folder)
        if img is None:
            self.problem('film strip "%s" not found (used by "%s")' % (path, label), rect)
            return
        frames = max(1, frames)
        fh = img.height // frames
        v = 1.0 - el.value if invert else el.value
        i = int(round(max(0.0, min(1.0, v)) * (frames - 1)))
        frame = img.crop((0, i * fh, img.width, (i + 1) * fh))
        x, y, w, h = rect
        if stretch:         # an Image film strip: the frame stretched to the bounds
            bw, bh = max(1, int(round(w))), max(1, int(round(h)))
            if frame.size != (bw, bh):
                frame = frame.resize((bw, bh), Image.LANCZOS)
            self.paste(canvas, frame, int(round(x)), int(round(y)))
            return
        if fit or (int(round(w)), int(round(h))) != frame.size:
            s = min(w / frame.width, h / frame.height)
            frame = frame.resize((max(1, int(frame.width * s)), max(1, int(frame.height * s))), Image.LANCZOS)
        canvas.alpha_composite(frame, (int(round(x + (w - frame.width) / 2)), int(round(y + (h - frame.height) / 2))))

    def generic_knob(self, d, rect, el, bipolar, with_label):
        x, y, w, h = rect
        size = min(w, h * (0.75 if with_label else 1.0))
        cx, cy, r = x + w / 2, y + size / 2, size / 2 - 3
        d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=(90, 90, 92, 255), width=max(2, int(r / 8)))
        start, end = 135, 135 + 270 * el.value
        if bipolar:
            start, end = sorted((270.0, 135 + 270 * el.value))
        if end > start:
            d.arc([cx - r, cy - r, cx + r, cy + r], start, end, fill=(211, 17, 69, 255), width=max(2, int(r / 8)))

    def slider(self, canvas, d, data, rect, el, folder, label):
        x, y, w, h = rect
        st = data.get("sliderType", "GenericLegacy")
        if st == "TrackAndThumb" and data.get("thumbImage"):
            img = self.image(data["thumbImage"], folder)
            if img is not None:
                vertical = data.get("direction") == "Vertical"
                tx = x + (w - img.width) / 2 if vertical else x + (w - img.width) * el.value
                ty = y + (h - img.height) * (1 - el.value) if vertical else y + (h - img.height) / 2
                canvas.alpha_composite(img, (int(tx), int(ty)))
            return
        if st == "ColourBar":
            d.rectangle([x, y, x + w - 1, y + h - 1], fill=colour(data.get("backgroundColour"), (42, 42, 42, 255)),
                        outline=colour(data.get("outlineColour")))
            vc = colour(data.get("valueColour"), (211, 17, 69, 255))
            if data.get("direction") == "Vertical":
                d.rectangle([x, y + h * (1 - el.value), x + w - 1, y + h - 1], fill=vc)
            else:
                d.rectangle([x, y, x + w * el.value, y + h - 1], fill=vc)
            return
        # GenericLegacy: name and value header over a bar.
        style = {"font": {"name": "Titillium Web", "style": "SemiBold", "height": 26.0}, "colour": "ffffffff",
                 "justification": "left verticallyCentred", "case": "Upper Case"}
        self.text(canvas, el.name, style, (x + 8, y + 4, w * 0.6, h * 0.45), label, check=False)
        style = dict(style, justification="right verticallyCentred", case="Original")
        self.text(canvas, el.display, style, (x + w * 0.4, y + 4, w * 0.6 - 8, h * 0.45), label, check=False)
        by = y + h * 0.62
        d.rectangle([x + 8, by, x + w - 8, by + h * 0.22], fill=(58, 58, 60, 255))
        d.rectangle([x + 8, by, x + 8 + (w - 16) * el.value, by + h * 0.22], fill=(211, 17, 69, 255))

    def text(self, canvas, text, style, rect, label, check=True):
        if not text:
            return
        font_d = style.get("font") or {}
        case = style.get("case", "Original")
        if case == "Upper Case":
            text = text.upper()
        elif case == "Lower Case":
            text = text.lower()
        font = self.fonts.get(font_d.get("name", "Titillium Web"), font_d.get("style", "Regular"),
                              float(font_d.get("height") or 20))
        x, y, w, h = rect
        just = style.get("justification", "left verticallyCentred")
        left, top, right, bottom = font.getbbox(text)
        tw = right - left
        asc, desc = font.getmetrics()
        th = asc + desc
        if check and tw > w + 1:
            self.problem('text "%s" (%s) is %d px wide in a %d px box: the MPC shrinks or cuts it'
                         % (text, label, tw, w), rect)
        tx = x + (w - tw) / 2 if "horizontallyCentred" in just else (x + w - tw if "right" in just else x)
        ty = y + (h - th) / 2 if "verticallyCentred" in just else (y + h - th if "bottom" in just else y)
        layer = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
        ld = ImageDraw.Draw(layer)
        ld.text((tx - left, ty), text, font=font, fill=colour(style.get("colour"), (255, 255, 255, 255)))
        mask = Image.new("L", canvas.size, 0)
        ImageDraw.Draw(mask).rectangle([x, y, x + w, y + h], fill=255)    # clip to the label's box
        layer.putalpha(Image.composite(layer.getchannel("A"), Image.new("L", canvas.size, 0), mask))
        canvas.alpha_composite(layer)

    def check_overlaps(self):
        tx, ty, tw, th = self.tab_rect
        leaves = self.leaves
        for i, (la, ha, (x, y, w, h)) in enumerate(leaves):
            if x < tx - 1 or y < ty - 1 or x + w > tx + tw + 1 or y + h > ty + th + 1:
                self.problem('control "%s" reaches outside the page (%d, %d, %d x %d)' % (la, x, y, w, h), (x, y, w, h))
            for lb, hb, (x2, y2, w2, h2) in leaves[i + 1:]:
                if ha == hb:
                    continue    # two views of one parameter (a knob and its value field) may overlap on purpose
                ox = min(x + w, x2 + w2) - max(x, x2)
                oy = min(y + h, y2 + h2) - max(y, y2)
                if ox > 12 and oy > 12:
                    self.problem('controls "%s" and "%s" overlap (%d x %d px)' % (la, lb, ox, oy), (x, y, w, h))
        self.leaves = []


# --------------------------------------------------------------------------------------------
# Files
# --------------------------------------------------------------------------------------------
def component_defs(path, seen=None):
    """name -> (definition, folder) for a skin file and everything it imports (local definitions win)."""
    seen = set() if seen is None else seen
    real = os.path.realpath(path)
    if real in seen:
        return {}
    seen.add(real)
    try:
        data = validate.load_json_last_wins(path)
    except (OSError, ValueError):
        return {}
    defs_obj = data.get("pageData", {}).get("componentDefinitions") if "pageData" in data else data
    if not isinstance(defs_obj, dict):
        return {}
    folder = os.path.dirname(path)
    out = {}
    for imp in defs_obj.get("importFiles") or []:
        if isinstance(imp, str):
            out.update(component_defs(os.path.normpath(os.path.join(folder, imp)), seen))
    for e in defs_obj.get("localComponentDefinitions") or []:
        if isinstance(e, dict) and isinstance(e.get("value"), dict):
            out[e.get("key")] = (e["value"], folder)
    return out


def selector_contexts(path):
    """{selector: {other selector: state}}: what must be selected for a selector's own buttons to be visible.
    A section's tabs on the second page only show while that page is selected, so drawing them needs the page too."""
    data = validate.load_json_last_wins(path)
    page = data["pageData"]
    defs = component_defs(path)
    out = {}

    def walk(definition, conds, depth):
        if depth > 24:
            return
        for e in definition.get("componentsData") or []:
            if not isinstance(e, dict):
                continue
            c = dict(conds)
            for h in (e.get("bounds") or {}).get("additionalInvalidatingHandles") or []:
                m = re.fullmatch(r"IndexedEnabling/(\d+)/\d+/Local/\d+/(.+)", h) if isinstance(h, str) else None
                if m:
                    c[m.group(2)] = int(m.group(1))
            comp = e.get("componentData") or {}
            data_ = comp.get("data") if isinstance(comp.get("data"), dict) else {}
            bound = [data_.get("handleName") or ""] + [m.get("value") or "" for m in
                                                        (e.get("handle remapping") or {}).get("map") or []
                                                        if isinstance(m, dict)]
            for b in bound:
                m = re.fullmatch(r"Local/\d+/(.+)", b) if isinstance(b, str) else None
                if m and m.group(1) not in out:
                    out[m.group(1)] = {k: v for k, v in c.items() if k != m.group(1)}
            if comp.get("type") in defs:
                walk(defs[comp["type"]][0], c, depth + 1)

    for tab in page.get("tabs") or []:
        if not isinstance(tab, dict):
            continue
        if isinstance(tab.get("componentDefinition"), dict):
            walk(tab["componentDefinition"], {}, 0)
        elif tab.get("componentName") in defs:
            walk(defs[tab["componentName"]][0], {}, 0)
    return out


def render_file(path, params, overrides, qlinks, fonts, outline, locals_=None):
    """Returns (list of (tab name, image, scale), problems)."""
    data = validate.load_json_last_wins(path)
    page = data["pageData"]
    reps = {r["key"]: r["value"] for r in page.get("replacementStrings") or [] if isinstance(r, dict)}
    model = Model(params, overrides, reps, qlinks, locals_)
    r = Renderer(path, page, component_defs(path), model, fonts, outline)
    out = []
    tabs = [t for t in page.get("tabs") or [] if isinstance(t, dict)]

    def key(t):
        k, sub = t.get("fnKeyIndex", 0), t.get("fnKeySubIndex", 0)
        return (k if isinstance(k, int) else 0, sub if isinstance(sub, int) else 0)
    subs = {}
    for t in tabs:
        subs[key(t)[0]] = max(subs.get(key(t)[0], 0), key(t)[1] + 1)
    # The MPC software orders tabs by function key, then sub-tab (and lays them side by side in that order).
    for i, tab in sorted(enumerate(tabs), key=lambda it: (key(it[1]), it[0])):
        r.boxes = []
        model.subtab = (key(tab)[1], subs[key(tab)[0]])
        img = r.render_tab(tab, key(tab)[0] + 1)
        scale = float(tab.get("scale", 1.0)) if tab.get("version", 1) >= 3 else 1.0
        out.append((tab.get("tabName") or "tab %d" % (i + 1), img, scale))
    return out, r.problems, r.view_counts


def side_by_side(tabs, extra_scale, zoom):
    """The desktop's arrangement: tabs scaled and placed left to right, top-aligned."""
    scaled = []
    for _name, img, scale in tabs:
        s = scale * extra_scale * zoom
        scaled.append(img.resize((max(1, int(round(img.width * s))), max(1, int(round(img.height * s)))),
                                 Image.LANCZOS))
    w = sum(i.width for i in scaled)
    h = max(i.height for i in scaled)
    strip = Image.new("RGBA", (w, h), (0, 0, 0, 255))
    x = 0
    for i in scaled:
        strip.alpha_composite(i, (x, 0))
        x += i.width
    return strip, scaled[0].width


def parse_overrides(sets, params):
    out = {}
    by_name = {p.get("name"): p for p in params}
    for s in sets or []:
        if "=" not in s:
            raise SystemExit("ERROR  --set needs NAME=VALUE, got %r" % s)
        k, v = [t.strip() for t in s.split("=", 1)]
        p = by_name.get(k) or (params[int(k)] if k.isdigit() and int(k) < len(params) else None)
        if p is None:
            raise SystemExit("ERROR  --set: no parameter named %r (names are in build/params.json)" % k)
        choices = p.get("choices") or []
        if v in choices:
            out[p["index"]] = choices.index(v) / max(1, len(choices) - 1)
            continue
        try:
            f = float(v)
        except ValueError:
            raise SystemExit("ERROR  --set %s: %r is not one of its choices %s or a 0..1 number" % (k, v, choices))
        if not 0.0 <= f <= 1.0:
            raise SystemExit("ERROR  --set %s: use a normalised value from 0 to 1 (or a choice name)" % k)
        out[p["index"]] = f
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description="Draw a plugin's skins (touch pages and desktop layouts) to PNG files.")
    ap.add_argument("target", help="plugin project folder (built), or a built plugin folder")
    ap.add_argument("--file", action="append", help="only this skin file (repeatable), e.g. GUI-Popout.json")
    ap.add_argument("--out", help="output folder (default <project>/build/preview)")
    ap.add_argument("--params", help="params.json (default <project>/build/params.json)")
    ap.add_argument("--set", action="append", metavar="NAME=VALUE", help="change a parameter before drawing")
    ap.add_argument("--local", action="append", metavar="ID=N",
                    help="set a UI-only Local/<n>/<id> value (a tab or panel selector) before drawing, e.g. panel=2")
    ap.add_argument("--no-states", action="store_true",
                    help="do not also draw each tab/panel selector state (Local/<n>/<id>) one at a time")
    ap.add_argument("--zoom", type=float, default=1.0, help="desktop layouts: 1 = 100 %% (default), 2 = Retina / 200 %%")
    ap.add_argument("--outline", action="store_true", help="draw every control's bounds, problems in red")
    args = ap.parse_args(argv)

    folder, default_params = validate.locate(args.target)
    if folder is None or not os.path.isdir(folder):
        print("ERROR  no built plugin folder found for %s (run tools/build.py first)" % args.target)
        return 1
    skins = os.path.join(folder, "Plugin Skins")
    if not os.path.isdir(skins):
        print("ERROR  %s has no Plugin Skins folder: the MPC shows its generic parameter UI" % folder)
        return 1
    params_path = args.params or default_params
    params = []
    if params_path and os.path.isfile(params_path):
        params = json.load(open(params_path, encoding="utf-8")).get("params", [])
    else:
        print("WARN   no params.json: parameters show no names or values (build the plugin first)")
    overrides = parse_overrides(args.set, params)
    locals_ = {}
    for item in args.local or []:
        k, _, v = item.partition("=")
        if not v.strip().isdigit():
            print("ERROR  --local needs ID=N with a whole number, got %r" % item)
            return 1
        locals_[k.strip()] = int(v)
    kind = "instrument"
    try:
        pj = json.load(open(os.path.join(folder, "plugin.json"), encoding="utf-8"))
        kind = pj.get("kind") or ("effect" if pj.get("isInstrument") is False else "instrument")
    except (OSError, ValueError):
        pass
    qlinks = {}
    try:
        qlinks = validate.load_json_last_wins(os.path.join(skins, "Q-Links.json")).get("Screen Mode Q-Links") or {}
    except (OSError, ValueError):
        pass

    out_dir = args.out or os.path.join(os.path.dirname(folder), "preview")
    if not args.out and os.path.basename(os.path.dirname(folder)) != "build":
        out_dir = os.path.join(folder, "..", "preview")
    os.makedirs(out_dir, exist_ok=True)
    fonts = Fonts()

    names = sorted(f for f in os.listdir(skins) if f.endswith(".json") and
                   (f.startswith("TUI") or validate.GUI_FILE_RE.match(f)))
    if args.file:
        names = [f for f in args.file]
    gui_files = [f for f in names if validate.GUI_FILE_RE.match(f)]
    all_gui = [f for f in os.listdir(skins) if validate.GUI_FILE_RE.match(f)]
    total_problems = 0
    written = []
    tui_tabs = None
    for name in names:
        path = os.path.join(skins, name)
        if not os.path.isfile(path):
            print("ERROR  %s not found in %s" % (name, skins))
            return 1
        try:
            tabs, problems, counts = render_file(path, params, overrides, qlinks, fonts, args.outline, locals_)
        except (ValueError, KeyError, TypeError) as e:
            print("ERROR  %s could not be read: %s" % (name, e))
            total_problems += 1
            continue
        # Pictures drawn with --local carry those states in their names, so they never replace the default picture.
        stem = name[:-5] + "".join("@%s=%d" % kv for kv in sorted(locals_.items()))
        # Every other state of each UI-only selector (tab buttons, "more" toggles), one selector at a time, with
        # whatever must be selected for its buttons to show (the page a section's tabs are on).
        state_images = []
        if not args.no_states:
            text = open(path, encoding="utf-8").read()
            selectors = {}
            for n, ident in re.findall(r"Local/(\d+)/([^\"/\],]+)", text):
                selectors[ident] = max(selectors.get(ident, 0), int(n))
            contexts = selector_contexts(path)
            for ident in sorted(selectors):
                if ident in locals_:
                    continue
                context = {k: v for k, v in contexts.get(ident, {}).items() if k not in locals_}
                for v in range(1, selectors[ident]):
                    state = dict(context, **{ident: v})
                    st_tabs, st_problems, st_counts = render_file(path, params, overrides, qlinks, fonts,
                                                                  args.outline, dict(locals_, **state))
                    counts += st_counts
                    label = "@".join("%s=%d" % (k, state[k]) for k in sorted(context) + [ident]
                                     if k == ident or state[k])         # a context at its first state is the default
                    state_images.append((label, st_tabs))
                    for msg, rect in st_problems:
                        if msg not in [m for m, _r in problems]:
                            problems.append(("[%s] %s" % (label.replace("@", ", "), msg), rect))
        if name.startswith("TUI"):
            if name == "TUI.json":
                tui_tabs = tabs
            for label, st in [("", tabs)] + [("@" + l, t) for l, t in state_images]:
                for i, (tname, img, _s) in enumerate(st):
                    fn = os.path.join(out_dir, "%s-%d-%s%s.png" % (stem, i + 1, re.sub(r"[^A-Za-z0-9]+", "_", tname), label))
                    img.convert("RGB").save(fn)
                    written.append(fn)
        else:
            strip, first_w = side_by_side(tabs, 1.0, args.zoom)
            fn = os.path.join(out_dir, "%s.png" % stem)
            strip.convert("RGB").save(fn)
            written.append(fn)
            for label, st_tabs in state_images:
                st_strip, _w = side_by_side(st_tabs, 1.0, args.zoom)
                fn = os.path.join(out_dir, "%s@%s.png" % (stem, label))
                st_strip.convert("RGB").save(fn)
                written.append(fn)
            roles = validate.gui_roles(name, all_gui, kind)
            total = len(set(re.findall(r'"Parameter (\d+)"', open(path, encoding="utf-8").read())))
            print("OK     %s: %d x %d px%s (%s); shows up to %d of its %d parameters at once%s"
                  % (name, strip.width, strip.height, " at zoom %g" % args.zoom if args.zoom != 1 else "",
                     " and ".join(roles) if roles else "replaced by a more specific file", max(counts or [0]), total,
                     ", over %d views" % len(counts) if len(counts) > 1 else ""))
            if "plugin window" in roles and len(tabs) > 1:
                print("       the plugin window opens %d px wide (its first tab) and scrolls to the rest" % first_w)
        for msg, _rect in problems:
            print("WARN   %s: %s" % (name, msg))
        total_problems += len(problems)

    # What the desktop shows where there is no GUI file.
    if tui_tabs and not args.file:
        bases = {f.split(" - ")[0].replace(".json", "") for f in all_gui}
        places = []
        if not bases & {"GUI-Popout", "GUI"}:
            places.append("plugin window")
        if kind != "effect" and not bases & {"GUI-ProgramEdit", "GUI"}:
            places.append("Program Edit panel")
        if places:
            strip, first_w = side_by_side(tui_tabs, TUI_DESKTOP_SCALE, args.zoom)
            fn = os.path.join(out_dir, "desktop-fallback.png")
            strip.convert("RGB").save(fn)
            written.append(fn)
            print("OK     no GUI layout for the %s: the desktop shows the touch pages at 0.57 side by side, %d x %d px%s"
                  % (" or ".join(places), strip.width, strip.height,
                     " (the plugin window opens %d px wide)" % first_w if len(tui_tabs) > 1 else ""))

    if fonts.missing:
        print("WARN   tools/fonts is missing a font, so text uses Pillow's built-in font and sizes are approximate")
    for fn in written:
        print("wrote  %s" % os.path.relpath(fn))
    print("%d problem%s" % (total_problems, "" if total_problems == 1 else "s"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
