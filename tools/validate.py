#!/usr/bin/env python3
"""validate.py - check a built MPC plugin folder before copying it to the hardware.

Usage:
    validate.py "<build>/<Manufacturer> - VST - <Name>"  [--params build/params.json] [--strict]
    validate.py <project dir>                            (uses <project>/build/<folder> and build/params.json)

Checks (printed as OK / WARN / ERROR lines; exit code 1 when any ERROR, --strict makes WARN fatal):
  * plugin.json: valid, required keys, kind, uid format, numOutputs > 0, file32/file64 relative paths inside the folder
  * folder name equals "<manufacturer> - VST - <name>" (the MPC looks skins up by that name)
  * each .so: ELF magic, class, machine (ARM / AArch64), ET_DYN, DT_NEEDED libraries, GLIBC / GLIBCXX
    symbol-version requirements, exported VSTPluginMain   (pure-python ELF parsing, no dependencies)
  * desktop builds (optional macOS-arm64 / macOS-intel64 / windows-intel64 / windows-arm64 keys): the library exists
    inside the folder, is a Mach-O (in a .vst bundle with an Info.plist) or PE DLL of the right CPU, exports VSTPluginMain
  * params.json (what the binary reports) agrees with plugin.json: uid, name, vendor, kind, I/O counts
  * MPC Sample Knob FX: shortName, knobs / shiftKnobs (up to 3 each, parameter indices in range, labels),
    printed as the resolved knob -> parameter mapping
  * Plugin Skins: TUI.json / Q-Links.json structure, parameter handles in range, Q-Link values, tabs, images
  * desktop GUI layouts (GUI.json, GUI-Popout.json, GUI-ProgramEdit.json, optional): structure, tab components,
    imports, parameter handles, images, sizes (Program Edit panel height), touch-only actions
  * Presets/ (MPC preset files, if any): names and numbers, the plugin each file is for, its saved state
  * version.xml: parses; <uiversion> must be <= 0.1.0.0

Standard library only; Python 3.9+.
"""

import argparse
import json
import os
import re
import struct
import sys
import xml.etree.ElementTree as ET

ALLOWED_LIBS = {"libc.so.6", "libm.so.6", "libpthread.so.0", "libdl.so.2", "librt.so.1", "libgcc_s.so.1",
                "ld-linux-armhf.so.3", "ld-linux-aarch64.so.1"}
WARN_LIBS = {"libstdc++.so.6", "libatomic.so.1"}
GLIBC_MAX = (2, 39)
GLIBC_WARN_ABOVE = (2, 36)
GLIBCXX_MAX = (3, 4, 32)
UIVERSION_MAX = (0, 1, 0, 0)
MAX_TABS = 32
ILLEGAL_FILENAME_CHARS = '"#@,;:<>*^|?\\/'  # the exact set the MPC strips when it builds the folder name
REQUIRED_PLUGIN_KEYS = ("name", "manufacturer", "version", "kind", "uid", "numInputs", "numOutputs", "file32", "file64")

# plugin.json key -> (kind, machine): Mach-O cputype, or PE machine
DESKTOP_KEYS = {
    "macOS-arm64": ("macho", 0x0100000C),
    "macOS-intel64": ("macho", 0x01000007),
    "windows-intel64": ("pe", 0x8664),
    "windows-arm64": ("pe", 0xAA64),
}

EM_ARM, EM_AARCH64 = 40, 183
ET_DYN = 3
SHT_DYNSYM, SHT_DYNAMIC, SHT_GNU_VERNEED = 11, 6, 0x6FFFFFFE
DT_NEEDED = 1


class Report:
    def __init__(self):
        self.errors = 0
        self.warnings = 0

    def ok(self, msg):
        print("OK     " + msg)

    def note(self, msg):
        print("NOTE   " + msg)

    def warn(self, msg):
        self.warnings += 1
        print("WARN   " + msg)

    def error(self, msg):
        self.errors += 1
        print("ERROR  " + msg)


# --------------------------------------------------------------------------------------------
# Helpers
# --------------------------------------------------------------------------------------------
def legal_file_name(s):
    return "".join(ch for ch in s if ch not in ILLEGAL_FILENAME_CHARS)


def expected_folder_name(manufacturer, name):
    return legal_file_name("%s - VST - %s" % (manufacturer, name))


def fourcc_int(uid):
    """plugin.json uid -> 32-bit int (MPC_FOURCC: first char is the most significant byte). None if invalid."""
    if isinstance(uid, bool):
        return None
    if isinstance(uid, int):
        return uid & 0xFFFFFFFF if 0 <= uid <= 0xFFFFFFFF else None
    if isinstance(uid, str):
        if re.fullmatch(r"0[xX][0-9a-fA-F]{1,8}", uid):
            return int(uid, 16)
        if len(uid) == 4 and all(32 <= ord(ch) < 127 for ch in uid):
            v = 0
            for ch in uid:
                v = (v << 8) | ord(ch)
            return v
    return None


def load_json_last_wins(path):
    """json.load that tolerates duplicate keys (the last value wins), as the firmware's own skins have them."""
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f, object_pairs_hook=lambda pairs: dict(pairs))


def version_tuple(text, max_parts):
    parts = text.strip().split(".")
    if not parts or not all(p.isdigit() for p in parts) or len(parts) > max_parts:
        return None
    return tuple(int(p) for p in parts)


# --------------------------------------------------------------------------------------------
# Minimal ELF reader
# --------------------------------------------------------------------------------------------
class ElfError(Exception):
    pass


class Elf:
    def __init__(self, data):
        self.data = data
        if len(data) < 64 or data[:4] != b"\x7fELF":
            raise ElfError("not an ELF file (bad magic); is this really a Linux shared object?")
        self.cls = data[4]              # 1 = ELFCLASS32, 2 = ELFCLASS64
        self.little = data[5] == 1
        if self.cls not in (1, 2) or data[5] not in (1, 2):
            raise ElfError("unsupported ELF class/endianness")
        self.e = "<" if self.little else ">"
        self.is64 = self.cls == 2
        if self.is64:
            (self.e_type, self.e_machine, _ver, _entry, _phoff, self.e_shoff, _flags, _ehsize, _phentsize,
             _phnum, self.e_shentsize, self.e_shnum, self.e_shstrndx) = struct.unpack_from(self.e + "HHIQQQIHHHHHH", data, 16)
        else:
            (self.e_type, self.e_machine, _ver, _entry, _phoff, self.e_shoff, _flags, _ehsize, _phentsize,
             _phnum, self.e_shentsize, self.e_shnum, self.e_shstrndx) = struct.unpack_from(self.e + "HHIIIIIHHHHHH", data, 16)
        self.sections = self._read_sections()

    def _read_sections(self):
        secs = []
        if self.e_shoff == 0 or self.e_shnum == 0:
            return secs
        fmt = self.e + ("IIQQQQIIQQ" if self.is64 else "IIIIIIIIII")
        for i in range(self.e_shnum):
            off = self.e_shoff + i * self.e_shentsize
            if off + struct.calcsize(fmt) > len(self.data):
                raise ElfError("truncated section header table")
            (name, typ, flags, addr, offset, size, link, info, align, entsize) = struct.unpack_from(fmt, self.data, off)
            secs.append({"name_off": name, "type": typ, "offset": offset, "size": size, "link": link,
                         "info": info, "entsize": entsize, "addr": addr})
        if self.e_shstrndx < len(secs):
            strtab = secs[self.e_shstrndx]
            for s in secs:
                s["name"] = self._cstr(strtab["offset"] + s["name_off"])
        else:
            for s in secs:
                s["name"] = ""
        return secs

    def _cstr(self, off):
        end = self.data.find(b"\0", off)
        if off < 0 or end < 0 or off > len(self.data):
            return ""
        return self.data[off:end].decode("utf-8", "replace")

    def section_by_type(self, typ):
        return [s for s in self.sections if s["type"] == typ]

    def section_bytes(self, s):
        return self.data[s["offset"]:s["offset"] + s["size"]]

    def strtab_of(self, s):
        link = s["link"]
        if link >= len(self.sections):
            raise ElfError("section %r links to a missing string table" % s.get("name"))
        return self.sections[link]["offset"]

    def needed(self):
        out = []
        for s in self.section_by_type(SHT_DYNAMIC):
            strbase = self.strtab_of(s)
            fmt = self.e + ("qQ" if self.is64 else "iI")
            size = struct.calcsize(fmt)
            blob = self.section_bytes(s)
            for off in range(0, len(blob) - size + 1, size):
                tag, val = struct.unpack_from(fmt, blob, off)
                if tag == 0:
                    break
                if tag == DT_NEEDED:
                    out.append(self._cstr(strbase + val))
        return out

    def required_versions(self):
        """Names from .gnu.version_r, e.g. ['GLIBC_2.17', 'GLIBCXX_3.4.21']."""
        names = []
        for s in self.section_by_type(SHT_GNU_VERNEED):
            strbase = self.strtab_of(s)
            base = s["offset"]
            off = base
            for _ in range(s["info"] or 0x10000):
                if off + 16 > len(self.data):
                    break
                vn_version, vn_cnt, vn_file, vn_aux, vn_next = struct.unpack_from(self.e + "HHIII", self.data, off)
                aoff = off + vn_aux
                for _ in range(vn_cnt):
                    if aoff + 16 > len(self.data):
                        break
                    _hash, _flags, _other, vna_name, vna_next = struct.unpack_from(self.e + "IHHII", self.data, aoff)
                    names.append(self._cstr(strbase + vna_name))
                    if vna_next == 0:
                        break
                    aoff += vna_next
                if vn_next == 0:
                    break
                off += vn_next
        return names

    def dynamic_symbols(self):
        """Yield (name, binding, defined) for every .dynsym entry."""
        for s in self.section_by_type(SHT_DYNSYM):
            strbase = self.strtab_of(s)
            blob = self.section_bytes(s)
            if self.is64:
                fmt, size = self.e + "IBBHQQ", 24
            else:
                fmt, size = self.e + "IIIBBH", 16
            for off in range(0, len(blob) - size + 1, size):
                if self.is64:
                    st_name, st_info, _other, st_shndx, _value, _size = struct.unpack_from(fmt, blob, off)
                else:
                    st_name, _value, _size, st_info, _other, st_shndx = struct.unpack_from(fmt, blob, off)
                yield self._cstr(strbase + st_name), st_info >> 4, st_shndx != 0


