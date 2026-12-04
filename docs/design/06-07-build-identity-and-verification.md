# Anvil design: game build identity and verification

Part of the [Anvil design](../design.md), whose index lists every file and section. Words in **bold** at first use are defined in [GLOSSARY.md](../../GLOSSARY.md).

## 6. Game build identity

Anvil reads the PE header of the running image (TimeDateStamp, SizeOfImage, CheckSum, entry point) and maps it to a build id from a compiled-in table. The full SHA-256 is checked off the critical path and cached. With an unknown build, plugins with `symbols` are skipped with "game build unknown (EU4 updated?)", or in a GOG install (`goggame-2057001589.info` in the game folder) with "GOG build unknown: Anvil runs on {0}. If yours is older, update it in GOG Galaxy; if it is newer, wait for an Anvil update.", where `{0}` is the last GOG row of the table, so the words cannot go stale, and the overlay says so: it runs on every build. `anvil-game` is skipped with the rest, so there is no badge in the menu and the notice starts with the first frame, on the loading screen; it is one notice for all those plugins and the ones that need them, such as a plugin with no addresses of its own that depends on `anvil-game`, and it stays until the player closes it, whatever the notification time. A plugin with `symbols` loads only on a build its file declares (§5.2). When Anvil knows the build and a plugin does not declare it yet, which lasts from an Anvil release to that plugin's, the same holds: one notice, "N plugins wait for this game version", until closed, and a triangle on the badge.

| Build id | Store | `eu4.exe` SHA-256 |
| --- | --- | --- |
| `eu4-1.37.5-steam-win64` | Steam | `9AD3EFE1…D771A` |
| `eu4-1.37.5.0-gog-win64` | GOG, 1.37.5.0 of 2024-10-03 | `5F4145CE…88EE` |
| `eu4-1.37.5.2-gog-win64` | GOG, 1.37.5.2 of 2025-11-13 | `D29CF745…5319` |

New ids carry the store and all four parts of the version, since GOG ships two builds of 1.37.5 ([#160](https://github.com/happy-dwarf-team/anvil/issues/160)); the Steam id keeps its name, which every plugin declares. The other GOG build, 1.37.5.0, is known since [#187](https://github.com/happy-dwarf-team/anvil/issues/187): its code is laid out as 1.37.5.2's (same sections, entry point and function table; about 1,700 bytes of code differ, in the custom nation commands, Nakama and GOG Galaxy code), so every symbol of `anvil-game` is at the same address. GOG rows stay oldest first, because the advice to a GOG player on an unknown build names the last one. The Microsoft Store and Epic builds are not planned (§21, [#36](https://github.com/happy-dwarf-team/anvil/issues/36)).

## 7. Verification before loading

For each plugin, before its DLL is loaded and before any plugin has changed anything, Anvil:
1. parses `plugin.toml`, `symbols.toml` and `settings.toml`; an unknown key or a schema error skips the plugin, and so does a `symbols.toml` that does not declare the running build; with several builds it takes that build's addresses and bytes (§5.2);
2. resolves `export` symbols;
3. compares every symbol with the image: `(actual & mask) == (expected & mask)`, the memory kind against the section flags, and `points_to` against the stored pointer;
4. computes `values`.

Bytes already changed by other plugins are compared in their original form, so two plugins can depend on the same function. A mismatch skips the plugin, logging the symbol, the RVA and the first differing byte. `anvil check` runs the same code offline (§16).

The check is one function, `check_plugin_folder` (`src/core/plugin_check.hpp`, [ADR 0014](../adr/0014-plugin-inventory-and-start-plan.md)), run for every plugin when the plugin inventory is taken (§10), also for a plugin the player turned off. The loader, `anvil check` and the Manager call it; the difference between the running game and a file is only in the image reader: the loader reads through `OriginalImageReader` (the original form above), `anvil check` and the Manager read `eu4.exe` through `FileImageReader`. `anvil check` adds its checks for authors (code ranges, absent symbols, instruction boundaries, `symbols.lock`) on top.
