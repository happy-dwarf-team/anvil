# Anvil SDK

Everything a plugin repository needs to build an [Anvil](https://github.com/happy-dwarf-team/anvil)
plugin for Europa Universalis IV 1.37.5 (plugin API 2), for Windows x64 with
MSVC (Visual Studio 2022) and CMake 3.25 or newer.

| Path | What |
| --- | --- |
| `include/anvil/anvil_plugin.h` | the plugin API (plain C11) |
| `include/anvil/anvil.hpp` | the C++20 wrapper over it |
| `include/anvil/anvil_symbols.hpp` | the types `symbols.gen.hpp` is made of |
| `include/anvil/anvil_game.h` | the service and events of the standard plugin `anvil-game` (C11) |
| `include/anvil/anvil_panel.h` | `anvil-overlay.panel` v1, windows of plugins in the overlay (C11, Anvil 1.11 and later) |
| `include/anvil/anvil_input.h` | `anvil-overlay.input` v1, keys and mouse buttons for plugins (C11, Anvil 1.18 and later) |
| `include/anvil/anvil_map.h` | `anvil-map.modes` v1, map modes of plugins, from the standard plugin `anvil-map` (C11, Anvil 1.16 and later) |
| `include/anvil/anvil_script.h` | `anvil-script.effects` v1 (Anvil 1.16) and v2 (Anvil 1.29, effects that take a block), `anvil-script.day_end` v1 (Anvil 1.18) `anvil-script.scripted_effects` v1 (Anvil 1.29) and `anvil-script.triggers` v1 (Anvil 1.29), from the standard plugin `anvil-script` (C11) |
| `include/anvil/anvil_log_throttle.h` | `anvil-log-throttle.messages` v1, the table of the throttled logs' messages with their counts, from the standard plugin `anvil-log-throttle` (C11, Anvil 1.20 and later) |
| `include/anvil/anvil_benchmark.h` | `anvil.benchmark` v1, the core's service for plugin fields in the start-up benchmark (C11, Anvil 1.4 and later) |
| `include/anvil/anvil_benchmark.hpp` | the C++20 wrapper over it |
| `include/anvil/anvil_modset.h` | `anvil.modset` v1, the core's service with the enabled mods and the plugin's settings profile (C11, Anvil 1.28 and later; ADR 0015) |
| `bin/anvil.exe` | `anvil gen`, `anvil check`, `anvil port` and `anvil load-test` |
| `tools/symbols-to-digest.py` | turns the `bytes` of a `symbols.toml` into `sha256`, `size` and `any` before a commit (Python 3.11 or newer; Anvil 1.28 and later). From 1.29, `anvil check --fill` does this and more: it also fills `sha256` from eu4.exe for a symbol that gives `rva` and `size` |
| `cmake/AnvilPluginConfig.cmake` | the `AnvilPlugin` CMake package |
| `third-party/` | licenses of the code compiled into `anvil.exe` |

## Use

In the plugin repository's `CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.25)
project(my_plugin LANGUAGES CXX)

include(FetchContent)
FetchContent_Declare(anvil_sdk
    URL https://github.com/happy-dwarf-team/anvil/releases/download/v<version>/anvil-sdk-windows-x64.zip
    URL_HASH SHA256=<hash from SHA256SUMS.txt of the release>)
FetchContent_MakeAvailable(anvil_sdk)

anvil_add_plugin(my_plugin SOURCES src/plugin.cpp)
```

With an unpacked archive, `find_package(AnvilPlugin REQUIRED)` does the same:
configure with `-DAnvilPlugin_DIR=<sdk>/cmake` (or put the folder in
`CMAKE_PREFIX_PATH`).

`anvil_add_plugin(<target> SOURCES <files>...)` reads `plugin.toml` next to the
`CMakeLists.txt` (`id`, `entry`, `symbols`, `settings`, `api`), then:

- runs `anvil gen` on `symbols.toml` at build time (`symbols.gen.h`, `symbols.gen.hpp`;
  a source file that includes one exports the list's symbols fingerprint, which Anvil
  1.29 and later compare with `symbols.toml` before loading the DLL) and on `settings.toml` (`settings.gen.h`, `settings.gen.hpp`: `CFG_<NAME>` in C,
  `cfg::<name>.get()` in C++),
- builds `<entry>.dll` with the static CRT, C++20 (C11 for C sources) and `/W4`,
- lays out `<build>/plugin/<id>/` with `plugin.toml`, `symbols.toml`, `settings.toml`
  (when the manifest names one), `translations/*.toml` (the plugin translations, when
  there are any; design §5.4) and the DLL, the same for every configuration.

It also adds:

- `<target>-check`: `anvil check <plugin folder>`. Without `EU4_EXE` it checks the
  schemas and that `symbols.lock` is current (what CI can do without the game). With
  `-DEU4_EXE=<path to eu4.exe>` it verifies the symbols against that game and
  rewrites `symbols.lock`; commit the lock.
- `<target>-load-test`: `anvil load-test <plugin folder>` on the built folder: Anvil's
  loader plans a start with it, verifies `symbols.toml` and runs `anvil_plugin_load`
  with the real host table, without the game. Against `EU4_EXE` when it is set, else
  against a synthetic image laid out from `symbols.toml`. Exit 1 when the plugin does
  not load or logs an error.
- `<target>-deploy`, when `EU4_DIR` is set: copies the plugin folder to
  `<EU4_DIR>/anvil/plugins/<id>`.

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DEU4_EXE="C:/…/eu4.exe" -DEU4_DIR="C:/…/Europa Universalis IV"
cmake --build build --config Release
cmake --build build --config Release --target my_plugin-check
cmake --build build --config Release --target my_plugin-deploy
```

CI: build, then `anvil check <plugin folder> --format github` (from
`bin/anvil.exe`) prints annotations on the repository's files, and
`anvil load-test <built plugin folder> --format github` fails the job when the plugin
does not load (`--all-modules` turns every module on; `--with <folder>` adds a plugin
it requires).

### A plugin with modules, rebuilt with the 1.29 SDK

In C++ and in Rust the host a callback gets by itself (`anvil::Host{}`,
`Host::current()`) is now the module's when a module's host registered the
callback (a mid hook, a block replacement, an event or setting handler). A hook
or subscription made there belongs to the module, so it stops when Anvil or the
player turns the module off. Built with an older SDK, the plugin itself owned it.
Keep a copy of the plugin's own host for what should outlive the module.

## Rust

A Rust plugin is a `cdylib` that depends on the safe crate
[`anvil-sdk`](https://crates.io/crates/anvil-sdk) (library `anvil`) and says
`anvil::plugin!(MyPlugin);`. Its adapters catch panics in every callback, and it
wraps the services Anvil ships (`anvil::game`, `anvil::world`, `anvil::panel`,
`anvil::benchmark`). The raw API, the same version as the release, is
[`anvil-sys`](https://crates.io/crates/anvil-sys). `bin/anvil.exe gen --lang rust
symbols.toml <out-dir>` writes `symbols.gen.rs`: symbol ids, a function type per
`signature`, the values and the symbols fingerprint's export (include the file once
per crate); `--lang rust-sdk` adds `sym::typed` (each symbol with its kind, a
function with its type for anvil-sdk's safe `Host::hook_symbol`) and, for a
`settings.toml`, `cfg::typed` (each setting with its value type, for
`Host::setting`). `examples/hello-rust` (hooks on declared symbols, with
a `build.rs`) and `examples/panel-rust` (the world service and an overlay panel,
no game addresses) are in the repository and in the release package, under
`anvil/docs/examples`; link the C runtime statically
(`-C target-feature=+crt-static`). See
[docs/design.md §9](../docs/design/09-plugin-api.md#9-plugin-api-2).

Release assets come with `SHA256SUMS.txt` and a build attestation
(`gh attestation verify anvil-sdk-windows-x64.zip -R happy-dwarf-team/anvil`).
The archive is tied to the Anvil release it comes from; a plugin whose
`plugin.toml` says another `api` is refused at configure time.
