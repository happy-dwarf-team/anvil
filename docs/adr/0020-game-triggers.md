# Game triggers on a scope: a plugin asks the game's script a question

Status: **accepted** (2026-12-03). Not built yet: `anvil-script.triggers` and the `trigger` test of map mode files follow in changes of their own.

Anvil reaches the game's script in three ways today, and none of them asks the game a question. A mod's script calls a plugin through an effect key ([ADR 0008](0008-plugin-script-effects.md)) and asks whether a plugin acts with `has_dlc = "anvil:<id>"` ([has-dlc-v1](../spec/has-dlc-v1.md)); a gameplay plugin changes the world with a mod's scripted effect ([ADR 0018](0018-scripted-effect-runs.md)). anvil-map's files have a rule language of their own ([map-mode-files-v1](../spec/map-mode-files-v1.md)), whose 26 tests each read one thing through `anvil-game.world`. A condition that is one line of script for a modder, such as "a core of the player's country that another country holds", is a plugin of 150 lines: `examples/player-cores` is compiled code because its rule cannot be written in a map mode file. This ADR decides how a plugin evaluates one of the game's triggers on a province or a country: how the trigger is given, on which scopes, where and when, at what cost, what it must never do, what it means in ironman and multiplayer, and how the map mode files' language and `has_dlc` stand next to it.

How to read the evidence. **[code]**: read in this repository. **[static]**: the bytes and the disassembly of the Steam 1.37.5 build, read with the lab's tools; addresses are RVAs of that build, with the GOG 1.37.5.2 address after a slash. **[hypothesis]**: not checked. No game was started for this ADR; the build's change runs the game.

## Decision

1. **One script bridge, in `anvil-script`, with two directions.** Script asks a plugin: effect keys (ADR 0008) and `has_dlc` (has-dlc-v1). A plugin asks script: scripted effect runs change the world (ADR 0018), and triggers, decided here, answer a question. Each direction keeps its own rules; this ADR adds the fourth service and changes none of the other three.
2. **A fourth service of `anvil-script`, `anvil-script.triggers` version 1**, with three functions: `compile` (a text to a compiled trigger), `evaluate` (a compiled trigger on a scope, to true or false) and `release`.
3. **The trigger is script text, parsed once by the game.** The text is what a mod writes inside a trigger block (`potential = { ... }`, `limit = { ... }`), in the game's own language, read by the game's own reader into the object an event's `trigger` holds. A mod's scripted trigger is named in that text as in any file (`my_trigger = yes`, `my_trigger = { COUNT = 3 }`), and the game finds it, takes its arguments and builds it. There is no second entry by name.
4. **The scope is a province or a country, and ROOT is the scope or a country the caller names.** A province with a country as ROOT is the form the game's interface uses when it highlights a decision's provinces: ROOT is the deciding country, the scope each province (below). There is no `FROM` other than the scope itself. A province is checked with `anvil-game.world` (its `province_limit`) and a country with the game's lookup of a tag, before anything is evaluated.
5. **Compile on the main thread from `anvil-game.ready` on; evaluate wherever `anvil-game.world` answers.** That is after an outer frame and inside `anvil-script`'s Day end, `execute` and `describe` ([ADR 0017](0017-world-window.md)), on the main thread, in a session. Elsewhere `evaluate` answers `ANVIL_ERROR_WRONG_PHASE`, and while a save loads too.
6. **Any plugin may ask.** A question changes nothing, so there is no gameplay gate: `affects_gameplay = false` evaluates as a gameplay plugin does, in ironman and in multiplayer, as it reads `anvil-game.world`.
7. **It never changes the game's state and never moves the game's random draw counter.** The service evaluates; it writes nothing of the world, posts nothing and draws nothing. The build's game test checks it (below).
8. **A text the game's reader finds a fault in is refused.** The reader writes its lines to `error.log` with the source name the caller gives, and `compile` answers `ANVIL_ERROR_INVALID_ARGUMENT` with no trigger. A trigger that compiled evaluates as the game's own would.
9. **A compiled trigger is the caller's until it releases it**, 1024 of them per plugin; a text is at most 16 KiB. The game's objects live in the service's memory and go through their own destructors.
10. **Map mode files gain one test, `trigger`, and keep the other 26.** The rule `trigger = { ... }` is compiled when anvil-map reads the file and evaluated on each province with the local player's country as ROOT. Files that mods ship today keep working unchanged.

