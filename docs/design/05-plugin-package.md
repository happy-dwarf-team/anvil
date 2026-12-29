# Anvil design: a plugin package

Part of the [Anvil design](../design.md), whose index lists every file and section. Words in **bold** at first use are defined in [GLOSSARY.md](../../GLOSSARY.md).

## 5. A plugin package

### 5.1 `plugin.toml` (manifest v2)

```toml
id = "hello"                        # [a-z0-9-]+, max 64, unique, not a Windows device name (con, nul, com1, …), not "anvil"
name = "Hello"
version = "0.1.0"                   # SemVer
authors = ["Your Name"]
description = "..."
api = 2
anvil = ">=1.0.0"                   # optional SemVer range of Anvil
entry = "hello.dll"
phase = "main"                      # "early" | "main"
symbols = "symbols.toml"            # optional; its `build` replaces game_builds
settings = "settings.toml"          # optional
affects_gameplay = false            # REQUIRED (§13)
allow_ironman = false               # false | "opt-in"
allow_multiplayer = false           # false | "opt-in"
load_after = []
issues = "https://github.com/you/hello/issues"   # optional; shown with crash reports
repository = "https://github.com/you/hello"      # optional; shown when approving

[[dependencies]]
id = "anvil-game"
version = "^1"
optional = false

[[conflicts]]                       # this plugin is skipped while a listed one is enabled
id = "other-text-renderer"
version = "<2"

[[modules]]                         # optional, at most 128 (ADR 0011; 32 up to 1.27)
id = "drill_all"                    # [a-z][a-z0-9_]*, max 32, unique in the plugin
name = "Drill all selected armies"
description = "..."                 # optional
group = "Armies"                    # optional subheading (ADR 0013); 1.23.0
affects_gameplay = true             # REQUIRED, as for the plugin
allow_ironman = "opt-in"            # false | "opt-in"; only with affects_gameplay = true
allow_multiplayer = "opt-in"
default = true                      # on until the player chooses (anvil.toml)
```

**Modules** ([ADR 0011](../adr/0011-plugin-modules.md)). A plugin that bundles features of different kinds declares each as a module and acts for it through `host->module(self, "<id>", &out)`, a handle with its own owner in the change registry; the plugin's own `affects_gameplay` covers what it does through `self`. §13 applies to each handle by its own flags, and anvil.toml names a module `<plugin>.<module>`. A module's `group` ([ADR 0013](../adr/0013-module-settings-and-overlay-writes.md), 1.23.0) is a subheading in the order of its first module, like a setting's group; it changes nothing but the drawing, and it is translated like the plugin's other texts (§5.4).