def check_binary(rep, path, want64, label):
    try:
        with open(path, "rb") as f:
            data = f.read()
        elf = Elf(data)
    except OSError as e:
        rep.error("%s: cannot read %s (%s)" % (label, path, e))
        return
    except ElfError as e:
        rep.error("%s: %s: %s" % (label, path, e))
        return
    except struct.error:
        rep.error("%s: %s: malformed ELF headers" % (label, path))
        return

    want_cls = 2 if want64 else 1
    if elf.cls != want_cls:
        rep.error("%s: %s is a %d-bit ELF but %s must be %d-bit" % (label, path, 64 if elf.is64 else 32, label, 64 if want64 else 32))
    want_machine, want_name = (EM_AARCH64, "AArch64") if want64 else (EM_ARM, "ARM")
    if elf.e_machine != want_machine:
        rep.error("%s: %s is built for machine type %d, expected %s (%d). Check the cross-compiler -target."
                  % (label, path, elf.e_machine, want_name, want_machine))
    if elf.e_type != ET_DYN:
        rep.error("%s: %s is not a shared object (ELF type %d, expected ET_DYN=3). Link with -shared -fPIC." % (label, path, elf.e_type))
    if not elf.sections:
        rep.warn("%s: %s has no section headers; cannot check libraries, GLIBC versions or exports" % (label, path))
        return
    if elf.cls == want_cls and elf.e_machine == want_machine and elf.e_type == ET_DYN:
        rep.ok("%s: %s is a %d-bit %s shared object" % (label, os.path.basename(path), 64 if want64 else 32, want_name))

    try:
        needed = elf.needed()
        versions = elf.required_versions()
        symbols = list(elf.dynamic_symbols())
    except (ElfError, struct.error) as e:
        rep.error("%s: %s: cannot parse dynamic section (%s)" % (label, path, e))
        return

    for lib in needed:
        if lib in ALLOWED_LIBS:
            continue
        if lib in WARN_LIBS:
            rep.warn("%s: dynamic %s: safer to link statically (-static-libstdc++ -static-libgcc); the MPC's copy may differ" % (label, lib.split(".so")[0]))
        else:
            rep.error("%s: needs shared library %s which is not on the MPC. Link it statically or remove the dependency." % (label, lib))
    rep.ok("%s: needed libraries: %s" % (label, ", ".join(needed) if needed else "(none)"))

    glibc = [version_tuple(v[len("GLIBC_"):], 3) for v in versions if v.startswith("GLIBC_")]
    glibc = [g for g in glibc if g]
    if glibc:
        top = max(glibc)
        top_s = ".".join(str(x) for x in top)
        if top > GLIBC_MAX:
            rep.error("%s: requires GLIBC_%s but the MPC firmware ships glibc %s. Build against an older glibc "
                      "(zig -target ...-linux-gnueabihf.2.31 / aarch64-linux-gnu.2.31)." % (label, top_s, ".".join(map(str, GLIBC_MAX))))
        elif top > GLIBC_WARN_ABOVE:
            rep.warn("%s: requires GLIBC_%s; older MPC firmware (glibc %s) will not load it" % (label, top_s, ".".join(map(str, GLIBC_WARN_ABOVE))))
        else:
            rep.ok("%s: max GLIBC requirement %s" % (label, top_s))
    glibcxx = [version_tuple(v[len("GLIBCXX_"):], 3) for v in versions if v.startswith("GLIBCXX_")]
    glibcxx = [g for g in glibcxx if g]
    if glibcxx:
        top = max(glibcxx)
        top_s = ".".join(str(x) for x in top)
        if top > GLIBCXX_MAX:
            rep.error("%s: requires GLIBCXX_%s (max supported %s). Link libstdc++ statically." % (label, top_s, ".".join(map(str, GLIBCXX_MAX))))
        else:
            rep.ok("%s: max GLIBCXX requirement %s" % (label, top_s))

    exported = [n for n, binding, defined in symbols if n == "VSTPluginMain" and defined and binding in (1, 2)]
    if exported:
        rep.ok("%s: exports VSTPluginMain" % label)
    else:
        rep.error("%s: VSTPluginMain is not an exported dynamic symbol. Use MPC_PLUGIN_ENTRY(YourClass) and do not hide it "
                  "(the framework marks it visible; check -fvisibility settings / version script)." % label)


# --------------------------------------------------------------------------------------------
# plugin.json
# --------------------------------------------------------------------------------------------
def check_plugin_json(rep, folder):
    path = os.path.join(folder, "plugin.json")
    if not os.path.isfile(path):
        rep.error("plugin.json missing in %s" % folder)
        return None
    try:
        with open(path, "r", encoding="utf-8") as f:
            pj = json.load(f)
    except ValueError as e:
        rep.error("plugin.json is not valid JSON: %s" % e)
        return None
    if not isinstance(pj, dict):
        rep.error("plugin.json must be a JSON object")
        return None
    missing = [k for k in REQUIRED_PLUGIN_KEYS if k not in pj]
    if missing:
        rep.error("plugin.json is missing required keys: %s" % ", ".join(missing))
    for k in ("name", "manufacturer", "version", "file32", "file64"):
        if k in pj and (not isinstance(pj[k], str) or not pj[k].strip()):
            rep.error('plugin.json "%s" must be a non-empty string' % k)
    if "format" in pj and pj["format"] != "vst2":
        rep.warn('plugin.json "format" should be "vst2", got %s' % json.dumps(pj["format"]))
    if "kind" in pj and pj["kind"] not in ("instrument", "effect"):
        rep.error('plugin.json "kind" must be "instrument" or "effect", got %s' % json.dumps(pj["kind"]))
    for k in ("numInputs", "numOutputs"):
        if k in pj and (not isinstance(pj[k], int) or isinstance(pj[k], bool) or pj[k] < 0):
            rep.error('plugin.json "%s" must be a non-negative integer' % k)
    if isinstance(pj.get("numOutputs"), int) and pj["numOutputs"] == 0:
        rep.error("plugin.json numOutputs is 0; the MPC does not list plugins without audio outputs")
    if "uid" in pj and fourcc_int(pj["uid"]) is None:
        rep.error('plugin.json "uid" must be a 4-character string (e.g. "AcWb"), an integer, or "0x" hex, got %s' % json.dumps(pj["uid"]))
    if "version" in pj and isinstance(pj["version"], str) and version_tuple(pj["version"], 4) is None:
        rep.warn('plugin.json "version" should look like "1.0.0" (digits and dots), got %s' % json.dumps(pj["version"]))
    if not missing:
        rep.ok("plugin.json: %s by %s (%s, uid %s)" % (pj["name"], pj["manufacturer"], pj.get("kind"), pj.get("uid")))
    return pj


def resolve_binary(rep, folder, pj, key):
    rel = pj.get(key)
    if not isinstance(rel, str) or not rel:
        return None
    if os.path.isabs(rel) or rel.startswith(("/", "\\")) or re.match(r"^[A-Za-z]:", rel):
        rep.error('plugin.json "%s" must be a path relative to the plugin folder, got %s' % (key, rel))
        return None
    if ".." in rel.replace("\\", "/").split("/"):
        rep.error('plugin.json "%s" must not contain "..": %s' % (key, rel))
        return None
    full = os.path.normpath(os.path.join(folder, rel.replace("\\", "/")))
    root = os.path.normpath(folder)
    if os.path.commonpath([root, full]) != root:
        rep.error('plugin.json "%s" points outside the plugin folder: %s' % (key, rel))
        return None
    if not os.path.isfile(full):
        rep.error('plugin.json "%s" = %s does not exist in the plugin folder' % (key, rel))
        return None
    return full


# --------------------------------------------------------------------------------------------
# params.json vs plugin.json
# --------------------------------------------------------------------------------------------
def check_params(rep, params_path, pj):
    try:
        with open(params_path, "r", encoding="utf-8") as f:
            params = json.load(f)
    except (OSError, ValueError) as e:
        rep.error("cannot read params.json (%s): %s" % (params_path, e))
        return None
    if not isinstance(params, dict) or not isinstance(params.get("params"), list):
        rep.error("params.json has no \"params\" array")
        return None
    if pj is None:
        return params
    bin_uid = params.get("uidInt")
    if bin_uid is None and isinstance(params.get("uid"), str):
        bin_uid = fourcc_int(params["uid"])
    want_uid = fourcc_int(pj.get("uid"))
    if bin_uid is not None and want_uid is not None:
        if bin_uid != want_uid:
            rep.error('uid mismatch: plugin.json says %s (0x%08x) but the binary reports %s (0x%08x). '
                      'Make PluginInfo.uniqueId = MPC_FOURCC(...) match plugin.json "uid".'
                      % (json.dumps(pj.get("uid")), want_uid, json.dumps(params.get("uid")), bin_uid))
        else:
            rep.ok("uid matches the binary (%s)" % pj.get("uid"))
    for pkey, bkey in (("name", "name"), ("manufacturer", "vendor")):
        if pkey in pj and bkey in params:
            if pj[pkey] != params[bkey]:
                rep.error('%s mismatch: plugin.json "%s" = %s but the binary reports %s. The MPC finds skins by these strings; '
                          'make PluginInfo.%s and plugin.json agree exactly.' % (pkey, pkey, json.dumps(pj[pkey]), json.dumps(params[bkey]), bkey))
            else:
                rep.ok("%s matches the binary (%s)" % (pkey, pj[pkey]))
    if "kind" in pj and "isInstrument" in params:
        want = pj["kind"] == "instrument"
        if bool(params["isInstrument"]) != want:
            rep.error('kind mismatch: plugin.json kind "%s" but the binary reports isInstrument=%s'
                      % (pj["kind"], json.dumps(bool(params["isInstrument"]))))
        else:
            rep.ok("kind matches the binary (%s)" % pj["kind"])
    for k in ("numInputs", "numOutputs"):
        if k in pj and k in params:
            if pj[k] != params[k]:
                rep.error("%s mismatch: plugin.json says %s but the binary reports %s" % (k, pj[k], params[k]))
            else:
                rep.ok("%s matches the binary (%s)" % (k, pj[k]))
    check_mpe(rep, pj, params)
    return params


MPE_PARAM_NAMES = ("MPE Parameter Lock", "MPE On", "MPE Zone", "MPE Channels", "MPE Bend Range",
                   "MPE Perf Param Lock", "MPE Press On", "MPE Slide On")


def check_mpe(rep, pj, params):
    """MPE (docs/mpe.md): plugin.json "supportsMPE" agrees with the binary, which has the standard MPE parameters."""
    mpe = params.get("mpe")
    if not isinstance(mpe, bool):
        return
    says = pj.get("supportsMPE", False)
    if "supportsMPE" in pj and not isinstance(says, bool):
        rep.error('plugin.json "supportsMPE" must be true or false, got %s' % json.dumps(says))
        return
    if says != mpe:
        rep.error('plugin.json "supportsMPE" is %s but the plugin %s enableMpe(). Rebuild with tools/build.py, which sets it '
                  'from the code.' % (json.dumps(says), "calls" if mpe else "does not call"))
    elif mpe:
        rep.ok('supportsMPE matches the binary (the MPC shows its MPE badge and can set the MPE zone and bend range)')
    if not mpe:
        return
    if pj.get("kind") == "effect" or params.get("isInstrument") is False:
        rep.error("MPE is for instruments: effects get no MIDI on the MPC. Remove enableMpe().")
    names = [p.get("name") for p in params.get("params", []) if isinstance(p, dict)]
    missing = [n for n in MPE_PARAM_NAMES if n not in names]
    if missing:
        rep.error("the plugin answers the MPC's MPE settings query but lacks the standard MPE parameters %s; "
                  "use enableMpe() instead of declaring them by hand" % ", ".join('"%s"' % n for n in missing))
    elif names and names[0] in MPE_PARAM_NAMES:
        rep.error('parameter 0 is "%s", but the MPC nudges parameter 0 on every load. Declare a master volume first and '
                  'call enableMpe() at the end of the constructor.' % names[0])


# --------------------------------------------------------------------------------------------
# MPC Sample Knob FX (plugin.json "shortName", "knobs", "shiftKnobs"; see docs/knob-fx.md)
# --------------------------------------------------------------------------------------------
KNOBS_PER_STATE = 3
SHORT_NAME_MAX = 12
KNOB_LABEL_WARN = 8


