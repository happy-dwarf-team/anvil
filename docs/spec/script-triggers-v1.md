# Script triggers v1 specification

`anvil-script.triggers` version 1 (Anvil 1.29) is how a plugin asks the game's script a question: it compiles a trigger once, script text the game's own reader parses, and evaluates it on a province or a country, to true or false. The decision and its reasons are [ADR 0020](../adr/0020-game-triggers.md). Terms are those of [GLOSSARY.md](../../GLOSSARY.md).

How to read the evidence. **[static]**: read from the bytes of the three builds and the Steam disassembly. **[live]**: seen in the game (section 8). **[unit]**: checked by the unit tests on a stand-in of the game.

## 1. The service

- **Who:** any plugin. A question changes nothing, so `affects_gameplay = false` asks as a gameplay plugin does, in ironman and in multiplayer. A gameplay plugin that acts on an answer evaluates inside its own Day end or `execute`, with a ROOT that is the same on every client.
- **What:** `compile` (a text to a compiled trigger), `evaluate` (a compiled trigger on a scope, to true or false) and `release`.
- **When:** compile on the main thread once the game is ready; evaluate where `anvil-game.world` answers.

A consumer depends on the Anvil that has it, and asks for the service when it compiles, since anvil-script registers it at its own load:

```toml
[[dependencies]]
id = "anvil-script"
version = "^1.29"
```

## 2. The C interface

Added to `include/anvil/anvil_script.h`; nothing is removed or changed in place.

```c
#define ANVIL_SCRIPT_TRIGGERS_SERVICE "anvil-script.triggers"
#define ANVIL_SCRIPT_TRIGGERS_SERVICE_VERSION 1

typedef struct AnvilScriptTrigger AnvilScriptTrigger; /* the caller's until it releases it */

typedef struct AnvilScriptTriggerScope {
    uint32_t size;    /* sizeof(AnvilScriptTriggerScope) as known by the caller */
    int32_t province; /* the province to evaluate on, or 0 */
    char country[4];  /* or the country, "RUS"; "" with a province */
    char root[4];     /* ROOT, a country, "SWE"; "" for the scope itself */
} AnvilScriptTriggerScope;

typedef struct AnvilScriptTriggersService {
    uint32_t size;
    AnvilResult (*compile)(AnvilPlugin *self, const char *text, const char *source, AnvilScriptTrigger **out);
    AnvilResult (*evaluate)(AnvilPlugin *self, const AnvilScriptTrigger *trigger,
                            const AnvilScriptTriggerScope *scope, uint32_t *out);
    void (*release)(AnvilPlugin *self, AnvilScriptTrigger *trigger);
} AnvilScriptTriggersService;
```

`AnvilScriptTriggerScope` is 16 bytes and the service table 32. The Rust side is `anvil::script::Triggers` and `Trigger` in anvil-sdk 0.5.1: `Triggers::compile(host, text, source)` gives a `Trigger`, `Trigger::evaluate(host, TriggerScope::province(295).with_root(tag))` a `bool`, and dropping the `Trigger` releases it.

## 3. Compile

The text is what a mod writes inside a trigger block (`potential = { ... }`, `limit = { ... }`), without the block's own braces:

```
owner = { is_core = ROOT }
NOT = { owned_by = ROOT }
```

A mod's scripted trigger is named inside the text, with its arguments, as in any file: `is_or_was_tag = { tag = RUS }`. The text is ASCII (tab, line breaks and 0x20 to 0x7E), at most 16384 bytes, with its braces balanced and its quotes closed outside comments (`#` to the line's end). The game's block reader stops at a closing brace of its own level, so one brace too many would end the trigger there and leave the rest unread; the service refuses such a text before the game reads it. `source` names the text in `anvil.log`'s line when the game refuses it, and goes to the game's reader: printable ASCII, 1 to 255 bytes; `NULL` gives the caller's id. The reader's own lines in `error.log` name no file (`File: ""`) and count lines from the text's first, so a caller that reads triggers out of a file of its own names the file and line in `source` **[live]**.

What the service does, each step a function of the game **[static]**:

