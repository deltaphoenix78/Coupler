#!/usr/bin/env python3
"""gui_builder.py - build structured desktop layouts (GUI-Popout.json, GUI-ProgramEdit.json) in a few lines.

Writing a scripted layout by hand is hundreds of lines of nested JSON, which pushes layouts towards one flat page
of knobs. This module gives the building blocks of a navigable layout instead (docs/desktop-gui.md section 2):

    panels with headings          panel(), text()
    artwork                       image(), strip() (a picture that follows a parameter, or animates)
    standard control cells        knob_cell(), large_knob_cell(), fader_cell(), toggle_cell(), combo_cell(),
                                  segmented() (a row, a column or a grid of choices)
    your own knob or fader art    add_strip("dial", "dial.png", 180, 180) then knob_cell(..., kind="dial")
    tabs that switch content      tabs() + group(..., when=L.on_tab(id, i))         (pages, tabbed sections)
    "..." detail panels           more_button() + group(..., when=L.on_tab(id, 0/1))
                                  (both take on_image= / off_image= for your own button art)
    a picture behind everything   save(..., background_image="panel.png")
    MPE settings (MPE plugins)    mpe_button() + mpe_popup(): the MPC's standard MPE settings in a pop-up
    content that follows a mode   group(..., when=L.when(param, choice))
    reusable sections             define() + use(name, rect, handles={"Rate": "LFO Rate", ...})

Every function returns a LIST of pieces: combine them with + and collect them in one list for save().
Parameters are given by NAME (from build/params.json), every bound Label gets a valid handle, and the file's
replacementStrings are filled in for every choice and bool parameter it shows (so drop-downs, segmented switches
and switches work). Coordinates are design pixels; save(..., scale=0.5) draws the window at half size (the 2x rule).

Sizes follow the text (docs/ui-design.md): text is L.TEXT (32 design px, 16 px = 12 pt on screen at scale 0.5, still
readable when the window is scaled to 80 %), titles L.TITLE, text rows L.ROW tall, and the controls are drawn in
proportion to it: 120 px knobs in 200 px wide cells, 56 px segments and drop-downs. The kit pictures (knobs, faders,
switches, tabs, "..." and the MPE pieces) are made at exactly the size they are placed at, in the project's kit
colours, by save().

Example (examples/SimpleSynth/gui_layout.py is a complete one):

    import sys; sys.path.insert(0, "tools")
    from gui_builder import Layout
    L = Layout("plugins/MyPlugin/build/params.json", accent="ffd31145")
    root = []
    root += L.panel(24, 24, 600, 400, "OSCILLATOR")
    root += L.tabs("osc", ["OSC 1", "OSC 2"], 360, 32, 120, 44)
    root += L.group(L.knob_cell("Osc1 Level", 0, 0), 40, 100, 160, 200, when=L.on_tab("osc", 0))
    root += L.group(L.knob_cell("Osc2 Level", 0, 0), 40, 100, 160, 200, when=L.on_tab("osc", 1))
    L.save("plugins/MyPlugin/assets/GUI-Popout.json", "My Plugin", root, 1400, 900, scale=0.5)

Then build and look at it: python tools/preview_ui.py plugins/MyPlugin (it also draws every tab state).
Standard library only. Python 3.9+.
"""

import json
import os

# Kit film strips for the desktop (design px at 2x): kind -> (art, frame size, frames). save() draws each one used as
# <art>_<w>x<h>.png next to the layout file, in the kit colours; sizes are in proportion to 32 px text.
KIT = {
    "knob_uni": ("knob_uni", (120, 120), 127), "knob_bi": ("knob_bi", (120, 120), 127),
    "knob_small_uni": ("knob_uni", (72, 72), 127), "knob_small_bi": ("knob_bi", (72, 72), 127),
    "knob_large_uni": ("knob_uni", (150, 150), 127), "knob_large_bi": ("knob_bi", (150, 150), 127),
    "fader_h_uni": ("fader_h_uni", (280, 48), 127), "fader_h_bi": ("fader_h_bi", (280, 48), 127),
    "fader_v_uni": ("fader_v_uni", (48, 200), 127), "fader_v_bi": ("fader_v_bi", (48, 200), 127),
}
FILM_ARTS = ("knob_uni", "knob_bi", "fader_h_uni", "fader_h_bi", "fader_v_uni", "fader_v_bi", "mpe_depth_uni",
             "mpe_depth_bi")


def contrast_ratio(a, b):
    """WCAG contrast ratio of two AARRGGBB colours (alpha ignored): 1 (same) to 21 (black on white)."""
    def lum(c):
        ch = [int(c[i:i + 2], 16) / 255.0 for i in (2, 4, 6)]
        ch = [v / 12.92 if v <= 0.03928 else ((v + 0.055) / 1.055) ** 2.4 for v in ch]
        return 0.2126 * ch[0] + 0.7152 * ch[1] + 0.0722 * ch[2]
    hi, lo = sorted((lum(a), lum(b)), reverse=True)
    return (hi + 0.05) / (lo + 0.05)