def check_knob_fx(rep, pj, params):
    """params is the parsed params.json, or None when it is not available."""
    if pj is None:
        return
    is_effect = pj.get("kind") == "effect"
    keys = [k for k in ("shortName", "knobs", "shiftKnobs") if k in pj]
    if not is_effect:
        if keys:
            rep.warn("plugin.json %s: only effects are loaded as Knob FX on the MPC Sample, which does not load "
                     "instruments; these keys are ignored" % ", ".join('"%s"' % k for k in keys))
        return

    if "shortName" in pj:
        short = pj["shortName"]
        if not isinstance(short, str) or not short.strip():
            rep.error('plugin.json "shortName" must be a non-empty string')
        elif len(short) > SHORT_NAME_MAX:
            rep.warn('plugin.json "shortName" %s is %d characters; the MPC Sample shows it uncut where there is '
                     'room for about %d' % (json.dumps(short), len(short), SHORT_NAME_MAX))

    if "knobs" not in pj and "shiftKnobs" not in pj:
        rep.warn('plugin.json has no "knobs" or "shiftKnobs": on the MPC Sample the Knob FX knobs will control '
                 'parameters 0-5 labelled "Param 1".."Param 6". Map the 6 most useful parameters (docs/knob-fx.md)')
        return

    plist = params.get("params") if isinstance(params, dict) else None
    if not isinstance(plist, list):
        plist = None
        rep.warn("params.json not available; Knob FX parameter indices not checked against the binary")

    seen = {}
    any_shift = False
    for key, state in (("knobs", ""), ("shiftKnobs", "SHIFT ")):
        if key not in pj:
            continue
        knobs = pj[key]
        if not isinstance(knobs, list):
            rep.error('plugin.json "%s" must be an array of up to %d objects' % (key, KNOBS_PER_STATE))
            continue
        if len(knobs) > KNOBS_PER_STATE:
            rep.error('plugin.json "%s" has %d entries; the MPC Sample has %d knobs and ignores the rest'
                      % (key, len(knobs), KNOBS_PER_STATE))
        for i, entry in enumerate(knobs[:KNOBS_PER_STATE]):
            where = '%sknob %d (%s[%d])' % (state, i + 1, key, i)
            if not isinstance(entry, dict):
                rep.error('%s must be an object such as {"parameter": 0, "label": "Drive"}, got %s'
                          % (where, json.dumps(entry)))
                continue
            unknown = sorted(set(entry) - {"parameter", "label"})
            if unknown:
                rep.warn("%s has unknown key%s %s; only \"parameter\" and \"label\" are read"
                         % (where, "" if len(unknown) == 1 else "s", ", ".join(json.dumps(k) for k in unknown)))
            label = entry.get("label")
            if label is not None and not isinstance(label, str):
                rep.error("%s label must be a string, got %s" % (where, json.dumps(label)))
                label = None
            if "parameter" not in entry:
                if label:
                    rep.warn("%s has a label but no parameter, so it is unassigned and the label is not shown" % where)
                else:
                    rep.ok("%s: unassigned" % where)
                continue
            index = entry["parameter"]
            if isinstance(index, bool) or not isinstance(index, int) or index < 0:
                rep.error('%s "parameter" must be a whole number >= 0 (0-based parameter index), got %s; '
                          'the MPC Sample leaves the knob unassigned' % (where, json.dumps(index)))
                continue
            if key == "shiftKnobs":
                any_shift = True
            if index in seen:
                rep.warn("%s controls parameter %d, which %s also controls" % (where, index, seen[index]))
            seen.setdefault(index, where)
            if not label:
                rep.warn('%s has no label: the MPC Sample shows "Param %d", not the parameter\'s name' % (where, index + 1))
            elif len(label) > KNOB_LABEL_WARN:
                rep.warn("%s label %s is %d characters; three knobs share a 320-pixel screen, keep labels to about %d"
                         % (where, json.dumps(label), len(label), KNOB_LABEL_WARN))
            if plist is None:
                rep.ok("%s -> parameter %d %s" % (where, index, json.dumps(label or "Param %d" % (index + 1))))
                continue
            if index >= len(plist):
                rep.error("%s -> parameter %d, but the plugin has %d parameters (0-%d); the knob would be unassigned"
                          % (where, index, len(plist), len(plist) - 1))
                continue
            p = plist[index] if isinstance(plist[index], dict) else {}
            rep.ok('%s -> [%d] %s, label %s, value "%s"'
                   % (where, index, json.dumps(p.get("name", "")), json.dumps(label or "Param %d" % (index + 1)),
                      p.get("display", "")))
    if "shiftKnobs" in pj and not any_shift:
        rep.ok("no SHIFT knobs assigned (the MPC Sample hides its SHIFT indicator)")


# --------------------------------------------------------------------------------------------
# Plugin Skins
# --------------------------------------------------------------------------------------------
PARAM_HANDLE_RE = re.compile(r"(?:^|/)Parameter (\d+)$")


def walk(value, path=""):
    """Yield (path, value) for every node in a parsed JSON tree."""
    yield path, value
    if isinstance(value, dict):
        for k, v in value.items():
            for item in walk(v, path + "/" + str(k)):
                yield item
    elif isinstance(value, list):
        for i, v in enumerate(value):
            for item in walk(v, path + "[%d]" % i):
                yield item


def parse_box(text):
    try:
        x, y, w, h = [float(v) for v in str(text).split()]
        return (x, y, x + w, y + h)
    except ValueError:
        return None


def check_qlink_rects(rep, tabs):
    """Each tab's Q-Link group rectangles (qlinkBoundsData) must enclose the controls of their group cleanly: none may
    cut through a control, run off the 1280 x 628 tab area, or sit unevenly around what it encloses."""
    problems = 0
    for ti, tab in enumerate(tabs):
        if not isinstance(tab, dict):
            continue
        rects = [parse_box(r) for r in tab.get("qlinkBoundsData") or []]
        comp = tab.get("componentDefinition")
        children = comp.get("componentsData") if isinstance(comp, dict) else None
        if not rects or not isinstance(children, list):
            continue
        name = tab.get("tabName", "tab %d" % (ti + 1))
        boxes = []
        for ch in children:
            try:
                b = ch["bounds"]
                if b.get("boundsType", "Absolute") != "Absolute":
                    continue
                box = parse_box(b["bounds"])
                label = ch["componentData"]["name"]
                data = ch["componentData"].get("data") or {}
            except (KeyError, TypeError, AttributeError):
                continue
            if isinstance(data, dict) and data.get("onImage") == data.get("offImage") == "hit_area.png":
                continue        # an invisible tap area (draws nothing, so a rectangle cannot be seen to cut it)
            if box and (box[2] - box[0]) * (box[3] - box[1]) < 0.5 * 1280 * 628:   # not a full-tab background image
                boxes.append((label, box))
        for ri, r in enumerate(rects):
            if r is None:
                continue
            if r[0] < 0 or r[1] < 0 or r[2] > 1280 or r[3] > 628:
                rep.warn('Tab "%s": Q-Link rectangle %d runs off the 1280 x 628 tab area' % (name, ri + 1))
                problems += 1
            inside = []
            for label, b in boxes:
                ix, iy = min(r[2], b[2]) - max(r[0], b[0]), min(r[3], b[3]) - max(r[1], b[1])
                if ix <= 0 or iy <= 0:
                    continue
                if b[0] >= r[0] and b[1] >= r[1] and b[2] <= r[2] and b[3] <= r[3]:
                    inside.append(b)
                else:
                    rep.warn('Tab "%s": Q-Link rectangle %d cuts through the control "%s" (it overlaps it but does not enclose it). '
                             'Make the rectangle enclose the whole group, or move the control.' % (name, ri + 1, label))
                    problems += 1
            if inside:
                gaps = (min(b[0] for b in inside) - r[0], min(b[1] for b in inside) - r[1],
                        r[2] - max(b[2] for b in inside), r[3] - max(b[3] for b in inside))
                if max(gaps[0], gaps[2]) - min(gaps[0], gaps[2]) > 12 or max(gaps[1], gaps[3]) - min(gaps[1], gaps[3]) > 12:
                    rep.warn('Tab "%s": Q-Link rectangle %d sits unevenly around its controls (gaps left %d, top %d, right %d, bottom %d px); '
                             'give it the same gap on every side' % ((name, ri + 1) + tuple(int(g) for g in gaps)))
                    problems += 1
    if not problems:
        rep.ok("TUI.json: Q-Link group rectangles enclose their controls evenly")


def check_skins(rep, skins_dir, nparams):
    tui_path = os.path.join(skins_dir, "TUI.json")
    q_path = os.path.join(skins_dir, "Q-Links.json")
    tabs_in_tui = None
    if not os.path.isfile(tui_path):
        rep.error("Plugin Skins/TUI.json missing (a Plugin Skins folder needs TUI.json and Q-Links.json)")
    else:
        try:
            tui = load_json_last_wins(tui_path)
        except ValueError as e:
            rep.error("Plugin Skins/TUI.json is not valid JSON: %s" % e)
            tui = None
        if isinstance(tui, dict):
            page = tui.get("pageData")
            if not isinstance(page, dict):
                rep.error('TUI.json: top level must be {"pageData": {...}}')
            else:
                if page.get("version") != 1:
                    rep.error("TUI.json: pageData.version must be 1, got %s" % json.dumps(page.get("version")))
                tabs = page.get("tabs")
                if not isinstance(tabs, list) or not tabs:
                    rep.error("TUI.json: pageData.tabs must be a non-empty array")
                else:
                    tabs_in_tui = len(tabs)
                    check_qlink_rects(rep, tabs)
                    check_bindings(rep, "TUI.json", page)
                    check_text_styles(rep, "TUI.json", tui)
                    check_text_over_buttons(rep, "TUI.json", page, "touch")
                    check_imageless_buttons(rep, "TUI.json", page)
                    check_design_rules(rep, "TUI.json", page, "touch")
                    check_desktop_image_sizes(rep, "TUI.json", page, skins_dir, "touch")
                    check_pictures(rep, "TUI.json", page, skins_dir, "touch")
                    if len(tabs) > MAX_TABS:
                        rep.error("TUI.json: %d tabs; at most %d are supported" % (len(tabs), MAX_TABS))
                    seen = {}
                    for i, t in enumerate(tabs):
                        if not isinstance(t, dict):
                            rep.error("TUI.json: tabs[%d] is not an object" % i)
                            continue
                        key = (t.get("fnKeyIndex"), t.get("fnKeySubIndex", 0))
                        if key in seen:
                            rep.error("TUI.json: tabs[%d] and tabs[%d] both use fnKeyIndex %s / fnKeySubIndex %s"
                                      % (seen[key], i, key[0], key[1]))
                        seen[key] = i
                        if not isinstance(t.get("tabName"), str):
                            rep.warn("TUI.json: tabs[%d] has no tabName" % i)
                # Every "Parameter N" handle in range, and every image referenced present.
                bad = []
                images = set()
                for path, v in walk(tui):
                    if isinstance(v, str):
                        m = PARAM_HANDLE_RE.search(v)
                        if m and nparams is not None and int(m.group(1)) >= nparams:
                            bad.append((path, v))
                        if path.endswith(("/filmStrip", "/image", "/onImage", "/offImage")) and v and v != "Invalid":
                            images.add(v)
                if bad:
                    for path, v in bad[:10]:
                        rep.error('TUI.json: "%s" at %s refers to a parameter the plugin does not have (it has %d: indices 0..%d)'
                                  % (v, path, nparams, nparams - 1))
                    if len(bad) > 10:
                        rep.error("TUI.json: ... and %d more out-of-range parameter handles" % (len(bad) - 10))
                elif nparams is not None:
                    rep.ok("TUI.json: all parameter handles are within 0..%d" % (nparams - 1))
                for img in sorted(images):
                    if os.path.isfile(os.path.join(skins_dir, img)):
                        rep.ok("TUI.json: image %s present" % img)
                    else:
                        rep.error("TUI.json: references image %s which is not in Plugin Skins/" % img)
                if tabs_in_tui:
                    rep.ok("TUI.json: %d tab%s" % (tabs_in_tui, "" if tabs_in_tui == 1 else "s"))
    if not os.path.isfile(q_path):
        rep.error("Plugin Skins/Q-Links.json missing")
    else:
        try:
            q = load_json_last_wins(q_path)
        except ValueError as e:
            rep.error("Plugin Skins/Q-Links.json is not valid JSON: %s" % e)
            q = None
        if isinstance(q, dict):
            if q.get("version") != 4:
                rep.error("Q-Links.json: version must be 4, got %s" % json.dumps(q.get("version")))
            screen = q.get("Screen Mode Q-Links")
            entries = screen.get("map") if isinstance(screen, dict) else None
            if not isinstance(entries, list):
                rep.error('Q-Links.json: "Screen Mode Q-Links".map must be an array')
                entries = []
            if tabs_in_tui is not None and len(entries) != tabs_in_tui:
                rep.warn("Q-Links.json has %d tab entries but TUI.json has %d tabs" % (len(entries), tabs_in_tui))
            bad = 0

            def check_qmap(qmap, where):
                nonlocal bad
                if not isinstance(qmap, dict):
                    rep.error("Q-Links.json: %s is not an object" % where)
                    bad += 1
                    return
                for k, v in qmap.items():
                    if not isinstance(v, int) or isinstance(v, bool) or v < -1 or (nparams is not None and v >= nparams):
                        rep.error("Q-Links.json: %s %s = %s is not -1 or a valid parameter index%s"
                                  % (where, k, json.dumps(v), (" (0..%d)" % (nparams - 1)) if nparams else ""))
                        bad += 1

            for i, e in enumerate(entries):
                if not isinstance(e, dict):
                    rep.error("Q-Links.json: map[%d] is not an object" % i)
                    bad += 1
                    continue
                check_qmap(e.get("Q-Links"), "Tab %s" % e.get("Tab", i + 1))
            if "Program Mode Q-Links" in q:
                check_qmap(q["Program Mode Q-Links"], "Program Mode")
            if not bad:
                rep.ok("Q-Links.json: %d tab map%s, all values in range" % (len(entries), "" if len(entries) == 1 else "s"))


