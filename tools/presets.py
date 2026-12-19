#!/usr/bin/env python3
"""presets.py - make MPC preset files (.xpl) for an SDK plugin and check them.

A plugin can have two kinds of presets (docs/presets.md explains both):
  * built-in programs, declared in C++ with addProgram() and sent through the VST2 interface; and
  * MPC preset files: "Presets/NNN-Group-Folder-Name.xpl" in the plugin's folder. These can be organised in groups
    and folders, and the MPC desktop software lists them in its sounds browser.
This tool makes the second kind from a simple file you edit, `plugins/<Name>/presets/presets.json`.

Usage:
    presets.py init    <project> [--from-programs] [--force]   create presets/presets.json
    presets.py build   <project> [--out FOLDER]                make the .xpl files (build.py does this for you)
    presets.py list    <project>                               show the numbers, groups, folders and file names
    presets.py check   <project | plugin folder> [--project P] check the files against the plugin
    presets.py import  <project> <file.xpl> ...                add presets saved on the MPC to presets.json

The files name the plugin as "VST:<plugin name>" (file="VST:Wobble"), never by the path of its library, so they work
wherever the plugin folder is copied. See docs/presets.md ("How a preset names its plugin").

Standard library only. Python 3.9+. Needs a native build of the plugin (python tools/build.py <project> --target native).
"""

import argparse
import base64
import difflib
import hashlib
import json
import os
import re
import struct
import subprocess
import sys
import time
from xml.sax.saxutils import escape

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
SDK_ROOT = os.path.dirname(TOOLS_DIR)
SDK_TOOLS_DIR = os.path.join(SDK_ROOT, ".sdk-tools")

PRESETS_FOLDER = "Presets"                   # inside the plugin folder (what the MPC searches)
SOURCE_REL = os.path.join("presets", "presets.json")   # inside the plugin PROJECT
IDENTIFIER_PREFIX = "VST:"                   # `file` in a preset is "VST:<plugin name>", as internal plugins use "MPC:<name>"
SDK_STAMP_VERSION = "1"
# What the MPC does with the characters of a file name (see docs/presets.md, "Numbers, groups and folders"):
ILLEGAL_NAME_CHARS = '/\\:*?"<>|'
MAX_NAME_LEN = 60


class PresetError(Exception):
    pass


class Report:
    """Collects OK / WARN / ERROR lines like validate.py."""

    def __init__(self, quiet=False):
        self.errors = 0
        self.warnings = 0
        self.quiet = quiet

    def ok(self, msg):
        if not self.quiet:
            print("OK     " + msg)

    def note(self, msg):
        if not self.quiet:
            print("NOTE   " + msg)

    def warn(self, msg):
        self.warnings += 1
        print("WARN   " + msg)

    def error(self, msg):
        self.errors += 1
        print("ERROR  " + msg)


# ---------------------------------------------------------------------------
# The plugin: manifest, identity, description from the plugin itself
# ---------------------------------------------------------------------------

def slug(name):
    return re.sub(r"[^a-z0-9]", "-", name.lower())


def legal_filename(s):
    return "".join(c for c in s if c not in '"#@,;:<>*^|?\\/')


def read_json(path):
    try:
        with open(path, "r", encoding="utf-8") as fh:
            return json.load(fh)
    except (OSError, ValueError) as e:
        raise PresetError("%s: %s" % (path, e))


def load_manifest(folder):
    m = read_json(os.path.join(folder, "plugin.json"))
    for key in ("name", "manufacturer"):
        if not isinstance(m.get(key), str) or not m[key].strip():
            raise PresetError("plugin.json has no \"%s\"" % key)
    return m


def plugin_uid(manifest):
    """The VST2 id as an int, exactly as the MPC reads plugin.json's "uid" (VST2Watcher.cpp, GetPluginId)."""
    uid = manifest.get("uid")
    if isinstance(uid, bool):
        return 0
    if isinstance(uid, int):
        return uid & 0xFFFFFFFF
    if not isinstance(uid, str):
        return 0
    text = uid.strip()
    if text.lower().startswith("0x") and len(text) > 2 and len(text) <= 10 and re.fullmatch(r"[0-9a-fA-F]+", text[2:]):
        return int(text[2:], 16) & 0xFFFFFFFF
    if text and len(text) <= 10 and text.isdigit():
        return int(text) & 0xFFFFFFFF
    if len(text) == 4 and all(0x20 <= ord(c) < 0x7F for c in text):
        return (ord(text[0]) << 24 | ord(text[1]) << 16 | ord(text[2]) << 8 | ord(text[3])) & 0xFFFFFFFF
    return 0


def is_instrument(manifest):
    if "isInstrument" in manifest:
        return bool(manifest["isInstrument"])
    return str(manifest.get("kind", "")).lower() != "effect"


def folder_name(manifest):
    return legal_filename("%s - VST - %s" % (manifest["manufacturer"], manifest["name"]))


def native_library(project, manifest):
    ext = ".dylib" if sys.platform == "darwin" else (".dll" if os.name == "nt" else ".so")
    return os.path.join(project, "build", "native", slug(manifest["name"]) + ext)


