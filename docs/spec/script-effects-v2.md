# Script effects v2 specification

`anvil-script.effects` version 2 (Anvil 1.29) lets a plugin's effect take a block: a modder writes `chisel_shape = { terrain = mountains height = 3 }`, and the plugin's callbacks get the block's members, each a name and a value. Everything of [version 1](script-effects-v1.md) stands, and this file says only what version 2 adds. The decision and its reasons are the amendment of 2026-12-03 in [ADR 0008](../adr/0008-plugin-script-effects.md). Terms are those of [GLOSSARY.md](../../GLOSSARY.md).

How to read the evidence. **[static]**: read from the bytes of both builds and their disassembly. **[live]**: seen in the game on 3 December 2026 (section 8). **[unit]**: checked by the unit tests on a stand-in of the game.

## 1. What changes

| | Version 1 | Version 2 |
| --- | --- | --- |
| Service | `anvil-script.effects` version 1 | The same table, registered also as version 2 |
| `AnvilScriptEffect.flags` | Must be 0 | 0 or `ANVIL_SCRIPT_EFFECT_BLOCK` |
| A block on a registered key | Left to the game, which reports the key as unknown | Read for a key registered with the flag; left to the game for any other |
| `AnvilScriptCall` | 40 bytes | 56 bytes: `members` and `member_count` appended |
| Symbols | 11 for the effects | 2 more (section 7) |

A consumer that registers a block effect asks for version 2 and depends on the Anvil that has it:

```toml
[[dependencies]]
id = "anvil-script"
version = "^1.29"
```

## 2. The C interface

Added to `include/anvil/anvil_script.h`; nothing is removed or changed in place.

```c
#define ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION_2 2

/* AnvilScriptEffect.flags: the effect also takes a block of members. */
#define ANVIL_SCRIPT_EFFECT_BLOCK 0x1u

/* One member of a block effect's block, `name = value`, as the file has it
 * (a quoted value without its quotes). */
typedef struct AnvilScriptMember {
    const char *name;
    const char *value;
} AnvilScriptMember;

typedef struct AnvilScriptCall {
    uint32_t size;
    uint32_t reserved;
    const char *key;
    const char *value;                 /* "" for a block */
    AnvilScriptScope scope;
    const AnvilScriptMember *members;  /* NULL for `key = value` */
    uint32_t member_count;             /* 0 for `key = value` and for `key = { }` */
} AnvilScriptCall;
```

- The call every effect gets is the longer one, also an effect registered through version 1: `size` says how long it is, and a consumer built with the older header reads its 40 bytes (version 1, section 2).
- A consumer built with the newer header that runs on an older `anvil-script` finds no version 2 and, in a call of version 1, a `size` of 40: it reads `members` only when `size` covers `member_count`.
- The members are valid during the call, like the call's strings. They are in the file's order. A name may come twice; the service does not join or sort them.
- Rust: `anvil::script::Effects::get` takes the newest version there is (`Effects::version`), `register_block` and `register_block_with_tooltip` register a block effect, and their handlers get a `BlockCall` (the `Call` and its `members`). With version 1 they answer `Unsupported` without a call.

## 3. Registration

The checks and their order are version 1's (its section 3). One row differs:

| Check | Result |
| --- | --- |
| Version 1: `flags` is 0. Version 2: `flags` has no bit other than `ANVIL_SCRIPT_EFFECT_BLOCK`, and that bit only on a build of the game whose block reader the plugin knows (section 4) | `ANVIL_ERROR_UNSUPPORTED` |

Version 1 still refuses every flag, as its header says: a plugin that passes the block flag to version 1 is refused and logged, never registered as a plain effect [unit, live].

On a build where the two symbols of section 7 are absent, or where slot 3 of the game's effect vtable is not the function the plugin knows, version 2 is still registered: it takes plain effects, refuses the block flag, and `anvil.log` says once that the build has no block effects [unit].

## 4. Life of a block effect

**How the game reads a block of its own** [static]. For a container effect (a scope, an `if`, an option) the member reader builds the object, appends it to the parent's children and stores its token, then calls the object's slot 3 with the reader. That function, the game's block reader (`effect_read_block`), takes tokens up to the brace that closes the block and, for each `name = value`, calls the object's slot 4, the member reader, with the name in the reader's left-hand token and the value in its right-hand token. The game's member reader makes a child effect of each; a value that is itself a block is read by the child the same way.

**Parse.** The hook of version 1 finds a registered key. It is a block when all three hold: the key was registered with the flag, the right-hand token's text is `{`, and the token's id is the lexer's opening brace (3). A quoted `"{"` has another id: it is no block and goes to the game, as every `{` did in version 1 [unit]. Then the service:

1. allocates its object as in version 1, and a list for the members (32 entries);
2. runs the game's effect constructor and puts the block vtable over the game's: the plain one of version 1 with slot 4 replaced by the service's own member reader;
3. appends the object to the parent's children and stores its token, in the game's order;
4. calls slot 3, the game's block reader, on its object. The game reads the block, and each `name = value` comes to the service's slot 4.

The service's member reader copies the name and the value (one allocation for both) into the list. It leaves a member out, with one line in `anvil.log` per key and reason, when:

- the value is itself a block (`name = { ... }`): the game's function that reads past a block value (`reader_skip_block`) takes the tokens up to its closing brace, so the members after it are read as usual [unit, live];
- the block already has 32 members, the name is empty or longer than 63 bytes, or the value is longer than 255 bytes [unit; the 33rd member live].

