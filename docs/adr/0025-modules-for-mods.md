# A module may name the mods it is for

Status: **accepted** (2026-12-03). The maintainer proposed it on 2026-12-02: a module that is shown and counted only when a certain mod is enabled, so that a player's own choices give one set of modules in the base game and another with the mod. On 2026-12-03 they accepted points 3, 4, 5, 9 and 11 in substance, and that the module says it in `plugin.toml`. The other points, and the way a plugin writes its mods (points 1 and 2), are refinements taken as decisions here. Follows [ADR 0011](0011-plugin-modules.md), [ADR 0014](0014-plugin-inventory-and-start-plan.md), [ADR 0015](0015-settings-profiles-by-mod-set.md) and [ADR 0023](0023-player-choices-in-layers.md).

A plugin's modules are one list for every player. Some modules work with one mod only: they read that mod's modifiers, its province groups or its interface files, and have nothing to do in any other game. Smithy has two for Anbennar [code: smithy `plugin.toml`, the group "Anbennar"]. Such a module has three choices today, and none is right.

- **On by default**, it is on for everybody. The apps list it and count it as on for a player of the base game, and its code loads there (smithy `trade_pop_icons`).
- **Off by default**, the players of the mod have to find it. Smithy's `anbennar_map_modes` says so in its manifest ("Off by default until Anvil can tie a module to a mod"), and before it registers anything it asks `anvil.modset` whether Anbennar is enabled [code: smithy `plugin.toml`, `src/plugin.cpp`].
- **A settings profile for the mod** (ADR 0015) turns it on with the mod, and no more than that. The module stays in every player's list. A switch the player sets for it holds in every mod set (ADR 0023, point 1), so "on" is on in the base game too. And a plugin has one selector whose first matching profile wins, so modules for two mods that can be enabled together need a profile for each combination.

A profile says how a plugin is best set up for a mod set. This ADR is about something else: whether a module is there at all for a mod set. One choice is hard to undo once plugins use it: the plugin declares the mods in its manifest, and the core, not the plugin's code, decides before the plugin loads.

How to read the evidence. **[code]**: read in this repository or a team plugin on 2026-12-03. **[hypothesis]**: not checked. No game was started for this ADR.

## Decision

### The declaration

1. **A plugin declares the mods it has modules for**, in `plugin.toml`:

   ```toml
   [mod.anbennar]
   label = "Anbennar"
   match = [{ workshop_id = "1385440355" }, { name = "Anbennar: A Fantasy Total Conversion" }]
   ```

   The id matches `[a-z][a-z0-9_]*`. `label` is what the apps call the mod ("for Anbennar"); it is a proper name and is not translated. `match` is read and evaluated as a profile's (ADR 0015, point 5): an entry names a mod by `workshop_id`, by `name` (compared exactly), or both, and may give a `version` range; the list holds when one entry holds for the mod set.
2. **A module names the mods it is for**: `[[modules]]` gets `mods = ["anbennar"]`, a list of at least one declared id. An id that is not declared, an empty list and a `[mod.<id>]` without `label` or `match` are manifest errors, which skip the plugin as any other (design §5.3). `anvil check` warns about a `[mod.<id>]` that no module names.
3. **A module for mods is available at a start when the `match` of one of its mods holds for the mod set** (ADR 0015, point 1). A module without `mods` is always available.

### What the core does

4. **A module that is not available is off at that start, whatever any layer says.** The start plan (ADR 0014) computes each module's switch from the layers (ADR 0023, point 1) and then takes out the modules that are not available. Off means what it means for a module the player turned off (ADR 0011): `module()` answers `ANVIL_ERROR_DISABLED` and gives no handle, so the module's code never runs; it owns no change, gets no suspension and no resume, and has no line in the multiplayer code.
5. **Nothing is written for it.** A pin, the player's own switch, the own values of its settings and a profile's entry for it stay where they are, and take effect at the first start that has one of its mods. So one player's layer gives one set of modules in the base game and another with the mod, and there is no second copy of their choices.
6. **`default` and profiles keep their meaning among the available modules.** `default = true` is on for the players of the mod until they choose, so a module for a mod can be on by default without being on for anybody else. A profile may name the module in `modules`; the entry has an effect where the module is available.
7. **The start plan decides it, from the mod set and the plugin's files only** (as ADR 0015, point 6), so the loader, `anvil check --game`, the Manager and the overlay agree on it, also while the game is closed. For each module for mods the plan says whether it is available and why: the mod that matched, that none of its mods is enabled, or that a mod has the identity of an entry and a version outside its range (ADR 0015, point 9). `anvil.log` says it once per plugin at each start:
   - `smithy: 3 modules for 'Anbennar' are available (mod 'Anbennar: A Fantasy Total Conversion' v1, Workshop 1385440355)`
   - `smithy: 3 modules for 'Anbennar' are off: none of its mods is enabled`
8. **Nothing overrides it.** Neither a pin, an `ANVIL_<ID>_<NAME>` variable nor an opt-in makes a module available without one of its mods. The module lists of `anvil.toml` are written by people and by scripts (ADR 0023, point 8), and an entry left there would run a mod's code in the base game. Whoever tests such a module enables the mod.

