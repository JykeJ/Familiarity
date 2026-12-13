# Third-party notices

Familiarity's own code and content are licensed GPL-3.0-or-later (see LICENSE). It builds on the work below.

## Included in this repository

| File(s) | Component | Notes |
| --- | --- | --- |
| `src/vendor/skyrimnet/PublicAPI.h`, `PublicAPIMemoryQuery.h`, `PublicAPIDiaryQuery.h` | SkyrimNet public C++ API headers | MIT, Copyright 2025-2026 Fateless.Ai. The headers are explicitly MIT licensed so they can be included in any mod, open or closed source; SkyrimNet itself is not open source. See https://github.com/MinLL/SkyrimNet-GamePlugin |
| `mod/` (the SkyrimNet content bundle: `manifest.json`, the settings `manifest.yaml`, the prompt files and the default `config.json`) | Familiarity authored content | GPL-3.0-or-later. Uses vanilla record templates and form references; no Bethesda assets are redistributed. |

Familiarity ships no ESP/ESM, no BSA/BA2 and no Papyrus scripts.

## Linked into Familiarity.dll, or used at build time

| Component | What it is | License / notes |
| --- | --- | --- |
| CommonLibSSE-NG (alandtse/CommonLibVR, branch ng) | SKSE plugin framework | GPL-3.0-or-later WITH Modding Exception AND GPL-3.0 Linking Exception; see https://github.com/alandtse/CommonLibSSE-NG (COPYING.txt and EXCEPTIONS.md). |
| spdlog | logging | MIT |
| fmt | formatting | MIT |
| nlohmann/json | JSON for the mirror and the settings bridge | MIT |
| DirectXMath | CommonLib dependency | MIT |
| DirectXTK | CommonLib dependency | MIT |
| rapidcsv | CommonLib dependency | MIT |
| Xbyak | CommonLib dependency (listed in vcpkg.json) | BSD-2-Clause |
| CommonLib's bundled third-party components (for example hde64) | Bundled with CommonLibSSE-NG | See CommonLibSSE-NG's COPYING.txt, EXCEPTIONS.md and licenses/ directory. |
| Microsoft Visual C++ runtime | the DLL links the C/C++ runtime **statically** (`MultiThreaded`), so there is no separate Microsoft Visual C++ Redistributable install | Microsoft Visual C++ runtime terms |

## Runtime requirements (installed by the player, not redistributed)

SKSE64 for SE/AE or SKSEVR for VR (matching the game version), Address Library for SKSE Plugins, SkyrimNet 1.3.1 or newer (plugin API v12 or newer), and PapyrusUtil SE (StorageUtil; maintained by exiledviper, original by meh321; https://www.nexusmods.com/skyrimspecialedition/mods/13048; source https://github.com/eeveelo/PapyrusUtil). Each is the work of its own authors and under its own terms.

The Elder Scrolls V: Skyrim is (c) Bethesda Softworks / ZeniMax Media. This is an unofficial fan modification. SkyrimNet is the work of Fateless.Ai; Familiarity is an independent add-on and not part of SkyrimNet.