def host_sim_path():
    return os.path.join(SDK_TOOLS_DIR, "host_sim.exe" if os.name == "nt" else "host_sim")


def run_host_sim(args, stdin_text=None, timeout=120):
    exe = host_sim_path()
    if not os.path.isfile(exe):
        raise PresetError("the host simulator has not been built yet: run  python tools/build.py <project> --target native")
    try:
        p = subprocess.run([exe] + args, input=stdin_text, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           universal_newlines=True, timeout=timeout)
    except (OSError, subprocess.SubprocessError) as e:
        raise PresetError("could not run host_sim: %s" % e)
    if p.returncode != 0:
        raise PresetError("host_sim %s failed: %s" % (args[1] if len(args) > 1 else "", (p.stderr or "").strip().splitlines()[-1:] or p.returncode))
    return p.stdout


def describe(project, manifest):
    """Asks the compiled plugin for its parameters (id, kind, range, default, choices) and built-in programs."""
    lib = native_library(project, manifest)
    if not os.path.isfile(lib):
        raise PresetError("no native build at %s: run  python tools/build.py %s --target native" % (lib, project))
    try:
        d = json.loads(run_host_sim([lib, "describe"]))
    except ValueError as e:
        raise PresetError("host_sim describe gave unreadable output: %s" % e)
    d["_library"] = lib
    return d


def fingerprint(manifest, desc):
    """Identifies the plugin as far as presets are concerned: who it is (uid, name, manufacturer, ...) and every
    parameter's id, kind, range, default and choices, in order. Presets built for a different fingerprint are stale."""
    def f(v):
        return "%.6g" % float(v)
    body = {
        "uid": plugin_uid(manifest), "name": manifest["name"], "manufacturer": manifest["manufacturer"],
        "version": str(manifest.get("version", "")), "category": str(manifest.get("category", "")),
        "instrument": is_instrument(manifest), "in": desc["numInputs"], "out": desc["numOutputs"],
        "params": [[p["id"], p["kind"], f(p["min"]), f(p["max"]), f(p["default"]), f(p["skew"]), bool(p["log"]),
                    list(p["choices"])] for p in desc["params"]],
    }
    return hashlib.sha256(json.dumps(body, sort_keys=True, separators=(",", ":")).encode("utf-8")).hexdigest()[:16]


# ---------------------------------------------------------------------------
# Names: numbers, groups, folders (how the MPC reads a preset's file name)
# ---------------------------------------------------------------------------

def parse_preset_filename(stem):
    """What the MPC makes of a preset file's name (without .xpl): its engine/files/PresetFileName.cpp
    ParsePresetFileName. Returns dict(number, group, folder, name). A name that does not start with a number is a
    plain name (no group or folder)."""
    items = [i for i in stem.split("-") if i]
    if not items or not items[0].isdigit():
        return {"number": None, "group": "", "folder": "", "name": stem}
    i = len(items) - 1
    result = {"number": int(items[0]), "group": "", "folder": "", "name": items[i]}
    i -= 1
    if i >= 1:
        result["folder"] = items[i]
        i -= 1
    if i >= 1:
        result["group"] = items[i]
    return result


def clean_name(text, what, rep, where):
    """A name as it can appear in a file name: the MPC splits the name at every '-', so hyphens become spaces."""
    if not isinstance(text, str):
        raise PresetError("%s: \"%s\" must be a string" % (where, what))
    out = re.sub(r"\s+", " ", text.replace("-", " ")).strip()
    if out != text.strip() and "-" in text:
        rep.note("%s: %s \"%s\" has a '-', which the MPC reads as a separator in file names; using \"%s\"" % (where, what, text, out))
    if not out:
        raise PresetError("%s: \"%s\" is empty" % (where, what))
    bad = [c for c in out if c in ILLEGAL_NAME_CHARS or ord(c) < 0x20]
    if bad:
        raise PresetError("%s: %s \"%s\" has characters that cannot be in a file name (%s)" % (where, what, out, "".join(sorted(set(bad)))))
    if len(out) > MAX_NAME_LEN:
        raise PresetError("%s: %s \"%s\" is longer than %d characters" % (where, what, out, MAX_NAME_LEN))
    if out.endswith("."):
        raise PresetError("%s: %s \"%s\" ends with a '.', which Windows does not allow" % (where, what, out))
    return out


def file_stem(number, group, folder, name, width):
    parts = ["%0*d" % (width, number)]
    if group:
        parts.append(group)
    if folder:
        parts.append(folder)
    parts.append(name)
    return "-".join(parts)


# ---------------------------------------------------------------------------
# presets.json -> resolved presets
# ---------------------------------------------------------------------------

def close(name, options):
    m = difflib.get_close_matches(name, options, n=1, cutoff=0.5)
    return (' Did you mean "%s"?' % m[0]) if m else ""


