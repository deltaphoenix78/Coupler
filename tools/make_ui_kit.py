#!/usr/bin/env python3
"""make_ui_kit.py - render the SDK's film-strip UI kit (knobs, faders, switches) as PNGs.

The kit is a themed set of control graphics in the exact pixel sizes the generated skins use.
The MPC draws film-strip frames and button images at their native size (nothing is scaled),
so every asset here is rendered at the size it is shown.

Usage:
    make_ui_kit.py --out <dir> [--theme mpc-red|amber|cyan|lime|violet|mono] [--accent AARRGGBB]
                   [--only knob_uni,fader_h_bi,...] [--preview preview.png] [--quiet]
    make_ui_kit.py --list

Assets written to <dir> (see ui-kit/README.md for pictures and how to use each one):

    knob_uni.png / knob_bi.png              90 x 90, 127 frames   rotary knob, arc from min / from centre
    knob_small_uni.png / knob_small_bi.png  56 x 56, 127 frames   the same, for dense hand-written layouts
    knob_large_uni.png / knob_large_bi.png  140 x 140, 127 frames the same, for a desktop front panel; only
                                                                  rendered when named in --only
    fader_h_uni.png / fader_h_bi.png        248 x 48, 127 frames  horizontal fader with cap, fill from left / centre
    fader_v_uni.png / fader_v_bi.png        48 x 160, 127 frames  vertical fader (hand-written skins)
    toggle_on.png / toggle_off.png          64 x 32               pill switch for bool parameters (Button widget)
    button_on.png / button_off.png          120 x 44              push button with LED (Button widget + Label)
    seg2_on/off, seg3_on/off, seg4_on/off   120/77/56 x 56        radio segments for 2-, 3- and 4-way choices
    tab_on.png / tab_off.png                160 x 56              desktop tab / page button: put a Text Label under it;
                                                                  on = accent tint + underline, off = transparent
    more_on.png / more_off.png              48 x 32               "..." button that opens a section's detail panel
    hit_area.png                            8 x 8                 fully transparent: the images of an invisible button
                                                                  laid over a button and its caption
    kit.json                                manifest: sizes, frame counts, theme colours

  The MPE settings page (tools/gen_ui.py draws it for MPE plugins; gui_builder.mpe_popup() for the desktop).
  Rendered only when asked for: --only mpe renders them all (gen_ui does this by itself):
    mpe_open_on/off 120 x 32 (the "MPE" button on a page), mpe_led 16 x 16 x 2 frames (MPE on/off lamp),
    mpe_back 76 x 76, mpe_panel 1260 x 538, mpe_rule 1200 x 2, mpe_switch_on/off 88 x 44,
    mpe_lock_on/off 205 x 54 (Param Lock, padlock), mpe_zone_on/off 356 x 54 (desktop), mpe_zonev_on/off 464 x 54,
    mpe_oct_on/off 264 x 54, mpe_octd_on/off 168 x 52 (desktop) (segments), mpe_zonebox 480 x 124,
    mpe_menubox 696 x 58, mpe_field 588 x 58, mpe_field_row 462 x 48 (field boxes), mpe_chevron 24 x 14,
    mpe_close 48 x 48, mpe_depth_uni/bi 180 x 48 x 127 frames, mpe_dim_settings 1258 x 474, mpe_dim_block 588 x 122,
    mpe_dim_rowfields 940 x 48 (translucent covers for switched-off sections); mpe_dim_perf 1258 x 536 and
    mpe_dim_row 806 x 74 are kept for older layouts.
  Every image is made at the exact size it is drawn at: the desktop draws button images and pictures at their own
  size, not scaled to their bounds.

Film strips are vertical: frame 0 (minimum) at the top. 127 frames gives bipolar strips an
exact centre frame (63). Standard library only; Python 3.9+. Rendering a whole kit takes a
few seconds; tools/gen_ui.py caches the result per theme under build/.
"""

import argparse
import json
import math
import os
import struct
import sys
import zlib

KIT_VERSION = 8

# --------------------------------------------------------------------------------------------
# Colours
# --------------------------------------------------------------------------------------------
GREYS = {
    "bg": "ff1e1d1e",          # page background (reference only; the kit draws no backgrounds)
    "body": "ff2a2a2d",        # knob / button body
    "bodyLight": "ff3c3c40",   # lit edge of bodies
    "bodyDark": "ff171718",    # shaded edge of bodies, grooves
    "track": "ff434347",       # unfilled arc / track
    "outline": "ff0e0e0f",     # 1 px outlines
    "pointer": "fff2f2f2",     # knob pointer, thumb grip line
    "thumb": "ffb9b9bd",       # fader cap
    "thumbLight": "ffe6e6e8",
    "thumbDark": "ff8a8a8e",
    "ledOff": "ff3a2b2e",
    "textOn": "ffffffff",
}

THEMES = {
    "mpc-red": "ffd31145",
    "amber": "ffffa21a",
    "cyan": "ff19c6e0",
    "lime": "ff8fd21f",
    "violet": "ff9b63ff",
    "mono": "ffe4e4e6",
}


def parse_argb(text):
    t = str(text).strip().lstrip("#")
    if len(t) == 6:
        t = "ff" + t
    if len(t) != 8 or any(c not in "0123456789abcdefABCDEF" for c in t):
        raise ValueError('colour must be 8-digit ARGB hex like "ffd31145", got %r' % text)
    v = int(t, 16)
    return ((v >> 16) & 255, (v >> 8) & 255, v & 255, (v >> 24) & 255)


