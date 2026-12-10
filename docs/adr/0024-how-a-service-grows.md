# How a service grows: functions by size, values by `supports`, versions for behaviour

Status: **accepted** (2026-12-03). `anvil-game` follows it from 1.29 in a change of its own; the other services
follow it with their next new value.

[ADR 0001](0001-plugin-api-2-compatibility.md) says how a service may change: its table only grows at its end within a
service version, and documented behaviour changes only with a new version. It does not say how a caller learns what
the provider in front of it can do, and the services found five answers of their own:

1. **The table's `size`**: the `*_HAS` macros of the C headers, `anvil::Table::has` (anvil#713) and the Rust `Table`.
   Every service grows its functions this way, though `anvil_script.h` has no macro for it.
2. **The service version the caller asks for.** `anvil-game.commands` versions 2 and 3 added command types, but
   `anvil-game` registers one table, with one function, under all three numbers
   (`plugins/anvil-game/src/plugin.cpp`), so the number says only what the provider knew when it registered.
   `anvil-script.effects` version 2 announces a flag. The Rust SDK asks for 3, then 2, then 1, and refuses a type newer
   than the version it found (`sdk/rust/anvil-sdk/src/commands.rs`).
3. **The answer of a call.** An older provider refuses a command type or a panel row kind it does not know with
   `ANVIL_ERROR_INVALID_ARGUMENT`, the same answer as any bad argument; a caller can try only by doing, and a command
   that is tried is posted.
4. **Bits in an answer.** `values` says which fields of a province or a country this game build has. Flag bits added
   later (`ANVIL_GAME_PROVINCE_HRE`, `CITY` and `COASTAL` in 1.26.0, `STATE` in 1.27.0) read 0 from an older
   `anvil-game`, so "no" and "unknown" look the same; `anvil-map` works around it by asking whether `province_key`
   exists, a function that came in the same release, and by `values` for `STATE`.
5. **A release number in a comment** ("since anvil-game 1.26.0"), or `anvil = ">=x.y.z"` in `plugin.toml`, which a
   caller cannot read from the service at run time.

The same need was met two ways: a new flag of `anvil-script.effects` became version 2, while the panel's swatch kind
came within version 1 and relies on an older overlay's `INVALID_ARGUMENT`. The commands header still lists version 3
as "SPEED, EXPLORE and MOVE", though `SIEGE_AREA` and `SUPPRESS_AREA` came later under the same number. And the
service bus matches a version exactly (`src/core/services.cpp`, `get_service`), so every number a provider ever
registered stays registered for as long as a plugin may ask for it. This ADR picks one rule.

## Decision

1. **A function is a member, found by `size`.** A new function is appended to its service's table, and a caller
   checks it with the header's `*_HAS` macro, `anvil::Table::has` or the Rust `Table`. No version number changes for
   it. This is the rule today.
2. **A value is a capability, found by `supports`.** Anything new that a caller may pass to an existing function or
   that a provider may give in an existing answer is a **capability**: a command type, a flag bit taken or given, an
   enum value, a kind of row, an event the provider publishes. Each has a number of its own in its service's header,
   `ANVIL_<SERVICE>_CAN_<NAME>`, appended and never reused (0 is none). The provider says whether it has one through
   one member of its table:

   ```c
   /* Nonzero when this provider, on this game build, has `capability`
    * (ANVIL_<SERVICE>_CAN_*). The answer does not change while the process
    * runs; any thread may ask. */
   int (*supports)(uint32_t capability);
   ```

   "On this game build" counts: a command type whose symbols a port declared absent is not supported, so a caller
   learns it before it posts. A service gets `supports` with its first new value after this ADR. Its first list names
   the values it had already that came after the function they belong to or that a game build may lack, and every
   event it documents, so a caller asks one way for old and new values alike. A value that came with its function and
   that every build has needs no number: `*_HAS` for that function says it.
3. **A provider without `supports` is older than the rule for that service.** The header says, next to the list,
   what such a provider has (for `anvil-game` 1.28 and older: the command types by the version the caller found; the
   1.26 province flags when `province_key` exists; `STATE` only in an answer whose `values` is nonzero; an event by a
   function of `anvil-game.game` from its release or later), and the SDKs' typed wrappers do that fallback for the
   caller, answering no where only an answer can tell (`STATE`). The fallback is written once and never grows.
4. **A service version is for a change of documented behaviour only** (ADR 0001): what an existing function does,
   when, on which thread, with which results. A version never announces a new function or a new value.
   - When one table can keep both promises, the provider registers the same table under both numbers
     (`anvil-game.world` version 2, [ADR 0017](0017-world-window.md)). When it must tell its callers apart, it
     registers a second table (`anvil-script.effects` version 2, whose version 1 promises to refuse every flag).
   - Every number a provider registered stays registered while API 2 lasts: `anvil-game.world` 1 and 2,
     `anvil-game.commands` 1 to 3, `anvil-script.effects` 1 and 2.
   - The header's `*_SERVICE_VERSION` names the version a caller built with that header asks for, and changes only
     with a behaviour change. `ANVIL_GAME_COMMANDS_SERVICE_VERSION` stays 3, and no new command type raises it.
