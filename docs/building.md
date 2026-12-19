# Building for the MPC

The MPC runs Linux on ARM. You cross-compile two shared libraries from one source file: a 32-bit ARM build and a 64-bit ARM build. The SDK's build script does all of this with one command; this page explains what it does and the alternatives.

## The one command

```
python tools/build.py plugins/MyPlugin
```

This:

1. Compiles a **native** build for your own computer (`build/native/`) and runs the host simulator against it to extract the parameter list (`build/params.json`).
2. Cross-compiles **arm32** and **arm64** builds into the output folder `build/<Manufacturer> - VST - <Name>/VST/`.
3. Copies `plugin.json`, generates (or copies) the `Plugin Skins`, copies the project's `Content/` folder (samples, wavetables, ...) if there is one, writes `version.xml`.
4. Runs the validator.

Options: `--no-presets` (skip making `Presets/` from `presets/presets.json`), `--target native|arm32|arm64|all`, `--desktop`, `--desktop-platforms all|this|<list>`, `--debug`, `--no-ui`, `--no-validate`, `--toolchain zig|gcc|docker`, `--define NAME=VALUE`, `--verbose`.

### Desktop builds for the MPC software on your computer (`--desktop`)

```
python tools/build.py plugins/MyPlugin --desktop                      # standalone MPCs + all four desktop platforms
python tools/build.py plugins/MyPlugin --desktop --desktop-platforms this   # + only this computer (quicker)
python tools/build.py plugins/MyPlugin --desktop --desktop-platforms macOS-arm64,windows-intel64
```

Without `--desktop`, only the standalone (ARM Linux) libraries are built. With it, the same output folder also gets one library per desktop platform and `plugin.json` in that folder gains the matching keys:

| `plugin.json` key | Library | For |
|---|---|---|
| `macOS-arm64` | `VST/macOS-arm64/<Name>.vst` | MPC software on Apple silicon Macs |
| `macOS-intel64` | `VST/macOS-intel64/<Name>.vst` | MPC software on Intel Macs |
| `windows-intel64` | `VST/windows-intel64/<slug>.dll` | MPC software on 64-bit Intel/AMD Windows |
| `windows-arm64` | `VST/windows-arm64/<slug>.dll` | MPC software on ARM Windows |

The standalone MPCs ignore these keys, and the desktop software ignores `file32`/`file64`, so one folder works everywhere. A macOS entry is a `.vst` bundle (the library plus an `Info.plist`, ad-hoc signed); the plugin's `Content/` and `Plugin Skins/` stay in the plugin folder, and `mpc_resources.h` finds them there.