def argb_text(c):
    return "%02x%02x%02x%02x" % (c[3], c[0], c[1], c[2])


def mix(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(4))


def with_alpha(c, alpha):
    return (c[0], c[1], c[2], int(round(alpha)))


def make_theme(name, accent=None):
    if name not in THEMES:
        raise ValueError("unknown theme %r (choose from %s)" % (name, ", ".join(sorted(THEMES))))
    acc = parse_argb(accent) if accent else parse_argb(THEMES[name])
    th = {k: parse_argb(v) for k, v in GREYS.items()}
    th["accent"] = acc
    th["accentDark"] = mix(acc, th["outline"], 0.35)
    th["accentGlow"] = with_alpha(acc, 70)
    th["ledOff"] = mix(acc, th["body"], 0.78)
    return th


# --------------------------------------------------------------------------------------------
# Tiny raster library (float RGBA, source-over, analytic anti-aliasing)
# --------------------------------------------------------------------------------------------
class Canvas:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.px = [(0.0, 0.0, 0.0, 0.0)] * (w * h)

    def copy(self):
        c = Canvas.__new__(Canvas)
        c.w, c.h, c.px = self.w, self.h, list(self.px)
        return c

    def blend(self, i, colour, cov):
        if cov <= 0.0:
            return
        sa = colour[3] / 255.0 * (1.0 if cov >= 1.0 else cov)
        if sa <= 0.0:
            return
        dr, dg, db, da = self.px[i]
        oa = sa + da * (1.0 - sa)
        k = da * (1.0 - sa)
        self.px[i] = ((colour[0] * sa + dr * k) / oa, (colour[1] * sa + dg * k) / oa,
                      (colour[2] * sa + db * k) / oa, oa)

    def blit(self, other, ox, oy):
        for y in range(other.h):
            ty = y + oy
            if ty < 0 or ty >= self.h:
                continue
            for x in range(other.w):
                tx = x + ox
                if tx < 0 or tx >= self.w:
                    continue
                r, g, b, a = other.px[y * other.w + x]
                if a > 0.0:
                    self.blend(ty * self.w + tx, (r, g, b, 255), a)

    def rows(self):
        out = []
        for y in range(self.h):
            row = bytearray()
            for x in range(self.w):
                r, g, b, a = self.px[y * self.w + x]
                row += bytes((int(r + 0.5), int(g + 0.5), int(b + 0.5), int(a * 255.0 + 0.5)))
            out.append(bytes(row))
        return out


def cov(sdf):
    """Coverage from a signed distance (negative inside); 1 px anti-aliasing band."""
    return 0.0 if sdf >= 0.5 else (1.0 if sdf <= -0.5 else 0.5 - sdf)


def sd_rrect(px, py, x, y, w, h, r):
    cx, cy = x + w / 2.0, y + h / 2.0
    qx, qy = abs(px - cx) - (w / 2.0 - r), abs(py - cy) - (h / 2.0 - r)
    ox, oy = max(qx, 0.0), max(qy, 0.0)
    return math.hypot(ox, oy) + min(max(qx, qy), 0.0) - r


def sd_circle(px, py, cx, cy, r):
    return math.hypot(px - cx, py - cy) - r


def fill(canvas, bbox, sdf, colour):
    """colour: RGBA tuple or callable(px, py) -> RGBA. bbox: (x0, y0, x1, y1) exclusive."""
    x0, y0, x1, y1 = (max(0, int(math.floor(bbox[0]))), max(0, int(math.floor(bbox[1]))),
                      min(canvas.w, int(math.ceil(bbox[2])) + 1), min(canvas.h, int(math.ceil(bbox[3])) + 1))
    call = callable(colour)
    for y in range(y0, y1):
        py = y + 0.5
        base = y * canvas.w
        for x in range(x0, x1):
            px = x + 0.5
            c = cov(sdf(px, py))
            if c > 0.0:
                canvas.blend(base + x, colour(px, py) if call else colour, c)


def rrect(canvas, x, y, w, h, r, colour):
    fill(canvas, (x - 1, y - 1, x + w + 1, y + h + 1), lambda px, py: sd_rrect(px, py, x, y, w, h, r), colour)


def rrect_outline(canvas, x, y, w, h, r, thickness, colour):
    fill(canvas, (x - 1, y - 1, x + w + 1, y + h + 1),
         lambda px, py: abs(sd_rrect(px, py, x, y, w, h, r) + thickness / 2.0) - thickness / 2.0, colour)


def circle(canvas, cx, cy, r, colour):
    fill(canvas, (cx - r - 1, cy - r - 1, cx + r + 1, cy + r + 1), lambda px, py: sd_circle(px, py, cx, cy, r), colour)


def ring(canvas, cx, cy, r_in, r_out, colour):
    fill(canvas, (cx - r_out - 1, cy - r_out - 1, cx + r_out + 1, cy + r_out + 1),
         lambda px, py: max(sd_circle(px, py, cx, cy, r_out), -sd_circle(px, py, cx, cy, r_in)), colour)


def vgrad(y0, y1, c0, c1):
    """Vertical gradient colour function from y0 (c0) to y1 (c1)."""
    span = float(y1 - y0) or 1.0
    return lambda px, py: mix(c0, c1, max(0.0, min(1.0, (py - y0) / span)))


def light_rim(cx, cy, c_light, c_dark, light_angle=-0.75 * math.pi):
    """Colour function: lit towards light_angle (default top-left), shaded opposite."""
    def f(px, py):
        a = math.atan2(py - cy, px - cx)
        t = 0.5 - 0.5 * math.cos(a - light_angle)
        return mix(c_light, c_dark, t)
    return f