### What the player sees

9. **The apps show a module where it can work.**
   - **The overlay** lists the available modules only: the mod set of a running game does not change. Under a plugin's modules one quiet line says what is left out: "2 modules are for mods that are not enabled (Anbennar)."
   - **The Manager** shows the modules that are not available in a folded section after the plugin's groups, "For mods that are not enabled", with its count. A module there is drawn as a module that is off, with the tag "for Anbennar" and the note "Works with Anbennar, which is not enabled." Its switch shows the player's saved choice and can be changed; the choice applies once the mod is enabled.
   - **An available module for mods** carries the tag "for Anbennar" in both apps, so the player sees why it is in this list and not in another.
   - **Counts and filters** ("Modules 31 of 38", a group's "12 of 13 on", the chips of `docs/ui-forge-2.md` §6.6) cover the available modules. The count of the player's own choices (ADR 0023, point 4) covers the whole layer, and a pill for a module that is not available names its mod: "Anbennar map modes: off (for Anbennar)".
   - **The approval prompt** of a plugin from a mod (ADR 0011) lists every module, with "for Anbennar" on those it applies to.
10. **Multiplayer.** The result is deterministic (point 7). A gameplay module for mods has its line in the multiplayer code where it is available and acts, and none elsewhere (point 4). Two players with different mod sets can therefore see different codes, as two players with different switches do.

### When to use it

11. **Only for a module that has nothing to do without the mod.** A module that works everywhere and pays off on a big mod, as Bellows' modules for script variables do, names no mods: a settings profile turns it on (ADR 0015). `anvil check` cannot tell the two apart; a review does.

## Compatibility

- **Older Anvil.** The keys `mod` and `mods` are unknown there, so an older Anvil skips the plugin (design §5.3). A plugin that uses them declares `anvil = ">=<the release with them>"`, as for any added key (CONTRIBUTING).
- **API 2.** No host function, result code or header changes. A plugin that checks `anvil.modset` for its mod keeps working, and can drop the check for a module that names the mod.
- **`anvil.control`.** Appended fields for a module: the labels of its mods, whether it is available, and the reason of point 7. It is private (ADR 0001).
- **Files.** `anvil.toml`, the plugin's player file and `trust.toml` are unchanged. `[modules.<plugin>]` of `last-start.toml` (ADR 0023, point 14) records the switch in effect, so "off" for a module that was not available. When such a switch differs at the next start because the mod set changed, the apps name the mod as the cause and not a change of the player's.
- **Settings profiles.** Unchanged. A profile's `match` stays written in `settings.toml`; it does not refer to a `[mod.<id>]`.
- **Plugins without `[mod.*]`** see nothing new.

## Considered options

- *The module checks the mod set in its own code*, as Smithy does today. The core cannot leave it out of the lists or the counts, its code loads in every game, and each plugin writes the check again. For a gameplay module the multiplayer code would have its line although it does nothing.
- *A settings profile for each mod.* Rejected above: it sets a switch and does not take the module out; the player's own "on" holds everywhere; and profiles do not combine.
- *`match` written on each module*, the form first discussed. Several modules for one mod would each repeat the entries and have to follow when the mod changes its Workshop item or its versions, and the apps would have no name for a mod that is not enabled, since its descriptor is not there to read. One declaration per mod gives the name and one place to change.
- *The module's `group` as the mod.* A group is a heading for the player (ADR 0013), and a module for a mod may belong under "Interface".
- *The mods only change the default*: on with the mod, off without. A player's own "on" would then run the module in the base game again, which is the profile's behaviour and the problem this ADR starts from.
- *A pin or a variable that forces the module.* Rejected in point 8.
- *A module for several mods at once* (all of a list). Not asked for. One of a list covers a mod and its renamed copies; a module for a combination waits for a case.
- *Mods on the whole plugin.* A plugin that ships inside a mod is tied to it already, and a catalog plugin for one mod can name the mod on each module. Its shared code would still load; left until a plugin needs it.

## Consequences

- Smithy declares `[mod.anbennar]`, and its Anbennar modules name it. `anbennar_map_modes` can be on by default, the plugin's own check of the mod set goes for those modules, and Smithy needs no profile selector for them.
- Bellows changes nothing: its modules work in every game and are chosen by profiles.
- The start plan matches a few entries per plugin with `[mod.*]` against the playset; no new code runs in the game's frames or tick.
- design §5.1 (the manifest) and §13, and `docs/ui-forge-2.md` §6.6, change with the implementation.

## Limits

- Nothing of this is built when the ADR is accepted, and no game was started for it. The implementation follows in its own pull requests: the manifest and the start plan first, then the apps.
- A mod is known by its Workshop id or its exact name. A renamed local copy is not recognised until the plugin lists its name. Smithy's own check today accepts any name that starts with Anbennar's [code: smithy `src/plugin.cpp`]; `match` compares the whole name.
- Anbennar's Workshop id and name in the example were read from Smithy's code, not from the Workshop [code].
- The words of point 9 are proposals for the boards of `docs/ui-forge-2.md`; the implementation of the apps settles them with screenshots.
