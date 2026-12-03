# A plugin may offer settings profiles that follow the mod set

Status: **accepted** (2026-11-30). The maintainer asked for profiles chosen by the mod set and decided points 1, 2, 4, 5 and 7 (their substance) on 2026-11-30; the other points are the refinements recommended with that request, taken as decisions here. Follows [ADR 0011](0011-plugin-modules.md), [ADR 0013](0013-module-settings-and-overlay-writes.md) and [ADR 0014](0014-plugin-inventory-and-start-plan.md).

Settings are global per plugin, and design §11 and §21 kept it so: "no per-playset or per-save profiles", since nobody had asked. Now the maintainer has. A plugin's best defaults can depend on the mods a player runs: Bellows has modules that pay off only on big mods, where the game spends its time on script variables or province flags, and do nothing for the base game or cost a little there [code: bellows `plugin/settings.toml`, its modules off by default]. With one global default the plugin either leaves such a module off, and the players of those mods miss it, or turns it on for everybody. A player who knows which modules suit their mods can choose them by hand today; most players never open the settings. This ADR decides how a plugin ships profiles of module switches and setting values, how the right one is chosen for the mods that are running, and what the player sees and keeps. One choice is hard to undo once plugins ship profiles: the plugin declares its profiles and their rules in its files, and the core, not the plugin's code, picks one before the plugin loads.

How to read the evidence. **[code]**: read in this repository or a team plugin. **[file]**: read in the Workshop copies of mods on the lab machine on 2026-11-30. **[hypothesis]**: not checked. No game was started for this ADR.

## Decision

### The mod set

1. **The core gives plugins and the apps the mod set it detected.** That is the playset the start already reads (design §14: `dlc_load.json`, then each `.mod`), each enabled mod with its descriptor (its identity in `trust.toml`), its `name`, its `version` (as the descriptor writes it, `""` without one) and its Workshop id (`""` for a local mod), in the playset's order. Plugins read it through a new service of the core, `anvil.modset` v1 (`include/anvil/anvil_modset.h`), with a wrapper in `anvil-sdk`; it also says which profile the calling plugin runs (point 8). `anvil check --game` lists the same mods with their versions, and the Manager and the overlay show the version next to each mod of the playset.

### Profiles

2. **A plugin may declare one profile selector**: a setting of `type = "profile"` in `settings.toml`, at most one per plugin, the plugin's own (no `module`), with `restart = true` (the default, and the only value allowed). Its values are `auto` ("Automatic"), the id of each profile the plugin declares, and `custom` ("Custom"). Its default is always `auto`, so the setting has no `default` key; the player's file holds `profile = "custom"` or a profile's id only when the player chose it.
3. **The plugin declares and maintains its profiles in `settings.toml`**, after its settings:

   ```toml
   [setting.profile]
   type = "profile"
   label = "Settings profile"

   [profile.default]
   label = "Default"

   [profile.mt3]
   label = "MEIOU and Taxes 3.0"
   description = "Turns on the modules that pay off on its script variables and province flags."
   match = [{ workshop_id = "2630437525", version = ">=3.0, <3.1" }]
   modules = { variable_read = true, province_flag_index = true }
   values = { ram_prefetch_budget_mb = 2048 }
   ```

   A profile id matches `[a-z][a-z0-9_]*` and is neither `auto` nor `custom`. A profile names only what differs from the plugin's defaults: `modules` gives switches by module id (a module it does not name has its `default`), `values` gives setting values by name, checked as a player's value is (a setting it does not name has its default). A module or setting the plugin does not declare, a value that does not fit, and the selector inside `values` are schema errors, which skip the plugin as any other (design §5.3) and which `anvil check` reports at their line. `label` and `description` are translated like a setting's (design §5.4: `profile.<id>.label`).