def ang_diff(a, b):
    return (a - b + math.pi) % (2.0 * math.pi) - math.pi


def arc(canvas, cx, cy, r_in, r_out, a_from, a_to, colour, cap=True):
    """Annular arc; angles in radians, 0 at 12 o'clock, clockwise positive. Rounded caps."""
    if a_to < a_from:
        a_from, a_to = a_to, a_from
    if a_to - a_from < 1e-4:
        return
    r_mid = (r_in + r_out) / 2.0
    cap_r = (r_out - r_in) / 2.0

    def sdf(px, py):
        dx, dy = px - cx, py - cy
        d = math.hypot(dx, dy)
        ang = math.atan2(dx, -dy)
        s_ring = max(d - r_out, r_in - d)
        if a_from <= ang <= a_to or (a_to > math.pi and ang < a_to - 2.0 * math.pi) or (a_from < -math.pi and ang > a_from + 2.0 * math.pi):
            return s_ring
        if not cap:
            return 1.0
        best = 1e9
        for a in (a_from, a_to):
            ex, ey = cx + r_mid * math.sin(a), cy - r_mid * math.cos(a)
            best = min(best, math.hypot(px - ex, py - ey) - cap_r)
        return best

    fill(canvas, (cx - r_out - 1, cy - r_out - 1, cx + r_out + 1, cy + r_out + 1), sdf, colour)


def capsule(canvas, x0, y0, x1, y1, width, colour):
    """A line segment with round ends."""
    def sdf(px, py):
        vx, vy = x1 - x0, y1 - y0
        ll = vx * vx + vy * vy or 1.0
        t = max(0.0, min(1.0, ((px - x0) * vx + (py - y0) * vy) / ll))
        return math.hypot(px - (x0 + vx * t), py - (y0 + vy * t)) - width / 2.0
    pad = width + 1
    fill(canvas, (min(x0, x1) - pad, min(y0, y1) - pad, max(x0, x1) + pad, max(y0, y1) + pad), sdf, colour)


# --------------------------------------------------------------------------------------------
# PNG output
# --------------------------------------------------------------------------------------------
def write_png(path, width, rows):
    def chunk(tag, data):
        body = tag + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)
    raw = b"".join(b"\0" + r for r in rows)
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, len(rows), 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 9))
    png += chunk(b"IEND", b"")
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "wb") as f:
        f.write(png)


# --------------------------------------------------------------------------------------------
# Knob
# --------------------------------------------------------------------------------------------
SWEEP = math.radians(270.0)


def knob_static(size, th):
    c = Canvas(size, size)
    cx = cy = size / 2.0
    r = size / 2.0
    ring_out, ring_in = r - 1.0, r - max(4.0, size * 0.1)
    body_r = ring_in - max(3.0, size * 0.07)
    # unfilled track over the sweep
    arc(c, cx, cy, ring_in, ring_out, -SWEEP / 2.0, SWEEP / 2.0, th["track"])
    # body: shadow, rim lit from top-left, face with a soft vertical gradient
    circle(c, cx, cy + 1.5, body_r + 1.0, with_alpha(th["outline"], 150))
    circle(c, cx, cy, body_r, light_rim(cx, cy, th["bodyLight"], th["bodyDark"]))
    face_r = body_r - max(1.5, size * 0.035)
    circle(c, cx, cy, face_r, vgrad(cy - face_r, cy + face_r, mix(th["body"], th["bodyLight"], 0.35), th["body"]))
    return c, (cx, cy, ring_in, ring_out, body_r, face_r)


def knob_frame(static, geo, t, th, bipolar):
    c = static.copy()
    cx, cy, ring_in, ring_out, body_r, face_r = geo
    a = -SWEEP / 2.0 + SWEEP * t
    if bipolar:
        # centre notch on the track, arc from 12 o'clock to the value
        capsule(c, cx, cy - ring_out - 0.5, cx, cy - ring_in + 0.5, 2.0, th["thumbDark"])
        if abs(t - 0.5) > 0.002:
            arc(c, cx, cy, ring_in, ring_out, min(0.0, a), max(0.0, a), th["accent"])
    else:
        if t > 0.002:
            arc(c, cx, cy, ring_in, ring_out, -SWEEP / 2.0, a, th["accent"])
    # pointer
    px0 = cx + math.sin(a) * face_r * 0.38
    py0 = cy - math.cos(a) * face_r * 0.38
    px1 = cx + math.sin(a) * (face_r - 2.0)
    py1 = cy - math.cos(a) * (face_r - 2.0)
    w = max(2.5, face_r * 0.11)
    capsule(c, px0, py0, px1, py1, w + 1.5, with_alpha(th["outline"], 120))
    capsule(c, px0, py0, px1, py1, w, th["pointer"])
    return c


def render_knob(size, frames, th, bipolar):
    static, geo = knob_static(size, th)
    rows = []
    for i in range(frames):
        rows.extend(knob_frame(static, geo, i / (frames - 1.0), th, bipolar).rows())
    return rows


# --------------------------------------------------------------------------------------------
# Fader (horizontal; the vertical one is the same geometry transposed)
# --------------------------------------------------------------------------------------------
def fader_geometry(length, thickness):
    # The cap is at most 30 px across the track: a thicker frame (48 px, the smallest comfortable touch target) only
    # adds transparent room round the same cap, so the fader is easier to grab without looking heavier.
    cap_len, cap_th = 22, min(thickness - 6, 30)
    travel_from = cap_len / 2.0
    travel_to = length - cap_len / 2.0
    return {"len": length, "th": thickness, "cap_len": cap_len, "cap_th": cap_th,
            "from": travel_from, "to": travel_to, "track_h": 8, "mid": thickness / 2.0}


