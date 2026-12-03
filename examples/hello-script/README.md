# hello-script: a gameplay plugin that reads the world and changes it

A small plugin and the mod that goes with it. Together they show the three things a gameplay plugin gets from the standard plugin `anvil-script` (header [`anvil_script.h`](../../include/anvil/anvil_script.h)), and the one pattern that keeps such a plugin in step with the game:

**read the world, let a scripted effect of the mod change it, read again**, only at the two points where every machine of a game does the same thing: inside the plugin's own script effect and at the Day end.

The plugin writes nothing to the game's memory and has no `symbols.toml`. `anvil-script` and `anvil-game` know the game; the change itself is made by the game's own effects, from a file of the mod.

## What it does

| | In the mod | In the plugin |
| --- | --- | --- |
| A script effect with a block | `hello_script_develop = { amount = 2 note = "the capital" }` in a province scope | reads the province's base tax (`anvil-game.world`), runs the mod's scripted effect `hello_script_add_base_tax` with `AMOUNT = 2` on that province (`anvil-script.scripted_effects`), reads again and logs both values; `describe` gives the tooltip line |
| A script effect with a value | `hello_script_log = "from the option"` | logs the value and the scope |
| The Day end | the scripted effect `hello_script_new_year` (one prestige and a country flag) | on the first day of each year, reads who owns province 1 and runs that scripted effect on the owner |

## The files

- [`hello.cpp`](hello.cpp): the plugin, about 200 lines of C++ on the C header.
- [`plugin.toml`](plugin.toml): `phase = "early"` and `affects_gameplay = true`, which `anvil-script` asks of a plugin that adds effects, and the dependency on `anvil-script`.
- [`mod/`](mod): the mod. [`common/scripted_effects/hello_script.txt`](mod/common/scripted_effects/hello_script.txt) holds the two scripted effects the plugin runs; [`events/hello_script.txt`](mod/events/hello_script.txt) is an event whose option uses the two effects the plugin adds.

The plugin and the mod depend on each other by name: the plugin runs `hello_script_add_base_tax` and `hello_script_new_year` with the argument `AMOUNT`, and the mod writes the keys `hello_script_develop` and `hello_script_log`. [`tests/hello_script_tests.cpp`](../../tests/hello_script_tests.cpp) loads the built plugin on stand-ins of the services, reads the mod's file and fails when one side changes a name the other uses.

## Try it

It needs Anvil 1.29 or newer. On an older Anvil the plugin loads, keeps `hello_script_log` and says in `anvil.log` what is missing.

1. Build the tree (the examples build with it) or build this folder with the SDK, as [`examples/hello-cpp`](../hello-cpp) does. The plugin's folder is `build/plugin/hello-script`.
2. Copy that folder to `anvil/plugins/hello-script` in the game's folder.
3. Copy `mod/` to the game's mod folder (`Documents/Paradox Interactive/Europa Universalis IV/mod/hello_script`), put a `hello_script.mod` next to that folder with the lines of [`mod/descriptor.mod`](mod/descriptor.mod) and `path="mod/hello_script"`, and turn the mod on in the launcher.
4. Start a single player game without ironman, open the console and run `event hello_script.1`.

The event's option shows what the effects would do, from `describe`: under the capital's name, `Base tax 32 -> 34 (hello-script)`, and `Writes "from the option" to anvil.log`. Choosing it writes to `anvil.log`:

```
[hello-script] hello_script_develop: province 33: base tax 32 -> 34 (amount 2, result 0, note: the capital)
[hello-script] hello_script_log = from the option in province 0 of 'RUS'
```

and on the next first of January:

```
[hello-script] day end 1720-01-01: RUS owns province 1: prestige 100 -> 100 (result 0)
```

(Russia held province 1 in that game and its prestige was at the game's limit of 100; the country flag `hello_script_new_year` was set.) The numbers are from a run of Steam 1.37.5 on 3 December 2026.

Without the plugin the game logs `Unknown effect type. Key: hello_script_develop` in `error.log` and skips only those two lines of the event.

## What to copy into your own plugin

- **Ask for the service versions that carry what you use.** A block effect needs version 2 of `anvil-script.effects`. A plugin that reads the world inside a callback asks for version 2 of `anvil-game.world`; an Anvil before 1.29 has only version 1, whose reads answer `ANVIL_ERROR_WRONG_PHASE` there. The example treats each as optional and says what is missing; a plugin that cannot work without them declares `version = "^1.29"` for `anvil-script` instead.
- **Read `size` before a newer field.** `member()` in `hello.cpp` reads the call's members only when the call's `size` covers them.
- **Change the world with `run`, inside your own callback.** `anvil-script.scripted_effects` answers `ANVIL_ERROR_WRONG_PHASE` anywhere else: after a frame, in `describe`, in another plugin's callback. The scripted effect is the mod's, so a modder can read it and change it, and the game's checksum covers it.
- **Keep `execute` and the Day end handler deterministic.** In multiplayer every machine runs them. Use what the call and the world give you: no clock, no file, no random number of your own, nothing a player's settings change. This example has `allow_multiplayer = false` and `allow_ironman = false`, so Anvil suspends it there; it was not tried in multiplayer.
- **Keep `describe` cheap and without a change.** The game calls it often, and a run from it is refused.
- **Callbacks must not throw.** They are called by the game.