**Any computer can build all of them.** The Zig toolchain is a cross compiler with the Windows (MinGW) and macOS system headers and libraries built in, so a Mac builds the Windows DLLs, Windows builds the macOS bundles, and so on, with no extra installs. (The `gcc` and `docker` toolchains have no desktop cross compilers; with them `--desktop` only builds this computer's own platform.) What a cross build cannot do is *run* the result: only the library for your own computer can be loaded in a host here to test it. See *Code signing* below for what signing is needed.

To try the desktop build in the MPC software, use `python tools/mpc_local.py install plugins/MyPlugin` (see `docs/install-and-test.md`). The `.vst` bundle and `.dll` also work in other VST2 hosts (copy the bundle to `~/Library/Audio/Plug-Ins/VST/`, the DLL beside the host's VST2 plugins), but there is no touch UI there: the host shows its own parameter list.

### Code signing

| | Trying it on your own computer | Sharing it with other people |
|---|---|---|
| **macOS** | Nothing to do. The build ad-hoc signs the libraries (free, automatic). The MPC software is built with library validation off (`build/Mac/MPC.entitlements`: `disable-library-validation`), so it accepts any *valid* signature; Apple silicon refuses code with none. | A downloaded plugin carries a quarantine flag and macOS blocks it unless it is signed with a **Developer ID Application** certificate (paid Apple Developer Program) *and* notarized. Without that, the zip's `INSTALL.txt` gives Mac users one Terminal command (`xattr -dr com.apple.quarantine ...`) that unblocks it. |
| **Windows** | Nothing to do: Windows loads an unsigned DLL. | Optional. A signature avoids "unknown publisher" warnings and is needed only on PCs with Smart App Control or a strict policy. |

Options (with `--desktop`):

```
python tools/signing.py                        # what certificates this computer has, and what the build would do
--mac-sign auto|adhoc|none|<certificate>       # default auto
--notarize <profile>                           # with a Developer ID: notarize and staple (macOS only)
--win-sign auto|none|<thumbprint>              # default auto (Windows only; uses signtool)
```

`auto` uses a Developer ID certificate (macOS) or code signing certificate (Windows) only when there is **exactly one**; with several (say a company's and a personal one) it will not guess, signs ad-hoc / not at all, and says which certificates it found so you can choose with `--mac-sign "<name or SHA-1>"`. Create the notarization profile once with `xcrun notarytool store-credentials <name>`. Signing needs the operating system's own tool, so macOS libraries are only signed with a certificate on a Mac and Windows DLLs only on Windows; a build on another system still works for trying out (the linker ad-hoc signs the arm64 macOS library, and Intel Macs and Windows load unsigned code) and the build summary says so. At the end of a `--desktop` build the summary states how each library is signed and whether the plugin will work on this computer, and if not why. Signing with a certificate makes macOS show a keychain dialog ("codesign wants to sign using key ..."): enter your login password and click Allow (or Always Allow). `package.py` only puts a desktop library into a shared zip if it is properly signed (macOS: Developer ID and notarized; Windows: Authenticode); otherwise it leaves it out and the zip is for standalone MPCs only (`--allow-unsigned-desktop` overrides). `mpc_local.py install` also repairs a missing macOS signature with an ad-hoc one and clears the download flag. The Developer ID signing path was tested here; notarization and Windows signing were written against the tools' documented behaviour but not run (no notary profile or Windows machine was available).

## Toolchain: zig (default, recommended)

The SDK uses [Zig](https://ziglang.org) as a cross compiler because it is a single download that works the same on macOS, Windows and Linux, needs no Docker, no sysroots, and can target a specific glibc version. `zig c++` is Clang under the hood. The C++ runtime (LLVM's libc++) is linked statically, so the resulting `.so` depends only on the C library that every MPC has.

`build.py` finds `zig` on your PATH, or installs the `ziglang` Python package into `.sdk-tools/zigenv` inside the SDK on first use (a one-time ~50 MB download). You can also install Zig any other way and put it on your PATH, or point `ZIG=/path/to/zig`.

Exact flags used, so you can reproduce them by hand:

```
# 32-bit ARM (MPC X, Live, Live II, One, One+, Key 61, Key 37, Force)
zig c++ -target arm-linux-gnueabihf.2.31 -mcpu=cortex_a17 \
  -std=c++17 -O2 -fPIC -shared -fvisibility=hidden -fvisibility-inlines-hidden \
  -ffunction-sections -fdata-sections -Wall -Wextra \
  -I<sdk>/framework -I<project>/src \
  -Wl,--gc-sections -Wl,-s -Wl,--version-script=<sdk>/tools/exports.map \
  -o "<out>/VST/<slug>-arm32.so" <project>/src/*.cpp

# 64-bit ARM (MPC Live III, MPC XL, later 64-bit products)
zig c++ -target aarch64-linux-gnu.2.31 -mcpu=cortex_a55 ...same flags... -o "<out>/VST/<slug>-arm64.so" <project>/src/*.cpp

# Native (for the host simulator)
zig c++ -std=c++17 -O2 -fPIC -shared -I<sdk>/framework -I<project>/src -o build/native/<slug>.dylib <project>/src/*.cpp
```

Why those targets:

- `.2.31` pins the glibc version the binary will ask for. Every supported MPC has glibc 2.39 or newer in MPC OS 3; 2.31 leaves plenty of headroom and also works on older MPC OS 2.x units should they ever gain the feature.
- `cortex_a17` and `cortex_a55` are the lowest-common CPU of each family. Do not use `-mcpu=native` or newer cores.
- `-fvisibility=hidden` plus the version script makes `VSTPluginMain` the only exported symbol, which avoids clashes with the host's own C++ runtime.

## Toolchain: GNU cross compilers

If you prefer GCC, Debian/Ubuntu packages work:

```
sudo apt install g++-arm-linux-gnueabihf g++-aarch64-linux-gnu
python tools/build.py plugins/MyPlugin --toolchain gcc
```

Flags: `-march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard` for arm32, `-march=armv8-a` for arm64, plus `-static-libstdc++ -static-libgcc -fvisibility=hidden`. Use a distribution whose glibc is 2.39 or older (Debian 12 "bookworm", Ubuntu 22.04/24.04 are fine; Debian 13 and Ubuntu 24.10+ ship a newer glibc and the binaries will not load). The Arm GNU Toolchain 13.x releases also work with the same caveat.

## Toolchain: Docker / Podman

`tools/docker/Dockerfile` builds a Debian bookworm image with both GNU cross compilers. `python tools/build.py plugins/MyPlugin --toolchain docker` runs the GCC build inside it.

## Rules the validator enforces

- ELF 32-bit ARM for `file32`, ELF 64-bit AArch64 for `file64`.
- For each desktop key present: a 64-bit Mach-O of the right CPU inside a `.vst` bundle with an `Info.plist`, or a PE DLL of the right CPU, exporting `VSTPluginMain`.
- `VSTPluginMain` exported.
- Only `libc`, `libm`, `libpthread`, `libdl`, `librt`, `libgcc_s` and the dynamic loader as dependencies. A dynamic `libstdc++` dependency is a warning.
- Highest required glibc symbol version ≤ 2.39 (warning above 2.36); `GLIBCXX` ≤ 3.4.32 if present.

Run it by hand with `python tools/validate.py plugins/MyPlugin`.

## Debug builds

`--debug` compiles with `-O0 -g` and no stripping. The MPC prints nothing from your plugin unless you write to `stderr`, which ends up in the system log; the practical way to debug DSP is the host simulator on your own machine (`docs/install-and-test.md`).

## Using other plugin frameworks

You do not need JUCE, DPF or iPlug2, and the SDK does not support them out of the box: they need their own VST2 headers (JUCE requires Steinberg's, which can no longer be licensed) and GUI dependencies that do not exist on the MPC. The SDK framework is a few hundred lines, header-only, and covers everything the MPC host uses. If you port existing DSP code, keep the DSP and drop the framework glue.
