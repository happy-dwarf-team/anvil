# A player's choices for a plugin are a layer in one file

Status: **accepted** (2026-12-03). The maintainer accepted the target on 2026-12-03: one file per plugin that holds layers (the plugin's defaults, the chosen profile, the player's own changes), the value in effect computed when it is read, "Custom" kept as the word players see and as a value of `AnvilModsetProfile.selected`, now meaning that the player's layer is not empty. The points below are how, taken as decisions here. Follows [ADR 0011](0011-plugin-modules.md), [ADR 0013](0013-module-settings-and-overlay-writes.md), [ADR 0014](0014-plugin-inventory-and-start-plan.md) and [ADR 0015](0015-settings-profiles-by-mod-set.md), and amends ADR 0013 (points 4, 7 and 8) and ADR 0015 (points 2, 7, 10 to 13, 15 and 16).

Two things are wrong with how a player's choices are kept today.

- **The state of one plugin is in three files.** Its values are in `anvil/data/<id>/settings.toml`, the switches of its modules in two lists of `anvil/anvil.toml`, and a third file, `anvil/data/anvil/retired-moved.toml`, records which retired settings already moved from the first to the second, because the two writes of that move can fail apart [code: `src/core/retired_move.cpp`, `start_plan.cpp`].
- **A profile is applied by copying it.** One change under Automatic first writes every switch and value of the profile in effect into those files and then sets `profile = "custom"` (ADR 0015, point 11). From then on the player has a frozen copy: a profile the plugin's author improves, and a mod the player adds, no longer reach them, and nothing on the screen says which of the copied values the player chose. The rule exists three times: in the core, in the view model and in the Manager's host [code: `plugin_settings.cpp` `set`, `control.cpp` `to_custom_locked`; `src/ui/plugin_model.cpp` `to_custom`; `tools/manager/src/plugins_snapshot.cpp` `to_custom`].

How to read the evidence. **[code]**: read in this repository on `main` of 2026-12-03. **[1.28]**: read in the tag `v1.28.0`. **[lab]**: read in the scripts of the team's measurement lab. **[hypothesis]**: not checked. No game was started for this ADR.

## Decision

### Layers

1. **A value in effect is the first of these that says something**, for a setting or for the switch of a module:
   1. an `ANVIL_<ID>_<NAME>` variable, for one start (settings only, as today);
   2. a **pin**: an entry of `enabled_modules` or `disabled_modules` in `anvil.toml` (modules only, point 8);
   3. the player's **own entry** in the plugin's file (point 5);
   4. the **profile underneath**: the one the selector names, or the one Automatic resolves for the mod set (ADR 0015, points 5 and 6); a plugin without a selector has none;
   5. the plugin's default (`settings.toml`, `[[modules]]`).

   Pins and own entries together are **the player's layer**. Nothing is copied from one layer into another: a profile that changes, or a mod set that resolves to another profile, shows through everywhere the player's layer is silent.
2. **One function of the core computes it**, from the plugin's files, the text of the player's file, the lists of `anvil.toml` and the mod set, and gives back for each setting and module the value and the layer it came from. The start plan (ADR 0014), `anvil.control`, `anvil check --game` and the Manager call it; none of them keeps a rule of its own.
3. **Custom means that the player's layer is not empty.** For a plugin with a selector, `selected` and `resolved` (the start plan, `anvil.modset`, `anvil.control`, `last-start.toml`) are `"custom"` exactly then; otherwise `selected` is `"auto"` or the profile's id and `resolved` the profile in effect, as today. `automatic` stays what Automatic gives for the mod set. `"custom"` is no longer something the player's file stores: it is read off the layer. `setting_string` and `setting_int` of the selector follow `resolved`, as in ADR 0015.
4. **The count.** The core reports, per plugin with a selector, the profile underneath, the number of entries in the player's layer (settings with an own value, plus modules with an own switch or a pin) and how many of them differ from the profile underneath now. "Custom: your own choices. They differ from Automatic (Default) in 3 places." (`docs/ui-forge-2.md` §6.6) counts the entries of the layer. An entry that equals the profile today is still the player's: it holds when the profile underneath changes.
5. **Opt-ins and the plugin's switch stay in `anvil.toml`, in the player's layer only.** `allow_ironman`, `allow_multiplayer` and `disabled_plugins` are consent and a choice about the whole plugin; no profile and no default sets them (ADR 0015, point 7, unchanged), so there is nothing underneath them to compute.

### The file

