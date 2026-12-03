# The world window: `anvil-game.world` inside anvil-script's callbacks

Status: **accepted** (2026-12-03), built in the same change (Anvil 1.29).

A gameplay plugin has two points inside the game's update, both from `anvil-script`: the Day end ([ADR 0009](0009-day-end.md)) and the execution of an effect of its own ([ADR 0008](0008-plugin-script-effects.md)). They are the points where a plugin may change the campaign, because every multiplayer client reaches them in the same order. Until 1.28 `anvil-game.world` answered `ANVIL_ERROR_WRONG_PHASE` at both: its rule was "the main thread, after an outer frame" ([ADR 0004](0004-plugins-without-addresses.md)). A plugin could decide what to do only from what the call carried (a value, a province ID, a tag, a date), or it read the game's memory with addresses of its own, which ADR 0004 exists to spare it. This ADR decides which callbacks may read the world, which reads answer there, and who opens it. It reverses a rule that three documents state: the thread rule of ADR 0004, the "Threads" row of ADR 0008 and point 4 of ADR 0009. They are amended with it.

How to read the evidence. **[code]**: read in this repository. **[static]**: the bytes and the disassembly of the Steam 1.37.5 build, read with the lab's tools; addresses are RVAs of that build, with the GOG 1.37.5.2 address where a hook of Anvil's already uses it. **[live]**: seen in the game. **[hypothesis]**: not checked.

## Decision

1. **`anvil-game.world` answers inside three callbacks of `anvil-script`**: a Day end, an effect's `execute` and an effect's `describe`, on the game's main thread, in a session. Everywhere else its rule is unchanged.
2. **`anvil-script` opens it, and nobody else can.** `anvil-game` registers a private service, `anvil-game.world_window` version 1 (`plugins/anvil-game/src/world_window.h`, not installed with the SDK). Its one function hands the window (`enter`, `leave`) to the plugin `anvil-script` and refuses every other caller with `ANVIL_ERROR_WRONG_KIND`. `anvil-script` claims it at `anvil-game.ready` and enters around each callback; the calls nest and are counted.
3. **Off the main thread nothing opens.** `enter` answers 0 there, so a callback the game makes on another thread reads nothing, as before.
4. **Reads of one client's screen stay with the frame.** `selected_units`, `province_view`, `selected_province`, `province_at` and `unit_at` answer `ANVIL_ERROR_WRONG_PHASE` in the window, and so do `anvil-game.camera` and `anvil-game.commands`.
5. **A save that loads keeps the world closed** in the window as after a frame: from the moment the game puts another session into its root until the next frame reports that session. The game runs the `on_startup` on-action inside that span, so an effect used there still reads nothing.
6. **It is version 2 of the service, with the same table.** `anvil-game` registers the table as versions 1 and 2. `ANVIL_GAME_WORLD_SERVICE_VERSION` stays 1, and `ANVIL_GAME_WORLD_SERVICE_VERSION_2` names the version a plugin asks for when it reads in the window.
7. **`describe` may read and must not change anything.** A tooltip is built for one client, so what a plugin does there is never part of the campaign.

## What the game does at each callback

**The Day end.** ADR 0009 ("Where the day ends") stands: the daily update (`0x758430`, GOG `0x7575F0`) has one caller, the execution of the day's command (`0xB79520`), which after the update's return only logs and calls the sync check (`0x742420`). Every parallel pass of the day waits for its tasks before it returns, so the callbacks run with the day finished and before its checksum [static]. A worker of the game's two task pools that has no task waits on its pool's condition variable (the worker loop at `0x1712D70`), it does not spin [static].

**An effect's `execute`.** The service's effect object stands in the game's own list of effects, and the game calls its execution slot where it calls the next effect's: after the effects before it in the block have changed the world and before the ones after it do. The game's own effects read and write countries and provinces at that call [static: the treasury and province culture effects, as ADR 0008 read them for the scope], so a read there sees what the game's effect in the same place would. The callers found: the command of an event option (`0x6F2700`), which the game takes from the same queue as the day's command, the console's commands (`0xE4F1D0`, `0xE5BB30`), and the day's own serial parts (daily `0x75BBE0`, monthly `0x75D690`, yearly `0x75E260`) for on-actions and events [static, live below]. The game showed two more: other commands of the same queue (a decision a country takes, `0x4896D0`; a province developed, `0x2A7310`) and the load of a save, which runs `on_startup` before the session's first frame [live below].