5. **What one answer says stays in the answer.** `values` (the fields this game build fills) and
   `ANVIL_ERROR_NOT_DECLARED` answer for one call; they are not capabilities. A struct the caller sizes grows at its
   end: the provider reads and writes only `size` bytes and gives back the size it wrote (anvil-game 1.29). A struct a
   function writes whole (`AnvilGameSession`, `AnvilGameDate`) does not grow; a new field comes in a new struct with a
   function of its own, as their header says.
6. **An event is a capability of the service that documents it.** For `anvil-game` that is `anvil-game.game`, so a
   plugin learns whether an event it needs will ever come before it relies on it. A payload is a struct with `size`
   that grows at its end, read only as far as its `size`.
7. **The SDKs ask one way.** C: `ANVIL_<SERVICE>_SUPPORTS(service, capability)`, which checks `supports` with
   `*_HAS` first. C++: `anvil::Table<T>::supports(capability)` for any table type with a `supports` member, false for
   a provider without it, but for `anvil-game`'s tables, where it does point 3's fallback (anvil#821). Rust: `Table::<T>::supports(capability)` for the same tables. The typed wrappers (the Rust
   `Commands`, `World` and `Game`) answer through it and do the fallback of point 3.
8. **Private services are outside it.** `anvil.control` and `anvil-game.world_window` stay outside the contract
   (ADR 0001) and need not follow it.

## Why

- **One question, asked of the table.** Functions are already asked of the table, by its `size`; a capability is
  asked of the same table, through a function of its own. A caller has nothing else to know: not which version
  carries what, not which function came in the same release as which flag.
- **Not a version per value.** The bus matches versions exactly, so each number is one registration for the life of
  API 2, and a caller tries numbers newest first. A version also cannot answer per game build, and it says nothing
  that the table does not.
- **Not by trying.** `INVALID_ARGUMENT` cannot tell "unknown value" from "bad value", and the try is the action: a
  command posts, a row draws.
- **A function, not a bit mask in the table.** A mask (`uint64_t capabilities`) is simpler to read in C, but it holds
  64 values, a fixed limit for a service that lives as long as API 2. A function takes any number, and like every
  other member it is found by `size`.
- **Not a "known flags" field in every answer.** It would say in every call what does not change between calls, and
  every struct with flags would need one.
- **Not a release number.** A comment is not something a caller can read, and a plugin's version is not a
  service's.

## Considered options

- *A version for every new value*, as `anvil-game.commands` did. Rejected above.
- *A capability bit mask member, filled at load.* Rejected: 64 values a service.
- *A `known` mask in each answer that carries flags.* Rejected above.
- *Ask the provider's plugin version* (`anvil-game` 1.26.0) through `anvil.control`. Rejected: it ties a caller to one
  provider's releases, which a replacement provider (ADR 0001's library plugins) does not share.
- *Leave each service to choose.* Rejected: it is how the five answers came about.

## What the rule asks of each service

`anvil-game` follows it in the change that builds this ADR: `supports` is appended to `anvil-game.game` (its events),
`anvil-game.world` (the province flags) and `anvil-game.commands` (the command types and flags), with the fallback of
point 3 in the header and the SDKs. The others change with their next new value; this ADR changes none of them:

- **`anvil-overlay.panel`**: the swatch kind (1.26) is a capability. [ADR 0019](0019-panel-events-and-rows.md),
  decided before this rule, detects its new kinds and row fields through `ANVIL_PANEL_HAS(service, set_refresh)`, a
  function that comes in the same release; its build may keep that, and the panel's next value comes as a capability
  (or the build of ADR 0019 adds `supports` now, listing the swatch and the new kinds). Done in 1.29 (anvil#821):
  `supports` lists the swatch, the new kinds and the indent; `set_refresh` still says the 1.29.0 ones.
- **`anvil-script.effects`**: version 2 stays, rightly a version (version 1 promised to refuse every flag).
  `ANVIL_SCRIPT_EFFECT_BLOCK` is a capability, whose `supports` answers false on a build whose block reader is
  unknown, where version 2 answers `UNSUPPORTED` today. `anvil_script.h` has no `*_HAS` macro yet; it needs one per
  table. `anvil-script.scripted_effects`: a run on a province, which needs `anvil-game.world` version 2, is a
  capability.
- **`anvil.modset`**: nothing today. Its structs do not grow and it takes no values; a new value would bring
  `supports`.
- **`anvil-overlay.input`** (`bind`'s flags), **`anvil-map.modes`** (the tabs), **`anvil.benchmark`** (kinds and
  units) and **`anvil-log-throttle.messages`**: `supports` comes with their next new value.
- **The host table** (`AnvilHost`) is not a service: it grows behind `ANVIL_HOST_HAS` and plugins declare
  `anvil = ">=x.y.z"`, as CONTRIBUTING says.

## Consequences

- A service header with capabilities lists them as `ANVIL_<SERVICE>_CAN_*` with the release that brought each, the
  macro `ANVIL_<SERVICE>_SUPPORTS`, and the fallback for a provider without `supports`.
- `CONTRIBUTING.md`'s plugin API contract states the rule in short.
- The SDKs gain `supports`; the Rust crate bumps its minor version, and its typed wrappers stop choosing types by
  version.
- `bindings.rs` grows by each `supports` member and each constant.
