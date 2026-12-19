---
name: mpc-plugin-package
description: Package a built MPC plugin into a distributable zip with installation instructions for MPC owners. Use when the user wants to share, release, publish, upload or send their plugin, or asks how others install it.
---

# Package for distribution

Prerequisite: a clean build (`python tools/build.py plugins/<Name>` with no validator errors) and ideally a pass on the MPC itself.

```
python tools/package.py plugins/<Name>
```

Produces `plugins/<Name>/dist/<slug>-<version>-mpc.zip` containing:
- `<Manufacturer> - VST - <Name>/` the complete plugin folder (both ARM builds, plugin.json, version.xml, Plugin Skins, Content)
- `INSTALL.txt` step-by-step install instructions for non-technical users (requires MPC OS 3.10.1 or later; copy to `VST2 Plugins` on a drive; enable VST plugins on the device via Preferences → Enhancements (Beta) → Enable Enhancements + External Plugin Support; find it under External Plugins; warnings; how to uninstall)
- the project's `README.md` if present

Whenever the user wants to share, send, release or publish a plugin that has desktop builds, try to sign it properly first (the `mpc-plugin-local` skill, section 1b, says how: Developer ID + `--notarize` on macOS, optionally Authenticode on Windows) and rebuild with `--desktop`. `tools/package.py` only puts a desktop library in the zip if it is properly signed (macOS: Developer ID **and** notarized; Windows: Authenticode signed); others are left out and it says so. If no signing certificate is available, **the share is for standalone MPCs only**: tell the user plainly that the zip will work on standalone MPCs but not in the MPC desktop software, and why (macOS blocks unsigned downloads; a paid Apple Developer ID is needed). Do not override this with `--allow-unsigned-desktop` unless the user explicitly asks for an unsigned desktop share, and then warn them that Mac users will need a Terminal command to unblock it. Desktop users need MPC software 3.10.2 or later; standalone needs MPC OS 3.10.1 or later.

If the plugin was not built with `--desktop`, say the zip is for standalone MPCs only and offer to rebuild with `--desktop` (and sign it, if they can) so Mac and Windows users can use it. When desktop libraries are included, INSTALL.txt gets a section for the MPC desktop software that states the 3.10.2 requirement. Read the packager's "NOT INCLUDED" lines to the user.

Before packaging:
1. Set `version` in `plugin.json` (semantic: `1.0.0`, bump for every release) and make sure `description`, `author`, `url` and `license` keys are filled; INSTALL.txt uses them.
2. Make the project `README.md` useful to players: what it does, parameter list by page, tips, known limits, licence, credits for any DSP code you borrowed.
3. Never change `uid` or parameter ids between releases.

Hand the zip path to the user and summarise what is inside. If they want to publish, suggest a GitHub release with the zip attached and the README as the release notes.