def fader_static(g, th):
    c = Canvas(g["len"], g["th"])
    x0, x1 = g["from"], g["to"]
    y = g["mid"] - g["track_h"] / 2.0
    # track in the same grey as the knob ring, with a dark inner shadow along the top
    rrect(c, x0 - 4, y + 1, x1 - x0 + 8, g["track_h"], 4.0, with_alpha(th["outline"], 160))
    rrect(c, x0 - 4, y, x1 - x0 + 8, g["track_h"], 4.0, vgrad(y, y + g["track_h"], th["bodyDark"], th["track"]))
    return c


def fader_cap(g, th):
    w, h = g["cap_len"], g["cap_th"]
    c = Canvas(w + 2, h + 4)  # room for the drop shadow
    rrect(c, 1, 3, w, h, 5.0, with_alpha(th["outline"], 170))
    rrect(c, 1, 1, w, h, 5.0, vgrad(1, 1 + h, th["thumbLight"], th["thumbDark"]))
    rrect_outline(c, 1, 1, w, h, 5.0, 1.0, with_alpha(th["outline"], 180))
    cx = 1 + w / 2.0
    capsule(c, cx, 1 + h * 0.28, cx, 1 + h * 0.72, 2.0, th["accentDark"])
    capsule(c, cx, 1 + h * 0.28, cx, 1 + h * 0.72, 1.4, th["accent"])
    return c


def fader_frame(static, cap, g, t, th, bipolar):
    c = static.copy()
    x = g["from"] + (g["to"] - g["from"]) * t
    y = g["mid"] - g["track_h"] / 2.0 + 2
    fh = g["track_h"] - 4
    if bipolar:
        mid = (g["from"] + g["to"]) / 2.0
        capsule(c, mid, y - 4, mid, y + fh + 4, 2.0, th["thumbDark"])
        lo, hi = min(mid, x), max(mid, x)
        if hi - lo > 0.5:
            rrect(c, lo, y, hi - lo, fh, 2.0, th["accent"])
    else:
        if x - g["from"] > 0.5:
            rrect(c, g["from"] - 2, y, x - g["from"] + 2, fh, 2.0, th["accent"])
    c.blit(cap, int(round(x - cap.w / 2.0)), int(round(g["mid"] - cap.h / 2.0)))
    return c


def transpose(canvas):
    """Rotate 90 degrees counter-clockwise so a horizontal fader becomes vertical (max at the top)."""
    out = Canvas(canvas.h, canvas.w)
    for y in range(canvas.h):
        for x in range(canvas.w):
            out.px[(canvas.w - 1 - x) * out.w + y] = canvas.px[y * canvas.w + x]
    return out


def render_fader(length, thickness, frames, th, bipolar, vertical):
    g = fader_geometry(length, thickness)
    static, cap = fader_static(g, th), fader_cap(g, th)
    rows = []
    for i in range(frames):
        frame = fader_frame(static, cap, g, i / (frames - 1.0), th, bipolar)
        rows.extend((transpose(frame) if vertical else frame).rows())
    return rows


# --------------------------------------------------------------------------------------------
# Switches and buttons (two-state PNGs for the Button widget)
# --------------------------------------------------------------------------------------------
def render_toggle(th, on, w=64, h=32):
    c = Canvas(w, h)
    rrect(c, 1, 2, w - 2, h - 3, (h - 3) / 2.0, with_alpha(th["outline"], 150))
    track = th["accent"] if on else th["track"]
    rrect(c, 1, 1, w - 2, h - 3, (h - 3) / 2.0, vgrad(1, h - 2, mix(track, th["outline"], 0.25), track))
    rrect_outline(c, 1, 1, w - 2, h - 3, (h - 3) / 2.0, 1.0, with_alpha(th["outline"], 200))
    r = (h - 3) / 2.0 - 3.0 * h / 32.0
    cx = (w - 1 - r - h / 8.0) if on else (1 + r + h / 8.0)
    cy = 1 + (h - 3) / 2.0
    circle(c, cx, cy + 1.0, r, with_alpha(th["outline"], 150))
    circle(c, cx, cy, r, vgrad(cy - r, cy + r, th["thumbLight"], th["thumb"] if on else th["thumbDark"]))
    return c.rows(), w


def render_button(th, on, w=120, h=44, led=True):
    c = Canvas(w, h)
    rad = 8.0
    rrect(c, 1, 3, w - 2, h - 4, rad, with_alpha(th["outline"], 150))
    if on and not led:
        rrect(c, 1, 1, w - 2, h - 4, rad, vgrad(1, h - 3, th["accent"], th["accentDark"]))
    else:
        rrect(c, 1, 1, w - 2, h - 4, rad, vgrad(1, h - 3, th["bodyLight"], th["body"]))
    rrect_outline(c, 1, 1, w - 2, h - 4, rad, 1.0, th["accent"] if on else with_alpha(th["outline"], 220))
    if led:
        lx, ly, lw, lh = 11, (h - 4) / 2.0 + 1 - 9, 6, 18
        if on:
            rrect(c, lx - 3, ly - 3, lw + 6, lh + 6, 6.0, th["accentGlow"])
        rrect(c, lx, ly, lw, lh, 3.0, th["accent"] if on else th["ledOff"])
    return c.rows(), w