# --------------------------------------------------------------------------------------------
# Desktop GUI layouts (GUI.json, GUI-Popout.json, GUI-ProgramEdit.json): docs/desktop-gui.md
# --------------------------------------------------------------------------------------------
GUI_FILE_RE = re.compile(r"^GUI(-Popout|-ProgramEdit)?( - .+)?\.json$")
IMAGE_KEYS = ("/filmStrip", "/image", "/onImage", "/offImage")


def load_component_defs(path, seen=None):
    """Names defined by a component-definitions object in the file at path, following importFiles
    (relative to each file's folder). Returns (names, missing_imports, images) where images are
    (image path, folder it is relative to)."""
    seen = set() if seen is None else seen
    names, missing, images = set(), [], []
    real = os.path.realpath(path)
    if real in seen:
        return names, missing, images
    seen.add(real)
    try:
        data = load_json_last_wins(path)
    except (OSError, ValueError):
        return names, [path], images
    defs = data.get("pageData", {}).get("componentDefinitions") if "pageData" in data else data
    if not isinstance(defs, dict):
        return names, missing, images
    folder = os.path.dirname(path)
    for entry in defs.get("localComponentDefinitions") or []:
        if isinstance(entry, dict) and isinstance(entry.get("key"), str):
            names.add(entry["key"])
    for p, v in walk(defs.get("localComponentDefinitions")):
        if isinstance(v, str) and v and v != "Invalid" and p.endswith(IMAGE_KEYS):
            images.append((v, folder))
    for imp in defs.get("importFiles") or []:
        if not isinstance(imp, str):
            continue
        full = os.path.normpath(os.path.join(folder, imp))
        if not os.path.isfile(full):
            missing.append(imp)
            continue
        n, m, im = load_component_defs(full, seen)
        names |= n
        missing += m
        images += im
    return names, missing, images


def remap_of(entry):
    """{handle: target} of an entry's handle remapping."""
    try:
        return {m["key"]: m["value"] for m in entry["handle remapping"]["map"]}
    except (KeyError, TypeError):
        return {}


FONT_STYLES = ("Black", "Bold", "BoldItalic", "Italic", "Light", "LightItalic", "Regular", "Medium", "SemiBold",
               "SemiBoldItalic", "Thin", "ThinItalic", "Book", "BookItalic")


def check_text_styles(rep, fname, data):
    """Every textStyle (Labels, combo boxes, knobs with text) must have the keys the MPC's loader reads. The loader
    stops at the first missing key and throws away the whole file, so one bad font blanks every page of the skin
    (a touch UI on the MPC, or a desktop window, that is just an empty box). Duplicate keys hide this: a font written
    with two "style" keys and no "name" parses here (last key wins) but has no name on the MPC."""
    def text_styles(value, where):
        # (readable location, textStyle) pairs; the location names the component definition or tab and the
        # control, e.g. "vslider > name" or "tab VCO > Cutoff seg 0".
        if isinstance(value, dict):
            if isinstance(value.get("key"), str) and "value" in value:
                where = value["key"]
            elif isinstance(value.get("tabName"), str):
                where = "tab " + value["tabName"]
            cd = value.get("componentData")
            if isinstance(cd, dict) and isinstance(cd.get("name"), str):
                where = "%s > %s" % (where, cd["name"]) if where else cd["name"]
            for k, v in value.items():
                if k == "textStyle":
                    yield where, v
                else:
                    for item in text_styles(v, where):
                        yield item
        elif isinstance(value, list):
            for v in value:
                for item in text_styles(v, where):
                    yield item

    problems = []
    count = 0
    for path, v in text_styles(data, ""):
        path = path or "a label"
        if not isinstance(v, dict):
            problems.append("%s: textStyle is not an object" % path)
            continue
        count += 1
        for key in ("version", "font", "colour", "justification", "case"):
            if key not in v:
                problems.append('%s: textStyle has no "%s"' % (path, key))
        font = v.get("font")
        if "font" in v and not isinstance(font, dict):
            problems.append("%s: font is not an object" % path)
            continue
        if not isinstance(font, dict):
            continue
        if "version" not in font:
            problems.append('%s: font has no "version"' % path)
        name = font.get("name")
        if not isinstance(name, str) or not name:
            problems.append('%s: font has no "name" (e.g. "Titillium Web")' % path)
        style = font.get("style")
        if not isinstance(style, str):
            problems.append('%s: font has no "style" (e.g. "Regular")' % path)
        elif style not in FONT_STYLES:
            rep.warn('%s: %s: font style "%s" is not one the MPC knows (%s); it will draw in another style'
                     % (fname, path, style, ", ".join(FONT_STYLES)))
        height = font.get("height")
        if not isinstance(height, (int, float)) or isinstance(height, bool) or height < 0:
            problems.append('%s: font has no "height" (a number of pixels, e.g. 26.0)' % path)
    for msg in problems[:10]:
        rep.error("%s: %s; the MPC will not load this file at all (every page is blank)" % (fname, msg))
    if len(problems) > 10:
        rep.error("%s: ... and %d more text style problems" % (fname, len(problems) - 10))
    if count and not problems:
        rep.ok("%s: %d text style%s complete (font name, style, height)" % (fname, count, "" if count == 1 else "s"))


def check_bindings(rep, fname, page):
    """Mistakes that leave a skin's controls blank without any error from the MPC:
    - a Label draws its text only while its handle is valid, even a "Text" label, so a heading bound to "Invalid",
      or left on "Data" at the root of a tab (where "Data" is no parameter), shows nothing;
    - a GuiComboBox (or a GuiButton radio group) only lists choices for a parameter that has replacementStrings
      in the same file, because a VST2 parameter has no steps of its own."""
    defs = {}
    for e in (page.get("componentDefinitions") or {}).get("localComponentDefinitions") or []:
        if isinstance(e, dict) and isinstance(e.get("value"), dict):
            defs[e.get("key")] = e["value"]
    roots = []
    for t in page.get("tabs") or []:
        if isinstance(t, dict):
            if isinstance(t.get("componentDefinition"), dict):
                roots.append(t["componentDefinition"])
            elif t.get("componentName") in defs:
                roots.append(defs[t["componentName"]])
    replaced = {r.get("key") for r in page.get("replacementStrings") or [] if isinstance(r, dict)}

    def children(comp):
        return [c for c in (comp.get("componentsData") or []) if isinstance(c, dict)] if isinstance(comp, dict) else []

    def needs_steps(type_, data, seen=()):
        """True when this component (or one inside it, bound to "Data") is a combo box or radio group."""
        if type_ == "GuiComboBox" or (type_ == "GuiButton" and isinstance(data, dict) and data.get("numButtonsInGroup", 1) > 1):
            return True
        if type_ in defs and type_ not in seen:
            for c in children(defs[type_]):
                cd = c.get("componentData") or {}
                inner = cd.get("data") if isinstance(cd.get("data"), dict) else {}
                if inner.get("handleName") == "Data" and remap_of(c).get("Data", "Data") == "Data" \
                        and needs_steps(cd.get("type"), inner, seen + (type_,)):
                    return True
        return False

    blank, unstepped = [], set()
    root_ids = {id(r) for r in roots}
    unique = {id(c): c for c in list(defs.values()) + roots}
    for comp in unique.values():
        for c in children(comp):
            cd = c.get("componentData") or {}
            data = cd.get("data") if isinstance(cd.get("data"), dict) else {}
            handle = remap_of(c).get(data.get("handleName"), data.get("handleName"))
            if cd.get("type") == "Label" and data.get("type") == "Text" and \
                    (handle == "Invalid" or (handle == "Data" and id(comp) in root_ids)):
                blank.append(data.get("text", cd.get("name")))
            if isinstance(handle, str) and handle.startswith("Parameter ") and handle not in replaced \
                    and needs_steps(cd.get("type"), data):
                unstepped.add(handle)
    if blank:
        rep.warn('%s: text label%s %s will be blank: a Label draws nothing while its handle is invalid. Remap its "Data" '
                 'to "Parameter 0" (docs/ui-reference.md 6.3)' % (fname, "" if len(blank) == 1 else "s",
                                                                 ", ".join('"%s"' % b for b in blank[:6])))
    for h in sorted(unstepped):
        rep.warn('%s: a drop-down or radio button is bound to "%s", which has no replacementStrings entry in this file, '
                 'so it lists no choices. Add {"key": "%s", "value": [<choice names>]} (copy it from TUI.json)'
                 % (fname, h, h))


