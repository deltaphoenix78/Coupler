#!/usr/bin/env python3
"""Zip a built MPC plugin for sharing.

Usage:
    python tools/package.py <project> [--out dist/]

Takes <project>/build/"<Manufacturer> - VST - <Name>"/ (made by tools/build.py), adds INSTALL.txt
(and the project's README.md if there is one) and writes <out>/<slug>-<version>-mpc.zip.
The zip contains the plugin folder at the top level so users can unzip it straight into "VST2 Plugins".

Standard library only. Python 3.9+.
"""

import argparse
import json
import os
import re
import sys
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import signing  # noqa: E402  (tools/signing.py)

ILLEGAL_FILENAME_CHARS = '"#@,;:<>*^|?\\/'  # the exact set the MPC strips when it builds the folder name


def make_slug(name):
    return re.sub(r"[^a-z0-9]", "-", name.lower())


def legal_filename(s):
    return "".join(c for c in s if c not in ILLEGAL_FILENAME_CHARS)


def output_folder_name(manifest):
    return legal_filename("%s - VST - %s" % (manifest["manufacturer"], manifest["name"]))


DESKTOP_KEYS = ("macOS-arm64", "macOS-intel64", "windows-intel64", "windows-arm64")


def unsigned_reason(built, key, rel):
    """Why a desktop library is not fit to share (empty if it is signed properly)."""
    path = os.path.join(built, rel.replace("/", os.sep))
    if key.startswith("macOS"):
        info = signing.mac_signature(path)
        if not signing.IS_MAC:
            return "its signature cannot be checked here (needs a Mac), so it is not trusted for sharing"
        if not info["valid"] or info["adhoc"] or not info["authority"].startswith("Developer ID"):
            return "it is not signed with a Developer ID certificate (macOS blocks other people's downloaded copy)"
        if not info["notarized"]:
            return "it is signed but not notarized (use --notarize <profile> when building)"
        return ""
    return "" if signing.pe_is_signed(path) else "the DLL is not Authenticode signed (needs a code signing certificate on Windows)"