def render_tab(th, on, w=160, h=56):
    """A tab or page button for desktop layouts. Transparent when off, so the caption Label drawn under it
    shows; when on, a faint accent tint and an accent underline."""
    c = Canvas(w, h)
    if on:
        rrect(c, 0, 0, w, h - 1, 6.0, with_alpha(th["accent"], 34))
        rrect(c, 10, h - 6, w - 20, 4, 2.0, th["accent"])
    return c.rows(), w


def render_more(th, on, w=48, h=32):
    """A '...' button: three dots, accent when the detail panel is open."""
    c = Canvas(w, h)
    rrect(c, 0, 0, w, h, 6.0, with_alpha(th["accent"], 40) if on else with_alpha(th["bodyLight"], 120))
    dot = th["accent"] if on else th["pointer"]
    for i in (-1, 0, 1):
        circle(c, w / 2.0 + i * 9.0, h / 2.0, 2.6, dot)
    return c.rows(), w


# --------------------------------------------------------------------------------------------
# MPE settings page and pop-up: panels, fields, switches and buttons (tools/gen_ui.py, gui_builder.mpe_popup())
# --------------------------------------------------------------------------------------------
def flat_rrect_rows(w, h, r, fill_c, border_c=None, bw=1.5, corners=(True, True, True, True)):
    """A flat rounded rectangle (fill, optional border) as PNG rows, fast at any size: away from the corners every
    pixel of a row is the same, so only the corner columns are computed. corners: top-left, top-right,
    bottom-right, bottom-left (False = square)."""
    def pixel(sdf):
        out = [0.0, 0.0, 0.0, 0.0]

        def over(col, cv):
            if cv <= 0.0:
                return
            sa = col[3] / 255.0 * min(1.0, cv)
            oa = sa + out[3] * (1.0 - sa)
            if oa <= 0.0:
                return
            k = out[3] * (1.0 - sa)
            for i in range(3):
                out[i] = (col[i] * sa + out[i] * k) / oa
            out[3] = oa
        over(fill_c, cov(sdf))
        if border_c is not None:
            over(border_c, cov(abs(sdf + bw / 2.0) - bw / 2.0))
        return bytes((int(out[0] + 0.5), int(out[1] + 0.5), int(out[2] + 0.5), int(out[3] * 255.0 + 0.5)))

    def sdf(px, py):
        left, top = px < w / 2.0, py < h / 2.0
        k = (0 if left else 1) if top else (3 if left else 2)
        rc = r if corners[k] else 0.0
        qx, qy = abs(px - w / 2.0) - (w / 2.0 - rc), abs(py - h / 2.0) - (h / 2.0 - rc)
        return math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) - rc

    edge = int(math.ceil(max(r, bw))) + 2
    rows = []
    for y in range(h):
        py = y + 0.5
        mid = pixel(sdf(w / 2.0, py))
        left = b"".join(pixel(sdf(x + 0.5, py)) for x in range(min(edge, w)))
        right = b"".join(pixel(sdf(x + 0.5, py)) for x in range(max(edge, w - edge), w))
        rows.append(left + mid * max(0, w - 2 * edge) + right)
    return rows


def mpe_colours(th):
    """Panel, field and rule colours for the MPE pages, from the kit's greys."""
    return {"panel": mix(th["bg"], th["body"], 0.45), "panelEdge": th["bodyLight"], "box": mix(th["body"], th["bodyLight"], 0.55),
            "rule": th["bodyLight"], "dim": with_alpha(mix(th["bg"], th["outline"], 0.5), 178), "muted": parse_argb("ffa8a8ac")}


def render_mpe_back(th, w=76, h=76):
    """The navigation bar's Back button: a left chevron in a round button."""
    c = Canvas(w, h)
    circle(c, w / 2.0, h / 2.0 + 1.5, 30.0, with_alpha(th["outline"], 150))
    circle(c, w / 2.0, h / 2.0, 30.0, vgrad(8, 68, th["bodyLight"], th["body"]))
    ring(c, w / 2.0, h / 2.0, 29.0, 30.0, with_alpha(th["outline"], 220))
    cx, cy = w / 2.0 - 3.0, h / 2.0
    capsule(c, cx + 7, cy - 12, cx - 6, cy, 4.5, th["pointer"])
    capsule(c, cx - 6, cy, cx + 7, cy + 12, 4.5, th["pointer"])
    return c.rows(), w


def render_mpe_lock(th, on, w=205, h=54):
    """The "Param Lock" button (caption added by a Label): a padlock at the right, closed and accent when on."""
    rows, _ = render_button(th, on, w, h, led=False)
    c = Canvas(w, h)
    for y in range(h):
        for x in range(w):
            r, g, b, a = rows[y][x * 4:x * 4 + 4]
            c.px[y * w + x] = (float(r), float(g), float(b), a / 255.0)
    col = th["textOn"] if on else th["pointer"]
    bx, by = w - 42.0, h / 2.0 - 5.0               # body top-left (22 in the 54 px button)
    rrect(c, bx, by, 20, 16, 3.0, col)
    circle(c, bx + 10, by + 7, 2.2, th["accentDark"] if on else th["body"])
    capsule(c, bx + 10, by + 8, bx + 10, by + 11, 2.2, th["accentDark"] if on else th["body"])
    lift = 0.0 if on else 5.0
    arc(c, bx + 10, by - 1 - lift, 4.6, 7.4, -math.pi / 2.0, math.pi / 2.0, col, cap=False)
    # Closed: both legs reach the body. Open: the shackle is lifted and its left leg hangs free.
    capsule(c, bx + 3.0, by - 1 - lift, bx + 3.0, (by + 1) if on else (by - 3), 2.8, col)
    capsule(c, bx + 17.0, by - 1 - lift, bx + 17.0, by + 1, 2.8, col)
    return c.rows(), w