def check_selectors(rep, fname, data):
    """Tabs and detail panels switch on UI-only selectors (Local/<n>/<id>). Mistakes leave a panel that can never
    be shown, or shown at the wrong time, without any error from the MPC."""
    sizes, controlled, gates = {}, set(), []
    for _p, v in walk(data):
        if not isinstance(v, str):
            continue
        for n, ident in re.findall(r"Local/(\d+)/([^\"/\],]+)", v):
            sizes.setdefault(ident, set()).add(int(n))
        m = re.fullmatch(r"Local/(\d+)/(.+)", v)
        if m:
            controlled.add(m.group(2))          # bound directly: a tab button, a "..." toggle
        for i, k, n, ident in re.findall(r"(?:Indexed|Ranged)Enabling/(\d+)/(?:\d+/)?(\d+)/Local/(\d+)/([^\"/\],]+)", v):
            gates.append((int(i), int(k), int(n), ident))
    for ident, ns in sorted(sizes.items()):
        if len(ns) > 1:
            rep.warn('%s: selector "%s" is declared with different sizes (%s); use one Local/<n>/%s everywhere'
                     % (fname, ident, ", ".join(str(n) for n in sorted(ns)), ident))
    for i, k, n, ident in gates:
        if ident not in controlled:
            rep.warn('%s: content is shown on selector "%s", but no button sets it (bind a tab or "..." button to '
                     'Local/%d/%s), so it is stuck on its first state' % (fname, ident, n, ident))
            controlled.add(ident)               # say it once
        elif k != n or i >= n:
            rep.warn('%s: "IndexedEnabling/%d/%d/Local/%d/%s": the step count must equal the selector size (%d) '
                     'and the state must be below it' % (fname, i, k, n, ident, n))


CONTROL_TYPES = {"GuiKnob", "Knob", "Slider", "GuiButton", "Button", "GuiComboBox", "ComboBox", "EditNumberSlider",
                 "XYPad", "Envelope"}


def check_covered_controls(rep, fname, page):
    """A component (a group: anything defined in componentDefinitions) takes every mouse press inside its
    rectangle, even where it draws nothing, unless its definition has "ignoreMousePresses": true. So a group placed
    after a control in the same componentsData, whose rectangle overlaps that control, makes it dead: a tab button
    or "..." button under its own content group never switches. Groups that are never visible at the same time as the
    control (other states of the same selector) are skipped. Absolute bounds only."""
    defs = {}
    for e in (page.get("componentDefinitions") or {}).get("localComponentDefinitions") or []:
        if isinstance(e, dict) and isinstance(e.get("value"), dict):
            defs[e.get("key")] = e["value"]

    def rect(entry):
        b = entry.get("bounds") or {}
        if b.get("boundsType", "Absolute") != "Absolute":
            return None
        box = parse_box(b.get("bounds"))        # (x0, y0, x1, y1)
        return None if box is None else (box[0], box[1], box[2] - box[0], box[3] - box[1])

    def states(entry):
        """{selector: state} this entry is shown for (IndexedEnabling/<state>/<n>/Local/<n>/<id>)."""
        out = {}
        for h in (entry.get("bounds") or {}).get("additionalInvalidatingHandles") or []:
            m = re.fullmatch(r"IndexedEnabling/(\d+)/\d+/Local/\d+/(.+)", h) if isinstance(h, str) else None
            if m:
                out[m.group(2)] = int(m.group(1))
        return out

    def controls(type_, x, y, seen=()):
        """(name, x, y, w, h) of every control inside a component, in its parent's coordinates."""
        out = []
        for c in (defs.get(type_) or {}).get("componentsData") or []:
            if not isinstance(c, dict):
                continue
            r = rect(c)
            t = (c.get("componentData") or {}).get("type")
            if r is None:
                continue
            if t in CONTROL_TYPES:
                out.append(((c.get("componentData") or {}).get("name") or t, x + r[0], y + r[1], r[2], r[3]))
            elif t in defs and t not in seen:
                out += controls(t, x + r[0], y + r[1], seen + (t,))
        return out

    found = []
    for comp_name, comp in defs.items():
        entries = [c for c in comp.get("componentsData") or [] if isinstance(c, dict)]
        boxes = [b for b in (rect(c) for c in entries) if b]
        extent = (max([b[0] + b[2] for b in boxes] or [0]), max([b[1] + b[3] for b in boxes] or [0]))

        def modal(entry, r):
            """A pop-up: a group shown for a selector state that covers (nearly) the whole component. Covering the
            controls under it is its purpose (gui_builder.mpe_popup())."""
            return bool(states(entry)) and extent[0] > 0 and extent[1] > 0 and \
                max(0.0, min(r[0] + r[2], extent[0]) - max(r[0], 0)) * max(0.0, min(r[1] + r[3], extent[1]) - max(r[1], 0)) \
                >= 0.9 * extent[0] * extent[1]
        for i, e in enumerate(entries):
            r = rect(e)
            t = (e.get("componentData") or {}).get("type")
            if r is None:
                continue
            mine = ([((e.get("componentData") or {}).get("name") or t, r[0], r[1], r[2], r[3])] if t in CONTROL_TYPES
                    else controls(t, r[0], r[1], (t,)) if t in defs else [])
            if not mine:
                continue
            s1 = states(e)
            for later in entries[i + 1:]:
                lt = (later.get("componentData") or {}).get("type")
                lr = rect(later)
                if lt not in defs or lr is None or (defs[lt] or {}).get("ignoreMousePresses") or modal(later, lr):
                    continue
                s2 = states(later)
                if any(k in s2 and s2[k] != v for k, v in s1.items()):
                    continue                # never shown together
                for name, cx, cy, cw, ch in mine:
                    if min(cx + cw, lr[0] + lr[2]) - max(cx, lr[0]) > 4 and \
                            min(cy + ch, lr[1] + lr[3]) - max(cy, lr[1]) > 4:
                        found.append((comp_name, name, (later.get("componentData") or {}).get("name") or lt))
    if not found:
        return
    by_control = {}
    for comp_name, name, group in found:
        by_control.setdefault((comp_name, name), set()).add(group)
    items = sorted(by_control.items())
    lines = ['"%s" (under %s)' % (name, ", ".join('"%s"' % g for g in sorted(groups)))
             for (_c, name), groups in items[:8]]
    rep.warn('%s: %d control%s cannot be clicked on the desktop: a group placed after each one covers it and takes its '
             'mouse presses: %s%s. Start each group clear of the controls before it (content below its tab strip), '
             'place the controls after the group, or give the group\'s definition "ignoreMousePresses": true '
             '(docs/desktop-gui.md 2.3)'
             % (fname, len(items), "" if len(items) == 1 else "s", "; ".join(lines),
                "; and %d more" % (len(items) - 8) if len(items) > 8 else ""))


def _component_lists(value):
    """Every componentsData list in a skin file (definitions and tabs)."""
    out = []
    if isinstance(value, dict):
        if isinstance(value.get("componentsData"), list):
            out.append(value["componentsData"])
        for v in value.values():
            out += _component_lists(v)
    elif isinstance(value, list):
        for v in value:
            out += _component_lists(v)
    return out


def _entry_box(entry):
    b = entry.get("bounds") if isinstance(entry, dict) else None
    if not isinstance(b, dict) or b.get("boundsType", "Absolute") != "Absolute":
        return None
    box = parse_box(b.get("bounds"))
    return None if box is None else (box[0], box[1], box[2] - box[0], box[3] - box[1])


def _shown_states(entry):
    """{handle: state} from "IndexedEnabling/<state>/<n>/<handle>": the entry is shown only at those states."""
    out = {}
    for h in (entry.get("bounds") or {}).get("additionalInvalidatingHandles") or []:
        m = re.fullmatch(r"IndexedEnabling/(\d+)/\d+/(.+)", h) if isinstance(h, str) else None
        if m:
            out[m.group(2)] = int(m.group(1))
    return out


def _buttons_inside(defs, type_, x, y, seen=()):
    """(name, (x, y, w, h)) of every Button / GuiButton inside a component definition, in its parent's coordinates."""
    out = []
    for c in (defs.get(type_) or {}).get("componentsData") or []:
        if not isinstance(c, dict):
            continue
        r, t = _entry_box(c), (c.get("componentData") or {}).get("type")
        if r is None:
            continue
        if t in ("Button", "GuiButton"):
            out.append(((c.get("componentData") or {}).get("name") or t, (x + r[0], y + r[1], r[2], r[3])))
        elif t in defs and t not in seen:
            out += _buttons_inside(defs, t, x + r[0], y + r[1], seen + (t,))
    return out


MIN_TOUCH_TEXT = 22          # px on the MPC's screen: the smallest text readable at arm's length (docs/ui-design.md)
MIN_DESKTOP_TEXT = 16        # px on the computer's screen at 100 %: 12 pt, still readable scaled to 80 %
MIN_TOUCH_TARGET = 48        # px: the smallest control a finger can hit reliably; 64 is the comfortable size
TOUCH_TARGET_TYPES = ("Button", "Knob", "Slider", "XYPad")


def check_design_rules(rep, fname, page, device):
    """The design rules of docs/ui-design.md that a file can show: text that is too small to read, and (touch)
    controls too small to hit. Warnings: the file works, it is just hard to use."""
    scale = 1.0
    if device == "desktop":
        scales = [t.get("scale") for t in page.get("tabs") or [] if isinstance(t, dict)]
        scales = [float(v) for v in scales if isinstance(v, (int, float)) and not isinstance(v, bool) and v > 0]
        scale = min(scales) if scales else 1.0
    floor = MIN_TOUCH_TEXT if device == "touch" else MIN_DESKTOP_TEXT
    small = {}

    def walk_text(value):
        if isinstance(value, dict):
            ts = value.get("textStyle")
            if isinstance(ts, dict) and isinstance(ts.get("font"), dict):
                h = ts["font"].get("height")
                if isinstance(h, (int, float)) and not isinstance(h, bool) and 0 < h * scale < floor - 0.01:
                    small[h] = small.get(h, 0) + 1
            for v in value.values():
                walk_text(v)
        elif isinstance(value, list):
            for v in value:
                walk_text(v)
    walk_text(page)
    if small:
        sizes = ", ".join("%g" % h for h in sorted(small))
        if device == "touch":
            rep.warn("%s: %d label%s with text smaller than %d px (%s): too small to read on the MPC at arm's length; "
                     "use %d px or more (docs/ui-design.md)" % (fname, sum(small.values()),
                                                                "" if sum(small.values()) == 1 else "s", floor, sizes, floor))
        else:
            rep.warn("%s: %d label%s with text smaller than %d px on screen (font height %s at scale %g): the desktop "
                     "rule is 12 pt (%d px) at 100 %%, so the text stays readable when the window is scaled to 80 %%; "
                     "at scale %g that is a font height of %g or more (docs/ui-design.md)"
                     % (fname, sum(small.values()), "" if sum(small.values()) == 1 else "s", floor, sizes, scale,
                        floor, scale, floor / scale))
    if device != "touch":
        return
    found = []
    for entries in _component_lists(page):
        entries = [e for e in entries if isinstance(e, dict)]
        boxes = [((e.get("componentData") or {}).get("type"), _entry_box(e), e) for e in entries]
        targets = [(t, r, e) for t, r, e in boxes if t in TOUCH_TARGET_TYPES and r is not None]
        big = [r for t, r, e in targets if r[2] >= MIN_TOUCH_TARGET and r[3] >= MIN_TOUCH_TARGET]
        for t, r, e in targets:
            if r[2] >= MIN_TOUCH_TARGET and r[3] >= MIN_TOUCH_TARGET:
                continue
            cx, cy = r[0] + r[2] / 2.0, r[1] + r[3] / 2.0
            if any(b[0] <= cx <= b[0] + b[2] and b[1] <= cy <= b[1] + b[3] for b in big):
                continue            # a larger tap area (an invisible button) lies over it
            found.append("%s %s (%g x %g)" % (t, (e.get("componentData") or {}).get("name") or "", r[2], r[3]))
    if found:
        found = sorted(set(found))
        rep.warn("%s: %d control%s smaller than %d x %d px, too small to hit reliably with a finger: %s%s. Make each "
                 "control (or an invisible button over it) at least %d px each way; 64 px is the comfortable size "
                 "(docs/ui-design.md)" % (fname, len(found), "" if len(found) == 1 else "s", MIN_TOUCH_TARGET,
                                         MIN_TOUCH_TARGET, "; ".join(found[:8]),
                                         "; and %d more" % (len(found) - 8) if len(found) > 8 else "", MIN_TOUCH_TARGET))


