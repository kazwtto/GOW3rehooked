# Classic Magic System

This example demonstrates the v1 mod loader. Its source and build are independent of the GOW3rehooked application build and release. The root-level [independent-magic.mod](independent-magic.mod) is the recovered Windows x64 package.

SHA-256: `c6251569a84348a6f8af37010c7b6f7b27409a23ada11d0465838a6da3faab6e`

| Package | What it changes | Where to start |
| --- | --- | --- |
| [Classic Magic System](independent-magic/) | L1 + D-pad selects a spell independently of the equipped weapon. R2 casts it. The two options control HUD visibility and whether casting requires L1. | [Settings](independent-magic/mod.json) and [input, HUD and audio](independent-magic/src/independent_magic.cpp) |

## Build locally

From `mods-examples/`, with a C++23 toolchain and Python 3:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target mod_packages
```

The build reads the checkout above by default. Set `-DGOW3_SOURCE=<path>` to select another compatible checkout for the API headers and codecs. The native package is produced in `build/packages/mods/`.

## Install

Copy the package to the game directory's `mods/` folder. Only authorize packages you trust. The loader checks the archive's SHA-256 against `_rehooked_/settings/trusted-modules.txt` for local approvals. With the game closed, add one trusted hash per line, then enable the package in **Mods** and restart. Highlight the mod and press **START / Options** to edit its settings.

See the [source](independent-magic/src/independent_magic.cpp), [manifest](independent-magic/mod.json), [test sources](tools/) and [loader API](../src/main/mod_api.h).

## Add a mod

Use a stable ID for the directory, manifest and CMake target. The following example logs a message during installation without changing any game behavior.

```text
mods-examples/
  hello/
    mod.json
    src/
      hello.cpp
```

**`hello/mod.json`**

```json
{
    "schema": 1,
    "id": "hello",
    "version": "0.1.0",
    "module": "v1",
    "name": "Hello",
    "name_pt": "Olá"
}
```

**`hello/src/hello.cpp`**

```cpp
// SPDX-License-Identifier: GPL-2.0-or-later
#include "module.h"

MOD_EXPORT bool Gow3InstallV1(const Gow3::Mods::HostV1* api, const char*,
                             void*, Gow3::Mods::Register, Gow3::Mods::EventsV1*) {
    constexpr char message[] = "Hello from the mod";
    api->log(message, sizeof(message) - 1);
    return true;
}
```

Add `gow3_module(hello hello)` beside the other module targets in [CMakeLists.txt](CMakeLists.txt). The second argument names the source file without its extension. Add `hello` to the dependencies of `mod_packages` too. The [packager](tools/)package_mods.py) discovers each `*/mod.json` when run without `--only` and expects each library to exist.

Repeat the single-mod commands above with `hello` in place of `independent-magic`. The game executable can stay unchanged as long as it supports the [v1 API](../src/main/mod_api.h).

### Manifest and resources

- The [manifest reader](../src/main/mods.cpp) accepts a flat object. Use the number `1` for `schema` and strings for other values. Keep strings within 128 UTF-8 bytes and avoid escapes. Use a short lowercase ID with digits and hyphens. The loader reserves `config` and the `data-` prefix.
- Declare up to six boolean options in sequence starting with `option1`. Give each a unique key, an English label in `option1_en` and an optional Portuguese label in `option1_pt`. Read it with `api->setting("hello", "option_key")`. The menu stores preferences in `_rehooked_/settings/mod.<id>.cfg`.
- Put private PNGs in `independent-magic/textures/`. The manifest maps them to `textures/independent-magic/` inside the archive.
- The `previous` and `previous2` fields migrate legacy selections. Omit them in new mods. They are unrelated to SHA-256 approval.

### Runtime contract

The [loader](../src/main/mods.cpp) opens the platform library at the package root (`module.dll` on Windows or `module.so` on Linux). The [hook dispatcher](../src/patches/hooks.cpp) calls `Gow3InstallV1` before the first guest instruction. The second argument is the UTF-8 path to the module's resource directory. Copy the path if you need it later.

Register only the callbacks you need. Listeners run in ascending priority order. Preserve changes that earlier listeners made to shared resources such as the HUD atlas.

Check game-specific assumptions before requesting hooks. Return `false` if the build is incompatible. The dispatcher discards that installation's pending hook requests and callbacks. Keep allocations owned by the side that created them and prevent exceptions from crossing the module boundary.

## Diagnose a package

Launch with `--debug` and check `_rehooked_/gow3.log` after restarting with the mod enabled.

| Log entry | What to check |
| --- | --- |
| `Native package has no matching entry in trusted-modules.txt` | Compare the installed archive's SHA-256 with your local approval. Repacking changes the digest when the contents change. |
| `Mods: loaded hello` | The library loaded. If no installation message follows, check that the library exports `Gow3InstallV1` with C linkage. |
| `Mod declined this build: hello` | The entry point returned false. Check its compatibility tests before changing any hook sites. |
| `Installed native mod: hello` | The dispatcher accepted the module. The example should also print `Hello from the mod`. |


Run the standalone C++23 checks in [tools](tools/) for input rules and the HUD atlas.