6. **The plugin's file is `anvil/data/<id>/settings.toml`, as before, with its format marked.** It stays flat, one line per entry:

   ```toml
   # Bellows: your own choices. Anvil Manager and the overlay write this file.
   anvil-format = 2
   profile = "mt3"
   ram_prefetch_budget_mb = 4096
   module-switch.path_check_cache = false
   module-switch.variable_read = true
   set-aside.value.ram_prefetch_budget_mb = 2048
   set-aside.module-switch.province_flag_index = true
   dropped-pins = ["path_check_cache"]
   ```

   - `<setting> = <value>` at the top level is an own value, as it always was. It may now equal the plugin's default, when the profile underneath says something else.
   - The selector's line names a profile; without the line the profile underneath is Automatic. `"auto"` and `"custom"` are read and never written.
   - `module-switch.<module id>` is an own switch.
   - `set-aside` is the player's layer as it was when they chose a profile over it (point 9); it has no effect while it waits.
   - `dropped-pins` names modules whose entries in `anvil.toml` no longer count and are being removed (point 8).
   - `anvil-format = 2` says that these rules wrote the file. A file without it is format 1: every file a released Anvil wrote.

   The reserved names carry a dash, which a setting's name cannot (`[a-z][a-z0-9_]*`), so they never collide with a setting. The file keeps its name because every tool and person that writes it today then still writes the right file, and because a migration that renames a file leaves two.
7. **What the reader does with what it does not know.** A name that is neither a setting, a retired setting nor reserved, a module id the plugin does not declare, and a value that does not fit its setting are warnings, as today; the value underneath applies, and every writer keeps the entry in the file. A file whose `anvil-format` is higher than this Anvil reads is not read (the layers underneath apply, with a warning that says to update Anvil) and never rewritten, as `trust.toml` is treated [code: `trust.cpp`]. A file that exists and cannot be read, or does not parse, is left as it is, as today. A file is written when it first has something to hold; once marked it stays, also when only the marker is left.

### Pins

8. **The two module lists of `anvil.toml` stay an input, and Anvil stops adding to them.** People edit them by hand, and scripts write them for a run [lab: the ablation, gate and bench scripts write `enabled_modules` and `disabled_modules` per arm]. An entry there is a pin: it wins over the plugin's file, and it counts as part of the player's layer. The Manager and the overlay write a module's switch to the plugin's file instead. When the player switches a pinned module, or a profile is chosen over pins, one write of the plugin's file commits the change (the new own entry, and the module's id in `dropped-pins`); then the entry is removed from `anvil.toml`, and then `dropped-pins` is cleared. A start finishes either step that is still open. While a module is named in `dropped-pins`, its entries in `anvil.toml` are not pins. So the plugin's file is the one place a change is committed, and no step that fails leaves a state in between.

### What each action writes

9. **Both apps change the player's layer through one function of the core** (the overlay through `anvil.control`), with the rules below; the check that the file is still the one that was read stays (`kPlayerFileChanged`).

   | Action | The plugin's file | `anvil.toml` |
   |---|---|---|
   | Change a setting | The own value. Removed when it equals what is underneath | |
   | Reset a setting; take back one pill of "Yours differs in" | The own value or switch is removed | A pin of that module is removed |
   | Switch a module | The own switch. Removed when it equals what is underneath | A pin of that module is removed |
   | Choose Automatic or a profile; "Back to Automatic" | The selector's line. A player's layer that is not empty moves to `set-aside`, replacing what was there | Pins of the plugin are removed |
   | Choose Custom | With an empty layer and something set aside: it becomes the layer again. Otherwise nothing | |
   | "Reset settings (n)..." of a module | The own values of its settings are removed | |
   | "Reset to defaults..." of a plugin | The selector's line, the own entries and `set-aside` are removed | Its pins and its modules' opt-ins are removed |
   | Set an opt-in | A retired value that still grants it is removed first (point 11) | `allow_ironman`, `allow_multiplayer` |
   | The plugin's switch | | `disabled_plugins` |
   | "Undo these changes" | The edits above that give back what the last start used (point 14) | |

   Setting something to the value it already has underneath therefore writes nothing, and the last own entry to go puts the plugin back on its profile by itself. Choosing a profile never throws the player's choices away: they wait in `set-aside`, and Custom brings them back (ADR 0015, point 12, kept).
10. **In the running game** an edit changes the saved state; of the values in effect that it moves, those of `restart = false` settings apply at once and the rest at the next start, as today. In a multiplayer session an edit that would move a locked setting is refused, the selector included (ADR 0013, "Settings and the multiplayer hash"; ADR 0015, point 14).

### Retired settings

