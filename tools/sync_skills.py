#!/usr/bin/env python3
"""sync_skills.py - keep the agent skills in one place.

    python3 tools/sync_skills.py           copy .agents/skills/ to .claude/skills/ (an exact mirror)
    python3 tools/sync_skills.py --check   only report differences; exit 1 if there are any (used by CI)

The skills are written once, in .agents/skills/ (the shared Agent Skills location: OpenAI Codex, GitHub Copilot,
Cursor, Gemini CLI and OpenCode read it). Claude Code reads only .claude/skills/, so that folder is a generated
copy: never edit it by hand. It is a real copy rather than a symbolic link because Git on Windows checks symbolic
links out as small text files unless Developer Mode and core.symlinks are on, and the skills would then vanish
for Claude Code there.

Standard library only. Python 3.9+.
"""

import argparse
import filecmp
import os
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE = os.path.join(ROOT, ".agents", "skills")
MIRROR = os.path.join(ROOT, ".claude", "skills")
JUNK = {".DS_Store", "Thumbs.db", "desktop.ini", "__pycache__"}


def files(root):
    out = set()
    if not os.path.isdir(root):
        return out
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d not in JUNK]
        for f in filenames:
            if f not in JUNK:
                out.add(os.path.relpath(os.path.join(dirpath, f), root).replace(os.sep, "/"))
    return out


def differences():
    src, dst = files(SOURCE), files(MIRROR)
    missing = sorted(src - dst)
    extra = sorted(dst - src)
    changed = sorted(f for f in src & dst
                     if not filecmp.cmp(os.path.join(SOURCE, f), os.path.join(MIRROR, f), shallow=False))
    return missing, extra, changed


def main(argv=None):
    p = argparse.ArgumentParser(description="Mirror .agents/skills/ to .claude/skills/.")
    p.add_argument("--check", action="store_true", help="report differences only; exit 1 if any")
    args = p.parse_args(argv)
    if not os.path.isdir(SOURCE):
        print("sync_skills: %s not found" % SOURCE)
        return 2
    missing, extra, changed = differences()
    if args.check:
        if not (missing or extra or changed):
            print("sync_skills: .claude/skills/ matches .agents/skills/ (%d files)" % len(files(SOURCE)))
            return 0
        print("sync_skills: .claude/skills/ differs from .agents/skills/ (the skills are edited in .agents/skills/):")
        for label, items in (("only in .agents/skills", missing), ("only in .claude/skills", extra),
                             ("different", changed)):
            for f in items:
                print("  %-24s %s" % (label, f))
        print("Edit the skill in .agents/skills/, then run: python3 tools/sync_skills.py")
        return 1
    if os.path.islink(MIRROR) or os.path.isfile(MIRROR):
        os.remove(MIRROR)
    elif os.path.isdir(MIRROR):
        shutil.rmtree(MIRROR)
    shutil.copytree(SOURCE, MIRROR, ignore=shutil.ignore_patterns(*JUNK))
    n = len(missing) + len(extra) + len(changed)
    print("sync_skills: copied .agents/skills/ to .claude/skills/ (%d files, %d changed)" % (len(files(SOURCE)), n))
    return 0


if __name__ == "__main__":
    sys.exit(main())