def install_text(manifest, folder, desktop_keys=(), unsigned_mac=False):
    name = manifest["name"]
    kind = manifest.get("kind", "")
    description = manifest.get("description")
    version = manifest.get("version", "")
    lines = []
    lines.append("%s%s - plugin for Akai MPC standalone" % (name, (" " + str(version)) if version else ""))
    lines.append("by %s" % manifest["manufacturer"])
    lines.append("=" * 72)
    lines.append("")
    if isinstance(description, str) and description.strip():
        lines.append(description.strip())
        lines.append("")
    if kind == "instrument":
        lines.append("This is an INSTRUMENT plugin (it makes sound and is played from the pads / keys / sequencer).")
    elif kind == "effect":
        lines.append("This is an EFFECT plugin (it processes audio as an insert on a track or program).")
    lines.append("")
    lines.append("HOW TO INSTALL")
    lines.append("--------------")
    lines.append("")
    lines.append("1. Copy the folder")
    lines.append("")
    lines.append('       "%s"' % folder)
    lines.append("")
    lines.append('   into a folder named exactly   VST2 Plugins   at the root (top level) of a USB drive,')
    lines.append("   an SD card, or the MPC's internal drive. Create the \"VST2 Plugins\" folder if it does not")
    lines.append("   exist yet. The result should look like this:")
    lines.append("")
    lines.append("       <drive>/VST2 Plugins/%s/plugin.json" % folder)
    lines.append("       <drive>/VST2 Plugins/%s/version.xml" % folder)
    lines.append("       <drive>/VST2 Plugins/%s/VST/..." % folder)
    lines.append("")
    lines.append("   Keep the folder name exactly as it is - the MPC uses it to find the plugin.")
    lines.append("")
    lines.append("2. On the MPC, open   Preferences > Enhancements (Beta)   and switch on both")
    lines.append('   "Enable Enhancements" and "External Plugin Support". Plug in the drive (or restart the MPC if the')
    lines.append("   plugin does not appear).")
    lines.append("")
    lines.append('3. The plugin now appears in the plugin browser under   "External Plugins".')
    if kind == "instrument":
        lines.append("   Create a Plugin program and pick it from the list - then play it from the pads or a keyboard.")
    elif kind == "effect":
        lines.append("   Add it as an insert effect on a track, program, pad or mixer channel.")
    else:
        lines.append("   Instruments appear when you create a Plugin program; effects appear as insert effects.")
    lines.append("")
    if desktop_keys:
        lines.append("ON A COMPUTER (MPC SOFTWARE FOR MAC / WINDOWS)")
        lines.append("--------------------------------------------")
        lines.append("")
        lines.append("This plugin also contains builds for the MPC desktop software (%s)." % ", ".join(desktop_keys))
        lines.append("The MPC desktop software must be version 3.10.2 or later, or it cannot find this kind of plugin.")
        lines.append("Copy the same folder into the MPC software's \"VST2 Plugins\" folder:")
        lines.append("")
        lines.append("       <your Documents folder>/MPC 3/VST2 Plugins")
        lines.append("       (create the \"VST2 Plugins\" folder if it is not there)")
        lines.append("")
        lines.append("then, in the MPC software, choose Tools > Rescan 'External' Plugins (or restart it).")
        lines.append("The plugin appears under External Plugins.")
        lines.append("")
        if unsigned_mac:
            lines.append("macOS: a plugin that was downloaded is blocked by macOS unless its author paid for Apple's notarization.")
            lines.append("If the MPC software says it cannot verify or open the plugin, open Terminal and run (once):")
            lines.append("")
            lines.append('       xattr -dr com.apple.quarantine "<your Documents folder>/MPC 3/VST2 Plugins/%s"' % folder)
            lines.append("")
        lines.append("then rescan. (Only do this for plugins you trust.) Windows: if Windows blocked the downloaded zip,")
        lines.append("right-click the zip > Properties > Unblock before unzipping.")
        lines.append("")
    lines.append("TO UNINSTALL")
    lines.append("------------")
    lines.append("")
    lines.append('Delete the "%s" folder from "VST2 Plugins". Projects that used the plugin will' % folder)
    lines.append("still open, but the plugin's sound/effect will be missing.")
    lines.append("")
    lines.append("PLEASE READ - IMPORTANT")
    lines.append("-----------------------")
    lines.append("")
    lines.append("* Third-party plugins are NOT supported by inMusic / Akai. If something goes wrong, inMusic")
    lines.append("  support cannot help with it.")
    lines.append("* A plugin runs inside the MPC software. A faulty plugin can make the MPC freeze or crash.")
    lines.append("  SAVE YOUR WORK OFTEN, and do not rely on third-party plugins for a live show until you")
    lines.append("  have tested them thoroughly.")
    lines.append("* Requires MPC OS 3.10.1 or later. Older MPC OS versions ignore this folder entirely;")
    lines.append("  update the MPC first (Preferences > Info shows the version).")
    lines.append("* External plugins must be enabled on the device: Preferences > Enhancements (Beta) >")
    lines.append("  Enable Enhancements and External Plugin Support. Until both are on, the plugin stays hidden.")
    lines.append("* If the MPC crashes or the plugin never appears, remove the folder from \"VST2 Plugins\"")
    lines.append("  and restart the MPC.")
    lines.append("")
    if isinstance(manifest.get("url"), str) and manifest["url"].strip():
        lines.append("More information: %s" % manifest["url"].strip())
        lines.append("")
    return "\n".join(lines) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description="Zip a built MPC plugin folder for sharing.")
    ap.add_argument("project", help="plugin project folder (must have been built with tools/build.py)")
    ap.add_argument("--out", default=None, help="output folder for the zip (default: <project>/dist)")
    ap.add_argument("--no-presets", action="store_true",
                    help="leave out the MPC preset files (Presets/*.xpl). They are included by default: they name the plugin, not "
                         "a path, so they work wherever the folder is copied (docs/presets.md)")
    ap.add_argument("--include-presets", action="store_true", help=argparse.SUPPRESS)  # the default now; kept for old scripts
    ap.add_argument("--allow-unsigned-desktop", action="store_true",
                    help="include desktop libraries that are not properly signed (macOS: Developer ID + notarized; Windows: "
                         "Authenticode). Normally they are left out and the zip is for standalone MPCs only")
    args = ap.parse_args(argv)

    project = os.path.abspath(args.project)
    manifest_path = os.path.join(project, "plugin.json")
    if not os.path.isfile(manifest_path):
        print("ERROR: no plugin.json in %s - is this a plugin project folder?" % project)
        return 1
    try:
        with open(manifest_path, "r", encoding="utf-8") as fh:
            manifest = json.load(fh)
    except ValueError as e:
        print("ERROR: plugin.json is not valid JSON: %s" % e)
        return 1
    for key in ("name", "manufacturer"):
        if not isinstance(manifest.get(key), str) or not manifest[key].strip():
            print("ERROR: plugin.json is missing the required string \"%s\"" % key)
            return 1

    folder = output_folder_name(manifest)
    built = os.path.join(project, "build", folder)
    if not os.path.isdir(built):
        print("ERROR: nothing to package: %s does not exist." % built)
        print("       Build the plugin first:  python tools/build.py %s" % args.project)
        return 1

    problems = []
    for key, default in (("file32", "VST/%s-arm32.so" % make_slug(manifest["name"])),
                         ("file64", "VST/%s-arm64.so" % make_slug(manifest["name"]))):
        rel = manifest.get(key) if isinstance(manifest.get(key), str) else default
        if not os.path.isfile(os.path.join(built, rel.replace("/", os.sep))):
            problems.append(rel)
    if problems:
        print("WARNING: the built folder is missing %s. The plugin will not work on every MPC model." % ", ".join(problems))
        print("         Run  python tools/build.py %s --target all  to build both architectures." % args.project)
    if not os.path.isfile(os.path.join(built, "version.xml")):
        print("WARNING: version.xml is missing from the built folder; rebuild with tools/build.py")

    built_manifest = {}
    try:
        with open(os.path.join(built, "plugin.json"), "r", encoding="utf-8") as fh:
            built_manifest = json.load(fh)
    except (OSError, ValueError) as e:
        print("WARNING: the built plugin.json could not be read (%s). Desktop builds cannot be checked or included; "
              "rebuild with tools/build.py." % e)
    desktop_keys = [k for k in DESKTOP_KEYS if k in built_manifest]

    # A shared plugin only carries desktop libraries that are properly signed; otherwise the share is for standalone MPCs.
    excluded = {}
    if not args.allow_unsigned_desktop:
        for k in desktop_keys:
            why = unsigned_reason(built, k, built_manifest[k])
            if why:
                excluded[k] = why
        desktop_keys = [k for k in desktop_keys if k not in excluded]
    for k, why in excluded.items():
        print("NOT INCLUDED: %s build: %s" % (k, why))
    if excluded:
        print("  The zip will contain %s." % ("the standalone MPC build and: " + ", ".join(desktop_keys) if desktop_keys else "the standalone MPC build only"))
        print("  To include desktop builds, sign them (a Developer ID certificate + notarization for macOS; see")
        print("  `python tools/signing.py`), rebuild with --desktop and package again. (--allow-unsigned-desktop overrides this.)")
    skip_dirs = set()
    for k in excluded:
        skip_dirs.add(os.path.normpath(os.path.dirname(built_manifest[k]).replace("/", os.sep)))
    out_manifest = {k: v for k, v in built_manifest.items() if k not in excluded}
    unsigned_mac = any(k.startswith("macOS") for k in desktop_keys) and any(
        unsigned_reason(built, k, built_manifest[k]) for k in desktop_keys if k.startswith("macOS"))

    version = str(manifest.get("version", "1.0.0")).strip() or "1.0.0"
    out_dir = os.path.abspath(args.out) if args.out else os.path.join(project, "dist")
    os.makedirs(out_dir, exist_ok=True)
    zip_name = "%s-%s-mpc.zip" % (make_slug(manifest["name"]), legal_filename(version).replace(" ", "-"))
    zip_path = os.path.join(out_dir, zip_name)

    count = 0
    skipped_presets = 0
    presets_seen = 0
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as zf:
        for root, dirs, files in os.walk(built):
            dirs.sort()
            for f in sorted(files):
                if f in (".DS_Store", "Thumbs.db"):
                    continue
                full = os.path.join(root, f)
                rel_dir = os.path.normpath(os.path.relpath(root, built))
                if rel_dir == "Presets":
                    presets_seen += 1
                if rel_dir == "Presets" and args.no_presets:
                    skipped_presets += 1
                    continue
                if any(rel_dir == d or rel_dir.startswith(d + os.sep) for d in skip_dirs):
                    continue
                if rel_dir == "." and f == "plugin.json" and excluded:
                    zf.writestr(folder + "/plugin.json", json.dumps(out_manifest, indent=2, ensure_ascii=False) + "\n")
                    count += 1
                    continue
                arc = os.path.join(folder, os.path.relpath(full, built)).replace(os.sep, "/")
                zf.write(full, arc)
                count += 1
        zf.writestr("INSTALL.txt", install_text(manifest, folder, desktop_keys, unsigned_mac))
        count += 1
        readme = os.path.join(project, "README.md")
        if os.path.isfile(readme):
            zf.write(readme, "README.md")
            count += 1

    if skipped_presets:
        print("NOT INCLUDED: %d MPC preset file%s (Presets/), as --no-presets asked."
              % (skipped_presets, "" if skipped_presets == 1 else "s"))
    elif presets_seen:
        print("Included %d MPC preset file%s (Presets/)." % (presets_seen, "" if presets_seen == 1 else "s"))
    print("Packaged %d files into:" % count)
    print("  " + zip_path)
    print("Share that zip. Users unzip it and copy the \"%s\" folder into \"VST2 Plugins\" on their MPC drive" % folder)
    print("(full instructions are in INSTALL.txt inside the zip).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