4. **`default` is required and is the fallback.** With a selector, the plugin must declare a profile `default` without `match`; it is what Automatic gives when no other profile matches. Every other profile has a `match`.
5. **Automatic picks the first profile in file order whose `match` holds for the mod set.** An entry of `match` names a mod by `workshop_id`, by `name` (its descriptor's, compared exactly), or both, and may give a `version` range; it holds when an enabled mod has every key it names and a version inside the range. A profile matches when one of its entries holds. The range is comparators joined by commas (`>=3.0, <3.1`, `=1`); a version compares as dot-separated numbers after a leading `v` or `V`, the missing parts being 0, so `v3.0`, `3.0` and `3.0.0` are equal; a version without a leading number (or none) is outside every range. Mods write versions loosely: M&T 3.0 has `version="v3.0"`, Anbennar `version="1"`, Ante Bellum none [file], so a profile may leave `version` out and key on the Workshop id alone.
6. **The result depends on the mod set and the plugin's files only**: not on the save, the machine, the time or the order of anything but the profiles. Two players with the same mods and the same plugin version get the same profile.
7. **What a profile sets.** Under Automatic or a named profile, the switches of the plugin's modules and the values of its settings are the profile's. The player's lists in `anvil.toml` for those modules (`enabled_modules`, `disabled_modules`) and their values in `anvil/data/<id>/settings.toml` are not used and not changed: they are the **custom set**, which applies only under Custom, as everything applies today (design §11). An `ANVIL_<ID>_<NAME>` variable overrides a value under any profile, for tests, and `ANVIL_<ID>_PROFILE` chooses the profile for one start. A profile never covers the plugin's own switch (`disabled_plugins`), the opt-ins (`allow_ironman`, `allow_multiplayer`) or an approval: those stay the player's, and a profile that turns on a module that affects gameplay leaves it suspended where it has no opt-in (ADR 0011).
8. **The start plan resolves the profile** (ADR 0014, a pure function of the inventory and the choices), so the loader, `anvil check --game`, the Manager and the overlay agree on it, also while the game is closed. Each planned plugin with a selector gets its selected profile (`auto`, an id or `custom`), the resolved one, and why: the mod that matched, or that none did. The plan's module switches for that plugin are the profile's, and the plugin's settings are initialised from the profile instead of the player's file. `anvil.log` says it at each start:
   - `bellows: settings profile Automatic: 'mt3' (mod 'MEIOU and Taxes v3.0' v3.0, Workshop 2630437525)`
   - `bellows: settings profile Automatic: 'default' (no profile matches the 3 enabled mods)`
9. **A mod update outside a range falls back to `default`, and the log says so.** When a mod has the identity of an entry (its Workshop id or name) but its version is outside the range, and Automatic resolves to `default` for that reason, the log names it: `bellows: mod 'X' 3.1 is outside the range of profile 'mt3' (>=3.0, <3.1); Automatic uses 'default'`. The apps show the same reason next to the selector.

### Custom

10. **There is always Custom**, and only under Custom does the player set options by hand. The apps draw every option of a plugin under a profile with the profile's values, and editable.
11. **Changing an option switches to Custom, starting from the profile's values.** When the player changes a module switch or a setting of a plugin whose selector is not `custom`, the apps first write the resolved profile's switches into the module lists of `anvil.toml` and its values into the player's file, then the change, then `profile = "custom"`. Nothing the player did not touch changes its value, so a change of one `restart = false` setting in the overlay applies at once and alone. This replaces the custom set the files held. The rule lives in the view model (ADR 0013, point 9) and is unit-tested there.
12. **Going back from Custom to a profile keeps the custom set.** Choosing Automatic or a profile writes only the selector; the files keep the custom set, and choosing Custom again returns to it. When the files hold no custom set for the plugin (no value in its file and none of its modules in the lists), choosing Custom starts from the current profile's values, as in point 11.
13. **A plugin update.** A module or setting a plugin update adds follows the profile under Automatic or a named profile (which names it or leaves its default), and the plugin's default under Custom, as any setting the player never changed does today. A selector value naming a profile the plugin no longer declares falls back to Automatic, with a warning in the log and the overlay, as any invalid value falls back to its default (design §11).

### Multiplayer and the record

14. **Multiplayer.** Resolution is deterministic (point 6), and the multiplayer code of ADR 0013 already covers the values in effect of counting settings and a line per acting gameplay module, so two players whose profiles give different values of what counts see different codes. The selector itself adds nothing to the code. It counts as a setting of its plugin's own handle: when it counts (ADR 0013, "Which settings count"), it is locked in a multiplayer session like the settings it chooses. The opt-ins stay per module and per player (point 7).
15. **The record of the last start** (`last-start.toml`, ADR 0013 point 8) gets, per plugin with a selector, the selected and the resolved profile (`[profiles] bellows = { selected = "auto", resolved = "mt3" }`). Its settings remain the values that start read, now the profile's under a profile, and its lists remain `anvil.toml`'s, so the Manager marks a change of the selector as one change, not as every value it moves.

### What the player sees

16. **The selector heads its plugin's entry** in both apps, above the modules: "Settings profile: Automatic (MEIOU and Taxes 3.0)". The list offers "Automatic (<resolved>)", each profile by its label, and "Custom". Its "(?)" names the profile's description, the mod that chose it or that none did, and "Changing any option switches to Custom." Under a profile the modules and settings show the profile's values; a value that differs from the plugin's default is marked "set by profile", not "changed", and has no Reset. Under Custom they are drawn as today. Like every `restart = true` setting, a new selector applies at the next start.

## Compatibility

- **Older Anvil.** `type = "profile"` and `[profile.*]` are unknown there, so an older Anvil skips the plugin (design §5.3). A plugin with a selector declares `anvil = ">=<the release with profiles>"`, as for any added key (CONTRIBUTING).
- **API 2.** No host function changes. `anvil.modset` v1 is a new service of the core, with its header added to the Rust bindings and `anvil-sdk` (Rust parity, CONTRIBUTING). The selector reads as an enum whose options are `auto`, the profiles in file order and `custom`, so the generated accessors and the editors treat it as one. `setting_string` reads it as the profile in effect (`"mt3"`, `"default"` or `"custom"`), never `"auto"`; `setting_int` reads that option's index (the profiles from 1, `custom` last).
- **`anvil.control`.** Appended fields (the selector's resolved profile and its reason; the plugin's profiles); the overlay checks the table's size and, with an older core, draws no selector. It is private (ADR 0001).
- **Files.** `anvil.toml` and `trust.toml` are unchanged. The player's file may hold `profile`; `last-start.toml` gets a `[profiles]` table, which an older Anvil ignores (unknown keys are ignored there).
- **Plugins without a selector** see nothing new: their settings and module switches apply as today.

## Considered options

- *The plugin picks its profile in its own code, at load, from the mod set.* It cannot choose module switches: the core decides them before the plugin runs, and a module off runs no code (ADR 0011, "Release"); only the core's lists keep the multiplayer code and the suspension true. The Manager could not show "Automatic (M&T 3.0)" either while the game is closed, since it never runs a plugin. The plugin still owns its profiles and their rules (point 3), which is the part the maintainer asked it to keep; the core only evaluates them. The mod set is given to plugins as well (point 1), for what they do with it themselves.
- *A profile keyed by a hash of `dlc_load.json`*, as Bellows keys its learned file lists [code: bellows `access_profile.hpp`, `ProfileKey`]. Right for a cache, wrong here: any added submod or reorder would lose the profile, and a profile is meant for a family of mod sets (M&T with its submods).
- *Profiles the player defines and names, per playset.* Not asked for; one custom set covers a player who chooses by hand. Per-save profiles stay not planned (§21).
- *A profile on top of the player's values* (the profile sets some values and the player's file the rest). Two sources for one value, and the player cannot tell which wins. Rejected: a profile gives every value, and Custom gives every value.
- *Profiles in a file of their own* (`profiles.toml`). Their values must be checked against the declarations of `settings.toml`, and translations, `anvil check` and the generated accessors already read that file; one file keeps one schema.
- *The selector in `anvil.toml`*. It is a choice of the plugin's settings, and as a setting it gets what settings have: the environment override, `last-start.toml`, the editors, the multiplayer lock.