def convert_value(param, raw, where):
    """A value from presets.json as the plain float the plugin takes, checked against the parameter."""
    kind, pid = param["kind"], param["id"]
    if kind == "bool":
        if isinstance(raw, bool):
            return 1.0 if raw else 0.0
        if raw in (0, 1) and not isinstance(raw, bool):
            return float(raw)
        raise PresetError('%s: "%s" is a switch: use true or false' % (where, pid))
    if kind == "choice":
        choices = param["choices"]
        if isinstance(raw, str):
            lowered = [c.lower() for c in choices]
            if raw in choices:
                return float(choices.index(raw))
            if raw.lower() in lowered:
                return float(lowered.index(raw.lower()))
            raise PresetError('%s: "%s" has no choice "%s". Its choices are: %s.%s'
                              % (where, pid, raw, ", ".join('"%s"' % c for c in choices), close(raw, choices)))
        if isinstance(raw, int) and not isinstance(raw, bool) and 0 <= raw < len(choices):
            return float(raw)
        raise PresetError('%s: "%s" is a choice: use one of %s (or its number 0-%d)'
                          % (where, pid, ", ".join('"%s"' % c for c in choices), len(choices) - 1))
    if isinstance(raw, bool) or not isinstance(raw, (int, float)):
        raise PresetError('%s: "%s" needs a number (in %s)' % (where, pid, param["unit"] or "its own units"))
    v = float(raw)
    lo, hi = float(param["min"]), float(param["max"])
    tol = 1e-6 * max(1.0, abs(lo), abs(hi))
    if v < lo - tol or v > hi + tol:
        raise PresetError('%s: "%s" = %g is outside its range %g to %g%s' % (where, pid, v, lo, hi, (" " + param["unit"]) if param["unit"] else ""))
    if kind == "int" and abs(v - round(v)) > 1e-6:
        raise PresetError('%s: "%s" is a whole-number parameter, got %g' % (where, pid, v))
    return min(max(v, lo), hi)


def load_source(project):
    path = os.path.join(project, SOURCE_REL)
    if not os.path.isfile(path):
        return None
    data = read_json(path)
    if not isinstance(data, dict) or not isinstance(data.get("presets"), list):
        raise PresetError('%s: the top level must be {"presets": [ ... ]}' % path)
    for k in data:
        if k not in ("presets", "$schema", "comment"):
            raise PresetError('%s: unknown key "%s" (allowed: presets)' % (path, k))
    return data


def resolve(source, desc, rep):
    """The presets in order, each with its number, names and the full list of plain values (one per parameter).
    Raises PresetError for anything wrong, naming the preset and the problem."""
    params = desc["params"]
    by_id = {p["id"]: p for p in params}
    ids = list(by_id)
    if len(by_id) != len(params):
        raise PresetError("the plugin has two parameters with the same id; ids must be unique")
    entries = source["presets"]
    if not entries:
        raise PresetError('presets.json has no presets (add entries to "presets")')
    programs = {pr["name"]: pr["values"] for pr in desc.get("programs", [])}
    resolved, seen_names, last_number = [], {}, None
    # width of the number in file names: the MPC sorts files by name as text, so every number needs the same width
    numbers = []
    for i, e in enumerate(entries):
        if isinstance(e, dict) and isinstance(e.get("number"), int) and not isinstance(e.get("number"), bool):
            numbers.append(e["number"])
        else:
            numbers.append((numbers[-1] + 1) if numbers else 1)
    width = max(3, len(str(max(numbers))))
    for i, e in enumerate(entries):
        where = "preset %d" % (i + 1)
        if not isinstance(e, dict):
            raise PresetError("%s: each preset must be an object like {\"name\": \"...\", \"values\": {...}}" % where)
        for k in e:
            if k not in ("name", "group", "folder", "number", "base", "values", "comment"):
                raise PresetError('%s: unknown key "%s" (allowed: name, group, folder, number, base, values)' % (where, k))
        if "name" not in e:
            raise PresetError("%s needs a \"name\"" % where)
        name = clean_name(e["name"], "name", rep, where)
        where = 'preset %d "%s"' % (i + 1, name)
        group = clean_name(e["group"], "group", rep, where) if e.get("group") else ""
        folder = clean_name(e["folder"], "folder", rep, where) if e.get("folder") else ""
        if group and not folder:
            raise PresetError('%s has a group ("%s") but no folder. The MPC reads "Number-X-Name" as a folder, so a group needs '
                              'a folder under it: add "folder", or use the group name as the folder.' % (where, group))
        number = numbers[i]
        if number < 0 or number > 99999:
            raise PresetError("%s: number must be 0 to 99999" % where)
        if last_number is not None and number <= last_number:
            raise PresetError("%s: number %d is not higher than the one before it (%d). Numbers set the order, so they must increase."
                              % (where, number, last_number))
        last_number = number
        key = (group.lower(), folder.lower(), name.lower())
        if key in seen_names:
            raise PresetError("%s is the same as preset %d (same group, folder and name)" % (where, seen_names[key]))
        seen_names[key] = i + 1

        values = [float(p["default"]) for p in params]
        base = e.get("base")
        if base is not None:
            if not isinstance(base, str):
                raise PresetError('%s: "base" must be the name of an earlier preset, or "program:<name>"' % where)
            if base.startswith("program:"):
                pname = base[len("program:"):]
                if pname not in programs:
                    raise PresetError('%s: base "%s": the plugin has no built-in program "%s". It has: %s.%s'
                                      % (where, base, pname, ", ".join('"%s"' % n for n in programs) or "none", close(pname, list(programs))))
                if len(programs[pname]) != len(params):
                    rep.warn("%s: program \"%s\" lists %d values for %d parameters; the rest use their defaults"
                             % (where, pname, len(programs[pname]), len(params)))
                for k, v in enumerate(programs[pname][:len(params)]):
                    values[k] = float(v)
            else:
                earlier = [r for r in resolved if r["name"].lower() == base.lower()]
                if not earlier:
                    raise PresetError('%s: base "%s" is not the name of an EARLIER preset in the file' % (where, base))
                values = list(earlier[-1]["values"])
        given = e.get("values", {})
        if not isinstance(given, dict):
            raise PresetError('%s: "values" must be an object of parameter id -> value' % where)
        for pid, raw in given.items():
            if pid not in by_id:
                names = [p["name"] for p in params if p["name"] == pid]
                hint = (' "%s" is a parameter NAME: values are keyed by parameter id.' % pid) if names else close(pid, ids)
                raise PresetError('%s: the plugin has no parameter with id "%s".%s Its ids are: %s'
                                  % (where, pid, hint, ", ".join(ids)))
            p = by_id[pid]
            values[p["index"]] = convert_value(p, raw, where)
        resolved.append({"number": number, "group": group, "folder": folder, "name": name, "values": values,
                         "stem": file_stem(number, group, folder, name, width), "width": width})
    # The MPC lists the files sorted by name as text; the numbers (same width) must give the order they are in the file.
    stems = [r["stem"] for r in resolved]
    if sorted(stems, key=str.lower) != stems:
        raise PresetError("the file names would not sort in presets.json order (internal error); please report this")
    return resolved