The closing brace is the game's block reader's to take, so the statement after the block is parsed as after any block [live: what followed each block was parsed as written].

The same key with a plain value (`key = value`) is built as in version 1 and has no members. A block on a key registered without the flag, through either version, is left to the game as in version 1 [unit, live].

**Execute and describe.** As in version 1, with `members` and `member_count` in the call and `value` empty for a block. `key = { }` gives `members` not NULL and a count of 0.

**Destroy.** The service's destructor frees the members and their list, then does what version 1 does.

## 5. Errors and logging

- A refused registration: `<owner>: <key> refused: an effect that takes a block needs version 2 of the service and a build of the game whose block reader anvil-script knows` (version 1 with the flag, or a build without the block reader), or `... refused: a flag this version of the service does not take`.
- A block left to the game: `<key>: a block value (key = { ... }) on an effect that was not registered to take one; the game reads it as its own (an unknown effect is skipped with a line in error.log)`. Until 1.28 the line said the block "is not an effect of version 1".
- A member left out: `<key>: a member whose value is a block (name = { ... }) is not read; the member is left out (logged once per key)` and `<key>: a block takes 32 members, each a name of 1 to 63 bytes and a value of at most 255 bytes; the member is left out (logged once per key)`.
- A build without block effects: `the game's block reader is not the one this plugin knows: no effects that take a block`, once at load.

## 6. Threads and cost

- The members are read at parse time, on the thread that parses the parent (version 1, section 6), into memory the object owns. `execute` and `describe` only point the call at them: a call of a block effect allocates nothing.
- A block effect costs its object, a list of 520 bytes and one allocation per member, for the life of the parsed script.
- The hook's cost for a member that is no registered key is version 1's: the block test runs only for a registered key.

## 7. Symbols

Two more per build, in `symbols.toml` by `sha256` and `size` like the others. RVAs are Steam 1.37.5 / GOG 1.37.5.2; GOG 1.37.5.0 has the GOG addresses. The bytes are the same on the three builds.

| Symbol | Steam | GOG | What |
| --- | --- | --- | --- |
| `effect_read_block` | `0x17068B0` | `0x16F04D0` | the game's block reader (object, reader), slot 3 of the effect's vtable: its first 81 bytes. Never hooked and never called by address: the service calls slot 3 of its own vtable, and compares the slot with this address at load |
| `reader_skip_block` | `0x170A4E0` | `0x16F4100` | reads past a block value (reader): when the value's token is an opening brace, it takes tokens up to the brace that closes it. The whole function, 22 bytes |

`anvil-script` has 29 symbols per build with them. The token id of the opening brace (3) is a constant of the plugin, checked where it is used: a block is read only when the right-hand token has that id and its text is `{`.

## 8. Tests

**Unit tests** (`tests/script_tests.cpp`, on the stand-in image of the game, whose block reader and skip function are stand-ins that walk a scripted list of members and record their calls):

- a block effect needs the flag the service version takes (the registry);
- version 2 takes an effect with a block; version 1 and an unknown flag do not;
- a block effect's members come from the game's block reader, in the file's order, to `execute` and to `describe`, and the destructor frees them;
- the same key with a plain value has no members, and an empty block has none;
- a nested block is read past, and a member past a limit is left out, each logged once;
- a block on a key registered without the flag is left to the game;
- a build whose slot 3 is another function (`--unknown-block-reader`): version 2 refuses the flag, and plain effects work.

Rust (`anvil-sdk`): `block_effects_need_version_2_and_get_the_members_in_the_files_order`.

**In the game** (lab run, 2026-12-03, Steam 1.37.5, single player, the base game with a test mod, the save of 17 March 1719 run for 46 days; a check, not a measurement). A lab plugin registered a key with the block flag through version 2, and a test mod's event used it seven times:

| In the mod | What `execute` got |
| --- | --- |
| `{ name = moscow amount = 3 tag = RUS province = 295 text = "two words" factor = -0.5 }` | 6 members with those values, `text` without its quotes; `value` empty |
| `= plain_value` | the value, no members |
| `{ }` | no members |
| `{ before = yes nested = { a = b c = { d = e } } after = yes }` | 2 members, `before` and `after`; one line in `anvil.log` |
| a block of 34 members | the first 32; one line in `anvil.log` |
| `{ terrain = mountains }` inside `capital_scope` | 1 member, the scope's province 33 |
| `{ in_option = yes amount = 12 }` in the event's option | 2 members, after the option was chosen |

What followed each block was parsed as written: the next use of the key, a `capital_scope`, the event's option. The block flag through version 1 answered `ANVIL_ERROR_UNSUPPORTED`, and so did a flag version 2 does not know; a block on the key refused that way went to the game, whose `error.log` had the one `Unknown effect type` line for it and no other line of the mod; that line names the game's own effect after the block in `capital_scope` as its last good read. `anvil.log`: `anvil-script: 29 symbol(s) verified`, `service anvil-script.effects v1` and `v2`, `parsed ... lab_dew_block 7`. The game ran on for 46 days without a crash.

Not tried in the game: GOG (its two symbols are verified by their bytes), a block effect inside a scripted effect whose arguments fill the members (`amount = $AMOUNT$`), a list without names (`key = { a b c }`), a member name or a value past its length limit, a quoted `"{"`, a reload of the scripts (the destructor), multiplayer and ironman.

## 9. Not in version 2

Nested blocks (a member whose value is a block); a list without names (`key = { a b c }`), which a mod should not write on a plugin's key; effects or a `limit` inside the plugin's block, which the game would run or test; triggers; and what version 1 leaves out besides block values.
