#!/usr/bin/env python3
"""mpc_local.py - install and manage VST2 plugins in the MPC desktop software on THIS computer.

The MPC desktop software looks for plugin folders in a "VST2 Plugins" folder (the same
"<Manufacturer> - VST - <Name>" folders that standalone MPCs use). This tool puts a plugin built with
`python tools/build.py plugins/<Name> --desktop` there, so you can try it without leaving your computer.

Usage:
    mpc_local.py where                              show the folder, and whether the MPC software is running
    mpc_local.py list
    mpc_local.py signing                            code signing certificates found, and what the build will do
    mpc_local.py install plugins/MySynth            an SDK project (uses its build/ output) ...
    mpc_local.py install Wobble-1.0-mpc.zip         ... or a zip from package.py / a download ...
    mpc_local.py install "<path>/Acme - VST - Wobble"   ... or a built plugin folder
    mpc_local.py remove "Acme - VST - Wobble"       (or just "Wobble")

Options:
    (options go after the command)
    --folder DIR    use this "VST2 Plugins" folder instead of the standard one (or set MPC_LOCAL_VST2_FOLDER)
    --running       say the MPC software is running (when the tool cannot tell)  /  --not-running
    --yes           do not ask for confirmation (remove)
    --no-color      plain output (also honours NO_COLOR)

The standard folder is
    <your Documents folder>/MPC 3/VST2 Plugins        (installs go here; easy to find)
and the MPC software still also scans its older folders, which `list` and `remove` look in too:
    macOS:    ~/Library/Application Support/Akai/MPC 3/VST2 Plugins
    Windows:  C:\\ProgramData\\Akai\\MPC 3\\VST2 Plugins
It only ever writes inside that folder. After an install or update, the MPC software must be told to look again:
Tools > Rescan 'External' Plugins (or it finds the plugin the next time it starts).

Standard library only. Python 3.9+.
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import signing  # noqa: E402  (tools/signing.py)
import presets  # noqa: E402  (tools/presets.py)
import validate  # noqa: E402  (tools/validate.py)

DESKTOP_KEYS = ("macOS-arm64", "macOS-intel64", "windows-intel64", "windows-arm64")
# Names (lower case) of the MPC desktop application's process. A guess: --running / --not-running override it.
MPC_PROCESS_NAMES = {"mpc 3", "mpc 3.exe", "mpc3", "mpc3.exe", "mpc", "mpc.exe", "mpc software", "mpc software.exe"}

USE_COLOR = False


def paint(code, text):
    return "\033[%sm%s\033[0m" % (code, text) if USE_COLOR else text


def ok(msg):
    print(paint("32", "OK     ") + msg)


def warn(msg):
    print(paint("33", "WARN   ") + msg)


def err(msg):
    print(paint("31", "ERROR  ") + msg)


class ToolError(Exception):
    pass


# ---------------------------------------------------------------------------
# This computer
# ---------------------------------------------------------------------------

def platform_key():
    """The plugin.json key of the desktop library for this computer, or None if the MPC software does not run here."""
    import platform
    arm = platform.machine().lower() in ("arm64", "aarch64")
    if sys.platform == "darwin":
        return "macOS-arm64" if arm else "macOS-intel64"
    if os.name == "nt":
        return "windows-arm64" if arm else "windows-intel64"
    return None


def documents_folder():
    """The user's Documents folder (on Windows it may be moved, e.g. by OneDrive, so ask the system)."""
    if os.name == "nt":
        try:
            import ctypes
            from ctypes import wintypes
            guid = ctypes.c_byte * 16
            # FOLDERID_Documents {FDD39AD0-238F-46AF-ADB4-6C85480369C7}
            folderid = (ctypes.c_ubyte * 16)(0xD0, 0x9A, 0xD3, 0xFD, 0x8F, 0x23, 0xAF, 0x46,
                                             0xAD, 0xB4, 0x6C, 0x85, 0x48, 0x03, 0x69, 0xC7)
            buf = ctypes.c_wchar_p()
            if ctypes.windll.shell32.SHGetKnownFolderPath(ctypes.byref(folderid), 0, None, ctypes.byref(buf)) == 0:
                path = buf.value
                ctypes.windll.ole32.CoTaskMemFree(buf)
                if path:
                    return path
        except Exception:
            pass
    return os.path.join(os.path.expanduser("~"), "Documents")


def standard_folders():
    """Where the MPC software looks, most preferred first: Documents (easy for the user to find), then the older
    application-data folder, which it still scans."""
    if sys.platform not in ("darwin",) and os.name != "nt":
        return []
    folders = [os.path.join(documents_folder(), "MPC 3", "VST2 Plugins")]
    if sys.platform == "darwin":
        folders.append(os.path.join(os.path.expanduser("~"), "Library", "Application Support", "Akai", "MPC 3", "VST2 Plugins"))
    else:
        folders.append(os.path.join(os.environ.get("ProgramData") or r"C:\ProgramData", "Akai", "MPC 3", "VST2 Plugins"))
    return folders