# ---------------------------------------------------------------------------
# Making the file: FXB bank around the plugin's chunk, inside the XML the MPC reads
# ---------------------------------------------------------------------------

def fxb_wrap(chunk, uid, vst_version, num_programs):
    """The bank file JUCE's VST host writes and reads for a plugin that uses chunks ('FBCh'): all big-endian.
    This is what the MPC stores as a preset's state."""
    total = 160 + len(chunk)
    # chunkMagic, byteSize, fxMagic, version, fxID, fxVersion, numPrograms (7 x 4 bytes), 128 unused bytes, chunkSize
    head = struct.pack(">4sI4sIIII", b"CcnK", total - 8, b"FBCh", 1, uid & 0xFFFFFFFF, vst_version & 0xFFFFFFFF, num_programs & 0xFFFFFFFF)
    head += b"\0" * 128 + struct.pack(">I", len(chunk))
    assert len(head) == 160
    return head + chunk


def fxb_unwrap(data):
    """(uid, vst_version, num_programs, chunk) from a bank written by fxb_wrap / JUCE, or raises PresetError."""
    if len(data) < 160 or data[:4] != b"CcnK":
        raise PresetError("the state is not a VST bank (no 'CcnK' header)")
    magic = data[8:12]
    if magic != b"FBCh":
        raise PresetError("the state is a VST bank of kind %r, not an opaque-chunk bank ('FBCh'): the plugin does not use chunks" % magic)
    _magic, _size, _kind, _version, uid, vst_version, num_programs = struct.unpack(">4sI4sIIII", data[:28])
    chunk_size = struct.unpack(">I", data[156:160])[0]
    if 160 + chunk_size > len(data):
        raise PresetError("the bank says its chunk is %d bytes but the state is only %d bytes" % (chunk_size, len(data)))
    return uid, vst_version, num_programs, data[160:160 + chunk_size]


def parse_chunk(chunk):
    """Reads the SDK framework's state chunk ('MPCP'): returns ({id: plain value}, extra state bytes)."""
    if len(chunk) < 12 or chunk[:4] != b"MPCP":
        raise PresetError("the plugin's state is not in the SDK framework's format ('MPCP')")
    try:
        version, n = struct.unpack("<II", chunk[4:12])
        pos, values = 12, {}
        for _ in range(n):
            id_len = chunk[pos]
            pos += 1
            pid = chunk[pos:pos + id_len].decode("utf-8", "replace")
            pos += id_len
            plain = struct.unpack("<f", chunk[pos:pos + 4])[0]
            pos += 4 + (4 if version >= 2 else 0)
            values[pid] = plain
        extra_len = struct.unpack("<I", chunk[pos:pos + 4])[0] if pos + 4 <= len(chunk) else 0
    except (IndexError, struct.error):
        raise PresetError("the plugin's saved state is truncated or damaged")
    return values, chunk[pos + 4:pos + 4 + extra_len]


def attr(value):
    return '"%s"' % escape(str(value), {'"': "&quot;"})


def plugin_identifier(manifest):
    """What a preset's `file` attribute names the plugin by: "VST:<plugin name>", never a path on disk."""
    return IDENTIFIER_PREFIX + manifest["name"]