1. In memory of its own: a file over the text's bytes and a line break after them (type text, read, not owning them), a text lexer over the file, a reader over the lexer with the source's name, none of them owning the next, and the root trigger an event's `trigger = { }` holds, from its constructor.
2. It checks the root trigger's vtable against the functions it knows: slot 6 the evaluation (the `AND` block's), slot 13 the validation, and slot 3 of the readable part's vtable the game's block reader. The check runs once at `anvil-game.ready`, on a root made and destroyed for it, and again on every compile.
3. The game's block reader reads the text into the root, as the game reads an event's trigger; the game's trigger readers build every object inside (scripted triggers with their arguments too).
4. The reader's fault flag (`+0x20`, which its report of an unexpected token sets) and the root's validation decide: a fault or a refusal destroys the root and answers `ANVIL_ERROR_INVALID_ARGUMENT`; the reader's own lines are in `error.log`.
5. The reader, the lexer and the file are destroyed (the reader through its destructor, the other two through their deleting destructors with flags 0, since the memory is the service's), and the root is kept for the caller.

The line break in step 1 is there for the text's last word **[live]**: in the game, `owned_by = ROOT` read from exactly those bytes compared the province's owner with no country (true on the 1673 unowned provinces of the Russia save, false on all 3268 owned ones with ROOT their owner), while the same rule inside a map mode file's block, with a space after ROOT, compared it with ROOT.

Each plugin holds at most 1024 compiled triggers; a release frees a place.

## 4. Evaluate

| Scope | ROOT | What the service makes | Example |
| --- | --- | --- | --- |
| A province | `""` | one scope with the province and no country | `owner = { tag = RUS }` |
| A province | a country | the country's scope, then the game's sub-scope of it with the province and the tag `---`, as the game's highlight of a decision's provinces does | `owned_by = ROOT` |
| A country | `""` | one scope with the country | `is_ai = no` |
| A country | another country | the ROOT country's scope, then a sub-scope with the country | `alliance_with = ROOT` |

The scope is made on the service's stack per call and destroyed after it, with the seed 0; there is no FROM and no saved event target. The evaluation is the root's slot 6, which the game calls for an event's trigger: its children in order, false at the first false. A province is checked with `anvil-game.world`'s `province_limit` and a country (and ROOT) with the game's lookup of a tag, before anything is made.

Where: `anvil-game.world`'s `province_limit` answers 0 wherever a world read is not allowed, so one call says both whether the world answers at that moment and how many provinces there are. With it, the service evaluates on the main thread after an outer frame and inside anvil-script's Day end, `execute` and `describe` (ADR 0017). A trigger released by another thread while an evaluation holds it goes when that evaluation ends.

It writes nothing of the game's state, runs no effect and draws no random number **[static, live]**.

## 5. Errors and logging

Compile, in the order checked: `INVALID_ARGUMENT` (NULL text or out, a caller the core does not know); `UNSUPPORTED` (no `anvil-game.game`, or a build whose root trigger the plugin does not know); `WRONG_PHASE` (before `anvil-game.ready`, or off the main thread); `INVALID_ARGUMENT` (a text or a source that is not as in section 3); `LIMIT` (1024 held); `INVALID_ARGUMENT` (a fault the reader reported, or a trigger the game refused); `OUT_OF_MEMORY`.

Evaluate: `INVALID_ARGUMENT` (NULL arguments, a size that does not cover `root`, a caller the core does not know, a trigger that is not the caller's); `UNSUPPORTED` (no `anvil-game.world`); `WRONG_PHASE` (where it does not answer); `INVALID_ARGUMENT` (not exactly one of a province above 0 and a country, a tag that is not three of `[A-Z0-9]`); `NOT_FOUND` (a province at or past the limit, a tag the game does not have).

In `anvil.log`:

- a refusal, once per result for compile and once for evaluate: `<owner>: a trigger's compile refused: <reason> (logged once per reason)`, and the same with `evaluation`;
- a text the game refused, up to 20 lines in all: `<owner>: trigger <source> refused: the game's reader reported a fault in the text; its lines are in error.log (at most 20 such lines)`, or `...: the game refused the trigger it read ...`;
- a build whose root trigger the plugin does not know, at the game's ready: `the root trigger's vtable is not the one this plugin knows: anvil-script.triggers answers ANVIL_ERROR_UNSUPPORTED`;
- at the end of a session with evaluations: `triggers in session <n>: <count> evaluation(s); <count> compiled trigger(s) held`.

## 6. Threads and cost

- Compile is the game's reader on a short text, once per text, on the main thread: what one trigger block of a mod costs at the start.
- Evaluate is the game's evaluation of the trigger, plus one scope made and destroyed (two with a named ROOT); nothing is allocated by the service.
- A compiled trigger costs the game's objects the reader built, and 0x100 bytes of the service's for the root.

## 7. Symbols

Ten more per build, in `symbols.toml` by `sha256` and `size`, with `any` where an operand differs between builds. RVAs are Steam 1.37.5 / GOG 1.37.5.2; GOG 1.37.5.0 has the GOG addresses.

| Symbol | Steam | GOG | What |
| --- | --- | --- | --- |
| `trigger_root_ctor` | `0x8B0F0` | `0x8B120` | the root trigger's constructor (an `AND` block, 0x78 bytes): the readable part at `+0x38` (`values.persistent`) |
| `trigger_root_validate` | `0xB98A50` | `0xB97200` | the root's validation, slot 13 |
| `and_trigger_evaluate` | `0xB98200` | `0xB969B0` | the `AND` block's evaluation, slot 6 |
| `memory_file_ctor` | `0x171EB30` | `0x17087B0` | the game's file over bytes in memory |
| `text_lexer_ctor` | `0x170DED0` | `0x16F7AF0` | the text lexer over a file |
| `reader_ctor` | `0x1709570` | `0x16F3190` | the reader over a lexer, with a source name: the fault flag at `+0x20`, the lexer at `+0x28`, the ownership flag at `+0x680` |
| `reader_dtor` | `0x1709950` | `0x16F3570` | the reader's destructor, which deletes the lexer only when that flag is set |
| `reader_fault_site` | `0x170A029` | `0x16F3C49` | where the reader's report of an unexpected token sets the fault flag: the same offset as `reader_ctor`'s, checked at load |
| `subscope_ctor` | `0x6F7140` | `0x6F6430` | a scope from a parent: ROOT and FROM from the parent, no province (`+0x28`), the tag `---` (`+0x2C`) |
| `string_free` | `0x95660` | `0x95690` | frees a game string's memory |

It also uses `effect_read_block`, `scope_ctor`, `scope_dtor`, `country_tag_find`, `country_database_site` and `cstring_from_text`, which the effects and the scripted effects declare. A build without one of the sixteen has no `anvil-script.triggers`, and the other services load. `anvil-script` has 39 symbols per build with them.

## 8. Tests

**Unit tests** (`tests/script_tests.cpp`, on the stand-in image of the game, whose reader reads `name = value` statements from the file's text, sets the fault flag on anything else, and whose `AND` block knows three made-up keys):

- a text is ASCII, at most 16 KiB, its braces balanced and its quotes closed (comments and quoted text aside); a source is 1 to 255 printable bytes;
- a scope is one province or one country, with ROOT the scope or a country;
- each plugin holds its own triggers; one released while evaluated goes when the evaluation ends;
- compile needs `anvil-game.game`, a game that is ready and its main thread, then a text as section 3 says, before the game reads anything;
- the game's reader parses the text once into a root trigger, from a file of the text and a line break; the file, the lexer and the reader are destroyed with flags 0, the source's name reaches the reader and is freed, and a source left out names the caller;
- any plugin evaluates on a province or a country, with ROOT the scope or a country, through the scopes of section 4, and nothing runs a scripted effect;
- evaluate checks the trigger's owner, the world and the scope in the header's order, and a session's evaluations are one line at its end;
- a fault the reader reports, or a trigger the game refuses, is refused with its source in the log, and its objects are gone;
- a plugin holds at most 1024 compiled triggers;
- on a build whose root trigger the plugin does not know, compile answers `UNSUPPORTED`, and a ready with the known one brings it back.

Rust (`anvil-sdk`): `triggers_compile_once_evaluate_on_a_scope_and_release_when_dropped`.

**In the game** (Steam 1.37.5, the lab's Russia save of 17 March 1719 run to 24 March, single player, a private profile; a probe plugin of the lab's beside `anvil-map` and `player-cores`):

- a compile in the probe's load, and a compile and an evaluation off the main thread, answer `WRONG_PHASE`;
- at ready, eight texts compile: `owned_by = ROOT`, `owner = { tag = RUS }`, `ai = no`, `owns = 1`, `is_or_was_tag = { tag = RUS }`, the empty text, `is_core = ROOT NOT = { owned_by = ROOT }` and `owner = { is_core = }`, which the game's reader takes without a fault; `anvil_no_such_trigger = yes` is refused with `INVALID_ARGUMENT`, and `error.log` has the reader's `Unknown trigger type` under `File: ""`, `near line: 1`;
- after a frame, on provinces 1 to 4941: `owner = { tag = RUS }` agrees with `anvil-game.world`'s owner on all of them (1423 true); `owned_by = ROOT` is true on each of the 3268 owned provinces with ROOT its owner and false with another ROOT; with ROOT RUS it is true on 1423, and the 4941 evaluations took 1.3 ms (0.26 µs each). The same at the session's first Day end on provinces 1 to 300, and after a save's load;
- on countries: `ai = no` true for RUS (the player's) and false for SWE; `owns = 1` and `is_or_was_tag = { tag = RUS }` true for RUS and false for SWE; the empty text true on a country and a province; `is_core = ROOT NOT = { owned_by = ROOT }` true on Stockholm (province 1, a core of SWE owned by RUS) with ROOT SWE;
- province 4942, country `XXX` and ROOT `XXX` are refused with `NOT_FOUND`, a scope with neither a province nor a country with `INVALID_ARGUMENT`;
- the game's random draw counter is the same before and after each pass (3705 at the Day end, 7385 after a frame, 8761931 after the load);
- `anvil.log` at the session's end: `triggers in session 1: 55821 evaluation(s); 16 compiled trigger(s) held`.

Without the line break of section 3, step 1, `owned_by = ROOT` with ROOT the owner was true on none of the 3268 owned provinces. Not tried in the game: GOG, multiplayer and ironman.

## 9. Not in version 1

A scope with FROM or saved event targets; a trigger by a scripted trigger's name alone (it is named inside the text); keeping a sub-scope between calls for a pass over the map (ADR 0020, "What it costs"); a tooltip of a trigger (the game's description of why it is false); text that is not ASCII.
