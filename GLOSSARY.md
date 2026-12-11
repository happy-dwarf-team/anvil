# Anvil

Anvil loads native plugins into Europa Universalis IV without modifying the game. This glossary fixes the words used for its parts and for the plugins built on it.

## Language

### Anvil and plugins

**Core**:
The part of Anvil that must work before any plugin loads or needs a view across all plugins at once, such as load order, the registry of changes and plugin approval. Nothing else belongs to it.
_Avoid_: loader (for the whole of Anvil), framework

**Library plugin**:
A plugin that offers services to other plugins.
_Avoid_: shared plugin, dependency plugin, framework plugin

**Standard plugin**:
A library plugin maintained by the Anvil project and released together with Anvil. It loads, fails and can be disabled or replaced like any other plugin.
_Avoid_: built-in plugin, core plugin, official module

**Loader**:
Anvil's `version.dll` since ADR 0026: the proxy that forwards the system's exports, chooses a version folder from `anvil/versions/current.toml`, checks it against its manifest and starts that folder's `anvil_core.dll`. It changes rarely, only together with the loader ABI it offers the core.
_Avoid_: Anvil (for the file), proxy (for the whole of `version.dll`)

**Version folder**:
`anvil/versions/<version>/`: one Anvil version's `anvil_core.dll`, crash helper, standard plugins and docs, with the `manifest.txt` that lists them. `current.toml` names the one that starts; the one before stays as `previous`, so a version that fails to reach the main menu three times is rolled back (ADR 0026).
_Avoid_: install folder, release folder