def plugin_element(manifest, uid, fp):
    """The <PLUGIN> element exactly as the MPC writes a plugin's description (JUCE PluginDescription::createXml),
    plus the SDK's own stamp. The MPC matches a preset to its plugin by `file` ("VST:<name>"), `uid` and manufacturer."""
    attrs = [("name", manifest["name"]), ("format", "VST"), ("category", manifest.get("category", "")),
             ("manufacturer", manifest["manufacturer"]), ("version", manifest.get("version", "")), ("file", plugin_identifier(manifest)),
             ("uid", "%x" % uid), ("isInstrument", 1 if is_instrument(manifest) else 0), ("fileTime", "0"),
             ("infoUpdateTime", "0"), ("numInputs", manifest.get("numInputs", 0 if is_instrument(manifest) else 2)),
             ("numOutputs", manifest.get("numOutputs", 2)), ("isShell", 0),
             ("sdkPresets", SDK_STAMP_VERSION), ("sdkFingerprint", fp)]
    return "<PLUGIN " + " ".join("%s=%s" % (k, attr(v)) for k, v in attrs) + "/>"


def xpl_text(manifest, uid, fp, preset_name, state_bytes):
    return ('<?xml version="1.0" encoding="UTF-8"?>\n\n<pluginstate>\n  <version file="1" date="%s"/>\n  %s\n'
            '  <preset>%s</preset>\n  <state64>%s</state64>\n</pluginstate>\n'
            % (time.strftime("%Y-%m-%d-%H-%M"), plugin_element(manifest, uid, fp), escape(preset_name),
               base64.b64encode(state_bytes).decode("ascii")))


def build_chunks(project, manifest, desc, resolved):
    """Runs the values through the plugin itself and returns the state chunk for each preset. Also reads each chunk back
    into the plugin and checks it holds the values asked for, so a preset that did not stick is an error here."""
    lib = desc["_library"]
    lines = ["BUILD " + " ".join("%.9g" % v for v in r["values"]) for r in resolved]
    out = run_host_sim([lib, "state"], "\n".join(lines) + "\n").splitlines()
    chunks = []
    for line in out:
        if not line.startswith("CHUNK "):
            raise PresetError("host_sim gave an unexpected answer: %s" % line[:80])
        chunks.append(base64.b64decode(line[6:]))
    if len(chunks) != len(resolved):
        raise PresetError("host_sim returned %d states for %d presets" % (len(chunks), len(resolved)))
    back = run_host_sim([lib, "state"], "\n".join("READ " + base64.b64encode(c).decode("ascii") for c in chunks) + "\n").splitlines()
    if len(back) != len(resolved):
        raise PresetError("host_sim read back %d states for %d presets; the check could not be completed" % (len(back), len(resolved)))
    for r, line in zip(resolved, back):
        if not line.startswith("VALUES"):
            raise PresetError('preset "%s": host_sim could not read the state back (%s)' % (r["name"], line[:80]))
        got = [float(x) for x in line.split()[1:]]
        for p, want, have in zip(desc["params"], r["values"], got):
            if abs(want - have) > 1e-3 * max(1.0, abs(want)):
                raise PresetError('preset "%s": the plugin did not keep "%s" = %g (it holds %g after loading the state). '
                                  'Does the plugin change this parameter itself?' % (r["name"], p["id"], want, have))
    return chunks


def build(project, out_folder=None, rep=None, write=True):
    """Makes the preset files for a project. Returns the list of resolved presets (with "path" when written), or None
    if the project has no presets/presets.json. out_folder: the plugin folder to put Presets/ in (default: the
    project's build output folder)."""
    rep = rep or Report()
    project = os.path.abspath(project)
    source = load_source(project)
    manifest = load_manifest(project)
    if source is None:
        return None
    desc = describe(project, manifest)
    resolved = resolve(source, desc, rep)
    uid = plugin_uid(manifest)
    if uid == 0:
        raise PresetError('plugin.json "uid" is missing or not usable; presets are matched to the plugin by it')
    if uid != desc["vst"]["uniqueID"]:
        raise PresetError('plugin.json "uid" (%s = 0x%X) is not the id the plugin reports (0x%X). Fix one so they match; presets '
                          'are matched by it.' % (manifest.get("uid"), uid, desc["vst"]["uniqueID"]))
    chunks = build_chunks(project, manifest, desc, resolved)
    fp = fingerprint(manifest, desc)
    if write:
        out_folder = out_folder or os.path.join(project, "build", folder_name(manifest))
        target = os.path.join(out_folder, PRESETS_FOLDER)
        if os.path.isdir(target):
            for f in os.listdir(target):
                if f.lower().endswith(".xpl"):
                    os.remove(os.path.join(target, f))
        os.makedirs(target, exist_ok=True)
    for r, chunk in zip(resolved, chunks):
        state = fxb_wrap(chunk, uid, desc["vst"]["version"], desc["vst"]["numPrograms"])
        r["text"] = xpl_text(manifest, uid, fp, r["name"], state)
        if write:
            r["path"] = os.path.join(target, r["stem"] + ".xpl")
            with open(r["path"], "w", encoding="utf-8", newline="\n") as fh:
                fh.write(r["text"])
    return resolved


def has_presets(folder):
    t = os.path.join(folder, PRESETS_FOLDER)
    return os.path.isdir(t) and any(f.lower().endswith(".xpl") for f in os.listdir(t))


# ---------------------------------------------------------------------------
# Reading files back: check, import
# ---------------------------------------------------------------------------

JUCE_B64 = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+"


