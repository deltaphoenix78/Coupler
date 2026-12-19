---
name: mpc-plugin-build
description: Build an MPC plugin project into the deployable "<Manufacturer> - VST - <Name>" folder (native + 32-bit ARM + 64-bit ARM), and fix compiler, linker, toolchain and validation errors. Use whenever a plugin needs compiling or a build fails.
---

# Build

```
python tools/build.py plugins/<Name>            # everything: native, arm32, arm64, skins, version.xml, validate
python tools/build.py plugins/<Name> --target native   # quick compile check + params.json + skins
python tools/build.py plugins/<Name> --desktop  # everything above + the MPC desktop software (macOS/Windows, Intel/ARM)
python tools/build.py plugins/<Name> --debug    # -O0 -g for the native build when debugging
```

The first run may install the Zig cross compiler into `.sdk-tools/` (one-time download). `--toolchain gcc` uses installed `arm-linux-gnueabihf-g++` / `aarch64-linux-gnu-g++`; `--toolchain docker` uses `tools/docker/Dockerfile`.

Output: `plugins/<Name>/build/<Manufacturer> - VST - <Name>/` with `plugin.json`, `version.xml`, `VST/<slug>-arm32.so`, `VST/<slug>-arm64.so`, `Plugin Skins/`, and `Content/` (verbatim copy of the project's `Content/`, if it has one).

## Fixing failures

- **Compiler errors**: read them verbatim; they are from Clang. Usual causes: wrong framework method names (check `framework/mpc_plugin.h`), missing `#include`, narrowing conversions in `{}` initialisers, unused-variable warnings are not errors.
- **Linker `undefined symbol`**: a library or OS function that the MPC does not provide. Only the C and C++ standard libraries are available; compile third-party DSP sources into `src/`.
- **Validator errors**: the message says what to change (`uid` mismatch, folder name, `numOutputs`, glibc too new, missing export). `uid` in `plugin.json` must equal `MPC_FOURCC(...)` in the C++; `name`/`manufacturer` in `plugin.json` must equal `PluginInfo::name`/`vendor`.
- **Host-sim dump fails** (so no `params.json`): the plugin crashes at load. Run `.sdk-tools/host_sim build/native/<slug>.dylib test --verbose` to see which opcode.
- **Zig missing / no network**: install Zig from ziglang.org, put it on PATH or set `ZIG=`.

Build until there are no errors and the validator prints only OK lines (warnings acceptable if understood). Then run the `mpc-plugin-test` skill, and afterwards ASK whether they want an install (never install without a yes) (this computer if built with `--desktop`; a standalone MPC on the network always) from the `mpc-plugin-local` skill, section 1a. The MPC desktop software must be 3.10.2 or later.

Details: `docs/building.md`.

## Desktop builds (the MPC software on a Mac or Windows PC)

Offer the user the choice before building: **standalone MPCs only** (the default) or **standalone + desktop** (`--desktop`). `--desktop` adds `VST/macOS-arm64/<Name>.vst`, `VST/macOS-intel64/<Name>.vst`, `VST/windows-intel64/<slug>.dll` and `VST/windows-arm64/<slug>.dll` to the same output folder and lists them in its `plugin.json` (`macOS-arm64`, `macOS-intel64`, `windows-intel64`, `windows-arm64`). `--desktop-platforms this` (or a comma list) builds fewer.

Zig cross-compiles all four from any computer (a Mac builds the Windows DLLs too); only this computer's own library can be run here. With `--toolchain gcc|docker` only this computer's platform is built. Then use the `mpc-plugin-local` skill to install it into the MPC software on this computer. Code signing is automatic (ad-hoc for local use; `--mac-sign`, `--notarize`, `--win-sign`, `python tools/signing.py`): follow the `mpc-plugin-local` skill, and relay the build's signing summary to the user. Desktop builds do not replace the `host_sim` checks or a test on the real MPC. Details: `docs/building.md`.