**Staged update**:
A newer Anvil version unpacked into its version folder, checked against its manifest and named in `current.toml` as the pending `current` while the older one still runs; it takes effect at the next start. The standard plugin `anvil-update` stages one on the player's "Update now", the Manager on "Update Anvil" (ADR 0026).
_Avoid_: installed update, pending update (`pending` is `current.toml`'s flag until the version reaches the main menu)

**Service**:
A named set of functions with a major version that one plugin publishes under its own id and other plugins look up.
_Avoid_: interface, API (for one plugin's offer), export

**Service version**:
The major version under which a service is published; within it the service only grows, and a breaking change, or a change of what it documents, is a new service version offered next to the old one. It never announces a new function or capability (ADR 0024).
_Avoid_: service API version, interface version

**Capability**:
A value a service takes or gives within its functions (a command type, a flag, a row kind, an event) that its provider says it has, asked through the service's `supports` (ADR 0024).
_Avoid_: feature (the player's word for what a module does), extension, service version (for a new value)

**Gameplay plugin**:
A plugin that declares it can change the simulation's state or results. Anvil takes its changes out of ironman and multiplayer games unless both the plugin's author and the player allow it there.
_Avoid_: cheat plugin, unsafe plugin

**Plugin translation**:
A file of a plugin package, `translations/<code>.toml`, with one language's words for the plugin's texts the player reads in the overlay and the Manager: its description and its settings' labels, descriptions, groups and option labels, each found by its English words.
_Avoid_: catalog (Anvil's own texts have catalogs; the Plugin catalog is the list of plugins), locale

**Module**:
A part of one plugin that `plugin.toml` declares with its own `affects_gameplay` and opt-ins, and that the player turns on or off by `<plugin>.<module>`; the plugin acts for it through the module's handle, so Anvil suspends it on its own (ADR 0011).
_Avoid_: feature (the player's word for what a module does), sub-plugin, component

**Start**:
One run of the game's process with Anvil in it, from the game's entry point to its exit.
_Avoid_: launch, run, session (a game session is another thing)

**Handle**:
What a plugin, or one of its modules that is on, acts through: every request it makes of Anvil carries one, and Anvil names, counts and suspends its changes by it.
_Avoid_: self (the parameter's name), owner (the handle's number in the registry of changes), context

**Plugin set**:
The plugins Anvil found at one start, in load order, each with its handles and its outcome.
_Avoid_: plugin list, plugin registry, loaded plugins (some are not)

**Outcome**:
What became of a plugin at one start: loaded, failed, skipped or disabled, with the reason for a failed or a skipped one. The reason is one value, made where Anvil decided it and carried unchanged to the log, `anvil.control` and the Manager. A module has no outcome of its own: it is on or off, and shares its plugin's.
_Avoid_: state, status, result

**Plugin inventory**:
What a game folder and its playset hold: every plugin with its manifest, the result of its check against the game, and its settings; for a mod's plugin also its approval.
_Avoid_: discovery (one part of taking it), plugin list, installed plugins

**Start plan**:
What one start would do with the plugins of a game folder: which load, in what order and with which modules on, and which do not load and why. The loader carries it out; `anvil check --game` and the Manager show it for the next start.
_Avoid_: resolution (the resolver is one part of it), load order (one part of it), outcome (what happened)

**Mod set**:
The mods enabled in the playset a start reads, each with its descriptor, name, version and Workshop id, in the playset's order (ADR 0015).
_Avoid_: playset (the game's file and its whole list), mod list, load order

**Settings profile**:
A set of module switches and setting values that a plugin declares in its `settings.toml` with the mods it suits; under Automatic the start plan picks the first whose `match` holds for the mod set. It applies wherever the player's layer says nothing; Custom means that layer is not empty (ADR 0015, ADR 0023).
_Avoid_: preset, configuration, access profile (Bellows' learned file lists)

**Module for mods**:
A module that names the mods it works with; it is available, and can be on, only at a start whose mod set has one of them, and at any other start it is off whatever the player chose (ADR 0025).
_Avoid_: mod-specific module, conditional module, gated module, mod's module (a plugin shipped in a mod is another thing)

**Player's layer**:
The choices a player made for one plugin: the values and module switches in `anvil/data/<id>/settings.toml` and the plugin's module pins. A value in effect is the player's layer's where it has an entry, else the settings profile's, else the plugin's default (ADR 0023).
_Avoid_: custom set (1.28's copy of a profile), overrides, user settings

**Module pin**:
An entry of `enabled_modules` or `disabled_modules` in `anvil.toml`: it wins over the plugin's file and counts as part of the player's layer. People and scripts write pins; the Manager and the overlay write a module's switch to the plugin's file (ADR 0023, which says "pin" for short).
_Avoid_: forced module, module override

**Plugin catalog**:
The list of the team's plugins that the Manager offers to install, each pinned to one release zip by its size and SHA-256 (`catalog/plugins.json`).
_Avoid_: store, marketplace, plugin registry

**Pin**:
The release a catalog entry names, with the zip's URL, size and SHA-256; the Manager installs a downloaded zip only when it matches the pin.
_Avoid_: lock (taken by `symbols.lock`)

**Set aside**:
A loader's `version.dll` renamed to `version.dll.anvil` or `version.dll.harmony` in the game folder, because the player runs the other of Anvil and EU4 Harmony. It is not installed anew to switch back, only renamed.
_Avoid_: disabled, backup (the Manager's `anvil-legacy-backup/`)

**Legacy text patch**:
EU4DLL or EU4 Unicode Patch: a `version.dll` loader with its files in the game folder, which Anvil replaces. The Manager recognizes one by its files, moves them to `anvil-legacy-backup/` and can put them back when Anvil is uninstalled.
_Avoid_: old loader, foreign DLL (for a recognized one), EU4DLL (for both)

**Game session**:
One loaded save or new game while it runs, from the moment it is playable until the player leaves it or loads another; it is ironman, multiplayer, both or neither.
_Avoid_: game (for this), campaign, match

**Suspension**:
The state of a plugin whose changes are all taken out of the game for a while, keeping their place, and come back unchanged when it is resumed.
_Avoid_: disabling (that lasts until the next start), unloading, pausing

### The team's list

**Approval**:
The player's consent that a plugin from a mod loads: it binds the plugin's id to one mod and covers one folder hash, so a new version of the plugin waits for a new approval. Local plugins are trusted by where they are and need none.
_Avoid_: trust (for one approval), permission, whitelisting

**Folder hash**:
The SHA-256 over every file of a plugin's folder, `<mod>/anvil/<id>/`, with its path and size, the same on every machine (design §14.1); what an approval and the trusted list name.
_Avoid_: DLL hash, zip hash (the pin's), checksum

**Symbols fingerprint**:
The SHA-256 of a `symbols.toml`'s list as the generated headers compile it (names and kinds in order, the values' constants), which `anvil gen` exports from the plugin's DLL and the loader compares before `anvil_plugin_load` (design §5.2). It binds a DLL to the list it was built from, not to an address or build.
_Avoid_: symbols hash, symbols.lock (the lock binds `symbols.toml` to a check against an `eu4.exe`)

**Trusted list**:
The plugin versions, by folder hash, that the Anvil team lists in `catalog/trusted.json` and that approve plugins from mods when the player opts in (ADR 0016). Players read "the team's list".
_Avoid_: whitelist, verified list, safe list, catalog (that is the Plugin catalog)

**Listed version**:
A plugin version whose folder hash is on the trusted list, with its basis: reviewed (the team read its source) or baseline (one of the team's versions current when the list began). It covers the plugin's folder (`<mod>/anvil/<id>/`), not the rest of its mod.
_Avoid_: community plugin (say unlisted version), trusted plugin, approved version

**Withdrawn version**:
A listed version that the team took off automatic approval for a stated kind and reason; it stays on the list for good and keeps its verified source.
_Avoid_: revoked version (a revocation is the player's), removed version, delisted

**Blocked hash**:
The folder hash of a plugin version that was never listed and is known to be harmful; the trusted list carries it only so Anvil can warn the players who approved it.
_Avoid_: blacklist, banned plugin, withdrawn version (only a listed version is withdrawn)

**Harmful hash**:
A folder hash the team found malicious with evidence: a blocked hash, or a listed version withdrawn for security and marked `harmful` (ADR 0016 A1). It is the mark that lets Anvil hold a plugin (A2).
_Avoid_: malware flag, held plugin (holding is what Anvil does with it)

**Cleared mark**:
A withdrawal or a block the team took back as a mistake (ADR 0016 A5). It stays in the list for good and readers treat it as no mark; a cleared block's hash stays unlisted.
_Avoid_: unwithdrawn, unblocked, reinstated version

**Withdrawal warning**:
What Anvil shows a player who runs, has installed or would approve a withdrawn version or a blocked hash; it offers to revoke or disable and never acts by itself.
_Avoid_: remote revocation, kill switch

**Hold**:
A `[[held]]` table in a game folder's `trust.toml` that names a folder hash the team's list marks harmful (ADR 0016 A2): the loader does not load that hash until the player overrules the hold in the Manager. The list marks; a game folder holds.
_Avoid_: block (the list's mark), revocation, quarantine

**List approval**:
An approval that the trusted list made for the player, who opted in; it counts as the player's in every other respect.
_Avoid_: auto-approval, trusted approval, verified approval

**Source level**:
What Anvil can say about where a plugin's code comes from: a verified source, a declared source or none. It says nothing about whether the plugin is approved or safe.
_Avoid_: trust level, verification status, provenance (for the level)

**Verified source**:
The repository and commit that the trusted list's CI verified, through the release's attestation, for a listed folder hash; a withdrawn version keeps it.
_Avoid_: signed plugin, trusted source, verified plugin

**Declared source**:
The `repository` that a plugin's `plugin.toml` names, which nobody has checked.
_Avoid_: source (alone, for this), claimed source

**Review checklist**:
The published rules, `catalog/REVIEW.md`, that a plugin version is read against before it is listed.
_Avoid_: audit, certification, policy (for the file)

**Signed envelope**:
`catalog/trusted.signed.json` or `catalog/plugins.signed.json`: one catalog file's exact bytes with a sequence and the signatures over them, which a reader fetches in place of the plain file (ADR 0021).
_Avoid_: signature file, detached signature, signed list (for the plain file)

**Signing key**:
One of the maintainer's offline ECDSA P-256 keys, a primary and a recovery key, each on a hardware token of its own, whose public halves `catalog/keys.json` lists and every release builds in. CI and agents only verify.
_Avoid_: CI key, release key, certificate

**Sequence floor**:
The lowest sequence a reader accepts in a fetched envelope: the highest of the built-in envelope's, the one accepted in this run of the program and the one recorded for the game folder in `anvil/data/anvil/catalog-seen.toml`. It keeps an older signed copy from replacing a newer one.
_Avoid_: version (of the list), rollback counter

### Changing the game

**Game build**:
One `eu4.exe` that Anvil knows by its PE header and SHA-256, named by a build id with the store and the version, such as `eu4-1.37.5.2-gog-win64`. Symbols are declared for game builds.
_Avoid_: version (two GOG builds share 1.37.5), edition, platform

**Symbol**:
A game address that a plugin declares together with what must be found there, such as the expected bytes, the kind of memory or the value a pointer holds. One declaration may give it a different address and bytes in each game build.
_Avoid_: offset, signature, address (for a declared one)

**Change**:
One modification of the game's code or data by a plugin: a function hook, a mid hook, a block replacement, a call redirect, a byte patch, a pointer swap or an import replacement.
_Avoid_: patch (as the general word; a byte patch is one kind of change), modification, tweak

**Hook**:
A change that runs plugin code when the game reaches a symbol: a function hook at the start of a function, or a mid hook at any instruction.
_Avoid_: detour (for the whole change), interception

**Block replacement**:
A change that runs plugin code instead of a declared block of game instructions, which never run, and then resumes at the block's end or at another declared symbol.
_Avoid_: mid hook (for this; a mid hook lets the original code run), code cave, skip hook

**Chain**:
The ordered changes of several plugins at one address, each passing control or the previous value to the next.
_Avoid_: stack, hook list

### Map modes

**Plugin mode**:
A map mode that a plugin registers with the service `anvil-map.modes`, known by its id `<plugin-id>.<name>`; the plugin gives its colours and tooltip lines, and the game shows its button on the minimap's list.
_Avoid_: custom map mode, user map mode, mapmode (as one word in prose)

**Borrowed number**:
A value of the game's map mode enum that `anvil-map` has lent to one plugin mode for the whole process; the game's own mode under that number is not shown while it runs, not even from the console.
_Avoid_: slot, map mode id (the id is the text), enum value (for a lent one)

**Number pool**:
The 13 values of the game's map mode enum that `anvil-map` may lend: 80–83 first, then the debug modes 50, 57–60, 66, 68, 71 and 84.
_Avoid_: slots, free modes

### Script effects

**Script effect**:
A word of the game's script language that does something when the game runs it, such as `add_treasury = 50` in an event option. A plugin's script effect is one that a gameplay plugin adds through `anvil-script` and a mod writes like the game's own. It takes one value (`key = value`) or, registered for it, a block of members (`key = { name = value ... }`), each a name and a value.
_Avoid_: command (the game's commands are what its clients exchange), script hook, custom effect (for the service)

**Effect key**:
The word on the left of a script effect, `chisel_set_terrain` in `chisel_set_terrain = mountain`. A plugin's key starts with its id.
_Avoid_: effect name, keyword (for the game's own lexer words)

### Game commands

**Game command**:
An object the session queues, the host of a multiplayer game sends out and every machine runs at the same place in the queue. The unit panel's buttons and `anvil-game.commands` make them.
_Avoid_: order, action

**Post**:
Handing a game command to the session's queue. A posted command has not run yet: it runs at the session's next turn of the queue, and in multiplayer it is only on its way to the host.
_Avoid_: send, execute

**Intent**:
The state a plugin asks for, such as "drilling", which `anvil-game.commands` turns into a command only for the units whose state differs.
_Avoid_: toggle

**Pending event**:
An event the game waits on a choice for, known by its pending id; one pending event has at most one event window.
_Avoid_: open event, pop-up

### The game's day

**Day end**:
The moment after the game has finished a day (with its month and year) on the main thread, before it compares checksums, when no worker thread runs. A gameplay plugin is called there through `anvil-script.day_end`.
_Avoid_: daily tick hook, after tick, end of tick

**World window**:
The span of a callback `anvil-script` makes from the game's update (a Day end, an effect's execution or description) in which `anvil-game.world` answers, though no frame has ended. Only `anvil-script` opens it.
_Avoid_: world lock, snapshot, mid-tick reads

**Scripted effect run**:
One execution of a mod's scripted effect that a gameplay plugin asks for through `anvil-script.scripted_effects`, with arguments, on a province or a country, inside the plugin's own Day end callback or its own effect's execution. It is how a plugin changes the world: the game's effects make the change.
_Avoid_: write, command, script call

**Compiled trigger**:
A trigger block's text that the game's reader has parsed once for a plugin, through `anvil-script.triggers`, and that the plugin then evaluates on provinces or countries to true or false. A question to the game's script: it changes nothing.
_Avoid_: condition object, script query, predicate

**Script bridge**:
Every path between Anvil and the game's script, in both directions: script asks a plugin (effect keys, `has_dlc`), a plugin asks script (scripted effect runs, compiled triggers). All of it is in `anvil-script`.
_Avoid_: script API, scripting layer

### The script profiler

**Script block**:
One `AND` block of a trigger or one block of effects, as the game runs it: the `trigger` of an event, a decision's `potential`, a `limit`, an option's effects. `anvil-script-profiler` sees every one the game runs.
_Avoid_: script, clause, scope (a scope is what a block runs on)

**Root block**:
The outermost script block of its kind running on a thread: the only one the profiler times, with the blocks it runs inside it counted toward it. Triggers and effects have separate roots, so a `limit` inside an effect is a root trigger.
_Avoid_: top-level block, parent

**Owner**:
The event, event option, decision, on_action, casus belli, triggered modifier, mission, church aspect or scripted trigger a root block belongs to, with the block's role there (`trigger`, `potential`, `effect`...). The profiler's rows are owners with their roles; a block whose owner it cannot tell is "no owner found".
_Avoid_: source, parent object, definition

**Profiling span**:
The game time between the start and the end of one measurement of `anvil-script-profiler`: its hooks exist only then. A load, leaving to the menu or quitting interrupts it.
_Avoid_: session (a game session is another thing), recording, run

### Model reload

**Mesh type**:
What one `pdxmesh = { ... }` entry of an `interface/**/*.gfx` file becomes in the game: a name, a `.mesh` file, a scale, a cull distance and the animations by id. Entities and units draw mesh types by name. `anvil-model-reload` reloads a mesh type in place; it cannot add one.
_Avoid_: model (a model is what the player sees), mesh (the file), pdxmesh

**Entity**:
An `entity = { ... }` of a `.asset` file: which mesh type a unit or a map object draws, with its states and attachments. `reload assets` reads the entities again, but a unit or a map object keeps the 3D instance it was created with; `anvil-model-reload` clears every province's map objects afterwards with the game's own functions, so the game creates them again from the new entities.
_Avoid_: asset (the file), unit graphics

### When the game crashes

**Crash report**:
What Anvil writes when the game crashes: where it happened and which plugins were involved, on one of four levels (in a plugin's code, in a plugin's change, a plugin on the stack, no plugin involved). Only the crash address and the frames the walk unwound set the level; a plugin that only the stack scan found is named as possibly on the stack. It never says which plugin caused the crash.
_Avoid_: crash log, blame, culprit

**Safe mode**:
A start that loads no plugins except the standard ones needed to explain it, because the two starts before it failed and no crash of theirs was in a plugin (or a safe start with those plugins off failed too).

**Safe start**:
A start that leaves out the plugins the crashes of the two failed starts before it were in, or, in safe mode, every plugin but the standard ones.

**Failed start**:
A start that crashed before a game was running, or ended before the main menu without its own exit (killed, or hung). A start the player closed before the menu is not one, nor is one that Windows ended as it shut down, restarted or signed out.

**Crash helper process**:
`anvil/anvil-crash.exe`, which Anvil starts next to the game at each start: at a crash it writes the minidump from outside the game, and when the game ended without writing its end in the start journal (killed, or a crash that ended it) it writes that end. See ADR 0022.

**Start journal**:
`anvil/data/anvil/start-journal.txt`: the last starts, each with how far it came (its stage) and how it ended. Safe mode decides from it.
_Avoid_: recovery mode, failsafe, disabled mode

### Start-up benchmark

**Start-up benchmark**:
A measurement on the player's computer of how long the game takes to start without one plugin and with it.
_Avoid_: benchmark (alone; that names Anvil's microbenchmarks), performance test

**Benchmark series**:
The starts run for one start-up benchmark, alternating between the two arms, which ends complete or stopped and gives one benchmark report.
_Avoid_: run, session, test

**Benchmark start**:
One start of the game in a benchmark series, which quits by itself once the game is ready and the participants are done.
_Avoid_: run, iteration, launch

**Arm**:
One side of a start-up benchmark: without the compared plugin, or with it.
_Avoid_: variant, mode, A/B (for the side itself)

**Compared plugin**:
The plugin a benchmark series leaves out in one arm and loads in the other.
_Avoid_: tested plugin, target

**Start time**:
The time from the creation of the game's process to the moment the game is ready for plugins, the value a benchmark start measures.
_Avoid_: load time, time to menu

**Open cost**:
The time per file that the first opens of the game's files take in one start; it tells a warm start from a cold one.
_Avoid_: disk speed, I/O time

**Warm start**:
A benchmark start whose open cost shows the files were already at hand, as in most starts after the first since boot.
_Avoid_: hot start, cached start

**Cold start**:
A benchmark start whose open cost shows the files had to be reached anew, such as the first start after a boot or after an antivirus definitions update.
_Avoid_: cold boot, first run

**Unclear start**:
A benchmark start whose open cost is neither clearly warm nor clearly cold; it counts in neither group.
_Avoid_: lukewarm start, borderline start

**Discarded start**:
A benchmark start kept in the report with its reason but counted for neither arm.
_Avoid_: failed start, invalid run

**Learning start**:
A benchmark start that a participant declares not representative for itself, such as a plugin's first start on a new mod set; it is a discarded start.
_Avoid_: warm-up start, first run

**Benchmark participant**:
A plugin that joins a start-up benchmark when it loads and promises to say when its work after the game is ready is done.
_Avoid_: benchmark plugin

**Benchmark field**:
A number, option or flag that a plugin adds to each benchmark start's row; never text.
_Avoid_: metric, custom field, stat

**Start record**:
What Anvil writes about one benchmark start for the Manager to read after the game has quit.
_Avoid_: timing file, start log

**Benchmark report**:
The one document a benchmark series gives, which the player sees, keeps and may send or copy, byte for byte the same.
_Avoid_: result file, telemetry

**Benchmark receiver**:
The endpoint of the Anvil project that accepts sent benchmark reports.
_Avoid_: telemetry server, backend, collector

**Day of receipt**:
The UTC date the benchmark receiver stores with a report, its only addition to it.
_Avoid_: timestamp, received at