def juce_b64_decode(text):
    """The state the MPC itself saves ('<state>'): JUCE's own base 64 ("<size>.<data>", six bits at a time, low bits first)."""
    size_text, _, rest = text.strip().partition(".")
    size = int(size_text)
    data = bytearray(size)
    for i, ch in enumerate(rest):
        v = JUCE_B64.index(ch)
        for k in range(6):
            pos = i * 6 + k
            if (pos >> 3) < size and (v >> k) & 1:
                data[pos >> 3] |= 1 << (pos & 7)
    return bytes(data)


XML_PLUGIN_RE = re.compile(r"<PLUGIN\b(.*?)/?>", re.S)
XML_ATTR_RE = re.compile(r'([A-Za-z_][\w]*)="([^"]*)"')


def unescape(s):
    return s.replace("&quot;", '"').replace("&lt;", "<").replace("&gt;", ">").replace("&apos;", "'").replace("&amp;", "&")


def read_xpl(path):
    """Reads a preset file: dict(plugin={attribute: value}, preset=name, state=bytes, kind='state64'|'state')."""
    with open(path, "r", encoding="utf-8") as fh:
        text = fh.read()
    if "<pluginstate" not in text:
        raise PresetError("not an MPC preset file (no <pluginstate>)")
    m = XML_PLUGIN_RE.search(text)
    if not m:
        raise PresetError("no <PLUGIN> element")
    plugin = {k: unescape(v) for k, v in XML_ATTR_RE.findall(m.group(1))}
    pm = re.search(r"<preset>(.*?)</preset>", text, re.S)
    sm64 = re.search(r"<state64>(.*?)</state64>", text, re.S)
    sm = re.search(r"<state>(.*?)</state>", text, re.S)
    if sm64:
        state, kind = base64.b64decode("".join(sm64.group(1).split())), "state64"
    elif sm:
        state, kind = juce_b64_decode(sm.group(1)), "state"
    else:
        raise PresetError("no <state64> or <state> element")
    return {"plugin": plugin, "preset": unescape(pm.group(1)) if pm else "", "state": state, "kind": kind}


def expected_plugin_attrs(manifest):
    return {"name": manifest["name"], "manufacturer": manifest["manufacturer"], "version": str(manifest.get("version", "")),
            "category": str(manifest.get("category", "")), "uid": "%x" % plugin_uid(manifest),
            "isInstrument": "1" if is_instrument(manifest) else "0"}


def check_folder(folder, manifest, rep, desc=None, resolved=None):
    """Checks the Presets/ of a built or installed plugin folder against the plugin. desc (from describe) makes the check
    exact: the parameters are compared and each state is loaded into the plugin."""
    target = os.path.join(folder, PRESETS_FOLDER)
    if not os.path.isdir(target):
        rep.note("%s has no Presets folder" % folder)
        return
    files = sorted(f for f in os.listdir(target) if f.lower().endswith(".xpl"))
    if not files:
        rep.warn("%s is empty" % target)
        return
    uid = plugin_uid(manifest)
    fp = fingerprint(manifest, desc) if desc else None
    identifier = plugin_identifier(manifest)
    stems, numbers, bad = [], [], 0
    for f in files:
        path = os.path.join(target, f)
        stem = f[:-4]
        try:
            x = read_xpl(path)
        except PresetError as e:
            rep.error("%s: %s" % (f, e))
            bad += 1
            continue
        p = x["plugin"]
        parsed = parse_preset_filename(stem)
        if parsed["number"] is None:
            rep.note("%s has no number at the start of its name, so the MPC lists it by name only (no group or folder)" % f)
        else:
            numbers.append(parsed["number"])
        stems.append(stem)
        for k, want in expected_plugin_attrs(manifest).items():
            if p.get(k, "") != want:
                rep.error("%s: the file is for %s \"%s\" but the plugin is \"%s\" (%s differs): rebuild the presets" % (
                    f, "another plugin" if k in ("uid", "name") else "an older version of the plugin", p.get(k, ""), want, k))
                bad += 1
        if p.get("format") != "VST":
            rep.error("%s: format is \"%s\", must be \"VST\"" % (f, p.get("format")))
            bad += 1
        # how the file names the plugin: "VST:<name>", never a path
        named = p.get("file", "")
        if named != identifier:
            rep.error("%s: file=\"%s\", must be \"%s\" (presets name the plugin, not the path of its library): rebuild the presets"
                      % (f, named, identifier))
            bad += 1
        if "sdkFingerprint" in p and fp and p["sdkFingerprint"] != fp:
            rep.error("%s: STALE. It was made for a different version of the plugin (its parameters or details changed): run "
                      "the build again to remake the presets" % f)
            bad += 1
        try:
            uid_f, ver, nprog, chunk = fxb_unwrap(x["state"])
            if uid_f != uid:
                rep.error("%s: the saved state is for plugin id 0x%X, but this plugin's is 0x%X" % (f, uid_f, uid))
                bad += 1
            values, extra = parse_chunk(chunk)
            if desc:
                ids = [q["id"] for q in desc["params"]]
                missing = [i for i in ids if i not in values]
                unknown = [i for i in values if i not in ids]
                if unknown or missing:
                    rep.error("%s: the state does not match the plugin's parameters (%s%s): rebuild the presets" % (
                        f, ("not in the plugin: " + ", ".join(unknown)) if unknown else "",
                        (" missing: " + ", ".join(missing)) if missing else ""))
                    bad += 1
                if ver != desc["vst"]["version"]:
                    rep.error("%s: made for plugin version %d, the plugin is now %d: rebuild the presets" % (f, ver, desc["vst"]["version"]))
                    bad += 1
        except PresetError as e:
            rep.error("%s: %s" % (f, e))
            bad += 1
    # numbering
    if numbers and len(set(numbers)) != len(numbers):
        rep.error("two preset files have the same number")
        bad += 1
    if sorted(stems, key=str.lower) != stems and stems == sorted(stems):
        pass
    widths = {len(re.match(r"\d+", s).group(0)) for s in stems if re.match(r"\d+", s)}
    if len(widths) > 1:
        rep.warn("the numbers have different widths (%s digits): the MPC sorts names as text, so \"10\" would come before \"2\"" % ", ".join(map(str, sorted(widths))))
    if desc and resolved:
        want = [r["stem"] for r in resolved]
        if want != stems:
            rep.error("the files in Presets/ are not the ones presets.json makes (%d vs %d, or different names): rebuild" % (len(stems), len(want)))
            bad += 1
    if not bad:
        rep.ok("%d preset file%s for \"%s\" %s consistent" % (len(stems), "" if len(stems) == 1 else "s", manifest["name"],
                                                           "is" if len(stems) == 1 else "are"))