def check_imageless_buttons(rep, fname, page):
    """On the MPC's touch screen a Button with no image draws a default outlined box with its entry name in it,
    so an "invisible" button must use a transparent picture (the kit's hit_area.png), not an empty name."""
    found = []
    for entries in _component_lists(page):
        for e in entries:
            cd = (e.get("componentData") or {}) if isinstance(e, dict) else {}
            data = cd.get("data") if isinstance(cd.get("data"), dict) else {}
            if cd.get("type") == "Button" and (not data.get("onImage") or not data.get("offImage")):
                found.append(cd.get("name") or "Button")
    if found:
        found = sorted(set(found))
        rep.warn('%s: %d button%s without an image draw%s a box with %s name on the MPC: %s%s. For an invisible '
                 'button use the kit\'s transparent "hit_area.png" as onImage and offImage'
                 % (fname, len(found), "" if len(found) == 1 else "s", "s" if len(found) == 1 else "",
                    "its" if len(found) == 1 else "their", "; ".join('"%s"' % f for f in found[:8]),
                    "; and %d more" % (len(found) - 8) if len(found) > 8 else ""))


def check_text_over_buttons(rep, fname, page, device):
    """Every entry takes the taps / clicks inside its rectangle (a Label and an Image too, even where they draw
    nothing) and a later entry is on top of an earlier one. So a caption or picture placed AFTER a button, over it,
    makes that part of the button dead: the classic case is a button's own caption. Draw the caption first (with
    button art that is transparent where it shows), or put an invisible button (no images) over both."""
    defs = {}
    for d in (page.get("componentDefinitions") or {}).get("localComponentDefinitions") or []:
        if isinstance(d, dict) and isinstance(d.get("value"), dict):
            defs[d.get("key")] = d["value"]
    found = []
    for entries in _component_lists(page):
        entries = [e for e in entries if isinstance(e, dict)]
        for i, e in enumerate(entries):
            t0 = (e.get("componentData") or {}).get("type")
            r0 = _entry_box(e)
            if r0 is None:
                continue
            if t0 in ("Button", "GuiButton"):
                buttons = [((e.get("componentData") or {}).get("name") or "button", r0)]
            elif t0 in defs:        # the buttons inside a component placed here (a switch with its own segments)
                buttons = [("%s / %s" % ((e.get("componentData") or {}).get("name") or t0, n), b)
                           for n, b in _buttons_inside(defs, t0, r0[0], r0[1], (t0,))]
            else:
                continue
            s1 = _shown_states(e)
            for bname, r in buttons:
                self_name = bname
                for j in range(i + 1, len(entries)):
                    later = entries[j]
                    lt = (later.get("componentData") or {}).get("type")
                    lr = _entry_box(later)
                    if lt not in ("Label", "Image") or lr is None:
                        continue
                    s2 = _shown_states(later)
                    if any(k in s2 and s2[k] != v for k, v in s1.items()):
                        continue                    # never shown together
                    ox0, oy0 = max(r[0], lr[0]), max(r[1], lr[1])
                    ox1, oy1 = min(r[0] + r[2], lr[0] + lr[2]), min(r[1] + r[3], lr[1] + lr[3])
                    if ox1 - ox0 <= 4 or oy1 - oy0 <= 4:
                        continue
                    # Fine when a button placed later covers the overlap (an invisible button over button and caption).
                    if any((c.get("componentData") or {}).get("type") in ("Button", "GuiButton") and _entry_box(c) and
                           _entry_box(c)[0] <= ox0 + 1 and _entry_box(c)[1] <= oy0 + 1 and
                           _entry_box(c)[0] + _entry_box(c)[2] >= ox1 - 1 and _entry_box(c)[1] + _entry_box(c)[3] >= oy1 - 1
                           for c in entries[j + 1:]):
                        continue
                    found.append(((later.get("componentData") or {}).get("name") or lt, self_name))
    if not found:
        return
    found = sorted(set(found))
    rep.warn('%s: %d %s placed over a button take%s its %s, so that part of the button does nothing: %s%s. Place the '
             'caption or picture before the button, or add an invisible button after both, with onImage and offImage '
             '"hit_area.png", the kit\'s transparent picture (docs/ui-reference.md "Buttons with captions")'
             % (fname, len(found), "caption or picture" if len(found) == 1 else "captions or pictures",
                "s" if len(found) == 1 else "", "taps" if device == "touch" else "clicks",
                "; ".join('"%s" over "%s"' % f for f in found[:8]),
                "; and %d more" % (len(found) - 8) if len(found) > 8 else ""))


def check_desktop_image_sizes(rep, fname, page, skins_dir, device="desktop"):
    """The desktop draws a GuiButton's images and a Regular Image's picture at their own size, not scaled to the
    entry's bounds (a button's "on" image centred, its "off" image from the top-left corner), so a picture of
    another size looks cut off, or out of place when the button is switched. The touch UI draws a Button's images at
    their own size too, centred (so only a larger one is cut off), and a Regular Image from the top-left corner.
    (A FilmStrip Image's frame is stretched to the bounds.)"""
    found = []
    for entries in _component_lists(page):
        for e in entries:
            if not isinstance(e, dict):
                continue
            cd = e.get("componentData") or {}
            data = cd.get("data") if isinstance(cd.get("data"), dict) else {}
            t, r = cd.get("type"), _entry_box(e)
            if r is None:
                continue
            larger_only = False
            if t == "GuiButton" and device == "desktop":
                imgs, frames = [data.get("onImage"), data.get("offImage")], 1
            elif t == "Button" and device == "touch":
                # Centred at their own size: smaller is fine (an icon in a bigger tap area), larger is cut off.
                imgs, frames, larger_only = [data.get("onImage"), data.get("offImage")], 1, True
            elif t == "Image" and data.get("image") and data.get("imageType") != "FilmStrip":
                imgs, frames = [data.get("image")], 1        # (a film strip's frame is stretched to the bounds)
            else:
                continue
            for img in sorted({i for i in imgs if isinstance(i, str) and i and i != "hit_area.png"}):
                size = image_size(os.path.join(skins_dir, img))
                if size is None:
                    continue
                w, h = size[0], size[1] // frames
                if (w - r[2] > 1 or h - r[3] > 1) if larger_only else (abs(w - r[2]) > 1 or abs(h - r[3]) > 1):
                    found.append('"%s" (%s, %d x %d) in %g x %g' % (cd.get("name") or t, img, w, h, r[2], r[3]))
    if found:
        found = sorted(set(found))
        rep.warn("%s: %d picture%s drawn at %s own size in bounds of another size, so %s cut off or out of place%s: "
                 "%s%s. Make each picture exactly its entry's size (gui_builder does this for its "
                 "own art)" % (fname, len(found), "" if len(found) == 1 else "s", "its" if len(found) == 1 else "their",
                               "it looks" if len(found) == 1 else "they look",
                               " on the desktop" if device == "desktop" else "", "; ".join(found[:8]),
                               "; and %d more" % (len(found) - 8) if len(found) > 8 else ""))


STRIP_MB_LIMIT = 12.0     # decoded size of one picture (width x height x 4 bytes); docs/ui-guide.md


def check_pictures(rep, fname, page, skins_dir, device):
    """Pictures that knobs and Image components draw:
    - an empty name crashes the MPC: the MPC makes no painter for "" (it does for any other name, even of a
      missing file, which then draws nothing), and a film-strip knob or an Image without one crashes when it is
      drawn. "Invalid" is the firmware's own way of saying "no picture" and is safe;
    - a film strip whose height is not a whole number of frames shows every frame cut off or shifted;
    - the MPC keeps every picture decoded in memory, width x height x 4 bytes."""
    empty, uneven, sizes = [], [], {}
    for entries in _component_lists(page):
        for e in entries:
            if not isinstance(e, dict):
                continue
            cd = e.get("componentData") or {}
            data = cd.get("data") if isinstance(cd.get("data"), dict) else {}
            t = cd.get("type")
            if t == "GuiKnob" or (t == "Knob" and data.get("knobType") == "FilmStrip"):
                img, frames = data.get("filmStrip"), data.get("numFrames")
            elif t == "Image":
                img = data.get("image")
                frames = data.get("numFrames") if data.get("imageType") == "FilmStrip" else 1
            else:
                continue
            if not isinstance(img, str) or img == "Invalid":
                continue
            name = '"%s" (%s)' % (cd.get("name") or t, t)
            if img == "":
                empty.append(name)
                continue
            size = image_size(os.path.join(skins_dir, img))
            if size is None:
                continue
            w, h = size[0], size[1]
            if isinstance(frames, int) and not isinstance(frames, bool) and frames > 1 and h % frames:
                uneven.append("%s: %s is %d px tall, not a whole number of %d frames (%.2f px each)"
                              % (name, img, h, frames, h / float(frames)))
            sizes[img] = w * h * 4 / 1e6
    if empty:
        empty = sorted(set(empty))
        rep.error("%s: %d control%s with an empty picture name (\"\"): %s%s. %s when %s drawn: the MPC makes no "
                  "painter for an empty name. For no picture use \"Invalid\" (or a fully transparent picture)"
                  % (fname, len(empty), "" if len(empty) == 1 else "s", "; ".join(empty[:8]),
                     "; and %d more" % (len(empty) - 8) if len(empty) > 8 else "",
                     "This crashes the MPC" if device == "touch" else "This can crash the MPC software",
                     "it is" if len(empty) == 1 else "they are"))
    for u in sorted(set(uneven)):
        rep.warn("%s: film strip %s: every frame will look cut off or shifted. Make numFrames match the picture"
                 % (fname, u))
    big = sorted((mb, img) for img, mb in sizes.items() if mb > STRIP_MB_LIMIT)
    if big:
        rep.warn("%s: %d picture%s over %d MB once decoded (the MPC keeps them in memory: width x height x 4 bytes): "
                 "%s. Use fewer or smaller frames (docs/ui-guide.md)"
                 % (fname, len(big), "" if len(big) == 1 else "s", STRIP_MB_LIMIT,
                    ", ".join("%s %.1f MB" % (img, mb) for mb, img in reversed(big))))
    if sizes:
        rep.ok("%s: pictures take %.0f MB decoded in all (%d file%s)"
               % (fname, sum(sizes.values()), len(sizes), "" if len(sizes) == 1 else "s"))


def gui_roles(name, files, kind):
    """What the desktop uses a GUI layout file for: the plugin window and/or the Program Edit panel
    (instruments only). GUI.json is the fallback for whichever specific file is absent."""
    suffix = name[len(name.split(" - ")[0]):] if " - " in name else ".json"   # hardware variant suffix, kept
    base = name.split(" - ")[0].replace(".json", "")
    has = lambda b: (b + suffix) in files
    roles = []
    if base == "GUI-Popout" or (base == "GUI" and not has("GUI-Popout")):
        roles.append("plugin window")
    if kind != "effect" and (base == "GUI-ProgramEdit" or (base == "GUI" and not has("GUI-ProgramEdit"))):
        roles.append("Program Edit panel")
    return roles


