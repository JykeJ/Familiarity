# Building Familiarity

Familiarity is an SKSE plugin for Skyrim Special Edition / Anniversary Edition. This
build produces `Familiarity.dll`, a native SKSE plugin that uses SKSE, the Address
Library, PapyrusUtil (StorageUtil) and the SkyrimNet runtime. It links the C/C++
runtime statically, so no separate Visual C++ Redistributable is needed.

## Prerequisites

- Visual Studio 2022 with the **C++** workload (MSVC v143).
- CMake >= 3.21.
- vcpkg: bootstrap it, then set the `VCPKG_ROOT` environment variable to your vcpkg
  folder (for example `C:\path\to\vcpkg`).
- git.

The `ninja` and `ninja-release` presets additionally need Ninja (bundled with Visual
Studio) and must be run from a Visual Studio Developer Command Prompt. The `vs2022`
presets need no special shell.

## Dependency: CommonLibSSE-NG

From the repo root:

```
git clone -b ng --recurse-submodules https://github.com/alandtse/CommonLibVR.git refs/CommonLibVR
```

The `openvr` submodule is required. You can clone it elsewhere and pass
`-DFAMILIARITY_COMMONLIB_DIR="<that path>"` to CMake instead.

## Build (presets)

Visual Studio 2022, RelWithDebInfo (local debugging):

```
cmake --preset vs2022
cmake --build --preset vs2022
```

Visual Studio 2022, Release (the release build):

```
cmake --preset vs2022
cmake --build --preset vs2022-release
```

Ninja, from a Developer Command Prompt:

```
cmake --preset ninja
cmake --build --preset ninja
```

Ninja Release:

```
cmake --preset ninja-release
cmake --build --preset ninja-release
```

## Build (manual equivalent)

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-static
cmake --build build
```

Under PowerShell, set the environment variable first with `$env:VCPKG_ROOT = "C:\path\to\vcpkg"`.

## Output

The `vs2022` presets place the build under `build/vs2022/`; the Ninja presets under
`build/ninja/` and `build/ninja-release/`. The DLL is `Familiarity.dll`:

- RelWithDebInfo: `build/vs2022/RelWithDebInfo/Familiarity.dll`
- Release: `build/vs2022/Release/Familiarity.dll`

A `.pdb` is produced alongside each build for local debugging. **Do not ship the PDB.**

## Installing

Copy `Familiarity.dll` into `<game>/Data/SKSE/Plugins/` (or into an MO2 mod's
`SKSE/Plugins/`), together with the contents of the repo's `mod/` tree.

## Optional deploy

Configure with `-DFAMILIARITY_MOD_DIR="C:/path/to/mods/Familiarity"` (an MO2 mod folder
root):

```
cmake --preset vs2022 -DFAMILIARITY_MOD_DIR="C:/path/to/mods/Familiarity"
```

The build then copies the DLL (and its PDB when present) into `<mod>/SKSE/Plugins/` and
the repo's `mod/` tree into `<mod>/`. An empty value (the default) means no deploy and
the build artifacts stay in the build tree.

There is no GitHub Actions workflow; builds are run locally.
