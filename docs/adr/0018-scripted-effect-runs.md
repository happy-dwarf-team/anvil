# Scripted effect runs: a gameplay plugin changes the world with a mod's scripted effect

Status: **accepted** (2026-12-03), built in the same change (Anvil 1.29).

With [ADR 0017](0017-world-window.md) a gameplay plugin reads the world at the two points it has inside the game's update: the Day end ([ADR 0009](0009-day-end.md)) and the execution of an effect of its own ([ADR 0008](0008-plugin-script-effects.md)). It still had no way to change the world there except code of its own on the game's memory. [ADR 0004](0004-plugins-without-addresses.md), stage 3, outlined one path, "a small service that posts a short list of existing commands", which became `anvil-game.commands` (anvil#256). This ADR decides how a plugin changes the world from inside the update: by posting commands from there, or by running the game's own effects on a scope. It chooses effects, and amends stage 3 of ADR 0004, whose first point said every change goes through a command.

How to read the evidence. **[code]**: read in this repository. **[static]**: the bytes and the disassembly of the Steam 1.37.5 build, read with the lab's tools; addresses are RVAs of that build, with the GOG 1.37.5.2 address after a slash. **[live]**: seen in the game ("Seen in the game" below). **[hypothesis]**: not checked.

## Decision

1. **A third service of `anvil-script`, `anvil-script.scripted_effects` version 1, with one function, `run`.** It runs one scripted effect of a mod (a file in `common/scripted_effects`), named by the caller, with the arguments the caller gives, on a province or on a country.
2. **Only inside the caller's own Day end callback or its own effect's `execute`.** Everywhere else `run` answers `ANVIL_ERROR_WRONG_PHASE`: after a frame, in a `describe` (a tooltip changes nothing), in another plugin's callback, on a thread `anvil-script` did not call.
3. **Only gameplay plugins, by the gate of ADR 0008.** A plugin with `affects_gameplay = false` gets `ANVIL_ERROR_WRONG_KIND`. A suspended plugin's callbacks are not called (ironman, multiplayer, design §13), so it runs nothing: the gameplay policy needs no second rule here.
4. **The game does every step.** `run` does what the game does when a script names a scripted effect: the game finds the template by its name, constructs the effect object, takes the arguments, builds the effect's children with its parser and validates them; then the game's execution of that object runs on a scope the game's constructor made. `anvil-script` writes nothing of the world.
5. **The scope is the target alone.** The province, or the country, is the scope and its `ROOT`; there is no `FROM`. A run takes exactly one of the two. A country is checked with the game's own lookup of a tag and a province with `anvil-game.world` (its `province_limit`), before anything is built: the game's effects do not check a province ID.
6. **Arguments are short literal texts.** A name is `[A-Za-z0-9_]`, a value `[A-Za-z0-9_.:@-]`: a number, a name or a tag. A value cannot close the block it is put into, start a comment, quote, or name another argument. At most 16 arguments, each once.
7. **A random choice inside the run comes from a seed the service derives**: at a Day end from the date and the subscriber's place, in an `execute` from the seed of the scope the game gave the caller's effect; then from the run's place in the callback and its target. Nothing is drawn from the game's random stream to make it.
8. **Built effects are kept.** The service keeps each effect it built, by name and arguments, and executes it again from there: 256 of them, and past that the one unused longest is destroyed by the game's destructor. One in use is never given up.
9. **A run may nest four deep.** A scripted effect may use a plugin's own effect, whose `execute` may run another scripted effect. The fifth open run answers `ANVIL_ERROR_LIMIT`.
10. **`anvil-game.commands` stays what it is**: the path for what a player does, from a frame, through the session's queue. The two do not overlap (below).

## What the game does when a script names a scripted effect

[static] The member reader of effects (`0x5DEC50`), for a key that is none of the game's effects, asks the table of scripted effects (`0xACB870` / `0xACA400` answers the table, `0xACC3C0` / `0xACAF50` finds a template by a name and answers an empty template for a name it does not have). When the template says it is valid (its vtable slot at `0x40`), the reader allocates `0x80` bytes (`0x5E4E36` / `0x5E4906`) and calls the scripted effect's constructor (`0xDD3BF0` / `0xDD2340`): an effect object with the template and an empty array of arguments at `+0x58`. Each `NAME = value` of the block the script wrote is appended to that array as a pair of the game's strings (`0xB9DE40` / `0xB9C5F0`). The build (`0xDD47B0` / `0xDD2F00`) then makes the object's children, ordinary effects of the game, from the template with the values in place of `$NAME$`.

[static] After a file is read the game validates each effect (`0x5EDDD0` / `0x5ED8A0`: the effect's vtable slot at `0x50`, then the same for every child). An effect runs through its execution slot with a scope. A scope's constructor (`0x94590` / `0x945C0`) takes a country's tag, a province ID and a seed: it stores the tag at `+0x2C` and the province at `+0x28`, makes the scope its own root, `FROM` and previous scope, and writes the seed three times (`+0x38`, `+0x3C`, `+0x40`); `0x947F0` / `0x94820` destroys it. A tag comes from the game's lookup (`0x286120` / `0x2860D0`) in the country database, which answers the tag `---`, not valid, for a text it does not know.

[code] `run` calls these functions in that order, with the caller's name and arguments where the reader has a script's tokens, and with memory of its own for the effect object and the scope (`plugins/anvil-script/src/plugin.cpp`; the checks, the seeds and the table are `src/scripted.cpp`, without the game). The object is checked before it runs: its vtable and its execution slot must be code of `eu4.exe`. Every size and offset comes from the verified bytes of a symbol; a layout the plugin has no room for leaves the service out, and the plugin's other services load.

## Why effects on a scope, not commands

- **A command is what a player does, and the update has no player.** A command goes through the session's post, which stamps the sender; in multiplayer only the host sends it out, and every machine runs what comes back (anvil#256, "One way in"). At a Day end every machine with the plugin runs the same callback. If each posted, the host would send out one command per machine and the change would happen that many times. If only the host posted, the plugin would act by a machine's role, which is the kind of difference a gameplay plugin promises not to have.
- **The command service does not post from there, by its own rule.** anvil#256, point 4: "Main thread, between frames. [...] Never from a hook inside the tick, a command's execution or the loader." So `anvil-game.commands` answers `ANVIL_ERROR_WRONG_PHASE` in the world window (ADR 0017, point 4). The rule could be lifted for a Day end; the points before and after this one would stay.
- **Posted is not happened.** A command runs at a later turn of the queue. A plugin that read the world at a Day end would change the world of another day, and it could not tell from the call whether the change happened.
- **The game has commands for what its interface does.** What a mechanic needs (base tax, a flag, a modifier, an event, a change of terrain) is mostly no button, so there is no command to post. Effects are the game's own vocabulary for changing the world, the one every mod already writes.
- **Inside the update a direct change is in order.** ADR 0004, stage 3, point 2: "A direct write can only happen inside something every machine runs at the same point: a command or the tick." The Day end is in the day's command and before its checksum (ADR 0009); an effect's `execute` stands where the game's next effect stands (ADR 0017). The game changes the world at the same points with the same effects: the on-actions and events of the day's serial parts, and the command of an event option.
- **The change is the game's own state.** What an effect writes is saved with the game, reaches a player who joins a running game, and is under the daily checksums as far as the same effect in a mod's event is (stage 3, points 4 and 8). A plugin's own write to memory has to prove each of those by itself.

So the two paths do not compete. A player's action, which starts in one machine's frame, is a command: `anvil-game.commands`. A mechanic, which every machine computes alike inside the update, is an effect: this service. A plugin that wants a player's choice to change the world lets a mod offer a decision or an event option whose effect is the plugin's key (ADR 0008); the game turns the click into a command, and the plugin's `execute` runs on every machine.

## Why a mod's scripted effect, by name

- **The script is in the checksum.** The game's checksum covers the mod's `common/` files, so two players whose scripted effects differ do not join one game. A text compiled into a plugin is in no checksum of the game; only Anvil's hash, which players compare by hand (design §13), would stand between two versions of it.
- **The modder can read and change what happens.** The plugin computes what and where (the numbers, the province); the mod says how, in the language its author knows, and another mod can replace the scripted effect as it replaces any other.
- **No text from the plugin reaches the parser except the values**, and point 6 keeps a value from being more than one value. The parser, its errors in `error.log` and the validation are the game's.
- **Not the game's effects by key** (`add_base_tax` with a value). It would need the game's lookup of an effect by its key and the forms each effect takes; a scripted effect of one line is the same thing with no further symbol, and it has a name a modder finds in a file.
- **Not typed writes** (`set_base_tax(province, value)`). Each is an address and a layout of its own, and it would skip what the game's effect does around the write: the recalculations, the modifiers, the messages.

## Why only inside the caller's own callback

- **Not from a frame.** Frames differ between machines (stage 3, point 2). A queue filled in a frame and run at the next Day end would make what one player selected, or when they pressed a key, part of the campaign on that machine only.
- **Not in `describe`.** A tooltip is built on one machine (ADR 0017, point 7).
- **Not in another plugin's callback.** The gate and the suspension are per plugin. A suspended plugin whose callbacks are skipped could otherwise still change the world from a service it offers to a plugin that is not suspended; and the log line of a refused run names the owner of the callback.
- **How it is known** [code]: `anvil-script` notes on the calling thread which plugin's callback it is making, and of which kind, around every `execute`, `describe` and Day end callback. `run` compares the caller with that note. Each note also carries the seed of point 7 and counts the runs made under it.

## Why a derived seed

The game's scope carries a seed (above), and a random effect in a run takes its choice from it: a `random_list` in a run left the game's count of random draws where it was [live]. So a run needs a seed that is the same on every machine and differs from run to run. At a Day end no scope exists, so the seed starts from the date (the hours the game counts) and the subscriber's place in the order of ADR 0009; in an `execute` it starts from the seed the game put in the caller's scope, which every machine has. The run's number within the callback and its target are mixed in, so two runs of one callback do not repeat each other. Drawing a seed from the game's random stream was the other choice; it would add draws the game does not make, the one thing stage 3, point 3, forbids.

## Why a table of built effects

The game builds a scripted effect once, when it reads the script that names it, and executes it many times. A run is such a use, so it is built once for a name and a set of argument values, whatever the target, and kept.

Measured on one-line effects [live]: a run of a kept effect took 1 to 12 µs. `add_base_tax` took 74 µs kept and 114 µs with its build, so there the game's effect is the cost. One kept run took 499 µs, the first of a Day end. A first run with its build took 12 to 20 µs, and 5.1 ms once, for the first build of the process. 344 runs over 300 different values of one argument, each value a build, with the table destroying its oldest entry past 256, took 1.3 ms and 1.1 ms: about 4 µs a run.

So a build is cheap, and the table is not what makes a run affordable. It is there because a build grows with the scripted effect's text and a kept run does not, because each build allocates from the game's heap and frees to it, and because the common use is one effect on many targets (each province of a country at a Day end), which the table makes one build. 256 sets bound its memory, and a plugin that passes computed numbers is told to round them to few values.

The object's memory is `anvil-script`'s, so it is destroyed through its own destructor slot with the flags that free nothing, and then freed by the plugin; what the game allocated inside it (the children, the strings) the game frees.

## Considered options

- *Post commands from the Day end.* Rejected above: one command per machine, a post the session refuses there, and no command for most changes.
- *A queue of runs filled after a frame.* Rejected: a frame's state would become part of the campaign on one machine.
- *Script text from the plugin, parsed by the game.* Rejected: outside the game's checksum, and a second way to write what mods already write.
- *The game's effects by key.* Rejected: more symbols for less than a scripted effect of one line gives.
- *Typed write functions.* Rejected: an address per field, and none of what the game's effect does around the write.
- *Runs from any callback of a gameplay plugin.* Rejected: suspension is per plugin.
- *A seed drawn from the game's random stream.* Rejected: extra draws.
- *Build on every run.* Rejected: a build is cheap for one line (above), but it grows with the script and uses the game's heap on every run.
- *The service in `anvil-game`.* Rejected as in ADR 0009: `anvil-game` puts nothing in the game's update and safe mode keeps it.

## Consequences

- `include/anvil/anvil_script.h` gains `AnvilScriptArgument`, `AnvilScriptRun` and the service; `anvil-sdk` gets its Rust wrapper (CONTRIBUTING, Rust parity).
- `anvil-script` declares 27 symbols per build (16 before), on the Steam build and both GOG builds. A build without the eleven new ones has no `anvil-script.scripted_effects`; effects, the Day end and `has_dlc` still load.
- A run on a province needs `anvil-game` 1.29, which `anvil-script` still does not depend on: without its world, and while a save loads (an `on_startup` effect, ADR 0017), such a run answers `ANVIL_ERROR_UNSUPPORTED`. A run on a country needs nothing of `anvil-game`.
- ADR 0004, stage 3, is amended: its point 1 ("It goes through a game command") no longer covers every change.
- A fault inside the scripted effect is a crash of the game inside the plugin's callback, as a fault in the callback is (ADR 0008, ADR 0009).
- A mod that must know a plugin ran lets the scripted effect leave a flag or a modifier, and tests it with the game's triggers (the rule of `has_dlc`, docs/spec/has-dlc-v1.md).

## Seen in the game

A copy of the Steam 1.37.5 game, single player, the base game with a test mod; a late-game Russia save from 1719-03-17, run for 106 days and driven through Tongs (a check, not a measurement; 2026-12-03). A probe plugin with `affects_gameplay = true` made each run below once from an `execute` and once from a Day end callback, and read the world before and after with `anvil-game.world`.

| Run | Result | Seen |
| --- | --- | --- |
| After a frame, and in a `describe` | `WRONG_PHASE` | nothing changed |
| `add_treasury = $AMOUNT$` on RUS, `AMOUNT = -7` | `OK` | the treasury fell by 7.000 |
| The same again, and with `AMOUNT = -5` | `OK` | by 7.000 again, then by 5.000 |
| `add_base_tax = $AMOUNT$` on province 295, `AMOUNT = 2` | `OK` | base tax 15 to 17 in the `execute`, 17 to 19 at the Day end |
| A scripted effect without arguments that sets a country flag | `OK` | the flag is set |
| A name the game does not have | `NOT_FOUND` | one line in anvil.log |
| The tag `XXZ`; province 99999 | `NOT_FOUND` | |
| A value with a brace; a province and a country together | `INVALID_ARGUMENT` | |
| A scripted effect with a `random_list` | `OK` | the game's count of random draws did not move |
| A scripted effect that uses the plugin's effect, whose `execute` runs another | `OK` | both ran |
| The same, running itself | `OK` three levels down, `LIMIT` at the next | |

- **The game's own guard.** The game's counted random draw reports an error when it is called while a flag of the game is set (a byte at `0x1FD10C4`) [static]. The probe read the flag at each callback: clear at 106 of 106 Day ends and 1522 of 1522 executions, set after 105 of 105 frames [live]. So the game itself counts those two points as places where the campaign's random stream may be used, and the end of a frame as one where it may not.
- **The table.** A second run of the same game: 344 runs over 300 values of one argument answered `OK` 344 times, twice over, with the costs above.
- The game ran on without a crash and no plugin went inactive.

## Limits

- **Multiplayer was not tried.** That every machine makes the same change is argued from the place of the two callbacks in the update, from the script being in the game's checksum and from the derived seed. No multiplayer game ran with a plugin that runs scripted effects, so there is no result of the game's sync check. A gameplay plugin's `allow_multiplayer` stays its author's promise and the player's opt-in (design §13), and every machine needs the same plugin, version, settings and mod. The multiplayer run of the command service (anvil#256, step 3) is open too, so neither path has a multiplayer result yet.
- GOG was not run in the game: its eleven symbols are verified by their bytes only (`symbols.lock`).
- The effects tried are the ones in the table: a number of a country, a number of a province, a flag, a `random_list`, a plugin's own effect. Effects that open a window, start an event or spawn a unit were not tried from a run.
- How a `random_list` spreads its choices over the derived seeds was not measured, only that it draws nothing from the game's stream.
- The costs are of one-line effects on one machine; a long scripted effect builds longer.
- Ironman was not tried: there the plugin is suspended unless the player opted in, by the rule every gameplay plugin has.