def check_gui_skins(rep, skins_dir, nparams, kind):
    """The desktop MPC software's layouts. The standalone MPCs never read them, so problems are warnings
    unless the file would not load at all on the desktop."""
    files = sorted(f for f in os.listdir(skins_dir) if GUI_FILE_RE.match(f))
    if not files:
        rep.ok("no GUI layouts: the MPC desktop software shows TUI.json scaled to 0.57 in the plugin window%s "
               "(docs/desktop-gui.md)" % ("" if kind == "effect" else " and Program Edit"))
        return
    if kind == "effect" and any(f.startswith("GUI-ProgramEdit") for f in files):
        rep.warn("GUI-ProgramEdit.json: effects have no Program Edit panel on the desktop (only instruments do); "
                 "the desktop only uses GUI-Popout.json / GUI.json for an effect's window")
    for name in files:
        path = os.path.join(skins_dir, name)
        try:
            data = load_json_last_wins(path)
        except ValueError as e:
            rep.error("%s is not valid JSON: %s (the desktop software will show no layout)" % (name, e))
            continue
        page = data.get("pageData") if isinstance(data, dict) else None
        if not isinstance(page, dict):
            rep.error('%s: top level must be {"pageData": {...}}' % name)
            continue
        if page.get("version") != 1:
            rep.error("%s: pageData.version must be 1, got %s" % (name, json.dumps(page.get("version"))))
        defs = page.get("componentDefinitions")
        if not isinstance(defs, dict):
            rep.error("%s: pageData.componentDefinitions is missing" % name)
            continue
        if defs.get("importFiles") and defs.get("version") != 2:
            rep.error("%s: componentDefinitions.version must be 2 for importFiles to be relative to this file" % name)
        check_bindings(rep, name, page)
        check_text_styles(rep, name, data)
        check_selectors(rep, name, data)
        check_covered_controls(rep, name, page)
        check_text_over_buttons(rep, name, page, "desktop")
        check_design_rules(rep, name, page, "desktop")
        check_desktop_image_sizes(rep, name, page, skins_dir)
        check_pictures(rep, name, page, skins_dir, "desktop")
        known, missing, images = load_component_defs(path)
        for m in missing:
            rep.warn("%s: importFiles entry %s does not exist (the desktop silently ignores it, so components "
                      "defined there will be blank)" % (name, m))
        tabs = page.get("tabs")
        if not isinstance(tabs, list) or not tabs:
            rep.error("%s: pageData.tabs must be a non-empty array" % name)
            continue
        sizes = []
        for i, t in enumerate(tabs):
            if not isinstance(t, dict):
                rep.error("%s: tabs[%d] is not an object" % (name, i))
                continue
            v = t.get("version")
            if v not in (1, 2, 3):
                rep.error("%s: tabs[%d].version must be 1, 2 or 3 (use 3)" % (name, i))
                continue
            if v == 1:
                rep.warn("%s: tabs[%d] is version 1, which forces the touch screen's 1280 x 628 size; use version 3 "
                         "with componentName, initialSize and scale for a desktop layout" % (name, i))
                continue
            comp = t.get("componentName")
            if not isinstance(comp, str) or comp not in known:
                rep.error('%s: tabs[%d].componentName "%s" is not a component defined in this file or its imports'
                          % (name, i, comp))
            box = parse_box(t.get("initialSize"))
            scale = t.get("scale", 1.0) if v == 3 else 1.0
            if box is None or box[2] <= 0 or box[3] <= 0:
                rep.error('%s: tabs[%d].initialSize must be "0 0 <width> <height>"' % (name, i))
            elif not isinstance(scale, (int, float)) or isinstance(scale, bool) or scale <= 0:
                rep.error("%s: tabs[%d].scale must be a number above 0" % (name, i))
            else:
                sizes.append((t.get("tabName", "tab %d" % (i + 1)), (box[2] - box[0]) * scale, (box[3] - box[1]) * scale))
        # Parameter handles in range; images present; touch-only actions.
        bad = []
        knob_overlays = 0
        for p, v in walk(data):
            if isinstance(v, str):
                m = PARAM_HANDLE_RE.search(v)
                if m and nparams is not None and int(m.group(1)) >= nparams:
                    bad.append((p, v))
            if isinstance(v, dict) and v.get("handler") == "Show Overlay" and v.get("additionalData") != "menu overlay":
                knob_overlays += 1
        for p, v in bad[:10]:
            rep.error('%s: "%s" at %s refers to a parameter the plugin does not have' % (name, v, p))
        missing_imgs = sorted({img for img, folder in images if not os.path.isfile(os.path.join(folder, img))})
        for img in missing_imgs:
            rep.warn("%s: references image %s which is not in Plugin Skins/ (the desktop draws nothing there)" % (name, img))
        if knob_overlays:
            rep.warn("%s: %d Show Overlay action%s other than \"menu overlay\"; the desktop ignores them (only the menu "
                     "overlay works there, as a pop-up menu)" % (name, knob_overlays, "" if knob_overlays == 1 else "s"))
        if sizes:
            w = sum(s[1] for s in sizes)
            h = max(s[2] for s in sizes)
            roles = gui_roles(name, files, kind)
            rep.ok("%s: %s %d x %d px on screen (%s)"
                   % (name, "1 tab," if len(sizes) == 1 else "%d tabs side by side," % len(sizes), round(w), round(h),
                      " and ".join(roles) if roles else "not used: a more specific file replaces it"))
            if "Program Edit panel" in roles and abs(h - 359) > 12:
                rep.warn("%s: %d px tall; the desktop's Program Edit panel is about 359 px tall (628 x 0.57), so "
                         "this panel will be clipped or leave a gap" % (name, round(h)))
            if roles == ["plugin window"] and len(sizes) > 1:
                rep.warn("%s: %d tabs. The desktop has no function keys: tabs sit side by side and the window opens "
                         "at the first tab's width with a scroll bar. Put a plugin window on one tab"
                         % (name, len(sizes)))


# --------------------------------------------------------------------------------------------
# browser_images (Sounds mode tile, Track Edit icon): docs/plugin-images.md
# --------------------------------------------------------------------------------------------
TILE_SIZE = (270, 110)       # one tile of the Sounds mode 4 x 4 grid
ICON_SIZE = (64, 64)         # the MPC's own Track Edit icons
ICON_BOX = (194, 70)         # the TRACK EDIT button; the icon is centred in it and not scaled
BROWSER_IMAGES = ("soundsmode", "trackedit")


def image_size(path):
    """(width, height, format) of a PNG or JPEG, read from its header; None if it is neither."""
    try:
        with open(path, "rb") as f:
            data = f.read(65536)
            if data[:8] == b"\x89PNG\r\n\x1a\n" and data[12:16] == b"IHDR":
                w, h = struct.unpack(">II", data[16:24])
                return w, h, "PNG"
            if data[:2] != b"\xff\xd8":
                return None
            f.seek(2)
            while True:
                marker = f.read(2)
                if len(marker) < 2 or marker[0] != 0xFF:
                    return None
                if marker[1] in (0xD8, 0x01) or 0xD0 <= marker[1] <= 0xD7:
                    continue
                length = struct.unpack(">H", f.read(2))[0]
                if marker[1] in (0xC0, 0xC1, 0xC2, 0xC3, 0xC5, 0xC6, 0xC7, 0xC9, 0xCA, 0xCB, 0xCD, 0xCE, 0xCF):
                    h, w = struct.unpack(">xHH", f.read(5))
                    return w, h, "JPEG"
                f.seek(length - 2, 1)
    except (OSError, struct.error):
        return None


def check_icon_look(rep, path, f):
    """The MPC's Track Edit icons are a circle on a transparent background, coloured to match the Sounds mode tile,
    with a white arrow pointing right in the middle; the Main mode panel behind them is grey. Warnings only, and
    only with Pillow installed (the rest of the validator does not need it)."""
    try:
        from PIL import Image  # noqa: F401
        import skin_art
    except (ImportError, SystemExit):
        return
    try:
        img = Image.open(path).convert("RGBA")
    except OSError:
        return
    px = img.load()
    w, h = img.size
    # Points on the diagonals just outside the circle (a rounded square is still opaque there).
    i, j = int(w * 0.1), int(h * 0.1)
    corners = [px[x, y][3] for x, y in ((i, j), (w - 1 - i, j), (i, h - 1 - j), (w - 1 - i, h - 1 - j))]
    if f.endswith(".jpg") or max(corners) > 32:
        rep.warn("browser_images/%s is not round: the MPC's Track Edit icons are a circle on a transparent "
                 "background (a PNG, transparent outside the circle; docs/plugin-images.md)" % f)
    elif not skin_art.icon_edge_ok(img):
        rep.warn("browser_images/%s is grey round its edge, so it merges into the grey Main mode panel; give it "
                 "the tile's colours (docs/plugin-images.md)" % f)
    mask = skin_art.arrow_mask(w)
    on = [px[x, y] for x in range(w) for y in range(h) if mask.getpixel((x, y)) > 200]
    white = sum(1 for p in on if p[3] > 200 and min(p[:3]) > 220)
    if not on or white < 0.6 * len(on):
        rep.warn("browser_images/%s has no white arrow in the middle: the MPC's Track Edit icons show one, "
                 "pointing right, on top of the picture (docs/plugin-images.md)" % f)


def check_browser_images(rep, skins_dir, kind):
    folder = os.path.join(skins_dir, "browser_images")
    if not os.path.isdir(folder):
        if kind != "effect":
            rep.ok("no browser_images: Sounds mode shows a plain tile with the plugin name "
                   "(tools/make_tile.py makes one, see docs/plugin-images.md)")
        return
    if kind == "effect":
        rep.warn("Plugin Skins/browser_images: the MPC shows these images for instruments only; this plugin is an effect")
    files = sorted(f for f in os.listdir(folder) if f not in (".DS_Store", "Thumbs.db"))
    used = set()
    for base in BROWSER_IMAGES:
        if base + ".png" in files:
            used.add(base + ".png")
            if base + ".jpg" in files:
                rep.warn("browser_images: both %s.png and %s.jpg; the MPC uses the PNG and ignores the JPEG" % (base, base))
                used.add(base + ".jpg")
        elif base + ".jpg" in files:
            used.add(base + ".jpg")
    for f in files:
        if f not in used:
            stem = os.path.splitext(f)[0]
            hint = ""
            if stem.lower() in BROWSER_IMAGES:
                hint = ' (names are case-sensitive: use exactly "%s.png" or "%s.jpg")' % (stem.lower(), stem.lower())
            rep.warn("browser_images/%s is not used by the MPC%s; it reads only soundsmode.png/.jpg and trackedit.png/.jpg"
                     % (f, hint))
    for f in sorted(used):
        if f.endswith(".jpg") and f[:-4] + ".png" in used:
            continue
        path = os.path.join(folder, f)
        size = image_size(path)
        if size is None:
            rep.error("browser_images/%s is not a valid PNG or JPEG file" % f)
            continue
        w, h, fmt = size
        if f.endswith(".png") != (fmt == "PNG"):
            rep.warn("browser_images/%s is really a %s file; give it the matching extension" % (f, fmt))
        kb = os.path.getsize(path) / 1024.0
        if kb > 300:
            rep.warn("browser_images/%s is %.0f KB; a tile this size should be well under 100 KB" % (f, kb))
        if f.startswith("soundsmode"):
            if (w, h) == TILE_SIZE:
                rep.ok("browser_images/%s: %dx%d Sounds mode tile" % (f, w, h))
            elif w == h:
                rep.ok("browser_images/%s: square (%dx%d), so the MPC draws it small on the right of the tile, "
                       "beside the plugin name" % (f, w, h))
            else:
                rep.warn("browser_images/%s is %dx%d; the MPC draws it unscaled from the top-left of a %dx%d tile, "
                         "so it will be %s. Make it exactly %dx%d (or square for a small image beside the name)"
                         % (f, w, h, TILE_SIZE[0], TILE_SIZE[1],
                            "cropped" if w >= TILE_SIZE[0] and h >= TILE_SIZE[1] else "cropped or leave gaps",
                            TILE_SIZE[0], TILE_SIZE[1]))
        else:
            if (w, h) == ICON_SIZE:
                rep.ok("browser_images/%s: %dx%d Track Edit icon" % (f, w, h))
                check_icon_look(rep, path, f)
            elif w > ICON_BOX[0] or h > ICON_BOX[1]:
                rep.warn("browser_images/%s is %dx%d; the TRACK EDIT button is %dx%d and does not scale the icon, "
                         "so it will be cut off. Make it %dx%d" % (f, w, h, ICON_BOX[0], ICON_BOX[1], ICON_SIZE[0], ICON_SIZE[1]))
            else:
                rep.warn("browser_images/%s is %dx%d; the MPC's own Track Edit icons are %dx%d (it is drawn unscaled)"
                         % (f, w, h, ICON_SIZE[0], ICON_SIZE[1]))


