---
name: mpc-plugin-presets
description: Add factory presets to an MPC plugin: built-in programs (addProgram) and MPC preset files (.xpl) organised by number, group and folder, made with tools/presets.py. Use when the user asks for presets, patches, programs, an init patch, a sound bank or a preset library, wants presets in folders, or has saved presets on the MPC to bring into the project, or when a plugin changes and its presets need updating.
---

# Presets

Two mechanisms; **use one or the other, never both**: a plugin that ships MPC preset files (`.xpl`) must not also contain built-in programs (`addProgram`), or the player gets two overlapping sets of presets. Read `docs/presets.md` for the full explanation (numbering rules, groups and folders, how a preset names its plugin, the file format).

| | Built-in programs | MPC preset files (`.xpl`) |
|---|---|---|
| Where | `addProgram("Name", {values})` in the C++ | `plugins/<Name>/presets/presets.json`, made into `Presets/*.xpl` by the build |
| Good for | A few starting points that work in every host | An organised library: folders, groups, numbering; many sounds |

## Decide what to make

- A few presets (up to ~8) and no folders wanted: built-in programs only (`addProgram`), no `presets.json`.
- More than that, folders or groups, or "a preset library": preset files only. Put **every** sound in `presets.json` and **do not call `addProgram` at all**, not even for `Init`; the first preset is the default sound (below). If the plugin already has `addProgram` calls, move them with `presets.py init --from-programs`, then delete them from the C++.
- If the user asks for both, explain this rule and ask which they want.

## Built-in programs

1. Get parameter order and ids: `.sdk-tools/host_sim plugins/<Name>/build/native/<slug>.dylib describe` (ids, kinds, ranges, choices, programs).
2. After the `addParam` calls: one `addProgram("Name", { plain values in parameter order })` each. Plain values (Hz, dB, 0/1, choice index). Program 0 is a sensible `Init`.
3. Rebuild; check with `host_sim ... dump` and `test`.

## MPC preset files

```
python tools/presets.py init plugins/<Name> --from-programs   # copies existing addProgram lists (then remove them from the C++); or omit the flag for a one-preset skeleton
 ... edit plugins/<Name>/presets/presets.json ...
python tools/presets.py list plugins/<Name>                     # numbers, groups, folders, file names
python tools/build.py plugins/<Name>                            # makes <output folder>/Presets/*.xpl (and validates them)
python tools/presets.py check plugins/<Name>                    # values valid? files consistent and not stale?
```

`presets.json`: `{"presets": [ {"name", "folder"?, "group"?, "number"?, "base"?, "values"?} ]}`; the order of the file is the order of the presets. Rules to apply every time:

- **Keys in `values` are parameter ids** (the first argument of `floatParam("cutoff", ...)`), not screen names. Choices by **label** (`"Saw"`), switches `true`/`false`, everything else a plain number in the parameter's units. Leave a value out to keep the base/default. The tool rejects bad ids and out-of-range values and says what to fix; fix `presets.json`, never the generated files.
- **The first preset (position 0, `"number": 0`) is the plugin's default sound.** By custom it is a "basic" patch showing the plugin's main timbre: sometimes an init patch, more often a good simple demo sound that illustrates what the plugin does well. Not an extreme or silent sound.
- **Numbers and names**: numbering is automatic (first is 1; set `"number": 0` on `Init` by convention); numbers must increase. The MPC splits file names at `-`, so a `-` in a name becomes a space (the tool tells you). **A group needs a folder.** Only numbered files (all of ours) can have groups and folders.
- **Folders** by kind of sound (`Bass`, `Pads`, `Leads`, `Keys`, `FX`); a `group` above them only for large libraries (`Factory`, ...). Keep each folder's presets together in the file, strongest sounds first, 8-16 distinct sounds is a good first set.
- Presets from the MPC: `python tools/presets.py import plugins/<Name> "<saved>.xpl"` adds them to `presets.json` (by id, with labels); then set their `number`/position.

## How a preset names its plugin

Each preset's `file` attribute is `VST:<plugin name>` (`file="VST:Wobble"`), never a path on disk, the way the MPC's own plugins use `MPC:TubeSynth`. The MPC matches it to the installed plugin by that name, the manufacturer and the `uid`. So the built files are final: presets work wherever the plugin folder is copied (an installer, by hand, a USB drive, a zip), from the plugin's preset browser and from the MPC's file browser. Nothing rewrites them on install. Consequences to state plainly:

- `package.py` includes `Presets/` in a zip (`--no-presets` leaves them out).
- Renaming the plugin (or changing its manufacturer or `uid`) changes what the presets name: rebuild them, and know that presets players saved for the old name no longer match.
- Desktop software: the sounds browser lists them; standalone MPCs are not yet confirmed. Say that when handing over.

## After any change to the plugin

Rebuild: `build.py` remakes every preset from `presets.json`, so presets built by the SDK are never stale. If the build fails with an unknown id, a value out of range or a missing choice label, that is the plugin change showing up: fix `presets.json` (see the table in `docs/presets.md`, "If you change the plugin"). Run `presets.py check plugins/<Name>`; on an installed copy, `presets.py check "<installed folder>" --project plugins/<Name>` (reports STALE files, a file that does not name the plugin as `VST:<name>`, a different plugin). Renaming the plugin or changing its `uid` orphans presets users saved on the MPC: never change `uid` after release, and warn before renaming.
