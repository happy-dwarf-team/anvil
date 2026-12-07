# Anvil: design

Status: **draft 3, accepted 2026-10-19.** It specifies Anvil 1.0 with plugin API 2 and collects the decisions of [Map: Anvil 2 specification](https://github.com/happy-dwarf-team/anvil/issues/12). Each section links the ticket that holds the reasoning. How it is delivered is in §22. This document describes the target; the code reaches it through the pull requests of §22.3. Stage 1 (Anvil 0.2, API 1) is described by draft 2 in the git history.

Words in **bold** at first use are defined in [GLOSSARY.md](../GLOSSARY.md).

**Where the text is.** The specification is one file per area in [design/](design/): load the files a task needs. The table says what each file holds and when to read it. The headings after it keep every section's number and anchor and name its file. What was tried in the game is apart from the specification, in the test journal, the table's last line. [CONTRIBUTING.md](../CONTRIBUTING.md#the-design-and-the-test-journal) says where a change writes its design and what it tried.

| File | Sections | Holds | Read it when |
| --- | --- | --- | --- |
| [01-03-goals-injection-layout.md](design/01-03-goals-injection-layout.md) | §1 to §3 | the goals and non-goals; the proxy `version.dll` that brings Anvil into the game; the folder `anvil/` next to `eu4.exe`, file by file, and where a mod's plugins lie | checking a change against the goals or non-goals; looking for where a file of Anvil lives on disk |
| [04-core-and-standard-plugins.md](design/04-core-and-standard-plugins.md) | §4 | the rule for what is core and the core's duties; the standard plugins `anvil-log-throttle` (with the script errors panel), `anvil-map` (map modes from plugins and from a mod's map mode files), `anvil-inspector`, `anvil-script-profiler`, `anvil-model-reload` and `anvil-update` (the in-game updater of ADR 0026). `anvil-game` and `anvil-overlay` have one line here: they are §13.1 and §15 | deciding whether a feature is the core's or a plugin's; changing one of those six plugins; adding a map mode |
| [04-anvil-script.md](design/04-anvil-script.md) | §4 | the standard plugin `anvil-script`: its services for effects (plain and with a block), the Day end, running a mod's scripted effects and game triggers, `has_dlc` for plugin names, who may register or subscribe, and the example `hello-script` | changing `anvil-script`; writing a gameplay plugin that adds an effect, runs a scripted effect, evaluates a trigger or subscribes to the Day end |
| [05-plugin-package.md](design/05-plugin-package.md) | §5 | the schema of a plugin's files: `plugin.toml` (the manifest and its modules), `symbols.toml` (kinds, digests, builds, absent symbols, the symbols fingerprint), `settings.toml` (types, module settings, retired settings and settings profiles as a plugin declares them) and `translations/<code>.toml`. How a declared setting gets its value is §11 | adding or changing a key of one of those files, or its parser; reading a plugin's files |
| [06-07-build-identity-and-verification.md](design/06-07-build-identity-and-verification.md) | §6, §7 | the table of known game builds and how the running one is identified; what an unknown build does; the steps that check a plugin's files and symbols against the image before its DLL loads, one function for the loader, `anvil check` and the Manager | adding a game build; changing what is checked before a DLL loads, or what an unknown build does |
| [08-changes.md](design/08-changes.md) | §8 | changes, which here are hooks and patches of the game's code, not a change log: the kinds and their host calls, chains and their order, conflicts and the sites a hook is refused at, staging, handles and suspension, the plugin set, `AnvilCpuContext`, the registry and the writes to the game's memory | choosing the kind of change a plugin needs; touching the registry, the chains, the refusal rules or how a change is written |
| [09-plugin-api.md](design/09-plugin-api.md) | §9 | plugin API 2: the host table of `anvil_plugin.h`, services and events (names, delivery), the versioning rule, the generated headers, the C++ wrapper `anvil.hpp`, and Rust (the crates `anvil-sys` and `anvil-sdk`, what `anvil gen` writes for them) | adding a host function or an event; changing the C++ wrapper or the Rust crates; deciding whether a change keeps API 2 compatible |
| [10-load-order-and-failure-policy.md](design/10-load-order-and-failure-policy.md) | §10 | the steps of a start in order: `ANVIL_DISABLE` and a benchmark start, a safe start and safe mode with the start journal, the plugin inventory, the start plan and the writes a start makes first, the resolver's checks and conflicts, `early` and `main` loading, and what a failure skips | changing the loader's start-up, the resolver, safe mode or the start journal; finding why a plugin was skipped or did not load |
| [11-settings.md](design/11-settings.md) | §11 | how a setting or a module's switch gets its value: the plugin's defaults, the player's file `anvil/data/<id>/settings.toml` and its layers, the value in effect, retired settings, the files of earlier versions, `ANVIL_<ID>_<NAME>` overrides, changes from the overlay and the Manager, settings profiles by mod set, modules for mods, and `last-start.toml`. The schema of `settings.toml` is §5.3 | changing how a value or a switch is resolved, saved or migrated; reading a player's settings file; changing settings profiles |
| [12-crash-capture.md](design/12-crash-capture.md) | §12 | how a crash is caught (the handlers, the helper process, the minidump) and what is not; the report in `anvil/crashes/`, a plugin's crash note, the levels of attribution to a plugin, the notice at the next start, and the start and stage a report names | changing the crash handlers, the report or the attribution; reading a crash report; adding a crash note from a plugin |
| [13-gameplay-plugins.md](design/13-gameplay-plugins.md) | §13 without §13.1 | `affects_gameplay`; suspension in ironman and multiplayer; the opt-ins `allow_ironman` and `allow_multiplayer`; the achievements notice; the multiplayer code; settings locked in multiplayer; modules; how the core applies all this, and events while suspended | deciding whether a feature needs `affects_gameplay = true`; changing suspension, an opt-in or the multiplayer code |
| [13.1-anvil-game.md](design/13.1-anvil-game.md) | §13.1 | the start of §13.1: what `anvil-game` does in a frame, step by step (readiness, session, main menu, queued work, campaign, out of sync, frame, restart) with the events of each; the Faults rule, which the other four files cite (what is read under the fault guard and what is not); the service `anvil-game.game` | changing session, readiness or main-menu detection, the restart, or `anvil-game.game`; adding a read of the game's memory and deciding whether it is guarded |
| [13.1-anvil-game-world.md](design/13.1-anvil-game-world.md) | §13.1 | the campaign: the function list of the service `anvil-game.world` by version and when a call is allowed, the world window, the size and buffer rules, a country's values, modifiers by key, and the events `anvil-game.day`, `.month`, `.year`, `.war`, `.province_owner`, `.save`, `.load` and `.peace`. How each read works is in the reads file | changing when `anvil-game.world` may be called, the world window, or one of those events; adding a world event |
| [13.1-anvil-game-commands.md](design/13.1-anvil-game-commands.md) | §13.1 | the service `anvil-game.commands`, the one part of `anvil-game` that changes the game: `post` with `DRILL`, `MERGE`, `SPLIT`, `EVENT_OPTION`, `SPEED`, `EXPLORE` (land, sea and coast, stopping), `MOVE`, `SIEGE_AREA` and `SUPPRESS_AREA`, and its refusals; then `supports`, the capabilities of `anvil-game.game`, `.world` and `.commands` | adding or changing a command type; posting commands from a gameplay plugin; changing what `supports` answers for any of the three services |
| [13.1-anvil-game-reads.md](design/13.1-anvil-game-reads.md) | §13.1 | how the reads of `anvil-game.world` work, one by one: units; rulers, heirs and consorts; flags; variables; pending events, with the event `anvil-game.pending_event`; statistics; timed modifiers; religion, culture and trade goods; the country list; names and localised text; the province view; the map; regions; diplomacy. Then which symbols a build may declare absent and what a call answers then | changing or adding one read of `anvil-game.world`; checking what a world call returns, or which symbols a port may leave out |
| [13.1-anvil-game-camera-primitives.md](design/13.1-anvil-game-camera-primitives.md) | §13.1 | the service `anvil-game.camera` (the map camera's view and pan), the service `anvil-game.primitives` (the game's allocator, strings, the root, the date, a console line), and how a start-up benchmark start quits | using the map camera, or the game's allocator, strings, root, date or console, from a plugin; changing how a benchmark start quits |
| [14-workshop-and-trust.md](design/14-workshop-and-trust.md) | §14 with §14.1 | plugins from mods: the Workshop experiments and Paradox's rules for mods, discovery in the playset, trust and `anvil/trust.toml`, the folder hash, updates and holds, the states of a mod's plugin, the approval prompt (its layout and texts), when the team's list approves, and §14.1, how it is built | changing how a mod's plugin is found, hashed, approved, revoked, updated or loaded; changing the approval prompt |
| [14.2-team-list.md](design/14.2-team-list.md) | §14.2 | the team's list, `catalog/trusted.json`: the file's format and `schema` rule, retention, withdrawals and blocks, its one reader, the built-in and fetched copies, source levels, and the list's files in `anvil/data/anvil/`. Who approves from the list is §14.1; its screens are the §15 file on the team's list | adding a field or an entry to the list; changing how it is read, which copy is used, or a source level |
| [15-player-ui-overlay.md](design/15-player-ui-overlay.md) | §15 | `anvil-overlay`, the in-game overlay: drawing, notifications, the notice of a newer Anvil, the badge in the main menu, the panel and its tabs, windows of plugins (`anvil-overlay.panel`, `anvil-overlay.input`), the language, fonts and translation catalogs (the Manager's too), how it is built, and `anvil.control`, the core's private service for the overlay | changing the overlay, a plugin's window or key binding in it, the language rules or a UI translation; adding a call to `anvil.control` |
| [15-player-ui-manager.md](design/15-player-ui-manager.md) | §15 | `AnvilManager.exe`, the app outside the game and Anvil's installer: finding the game; install, repair and uninstall; enabling and approving plugins; what will load and why; crashes and logs; the Benchmark and Catalog tabs; the release check; how it is built (its pages, the zip install, the elevated step, the problem report) | changing Anvil Manager: its install or uninstall, a page, the zip install, the catalog, or a request it makes |
| [15-player-ui-team-list.md](design/15-player-ui-team-list.md) | §15 | what both apps show of plugins from mods and the team's list, text by text: the Plugins page, the From mods section's page, the confirmations, the Manager's zip install dialog, the in-game notice and the release check's texts. The approval prompt itself is §14 | changing a screen, a button or a text about approval, a withdrawn or blocked version, or the team's list, in either app |
| [16-tooling.md](design/16-tooling.md) | §16 | `anvil.exe`: `anvil gen`, `anvil check` (`--exe` with the instruction-boundary checks, `--game` with the JSON the Manager reads), `anvil port` and `anvil load-test`; `symbols.lock`; the SDK archive and `anvil_add_plugin`; the plugin template | changing a command of `anvil.exe` or its output; setting up a plugin repository's build and checks |
| [17-performance-budgets.md](design/17-performance-budgets.md) | §17 | the table of budgets (start-up, the cost of a hook, memory, an ImGui frame); the method: the microbenchmarks `anvil_bench`, their CI gate, the lab run, the memory measurement and start-up; the call counters of `profile = true` and their report at exit | a change touches stubs, chains or the core's start-up, or can cost time or memory; running or reading the benchmarks or the call counters |
| [18-20-logging-security-build.md](design/18-20-logging-security-build.md) | §18 to §20 | §18: what `anvil.log` records (the platform lines for Wine and `d3d9.dll` too) and the status. §19: what Anvil does and does not protect against, every network request with the consent it needs and what it tells GitHub, attested releases. §20: the toolchain, the tests, the lab checks and releases | changing what the log records; adding a network request; answering a question of security or privacy; changing the toolchain, the test suites or the release workflow |
| [21-22-open-items-and-delivery.md](design/21-22-open-items-and-delivery.md) | §21, §22 | §21: what is decided, what is open and what is not planned. §22: how the design is delivered: evolve, not rewrite; versions, repositories and releases; the pull-request sequence | checking whether a proposal was already decided or declined; finding which release brought a part, or how versions and releases are cut |
| [test-journal.md](design/test-journal.md) | | what was tried in the game for an item of the design: the date, the builds, what was seen and what was not tried | about to say that an item works in the game, or that it was never tried there; adding an entry after a game run |

## 1. Goals

[design/01-03-goals-injection-layout.md](design/01-03-goals-injection-layout.md#1-goals)

## 2. Injection: proxy `version.dll` (unchanged)

[design/01-03-goals-injection-layout.md](design/01-03-goals-injection-layout.md#2-injection-proxy-versiondll-unchanged)

## 3. Folder layout

[design/01-03-goals-injection-layout.md](design/01-03-goals-injection-layout.md#3-folder-layout)

## 4. Core and standard plugins

- [design/04-core-and-standard-plugins.md](design/04-core-and-standard-plugins.md#4-core-and-standard-plugins): core and standard plugins
- [design/04-anvil-script.md](design/04-anvil-script.md): `anvil-script`

## 5. A plugin package

[design/05-plugin-package.md](design/05-plugin-package.md#5-a-plugin-package)

### 5.1 `plugin.toml` (manifest v2)

[design/05-plugin-package.md](design/05-plugin-package.md#51-plugintoml-manifest-v2)

### 5.2 `symbols.toml`

[design/05-plugin-package.md](design/05-plugin-package.md#52-symbolstoml)

### 5.3 `settings.toml`

[design/05-plugin-package.md](design/05-plugin-package.md#53-settingstoml)

### 5.4 `translations/<code>.toml`

[design/05-plugin-package.md](design/05-plugin-package.md#54-translationscodetoml)

## 6. Game build identity

[design/06-07-build-identity-and-verification.md](design/06-07-build-identity-and-verification.md#6-game-build-identity)

## 7. Verification before loading

[design/06-07-build-identity-and-verification.md](design/06-07-build-identity-and-verification.md#7-verification-before-loading)

## 8. Changes

[design/08-changes.md](design/08-changes.md#8-changes)

### 8.1 Kinds of change

[design/08-changes.md](design/08-changes.md#81-kinds-of-change)

### 8.2 Chains

[design/08-changes.md](design/08-changes.md#82-chains)

### 8.3 Conflicts and unsafe sites

[design/08-changes.md](design/08-changes.md#83-conflicts-and-unsafe-sites)

### 8.4 Staging, handles, suspension

[design/08-changes.md](design/08-changes.md#84-staging-handles-suspension)

### 8.5 `AnvilCpuContext`

[design/08-changes.md](design/08-changes.md#85-anvilcpucontext)

### 8.6 The registry and the game's memory

[design/08-changes.md](design/08-changes.md#86-the-registry-and-the-games-memory)

## 9. Plugin API 2

[design/09-plugin-api.md](design/09-plugin-api.md#9-plugin-api-2)

## 10. Load order and failure policy

[design/10-load-order-and-failure-policy.md](design/10-load-order-and-failure-policy.md#10-load-order-and-failure-policy)

## 11. Settings

[design/11-settings.md](design/11-settings.md#11-settings)

## 12. Crash capture and attribution

[design/12-crash-capture.md](design/12-crash-capture.md#12-crash-capture-and-attribution)

## 13. Gameplay-affecting plugins

[design/13-gameplay-plugins.md](design/13-gameplay-plugins.md#13-gameplay-affecting-plugins)

### 13.1 `anvil-game`

- [design/13.1-anvil-game.md](design/13.1-anvil-game.md#131-anvil-game): `anvil-game`, the frame step, faults and the game service
- [design/13.1-anvil-game-world.md](design/13.1-anvil-game-world.md): `anvil-game`, the world service and its events
- [design/13.1-anvil-game-commands.md](design/13.1-anvil-game-commands.md): `anvil-game`, commands
- [design/13.1-anvil-game-reads.md](design/13.1-anvil-game-reads.md): `anvil-game`, what the world reads
- [design/13.1-anvil-game-camera-primitives.md](design/13.1-anvil-game-camera-primitives.md): `anvil-game`, the map camera and the game's primitives

## 14. Workshop distribution and trust

[design/14-workshop-and-trust.md](design/14-workshop-and-trust.md#14-workshop-distribution-and-trust)

### 14.1 How it is built (1.3)

[design/14-workshop-and-trust.md](design/14-workshop-and-trust.md#141-how-it-is-built-13)

### 14.2 The team's list

[design/14.2-team-list.md](design/14.2-team-list.md#142-the-teams-list)

## 15. Player UI

- [design/15-player-ui-overlay.md](design/15-player-ui-overlay.md#15-player-ui): player UI, `anvil-overlay`
- [design/15-player-ui-manager.md](design/15-player-ui-manager.md): player UI, `AnvilManager.exe`
- [design/15-player-ui-team-list.md](design/15-player-ui-team-list.md): player UI, the team's list in both apps

## 16. Tooling for authors

[design/16-tooling.md](design/16-tooling.md#16-tooling-for-authors)

## 17. Performance budgets

[design/17-performance-budgets.md](design/17-performance-budgets.md#17-performance-budgets)

## 18. Logging and status

[design/18-20-logging-security-build.md](design/18-20-logging-security-build.md#18-logging-and-status)

## 19. Security

[design/18-20-logging-security-build.md](design/18-20-logging-security-build.md#19-security)

## 20. Build, test, release

[design/18-20-logging-security-build.md](design/18-20-logging-security-build.md#20-build-test-release)

## 21. Open items and fog

[design/21-22-open-items-and-delivery.md](design/21-22-open-items-and-delivery.md#21-open-items-and-fog)

## 22. Delivery

[design/21-22-open-items-and-delivery.md](design/21-22-open-items-and-delivery.md#22-delivery)

### 22.1 Evolve, not rewrite

[design/21-22-open-items-and-delivery.md](design/21-22-open-items-and-delivery.md#221-evolve-not-rewrite)

### 22.2 Versions, repositories, releases

[design/21-22-open-items-and-delivery.md](design/21-22-open-items-and-delivery.md#222-versions-repositories-releases)

### 22.3 Pull-request sequence

[design/21-22-open-items-and-delivery.md](design/21-22-open-items-and-delivery.md#223-pull-request-sequence)