**An effect's `describe`.** The game builds a tooltip's text when its interface asks for it, on the main thread [live below]. The interface is drawn after the update and also inside it: the function that draws a frame inside the update (`0x769EA0`, GOG `0x769060`) is called only from serial code, never from the body of a parallel task [static: every call site is in the between-commands hook, the daily update, the serial updates of countries, provinces and the AI, or the daily and monthly parts; in the AI's update the call comes before its parallel pass]. A description built in such a frame reads a day that is half applied, as the game's own lines of the same tooltip do.

**The main thread is not enough by itself.** While a parallel pass waits for its tasks, the thread that started it runs tasks too [static: the wait at `0x179E90` takes tasks from the pool]. So "on the main thread" does not say that no pass is in flight, and the world does not open by thread alone: it opens at points whose place in the update is known.

## Seen in the game

One run of the build `692a8c7` on a copy of the Steam 1.37.5 game: single player, the base game with a test mod, a late-game save from 1719-03-17 to 1720-02-03 at speed 5, with 12 workers in the game's task pools. A probe plugin registered one effect, which the mod uses in on-actions, events with and without a window, a decision and an option, and subscribed to the Day end. At each callback it recorded its thread, the return addresses on its stack, what every pool worker was doing (waiting or running) and the answers of `province` and `selected_province`. The run was driven through Tongs, so it is a check and not a measurement.

| Callback | Calls | On the main thread | Pool workers running | `province` | `selected_province` |
| --- | --- | --- | --- | --- | --- |
| Day end | 321 | 321 | 0 of 3852 samples | OK in 321 | `WRONG_PHASE` in 321 |
| `execute` | 3727 | 3727 | 0 of 44724 samples | OK in 3636, `WRONG_PHASE` in 91 | `WRONG_PHASE` in 3726 |
| `describe` | 67 | 67 | 0 of 804 samples | OK in 67 | `WRONG_PHASE` in 63 |

- **The Day end.** Every stack was the day's command (`0xB79520`) under the frame loop. What the callback read of a province equalled what the same read answered after the next outer frame on 320 of 320 days.
- **`execute`, by caller.** 2498 under the daily update's serial parts (the monthly and yearly pulses and the immediate effects of the events they fire, a recruited regiment, a battle and a siege won, events with a mean time to happen), 1064 under the command of an event option (also the options of events without a window), 73 under another command of the queue (43 decisions of the AI, 28 provinces it developed, 2 more), and 1 under the console's `event` command.
- **The 91 that read nothing** are the `on_startup` on-action, which the game ran while the save loaded: the loader was on the stack and no frame had reported the session (point 5).
- **`describe`.** 59 of the 67 ran in a frame outside a command, where the interface drew an option's tooltip; 4 under the console's command, 3 under an event option's command and 1 under the daily update, where the game builds the text of an event it opens.
- **The five reads of the screen that answered** (1 `execute`, 4 `describe`) ran under the console's command, which the test driver calls from its handler of an outer frame: there the rule of version 1 already opens every read. Inside the update all of them were refused.
- The build before this change (`8834cfe`, the same save for 76 days) answered `WRONG_PHASE` to the same probe's `province` at 76 of 76 Day ends and in 1199 of 1200 executions.

## Why these callbacks, and why `anvil-script` opens them

- **The rule of ADR 0004 protected a reader that did not know where it was.** After a frame drawn inside the update, a handler of an `anvil-game` event would see a day half applied without knowing it, so those frames publish nothing and the world is closed in them. A Day end callback knows the day is finished. An `execute` knows it stands where an effect stands. The reason for the rule does not hold there.
- **Not a public `enter`/`leave`.** A plugin with hooks of its own would open the world wherever its hook runs, also inside a parallel task. The window is one plugin's, and that plugin calls back only at the three points above.
- **Not `anvil-game` hooking the day itself.** `anvil-game` compares after the frame and puts nothing in the game's update ("compare, do not hook", ADR 0004), and safe mode keeps it. `anvil-script` already has the hooks, the gate and the suspension rule; it only tells `anvil-game` when it calls a plugin.
- **Not at load.** `anvil-script` has no dependency on `anvil-game` and may load before it, so it claims the window at `anvil-game.ready`, which `anvil-game` publishes when the game is ready, after every plugin has loaded. Without `anvil-game`, or with one before 1.29, the world stays closed in the callbacks and `anvil-script` logs it once.
- **Not a snapshot.** A copy taken after the last frame is a day old at the Day end, and at an `execute` it misses what the effects before it did.

## Why the screen's reads stay with the frame

`selected_units`, `province_view`, `selected_province`, `province_at` and `unit_at` answer for what one player has selected, opened or points at. They differ between the clients of one multiplayer game, and inside the update they would invite a plugin to change the campaign by them. Two of them call the map's pick, which belongs to the frame. The camera is client state by its own design (design §13.1), and `anvil-game.commands` posts what the player could do, which the game takes between frames.

Three reads that stay open still answer for the local player: `player`, `player_tags` and `pending_events(NULL)`. They are needed to draw and to describe, and closing them would only move a plugin to keep the answer from the last frame. The header says what they are; a gameplay plugin already promises, with `allow_multiplayer`, to leave the same state on every client (ADR 0004, stage 3).

## Why a version 2 with the same table

ADR 0001 makes documented behaviour part of the contract: "changing it needs a new version". The header said a call anywhere but after an outer frame answers `ANVIL_ERROR_WRONG_PHASE`, and a plugin may rely on that answer. So the wider rule is version 2, which `anvil-game` registers next to version 1, as it does for `anvil-game.commands`.

- **Both versions are one table and one rule in 1.29.** `anvil-game` cannot tell a caller that asked for version 1 from one that asked for version 2 without a second table of 58 functions. A version 1 caller inside the window gets an answer where it got `ANVIL_ERROR_WRONG_PHASE`: the refusal was all it could rely on there, and Anvil's own plugins and examples do not.
- **`ANVIL_GAME_WORLD_SERVICE_VERSION` stays 1.** A plugin that only reads after a frame and is rebuilt with the new header would otherwise ask for version 2 and lose the world on Anvil 1.28, though it needs nothing new. A plugin that reads in the window asks for `ANVIL_GAME_WORLD_SERVICE_VERSION_2` and gets NULL from an older `anvil-game`; `World::get` of the Rust SDK tries 2 and then 1 and reports which it found.

## Considered options

- *Pass more in the call* (the scope's country and province data with `execute`). Rejected: what a plugin needs is not bounded, and the world service already reads it.
- *A service of `anvil-script` that reads the world.* Rejected: a second copy of 58 calls and their layouts.
- *Open the world on the main thread everywhere.* Rejected: the main thread also runs the tasks of a parallel pass.
- *Open it in every frame drawn inside the update.* Rejected: ADR 0004's reason holds there.
- *Bump `ANVIL_GAME_WORLD_SERVICE_VERSION` to 2.* Rejected above.
- *Keep `describe` closed.* Rejected: a tooltip that names what the effect will change needs the same reads as the effect, and the description reads only.

## Consequences

- `include/anvil/anvil_game.h` and `include/anvil/anvil_script.h` state the new rule; ADR 0004, ADR 0008 and ADR 0009 are amended, and the two frozen specs of `anvil-script` get a note.
- `anvil-script` includes a private header of `anvil-game`. The window's table is checked by its `size`, and a mismatch leaves the world closed.
- A callback pays two calls through the window: a thread ID and a counter each.
- Reading the world in the window is as guarded as after a frame: a copy under a guard, a province checked by its ID and a country by its tag.
- A write path at the Day end and in an effect is a decision of its own (ADR 0018, anvil#256).

## Limits

- The callers of the execution slot were found from the game's commands and from stacks seen in the game, not by reading every effect container of the game. An execution on another thread, if the game has one, leaves the world closed (point 3).
- One run, one save, one mod: no effect ran off the main thread or with a pool worker running in it, which does not show that none can.
- Multiplayer was not tried: what every client reads at the same point is argued from the game running the same commands in the same order, not measured with the game's full sync check.
- GOG was read only where a hook already uses the address; the game test ran on the Steam build.
- An effect in `on_startup` reads nothing (point 5). A plugin that needs the world when a session starts reads it at `anvil-game.session`.