Unknown keys are errors ([Offline anvil check CLI and plugin CI](https://github.com/happy-dwarf-team/anvil/issues/23)). `api` is read first and `anvil` second: when this Anvil is outside a valid `anvil` range, any later error of the file (an unknown key, a value it does not know) is reported as "requires Anvil {range}, this is Anvil {version}", since a plugin for a newer Anvil may use what this one cannot read. `game_builds` and `[[expect]]` are gone: a plugin without `symbols` runs on every build; with `symbols` it runs only on that file's `build`.

### 5.2 `symbols.toml`

Decided in [One source of truth for game addresses](https://github.com/happy-dwarf-team/anvil/issues/18), extended by [Plugin authoring experience](https://github.com/happy-dwarf-team/anvil/issues/21) and [API 2 gaps from the paper port](https://github.com/happy-dwarf-team/anvil/issues/32).

```toml
build = "eu4-1.37.5-steam-win64"

[symbol.speed_object]                         # a function
rva = 0x8024D0
sha256 = "AE4C23FB37CE181F11EF2E3EAF4BAC498572CD06FA1783BB0BBCFE0FE93A1407"   # of the 8 bytes at rva
size = 8
memory = "code"                               # code | read | write
signature = "void* (void* session)"           # typed symbol in C/C++/Rust
note = "session vtable slot 0x100: returns the game-speed object"

[symbol.person_name_block]                    # a block for replace_block (Unicode Patch's person_name_hook)
rva = 0xA4B48C
sha256 = "ED07C7919201D8330C29CAA4A14741D1D517D92747563264246F875F3D31C295"
size = 26
memory = "code"
# resume = "<symbol>"                         # optional; default: the end of the block (0xA4B4A6 here)

[symbol.frontend_tick_slot]                   # a pointer slot
rva = 0x1D5A8E8
memory = "read"
points_to = 0x10D2E80

[symbol.root_and_date]                        # values taken from verified bytes
rva = 0x14321FC
sha256 = "1CB3A5F923B2390CEBF07440FFAC7742C7369FB6B8E4AE06E0DECBC38376D5D8"
size = 13
memory = "code"
values.root        = { at = 3, rip_relative = 7, type = "Root", is = 0x233FE78 }   # -> sym::root, Data<Root> at 0x233FE78
values.date_offset = { at = 9, size = 4, is = 0x1DD0 }                          # -> sym::root_and_date.date_offset = 0x1DD0

[symbol.local_example]                        # bytes: the local authoring form (an invented pattern, not eu4.exe's)
rva = 0x123400
bytes = "B8 2A 00 00 00 ?? C3"                # hex pairs, ?? = any byte; anvil check --fill turns it into sha256, size and any
memory = "code"

[symbol.physfs_get_write_dir]                 # by export name instead of RVA
export = "PHYSFS_getWriteDir"
signature = "const char* ()"
```

- **Kinds:** a symbol is a function (`signature`), a pointer slot (`points_to`), data (`type`) or a site (anything else).
- **Values:** they must lie on fixed bytes.
- **Digests:** decided in [ADR 0003](../adr/0003-symbol-digests.md) (2026-11-04). A symbol can state `sha256`, `size` and optional `any` instead of `bytes`, so the file carries no bytes of the game. The team's plugins and examples use only this form: an author writes `bytes` while working, or only `rva` and `size`, and runs `anvil check --fill --exe <eu4.exe>` before the commit, once per build (§16): it writes `sha256`, `size`, `any` and each constant value's `is`, then checks the file and writes `symbols.lock`. `tools/symbols-to-digest.py` (Anvil 1.28) does the `bytes` part without a game and stays in the SDK archive for now. The digest is SHA-256 over `size` bytes with each `any` offset set to 0. `bytes` and `sha256` exclude each other per placement. A value's `is` states what `anvil gen` otherwise reads from the bytes: a non-negative integer, or a string `"0x…"` of up to 16 hex digits for a size-8 value of 2^63 or more, which a TOML integer cannot hold (anvil#545). Needs Anvil 1.10; an older Anvil reports the key as unknown and skips the plugin. `bytes` stays valid for all of API 2.
- **What the plugin changes** (`changes`, optional): a list at the top of the file, before the first table, of the symbols the plugin changes, such as `changes = ["frame", "set_session"]`, or `[]` for none. The plugin only reads or calls every other symbol, so another plugin's change there is no conflict: `anvil check --game` and the Manager leave those ranges out of the overlap warning (§16). The core holds the plugin to it: a change on a symbol the list leaves out is refused with `ANVIL_ERROR_NOT_DECLARED` and a warning in `anvil.log` that names the list. Changes at an address the plugin found itself (`hook_function_at`, `mid_hook_at`) name no symbol and are not covered. Without the list any symbol may be changed, as before. A name that is not declared, or listed twice, is an error. An older Anvil reports the key as unknown and skips the plugin, so a plugin that uses it declares `anvil = ">=<the release with it>"`.
  - <a id="tried-changes"></a>What it was tried on: see [`changes` in `symbols.toml`](test-journal.md#changes-in-symbolstoml) in the test journal.
- **Exports:** an `export` symbol is resolved through the export table; `bytes` or a digest, if given, check the prologue.
- **Binding to the DLL** (1.29): a symbol's id is its position in the file, so a DLL works only with the list it was built from; without a check, a symbol inserted or moved in `symbols.toml` after the build would put the DLL's hooks on other functions while verification still passed. `anvil gen` therefore writes the list's **symbols fingerprint** into the generated headers, which export it from the DLL as `anvil_symbols_fingerprint`, a NUL-terminated `anvil-symbols-1:<count>:<SHA-256>` (in C and C++ `selectany` data, which every source file that includes a header defines and the linker keeps once; in Rust a `#[unsafe(no_mangle)]` static, so a crate includes its generated symbols file once).
  - It covers what the generated code compiles into the plugin and verification vouches for: each symbol's name and kind in declaration order, and each value's name and constant, or that it has none (`src/core/symbol_fingerprint.cpp`). Addresses, bytes, digests, `builds`, `absent`, signatures, types and notes are left out: a port to another build that keeps every constant keeps the DLL, while a symbol inserted, removed, moved or renamed, another kind or another constant needs a rebuild.
  - The loader reads the export after `LoadLibrary` and before `anvil_plugin_load` and compares it with the fingerprint of the plugin's verified symbols (of an empty list for a plugin without `symbols`). Another fingerprint fails the plugin before any of its code but the DLL's own initialization runs (§10 step 7): the player reads "its DLL was built for another symbols.toml; update the plugin", and `anvil.log` has both lists' counts and fingerprints with what the author does (run `anvil gen` and rebuild) and what the player does (update the plugin).
  - **A DLL without the export** loads as before: one built with an SDK before 1.29 (Bellows, Tongs and other plugins in players' hands), or whose code includes no generated header. `anvil.log` says at info that its ids cannot be checked when the plugin has `symbols`. A fingerprint of another form (`anvil-symbols-2:…`, which a later SDK may write) loads the same way, with a warning. A plugin is bound from its first build with a 1.29 SDK, without a change of its own.
  - `anvil check` of a built folder, one with the entry DLL, reports another fingerprint as a problem and a missing one as a note (§16).
- **Schema:** unknown keys are errors. Names match `[a-z][a-z0-9_]*` (they become identifiers in generated headers), and a symbol's id is its position in the file. A symbol has exactly one of `rva` and `export`; one at an `rva` needs `memory` and `bytes` (or `sha256` and `size`) or `points_to` (a data symbol may have neither). `signature`, `points_to` and `type` exclude each other. A value has `at` and either `size` (1, 2, 4 or 8, little-endian) or `rip_relative`, the offset of the instruction's end, at least `at + 4`: it yields the RVA `rva + rip_relative + disp32`. `resume` names another symbol and needs `bytes` or a digest, the block it ends.

**Several builds.** Decided in [#160](https://github.com/happy-dwarf-team/anvil/issues/160) (2026-11-02). A file for more than one build lists them in `builds` instead of `build`, and keeps one declaration per symbol: what the symbol is (kind, `memory`, `signature`, `type`, `values`, `resume`, `note`, `export`) is shared, and only where it is (`rva`, `bytes` or `sha256`/`size`/`any`, `points_to`) may differ, in a `build."<id>"` table of the symbol:

```toml
builds = ["eu4-1.37.5-steam-win64", "eu4-1.37.5.2-gog-win64"]

[symbol.frame]                                # the same bytes, another address
sha256 = "6E06F5F68091C944A879D036CD67F041FAC7D1D1B62ADFF485C5EE3A90362A64"
size = 10
memory = "code"
signature = "uintptr_t (void* app, uint8_t outer)"
build."eu4-1.37.5-steam-win64" = { rva = 0x14C25A0 }
build."eu4-1.37.5.2-gog-win64" = { rva = 0x14BC400 }

[symbol.speed_object]                         # other bytes: a table per build
memory = "code"
values.speed = { at = 3, size = 4 }           # 0x418 on Steam, 0x408 on GOG

[symbol.speed_object.build."eu4-1.37.5-steam-win64"]
rva = 0x8024D0
sha256 = "AE4C23FB37CE181F11EF2E3EAF4BAC498572CD06FA1783BB0BBCFE0FE93A1407"
size = 8

[symbol.speed_object.build."eu4-1.37.5.2-gog-win64"]
rva = 0x801850
sha256 = "8F07B1074C83410F33EBF37059EF5D88E560BD1B81DECD74D35506EC5408E384"
size = 8
```

- **Rules:** each of `rva`, `bytes` (or `sha256`, `size` and `any`) and `points_to` is given for every build or per build, not both; a `build` table may hold only these keys and only for a build `builds` lists. Every build must satisfy the schema above on its own (an error names the build), and a symbol has the same kind in every build. A symbol whose keys are all shared, such as an export with the same prologue, needs no tables.
- **Ids and values:** a symbol keeps one id in every build, so plugin code does not change with the build. The loader selects the running game's build (§7); `anvil check --exe` the exe's (§16). `anvil gen` writes a value as a constant only when every build has the same one; a value that differs is read when the game loads (`symbol_value`, `Host::value`), as for an export's RVA.
- **Absent symbols.** Decided on 2026-11-03 ([#193](https://github.com/happy-dwarf-team/anvil/issues/193)): code that one store's build lacks, such as the Steam lobby the GOG build 1.37.5.2 does not have, is declared absent there rather than left out of the file or the build:

  ```toml
  [symbol.lobby_close]
  memory = "code"
  signature = "void (void* lobby)"
  rva = 0x1658D50
  sha256 = "621623B29226F30F5005D55F719BC15E2CBADAF7A1AEAFA0B1A2F71213541DD6"
  size = 6
  absent = ["eu4-1.37.5.2-gog-win64"]
  ```

  - `absent` lists builds of `builds`; a file with one `build` has none, a symbol absent on every build is an error (remove it), and an absent build gets no `build."<id>"` table. The shared keys and the rules above apply to the builds the symbol is in.
  - On an absent build the symbol is not verified and has no address: `address_of` returns NULL, `symbol_value` and every change on it give `ANVIL_ERROR_NOT_DECLARED`, and a refused change is logged at info as "<call> <symbol> refused: absent on this game build" rather than as a warning ([#627](https://github.com/happy-dwarf-team/anvil/issues/627)). A plugin checks before it uses one: `host->address_of(self, SYM_X) != NULL` in C, `host.present(sym::x)` in C++. A `resume` must name a symbol that is in every build its block is in.
  - `anvil check --exe` lists the symbols absent on the exe's build; `anvil gen` names the absent builds in each symbol's comment, and a value is a constant when the builds the symbol is in agree.
  - Nothing is skipped silently: a symbol the file declares for a build must verify there, or the plugin is skipped as before. Only `absent` exempts it, and only on the builds it names.
  - Within API 2 ([ADR 0001](../adr/0001-plugin-api-2-compatibility.md)): a new key, no new host field, and `address_of` already returned NULL for a symbol it cannot give. An older Anvil reads `absent` as an unknown key and skips the plugin, so a plugin that uses it declares `anvil = ">=1.9.0"`.
- **Why one file:** the issue weighed one file per build against this. Here the shared part, which is most of a declaration, is written once and cannot drift between builds, and `anvil check` still names the build of every problem. A build is added by adding it to `builds` and a table to each symbol whose address or bytes differ, which `anvil port` (§16) does; the second GOG build (1.37.5.0) came this way ([#187](https://github.com/happy-dwarf-team/anvil/issues/187)). If several plugins come to need the same per-build tables, the shared address library declined in §21 is the next question.

### 5.3 `settings.toml`

Decided in [Plugin configuration convention and the overlay settings panel](https://github.com/happy-dwarf-team/anvil/issues/35).

```toml
[setting.ram_prefetch_budget_mb]
type = "int"                  # bool | int | float | enum | string | key | profile
default = 1024
min = 64
max = 8192
label = "RAM prefetch budget (MB)"
description = "RAM for unpacked archive members the game has not taken yet."
group = "RAM prefetch"
restart = true                # true: applies at the next start

[setting.mode]
type = "enum"
values = [{ name = "off", label = "Off" }, { name = "verify", label = "Verify only" }, { name = "on", label = "On" }]
default = "verify"
label = "Mode"
restart = false               # false: applies at once; the plugin may subscribe

[setting.panel_key]
type = "key"
default = "Ctrl+Shift+F12"
label = "Panel key"

[setting.flip_ratio]              # 1.23.0 (ADR 0013): a module's setting
type = "float"
default = 1.5
label = "Flip ratio"
module = "flows"                  # a [[modules]] id; without it the setting is the plugin's
affects_gameplay = true           # counts in the multiplayer code; default: true, false for "key"
advanced = false                  # true: folded behind "Advanced (n)"

[retired.flows_mode]              # 1.23.0: a setting the switch of module "flows" replaced
module = "flows"
off = ["off", false]              # the player's values that meant the module was off
on = ["on", "verify"]             # ... on (optional, like every list)
# ironman = [true]                # ... allowed in ironman (the module offers the opt-in)
# multiplayer = [true]            # ... allowed in multiplayer

[setting.profile]                 # 1.28.0 (ADR 0015): the profile selector, at most one
type = "profile"
label = "Settings profile"

[profile.default]                 # required, no `match`: today's defaults
label = "Default"

[profile.mt3]
label = "M&T 3.0"
match = [{ workshop_id = "2630437525", version = ">=3.0, <4" }]
modules = { flows = false }       # module switches the profile sets
values = { flip_ratio = 1.2 }     # setting values the profile sets
```

- **Schema:** unknown keys are errors, as in the other files. Names match `[a-z][a-z0-9_]*` (max 64; they become identifiers in generated headers), and a setting's id (`AnvilSetting`) is its position in the file. `type`, `default` and `label` are required; `description` and `group` (empty: ungrouped) are optional, and `restart` defaults to `true`, the safe choice for a plugin that reads a value once. The overlay and the Manager show the ungrouped settings first, then each group once under its name, the groups in the order of their first setting in the file and the settings of a group in file order, so a group's settings need not stand together in the file.
- **Settings profiles** ([ADR 0015](../adr/0015-settings-profiles-by-mod-set.md), 1.28.0; a plugin that uses them declares `anvil = ">=1.28.0"`): one setting may have `type = "profile"`, the **profile selector**, with only `label`, `description`, `group`, `affects_gameplay` and `restart` (which must stay `true`). Its options are `auto` ("Automatic"), the profiles in file order and `custom` ("Custom"); it reads as an enum (`setting_int` gives the option's index, `anvil gen` writes `CFG_<NAME>_AUTO`, ..., and in C++ `auto_` and `default_` for the keywords), and its default is `auto`. With a selector the file has `[profile.<id>]` tables: `label`, `description`, `match` (an array of `{ workshop_id, name, version }`, each with `workshop_id` or `name`; `version` a range of comparators such as `">=3.0, <4"` over dotted numbers with an optional `v`), `modules` (`{ <module> = bool }`) and `values` (`{ <setting> = value }`, not the selector). `default` is required and has no `match`; every other profile has one; ids are not `auto` or `custom`. Unknown keys, modules and settings are schema errors.
- **Settings of modules** ([ADR 0013](../adr/0013-module-settings-and-overlay-writes.md), 1.23.0; a plugin that uses these keys declares `anvil = ">=1.23.0"`, since an older Anvil skips it for the unknown key):
  - `module = "<id>"` names a module of the plugin's `[[modules]]`; any other id is a schema error, which skips the plugin and which `anvil check` reports at its line. The overlay and the Manager draw a module's settings under the module and the rest under the plugin; `group` stays a subheading inside either.
  - `advanced = true` (default `false`) folds the setting behind "Advanced (n)" under its module or plugin: author and lab options.
  - `affects_gameplay` says whether the setting changes the result of the game. A setting **counts** when its owner (its module, or the plugin itself) has `affects_gameplay = true` and the setting does not say `affects_gameplay = false`; a `key` setting counts only when it says `true`. The values of counting settings are in the multiplayer code and locked in a multiplayer session (§13). `anvil check` warns about a setting without the key in a plugin or module that offers multiplayer.
  - `[retired.<name>]` with `module` and the optional lists `off`, `on`, `ironman` and `multiplayer` (each a non-empty array of bools, integers, numbers or strings) is a setting an earlier version had and that the module's switch or opt-ins replace; its name must not be a setting's, a value must not be in both `off` and `on`, and `ironman` or `multiplayer` needs the module to offer that opt-in. With no list the values are only removed. A start reads the player's value as the module's own switch, or as its opt-in (§11). The module's `default` must equal the old setting's default: the player's file holds only values that differ from the default, so for a player who kept the old default there is nothing to read, and the module's `default` decides; a different one turns the feature on or off for that player without a word. Several retired settings may name one module; when a player's values of them disagree (one in an `off`, another in an `on`), the module is off, whatever their order in the file. `anvil check` warns about a setting whose name is a module's id: a second switch for the same feature; and about two retired settings of one module of which one has an `on` list, whose values can disagree that way.
- **Types and values:** `bool`; `int` (64-bit) and `float` (finite; an integer is accepted) with optional `min`, `max` and `step` (the editor's increment, greater than 0, not a rule for values); `enum` with `values`, an array of `{ name, label }` (the label defaults to the name), whose `default` and stored values are option names; `string` (UTF-8, no NUL); `key`, a binding such as `"Ctrl+Shift+F12"` or `""` for none. `min`/`max` belong to `int` and `float` only, `values` to `enum` only, and `default` must satisfy the limits.
- **Keys:** modifiers `Ctrl` (or `Control`), `Shift`, `Alt`, each at most once, then one key: `A`–`Z`, `0`–`9`, `F1`–`F24`, `Space`, `Enter`, `Escape`, `Tab`, `Backspace`, `Insert`, `Delete`, `Home`, `End`, `PageUp`, `PageDown`, the arrows (`Up`, `Down`, `Left`, `Right`), `Pause`, `PrintScreen`, `CapsLock`, `NumLock`, `ScrollLock`, `Numpad0`–`Numpad9`, `NumpadAdd`/`Subtract`/`Multiply`/`Divide`/`Decimal`, and the US-layout punctuation keys `Semicolon`, `Equals`, `Comma`, `Minus`, `Period`, `Slash`, `Backquote`, `LeftBracket`, `Backslash`, `RightBracket`, `Quote`; names are case-insensitive. The value a plugin reads is the Windows virtual-key code in bits 0–7 with `0x100` Shift, `0x200` Ctrl and `0x400` Alt, as the Win32 hot-key control encodes it.

### 5.4 `translations/<code>.toml`

Decided in [eu4-engine-lab#113](https://github.com/happy-dwarf-team/eu4-engine-lab/issues/113), [ADR 0010](../adr/0010-plugin-translations.md). A **plugin translation** gives one language's words for the texts of the plugin the player reads in the overlay and the Manager: `description` of `plugin.toml` and the `label`, `description`, `group` and option labels of `settings.toml`. The plugin's `name` stays.

```toml
# translations/fr.toml
status = "draft"            # "checked": a native speaker checked it
[text]
"Panel key" = "Touche du panneau"
"Opens and closes the Anvil panel." = "Ouvre et ferme le panneau d'Anvil."
```

- **Files:** one per language, named with the codes of `ANVIL_LANGUAGE` (§15): `fr`, `de`, `es`, `zh-Hans`, `zh-Hant`, `ja`, `ko`, `pl`. English has none. `plugin.toml` does not name the folder, so an Anvil before 1.20 ignores it and the plugin needs no newer `anvil` range for it.
- **Schema:** `status` (required, `draft` or `checked`) and `[text]`, a table of English texts and their translations, both strings, neither empty, no NUL; any other key is an error. UTF-8, at most 16 MB.
- **Lookup by the English words,** as Anvil's own catalogs do: a text whose English words changed finds no translation and shows in English until the file follows. A text without a translation, or every text in a language without a file, is shown in English, without a mark.
- **The loader** reads the player's language's file of each resolved plugin and each plugin in a mod once at start, before any plugin loads. A file that does not parse is left out with a warning in `anvil.log`; the plugin loads as it would without it. The overlay gets the words through `anvil.control` (`plugin_text`, `mod_plugin_text`), the Manager reads the files itself. When the overlay's own `language` setting names another language (§15), the overlay asks for that one (`plugin_text_in`), and the core reads its files the same way on the first such call.
- **Fonts:** Chinese, Japanese and Korean words of a plugin come from the fonts of Windows (§15), since Anvil's subsets cover only its own texts: its catalogs and those of the plugins in this repository (their `translations/` and their panels' tables of words), so a standard plugin is drawn in one face.
- **`anvil check`** (§16): a file that does not parse, a name that is not `<code>.toml` of those codes, and an entry no text of the plugin has are errors; a text without a translation and a missing language are warnings, errors with `--complete-translations`. `anvil check --game` leaves translations out.
- `anvil_add_plugin` (§16) copies `translations/*.toml` into the built plugin folder.