## Consequences

- design §11 ("Settings are global per plugin; there are no per-playset or per-save profiles") and §21 ("Not planned: Setting profiles per playset or save") change with the implementation: per-mod-set profiles are decided here because the maintainer asked for them; per-save profiles stay not planned.
- Bellows gets a selector and a `default` profile equal to today's defaults, and profiles for big mods as the lab's measurements show what pays off on them; until they do, a profile for a mod equals `default`.
- The start plan does a little more work per plugin with a selector (matching a few entries against the playset); no new code runs in the game's frames or tick.
- An edit under a profile replaces the custom set (point 11). The apps' undo of changes for the next start (ADR 0013, point 8) brings back what the last start used, not an older custom set.

## Limits

- Nothing of this is built when the ADR is accepted; the implementation and Bellows' profiles follow in their own pull requests.
- How mods version themselves was read from three Workshop descriptors [file]; whether big mods change `version` with their updates was not checked over time [hypothesis]. The Workshop id alone is the reliable key.

## Amendment: a profile lies under the player's choices (2026-12-03)

[ADR 0023](0023-player-choices-in-layers.md) takes the option rejected above as "A profile on top of the player's values". Its objection was that the player cannot tell which source wins. What happened instead was worse: one change under Automatic copied the whole profile into the player's files, and from then on neither a better profile nor another mod set reached that player (points 7 and 11). The apps now say which layer a value comes from ("changed by you", "on by Default"), which answers the objection. From the release that implements ADR 0023:

- **Point 2.** The player's file holds the selector only when the player named a profile. It never holds `"custom"`. `"custom"` stays a value the selector reads as, for plugins and the apps: it means that the player has choices of their own (ADR 0023, point 3).
- **Point 7.** Under Automatic or a named profile the player's own values and switches apply over the profile's. The custom set, kept apart and not used, is gone; the profile still covers no opt-in and no plugin switch.
- **Points 10 and 11.** A change writes that one choice and copies nothing. The control stands on Custom while the player has choices of their own, and goes back to the profile with the last of them.
- **Point 12.** Kept: choosing Automatic or a profile sets the player's choices aside, and choosing Custom brings them back (ADR 0023, point 9).
- **Point 13.** A module or setting that a plugin update adds follows the profile for every player, also one on Custom, until they change it.
- **Point 15.** Each entry of `[profiles]` gets `base`, and the record gets the module switches in effect (ADR 0023, point 14).
- **Point 16.** The words are those of `docs/ui-forge-2.md` §6.6 and §7. "set by profile" becomes "on by <profile>", and a value of the player's own is "changed by you" and has its Reset under every profile. "Changing any option switches to Custom." goes.
- **Consequences.** "An edit under a profile replaces the custom set" no longer holds: an edit adds one choice.