def search_folders(args):
    """Every folder to look in (list / remove): the one given, or all the standard ones."""
    if args.folder or os.environ.get("MPC_LOCAL_VST2_FOLDER"):
        return [plugins_folder(args)]
    folders = standard_folders()
    if not folders:
        plugins_folder(args)   # raises the explanation
    return folders


def plugins_folder(args):
    """The folder to install into."""
    folder = args.folder or os.environ.get("MPC_LOCAL_VST2_FOLDER") or (standard_folders() or [None])[0]
    if not folder:
        raise ToolError("The MPC desktop software only runs on macOS and Windows; there is no folder to install into on this computer.\n"
                        "  (Use --folder DIR to install somewhere else.)")
    return os.path.abspath(os.path.expanduser(folder))


def mpc_running(args):
    """True / False, or None when it cannot be told."""
    if args.running:
        return True
    if args.not_running:
        return False
    try:
        if os.name == "nt":
            out = subprocess.run(["tasklist", "/fo", "csv", "/nh"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=20).stdout
            names = [line.split('","')[0].strip('"').lower() for line in out.decode("utf-8", "replace").splitlines() if line]
        else:
            out = subprocess.run(["ps", "-axo", "comm="], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=20).stdout
            names = [os.path.basename(line.strip()).lower() for line in out.decode("utf-8", "replace").splitlines() if line.strip()]
    except (OSError, subprocess.SubprocessError):
        return None
    return any(n in MPC_PROCESS_NAMES for n in names)


def rescan_advice(running):
    if running is True:
        return ["The MPC software is running: in it, choose  Tools > Rescan 'External' Plugins  to refresh the plugin list.",
                "(Then the plugin is under External Plugins in the plugin browser. A track that already uses an updated plugin needs the plugin removed and added again.)"]
    if running is False:
        return ["The MPC software is not running: the plugin will appear in its plugin list the next time you start it."]
    return ["If the MPC software is running, choose  Tools > Rescan 'External' Plugins  to refresh its plugin list.",
            "If it is not running, the plugin will appear the next time you start it."]


# ---------------------------------------------------------------------------
# Finding the plugin to install
# ---------------------------------------------------------------------------

def read_manifest(folder):
    path = os.path.join(folder, "plugin.json")
    try:
        with open(path, "r", encoding="utf-8") as fh:
            m = json.load(fh)
    except (OSError, ValueError) as e:
        raise ToolError("%s is not readable: %s" % (path, e))
    if not isinstance(m, dict) or not isinstance(m.get("name"), str):
        raise ToolError("%s does not look like a plugin.json" % path)
    return m


def project_output_folder(project):
    """<project>/build/<folder> for an SDK project: the newest build folder that holds a plugin.json."""
    build = os.path.join(project, "build")
    if not os.path.isdir(build):
        raise ToolError("%s has no build/ folder. Build it first:  python tools/build.py %s --desktop" % (project, project))
    candidates = [os.path.join(build, d) for d in os.listdir(build)
                  if os.path.isfile(os.path.join(build, d, "plugin.json")) and " - VST - " in d]
    if not candidates:
        raise ToolError("%s/build has no \"<Manufacturer> - VST - <Name>\" folder. Build it first:  python tools/build.py %s --desktop"
                        % (project, project))
    return max(candidates, key=lambda p: os.path.getmtime(os.path.join(p, "plugin.json")))


def find_plugin_folder(source, scratch):
    """Returns the plugin folder for a project, a plugin folder, or a zip (unpacked into scratch)."""
    source = os.path.abspath(os.path.expanduser(source))
    if os.path.isfile(source) and source.lower().endswith(".zip"):
        with zipfile.ZipFile(source) as z:
            root = os.path.realpath(scratch)
            for info in z.infolist():
                target = os.path.realpath(os.path.join(root, info.filename))
                if target != root and not target.startswith(root + os.sep):
                    raise ToolError("the zip contains a path that leaves the folder it unpacks into (%s); refusing to unpack it" % info.filename)
            z.extractall(scratch)
        found = [os.path.join(r, d) for r, ds, _ in os.walk(scratch) for d in ds
                 if os.path.isfile(os.path.join(r, d, "plugin.json"))]
        top = [f for f in found if os.path.dirname(f) == scratch] or found
        if len(top) != 1:
            raise ToolError("expected one plugin folder in %s, found %d" % (source, len(top)))
        return top[0]
    if not os.path.isdir(source):
        raise ToolError("%s is not a folder or a zip file" % source)
    if os.path.isfile(os.path.join(source, "plugin.json")):
        if os.path.isdir(os.path.join(source, "src")) or not os.path.isdir(os.path.join(source, "VST")):
            return project_output_folder(source)   # an SDK project, not a built folder
        return source
    raise ToolError("%s holds no plugin.json" % source)


def check_has_desktop_library(folder, manifest):
    """Raises unless the plugin has a library for this computer. Returns the key."""
    key = platform_key()
    if key is None:
        return None
    rel = manifest.get(key)
    have = [k for k in DESKTOP_KEYS if manifest.get(k)]
    if not rel:
        if have:
            raise ToolError("\"%s\" has desktop builds for %s but none for this computer (%s).\n"
                            "  Rebuild with all platforms:  python tools/build.py <project> --desktop" % (manifest["name"], ", ".join(have), key))
        raise ToolError("\"%s\" has no desktop build (plugin.json has no \"%s\" entry): it was built for standalone MPCs only.\n"
                        "  Build the desktop libraries too:  python tools/build.py <project> --desktop" % (manifest["name"], key))
    if validate.inside(folder, rel) is None:
        raise ToolError("plugin.json \"%s\" points outside the plugin folder: %s" % (key, rel))
    if not os.path.exists(os.path.join(folder, rel.replace("/", os.sep))):
        raise ToolError("plugin.json says \"%s\": \"%s\" but that file is not in the folder. Rebuild with --desktop." % (key, rel))
    return key


# ---------------------------------------------------------------------------
# Commands
# ---------------------------------------------------------------------------

def cmd_where(args):
    folder = plugins_folder(args)
    key = platform_key()
    print("Desktop plugin library for this computer: %s" % (key or "none (the MPC software does not run on this OS)"))
    print("Installs go to: %s  (%s)" % (folder, "exists" if os.path.isdir(folder) else "will be created by the first install"))
    for other in search_folders(args)[1:]:
        print("Also scanned:   %s  (%s)" % (other, "exists" if os.path.isdir(other) else "not there"))
    running = mpc_running(args)
    print("MPC software running: %s" % ("yes" if running else "no" if running is False else "unknown"))
    return 0


def installed(folder):
    if not os.path.isdir(folder):
        return []
    result = []
    for d in sorted(os.listdir(folder)):
        p = os.path.join(folder, d)
        if os.path.isfile(os.path.join(p, "plugin.json")):
            result.append(p)
    return result


def cmd_list(args):
    key = platform_key()
    for folder in search_folders(args):
        print("VST2 Plugins folder: %s" % folder)
        plugins = installed(folder)
        if not plugins:
            print("  (no plugins)")
        for p in plugins:
            try:
                m = read_manifest(p)
            except ToolError:
                print("  %s   (plugin.json not readable)" % os.path.basename(p))
                continue
            usable = bool(key and m.get(key) and os.path.exists(os.path.join(p, m[key].replace("/", os.sep))))
            print("  %-48s %-8s %s" % (os.path.basename(p), m.get("version", ""), "loads here" if usable else "NO library for this computer (" + str(key) + ")"))
    return 0


def replace_folder(src, dst):
    """Copies src to dst (replacing it) by way of a staging folder beside dst, so a failed copy does not damage the old one."""
    parent = os.path.dirname(dst)
    stage = tempfile.mkdtemp(prefix=".mpc-sdk-stage-", dir=parent)
    staged = os.path.join(stage, os.path.basename(dst))
    backup = None
    try:
        shutil.copytree(src, staged, symlinks=False)
        if os.path.isdir(dst):
            backup = os.path.join(stage, "old")
            os.rename(dst, backup)
        try:
            os.rename(staged, dst)
        except OSError:
            if backup:
                os.rename(backup, dst)
            raise
    finally:
        shutil.rmtree(stage, ignore_errors=True)


def cmd_install(args):
    dest_root = plugins_folder(args)
    with tempfile.TemporaryDirectory(prefix="mpc-local-") as scratch:
        folder = find_plugin_folder(args.source, scratch)
        manifest = read_manifest(folder)
        name = os.path.basename(os.path.normpath(folder))
        key = check_has_desktop_library(folder, manifest)
        dst = os.path.join(dest_root, name)
        existed = os.path.isdir(dst)
        try:
            os.makedirs(dest_root, exist_ok=True)
            replace_folder(folder, dst)
        except PermissionError as e:
            raise ToolError("could not write to %s (%s).\n  %s" % (
                dest_root, e,
                "If the plugin is loaded in a project, close the project (or quit the MPC software) and try again."
                if existed else "Check you may write to that folder."))
        except OSError as e:
            raise ToolError("could not copy the plugin into %s: %s" % (dest_root, e))
    # Make it loadable HERE: drop the "downloaded" mark that a zip carries (you chose to install this plugin), and
    # repair a missing or damaged macOS signature (an ad-hoc one is all the MPC software needs).
    problems = []
    if sys.platform == "darwin":
        if key:
            problems = signing.make_runnable_mac(os.path.join(dst, manifest[key].replace("/", os.sep)))
        subprocess.run(["xattr", "-dr", "com.apple.quarantine", dst], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    elif os.name == "nt":
        signing.make_runnable_win(dst)
    preset_notes = []
    if presets.has_presets(dst):
        # Preset files name the plugin ("VST:<name>"), not a path, so they are copied as they are; only check them.
        try:
            rep = presets.Report(quiet=True)
            presets.check_folder(dst, presets.load_manifest(dst), rep)
            if rep.errors:
                preset_notes.append(("ERROR", "the preset files do not match this plugin; rebuild it (python tools/build.py <project>)"))
        except presets.PresetError as e:
            preset_notes.append(("ERROR", "could not read the preset files: %s" % e))
    ok("%s %s in %s" % ("Updated" if existed else "Installed", name, dest_root))
    if not (args.folder or os.environ.get("MPC_LOCAL_VST2_FOLDER")):
        for other in search_folders(args)[1:]:
            if os.path.isdir(os.path.join(other, name)):
                warn("an older copy is also in %s, so the plugin may be listed twice. Remove it with:\n"
                     "         python tools/mpc_local.py remove \"%s\" --folder \"%s\" --yes" % (other, name, other))
    if key:
        ok("library for this computer (%s): %s" % (key, manifest[key]))
    for level, msg in problems + preset_notes:
        (ok if level == "OK" else err)(msg)
    print()
    for line in rescan_advice(mpc_running(args)):
        print(line)
    return 0


def cmd_remove(args):
    folders = search_folders(args)
    folder = ", ".join(folders)
    wanted = args.name.strip().lower()
    matches = [p for f in folders for p in installed(f)
               if os.path.basename(p).lower() == wanted
               or os.path.basename(p).lower().endswith(" - vst - " + wanted)]
    if not matches:
        raise ToolError("no installed plugin matches \"%s\" (try `list`)" % args.name)
    if len(matches) > 1:
        raise ToolError("\"%s\" matches more than one plugin: %s\n  Pass the exact path with --folder to pick one folder." % (args.name, "; ".join(matches)))
    target = matches[0]
    if not args.yes:
        if not sys.stdin.isatty():
            raise ToolError("pass --yes to remove %s without a prompt" % os.path.basename(target))
        if input("Remove %s from %s? [y/N] " % (os.path.basename(target), folder)).strip().lower() not in ("y", "yes"):
            print("Not removed.")
            return 1
    try:
        shutil.rmtree(target)
    except OSError as e:
        raise ToolError("could not remove %s: %s\n  If the plugin is loaded in a project, close it (or quit the MPC software) and try again." % (target, e))
    ok("Removed %s" % os.path.basename(target))
    print()
    running = mpc_running(args)
    if running is False:
        print("The MPC software is not running: the plugin will be gone from its list the next time you start it.")
    else:
        print("In the MPC software, choose  Tools > Rescan 'External' Plugins  to refresh the plugin list"
              + ("." if running else " (if it is running)."))
    return 0


def main(argv=None):
    global USE_COLOR
    ap = argparse.ArgumentParser(description="Install and manage VST2 plugins in the MPC desktop software on this computer.")
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--folder", help='use this "VST2 Plugins" folder instead of the standard one')
    common.add_argument("--running", action="store_true", help="say that the MPC software is running")
    common.add_argument("--not-running", action="store_true", help="say that the MPC software is not running")
    common.add_argument("--yes", action="store_true", help="do not ask for confirmation")
    common.add_argument("--no-color", action="store_true")
    sub = ap.add_subparsers(dest="command", required=True)
    sub.add_parser("where", parents=[common], help="show the folder and whether the MPC software is running")
    sub.add_parser("signing", parents=[common], help="show this computer's code signing certificates and what the build does with them")
    sub.add_parser("list", parents=[common], help="list the plugins in the folder")
    p = sub.add_parser("install", parents=[common], help="install or update a plugin")
    p.add_argument("source", help="an SDK project, a built plugin folder, or a zip")
    p = sub.add_parser("remove", parents=[common], help="remove a plugin")
    p.add_argument("name", help="folder name, or just the plugin name")
    args = ap.parse_args(argv)
    USE_COLOR = sys.stdout.isatty() and not args.no_color and not os.environ.get("NO_COLOR")
    try:
        return {"signing": lambda a: signing.report(), "where": cmd_where, "list": cmd_list, "install": cmd_install, "remove": cmd_remove}[args.command](args)
    except ToolError as e:
        err(str(e))
        return 1


if __name__ == "__main__":
    sys.exit(main())
