#!/usr/bin/env python3
"""signing.py - code signing helpers for the desktop builds (used by build.py, mpc_local.py, package.py).

What signing is for (see docs/building.md, "Code signing"):

  macOS    The MPC software loads plugins with library validation off, so it accepts any VALID signature, including
           an ad-hoc one (no certificate needed). Apple silicon refuses code with no signature at all. A plugin that
           is downloaded (quarantine flag) is additionally checked by Gatekeeper: that needs a Developer ID signature
           plus notarization. So: a local build needs only the free ad-hoc signature (done automatically); sharing a
           plugin with other Mac users needs a paid Apple Developer ID.
  Windows  Loading a DLL needs no signature. A signature only matters on PCs with Smart App Control or a strict
           policy (and avoids "unknown publisher" warnings). Optional Authenticode signing is supported with signtool.

Run `python tools/signing.py` to see what this computer has and what the build would do.

Standard library only. Python 3.9+.
"""

import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile

IS_MAC = sys.platform == "darwin"
IS_WINDOWS = os.name == "nt"
TIMESTAMP_URL = "http://timestamp.digicert.com"   # used only when signing with a certificate; sends the file's hash


def run(argv, timeout=600):
    try:
        p = subprocess.run(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
        return p.returncode, p.stdout.decode("utf-8", errors="replace")
    except FileNotFoundError:
        return 127, "command not found: %s" % argv[0]
    except (OSError, subprocess.SubprocessError) as e:
        return 126, "could not run %s: %s" % (argv[0], e)


class SignChoice:
    """What to sign with. kind: developer-id, other, adhoc, none. identity is what codesign / signtool takes."""

    def __init__(self, kind, identity=None, name="", note=""):
        self.kind, self.identity, self.name, self.note = kind, identity, name, note


class SigningError(Exception):
    pass


# ---------------------------------------------------------------------------
# macOS
# ---------------------------------------------------------------------------

def mac_identities():
    """[(sha1, name)] of the valid code signing identities in the keychains. Empty off macOS."""
    if not (IS_MAC and shutil.which("security")):
        return []
    code, out = run(["security", "find-identity", "-v", "-p", "codesigning"], timeout=60)
    found = []
    for line in out.splitlines():
        m = re.match(r'\s*\d+\)\s+([0-9A-Fa-f]{40})\s+"(.*)"', line)
        if m:
            found.append((m.group(1).upper(), m.group(2)))
    return found


def choose_mac(spec, identities=None):
    """spec: auto (default), none, adhoc, or an identity (SHA-1 or part of its name).

    auto uses a Developer ID Application certificate only when there is exactly one: with several (e.g. a company's
    and a personal one) guessing could sign a plugin in the wrong name, so it falls back to ad-hoc and says why."""
    spec = (spec or "auto").strip()
    if not IS_MAC:
        if spec in ("auto", "none", "adhoc"):
            return SignChoice("none", note="not on macOS: codesign is not available, so macOS libraries are not (re)signed here")
        raise SigningError("--mac-sign \"%s\": macOS code signing needs a Mac (codesign)" % spec)
    if spec == "none":
        return SignChoice("none", note="signing switched off")
    if spec == "adhoc":
        return SignChoice("adhoc", "-", "ad-hoc")
    ids = mac_identities() if identities is None else identities
    dev = [i for i in ids if i[1].startswith("Developer ID Application")]
    if spec == "auto":
        if len(dev) == 1:
            return SignChoice("developer-id", dev[0][0], dev[0][1], "the only Developer ID Application certificate found")
        if len(dev) > 1:
            names = "; ".join(n for _h, n in dev)
            return SignChoice("adhoc", "-", "ad-hoc",
                              "%d Developer ID certificates found (%s): not guessing which to use, so signing ad-hoc. "
                              "Choose one with --mac-sign \"<name or SHA-1>\"." % (len(dev), names))
        return SignChoice("adhoc", "-", "ad-hoc", "no Developer ID certificate found")
    hits = [i for i in ids if i[0].startswith(spec.upper()) or spec.lower() in i[1].lower()]
    if len(hits) != 1:
        raise SigningError("--mac-sign \"%s\" matches %d signing identities%s" % (
            spec, len(hits), (": " + "; ".join(n for _h, n in hits)) if hits else
            " (found: %s)" % ("; ".join(n for _h, n in ids) or "none")))
    h, n = hits[0]
    return SignChoice("developer-id" if n.startswith("Developer ID Application") else "other", h, n)


def sign_mac(path, choice):
    """Signs a bundle (or library). Returns (ok, message)."""
    if choice.kind == "none":
        return True, ""
    if not shutil.which("codesign"):
        return False, "codesign not found (install the Xcode command line tools: xcode-select --install)"
    argv = ["codesign", "--force", "--sign", choice.identity]
    if choice.kind == "developer-id":
        argv += ["--timestamp", "--options", "runtime"]   # what notarization requires
    code, out = run(argv + [path])
    return code == 0, out.strip()


def mac_signature(path):
    """Describes the signature of a bundle or library: dict(valid, adhoc, authority, team, notarized)."""
    info = {"valid": False, "adhoc": False, "authority": "", "team": "", "notarized": False, "message": ""}
    if not (IS_MAC and shutil.which("codesign")):
        info["message"] = "cannot check (needs macOS)"
        return info
    code, out = run(["codesign", "--verify", "--strict", "--deep", path], timeout=120)
    info["valid"] = code == 0
    info["message"] = out.strip()
    code, out = run(["codesign", "-dvv", path], timeout=120)
    for line in out.splitlines():
        if line.startswith("Signature=adhoc") or "flags=0x2(adhoc)" in line:
            info["adhoc"] = True
        elif line.startswith("Authority=") and not info["authority"]:
            info["authority"] = line[len("Authority="):]
        elif line.startswith("TeamIdentifier=") and "not set" not in line:
            info["team"] = line[len("TeamIdentifier="):]
    if shutil.which("xcrun"):
        info["notarized"] = run(["xcrun", "stapler", "validate", path], timeout=120)[0] == 0
    return info


def notarize_mac(bundle, profile):
    """Submits a Developer ID signed bundle to Apple's notary service and staples the ticket. Returns (ok, message).
    profile is a notarytool keychain profile (create one with: xcrun notarytool store-credentials <name>)."""
    if not (IS_MAC and shutil.which("xcrun")):
        return False, "notarization needs macOS with the Xcode command line tools"
    with tempfile.TemporaryDirectory(prefix="mpc-notary-") as tmp:
        archive = os.path.join(tmp, "plugin.zip")
        code, out = run(["ditto", "-c", "-k", "--keepParent", bundle, archive])
        if code != 0:
            return False, "could not zip the bundle: " + out.strip()
        code, out = run(["xcrun", "notarytool", "submit", archive, "--keychain-profile", profile, "--wait"], timeout=3600)
        if code != 0 or "status: Accepted" not in out:
            return False, "Apple's notary service did not accept the plugin:\n" + out.strip()
    code, out = run(["xcrun", "stapler", "staple", bundle], timeout=300)
    if code != 0:
        return False, "accepted by Apple, but stapling the ticket failed (the plugin still verifies online): " + out.strip()
    return True, "notarized and stapled"


def make_runnable_mac(path):
    """For installing on THIS Mac: makes sure the bundle has a valid signature (ad-hoc signing it if not, which is all
    that loading in the MPC software needs) and drops the download flag. Returns a list of (level, message)."""
    notes = []
    if not IS_MAC:
        return notes
    if shutil.which("xattr"):
        run(["xattr", "-dr", "com.apple.quarantine", path])
    info = mac_signature(path)
    if info["valid"]:
        return notes
    ok, msg = sign_mac(path, SignChoice("adhoc", "-", "ad-hoc"))
    if ok:
        notes.append(("OK", "the plugin's signature was missing or damaged, so it was signed ad-hoc (enough to load it on this Mac)"))
    else:
        notes.append(("ERROR", "the plugin has no valid code signature and could not be signed: %s\n"
                               "         macOS (especially on Apple silicon) will refuse to load it." % msg))
    return notes


# ---------------------------------------------------------------------------
# Windows
# ---------------------------------------------------------------------------

def win_certs():
    """[(thumbprint, subject)] of valid code signing certificates in the current user's store. Empty off Windows."""
    if not IS_WINDOWS:
        return []
    ps = ("Get-ChildItem Cert:\\CurrentUser\\My -CodeSigningCert | Where-Object { $_.NotAfter -gt (Get-Date) } | "
          "ForEach-Object { $_.Thumbprint + '|' + $_.Subject }")
    code, out = run(["powershell", "-NoProfile", "-NonInteractive", "-Command", ps], timeout=60)
    certs = []
    if code == 0:
        for line in out.splitlines():
            if "|" in line:
                t, s = line.strip().split("|", 1)
                certs.append((t.upper(), s))
    return certs


def find_signtool():
    found = shutil.which("signtool")
    if found:
        return found
    pattern = os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"), "Windows Kits", "10", "bin", "*", "x64", "signtool.exe")
    hits = sorted(glob.glob(pattern))
    return hits[-1] if hits else None


def choose_win(spec, certs=None):
    """spec: auto (default), none, or a certificate thumbprint / part of its subject. auto signs only with exactly one."""
    spec = (spec or "auto").strip()
    if spec == "none":
        return SignChoice("none", note="signing switched off")
    if not IS_WINDOWS:
        if spec == "auto":
            return SignChoice("none", note="not on Windows: signtool is not available, so the DLLs are unsigned")
        raise SigningError("--win-sign \"%s\": Windows code signing needs Windows (signtool)" % spec)
    cs = win_certs() if certs is None else certs
    if spec == "auto":
        if len(cs) == 1:
            return SignChoice("certificate", cs[0][0], cs[0][1], "the only code signing certificate found")
        if len(cs) > 1:
            return SignChoice("none", note="%d code signing certificates found (%s): not guessing; choose one with --win-sign \"<thumbprint>\"."
                              % (len(cs), "; ".join(s for _t, s in cs)))
        return SignChoice("none", note="no code signing certificate found (not needed to load the plugin)")
    hits = [c for c in cs if c[0].startswith(spec.upper()) or spec.lower() in c[1].lower()]
    if len(hits) != 1:
        raise SigningError("--win-sign \"%s\" matches %d certificates%s" % (spec, len(hits), (": " + "; ".join(s for _t, s in hits)) if hits else ""))
    return SignChoice("certificate", hits[0][0], hits[0][1])


def sign_win(path, choice):
    if choice.kind == "none":
        return True, ""
    tool = find_signtool()
    if not tool:
        return False, "signtool.exe not found (install the Windows SDK, or put signtool on PATH)"
    code, out = run([tool, "sign", "/sha1", choice.identity, "/fd", "SHA256", "/tr", TIMESTAMP_URL, "/td", "SHA256", path])
    return code == 0, out.strip()


def pe_is_signed(path):
    """True if a Windows DLL carries an Authenticode signature (its certificate table is not empty). It does not check
    that the certificate is trusted: this is for deciding whether a signing step happened, on any operating system."""
    import struct
    try:
        with open(path, "rb") as fh:
            data = fh.read(4096)
        off = struct.unpack_from("<I", data, 0x3C)[0]
        magic = struct.unpack_from("<H", data, off + 24)[0]
        dirs = off + 24 + (112 if magic == 0x20B else 96)
        size = struct.unpack_from("<II", data, dirs + 4 * 8)[1]
        return size > 0
    except (OSError, struct.error):
        return False


def make_runnable_win(folder):
    """For installing on THIS PC: removes the "downloaded from the internet" marks from the plugin's files."""
    if not IS_WINDOWS:
        return
    for root, _dirs, files in os.walk(folder):
        for f in files:
            try:
                os.remove(os.path.join(root, f) + ":Zone.Identifier")
            except OSError:
                pass


# ---------------------------------------------------------------------------

def report():
    print("Code signing on this computer")
    print("-----------------------------")
    if IS_MAC:
        ids = mac_identities()
        print("macOS signing identities in your keychains: %d" % len(ids))
        for h, n in ids:
            kind = "can sign plugins for sharing (needs notarization too)" if n.startswith("Developer ID Application") else \
                   "only useful on this Mac (same as ad-hoc for the MPC software)"
            print("  %s  %s\n      -> %s" % (h[:10], n, kind))
        c = choose_mac("auto", ids)
        print("A build with the default --mac-sign auto would use: %s%s" % (c.name or c.kind, "  (%s)" % c.note if c.note else ""))
        print()
        print("To try a plugin on this Mac you need nothing: ad-hoc signing is automatic and the MPC software accepts it.")
        print("To share it with other Mac users you need a Developer ID Application certificate (paid Apple Developer")
        print("Program) and notarization:  --mac-sign \"<name>\" --notarize <notarytool keychain profile>")
        print("(create the profile once with: xcrun notarytool store-credentials <name>). Without that, other Macs block")
        print("the downloaded plugin; the zip's INSTALL.txt tells them the one Terminal command that fixes it.")
    elif IS_WINDOWS:
        cs = win_certs()
        print("Windows code signing certificates: %d%s" % (len(cs), "" if find_signtool() else "   (signtool.exe not found)"))
        for t, s in cs:
            print("  %s  %s" % (t[:10], s))
        c = choose_win("auto", cs)
        print("A build with the default --win-sign auto would: %s" % (("sign with " + c.name) if c.kind != "none" else "not sign (%s)" % c.note))
        print()
        print("Windows loads an unsigned DLL without complaint, so a signature is optional.")
    else:
        print("Neither the MPC software nor its code signing exists on this OS. Desktop libraries built here are unsigned;")
        print("macOS arm64 libraries are ad-hoc signed by the linker. Sign on a Mac / Windows PC before sharing.")
    return 0


if __name__ == "__main__":
    sys.exit(report())