def cmd_check(args):
    rep = Report()
    target = os.path.abspath(args.target)
    project = os.path.abspath(args.project) if args.project else (target if os.path.isdir(os.path.join(target, "src")) else None)
    if project and os.path.isdir(os.path.join(project, "src")):
        manifest = load_manifest(project)
        folder = os.path.join(project, "build", folder_name(manifest)) if target == project else target
        desc = describe(project, manifest)
        source = load_source(project)
        resolved = None
        if source is not None:
            try:
                resolved = resolve(source, desc, rep)
                rep.ok("presets.json: %d preset%s, every value is valid for the plugin as it is now" % (len(resolved), "" if len(resolved) == 1 else "s"))
            except PresetError as e:
                rep.error("presets.json: %s" % e)
        else:
            rep.note("no %s" % SOURCE_REL)
        if os.path.isdir(os.path.join(folder, PRESETS_FOLDER)):
            check_folder(folder, load_manifest(folder), rep, desc, resolved)
        elif resolved:
            rep.warn("presets.json is there but %s has no Presets folder: run  python tools/build.py %s" % (folder, args.target))
    else:
        manifest = load_manifest(target)
        check_folder(target, manifest, rep)
    print("%d error%s, %d warning%s" % (rep.errors, "" if rep.errors == 1 else "s", rep.warnings, "" if rep.warnings == 1 else "s"))
    return 1 if rep.errors else 0


def cmd_build(args):
    rep = Report()
    try:
        resolved = build(args.project, args.out, rep=rep)
    except PresetError as e:
        print("ERROR  %s" % e)
        return 1
    if resolved is None:
        print("%s has no %s (create one with:  python tools/presets.py init %s)" % (args.project, SOURCE_REL, args.project))
        return 1
    for r in resolved:
        print("  %s" % os.path.relpath(r["path"]))
    print("Made %d preset file%s in %s" % (len(resolved), "" if len(resolved) == 1 else "s", os.path.dirname(resolved[0]["path"])))
    return 0


def cmd_list(args):
    rep = Report()
    project = os.path.abspath(args.project)
    manifest = load_manifest(project)
    source = load_source(project)
    if source is None:
        print("no %s" % SOURCE_REL)
        return 1
    try:
        resolved = resolve(source, describe(project, manifest), rep)
    except PresetError as e:
        print("ERROR  %s" % e)
        return 1
    print("%-6s %-14s %-16s %-24s %s" % ("Number", "Group", "Folder", "Name", "File"))
    for r in resolved:
        print("%-6s %-14s %-16s %-24s %s.xpl" % ("%0*d" % (r["width"], r["number"]), r["group"] or "-", r["folder"] or "-", r["name"], r["stem"]))
    return 0


def cmd_init(args):
    project = os.path.abspath(args.project)
    manifest = load_manifest(project)
    path = os.path.join(project, SOURCE_REL)
    if os.path.exists(path) and not args.force:
        print("ERROR  %s already exists (use --force to replace it)" % path)
        return 1
    presets = [{"name": "Init", "number": 0, "comment": "Values not listed use the parameter's default. Keys are parameter ids."}]
    if args.from_programs:
        presets = []
        desc = describe(project, manifest)
        by_index = {p["index"]: p for p in desc["params"]}
        for pr in desc.get("programs", []):
            values = {}
            for i, v in enumerate(pr["values"][:len(desc["params"])]):
                p = by_index[i]
                if p["kind"] == "choice":
                    ch = p["choices"]
                    values[p["id"]] = ch[int(round(v))] if 0 <= int(round(v)) < len(ch) else int(round(v))
                elif p["kind"] == "bool":
                    values[p["id"]] = bool(v >= 0.5)
                elif p["kind"] == "int":
                    values[p["id"]] = int(round(v))
                else:
                    values[p["id"]] = float("%.6g" % v)
            presets.append({"name": pr["name"], "values": values})
        if not presets:
            presets = [{"name": "Init"}]
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        json.dump({"presets": presets}, fh, indent=2, ensure_ascii=False)
        fh.write("\n")
    print("Wrote %s with %d preset%s." % (path, len(presets), "" if len(presets) == 1 else "s"))
    print("Edit it, then build the plugin (python tools/build.py %s) to make the .xpl files." % args.project)
    return 0