def render_mpe_chevron(th, w=24, h=14, colour=None):
    c = Canvas(w, h)
    col = colour or mpe_colours(th)["muted"]
    capsule(c, 3, 3, w / 2.0, h - 4, 3.0, col)
    capsule(c, w / 2.0, h - 4, w - 3, 3, 3.0, col)
    return c.rows(), w


def render_mpe_close(th, w=48, h=48):
    """A close button (desktop MPE pop-up): an X in a round button."""
    c = Canvas(w, h)
    circle(c, w / 2.0, h / 2.0, w / 2.0 - 2, vgrad(2, h - 2, th["bodyLight"], th["body"]))
    ring(c, w / 2.0, h / 2.0, w / 2.0 - 3, w / 2.0 - 2, with_alpha(th["outline"], 220))
    d = w * 0.17
    capsule(c, w / 2.0 - d, h / 2.0 - d, w / 2.0 + d, h / 2.0 + d, 3.5, th["pointer"])
    capsule(c, w / 2.0 - d, h / 2.0 + d, w / 2.0 + d, h / 2.0 - d, 3.5, th["pointer"])
    return c.rows(), w


def render_mpe_led(th, size=16):
    """Two frames: off (dark) and on (accent with a glow); an Image film strip bound to "MPE On"."""
    rows = []
    for on in (False, True):
        c = Canvas(size, size)
        if on:
            circle(c, size / 2.0, size / 2.0, size / 2.0 - 0.5, th["accentGlow"])
        circle(c, size / 2.0, size / 2.0, size / 2.0 - 3.5, th["accent"] if on else th["ledOff"])
        rows.extend(c.rows())
    return rows


def render_solid(w, h, colour):
    px = bytes((colour[0], colour[1], colour[2], colour[3]))
    return [px * w for _ in range(h)]


def mpe_assets():
    """name -> (renderer, size, frames) for the MPE settings page and pop-up."""
    t = {}
    mc = mpe_colours
    t["mpe_open_on"] = (lambda th: render_button(th, True, 120, 32, led=False)[0], (120, 32), 1)
    t["mpe_open_off"] = (lambda th: render_button(th, False, 120, 32, led=False)[0], (120, 32), 1)
    t["mpe_led"] = (lambda th: render_mpe_led(th), (16, 16), 2)
    t["mpe_back"] = (lambda th: render_mpe_back(th)[0], (76, 76), 1)
    t["mpe_panel"] = (lambda th: flat_rrect_rows(1260, 538, 14.0, mc(th)["panel"], mc(th)["panelEdge"], 1.5), (1260, 538), 1)
    t["mpe_rule"] = (lambda th: render_solid(1200, 2, mc(th)["rule"]), (1200, 2), 1)   # pictures are not stretched
    t["mpe_switch_on"] = (lambda th: render_toggle(th, True, 88, 44)[0], (88, 44), 1)
    t["mpe_switch_off"] = (lambda th: render_toggle(th, False, 88, 44)[0], (88, 44), 1)
    t["mpe_lock_on"] = (lambda th: render_mpe_lock(th, True)[0], (205, 54), 1)
    t["mpe_lock_off"] = (lambda th: render_mpe_lock(th, False)[0], (205, 54), 1)
    # Buttons are drawn at their own size on the desktop (not scaled to their bounds), so every one is made at exactly
    # the size it is used at: zonev / oct on the touch page, zone / octd in the desktop pop-up.
    for name, (w, h) in (("zone", (356, 54)), ("zonev", (464, 54)), ("oct", (264, 54)), ("octd", (168, 52))):
        t["mpe_%s_on" % name] = (lambda th, w=w, h=h: render_button(th, True, w, h, led=False)[0], (w, h), 1)
        t["mpe_%s_off" % name] = (lambda th, w=w, h=h: render_button(th, False, w, h, led=False)[0], (w, h), 1)
    # Field boxes and covers at the exact sizes the touch MPE page draws them (gen_ui.MPE_LAYOUT), so corners stay round.
    for name, (w, h) in (("zonebox", (480, 124)), ("menubox", (696, 58)), ("field", (588, 58)), ("field_row", (462, 48))):
        t["mpe_%s" % name] = (lambda th, w=w, h=h: flat_rrect_rows(w, h, 12.0, mc(th)["box"]), (w, h), 1)
    t["mpe_chevron"] = (lambda th: render_mpe_chevron(th)[0], (24, 14), 1)
    t["mpe_close"] = (lambda th: render_mpe_close(th)[0], (48, 48), 1)
    t["mpe_depth_uni"] = (lambda th: render_fader(180, 48, FRAMES, th, False, False), (180, 48), FRAMES)
    t["mpe_depth_bi"] = (lambda th: render_fader(180, 48, FRAMES, th, True, False), (180, 48), FRAMES)
    # The touch page's cover under the MIDI Settings heading row (MPE On and its Param Lock stay uncovered).
    t["mpe_dim_settings"] = (lambda th: flat_rrect_rows(1258, 474, 13.0, mc(th)["dim"], corners=(False, False, True, True)),
                             (1258, 474), 1)
    # mpe_dim_perf and mpe_dim_row: no longer used by the SDK (desktop covers are now plain colour rectangles, which
    # scale); kept so layouts made before still find them.
    t["mpe_dim_perf"] = (lambda th: flat_rrect_rows(1258, 536, 13.0, mc(th)["dim"]), (1258, 536), 1)
    t["mpe_dim_row"] = (lambda th: flat_rrect_rows(806, 74, 12.0, mc(th)["dim"]), (806, 74), 1)
    for name, (w, h) in (("dim_block", (588, 122)), ("dim_rowfields", (940, 48))):
        t["mpe_%s" % name] = (lambda th, w=w, h=h: flat_rrect_rows(w, h, 12.0, mc(th)["dim"]), (w, h), 1)
    return t


