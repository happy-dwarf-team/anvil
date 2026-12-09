# Anvil

[![build](https://github.com/happy-dwarf-team/anvil/actions/workflows/build.yml/badge.svg?branch=main)](https://github.com/happy-dwarf-team/anvil/actions/workflows/build.yml)
[![Latest release](https://img.shields.io/github/v/release/happy-dwarf-team/anvil)](https://github.com/happy-dwarf-team/anvil/releases/latest)
[![License: MIT](https://img.shields.io/github/license/happy-dwarf-team/anvil)](LICENSE)

**Plugins for Europa Universalis IV, without touching `eu4.exe`.** Anvil is a `version.dll` that
sits next to the game and loads plugins that make EU4 faster, add features or help modders. Steam
updates and "Verify integrity of game files" keep working, and without `version.dll` the game
starts vanilla.

**Install guide, plugin catalog and docs: [anvil.happydwarf.dev](https://anvil.happydwarf.dev).**

## What you get

- **Anvil Manager** installs Anvil and plugins, turns them on and off, times game starts and
  copies a ready-made problem report.
- **An in-game panel** (`Ctrl+Shift+F12`, or the Anvil badge in the main menu and the Esc menu)
  with each plugin's switches and settings, the log, crash reports and a restart button.
- **Safe defaults:** a plugin that comes with a mod loads only after you approve its files, and in
  ironman and multiplayer plugins that change the game stay off unless you allow them. With
  **Approve from the team's list** on (off by default), the Manager and the game get the team's
  list from GitHub when they start and approve the listed versions for you; GitHub learns nothing
  about your plugins.
- **Tools for modders:** a capped `error.log` with a script errors panel, an inspector for flags
  and variables, a script profiler, map modes from text files and live model reload.
- **Crash reports** that name the plugins involved, and a safe mode after repeated failed starts.
- **Updates with a way back** (from 1.29): Anvil asks once how it should update, gets a new
  version only when you allow it, keeps the version before, and goes back to it by itself if the
  new one fails to start twice. The Manager's **Go back to…** returns to it by hand.

Details: [Using Anvil](https://anvil.happydwarf.dev/docs/using-anvil/),
[Is it safe?](https://anvil.happydwarf.dev/docs/safety/),
[Multiplayer and ironman](https://anvil.happydwarf.dev/docs/multiplayer-ironman/).

## Requirements

- EU4 1.37.5 on Windows 64-bit: the Steam build, or the GOG builds 1.37.5.2 and 1.37.5.0.
- A plugin that uses game addresses loads only on the builds it lists.

## Install

Download `AnvilManager.exe` from the
[latest release](https://github.com/happy-dwarf-team/anvil/releases/latest), run it and click
**Install Anvil**. It finds the game through Steam or GOG. To install by hand, extract
`anvil-windows-x64.zip` into the game folder.

From 1.29, Anvil updates itself when you allow it (the **updates** setting: Ask, Tell me, Off or
Automatic). With **Tell me**, the check reads the pinned version from this repository and, in the
same check, the updates of your catalog plugins (`catalog/plugins.json`); it downloads nothing
until you choose **Update now**, or **Update at the next start** for a plugin. With **Automatic**,
Anvil downloads a release the Anvil team signed by itself and uses it from the next start; catalog
plugins still wait for your click. To move from 1.28 or older, run the newer Manager once
([Update Anvil](https://anvil.happydwarf.dev/docs/install/#update-anvil)).

Releases are not code-signed, so Windows SmartScreen may ask once. Each release has
`SHA256SUMS.txt` and a build attestation
(`gh attestation verify <file> --repo happy-dwarf-team/anvil`). The
[install guide](https://anvil.happydwarf.dev/docs/install/) covers GOG, Proton, replacing EU4DLL,
updating and uninstalling.

## Plugins

| Plugin | What it does |
| --- | --- |
| [Bellows](https://github.com/happy-dwarf-team/bellows) | Faster start-up and simulation, with no change to game files or rules ([Workshop](https://steamcommunity.com/sharedfiles/filedetails/?id=3823747170)) |
| [Tongs](https://github.com/happy-dwarf-team/tongs) | Scripts and AI agents control a running game ([Workshop](https://steamcommunity.com/sharedfiles/filedetails/?id=3826695093)) |
| [Hamweard](https://github.com/happy-dwarf-team/hamweard) | Back to the main menu without restarting the game ([Workshop](https://steamcommunity.com/sharedfiles/filedetails/?id=3832650792)) |
| [Mei](https://github.com/happy-dwarf-team/mei) | Chinese, Japanese and Korean text for translation mods ([Workshop](https://steamcommunity.com/sharedfiles/filedetails/?id=3832685486)) |

The Manager's Catalog tab installs them. More in the
[plugin catalog](https://anvil.happydwarf.dev/plugins/).

## Help

- Start with [Troubleshooting](https://anvil.happydwarf.dev/docs/troubleshooting/). No badge in
  the main menu and no `anvil/anvil.log` means Windows did not load Anvil.
- Questions: `#help-and-bugs` on the team's [Discord](https://discord.happydwarf.dev/).
- Bugs: open an [issue](https://github.com/happy-dwarf-team/anvil/issues/new/choose) and paste
  **Copy a problem report** from the Manager's **Log** tab. A bug in one plugin goes to that
  plugin's tracker.
- Security problems: report them privately, see [SECURITY.md](SECURITY.md).

## Writing plugins

Start from the [plugin template](https://github.com/happy-dwarf-team/anvil-plugin-template) and the
[author docs](https://anvil.happydwarf.dev/docs/plugins/overview/). The API is
[`anvil_plugin.h`](include/anvil/anvil_plugin.h) (C) with the C++20 wrapper
[`anvil.hpp`](include/anvil/anvil.hpp) and the Rust crates in [`sdk/rust`](sdk/rust); see the
[examples](examples) and [docs/design.md](docs/design.md).

## Building

Visual Studio 2022 (or Build Tools) with the C++ workload, CMake 3.25 or newer and Git:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --component anvil --prefix dist   # version.dll + anvil/ layout
```

The build also makes `anvil.exe`, the authors' tool (`anvil gen`, `anvil check`, `anvil port`,
`anvil load-test`, documented in the [manifest reference](https://anvil.happydwarf.dev/docs/plugins/manifest/)).
[CONTRIBUTING.md](CONTRIBUTING.md) covers the Rust workspace, tests, commits and releases.

## License

MIT, see [LICENSE](LICENSE). Anvil is an unofficial community project, not affiliated with or
endorsed by Paradox Interactive.