def cmd_import(args):
    rep = Report()
    project = os.path.abspath(args.project)
    manifest = load_manifest(project)
    desc = describe(project, manifest)
    path = os.path.join(project, SOURCE_REL)
    data = load_source(project) or {"presets": []}
    by_id = {p["id"]: p for p in desc["params"]}
    existing = {str(e.get("name", "")).lower(): i for i, e in enumerate(data["presets"]) if isinstance(e, dict)}
    uid = plugin_uid(manifest)
    added = 0
    for f in args.files:
        try:
            x = read_xpl(f)
            stem = os.path.splitext(os.path.basename(f))[0]
            if x["plugin"].get("uid", "") != "%x" % uid and not args.force:
                raise PresetError("this preset is for another plugin (id %s, this plugin's is %x). Use --force to import it anyway." % (x["plugin"].get("uid"), uid))
            uid_f, _ver, _np, chunk = fxb_unwrap(x["state"])
            values, extra = parse_chunk(chunk)
        except (PresetError, OSError, ValueError, IndexError) as e:
            rep.error("%s: %s" % (f, e))
            continue
        parsed = parse_preset_filename(stem)
        name = clean_name(parsed["name"] or x["preset"] or stem, "name", rep, f)
        entry = {"name": name}
        if parsed["folder"]:
            entry["folder"] = clean_name(parsed["folder"], "folder", rep, f)
        if parsed["group"]:
            entry["group"] = clean_name(parsed["group"], "group", rep, f)
        if entry.get("group") and not entry.get("folder"):
            del entry["group"]
        vals = {}
        for pid, v in values.items():
            p = by_id.get(pid)
            if p is None:
                rep.warn("%s: the preset sets \"%s\", which the plugin no longer has; skipped" % (f, pid))
                continue
            if p["kind"] == "choice":
                i = int(round(v))
                vals[pid] = p["choices"][i] if 0 <= i < len(p["choices"]) else i
            elif p["kind"] == "bool":
                vals[pid] = bool(v >= 0.5)
            elif p["kind"] == "int":
                vals[pid] = int(round(v))
            else:
                vals[pid] = float("%.6g" % v)
        entry["values"] = vals
        if extra:
            rep.warn("%s: the preset carries %d bytes of extra plugin state, which presets.json cannot hold; it was left out" % (f, len(extra)))
        if name.lower() in existing and not args.replace:
            rep.warn("%s: a preset called \"%s\" is already in presets.json (use --replace to overwrite it); skipped" % (f, name))
            continue
        if name.lower() in existing:
            data["presets"][existing[name.lower()]] = entry
        else:
            data["presets"].append(entry)
            existing[name.lower()] = len(data["presets"]) - 1
        added += 1
        rep.ok("%s -> \"%s\"%s" % (os.path.basename(f), name, (" (folder \"%s\")" % entry["folder"]) if entry.get("folder") else ""))
    if added:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="\n") as fh:
            json.dump(data, fh, indent=2, ensure_ascii=False)
            fh.write("\n")
        print("Added %d preset%s to %s. New ones go at the end: edit the order (and numbers) there." % (added, "" if added == 1 else "s", path))
    return 1 if rep.errors and not added else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description="Make and check MPC preset files (.xpl) for an SDK plugin.")
    sub = ap.add_subparsers(dest="command", required=True)
    p = sub.add_parser("init", help="create presets/presets.json")
    p.add_argument("project")
    p.add_argument("--from-programs", action="store_true", help="start from the plugin's built-in addProgram() programs")
    p.add_argument("--force", action="store_true")
    p = sub.add_parser("build", help="make the .xpl files")
    p.add_argument("project")
    p.add_argument("--out", help="the plugin folder to put Presets/ in (default: the project's build output)")
    p = sub.add_parser("list", help="show numbers, groups, folders and file names")
    p.add_argument("project")
    p = sub.add_parser("check", help="check preset files against the plugin")
    p.add_argument("target", help="a plugin project, or a built / installed plugin folder")
    p.add_argument("--project", help="when checking a folder: the project, so the check is exact")
    p = sub.add_parser("import", help="add presets saved on the MPC to presets.json")
    p.add_argument("project")
    p.add_argument("files", nargs="+")
    p.add_argument("--replace", action="store_true", help="replace presets of the same name")
    p.add_argument("--force", action="store_true", help="import files made for a different plugin id")
    args = ap.parse_args(argv)
    try:
        return {"init": cmd_init, "build": cmd_build, "list": cmd_list, "check": cmd_check, "import": cmd_import}[args.command](args)
    except PresetError as e:
        print("ERROR  %s" % e)
        return 1


if __name__ == "__main__":
    sys.exit(main())