# --------------------------------------------------------------------------------------------
# Kit assembly
# --------------------------------------------------------------------------------------------
FRAMES = 127
# Radio segments for 2-, 3- and 4-way choices: as wide as a slot allows with 8 px between them (gen_ui.SEGMENTS),
# 56 px tall, which is above the 48 px minimum touch target (docs/ui-design.md) and fits a 107 px slot under its name.
SEGMENT_WIDTHS = {2: 120, 3: 77, 4: 56}
SEGMENT_H = 56


def asset_table():
    """name -> (renderer, frame size, frames)"""
    t = {}
    t["knob_uni"] = (lambda th: render_knob(90, FRAMES, th, False), (90, 90), FRAMES)
    t["knob_bi"] = (lambda th: render_knob(90, FRAMES, th, True), (90, 90), FRAMES)
    t["knob_small_uni"] = (lambda th: render_knob(56, FRAMES, th, False), (56, 56), FRAMES)
    t["knob_small_bi"] = (lambda th: render_knob(56, FRAMES, th, True), (56, 56), FRAMES)
    t["knob_large_uni"] = (lambda th: render_knob(140, FRAMES, th, False), (140, 140), FRAMES)
    t["knob_large_bi"] = (lambda th: render_knob(140, FRAMES, th, True), (140, 140), FRAMES)
    t["fader_h_uni"] = (lambda th: render_fader(248, 48, FRAMES, th, False, False), (248, 48), FRAMES)
    t["fader_h_bi"] = (lambda th: render_fader(248, 48, FRAMES, th, True, False), (248, 48), FRAMES)
    t["fader_v_uni"] = (lambda th: render_fader(160, 48, FRAMES, th, False, True), (48, 160), FRAMES)
    t["fader_v_bi"] = (lambda th: render_fader(160, 48, FRAMES, th, True, True), (48, 160), FRAMES)
    t["toggle_on"] = (lambda th: render_toggle(th, True)[0], (64, 32), 1)
    t["toggle_off"] = (lambda th: render_toggle(th, False)[0], (64, 32), 1)
    t["button_on"] = (lambda th: render_button(th, True)[0], (120, 44), 1)
    t["button_off"] = (lambda th: render_button(th, False)[0], (120, 44), 1)
    for n, w in SEGMENT_WIDTHS.items():
        t["seg%d_on" % n] = (lambda th, w=w: render_button(th, True, w, SEGMENT_H, led=False)[0], (w, SEGMENT_H), 1)
        t["seg%d_off" % n] = (lambda th, w=w: render_button(th, False, w, SEGMENT_H, led=False)[0], (w, SEGMENT_H), 1)
    t["tab_on"] = (lambda th: render_tab(th, True)[0], (160, 56), 1)
    t["tab_off"] = (lambda th: render_tab(th, False)[0], (160, 56), 1)
    t["more_on"] = (lambda th: render_more(th, True)[0], (48, 32), 1)
    t["more_off"] = (lambda th: render_more(th, False)[0], (48, 32), 1)
    # A fully transparent picture for invisible buttons laid over a button and its caption. A touch Button with no
    # images is not invisible: it draws a default outlined box with its name in it.
    t["hit_area"] = (lambda th: [bytes(8 * 4) for _ in range(8)], (8, 8), 1)
    t.update(mpe_assets())
    return t


# Rendered only when asked for by name (--only): the large knobs are slow to draw and only desktop layouts use them;
# the MPE pieces only MPE plugins use ("mpe" in --only stands for all of them).
MPE_ASSETS = tuple(mpe_assets())
OPTIONAL = ("knob_large_uni", "knob_large_bi") + MPE_ASSETS


def expand_only(names):
    """--only names, with "mpe" standing for every MPE asset."""
    out = []
    for n in names:
        for m in (MPE_ASSETS if n == "mpe" else (n,)):
            if m not in out:
                out.append(m)
    return out


def manifest(theme_name, th, assets):
    return {
        "kitVersion": KIT_VERSION,
        "theme": theme_name,
        "colours": {k: argb_text(v) for k, v in th.items()},
        "assets": {name: {"file": name + ".png", "width": size[0], "height": size[1], "frames": frames}
                   for name, (_, size, frames) in assets.items()},
        "notes": "Film strips are vertical, frame 0 = minimum at the top. Draw each asset at its native size: the MPC does not scale film-strip frames or button images.",
    }