class Layout:
    TEXT = 32      # names, values, captions, headings: 16 px (12 pt) on screen at scale 0.5 (docs/ui-design.md)
    TITLE = 48     # the plugin's name in the header
    ROW = 44       # height of a line of TEXT
    GAP = 8        # between a cell's name, control and value

    def __init__(self, params_json, accent="ffd31145", text="ffe6e6e6", dim="ff9a9a9e", background="ff141415",
                 panel="ff232325", rule="ff3a3a3c", font="Titillium Web", kit=None):
        """accent: selected tabs and segments, the kit's arcs, and headings when it is light enough to read as text
        (4.5:1 against the panel; otherwise headings use `text`); text: values; dim: control names.
        kit: the UI kit colours for the tab, "..." and button art made at other sizes (_art()): a theme name or
        {"theme": .., "accent": ..} as in ui.json. By default the project's own: the "kit" of its ui.json (or
        mpe_ui.json), found from params_json (<project>/build/params.json); without one, `accent`."""
        with open(params_json, encoding="utf-8") as f:
            self.params = json.load(f)["params"]
        self.by_name = {p["name"]: p for p in self.params}
        self.accent, self.text_colour, self.dim, self.background = accent, text, dim, background
        self.panel_colour, self.rule_colour, self.font = panel, rule, font
        self.defs = {}          # component name -> definition
        self.used = set()       # parameter indices shown
        self.locals = {}        # selector id -> number of states
        self.images = set()
        self.kit = dict(KIT)    # film strips by kind; add_strip() adds your own
        self.stepped = {}       # parameter index -> value names, for whole-number parameters shown as drop-downs
        self.sized = {}         # image file -> (kit art, on, w, h): kit button art drawn by save() at a size of its own
        self.kit_spec = kit if kit is not None else self._project_kit(params_json)
        self._n = 0
        under = panel if panel[:2].lower() not in ("00", "0") and panel != "0" else background
        self.heading = accent if contrast_ratio(accent, under) >= 4.5 else text

    # ---- kit button art at the size it is used ---------------------------------------------
    # The desktop draws a button's images at their own size, not scaled to the button (the "on" image centred, the
    # "off" image from the top-left corner), so a picture that is not exactly the button's size looks cut off or
    # out of place. Kit art (tabs, "..." buttons, plain buttons) is therefore made at the size each button is placed
    # at: <art>_<on|off>_<w>x<h>.png, which save() draws next to the layout file in the project's kit colours
    # (Layout(kit=...)), even at the kit's own size, so the layout never
    # depends on a kit file the project does not have.

    def _art(self, art, on, w, h):
        """The file name of kit art `art` made at w x h. on: True / False for a button's two states, None for a
        picture with one state (a film strip, the MPE lamp, the close button)."""
        w, h = int(round(w)), int(round(h))
        if on is None:
            name = "%s_%dx%d.png" % (art, w, h)
        else:
            name = "%s_%s_%dx%d.png" % (art, "on" if on else "off", w, h)
        self.__dict__.setdefault("sized", {})[name] = (art, on, w, h)     # (layout subclasses made before "sized")
        return name

    @staticmethod
    def _project_kit(params_json):
        """The "kit" of the project's ui.json, or of mpe_ui.json (a hand-written skin), or None."""
        project = os.path.dirname(os.path.dirname(os.path.abspath(params_json)))
        for name in ("ui.json", "mpe_ui.json"):
            try:
                with open(os.path.join(project, name), encoding="utf-8") as f:
                    spec = json.load(f)
            except (OSError, ValueError):
                continue
            if isinstance(spec, dict) and spec.get("kit") is not None:
                return spec["kit"]
        return None

    def write_art(self, out_dir, only=None):
        """Draw the kit art this layout made at sizes of its own (tab_on_120x48.png, ...) into out_dir. save() does
        this by itself; call it when you write the layout JSON yourself (pieces of this layout in a hand-written
        file). only: the image names to draw (by default all)."""
        self._render_sized(out_dir, only)

    def _render_sized(self, out_dir, only=None):
        if not getattr(self, "sized", None):
            return
        import importlib.util
        spec = importlib.util.spec_from_file_location(
            "_gui_builder_kit", os.path.join(os.path.dirname(os.path.abspath(__file__)), "make_ui_kit.py"))
        kit = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(kit)
        spec = getattr(self, "kit_spec", None)
        spec = {"theme": spec} if isinstance(spec, str) else (spec if isinstance(spec, dict) else {})
        theme = spec.get("theme") if spec.get("theme") in kit.THEMES else "mpc-red"
        accent = spec.get("accent") or (kit.THEMES[theme] if spec.get("theme") in kit.THEMES else self.accent)
        th = kit.make_theme(theme, accent=accent)
        for name, (art, on, w, h) in sorted(self.sized.items()):
            if only is not None and name not in only:
                continue                    # replaced by the layout's own art after it was placed
            if art == "tab":
                rows = kit.render_tab(th, on, w, h)[0]
            elif art == "more":
                rows = kit.render_more(th, on, w, h)[0]
            elif art in ("knob_uni", "knob_bi"):
                rows = kit.render_knob(w, kit.FRAMES, th, art == "knob_bi")
            elif art in FILM_ARTS:           # faders: horizontal unless taller than wide
                vertical = h > w
                rows = kit.render_fader(h if vertical else w, w if vertical else h, kit.FRAMES, th,
                                        art.endswith("_bi"), vertical)
            elif art == "toggle":
                rows = kit.render_toggle(th, on, w, h)[0]
            elif art == "mpe_lock":
                rows = kit.render_mpe_lock(th, on, w, h)[0]
            elif art == "mpe_led":
                rows = kit.render_mpe_led(th, w)
            elif art == "mpe_close":
                rows = kit.render_mpe_close(th, w, h)[0]
            else:
                rows = kit.render_button(th, on, w, h, led=False)[0]
            kit.write_png(os.path.join(out_dir, name), w, rows)

    def add_strip(self, kind, path, w, h, frames=127):
        """Register your own knob or fader film strip (vertical, frame 0 = minimum at the top, each frame w x h,
        drawn at that size: make it at the size you want it shown, e.g. tools/make_knob.py --size 180). Then use it
        anywhere a kind is taken: knob(..., kind="dial"), knob_cell(..., kind="dial"), fader(..., kind=...)."""
        self.kit[kind] = (path, (int(w), int(h)), int(frames))
        return kind

    def kit_strip(self, kind, art, w, h):
        """A kit film strip at a size of your own, as a new kind: kit_strip("knob_xl", "knob_uni", 200, 200), then
        knob_cell(..., kind="knob_xl"). art: knob_uni, knob_bi, fader_h_uni, fader_h_bi, fader_v_uni, fader_v_bi."""
        if art not in FILM_ARTS:
            raise KeyError("no kit film strip %r: use one of %s" % (art, ", ".join(FILM_ARTS)))
        self.kit[kind] = (art, (int(w), int(h)), 127)
        return kind

    def _strip(self, kind):
        """(file, (w, h), frames) of a film strip kind; the kit's are made at their size by save()."""
        if kind not in self.kit:
            raise KeyError("no film strip %r: use one of %s, or add_strip() your own" % (kind, ", ".join(sorted(self.kit))))
        f, (w, h), frames = self.kit[kind]
        if f in FILM_ARTS:
            f = self._art(f, None, w, h)
        return f, (w, h), frames

    # ---- handles -------------------------------------------------------------------------
    def handle(self, param):
        """'Cutoff' or 'Parameter 11' or 11 -> 'Parameter 11' (and remember it is shown)."""
        if isinstance(param, int):
            idx = param
        elif isinstance(param, str) and param.startswith("Parameter "):
            idx = int(param.split()[1])
        elif param in self.by_name:
            idx = self.by_name[param]["index"]
        else:
            raise KeyError("no parameter named %r (names are in build/params.json)" % param)
        self.used.add(idx)
        return "Parameter %d" % idx

    def choices(self, param):
        p = self.params[int(self.handle(param).split()[1])]
        return p.get("choices") or []

    def _steps(self, param):
        """A whole-number parameter (kind "int", with "min" and "max" in params.json) shown as a drop-down needs its
        values as replacementStrings, like a choice parameter; remember them for save()."""
        if isinstance(param, str) and param.startswith("@"):
            return
        p = self.params[int(self.handle(param).split()[1])]
        if not p.get("choices") and p.get("kind") == "int" and isinstance(p.get("min"), int) \
                and isinstance(p.get("max"), int) and 2 <= p["max"] - p["min"] + 1 <= 128:
            self.stepped[p["index"]] = [str(v) for v in range(p["min"], p["max"] + 1)]

    def when(self, param, choice):
        """Visibility: only while a choice/bool parameter is at `choice` (a name or an index)."""
        ch = self.choices(param)
        i = ch.index(choice) if isinstance(choice, str) else int(choice)
        return "IndexedEnabling/%d/%d/%s" % (i, max(2, len(ch)), self.handle(param))

    def on_tab(self, selector, index):
        """Visibility: only while UI selector `selector` (made by tabs() or more_button()) is at `index`."""
        n = self.locals.get(selector)
        if n is None:
            raise KeyError("selector %r is not defined yet: call tabs() or more_button() first" % selector)
        return "IndexedEnabling/%d/%d/Local/%d/%s" % (index, n, n, selector)

    # ---- JSON shapes ---------------------------------------------------------------------
    def _style(self, size, colour, weight="Regular", just="horizontallyCentred verticallyCentred", case="Original"):
        return {"version": 1, "font": {"version": 1, "name": self.font, "style": weight, "height": float(size)},
                "colour": colour, "justification": just, "case": case}

    @staticmethod
    def _entry(name, type_, data, rect, remap=None, when=None, hide_invalid=False):
        x, y, w, h = rect
        bounds = {"version": 2 if when else 1, "acceptsHWFocus": "No",
                  "showWhenDataModelInvalid": "Hide" if hide_invalid else "Show", "whenVisible": "Always",
                  "boundsType": "Absolute", "bounds": "%g %g %g %g" % (x, y, w, h)}
        if when:
            bounds["additionalInvalidatingHandles"] = list(when) if isinstance(when, (list, tuple)) else [when]
        return {"version": 2, "componentData": {"version": 1, "name": name, "type": type_, "data": data},
                "handle remapping": {"version": 1, "map": [{"key": k, "value": v} for k, v in (remap or {}).items()]},
                "bounds": bounds}

    @staticmethod
    def _definition(children, colour="0"):
        side = {"version": 1, "colour": colour, "image": ""}
        return {"version": 2, "actions": [], "backgroundData": {"version": 1, "focussed": dict(side), "unfocussed": dict(side)},
                "ignoreMousePresses": False, "disableCoarseDataWheel": False, "componentsData": children}

    def _bound(self, param):
        """remap for a widget bound to a parameter, or to 'Data' of the enclosing reusable section."""
        if isinstance(param, str) and param.startswith("@"):
            return {"Data": param[1:]}           # a named handle of a reusable section (see define())
        return {"Data": self.handle(param)}

    # ---- basic pieces --------------------------------------------------------------------
    def text(self, text, x, y, w, h, size=None, colour=None, weight="Regular", just="left verticallyCentred",
             case="Original", when=None):
        """Fixed text (size: L.TEXT unless given; never below it, docs/ui-design.md). Bound to Parameter 0 so it
        draws (a Label shows nothing while its handle is invalid)."""
        size = size or self.TEXT
        data = {"version": 1, "textStyle": self._style(size, colour or self.text_colour, weight, just, case),
                "type": "Text", "handleName": "Data", "text": text}
        return [self._entry("text " + text, "Label", data, (x, y, w, h), {"Data": "Parameter 0"}, when)]

    def name(self, param, x, y, w, h, size=None, colour=None, just="horizontallyCentred verticallyCentred", when=None):
        data = {"version": 1, "textStyle": self._style(size or self.TEXT, colour or self.dim, "SemiBold", just,
                                                       "Upper Case"),
                "type": "Name", "handleName": "Data"}
        return [self._entry("name", "Label", data, (x, y, w, h), self._bound(param), when, True)]

    def value(self, param, x, y, w, h, size=None, colour=None, just="horizontallyCentred verticallyCentred", when=None):
        data = {"version": 1, "textStyle": self._style(size or self.TEXT, colour or self.text_colour, "Regular", just),
                "type": "Value", "handleName": "Data"}
        return [self._entry("value", "Label", data, (x, y, w, h), self._bound(param), when, True)]

    def rect(self, x, y, w, h, colour, when=None):
        return [self._entry("rect", "Image", {"version": 2, "imageType": "Regular", "colour": colour, "image": "Invalid"},
                           (x, y, w, h), None, when)]

    def image(self, path, x, y, w, h, when=None):
        self.images.add(path)
        return [self._entry(path, "Image", {"version": 2, "imageType": "Regular", "colour": "0", "image": path},
                           (x, y, w, h), None, when)]

    def strip(self, path, x, y, w, h, frames, param=None, animated=False, when=None):
        """A picture from a vertical film strip: the frame follows `param` (an illustration per mode, a display
        that follows a value), or cycles by itself with animated=True. Not a control: it takes no clicks."""
        self.images.add(path)
        data = {"version": 2, "imageType": "FilmStrip", "colour": "0", "image": path, "numFrames": int(frames),
                "handleName": "Data"}
        if animated:
            data["animated"] = True
        remap = self._bound(param) if param is not None else {"Data": "Parameter 0"}
        return [self._entry(path, "Image", data, (x, y, w, h), remap, when)]

    def knob(self, param, x, y, kind="knob_uni", when=None):
        f, (w, h), frames = self._strip(kind)
        self.images.add(f)
        data = {"version": 3, "sliderStyle": "Vertical", "sensitivityScale": 1, "filmStrip": f, "numFrames": frames,
                "showsTooltip": False, "handleName": "Data"}
        return [self._entry("knob", "GuiKnob", data, (x, y, w, h), self._bound(param), when, True)]

    def fader(self, param, x, y, kind="fader_h_uni", when=None):
        f, (w, h), frames = self._strip(kind)
        self.images.add(f)
        data = {"version": 3, "sliderStyle": "Vertical" if w < h else "Horizontal", "sensitivityScale": 1,
                "filmStrip": f, "numFrames": frames, "showsTooltip": False, "handleName": "Data"}
        return [self._entry("fader", "GuiKnob", data, (x, y, w, h), self._bound(param), when, True)]

    TOGGLE = (80, 40)

    def toggle(self, param, x, y, when=None):
        w, h = self.TOGGLE
        on, off = self._art("toggle", True, w, h), self._art("toggle", False, w, h)
        self.images.update((on, off))
        data = {"version": 2, "onImage": on, "offImage": off, "buttonId": 1,
                "numButtonsInGroup": 1, "handleName": "Data", "gestureBehaviour": "Instant"}
        return [self._entry("toggle", "GuiButton", data, (x, y, w, h), self._bound(param), when, True)]

    def combo(self, param, x, y, w=240, h=56, when=None, colour=None, style="outlined", just=None):
        """A drop-down. A whole-number parameter (1 to 15 channels, 0 to 96 semitones) lists its values."""
        self._steps(param)
        data = {"version": 1, "textStyle": self._style(self.TEXT, colour or self.text_colour,
                                                       just=just or "horizontallyCentred verticallyCentred"),
                "style": style, "backgroundColour": "0", "gap": 0, "handleName": "Data"}
        return [self._entry("menu", "GuiComboBox", data, (x, y, w, h), self._bound(param), when, True)]

    # ---- cells: name on top, control, value below -------------------------------------------
    # A cell is a ROW-tall name, GAP, the control, GAP, a ROW-tall value: a knob cell is 200 wide and 224 tall
    # (knob height + 2 * (ROW + GAP)). label="ATTACK" shows fixed text instead of the parameter's own name (when a
    # tab or heading already says what the control belongs to, e.g. "AMP" + "ATTACK" rather than "AMP ATTACK").
    CELL_W = 200

    def cell_height(self, control_h):
        """The height of a cell around a control control_h tall."""
        return control_h + 2 * (self.ROW + self.GAP)

    def _title(self, param, label, x, y, w, when, just="horizontallyCentred verticallyCentred"):
        if label is None:
            return self.name(param, x, y, w, self.ROW, just=just, when=when)
        return self.text(label, x, y, w, self.ROW, self.TEXT, self.dim, "SemiBold", just=just, case="Upper Case",
                         when=when)

    def _cell(self, param, label, x, y, w, control, ch, when, value=True):
        top = y + self.ROW + self.GAP
        out = self._title(param, label, x, y, w, when) + control(top)
        if value:
            out += self.value(param, x, top + ch + self.GAP, w, self.ROW, when=when)
        return out

    def knob_cell(self, param, x, y, kind="knob_uni", w=None, when=None, label=None):
        """kind: a kit knob (knob_uni, knob_bi: 120 px; knob_small_*: 72; knob_large_*: 150, because a larger strip
        of 127 frames takes more than the 12 MB a picture may take decoded), one made with kit_strip() or one added
        with add_strip(). The cell is CELL_W wide, or the knob's width + 40 for a bigger
        knob; it is cell_height(knob height) tall (224 for the standard knob)."""
        f, (kw, kh), _ = self._strip(kind)
        w = w or max(self.CELL_W, kw + 40)
        return self._cell(param, label, x, y, w, lambda top: self.knob(param, x + (w - kw) / 2, top, kind, when),
                          kh, when)

    def small_knob_cell(self, param, x, y, bipolar=False, w=150, when=None, label=None):
        """A 72 px knob in a 150 wide, 176 tall cell: for a section with many controls."""
        return self.knob_cell(param, x, y, "knob_small_bi" if bipolar else "knob_small_uni", w, when, label)

    def large_knob_cell(self, param, x, y, bipolar=False, w=None, when=None, label=None):
        """A 150 px knob for a front panel (200 x 254)."""
        return self.knob_cell(param, x, y, "knob_large_bi" if bipolar else "knob_large_uni", w, when, label)

    def fader_cell(self, param, x, y, vertical=True, bipolar=False, w=None, when=None, label=None):
        """A vertical fader (48 x 200; the cell 120 wide, 304 tall) or a horizontal one (280 x 48; 280 x 152)."""
        kind = ("fader_v_" if vertical else "fader_h_") + ("bi" if bipolar else "uni")
        f, (fw, fh), _ = self._strip(kind)
        w = w or (max(fw, 120) if vertical else fw)
        return self._cell(param, label, x, y, w, lambda top: self.fader(param, x + (w - fw) / 2, top, kind, when),
                          fh, when)

    def toggle_cell(self, param, x, y, w=None, when=None, label=None):
        """A switch, centred where a knob cell has its knob, so a row of knobs and switches lines up (200 x 224)."""
        w = w or self.CELL_W
        tw, th = self.TOGGLE
        kh = self.kit["knob_uni"][1][1]
        return self._cell(param, label, x, y, w, lambda top: self.toggle(param, x + (w - tw) / 2, top + (kh - th) / 2,
                                                                         when), kh, when)

    def combo_cell(self, param, x, y, w=240, when=None, label=None):
        """A name over a 56 px drop-down (the drop-down shows the value): w x 108."""
        return self._cell(param, label, x, y, w, lambda top: self.combo(param, x, top, w, 56, when), 56, when,
                          value=False)

    SEGMENT_W = {2: 150, 3: 120, 4: 104, 5: 92}

    def _caption_w(self, captions, size=None):
        """A width that fits the longest caption at `size`, with 16 px either side (an estimate: Titillium Web
        averages under 0.46 em a character)."""
        size = size or self.TEXT
        return max(int(0.46 * size * len(str(c)) + 0.5) + 32 for c in captions)

    def segmented(self, param, x, y, seg_w=None, seg_h=56, labels=None, when=None, title=True, label=None,
                  columns=None, gap=0, on_image=None, off_image=None):
        """A choice/bool parameter as segments: click one to select it. In a row by default (2 to 5 choices);
        columns=1 stacks them in a column and columns=2, 3, ... makes a grid, which takes up to 12 choices
        (a waveform or filter-type picker). gap: pixels between segments. on_image/off_image: your own button
        art (drawn at its own size: make it seg_w x seg_h; the off image should be transparent where the
        choice's name shows through). By default the kit's tab art, made at seg_w x seg_h."""
        ch = labels or self.choices(param)
        n = len(ch)
        cols = n if columns is None else max(1, min(int(columns), n))
        if columns is None and not 2 <= n <= 5:
            raise ValueError("segmented() needs 2 to 5 choices in a row; %r has %d (use columns= for a grid of up "
                             "to 12, or combo())" % (param, n))
        if not 2 <= n <= 12:
            raise ValueError("segmented() needs 2 to 12 choices; %r has %d (use combo())" % (param, n))
        rows = (n + cols - 1) // cols
        seg_w = seg_w or max(self.SEGMENT_W[n] if columns is None else 150, self._caption_w(ch))
        width, height = cols * seg_w + (cols - 1) * gap, rows * seg_h + (rows - 1) * gap
        on_image = on_image or self._art("tab", True, seg_w, seg_h)
        off_image = off_image or self._art("tab", False, seg_w, seg_h)
        self.images.update((on_image, off_image))
        out = self._title(param, label, x, y, width, when, "left verticallyCentred") if title else []
        top = y + (self.ROW + self.GAP if title else 0)
        if not gap:
            out += self.rect(x, top, width, height, "ff2a2a2d", when)
        for i, c in enumerate(ch):
            sx, sy = x + (i % cols) * (seg_w + gap), top + (i // cols) * (seg_h + gap)
            if gap:
                out += self.rect(sx, sy, seg_w, seg_h, "ff2a2a2d", when)
            out += self.text(c, sx, sy, seg_w, seg_h, self.TEXT, self.text_colour,
                             just="horizontallyCentred verticallyCentred", when=when)
            data = {"version": 2, "onImage": on_image, "offImage": off_image, "buttonId": i,
                    "numButtonsInGroup": n, "handleName": "Data", "gestureBehaviour": "Instant"}
            out.append(self._entry("segment %s" % c, "GuiButton", data, (sx, sy, seg_w, seg_h),
                                   self._bound(param), when, True))
        return out

    # ---- structure -----------------------------------------------------------------------
    PANEL_TOP = 80     # a panel's content starts this far below its top: heading (ROW), rule, room

    def panel(self, x, y, w, h, title=None, when=None, colour=None):
        """A section: a lighter rectangle, its heading inside the top edge and a hairline rule under it. Put its
        content PANEL_TOP (80) below the panel's top."""
        out = self.rect(x, y, w, h, colour or self.panel_colour, when)
        if title:
            out += self.text(title, x + 24, y + 12, w - 48, self.ROW, self.TEXT, self.heading, "SemiBold", when=when)
            out += self.rect(x + 24, y + 62, w - 48, 2, self.rule_colour, when)
        return out

    def tabs(self, selector, labels, x, y, w=None, h=56, when=None, on_image=None, off_image=None,
             vertical=False, gap=0):
        """Tab buttons that switch content: a UI-only selector Local/<n>/<selector> (not saved, not automatable).
        Show content per tab with group(..., when=L.on_tab(selector, i)). on_image/off_image: your own tab art,
        w x h (the off image transparent where the caption shows through); by default the kit's, made at w x h.
        A label of None draws no caption, for tab images that carry their own text or icon. vertical=True stacks
        the tabs down the left of a section."""
        n = len(labels)
        self.locals[selector] = n
        w = w or max(160, self._caption_w([lab for lab in labels if lab is not None] or [""]))
        on_image = on_image or self._art("tab", True, w, h)
        off_image = off_image or self._art("tab", False, w, h)
        self.images.update((on_image, off_image))
        out = []
        for i, lab in enumerate(labels):
            tx, ty = (x, y + i * (h + gap)) if vertical else (x + i * (w + gap), y)
            if lab is not None:
                out += self.text(lab, tx, ty, w, h, self.TEXT, self.text_colour, "SemiBold",
                                 just="horizontallyCentred verticallyCentred", when=when)
            data = {"version": 2, "onImage": on_image, "offImage": off_image, "buttonId": i,
                    "numButtonsInGroup": n, "handleName": "Local/%d/%s" % (n, selector), "gestureBehaviour": "Instant"}
            out.append(self._entry("tab %s" % (lab if lab is not None else i), "GuiButton", data, (tx, ty, w, h),
                                   None, when))
        return out

    def more_button(self, selector, x, y, when=None, on_image=None, off_image=None, w=64, h=44):
        """A '...' toggle (selector with 2 states): show the compact content with on_tab(selector, 0) and the
        detail content with on_tab(selector, 1), in the same area. on_image/off_image: your own art, w x h
        (by default the kit's, made at w x h)."""
        self.locals[selector] = 2
        on_image = on_image or self._art("more", True, w, h)
        off_image = off_image or self._art("more", False, w, h)
        self.images.update((on_image, off_image))
        data = {"version": 2, "onImage": on_image, "offImage": off_image, "buttonId": 1,
                "numButtonsInGroup": 1, "handleName": "Local/2/%s" % selector, "gestureBehaviour": "Instant"}
        return [self._entry("more " + selector, "GuiButton", data, (x, y, w, h), None, when)]

    def group(self, children, x, y, w, h, when=None, name=None, colour="0"):
        """Wrap pieces (positioned relative to the group) into one component placed at x, y; `when` hides the whole
        group (a tab's or detail panel's content). A non-transparent `colour` covers whatever is underneath."""
        self._n += 1
        cname = name or "group%d" % self._n
        self.defs[cname] = self._definition(list(children), colour)
        return [self._entry(cname, cname, {"version": 1, "handleName": "Data"}, (x, y, w, h), None, when)]

    def define(self, name, children, colour="0"):
        """A reusable section. Inside it, bind widgets to named handles with '@Name' instead of a parameter:
        L.define("adsr", L.fader_cell("@A", 0, 0) + ...); then place it with use()."""
        self.defs[name] = self._definition(list(children), colour)
        return name

    def use(self, name, x, y, w, h, handles, when=None):
        """Place a reusable section, mapping its named handles to parameters: handles={"A": "Amp Attack", ...}."""
        remap = {k: self.handle(v) for k, v in handles.items()}
        return [self._entry(name, name, {"version": 1, "handleName": next(iter(remap))}, (x, y, w, h), remap, when)]

    # ---- MPE settings (plugins that call enableMpe()) ---------------------------------------------
    # The touch UI gets the MPE settings as a sub-page (tools/gen_ui.py). A desktop layout shows the same settings,
    # with the same names, grouping and arrangement, in a pop-up: mpe_button() somewhere in the window opens it, mpe_popup() (the
    # last thing in the root list, so it is drawn over everything) is the pop-up. Its pictures (switches, lamp, Param
    # Lock, zone and octave buttons, close button, depth faders) are made by save() at the size they are placed at.
    MPE = {"lock": "MPE Parameter Lock", "on": "MPE On", "zone": "MPE Zone", "channels": "MPE Channels",
           "bend": "MPE Bend Range", "perfLock": "MPE Perf Param Lock", "arpBend": "MPE Arp Bend to Oct"}
    MPE_ROWS = (("Press", "MPE Press", True), ("Slide", "MPE Slide", True), ("Arp Press", "MPE Arp Press", False),
                ("Arp Slide", "MPE Arp Slide", False))

    def _mpe_check(self):
        missing = [n for k, n in self.MPE.items() if k != "arpBend" and n not in self.by_name]
        if missing:
            raise KeyError("the plugin has no MPE parameters (%s): call enableMpe() in its constructor and rebuild"
                           % ", ".join(missing))

    def _button(self, name, param_or_handle, x, y, w, h, on_image, off_image, button_id=1, n=1, when=None):
        """A GuiButton bound to a parameter (by name) or to a handle string ("Local/2/mpe")."""
        self.images.update(i for i in (on_image, off_image) if i)
        data = {"version": 2, "onImage": on_image, "offImage": off_image, "buttonId": button_id,
                "numButtonsInGroup": n, "handleName": "Data", "gestureBehaviour": "Instant"}
        if isinstance(param_or_handle, str) and param_or_handle.startswith("Local/"):
            data["handleName"] = param_or_handle
            return [self._entry(name, "GuiButton", data, (x, y, w, h), None, when)]
        return [self._entry(name, "GuiButton", data, (x, y, w, h), self._bound(param_or_handle), when, True)]

    def _hit(self, name, param_or_handle, x, y, w, h, button_id=1, n=1, when=None):
        """An invisible button, placed AFTER a button's picture and caption. Every entry takes the clicks inside its
        rectangle and a later entry is on top, so a caption (a Label) or lamp drawn over a button makes that part of
        it dead; this one, over both, takes the clicks for the whole button. Its images are the kit's transparent
        hit_area.png (a button with no images at all draws a default box with its name on the MPC's touch screen)."""
        return self._button(name + " (click)", param_or_handle, x, y, w, h, "hit_area.png", "hit_area.png",
                            button_id, n, when)

    def _lamp(self, param, x, y, size=22, when=None):
        """The kit's two-frame lamp, lit while a switch is on."""
        img = self._art("mpe_led", None, size, size)
        self.images.add(img)
        data = {"version": 2, "imageType": "FilmStrip", "colour": "0", "image": img, "numFrames": 2,
                "handleName": "Data"}
        return [self._entry("lamp", "Image", data, (x, y, size, size), self._bound(param), when)]

    def mpe_button(self, x, y, selector="mpe", w=160, h=56, when=None):
        """An "MPE" button that opens mpe_popup(); its lamp shows whether MPE is on. Place it in the window's
        header. Sets the selector Local/2/<selector> to 1 (the pop-up's close button sets it back to 0)."""
        self._mpe_check()
        self.locals[selector] = 2
        out = self.image(self._art("button", False, w, h), x, y, w, h, when=when)
        out += self._lamp(self.MPE["on"], x + 18, y + (h - 22) / 2.0, when=when)
        out += self.text("MPE", x + 52, y, w - 60, h, self.TEXT, self.text_colour, "Bold", when=when)
        out += self._hit("MPE", "Local/2/%s" % selector, x, y, w, h, 1, 2, when)
        return out

    MPE_DIM = "b2161516"        # the cover over switched-off settings (the kit's mpe_dim colour)

    def _dimmer(self, name, param, x, y, w, h):
        """A translucent cover shown while a switch is off; a click on it turns the switch on."""
        off = self.when(param, 0)
        return self.rect(x, y, w, h, self.MPE_DIM, off) + self._hit(name, param, x, y, w, h, 1, 1, off)

    def mpe_popup(self, window_w, window_h, selector="mpe", width=1176):
        """The MPE settings as a pop-up over the whole window: MIDI Settings (MPE on/off and Param Lock, which keeps
        both; Lower / Upper Zone, Channels, Bend Range +/-); MPE Performance (Param Lock; Press and Slide, each with
        Dest. and Depth when the plugin has destinations to choose from; Arp Press, Arp Slide and Arp Bend to Octave
        for plugins with an arpeggiator). Everything under the MIDI Settings heading is dimmed while MPE is off, and
        a block's Dest. / Depth while its switch is off. Shown while Local/2/<selector> is 1 (mpe_button() sets it):
        put it LAST in the root list so it is drawn on top. The full-window backdrop dims the window and takes its
        clicks; the X closes the pop-up. window_w, window_h: the window's design size (as given to save())."""
        self._mpe_check()
        if selector not in self.locals:
            raise KeyError("call mpe_button(..., selector=%r) before mpe_popup()" % selector)
        P, W = self.MPE, width
        T = self.TEXT
        box = "ff303034"
        m = 36
        sub = []
        # Title and close
        sub += self.text("MPE", m, 10, 400, 74, 48, self.text_colour, "Bold")
        sub += self._button("close", "Local/2/%s" % selector, W - m - 64, 14, 64, 64,
                            self._art("mpe_close", None, 64, 64), self._art("mpe_close", None, 64, 64), 0, 2)
        sub += self.rect(m, 100, W - 2 * m, 2, self.rule_colour)
        # MIDI Settings: MPE On and the Param Lock (which keeps MPE On too) in the heading row; the zone as a boxed
        # pair of buttons on the left, Channels and Bend Range on the right
        sub += self.text("MIDI Settings", m, 116, 400, 72, 38, self.text_colour, "SemiBold")
        lw, lh = 280, 72
        lock_x = W - m - lw
        tw, th = self.TOGGLE
        sub += self.text("MPE On", lock_x - 32 - tw - 16 - 190, 116, 190, 72, T, self.text_colour, "SemiBold",
                         just="right verticallyCentred")
        sub += self.toggle(P["on"], lock_x - 32 - tw, 116 + (72 - th) / 2.0)
        sub += self._lock(P["lock"], lock_x, 116, lw, lh)
        body_top = 194
        zone = self.choices(P["zone"])
        zw = 496
        sub += self.rect(m, 200, zw, 166, box)
        labels = ("Lower Zone", "Upper Zone")[:len(zone)]
        zon, zoff = self._art("mpe_zone", True, zw - 20, 72), self._art("mpe_zone", False, zw - 20, 72)
        for i in range(len(labels)):
            sub += self._button("zone %d" % i, P["zone"], m + 10, 210 + i * 74, zw - 20, 72, zon, zoff, i, len(zone))
        for i, label in enumerate(labels):
            sub += self.text(label, m + 10, 210 + i * 74, zw - 20, 72, T, self.text_colour, "SemiBold",
                             just="horizontallyCentred verticallyCentred")
        for i in range(len(labels)):
            sub += self._hit("zone %d" % i, P["zone"], m + 10, 210 + i * 74, zw - 20, 72, i, len(zone))
        rx = m + zw + 32
        for i, (label, key) in enumerate((("Channels", "channels"), ("Bend Range +/-", "bend"))):
            ry = 200 + i * 88
            sub += self.rect(rx, ry, W - m - rx, 78, box)
            sub += self.text(label, rx + 24, ry, 290, 78, T, self.text_colour)
            sub += self.combo(P[key], rx + 300, ry + 11, W - m - rx - 320, 56, style="simple",
                              just="right verticallyCentred")
        sub += self.rect(m, 386, W - 2 * m, 2, self.rule_colour)
        # MPE Performance: a block per expression, two across
        sub += self.text("MPE Performance", m, 402, 600, 72, 40, self.text_colour, "Bold")
        sub += self._lock(P["perfLock"], W - m - lw, 402, lw, lh)
        rows = []
        for title, pre, bipolar in self.MPE_ROWS:
            if pre + " On" in self.by_name:
                dest, depth = pre + " Dest", pre + " Depth"
                rows.append((title, pre + " On", dest if dest in self.by_name else None,
                             depth if depth in self.by_name else None, bipolar))
        bw = (W - 2 * m - 32) / 2.0
        has_fields = any(r[2] or r[3] for r in rows)
        bh = 218 if has_fields else 64
        y = 492
        for i, (title, on, dest, depth, bipolar) in enumerate(rows):
            bx, by = m + (i % 2) * (bw + 32), y + (i // 2) * (bh + 22)
            sub += self.toggle(on, bx, by + 12)
            sub += self.text(title, bx + tw + 24, by, bw - tw - 24, 64, 36, self.text_colour, "SemiBold")
            fy = bottom = by + 70
            if dest:
                sub += self.rect(bx, fy, bw, 70, box)
                sub += self.text("Dest.", bx + 20, fy, 130, 70, T, self.dim)
                sub += self.combo(dest, bx + 146, fy + 7, bw - 160, 56, style="simple",
                                  just="right verticallyCentred")
                fy, bottom = fy + 80, fy + 70
            if depth:
                kind = "mpe_depth_bi" if bipolar else "mpe_depth_uni"
                self.kit.setdefault(kind, (kind, (240, 48), 127))
                sub += self.rect(bx, fy, bw, 70, box)
                sub += self.text("Depth", bx + 20, fy, 130, 70, T, self.dim)
                sub += self.fader(depth, bx + 146, fy + 11, kind)
                sub += self.value(depth, bx + 396, fy, bw - 408, 70, just="right verticallyCentred")
                bottom = fy + 70
            if dest or depth:
                sub += self._dimmer(title + " off", on, bx, by + 70, bw, bottom - by - 70)
        y += ((len(rows) + 1) // 2) * (bh + 22)
        if P["arpBend"] in self.by_name:
            labels = ("Off", "1 Oct Max", "2 Oct Max")
            sw, sh = 224, 70
            x0 = W - m - 3 * sw - 2 * 8
            on_img, off_img = self._art("mpe_octd", True, sw, sh), self._art("mpe_octd", False, sw, sh)
            sub += self.text("Arp Bend to Octave", m, y, x0 - m - 12, 74, 36, self.text_colour)
            for i in range(3):
                sub += self._button("bend %d" % i, P["arpBend"], x0 + i * (sw + 8), y + 2, sw, sh, on_img, off_img, i, 3)
            for i, label in enumerate(labels):
                sub += self.text(label, x0 + i * (sw + 8), y + 2, sw, sh, T, self.text_colour, "SemiBold",
                                 just="horizontallyCentred verticallyCentred")
            for i in range(3):
                sub += self._hit("bend %d" % i, P["arpBend"], x0 + i * (sw + 8), y + 2, sw, sh, i, 3)
            y += 90
        H = y + 10
        sub += self._dimmer("MPE off", P["on"], 4, body_top, W - 8, H - body_top - 4)
        if H > window_h - 16 or W > window_w - 16:
            raise ValueError("the MPE pop-up (%d x %d design px) does not fit the %d x %d window: make the window larger"
                             % (W, H, window_w, window_h))
        panel = self.group(sub, (window_w - W) / 2.0, (window_h - H) / 2.0, W, H, name="mpePanel", colour=self.panel_colour)
        return self.group(panel, 0, 0, window_w, window_h, when=self.on_tab(selector, 1), name="mpePopup",
                          colour="b4000000")

    def _lock(self, param, x, y, w=280, h=72):
        """A "Param Lock" switch (padlock; lit while presets keep these settings): the picture, its caption, and
        an invisible button over both, so a click anywhere on it switches it."""
        return (self._button("Param Lock", param, x, y, w, h, self._art("mpe_lock", True, w, h),
                             self._art("mpe_lock", False, w, h)) +
                self.text("Param Lock", x + 24, y, w - 80, h, self.TEXT, self.text_colour, "SemiBold") +
                self._hit("Param Lock", param, x, y, w, h))

    # ---- output --------------------------------------------------------------------------
    def save(self, path, title, children, width, height, scale=0.5, root_name=None, background_image=None):
        """Write the layout: one tab (no pages on the desktop: navigate with tabs() and groups instead).
        background_image: a picture behind everything, drawn at width x height design pixels (make it that size:
        it is not scaled), e.g. a panel with the plugin's artwork; the background colour shows where it is
        transparent."""
        root = root_name or title
        if background_image:
            children = self.image(background_image, 0, 0, width, height) + list(children)
        self.defs[root] = self._definition(list(children), self.background)
        reps = []
        for idx in sorted(self.used):
            ch = self.params[idx].get("choices") or getattr(self, "stepped", {}).get(idx) or []   # layouts made before "stepped" existed
            if ch:
                reps.append({"key": "Parameter %d" % idx, "value": ch})
        page = {"pageData": {
            "version": 1,
            "componentDefinitions": {"version": 2, "importFiles": [],
                                     "localComponentDefinitions": [{"key": k, "value": v} for k, v in self.defs.items()]},
            "replacementStrings": reps,
            "info": {"version": 1, "type": "CompleteDescription"},
            "tabs": [{"version": 3, "tabName": title, "fnKeyIndex": 0, "fnKeySubIndex": 0, "qlinkBoundsData": [],
                      "componentName": root, "initialSize": "0 0 %d %d" % (width, height), "scale": scale}]}}
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            json.dump(page, f, indent=1)
            f.write("\n")
        with open(path, encoding="utf-8") as f:
            text = f.read()
        self._render_sized(os.path.dirname(os.path.abspath(path)),
                           {n for n in getattr(self, "sized", {}) if '"%s"' % n in text})
        shown = len(self.used)
        print("wrote %s: %d x %d design px (%d x %d on screen), %d parameters, %d selector%s, needs images: %s"
              % (path, width, height, width * scale, height * scale, shown, len(self.locals),
                 "" if len(self.locals) == 1 else "s", ", ".join(sorted(self.images))))
        return path
