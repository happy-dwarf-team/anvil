# Anvil design: test journal

Part of the [Anvil design](../design.md). What was tried for an item of the design, in the game or on its files: the date, the builds, what was seen and what was not tried. The specification (the other files of this folder) says what Anvil does and links the item's heading here; the heading links the place in the specification its entries stood at. [CONTRIBUTING.md](../../CONTRIBUTING.md#the-design-and-the-test-journal) says how an entry is added.

## 2. Injection: proxy `version.dll` (unchanged)

### Anvil and EU4 Harmony

Specification: [01-03-goals-injection-layout.md](01-03-goals-injection-layout.md#tried-anvil-and-eu4-harmony).

- **Tried in the game** (lab run, 2026-12-11, Steam 1.37.5, main menu): with a stand-in for Harmony (a DLL whose `ProductName` is `Harmony`, which writes that it was loaded and ends the process) waiting as `version.dll.harmony`, the notice showed; "Stay with Anvil" closed it and wrote `other-loader-seen.txt`; the panel kept its line, and "Switch to Harmony...", confirmed with "Switch and restart", renamed both files, restarted the game, and the new process loaded the stand-in. Not tried: EU4 Harmony's own file, the greyed switch in a session, a folder Windows protects, GOG in the game (the renames and the update paths run on a Steam and a GOG folder layout in the tests).

## 4. Core and standard plugins

### `anvil-map`

Specification: [04-core-and-standard-plugins.md](04-core-and-standard-plugins.md#tried-anvil-map).

- **Tried in the game** (lab run, 2026-11-09, GOG 1.37.5.2 and Steam 1.37.5): `player-cores` on number 84 in tab 4, picked from its button and from Tongs, painting the player's cores and saying "Your core, held by you" or "Not a core of yours" in the tooltip; buttons on all four tabs, painting from the buffer at speed 5 (14 paints in a session with 184 days at speed 5 and six mode changes: the game repaints only when a mode is marked dirty), tooltips with the plugin's lines on the name's line, `mapmode continent` showing the plugin mode that holds 50, the fourteenth registration refused, buttons and painting again after a new session, `$` literal and `§` written as `?`, and an empty button frame without a sprite. A year at speed 5 took as long with `anvil-map` and no plugin mode as without it (two runs each, within their spread), and the tab's list had no extra button. Not tried: a plugin mode on the quick bar and `settings.txt`, Bellows' frame pacing series, Etch's corpus, Mei's UTF-8 text, europagiga, GOG 1.37.5.0.

### `anvil-script`: an effect with a block

Specification: [04-anvil-script.md](04-anvil-script.md#tried-anvil-script-an-effect-with-a-block).

- Tried in the game (lab run, 2026-12-03, Steam 1.37.5, single player): six members with their values, a plain value and `{ }` on the same key, a nested block read past, 32 of 34 members, a block inside `capital_scope` and in an event's option; what followed each block was parsed as written. Not tried: GOG in the game, a block effect inside a scripted effect with arguments, multiplayer.

### `anvil-script`: a mod's scripted effects

Specification: [04-anvil-script.md](04-anvil-script.md#tried-anvil-script-a-mods-scripted-effects).

- **Tried in the game** (lab run, 2026-12-03, Steam 1.37.5, single player): from an `execute` and from a Day end callback, a lab plugin ran a lab mod's scripted effects: `add_treasury = $AMOUNT$` changed Russia's treasury by the amount, `add_base_tax = $AMOUNT$` a province's base tax (15 to 17 to 19), one without arguments set a country flag; a name, a tag and a province the game does not have were `ANVIL_ERROR_NOT_FOUND`, a value with a brace and two targets `ANVIL_ERROR_INVALID_ARGUMENT`, a run after a frame and one in a `describe` `ANVIL_ERROR_WRONG_PHASE`; a `random_list` in a run left the game's count of random draws unchanged; a run from an effect inside a run worked three levels down and was `ANVIL_ERROR_LIMIT` at the next. A kept effect ran in 1 to 12 µs, 344 runs over 300 argument values (past the table's 256) in 1.3 ms. Not tried: multiplayer, ironman, GOG in the game (its bytes are checked by `symbols.lock`).

### `anvil-script`: the example `hello-script`

Specification: [04-anvil-script.md](04-anvil-script.md#tried-anvil-script-the-example-hello-script).

- Tried in the game (lab run, 2026-12-03, Steam 1.37.5, single player): the event's option showed `Base tax 32 -> 34 (hello-script)` and, chosen, raised the capital's base tax from 32 to 34; on 1 January 1720 the owner of province 1 got the country flag `hello_script_new_year`. Not tried: multiplayer and ironman (the example allows neither), GOG.

### `anvil-script`: has_dlc for plugin names

Specification: [04-anvil-script.md](04-anvil-script.md#tried-anvil-script-has_dlc-for-plugin-names).

- **Tried in the game** (lab run, 2026-11-11, Steam 1.37.5 and GOG 1.37.5.2, single player): a lab mod event run from the console with a lab plugin loaded: `anvil:anvil-game` and the lab plugin's id true, an id not installed false, `NOT` of a true gate false, `anvil:Anvil-Game` false (not an id, the game's answer), a real DLC name still the game's; anvil.log lists the gates at the game's start and their answers at the session event. Without Anvil the same mod loads with no line about `has_dlc` in `error.log`. Not tried: multiplayer, ironman, a suspended plugin, GOG 1.37.5.0 in the game.

### `anvil-script`: the Day end

Specification: [04-anvil-script.md](04-anvil-script.md#tried-anvil-script-the-day-end).

- **Tried in the game** (lab run, 2026-11-10, Steam 1.37.5 and GOG 1.37.5.2, eu4-engine-lab#136): a lab plugin and `hello-script` subscribed in their loads, in load order. From the save of 17 March 1719 to January 1720 at speed 5: one Day end per day (293 on Steam, 300 on GOG), all on the main thread, each with the date `anvil-game.day` then reported and its count of days, the new month flag on every 1st and both flags on 1 January; the first Day end of a loaded session was the save's date plus one day; none in the menu, on a pause, or in a session in which no day passed. A subscription after the first Day end got `WRONG_PHASE`, and a plugin with `affects_gameplay = false` got `WRONG_KIND`. A year at speed 5 on Steam took 37.2 s and 33.8 s with `anvil-script` and no subscriber, 32.9 s and 34.2 s without it: within the spread of two runs. Not tried: suspension in ironman or multiplayer (unit tests only), GOG 1.37.5.0 in the game (its bytes are checked by `symbols.lock`).

### `anvil-script-profiler`

Specification: [04-core-and-standard-plugins.md](04-core-and-standard-plugins.md#tried-anvil-script-profiler).

- **Tried in the game** (lab run, 2026-11-12, Steam 1.37.5 and GOG 1.37.5.2 and 1.37.5.0, eu4-engine-lab#164): `0 change(s)` at every load; the window's switch, Start, Stop and Measure 30 days; owner names as the prototype's on vanilla and Anbennar; a load gave `interrupted_session`, Exit Game `interrupted_exit`; −1.7% days per second on vanilla and −1.0% on Anbennar during a span; GOG 1.37.5.0 (the merged build) loaded idle, named the same owners and wrote `interrupted_session` at a load. Not tried: ironman, multiplayer.

### `anvil-update`

Specification: [04-core-and-standard-plugins.md](04-core-and-standard-plugins.md#tried-anvil-update).

- **Tried in the game** (lab run, 2026-12-07, Steam 1.37.5, a copy of the game, with the overlay's update notices of
  ADR 0026 step U3 and `ANVIL_UPDATE_TEST_SOURCE`): one series of six starts. A check offered 1.29.0 and "Update now"
  staged it. Two starts of 1.29.0 ended before the main menu, and the loader went back to 1.28.0 in safe mode, where
  `anvil-update` does not load. The next start reported `rolled_back_from` and offered nothing, and "Try again" switched
  back. 1.29.0 then reached the main menu. A stale `versions/1.27.0` was removed at a later start. The run found a stale
  `staged` after the rollback, fixed in the same change. Not tried: the network (the test source stands in for it), a
  waiting loader, ironman, multiplayer.

## 5. A plugin package

### `changes` in `symbols.toml`

Specification: [05-plugin-package.md](05-plugin-package.md#tried-changes).

- Tried in the game (lab run, 2026-12-29, Steam 1.37.5, single player, a hidden window): this change's CI package with `anvil-game`, `anvil-map`, `anvil-script` and `anvil-log-throttle`, Bellows 3.0.1 and Tongs 0.39.0. `anvil-game`, which lists five symbols, loaded with its 5 changes; a save loaded, ran 48 days, was loaded again in the same process and ran the same days; `anvil.log` had no refused change and no error. On files, `anvil check --game` with Bellows 3.0.1 gave no overlap warning. Not tried: GOG in the game, a refused change in the game (unit tests cover it), the Manager's window, multiplayer.

## 8. Changes

### Pages and threads of a request

Specification: [08-changes.md](08-changes.md#tried-pages-and-threads).

- **Tried in the game** (lab run, 2026-12-10, Steam 1.37.5, single player, the build of anvil#887 with `main` of
  Bellows, Hamweard, Mei and Tongs): the plugins made their changes at load, the save of 17 March 1719 loaded and
  played to May 1719, and `anvil.log` had no warning and no error. The overlay, in Japanese from the first frame,
  opened and closed its panel. Not tried: security software that hooks `VirtualProtect`, another hooker over Anvil's
  jump, raw mouse packets and a Windows without Segoe UI (the tests stand in for them), a change of the overlay's
  language in the session, GOG, multiplayer.

## 13. Gameplay-affecting plugins

### The multiplayer lobby

Specification: [13-gameplay-plugins.md](13-gameplay-plugins.md#tried-the-multiplayer-lobby).

- **Tried in the game** (lab run, 2026-12-10, one player, with Smithy's modules and Tongs as the gameplay plugins, two of them allowed in multiplayer): on GOG 1.37.5.0 a host in the lobby had 7 modules suspended and the 2 allowed ones active; the game it started alone, new or from a multiplayer autosave, was a multiplayer session (`session 1 started (multiplayer)`) with the same 7 suspended and no resume in between, for three to four months. **Back** in the lobby restarts the game, which came up in the main menu with no lobby. On Steam 1.37.5 a single-player save loaded with nothing suspended and no lobby event. Not tried: two players, a client that joins, leaving a lobby without the restart (a kick, a failed join), the lobby on GOG 1.37.5.2 and on Steam.

## 13.1 `anvil-game`

### Commands: game speed

Specification: [13.1-anvil-game-commands.md](13.1-anvil-game-commands.md#tried-commands-game-speed).

- **Tried in the game** (lab run, 2026-11-12, Steam 1.37.5, single player, eu4-engine-lab `docs/anvil-modules-game-test.md`): from speed 2, `speed = 5` posted 3 and the game was at 5 in the next frame, paused; `5` again was `skipped`; `1` posted 4; Smithy's `speed_keys` module on a key set the speed to 3 (2 posted) and the game did not see the key; with the in-game menu shown `refused` 1 and nothing posted, after closing it 2 posted. Not tried: multiplayer (host and client), GOG in the game (its bytes are checked by `symbols.lock`).

### Commands: exploration and movement

Specification: [13.1-anvil-game-commands.md](13.1-anvil-game-commands.md#tried-commands-exploration-and-movement).

- **Tried in the game** (lab run, 2026-11-12, Steam 1.37.5, single player): `MOVE` of a Russian army with a leader to Moskva posted 1 and after 24 days it had moved from province 4553 to 226 on the way; a move to a sea province was `refused` (the command's validity check), with `QUEUE` posted 1; `EXPLORE` `LAND` (two armies) and `CIRCUMNAVIGATE` (two fleets) posted 2 each and the game left the units as they were (most likely its own check at execution: no conquistador or explorer, not verified); `STOP` skipped both armies. Not seen: a unit that starts exploring, a queued path followed to its end, multiplayer, GOG in the game.

### Commands: siege and rebel suppression by area

Specification: [13.1-anvil-game-commands.md](13.1-anvil-game-commands.md#tried-commands-siege-and-rebel-suppression-by-area).

- **Tried in the game** (lab run, 2026-11-12, Steam 1.37.5, single player): `SUPPRESS_AREA` for an army in its own province 4553 posted 1 and its mission became 13 (hunt rebels); the same again posted 1 and it went back to 0. `SIEGE_AREA` was refused for every army and area tried (15 areas near an army besieging Colonia, two Ottoman areas next to two Russian armies): most likely no war with those owners in that save, not verified. Not seen: a siege that starts, multiplayer, GOG in the game.

### Commands: sea and coast exploration

Specification: [13.1-anvil-game-commands.md](13.1-anvil-game-commands.md#tried-commands-sea-and-coast-exploration).

- **Tried in the game** (lab run, 2026-12-04, Steam 1.37.5 and GOG 1.37.5.2, single player, a lab plugin built against this SDK, the save of 15 September 1550): `supports` answered 1 for `CAN_EXPLORE_SEA` and `_COAST` and 0 for 0x102. France's fleets list no region, and SEA and COAST answered `NOT_FOUND`; so did Portugal's (after the console's `tag POR`) for a region it does not list. A struct whose `size` ends before `region` and an army with SEA answered `INVALID_ARGUMENT`. Portugal's fleet with an explorer and 19 ships in port: SEA with its first sea region posted 1 and its mission was `EXPLORE` within 15 frames; COAST with its first coast region then posted 1 and the game said it had stopped that sea region for a new mission (on both builds); the same COAST again replaced the coast exploration the same way; from no mission, COAST alone started one. Posted 1 each, and the game left the mission at none: the same fleet at sea, a fleet in port without an explorer and with 2 ships, the explorer with 3 ships (1 light, 2 transports) and with 4 (2 light, 2 transports); with 8 (2 heavy, 3 light, 3 transports) it started. `STOP` posted 1 three times for that exploring fleet (in port while paused, at sea, in port while running) and the mission stayed `EXPLORE` (anvil#787, the next entry). Not tried: multiplayer, an explorer with exactly three light or heavy ships, galleys.

### Commands: stopping an exploration

Specification: [13.1-anvil-game-commands.md](13.1-anvil-game-commands.md#tried-commands-stopping-an-exploration).

- **Tried in the game** (lab run, 2026-12-04, Steam 1.37.5, single player, the save of 15 September 1550 played as Portugal, a lab plugin posting through this service): one fleet's `SEA` and `COAST` explorations each stopped, in port while paused and at sea while running: mission 0 one poll (15 frames) after the post, where 1.28's `STOP` left it exploring; a `STOP` of the idle fleet was `skipped`. Not tried: an army's land exploration, a `refused` fleet (none met), circumnavigation, GOG in the game (its bytes are checked by `symbols.lock`), multiplayer, ironman.

### Pending events and statistics

Specification: [13.1-anvil-game-reads.md](13.1-anvil-game-reads.md#tried-pending-events-and-statistics).

- Tried in the game (lab run, 2026-11-12, Steam 1.37.5 and GOG 1.37.5.2, eu4-engine-lab#152): from the save of 17 March 1719 loaded from the menu, the four series of RUS, TUR, SWE and POL equalled the save's `*_statistics` value for value, the other years 0; after the year end the new point 1720 equalled the yearly autosave's. A lab event fired from the console gave the player's two visible events (a country event and a province event in the capital, whose owner gave the country) at once in `pending_events`, the same ids as Tongs read from their windows, and one `ADDED` each; a hidden player event and an AI's event it fired were never counted or told. `EVENT_OPTION` and Tongs' choice through the service each gave one `REMOVED` and the windows closed. The autosave written with two events waiting gave, after its load, the same ids at the session's first frame and no event; a hidden event the save kept counted too, with its flag. Both builds gave the same answers. 1000 `pending_events` calls took 23 µs and 1000 `country_statistics` calls about 15 ms. Not tried: GOG 1.37.5.0 in the game, an event with an override tag, multiplayer, observe mode live.

### Rulers, heirs and consorts, flags and variables

Specification: [13.1-anvil-game-reads.md](13.1-anvil-game-reads.md#tried-rulers-heirs-and-consorts-flags-and-variables).

- Tried in the game (lab run, 2026-11-11, Steam 1.37.5 and GOG 1.37.5.2, eu4-engine-lab#7): from the save of 17 March 1719, the rulers, heirs and consorts of 15 tags, their flags, country, province and global flags and country and province variables matched the save's own fields; a missing heir or consort gave `NOT_FOUND`; flags and variables an event set appeared with their date and value. Both builds gave the same answers except flag ids, whose order of registration differs between builds. 1000 `monarch` calls took 73–80 µs and 1000 `country_flags` calls of 110 flags 3.2 ms. Not tried: GOG 1.37.5.0 in the game, a regency council or interregnum live, a flag on a missing heir, a second campaign in one process.

### Diplomacy

Specification: [13.1-anvil-game-reads.md](13.1-anvil-game-reads.md#tried-diplomacy).

- Tried in the game (lab run, 2026-11-12, Steam 1.37.5 and GOG 1.37.5.2, eu4-engine-lab#153): from the save of 17 March 1719 loaded from the menu, a lab plugin read the 88 countries that own a province: their 402 relations (140 alliance, 96 royal marriage, 52 dependency, 52 military access and 52 giving military access entries, 6 guarantee, 2 subsidies, 2 warning; a dependency in both the overlord's and the subject's list) with their dates and the 26 subject types, 104 rivals, the overlords and subjects, and the status of all 7656 pairs, each equal to the save's `diplomacy`, `active_relations` (289 truces, 993 trusts other than 50, 161 favors) and `opinion_cache`, with 0 differences; an alliance of 1373 keeps its end date of 1701.9.1, as the save does. After 290 days at speed 5 the same read on 1 January 1720 equalled the yearly autosave of that day the same way on each build. `timed_sum` ran from -1166 to 394, the opinion from -200 to 200. The same country twice gave `INVALID_ARGUMENT`; a tag without provinces (BYZ) `NOT_FOUND` from either side, and no relations. 1000 `diplomacy_status` calls took 0.1 ms, 1000 reads of RUS's 13 dependencies 0.5 ms and 1000 of three rivals 0.13 ms. Not tried: GOG 1.37.5.0 in the game, a cache that does not reach a country yet (a release; unit tests only), multiplayer.

## 16. Tooling for authors

### `anvil port`

Specification: [16-tooling.md](16-tooling.md#tried-anvil-port).

- **What it was tried on** (2026-11-05): the five `symbols.toml` of the team (644 symbols), Steam 1.37.5 to GOG 1.37.5.2 and back: 98.4 % of the 1278 placeable symbols placed, 0 wrong, every placed `bytes` and `points_to` equal to the file's, `anvil check --exe` clean on both builds, and the 5 symbols the GOG build lacks refused. A unique search for the declared bytes alone places 33 %, with one wrong. With the code of 1228 symbols overwritten in a copy of the exe (never run), nothing was placed. These two builds are close: 79,000 of about 102,000 stretches of code pair up as identical. A real update will place fewer, and the checks above are what keeps that from turning into wrong addresses. The procedure for a game update is in the lab, `docs/new-game-version.md`.
