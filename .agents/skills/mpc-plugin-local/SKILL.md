---
name: mpc-plugin-local
description: Build a plugin for the MPC desktop software (macOS / Windows, Intel / ARM) and install it on this computer with tools/mpc_local.py so the user can test it in MPC 3 without a standalone MPC. Use when the user wants to try, test, install, update or remove a plugin in the MPC software on their computer, or asks for desktop / Mac / Windows builds.
---

# Try a plugin in the MPC desktop software, on this computer

The MPC desktop software looks for the same `"<Manufacturer> - VST - <Name>"` folders as standalone MPCs, in its own `VST2 Plugins` folder. A plugin only appears there if its `plugin.json` has a library for the computer's platform, which `build.py --desktop` adds (keys `macOS-arm64`, `macOS-intel64`, `windows-intel64`, `windows-arm64`). Standalone MPCs ignore those keys, so one folder serves both.

## 1. Decide what to build (ask the user)

Offer the choice once per plugin, in plain words:

- **Standalone MPCs only** (default build, `python tools/build.py plugins/<Name>`): the plugin will not appear in the desktop software.
- **Standalone + desktop** (`python tools/build.py plugins/<Name> --desktop`): also builds all four desktop platforms, so the folder works on any Mac or Windows PC and can be shared that way. Takes a few extra seconds.
- Quicker while iterating: `--desktop --desktop-platforms this` (only this computer's platform), or a comma list such as `--desktop-platforms macOS-arm64,windows-intel64`.

Any computer can build every platform: Zig cross-compiles the Windows and macOS libraries from macOS, Windows or Linux. Only the library for the computer you are on can actually be *run* to test it. This needs the default `zig` toolchain; with `--toolchain gcc|docker` only this computer's platform is built. On Linux the MPC software does not exist, so `--desktop` is for building libraries to hand to other people.

## 1a. After every build: offer to install it for testing (always)

Once a build is clean (and `mpc-plugin-test` has passed), always make **both** offers, in one message, for a first build and for every rebuild:

1. **This computer** (only if the build included `--desktop` and the summary says it works here): "Shall I install (or update) it in the MPC software on this computer?" On yes, run `python3 tools/mpc_local.py install plugins/<Name>`; it says *install* or *update*. Then give the rescan instruction (below). If they did not build for desktop, offer to rebuild with `--desktop` (one extra command) so they can.
2. **A standalone MPC on the network** (always, desktop build or not): look for it first (`python3 tools/mpc_discover.py --json`, skill `mpc-plugin-find`; read-only), then offer it by name: "Do you also want it on your MPC XL (mpc-xl.local) for a test?" Ask for an IP address only if none is found. Follow the `mpc-plugin-deploy` skill (`add` the first time, `update` afterwards; ask about developer mode, the drive, and the restart as that skill says).

**Always ASK; never install on your own initiative.** **The user decides what is installed, updated or removed, and where.** Never run `mpc_local.py install`/`remove` or `mpc_remote.py add`/`update`/`import`/`remove`/`restart` unless the user has explicitly asked for that action on that target (this computer, or a named MPC), in this conversation. A request such as "install it on my MPC" or "update it when you're done" covers exactly what it names; a yes to one install does not cover the next build, another computer or another MPC, unless they said so ("update it every time you rebuild"). Otherwise finish the build, then ASK what they want (install here? install on an MPC? neither?) and wait for the answer. Silence, a clean build or a passing test is not permission. If they say no, do not ask again until the next build.

**Desktop MPC software must be version 3.10.2 or later.** Before the first desktop install in a conversation, warn the user: "The MPC desktop software needs to be version 3.10.2 or later; older versions cannot scan this kind of VST2 plugin, so it will not appear even though it is installed. Check MPC 3 > About (or Help) and update if needed." Standalone MPCs need MPC OS 3.10.1 or later, as before.

## 1b. Code signing: ask, then let the tools do it

Ask once, plainly: **"Will you share this plugin with other Mac users, or only try it on your own computer?"**

- **Only on their own computer (the common case)**: nothing to set up. The build ad-hoc signs the macOS libraries and `install` repairs the signature if needed. The MPC software is built with library validation off (`disable-library-validation` in ACVS `build/Mac/MPC.entitlements`; read from source, not tested against a release build), so a valid ad-hoc signature loads. Windows needs no signing.
- **Sharing**: see the sharing rule at the end of this section. For macOS: run `python3 tools/signing.py` and read it to the user.
  - Exactly one Developer ID Application certificate: the build uses it automatically. Add `--notarize <profile>` if they have a notarytool keychain profile (`xcrun notarytool store-credentials <name>`; walk them through it if not, it needs their Apple ID and an app-specific password).
  - Several certificates: **ask which one to sign as** (never pick for them; auto deliberately falls back to ad-hoc) and pass `--mac-sign "<SHA-1 or name>"`.
  - None: explain that other Macs will block a downloaded plugin unless it is signed with a Developer ID (paid Apple Developer Program) and notarized, so a share will be **for standalone MPCs only** (the packager leaves the desktop libraries out). Offer to continue that way. Do not suggest ways to disable macOS security.
- Windows: a DLL runs unsigned on the user's own PC, but the packager only includes a Windows desktop library in a share if it is Authenticode signed (`--win-sign`, on Windows, with a code signing certificate). Without one, Windows desktop users are left out of the share.

**Warn the user before any build that signs with a certificate** (`--mac-sign` with a certificate, or `auto` finding exactly one): macOS shows a dialog on their screen, *"codesign wants to sign using key … in your keychain"*, and the build waits until they answer. Tell them in advance, in your own words: "A macOS password prompt will appear: enter your Mac login password and click **Allow** (or **Always Allow** to stop it asking again). If you click Deny, signing fails." Run the build only after saying so, and expect it to take longer than usual (it also fetches a secure timestamp from Apple, so it needs the internet). `--notarize` additionally uploads the plugin to Apple and waits, usually a few minutes; say so too. Ad-hoc signing (the default for local use) shows no dialog. If the dialog is dismissed or denied the build reports "signing failed": ask them to run it again and click Allow.

**Sharing: sign properly, or share for standalone MPCs only.**

Whenever the user wants to share, send, release or publish a plugin that has desktop builds, try to sign it properly first (the `mpc-plugin-local` skill, section 1b, says how: Developer ID + `--notarize` on macOS, optionally Authenticode on Windows) and rebuild with `--desktop`. `tools/package.py` only puts a desktop library in the zip if it is properly signed (macOS: Developer ID **and** notarized; Windows: Authenticode signed); others are left out and it says so. If no signing certificate is available, **the share is for standalone MPCs only**: tell the user plainly that the zip will work on standalone MPCs but not in the MPC desktop software, and why (macOS blocks unsigned downloads; a paid Apple Developer ID is needed). Do not override this with `--allow-unsigned-desktop` unless the user explicitly asks for an unsigned desktop share, and then warn them that Mac users will need a Terminal command to unblock it. Desktop users need MPC software 3.10.2 or later; standalone needs MPC OS 3.10.1 or later.

Read the **"Desktop libraries and code signing"** summary at the end of every `--desktop` build to the user: it says how each library is signed and whether it will work on this computer. If it says the plugin will **not** work here (build failed, signature invalid, or this OS has no MPC software), tell them that and why in plain words; never claim a local install will work when the summary says otherwise. If they asked to build locally and it cannot be done (for example on Linux), say so before building.

## 2. Install locally (only after the user has said yes)

Run these only for an action the user has asked for or agreed to in answer to the offer in 1a. `remove` is the same: ask first.

```
python3 tools/mpc_local.py install plugins/<Name>     # the project's build/ folder; also takes a built folder or a zip
python3 tools/mpc_local.py list
python3 tools/mpc_local.py remove "<name>" --yes
python3 tools/mpc_local.py where                       # the folder, and whether the MPC software is running
```

Plugins go into `<Documents>/MPC 3/VST2 Plugins` (easy for the user to find; `where` prints it). The MPC software also still scans its older Application Support (macOS) / ProgramData (Windows) folders; `list` and `remove` look there too, and `install` warns if an older copy of the same plugin would make it appear twice. `--folder DIR` overrides it. The tool only writes inside it, replaces an existing copy safely, and refuses with an explanation when the plugin has no desktop library for this computer (then rebuild with `--desktop`). Put options after the command.

## 3. Offer, and tell the user how to see it (always, after every install or update)

The tool prints this; repeat it to the user in your own words:

- **MPC software running** → in it choose **Tools > Rescan 'External' Plugins**; the plugin is then under External Plugins in the plugin browser. (For a track that already uses an updated plugin, remove and re-add the plugin.)
- **Not running** → nothing to do; it appears in the plugin list the next time they start MPC 3.

**How it looks there.** The desktop shows the plugin's touch UI at 0.57 of its size, with all pages side by side, in the plugin window and (instruments) Program Edit. If that is cramped (several pages, small text, overlays), offer a desktop layout (`GUI-Popout.json` / `GUI-ProgramEdit.json`): `mpc-plugin-ui` section C and `docs/desktop-gui.md`. After changing a layout, reinstall; if the change does not show, the user restarts MPC 3.

The tool guesses whether MPC is running from the process list; if it says "unknown" or you know better, pass `--running` / `--not-running`. Never quit or restart the user's MPC software yourself. On Windows a loaded plugin cannot be replaced: if the install fails with a permission error, ask the user to close the project or quit MPC 3 and retry.

## Caveats to mention

- The desktop build shows the plugin's `Plugin Skins` like a standalone does (the software reads them from the plugin folder), but this path has been checked with the SDK's tools and the desktop software's source, not on every OS; if a plugin does not appear, run `python3 tools/mpc_local.py list` (it says "NO library for this computer" when the platform entry is missing) and check `python3 tools/validate.py plugins/<Name>`.
- `install` clears the "downloaded" flag (they chose to install it) and repairs a missing macOS signature with an ad-hoc one. If it reports an error it could not fix, relay it.
- Desktop builds are for development and listening on a computer. They are not a substitute for `mpc-plugin-test` or for a test on the real MPC.