# --------------------------------------------------------------------------------------------
# version.xml
# --------------------------------------------------------------------------------------------
def check_version_xml(rep, folder, has_skins):
    path = os.path.join(folder, "version.xml")
    if not os.path.isfile(path):
        rep.warn("version.xml missing (build.py normally writes it)")
        return
    try:
        root = ET.parse(path).getroot()
    except ET.ParseError as e:
        rep.error("version.xml does not parse: %s" % e)
        return
    ver = root.find("version")
    if ver is None or not (ver.text or "").strip():
        rep.warn("version.xml has no <version> element")
    ui = root.find("uiversion")
    if ui is not None:
        text = (ui.text or "").strip()
        tup = version_tuple(text, 4)
        if tup is None or tup > UIVERSION_MAX:
            rep.error("version.xml <uiversion> is \"%s\" but the MPC's scripted UI version is 0.1.0.0; write 0.1.0.0, not 1. "
                      "A higher value makes the plugin refuse to load." % text)
        else:
            rep.ok("version.xml uiversion %s" % text)
        if not has_skins:
            rep.warn("version.xml has <uiversion> but there is no Plugin Skins/TUI.json")
    elif has_skins:
        rep.warn("version.xml has no <uiversion>; the MPC may ignore the Plugin Skins. build.py writes <uiversion>0.1.0.0</uiversion>.")
    else:
        rep.ok("version.xml parses")


# --------------------------------------------------------------------------------------------
# Driver
# --------------------------------------------------------------------------------------------
def locate(target):
    """Return (plugin folder, default params.json path or None)."""
    target = os.path.abspath(target)
    if not os.path.isdir(target):
        return None, None
    is_project = os.path.isfile(os.path.join(target, "plugin.json")) and os.path.isdir(os.path.join(target, "src")) \
        and not os.path.isdir(os.path.join(target, "VST"))
    if is_project:
        try:
            with open(os.path.join(target, "plugin.json"), "r", encoding="utf-8") as f:
                pj = json.load(f)
            folder = os.path.join(target, "build", expected_folder_name(str(pj["manufacturer"]), str(pj["name"])))
        except (ValueError, KeyError, OSError):
            return None, None
        return folder, os.path.join(target, "build", "params.json")
    return target, os.path.join(os.path.dirname(target), "params.json")


# --------------------------------------------------------------------------------------------
# desktop libraries (macOS bundles, Windows DLLs)
# --------------------------------------------------------------------------------------------
def inside(folder, rel):
    """The path for a relative plugin.json path, or None if it is absolute or leaves the folder."""
    if not isinstance(rel, str) or not rel or os.path.isabs(rel) or rel.startswith(("/", "\\")):
        return None
    full = os.path.normpath(os.path.join(folder, rel.replace("/", os.sep)))
    base = os.path.normpath(folder)
    return full if full.startswith(base + os.sep) else None


def macho_cpu(data):
    """cputype of a thin 64-bit little-endian Mach-O, or None."""
    if len(data) >= 8 and struct.unpack_from("<I", data, 0)[0] == 0xFEEDFACF:
        return struct.unpack_from("<I", data, 4)[0]
    return None


def pe_machine(data):
    """(machine, is_dll) of a PE file, or None."""
    if len(data) < 0x40 or data[:2] != b"MZ":
        return None
    off = struct.unpack_from("<I", data, 0x3C)[0]
    if off + 24 > len(data) or data[off:off + 4] != b"PE\0\0":
        return None
    machine, = struct.unpack_from("<H", data, off + 4)
    characteristics, = struct.unpack_from("<H", data, off + 22)
    return machine, bool(characteristics & 0x2000)


def check_desktop_libraries(rep, folder, pj):
    for key, (kind, want) in DESKTOP_KEYS.items():
        if key not in pj:
            continue
        rel = pj[key]
        path = inside(folder, rel)
        if path is None:
            rep.error('plugin.json "%s" must be a relative path inside the plugin folder, got %s' % (key, json.dumps(rel)))
            continue
        if kind == "macho":
            if not (os.path.isdir(path) and path.endswith(".vst")):
                rep.error('%s: "%s" must be a .vst bundle folder that exists in the plugin folder' % (key, rel))
                continue
            if not os.path.isfile(os.path.join(path, "Contents", "Info.plist")):
                rep.error("%s: the bundle has no Contents/Info.plist" % key)
                continue
            macos = os.path.join(path, "Contents", "MacOS")
            execs = sorted(os.listdir(macos)) if os.path.isdir(macos) else []
            if not execs:
                rep.error("%s: the bundle has nothing in Contents/MacOS" % key)
                continue
            binary = os.path.join(macos, execs[0])
        else:
            if not (os.path.isfile(path) and path.lower().endswith(".dll")):
                rep.error('%s: "%s" must be a .dll file that exists in the plugin folder' % (key, rel))
                continue
            binary = path
        with open(binary, "rb") as f:
            data = f.read()
        if kind == "macho":
            cpu = macho_cpu(data)
            if cpu is None:
                rep.error("%s: %s is not a 64-bit Mach-O library (a universal binary is not supported here; build one per CPU)" % (key, os.path.basename(binary)))
                continue
            if cpu != want:
                rep.error("%s: the library is for the wrong CPU (cputype 0x%X, expected 0x%X)" % (key, cpu, want))
                continue
            exported = b"_VSTPluginMain" in data
        else:
            info = pe_machine(data)
            if info is None or not info[1]:
                rep.error("%s: %s is not a Windows DLL" % (key, os.path.basename(binary)))
                continue
            if info[0] != want:
                rep.error("%s: the DLL is for the wrong CPU (machine 0x%X, expected 0x%X)" % (key, info[0], want))
                continue
            exported = b"VSTPluginMain" in data
        if not exported:
            rep.error("%s: VSTPluginMain is not exported" % key)
            continue
        rep.ok("%s: %s (%s, exports VSTPluginMain)" % (key, rel, "Mach-O" if kind == "macho" else "PE DLL"))


def validate(target, params_path=None, strict=False):
    rep = Report()
    folder, default_params = locate(target)
    if folder is None:
        print("ERROR  %s is not a plugin folder or a plugin project directory" % target)
        return 1
    if not os.path.isdir(folder):
        print("ERROR  plugin folder not found: %s (run tools/build.py first)" % folder)
        return 1
    print("Validating " + folder)
    pj = check_plugin_json(rep, folder)

    if pj and isinstance(pj.get("manufacturer"), str) and isinstance(pj.get("name"), str):
        want = expected_folder_name(pj["manufacturer"], pj["name"])
        actual = os.path.basename(os.path.normpath(folder))
        if actual != want:
            rep.error('folder is named "%s" but must be "%s" (manufacturer - VST - name); the MPC will not find the skins otherwise'
                      % (actual, want))
        else:
            rep.ok('folder name "%s"' % actual)

    if pj:
        for key, want64 in (("file32", False), ("file64", True)):
            full = resolve_binary(rep, folder, pj, key)
            if full:
                check_binary(rep, full, want64, key)
        check_desktop_libraries(rep, folder, pj)

    nparams = None
    params = None
    if params_path is None and default_params and os.path.isfile(default_params):
        params_path = default_params
    if params_path:
        if os.path.isfile(params_path):
            params = check_params(rep, params_path, pj)
            if params:
                nparams = len(params["params"])
        else:
            rep.warn("params.json not found at %s; skipping binary/manifest comparison" % params_path)

    check_knob_fx(rep, pj, params)

    skins = os.path.join(folder, "Plugin Skins")
    has_skins = os.path.isdir(skins)
    images_only = has_skins and not any(os.path.isfile(os.path.join(skins, f)) for f in ("TUI.json", "Q-Links.json")) \
        and os.path.isdir(os.path.join(skins, "browser_images"))
    if images_only:
        rep.ok("Plugin Skins holds browser_images only (the MPC will show its generic parameter UI)")
        has_skins = False
    elif has_skins:
        check_skins(rep, skins, nparams)
    else:
        rep.ok("no Plugin Skins folder (the MPC will show its generic parameter UI)")
    kind = None
    if pj:
        kind = pj.get("kind") or ("effect" if pj.get("isInstrument") is False else "instrument")
    if has_skins:
        check_gui_skins(rep, skins, nparams, kind)
    if os.path.isdir(skins):
        check_browser_images(rep, skins, kind)
    elif kind != "effect":
        rep.ok("no browser_images: Sounds mode shows a plain tile with the plugin name "
               "(tools/make_tile.py makes one, see docs/plugin-images.md)")
    check_version_xml(rep, folder, has_skins)

    if pj and os.path.isdir(os.path.join(folder, "Presets")):
        try:
            sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
            import presets
            presets.check_folder(folder, presets.load_manifest(folder), rep)
        except Exception as e:  # a problem in the checker must not stop validation
            rep.warn("could not check Presets/: %s" % e)

    content = os.path.join(folder, "Content")
    if os.path.isdir(content):
        files = [os.path.join(r, f) for r, _d, fs in os.walk(content) for f in fs]
        total = sum(os.path.getsize(f) for f in files)
        rep.ok("Content/: %d file%s, %.1f MB (loaded by the plugin at run time, see framework/mpc_resources.h)"
               % (len(files), "" if len(files) == 1 else "s", total / 1048576.0))
        if total > 256 * 1048576:
            rep.warn("Content/ is over 256 MB; large sample sets load slowly and use the MPC's limited RAM")

    print("%d error%s, %d warning%s" % (rep.errors, "" if rep.errors == 1 else "s", rep.warnings, "" if rep.warnings == 1 else "s"))
    if rep.errors or (strict and rep.warnings):
        return 1
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description="Validate a built MPC plugin folder (or a plugin project's build output).")
    ap.add_argument("target", help='"<Manufacturer> - VST - <Name>" folder, or a plugin project directory')
    ap.add_argument("--params", help="params.json dumped by host_sim (default: build/params.json next to the folder)")
    ap.add_argument("--strict", action="store_true", help="treat warnings as errors")
    args = ap.parse_args(argv)
    return validate(args.target, args.params, args.strict)


if __name__ == "__main__":
    sys.exit(main())