11. **A retired setting's value is read where it is.** A value in a `[retired.<name>]`'s `off` or `on` (ADR 0013, point 4) is an own switch of its module, read from the player's file like one; it wins over a pin of that module, as the earlier move did, and the next write of the file turns it into a `module-switch` line. Nothing moves between files, so nothing has to be recorded. A value in `ironman` or `multiplayer` is a grant that waits: the start adds the opt-in to `anvil.toml` and, once `anvil.toml` holds it, removes the value from the player's file; if that second write fails, the next start tries it again and the opt-in is already there. Taking the opt-in back removes such a value from the player's file first, and is refused with the reason when that file cannot be written, so a grant cannot come back. `retired-moved.toml` goes: the migration reads it one last time (point 12).

### Migration

12. **Every format 1 file is read as the Anvil that wrote it meant it**, and the result is written as format 2. The reader is the same function as in point 2, so a file that has not been migrated yet gives the same values in effect.

   | What is on disk [1.28, code] | Read as |
   |---|---|
   | No file | Nothing of the player's own. List entries are pins, with one exception below |
   | Values only, plugin without a selector (1.1 and later) | Own values. List entries stay pins |
   | Retired values, with or without the block "# Retired settings: ..." (1.23 and later) | Point 11. A value that `retired-moved.toml` records as moved is not applied again and is dropped |
   | `profile = "custom"` (1.28) | Automatic underneath. The file's values and the plugin's list entries were the whole set, so the own entries are every place where that set differs from the profile Automatic gives now, written out also where the old set had the plugin's default. The plugin's list entries leave `anvil.toml`; those that differ from the profile are own switches now |
   | No selector line or a profile's id, with values or list entries (1.28) | The profile, with those values and entries in `set-aside`: 1.28 did not use them under a profile and kept them for Custom. The entries leave `anvil.toml` |
   | Names the plugin does not declare, with or without the block "# Not settings of this copy of the plugin ..." | Kept |
   | A byte order mark, comments, values that do not fit | The mark and comments are not kept, as today (the backup has them); a value that does not fit is kept (point 7) |
   | Does not parse; cannot be read; `anvil-format` above 2 | Left as it is, not migrated |

   The exception: a plugin with a selector, no file and list entries. Under 1.28 those entries were a custom set that was not in use; under these rules they would be pins and switch modules. They are set aside when `last-start.toml` says the last start was an Anvil before 1.29, and pins otherwise.

   The rule the tests hold the migration to: for every fixture, the values and module switches in effect are the same before and after, for the mod set of that start.
13. **How it is carried out.**
   - **When.** At the first start that loads plugins, for every plugin whose files parse, as writes of the start plan (ADR 0014), before any plugin loads; not in a benchmark start, which reads the old shape in memory. The Manager migrates one plugin's file before its first write to it, with the same function.
   - **Backup first.** Before a file is replaced, its bytes are copied to `anvil/data/anvil/backup/<UTC time>/` (`<id>/settings.toml`, `anvil.toml`, `retired-moved.toml`). Without the copy the file is not replaced, and the start reads it in memory as before. The five newest backup folders are kept.
   - **Atomic and in one direction.** Each file is written through a temporary file and one replace. The plugin's file is written first and names in `dropped-pins` what leaves `anvil.toml`; the lists are cleaned after it, by an edit that keeps the rest of `anvil.toml` as the player wrote it.
   - **Idempotent.** A file marked format 2 is not migrated again, and a start interrupted between two writes ends in the same files at the next one.
   - **It says what it did.** `anvil.log` gets one line per file ("bellows: settings.toml is now format 2: Custom was 3 own choices on Automatic 'default'; 41 entries left anvil.toml; backup in data/anvil/backup/2026-12-03T181500Z") and one per file it left alone, with the reason. The Manager writes the same lines to its own log.

### The record of the last start

14. **`last-start.toml` records what was in effect.** It gets `[modules.<plugin>]` with the switch of every module of each plugin that resolved, and each entry of `[profiles]` gets `base`, the profile underneath (`"auto"` or an id). Its settings remain the values that start read and its lists remain `anvil.toml`'s. "At the next start" and "Undo these changes" compare what is in effect now with it. The format stays 1: an older Anvil ignores the new keys [1.28: `parse_last_start`, "Unknown keys are ignored"].

### Going back a version, and a Manager of another version