## What the game does

**Reading a trigger block** [static]. Each statement of a trigger block goes to the game's trigger member reader (`0xB89F60` / `0xB88710`), which makes the trigger its key names and lets it read its value. For a key that is none of the game's triggers, the reader asks the database of scripted trigger templates (`0xACE580` / `0xACD110`). For a template that says it is valid (its vtable slot at `0x40`, as for scripted effects), the reader allocates `0xB0` bytes and builds the scripted trigger's object in place, with no constructor of its own to call; the object reads `= yes`, `= no` or a block of `NAME = value` pairs, and its build (`0xB9A490` / `0xB98C40`) reads the template's text with the values in place of `$NAME$`. That build makes a memory file over the text, a text lexer and a reader on its stack, in place, and gives the reader to the game's block reader (`0x17068B0` / `0x16F04D0`), the same function every block of script goes through. A scripted trigger's evaluation (`0xB99B30` / `0xB982E0`) evaluates its children as an `AND` block (`0xB98200` / `0xB969B0`) and compares the result with the wanted `yes` or `no`.

**The parts the service takes** [static]. The game has functions for each piece the build makes in place: a memory file over bytes (`0x171EB30` / `0x17087B0`, called by the network's package handlers), a text lexer over a file (`0x170DED0` / `0x16F7AF0`), a reader over a lexer (`0x1709830` / `0x16F3450`; with a source name for its error lines, `0x1709570` / `0x16F3190`) and its destructor (`0x1709950` / `0x16F3570`), and the root trigger an event, a mission or a subject type holds (`0x8B0F0` / `0x8B120`, called by their readers). The reader keeps a flag that a fault was reported: its report of an unexpected token (`0x1709E60` / `0x16F3A80`) sets the byte at `+0x20` of the reader. The root trigger's validation after reading is `0xB98A50` / `0xB97200`, and its evaluation slot is the `AND` block's. So `compile` does what the game does when it reads an event's `trigger = { }`, with a memory file in place of a file on disk, and `evaluate` calls the slot the game calls.

**The game's own evaluation on every province** [static]. When a decision, a mission, an estate agenda or an achievement shows the provinces it is about (their tooltips and their "go to" buttons in the interface), the game evaluates a province trigger over the whole map (`0xE1ADE0` / `0xE19530`, and the search for the first match `0xE1AF10` / `0xE19660`). It makes one sub-scope of the given scope with the game's sub-scope constructor (`0x6F7140` / `0x6F6430`), so ROOT stays the deciding country; then, for each province that is not sea, wasteland or otherwise left out by its flags, it writes the province's ID into the sub-scope (`+0x28`) and the tag `---`, not valid, as its country (`+0x2C`), and evaluates the trigger's children through their slot at `0x30`, stopping at the first false. It destroys the scope at the end (`0x947F0` / `0x94820`). So the game itself evaluates triggers over all its provinces from the interface, for one client, as often as a player moves the pointer over a decision.

## Why script text, not a scripted trigger by name

ADR 0018 chose a mod's scripted effect by name over script text from the plugin, for reasons about changing the world. They do not carry over to a question:

- **The checksum.** A scripted effect is in the game's checksum, so two players whose effects differ do not join one game. A trigger changes nothing, so a text outside the checksum cannot make two machines' campaigns differ by itself; only what a plugin does with the answer can, and that is the plugin's code, which every machine must have alike already (design §13). The text is part of that code.
- **One way to write it.** The text is the language mods already write, not a second one. A scripted trigger is still reachable, by its name inside the text, with the game's own handling of its arguments.
- **Fewer of the game's layouts.** A scripted trigger by name would mean building its object as the reader does, in place: two vtables, a string, an array and three more fields written by the service, with the template lookup that the reader also does in place. Text goes through the game's own constructors (memory file, lexer, reader, root trigger) and the game's block reader, which makes every object inside.
- **A whole rule in one file.** A map mode's rule holds its condition, as a decision holds its `provinces_to_highlight`. A mod does not need a scripted trigger in `common/` for each rule, and a modder reads the condition where it is used.

## Why these scopes

- **A province and a country are what the game's triggers take.** The game reads the province at `+0x28` of a scope and the country at `+0x2C` (ADR 0008, the `scope_province_site` and `scope_country_site` symbols of `anvil-script`).
- **ROOT as a country with a province scope is the game's own form** for "this country's view of a province" (above). It lets a rule say `is_core = ROOT` and `owned_by = ROOT`, which every modder knows from `provinces_to_highlight`. The service makes it as the game does: a scope of the country, then the game's sub-scope of it with the province and the tag `---`.
- **No FROM, no event targets.** A plugin that needs a second country names it in the text (`is_core = RUS`) or passes it as ROOT. A scope with saved event targets would carry state from the game's own events into a plugin's question.

## Where and when

- **Evaluate where the world answers.** A trigger reads what `anvil-game.world` reads, and more of it. After an outer frame the day is whole; inside the update the world window's three callbacks (ADR 0017) stand where the game reads and writes the world itself. In a frame drawn inside the update a day is half applied, and on another thread a pass is in flight, so the service refuses there for the reasons the world does. `anvil-script` asks `anvil-game.world` itself: its `province_limit` answers 0 wherever a call is not allowed [code], so one call both says whether the world answers at that moment and bounds a province's ID, and the two never disagree. Evaluation therefore needs `anvil-game.world`; inside the update it needs the world window of anvil-game 1.29.
- **Compile from `anvil-game.ready` on, on the main thread** (both as `anvil-game.game` reports them: `ready` and `main_thread_id`). Parsing reads the game's script databases (keywords, scripted trigger templates, religions, buildings), which the game has read by then, and none of the world. So a plugin compiles when it reads its own files, before a save is loaded, and a modder sees a fault at the start. No Anvil callback on the main thread runs while a parallel pass of the day is in flight (ADR 0017, "The main thread is not enough by itself"; the frames drawn inside the update come from serial code).
- **Not from a hook of the plugin's own**, inside the game's script or on another thread: such a call has no way to know the world is whole, and the service refuses it off the main thread.

## What it costs

- **Compile** is the game's parser on a short text, once per text: the same work as one trigger block of a mod at the start. ADR 0018 measured the build of a one-line scripted effect at 12 to 20 µs [live, ADR 0018]; a trigger's text is of that order [hypothesis].
- **Evaluate** is the game's own evaluation, plus the scope made and destroyed on the caller's stack per call: one, or two for a province with a named ROOT (the country's scope and a sub-scope of it, the pair the game's highlight makes). The game makes its sub-scope once per pass and rewrites its province; version 1 makes it per call, and keeping it between calls waits until the build measures the difference. A pass over about 4,900 provinces costs what the game spends when a player hovers over a decision whose provinces it highlights [hypothesis: the build measures it, before and after, against anvil-map's tests on the same file].
- **The bounds**: 1024 compiled triggers per plugin and 16 KiB per text keep a plugin's mistake from taking the game's heap; a map mode file has at most 64 rules per mode.

## What it must never do

- **Change the game's state.** The service calls the trigger's evaluation and the scope's constructor and destructor, nothing else. A trigger in the game reads (the slot is the evaluation every condition of the game goes through); whatever a single evaluation does beyond reading, the game's own interface already does on one client, from the tooltip of every decision the player points at.
- **Move the random draw counter.** No trigger of the game is known to draw a random number [hypothesis]. The game's counted random draw reports an error when it is called while a flag of the game is set (`0x1FD10C4`), which is set after every frame and clear at a Day end and in an `execute` [live, ADR 0018]. The build's game test evaluates triggers at both points and compares the game's count of random draws before and after; a trigger that moved it would be a finding that changes this ADR.
- **Run an effect.** A trigger block cannot hold effects; a plugin's effect key (ADR 0008) in the text is a fault of the reader, as in any trigger block.

## Ironman and multiplayer

- **A question is open to every plugin**, as reading the world is: a map mode works in ironman and in multiplayer, and so does a trigger rule in it.
- **An answer after a frame is one client's.** With the local player as ROOT it is meant to differ between clients, as the game's own highlight of a decision's provinces does. A plugin that only shows the answer (a map mode, a panel, a tooltip) needs nothing more.
- **A gameplay plugin that changes the campaign by an answer evaluates inside its Day end or its effect's `execute`**, with a ROOT that is the same on every client (never the local player), as it reads the world there (ADR 0017). The text is part of the plugin, so every client needs the same plugin and version, as for its code (design §13). Nothing here lets a gameplay plugin act in ironman or multiplayer without the player's opt-in.
- **Multiplayer evidence** for a gameplay plugin that acts on triggers needs the lab's full out-of-sync check; until a run has it, the service's documentation says it was tried in single player only.

## The map mode files' language and `has_dlc`

- **The 26 tests stay**, answered from `anvil-game.world` as today: they work without `anvil-script`, they cost one read each, and the numeric ones (`variable`, `modifier`, `value` with bounds and scales) need a number, which a trigger does not give.
- **The boolean tests are triggers already**: `flag` is `has_province_flag`, `owned_by` and `controlled_by` the triggers of those names, `core = RUS` is `is_core = RUS`, `religion` is `religion`, `area` is `area`, and so on. They are not reimplemented on the bridge, and the language gets no new test of that kind: a mod writes such a condition as `trigger`.
- **`trigger = { ... }`**: the block's text, compiled once with the file's name and line as the source, evaluated on the province with ROOT the local player's country (`anvil-game.world`'s `player`). With `owner = yes` it is evaluated on the owner, once per country and pass, as the owner's other answers are. With no player country, or without `anvil-script` 1.29's triggers, the rule passes no province, with one line in `anvil.log`, as a rule the installed anvil-game cannot answer does today.
- **Files of today** keep their meaning: `trigger` is a new key, and nothing else changes. An anvil-map before the build refuses the key and leaves that one mode out with a line in the log, by the file rule it has today.
- **`has_dlc = "anvil:<id>"`** stays what it is: the game's trigger asking whether a plugin acts. Inside a compiled text it answers as in any file, since the game's reader builds it.

## Considered options

- *A mod's scripted trigger by name, as ADR 0018 does for effects.* Rejected above: its reasons are about changing the world, and it needs more of the game's layouts. It stays reachable through the text.
- *The game's triggers by key with a value (`is_core`, `RUS`).* Rejected: the game's lookup of a trigger by key and the forms each takes, for less than one line of text gives.
- *More tests in the map mode files' language.* Rejected: each is code in anvil-map and a read in `anvil-game` for what the game's triggers already answer, and the language would chase the game's 992 trigger keywords.
- *Evaluate from any thread or point.* Rejected: a trigger reads the world, so it has the world's rule.
- *A gameplay gate.* Rejected: a question changes nothing; what a gameplay plugin does with the answer keeps its own gates.
- *A plugin's own trigger keys* (the mirror of ADR 0008 for questions). Not decided here; `has_dlc` covers whether a plugin acts.

## Consequences

- `include/anvil/anvil_script.h` gains the service, `AnvilScriptTrigger` (opaque) and `AnvilScriptScope`; `anvil-sdk` gets its Rust wrapper and `anvil.hpp` a C++ one (CONTRIBUTING, Rust parity). `docs/spec/script-triggers-v1.md` specifies it.
- `anvil-script` declares the symbols above per build; a build without them has no `anvil-script.triggers`, and the other services and `has_dlc` still load.
- `anvil-game` does not change: `anvil-script` asks `anvil-game.game` and `anvil-game.world` through their public tables, and without them `compile` and `evaluate` answer `ANVIL_ERROR_UNSUPPORTED`.
- `docs/spec/map-mode-files-v1.md` gains `trigger`; its scope sentence "no scripted triggers" changes; `examples/player-cores` gets a map mode file that says its rule in five lines, and the compiled plugin stays as the example of `anvil-map.modes` for plugin authors.
- A fault inside a trigger's evaluation is a crash of the game inside the caller, as a fault in the game's own interface would be.
