# Anvil

[![build](https://github.com/happy-dwarf-team/anvil/actions/workflows/build.yml/badge.svg?branch=main)](https://github.com/happy-dwarf-team/anvil/actions/workflows/build.yml)
[![Latest release](https://img.shields.io/github/v/release/happy-dwarf-team/anvil)](https://github.com/happy-dwarf-team/anvil/releases/latest)
[![License: MIT](https://img.shields.io/github/license/happy-dwarf-team/anvil)](LICENSE)

**Plugins for Europa Universalis IV, without touching `eu4.exe`.** Anvil is a `version.dll`
that sits next to the game. Windows loads it with EU4, it passes every `version.dll` call on
to the system copy, and it loads native plugins that make the game faster, add features or
help modders. Steam updates and "Verify integrity of game files" keep working, and without
`version.dll` the game starts vanilla.

**Install guide, plugin catalog and docs for plugin authors:
[anvil.happydwarf.dev](https://anvil.happydwarf.dev).**

## Requirements

- EU4 1.37.5 on Windows 64-bit: the Steam build, or the GOG builds 1.37.5.2 and 1.37.5.0.
- A plugin that uses game addresses lists the builds it supports in its `symbols.toml` and
  loads only on those. Plugins that use no game addresses load on any build.

## Plugins

The [plugin catalog](https://anvil.happydwarf.dev/plugins/) has the install guide of each.
The Manager's Catalog tab installs them from [`catalog/plugins.json`](catalog/plugins.json).

| Plugin | What it does | Steam Workshop |
| --- | --- | --- |
| [Bellows](https://github.com/happy-dwarf-team/bellows) | Faster start-up and simulation, with no change to game files or rules | [item](https://steamcommunity.com/sharedfiles/filedetails/?id=3823747170) |
| [Tongs](https://github.com/happy-dwarf-team/tongs) | Scripts and agents control a running game through a local pipe, with an MCP server | [item](https://steamcommunity.com/sharedfiles/filedetails/?id=3826695093) |
| [Hamweard](https://github.com/happy-dwarf-team/hamweard) | Back from a campaign to the main menu without restarting the game | [item](https://steamcommunity.com/sharedfiles/filedetails/?id=3832650792) |
| [Mei](https://github.com/happy-dwarf-team/mei) | Chinese, Japanese and Korean text for translation mods | [item](https://steamcommunity.com/sharedfiles/filedetails/?id=3832685486) (carries the fonts) |

[Etch](https://etch.happydwarf.dev/), a preview for EU4 interface mods in Visual Studio Code,
also runs on Anvil: it plays a private copy of the game with pinned builds of Anvil,
`anvil-game`, Bellows and its own plugin. It is not in the catalog.

## Install

Download a release from [releases/latest](https://github.com/happy-dwarf-team/anvil/releases/latest).

- **With Anvil Manager:** run `AnvilManager.exe`. It finds the game through Steam or GOG, or
  asks for the folder with `eu4.exe`, and **Install Anvil** copies `version.dll`, the standard
  plugins and the Manager there. From then on start the Manager from the game folder; **Add to
  the Start menu** on its Anvil tab makes that one click.
- **By hand:** extract `anvil-windows-x64.zip` into the game folder. To uninstall, delete
  `version.dll`, `AnvilManager.exe` and the `anvil` folder.

Releases are not code-signed. Check a download against `SHA256SUMS.txt` (`Get-FileHash <file>`
in PowerShell; the zip has its own list for the extracted files), or verify its build
attestation with `gh attestation verify <file> --repo happy-dwarf-team/anvil`. Windows
SmartScreen may ask once ("More info" → "Run anyway"), and an antivirus may flag
`version.dll` because it is a proxy DLL; such false positives can go to Microsoft's
[WDSI submission](https://www.microsoft.com/wdsi/filesubmission) page.
[Is it safe?](https://anvil.happydwarf.dev/docs/safety/) says what Anvil and a plugin can do on
your computer.

## Anvil Manager

`AnvilManager.exe` installs and manages everything outside the game:

- **Anvil tab:** install, update (run the newer release's Manager), **Repair** and
  **Uninstall Anvil**. Uninstalling keeps your plugins, their settings and
  `anvil/anvil.toml` unless you tick **Also remove my plugins…**.
- **Catalog tab:** installs or updates the team's plugins with one click. It downloads the zip
  the list pins, installs it only if its SHA-256 matches, and first shows what `anvil check`
  finds. If you agreed to the release check, it reads the catalog and the team's list at start
  and shows which installed plugins have an update; nothing is downloaded or approved until you
  click ([ADR 0002](docs/adr/0002-manager-plugin-catalog.md),
  [ADR 0006](docs/adr/0006-catalog-check-at-start.md),
  [ADR 0016](docs/adr/0016-team-reviewed-plugin-list.md)).
- **Plugins tab:** your plugins, the ones that come with enabled mods and Anvil's own. Turn a
  plugin or a module on or off, see where it runs (ironman, multiplayer) and edit its
  settings. A plugin can also be installed from its release zip, checked against your
  `eu4.exe` first.
- **Benchmark tab:** times game starts without a plugin and with it, in a series of starts
  that quit by themselves, and shows cold starts apart. The report reaches the maintainers
  only if you click **Send** after reading it ([privacy](docs/benchmark-privacy.md),
  [specification](docs/spec/benchmark-v1.md)).
- **Log tab:** crash reports and `anvil.log`. **Copy a problem report** puts what a bug report
  needs on the clipboard: versions, the game build, the plugins and why any was skipped, the
  newest crash report, the end of `anvil.log`, the game folders Steam and GOG list and which
  one the Manager uses, an `eu4.exe` running from another folder, and a last game without
  Anvil. Your game folder, user folder and Windows user name are left out, and nothing is
  uploaded.
- **Replace EU4DLL:** Anvil replaces EU4DLL and EU4 Unicode Patch (Mei shows Chinese, Japanese
  and Korean text instead). Their files move to `anvil-legacy-backup/` in the game folder, and
  **Restore … from the backup** in the uninstall puts them back. Another mod's `version.dll` is
  replaced only if you tick the box, and goes to the same backup.
- **Start the game** through Steam, or through the Paradox launcher in a GOG install. While the
  game runs, the Manager only shows. It warns when the game runs from another folder than the
  one Anvil is in (**Switch to that folder**), or when a game from its folder ran without
  Anvil.

## In the game

- A small **Anvil x.y.z** badge on the left of the main menu shows that Anvil runs. Click it,
  or press `Ctrl+Shift+F12`, to open the **Anvil panel**: the crash report, the log,
  and a Plugins tab like the Manager's (switches, ironman and multiplayer opt-ins, settings,
  approval of plugins from mods).
- **Restart game** above the panel's plugin list restarts EU4 with the same launch options and mods. A
  campaign closes as at Exit to Menu (ironman is saved); in multiplayer the button is off
  ([ADR 0012](docs/adr/0012-game-restart.md)).
- Notices tell you about plugins that did not load, the previous crash and safe mode. If you
  agree to the release check, the game tells you when a newer Anvil is out, with a link;
  nothing is downloaded ([ADR 0005](docs/adr/0005-release-check-in-the-game.md)).
- The overlay draws on EU4's Direct3D 9 renderer and stays off with OpenGL.
- The panel and the Manager speak the language EU4 is set to: English, French, German or
  Spanish. They speak Polish when Steam is set to Polish. The Manager speaks Simplified or
  Traditional Chinese, Japanese or Korean when Steam or Windows is set to it; the panel does so
  with [Mei](https://github.com/happy-dwarf-team/mei). The panel's **Language** setting picks
  one for both. `anvil.log` and `anvil check` stay in English.

## Plugins and mods

- Plugins live in `anvil/plugins/<plugin-id>/`: a `plugin.toml` manifest and a DLL
  ([manifest format](docs/design.md#51-plugintoml-manifest-v2)).
- An EU4 mod can carry a plugin as `anvil/<plugin-id>/`, from the Workshop or the local mod
  folder. It loads only while the mod is in the playset, and only after you approve its exact
  files in the panel or the Manager. An update waits for a new approval. Approvals are kept in
  `anvil/trust.toml`, and an approved plugin loads from Anvil's own copy in
  `anvil/data/anvil/approved/`. A damaged copy is made again from the mod while the mod still
  has the approved files.
- A plugin can split its features into modules, each with its own switch and gameplay flag
  ([ADR 0011](docs/adr/0011-plugin-modules.md)). In ironman and multiplayer games Anvil takes
  out the plugins and modules that change the simulation, unless you allow them in
  `anvil/anvil.toml`.
- A broken plugin, a plugin for an older plugin API or an empty `plugins` folder never stops the
  game: it starts as usual.

## Standard plugins

Anvil installs these in `anvil/plugins/`. The tools for modders stay idle until you open
them.

| Plugin | What it does |
| --- | --- |
| `anvil-game` | The game API for plugins: readiness, a frame event, work on the main thread, sessions and the date, reads of the running campaign (`anvil-game.world`), unit and event commands for gameplay plugins (`anvil-game.commands`), the map camera (`anvil-game.camera`) and the game's own restart ([header](include/anvil/anvil_game.h)). Gameplay plugins need it. |
| `anvil-overlay` | The badge, the panel and the notices above; keys and mouse buttons for plugins (`anvil-overlay.input`, [header](include/anvil/anvil_input.h)). |
| `anvil-log-throttle` | A line that repeats in `error.log` is written 10 times, then only counted, with a count every minute and at exit, so a mod with runaway script errors no longer writes hundreds of megabytes. Its `panel` setting opens a window of script errors grouped by kind ([docs](docs/script-errors-panel.md)); plugins read the same table ([header](include/anvil/anvil_log_throttle.h)). |
| `anvil-map` | Map modes from plugins, or from mods with no code: `anvil/map_modes/*.txt` files colour provinces by rules on flags, variables, modifiers, development, owner, religion, culture, trade goods, region, trade node and more, with a legend; an edited file shows the next time the mode is picked ([spec](docs/spec/map-mode-files-v1.md), [header](include/anvil/anvil_map.h)). |
| `anvil-script` | Lets a gameplay plugin add words to the game's script language, which mods then use in events and decisions, and run work at the end of each game day. |
| `anvil-inspector` | For modders: a window with the flags, variables and timed modifiers of the open province, its owner and your country, with their rulers, heirs and consorts. Read only ([docs](docs/inspector.md)). |
| `anvil-script-profiler` | For modders: times the game's triggers and effects by the event, decision, on_action, mission or other script they belong to, and writes them to `logs/script_profile_<date>.csv`. It hooks nothing until you press **Start** or **Measure N days**; while it measures, the game loses at most 1.7% of its days per second in the lab ([docs](docs/script-profiler.md)). |
| `anvil-model-reload` | For model modders: reloads the meshes, model textures, animations, entities and `.gfx` mesh entries you saved, in the running game, with one click. Not in ironman or multiplayer ([docs](docs/model-reload.md)). |

`anvil-map`, `anvil-script` and `anvil-inspector` change nothing by themselves.

## When something goes wrong

- Every start writes `anvil/anvil.log`: what loaded, what was skipped and why. An
  `anvil/anvil.toml` that does not parse loads no plugin until it is fixed, so a plugin you
  turned off cannot load by mistake; the log names the line.
- A crash writes a report to `anvil/crashes/` (the last 10 are kept): where it happened, which
  plugins were involved with their `issues` links, and notes from Anvil's plugins, such as the
  script on the crashed thread's stack or two known crashes of the game itself
  ([#426](https://github.com/happy-dwarf-team/anvil/issues/426)).
- After two starts in a row that ended before the game was ready, the next start is in **safe
  mode**: only `anvil-game` and `anvil-overlay` load, and the panel says why.
- No badge and no `anvil/anvil.log` means Windows did not load Anvil: see
  [If Anvil does not run at all](https://anvil.happydwarf.dev/docs/troubleshooting/#if-anvil-does-not-run-at-all).

[Troubleshooting](https://anvil.happydwarf.dev/docs/troubleshooting/) covers the rest.

## Help and bug reports

- Questions: the `#help-and-bugs` forum on the team's
  [Discord server](https://discord.happydwarf.dev/) (English; tag the project).
- Bugs: open an [issue](https://github.com/happy-dwarf-team/anvil/issues/new/choose) and paste
  **Copy a problem report** from the Manager's **Log** tab. A problem in one plugin goes to that
  plugin's tracker, the `issues` link in its manifest.
- Security problems: report them privately, as [SECURITY.md](SECURITY.md) says.

## Writing plugins

Start from the [plugin template](https://github.com/happy-dwarf-team/anvil-plugin-template)
and the [author docs](https://anvil.happydwarf.dev/docs/plugins/overview/). Plugin API 2 is
[`include/anvil/anvil_plugin.h`](include/anvil/anvil_plugin.h) (C) with the C++20 wrapper
[`include/anvil/anvil.hpp`](include/anvil/anvil.hpp); the examples are
[`hello-c`](examples/hello-c), [`hello-cpp`](examples/hello-cpp) and the Rust
[`hello-rust`](examples/hello-rust) and [`panel-rust`](examples/panel-rust). The design is in
[docs/design.md](docs/design.md).

## Building

Requirements: Visual Studio 2022 (or Build Tools) with the C++ workload, CMake 3.25 or newer
and Git. Configure fetches toml++ 3.4.0 and SafetyHook 0.7.0 with Zydis 4.1.0.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --component anvil --prefix dist   # version.dll + anvil/ layout
```

The build also makes `anvil.exe`, the command-line tool for plugin authors. It shares the
`anvil_core` library (manifests, `symbols.toml` and its checks, `settings.toml`, the game build
identity) with `version.dll`:

```powershell
anvil gen symbols.toml build\generated            # symbols.gen.h and symbols.gen.hpp
anvil gen settings.toml build\generated           # settings.gen.h and settings.gen.hpp
anvil gen --lang rust symbols.toml out            # symbols.gen.rs (Rust plugins)
anvil gen --lang rust-sdk symbols.toml out        # the same with sym::typed (anvil-sdk's hook_symbol)
anvil check my-plugin --exe "C:\...\eu4.exe"     # verify against the game, write symbols.lock
anvil check my-plugin --format github             # in CI, without the game: schemas and symbols.lock
anvil check my-plugin --exe "C:\...\eu4.exe" --dump-bytes ..\my-plugin-bytes.toml
                                                  # your own copy of the verified symbols' bytes, outside
                                                  # the plugin folder: it is eu4.exe's code, keep it out of Git
anvil port symbols.toml --from old\eu4.exe --to new\eu4.exe --build <new id> --out symbols.toml
                                                  # a game update: place the symbols in the new build
                                                  # (--unknown-build for a build this anvil.exe does not know yet)
```

The Rust crates (`sdk/rust/anvil-sys`, the safe `sdk/rust/anvil-sdk`) and the Rust examples are
a Cargo workspace at the root ([§9](docs/design.md#9-plugin-api-2)). They need Rust 1.82 or
newer (CI uses 1.99.1) and the `anvil.exe` built above. `sdk/rust/regen-bindings.ps1` (bindgen
0.73.2 and libclang) regenerates the committed bindings after a header changes.

```powershell
$env:ANVIL = "$PWD\build\Release\anvil.exe"
cargo build --workspace
cargo test --workspace
```

[docs/design.md §16](docs/design.md#16-tooling-for-authors) describes the checks, the
instruction-boundary rule and the `symbols.lock` format. [CONTRIBUTING.md](CONTRIBUTING.md)
has the commit convention and the release process.

## License

MIT, see [LICENSE](LICENSE). Anvil is an unofficial community project, not affiliated with or
endorsed by Paradox Interactive.