15. **Anvil 1.28 with these files** [1.28: `parse_player_settings`, `write_player_settings`].
   - A plugin without a selector: 1.28 reads its values as before. Own switches made in 1.29 are in the plugin's file, which 1.28 does not read for switches, so those modules follow their pins and defaults again. Switches from before 1.29 never left `anvil.toml` and still apply.
   - A plugin with a selector: 1.28 reads a named profile as before, and Automatic otherwise; it does not apply the player's own entries, since under a profile it never used the file's values. The player is on the profile until they come forward again.
   - 1.28 warns about each reserved name once per start ("'anvil-format' is not a setting of this plugin; ignored") and reads on.
   - The first time 1.28 saves a plugin's settings it rewrites that file from the settings it knows: the marker, the own switches and `set-aside` are gone from it. The backup of point 13 holds the files as 1.28 last wrote them; copying them back, with 1.28 installed, gives the state before the update.
   - Coming forward again: a file 1.28 rewrote has no marker and is migrated again by its rules; a file it did not touch is still format 2.
16. **A 1.28 Manager with a newer Anvil in the game folder.** What it writes is format 1 (lists in `anvil.toml`, the flat file), which point 12 reads: list entries are pins, and a file it rewrote is migrated again. One sequence reads wrong: a custom set of switches only, made and then left for a profile in that Manager, leaves list entries and no file, which a newer Anvil whose last start was 1.29 takes for pins. The Manager is installed with its Anvil, so this takes an old copy run by hand.
17. **A 1.29 Manager with an older Anvil in the game folder.** That Anvil would not apply what the Manager writes (point 15), without a word. So the Manager changes a plugin's choices only where the Anvil installed in the folder reads format 2; where it is older, the choices are shown read-only with the reason and the update it already offers [code: `manager_app.cpp`, `Installation::dll_version`].

## Compatibility

- **API 2.** No host function changes and no header changes. `AnvilModsetProfile` keeps its three strings; `selected` and `resolved` say `"custom"` under point 3. A field for the profile underneath is not added to `anvil.modset` until a plugin asks; `anvil.control` and the log have it.
- **`anvil.control`.** Appended fields (the profile underneath, the two counts, the layer of each value and switch) and no removed call; `profile_to_custom` stays and does nothing, as every value already has the profile's value until the player changes it. It is private (ADR 0001).
- **`anvil.toml` and `trust.toml`.** No new keys. The lists keep their meaning for whoever writes them.
- **The environment.** `ANVIL_<ID>_<NAME>` is unchanged. For the selector it still chooses the profile for one start, without the player's layer, as under ADR 0015; `custom` applies the player's layer, or what is set aside when the layer is empty.
- **Scripts that drop a flat file** with `profile = "custom"` and write the lists get what they got: the file has no marker, so it is read as 1.28 meant it at every such start [lab: the bench script writes both and checks the log for Custom].
- **The log.** The profile line of a start keeps its beginning: "bellows: settings profile Custom (3 own choices on Automatic: 'default')".

## Considered options

- *A new file next to the old one* (`anvil/data/<id>/choices.toml`). Everything that writes `settings.toml` today would write a file Anvil no longer reads, or the old file stays an input and there are two files again.
- *One file for all plugins*, or everything in `anvil.toml`. A plugin's values are already per plugin, a mod's plugin comes and goes with its data folder, and `anvil.toml` is the file people edit by hand.
- *Move every list entry out of `anvil.toml` at the migration.* The lists stay an input in any case (point 8), so the reader gains nothing, and a player who goes back to 1.28 would lose every switch they made before the update. Entries leave only where they must: where 1.28 held them as a copy of a profile.
- *Mirror own switches into `anvil.toml`* so that 1.28 still sees them. Two places for one choice, and the reconciliation this ADR removes.
- *Keep `"custom"` as a stored choice.* Then the file could say Custom over an empty layer, or a profile over a full one, and every reader would need a rule for which to believe.
- *Keep the copy and refresh it when the profile changes*, remembering which values the player touched. The remembered set is the player's layer; the copy next to it is a second source for the same values.
- *The player's layer as differences against one named profile.* Entries are plain values, so they mean the same over any profile, and `set-aside` can be put back over whichever profile is underneath then.
- *Keep the record of moved retired settings.* It existed because a switch moved between two files. With the switch read from the file that holds the value, only the opt-in still crosses files, and its two writes are ordered so that neither needs a record (point 11).

## Consequences