def render_kit(out_dir, theme_name="mpc-red", accent=None, only=None, quiet=False, keep_listed=False):
    """keep_listed: also list in kit.json the optional assets an earlier render in out_dir listed (when adding the
    MPE pieces to a kit already rendered there)."""
    th = make_theme(theme_name, accent)
    assets = asset_table()
    names = [n for n in assets if n not in OPTIONAL]
    listed = dict((n, assets[n]) for n in names)    # kit.json lists the standard kit and whatever was rendered
    if keep_listed:
        try:
            with open(os.path.join(out_dir, "kit.json"), "r", encoding="utf-8") as f:
                before = json.load(f).get("assets", {})
            listed.update((n, assets[n]) for n in before if n in assets and os.path.isfile(os.path.join(out_dir, n + ".png")))
        except (OSError, ValueError):
            pass
    if only:
        only = expand_only(only)
        bad = [n for n in only if n not in assets]
        if bad:
            raise ValueError("unknown asset(s): %s (choose from %s)" % (", ".join(bad), ", ".join(assets)))
        names = list(only)
        listed.update((n, assets[n]) for n in names)
    os.makedirs(out_dir, exist_ok=True)
    for name in names:
        render, size, frames = assets[name]
        rows = render(th)
        path = os.path.join(out_dir, name + ".png")
        write_png(path, size[0], rows)
        if not quiet:
            print("make_ui_kit: wrote %s (%dx%d%s)" % (path, size[0], size[1], ", %d frames" % frames if frames > 1 else ""))
    with open(os.path.join(out_dir, "kit.json"), "w", encoding="utf-8") as f:
        json.dump(manifest(theme_name, th, listed), f, indent=2)
        f.write("\n")
    return th


# --------------------------------------------------------------------------------------------
# Preview sheet: every asset at a few values, on the page background
# --------------------------------------------------------------------------------------------
def frame_canvas(rows, w, fh, index):
    c = Canvas(w, fh)
    for y in range(fh):
        row = rows[index * fh + y]
        for x in range(w):
            r, g, b, a = row[x * 4:x * 4 + 4]
            c.px[y * w + x] = (float(r), float(g), float(b), a / 255.0)
    return c


def render_preview(path, th, quiet=False):
    values = [0.0, 0.25, 0.5, 0.75, 1.0]
    sheet = Canvas(940, 600)
    sheet.px = [(float(th["bg"][0]), float(th["bg"][1]), float(th["bg"][2]), 1.0)] * (sheet.w * sheet.h)
    y = 20

    def strip_row(rows, w, fh, x0, y0, gap):
        n = len(rows) // fh
        for i, t in enumerate(values):
            sheet.blit(frame_canvas(rows, w, fh, int(round(t * (n - 1)))), x0 + i * (w + gap), y0)

    for name, bipolar in (("knob", False), ("knob", True)):
        strip_row(render_knob(90, 9, th, bipolar), 90, 90, 20, y, 30)
        strip_row(render_knob(56, 9, th, bipolar), 56, 56, 620, y + 17, 6)
        y += 110
    for bipolar in (False, True):
        rows = render_fader(248, 36, 9, th, bipolar, False)
        for i, t in enumerate(values[::2]):
            sheet.blit(frame_canvas(rows, 248, 36, int(round(t * 8))), 20 + i * 268, y)
        y += 50
    vy = y
    for i, bipolar in enumerate((False, True)):
        rows = render_fader(160, 36, 9, th, bipolar, True)
        for j, t in enumerate(values[::2]):
            sheet.blit(frame_canvas(rows, 36, 160, int(round(t * 8))), 20 + i * 180 + j * 50, vy)
    x = 420
    for on in (False, True):
        r, w = render_toggle(th, on)
        sheet.blit(frame_canvas(r, w, 32, 0), x, vy)
        x += w + 16
    x = 420
    for on in (False, True):
        r, w = render_button(th, on)
        sheet.blit(frame_canvas(r, w, 44, 0), x, vy + 50)
        x += w + 16
    yy = vy + 112
    for n, w in ((2, 122), (3, 80), (4, 58)):
        x = 420
        for i in range(n):
            r, _ = render_button(th, i == 1, w, 40, led=False)
            sheet.blit(frame_canvas(r, w, 40, 0), x, yy)
            x += w + 4
        yy += 48
    write_png(path, sheet.w, sheet.rows())
    if not quiet:
        print("make_ui_kit: wrote preview %s" % path)


def main(argv=None):
    ap = argparse.ArgumentParser(description="Render the SDK film-strip UI kit (knobs, faders, switches) as PNGs.",
                                 formatter_class=argparse.ArgumentDefaultsHelpFormatter)
    ap.add_argument("--out", help="output directory (e.g. plugins/<Name>/skins or ui-kit/mpc-red)")
    ap.add_argument("--theme", default="mpc-red", choices=sorted(THEMES), help="accent colour preset")
    ap.add_argument("--accent", help="override the accent colour (ARGB hex, e.g. ff19c6e0)")
    ap.add_argument("--only", help="comma-separated asset names to render; \"mpe\" stands for every mpe_* asset "
                                   "(default: all but the large knobs and the MPE pieces)")
    ap.add_argument("--preview", help="also write a preview sheet PNG to this path")
    ap.add_argument("--list", action="store_true", help="list the assets and exit")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args(argv)
    if args.list:
        for name, (_, size, frames) in asset_table().items():
            print("%-16s %4d x %-4d %s%s" % (name, size[0], size[1], "%d frames" % frames if frames > 1 else "1 image",
                                           "  (only with --only)" if name in OPTIONAL else ""))
        return 0
    if not args.out and not args.preview:
        ap.error("--out and/or --preview is required")
    try:
        th = make_theme(args.theme, args.accent)
        if args.out:
            th = render_kit(args.out, args.theme, args.accent, args.only.split(",") if args.only else None, args.quiet)
        if args.preview:
            render_preview(args.preview, th, args.quiet)
    except ValueError as e:
        print("make_ui_kit: ERROR: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