- `to_custom` and the copy of a profile go from the core, and the view model and the Manager's host take the core's values instead of their own copies of the rule. Most of `retired_move.cpp` goes; what stays is the grant of point 11. `retired-moved.toml` goes after the migration read it.
- Automatic follows the mod set for every player again, also for those who changed one option under 1.28: their set becomes the few places where it differs.
- A player whose mods changed since 1.28 made their copy sees every place where that copy differs from today's profile as their own choice, since nothing says which of them they chose. "Back to Automatic" gives them the profile; Custom brings the set back.
- The texts of ADR 0015, point 16 change with the implementation to the words of `docs/ui-forge-2.md` §6.6 and §7: "changed by you", "on by Default", "Yours differs in", "Back to Automatic". "Changing any option switches to Custom." goes with the copy it described.
- design §3 (the folder layout), §5.3, §10 (the start plan's writes) and §11 (settings) change with the implementation.
- Order of work: this ADR; the reader, the values in effect and the reading of format 1, with nothing written in format 2 and a format 2 file refused by the old writers; then the writer, the migration and the removal of the move; then the texts.

## Limits

- Nothing of this is built when the ADR is accepted, and no game was started for it. The implementation tries the migration in the game on a private copy of a player's folder and reports the files before and after.
- The shapes of point 12 were read from the code of the tags and of `main`, not collected from players' folders [hypothesis: no released Anvil wrote a shape that is not in the table].
- A plugin whose files do not parse at the first start of 1.29 is migrated when they parse again. If it has a selector, no file and list entries, those entries are read as pins from the second start on (the exception of point 12 looks only at the last start).
- A player file that is not read (it does not parse, cannot be read or is newer) leaves the pins of `anvil.toml` in effect, for a plugin with a selector too (points 1 and 7, #820). Its shape is unknown then, so list entries that 1.28 held as a custom set are pins while it cannot be read; once a 1.28 file can be read they leave the pins (point 12): set aside where it names a profile, whose modules then follow the profile again, and own entries where its line is `custom`.
- Going back to 1.28 puts a plugin with a selector on its profile and loses the effect of switches made in 1.29 (point 15). The backup gives the earlier files back; nothing does that for the player.

## Amendment: a selector the plugin did not have at the last start (2026-12-03)

Point 12 reads a format 1 file of a plugin with a selector as 1.28 meant it: values and list entries without `profile = "custom"` waited for Custom, so they are set aside. That holds when the plugin had its selector at the start that last used the file. At the start where a plugin first has one it is wrong. Until then the values and the list entries were in effect, as they are for every plugin without a selector, and setting them aside turns a module the player switched off back on without any change of theirs (#773). The file does not show the difference: both cases are format 1 with values or list entries and no selector line. Bellows is the first plugin in this position: its released version has no selector and its `main` has one [code]. The maintainer accepted the rule below on 2026-12-03.

- **What tells the two apart.** `last-start.toml` has an entry in `[profiles]` for each plugin that had a selector at that start (ADR 0015, point 15; since 1.28) [code: `runtime.cpp`, `last_start.cpp`]. A plugin without an entry had none at that start. That is also so when the record is from an Anvil before 1.28, and when there is no record.
- **Point 12, the row "No selector line or a profile's id, with values or list entries (1.28)".** It applies as written when the file names a profile, or when the last start was an Anvil before 1.29 and its `[profiles]` has the plugin. For a plugin that has a selector now, no selector line in its file and no such record, the file is read as for a plugin without a selector: its values are own values and the list entries stay pins. The profile underneath is Automatic. A record of 1.29 or later does not count (narrowed with the code, #781): it comes from a start that read the same file by these rules, also when that start wrote no file (a benchmark start, a write that failed), and reading the file as 1.28's after it would set aside values that were in effect at that start.
- **Point 12, the exception** (a plugin with a selector, no file and list entries). The entries are set aside when the last start was an Anvil before 1.29 and its `[profiles]` has the plugin; otherwise they are pins.
- **The rule the tests hold the migration to** gets a second case. For a plugin whose selector is new since the last start, what the player's file and the lists said stays in effect, and where they were silent the profile underneath decides. The fixtures get such a plugin.
- **The Manager** decides the same way before its first write to a plugin's file (point 13); it reads the record of the last start already, for "At the next start" (ADR 0013, point 8).

Limits.

- A plugin that had a selector under 1.28 and did not load at the last start (disabled, skipped or failed) has no entry either. Its values without a selector line are then read as the player's own, although 1.28 held them for Custom. No released plugin has a selector yet, so this takes a development build [hypothesis: read for the team's plugins only].
- A player who installs the plugin's version with the selector while still on 1.28 loses the effect of their values at that start, before any migration, and 1.28 records the entry; the file then reads as 1.28's. A plugin avoids it by requiring, in the release that adds its selector, the Anvil that reads layers.
- A plugin that had a selector under 1.28 and whose first start of 1.29 wrote no file has its values read as the player's own from the second start on, as the exception of point 12 already reads list entries without a file. This too takes a development build.
- It is built after the loader reads layers, in a pull request of its own.
