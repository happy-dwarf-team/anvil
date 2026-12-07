# Player UI guidelines

Rules for everything a player sees from Anvil: AnvilManager.exe, the in-game overlay
(`anvil-overlay`) and the panels plugins draw in it. Both apps are Dear ImGui on the dark
style of [`src/ui/imgui_colors.hpp`](../src/ui/imgui_colors.hpp); design §15 says what each
one shows, this document says how. A pull request that changes a window, a tab, a panel or a
player-facing string follows it, and its description says which rule it departs from and why.
The design round accepted on 2026-12-03 ([ui-forge-2.md](ui-forge-2.md)) changes some of these
rules; each of its pull requests rewrites them here as it lands, and until then they stand.

The player is in the middle of a game or about to start one. Every screen answers, in this
order: what does this do to my game, is it on now, and when does my change take effect.

## 1. Words

- **A label is a name, not a sentence.** A control's label has at most about four words
  ("Allow in ironman", "Remove"). What it means goes on a second line in weak text, or once
  at the top of the section when every row means the same.
- **Short, plain and written by a person.** Short sentences in plain words, for players and
  not only for modders; contractions are fine ("doesn't", "won't"). A reason is a short quote
  under the line it explains ("Crashes when you load a save."), not a paragraph. Where a
  picture says it better, a drawn icon (§3) stands before the line instead of more words.
- **Say a policy once.** A rule that holds for a whole list ("plugins that change the game
  are kept out of ironman and multiplayer unless you allow them") is a line above the list,
  not a sentence repeated in every row.
- **Player names first, ids second.** The main label is the name from `plugin.toml` or
  `[[modules]]`. Ids (`bellows.trust`), manifest keys (`affects_gameplay`) and `anvil.toml`
  lists go in the tooltip or a details line, for authors and bug reports.
- **Point to the control, not the file.** Where an app has a switch for something, a
  message says where it is ("allow it in Plugins, Smithy"), not which `anvil.toml` list to
  edit. The log keeps the file-level wording.
- **One word per idea**, in both apps, the catalog, the website and the Workshop text:

  | Word | Means | Not |
  |---|---|---|
  | on / off | the player's switch for a plugin or a module | enabled, active, checked |
  | changes the game | `affects_gameplay = true` | gameplay plugin (in player text) |
  | its own claim | what a plugin outside the team's list declares about itself ("Its own claim: doesn't change the game") | unverified, self-declared |
  | kept out of this game | suspended by the ironman or multiplayer rule | disabled, blocked |
  | allowed in ironman / multiplayer | the player's opt-in | whitelisted, permitted |
  | at the next start | takes effect when EU4 starts again | after restart, on reload |
  | applies at once | a `restart = false` setting, taken by the running game | live, hot |
  | kept | a choice that stays while what it belongs to is off | saved, remembered |
  | skipped / failed | did not load: a check refused it / it crashed or returned an error | broken |
  | waits for you | a plugin or an update that waits for the player's approval (list entries) | pending, waits for approval |
  | update (of Anvil) | a Manager installing the Anvil it carries over an older one | upgrade, reinstall |
  | Not now | puts an offer aside; it stays reachable | Later, Skip, Dismiss |
  | the team's list | the plugin versions the Anvil team lists by folder hash ([ADR 0016](adr/0016-team-reviewed-plugin-list.md)) | whitelist, verified list, trusted list |
  | on the Anvil team's list | a listed version that is not withdrawn | verified, trusted, safe |
  | approved by the team's list | a list approval, made for the player who turned the switch on | approved from the team's list, auto-approved |
  | Approve from the team's list | the label of that switch, and only that | Trust the list, Auto-approve |
  | withdrawn | a listed version the team took off the list's approvals | revoked (the player revokes), removed, delisted |
  | kept by you | a withdrawn version the player chose to keep using | ignored, dismissed |
  | known to be harmful | a blocked hash | blacklisted, banned, malware |
  | game hooks | the places in the game's code a plugin hooks (`symbols.toml`) | game addresses, symbols, patches |

- **"Verified", "trusted" and "safe" are never in player text.** A listed version says what
  the team did ("The team read the code of this exact version."), and nothing Anvil shows
  promises that a plugin is safe: plugins run with full access to the player's PC. The
  documents, the log and the JSON of `anvil check` keep "verified source" (GLOSSARY.md).
- **Translatable as a whole.** Every string goes through `tr` / `trf` as a complete sentence
  with `{0}` placeholders; never glue translated fragments together. A count takes its
  plural form from `trn` ("1 setting", "3 settings"), never "setting(s)". Leave room for German
  (about 40 % longer than English) and for CJK line breaking: widths come from
  `CalcTextSize` of the translated text, as the overlay's "Next start" column does, and
  wrapped text goes through `text_wrapped` (`src/ui/text_wrap.hpp`), which breaks Chinese and
  Japanese between characters and a path after its separators.
- **English first.** A new or changed string is written in English in the source and nowhere
  else; other languages show it in English until `src/i18n/translations/<code>.toml` has it
  (CONTRIBUTING.md, "Texts for players and translations"). So a layout must hold the English
  words in every language, CJK fonts included.
- **Wrap, do not clip.** Text that carries meaning (a name, a description, a reason) wraps
  to the width it has. A longer explanation sits behind a "More" link or in a tooltip, never
  behind an ellipsis the player cannot open.

## 2. Layout

- **The Manager is a sidebar and a page.** Its window keeps the system's title bar, drawn in
  the Manager's own colours, and its icon. A sidebar on the left holds "Play EU4" on top,
  the game it starts, the pages a player uses (Anvil, Plugins, Catalog), the tools under
  their heading (Benchmark, Crashes, Log) and About at the bottom; the page beside it starts
  with the notices that concern every page and its title. Below about 53 font sizes of
  width the sidebar folds to a rail of icons, each named in its tooltip. The overlay keeps
  its tabs: it is a panel in the game, not a window of its own. The shell is described in
  [ui-design-system.md](ui-design-system.md), "Shell".
- **One column, one kind of content.** In a table, a state column holds the state word and
  its reason; switches have their own column, actions their own. A cell that collects a
  state, problems, an update note and a row of checkboxes is a sign the row needs columns or
  child rows.
- **Nothing jumps.** A control that depends on another one stays in place and is disabled
  with a reason in its tooltip; it is not hidden. Turning something off greys out what
  belongs to it and keeps it as it was (§5).
- **Same meaning, same place.** Checkboxes that mean the same thing line up vertically from
  row to row. Do not chain checkboxes of different meaning with `SameLine`.
- **Reveal step by step.** What a player changes often is on the first screen; what an
  author or a tester changes is one click away ("Advanced (n)"), never mixed in.
- **The window does not grow with its content.** The Manager fills its window and the
  overlay's panel keeps the size the player gave it, inside the screen. A long list or a
  long detail scrolls in its own child window (`BeginChild`), as the overlay's settings list
  does today: the list of plugins and the detail of the selected one scroll apart, a
  redraw keeps each one's scroll position, and selecting another plugin starts its detail
  at the top. Fixed lines (the "Needs a look" strip, the approvals line, the search field)
  stay above the scrolling part.
- **Where a plugin comes from is one card.** The approval prompt, the zip install dialog and
  the Plugins detail say where a plugin's code comes from and what the team's list says
  about it with the same origin card: an icon, a bold title, one weak line, and under it the
  list's reason as a short quote when there is one. Nothing else on the screen repeats it,
  and its links (the repository, the commit, the author's link) replace a separate "Open its
  repository" button. Its cases are in [ui-design-system.md](ui-design-system.md), "Origin
  card".
- **What needs the player is one strip.** A page whose items need the player's action (the
  Plugins page) opens with one "Needs a look" strip above its list, in the warning tone: a
  pill per item, its icon and name, each selecting its item, the most serious first. It
  replaces the banner "Waiting for your approval:" and any second line that names the same
  items. What the player already decided on (a withdrawn version they kept) is not in it.
- **Scrollbars are quiet.** ImGui's default bar is wide and grey on a lighter track. The
  shared style in `src/ui/` sets it once for both apps: `ScrollbarSize` about 0.75 of the
  font size, `ScrollbarRounding` at its maximum, `ScrollbarBg` transparent, the grab in the
  colour of the table borders (about `0.31, 0.31, 0.35`), lighter on hover (about `0.43,
  0.43, 0.50`) and the active blue of a frame (`FrameBgActive`) while dragged. A window does
  not set its own scrollbar style.
- **Sizes in font units.** Widths, wrap positions and modal sizes are multiples of
  `GetFontSize()` (wrap text at 30 to 40 of them), never pixels, so DPI scaling and the CJK
  fonts keep the layout. Check a change at 100 % and 150 % scaling.

## 3. State, colour and feedback

- **Colours have meanings, and only these.** Good (loads, allowed), warning (needs a look,
  kept out of this game), bad (failed, will not load), info (waits for the next start), weak
  (off, kept, secondary text). They are defined once, in `src/ui/`, and shared; a tab does
  not define its own `ImVec4`. Their values, the accent and the style of the controls are
  proposed in [ui-design-system.md](ui-design-system.md).
- **Never colour alone.** Every coloured state also has its glyph of its own shape, and every
  state but the usual "on" its word, so it reads the same to a colour-blind player and on a
  screenshot in grey. Text stays at a contrast of at least 4.5:1
  on the window background, including weak text over the game in the overlay.
- **Where a plugin comes from has six shapes**, one per meaning, drawn like the status
  glyphs: a shield with a tick (on the team's list; small and in the info colour, "approved
  by the team's list"), a shield with "!" (withdrawn), a circle with a slash (known to be
  harmful), two links of a chain (the author's link, which nobody checked), a clock (waits
  for you, or an update not on the list yet) and the triangle (no source code, needs a
  look). A shape keeps its meaning wherever it appears: the origin card, a list entry, a
  pill of the strip, a notice's row.
- **Danger is a tone of a button, not a state.** An action that takes something away or goes
  against the team's advice (Revoke, "Approve anyway", "Install anyway", "Keep it") is a
  danger button, in the bad colour's outline and text. The ember primary stays for the safe
  main action, so a dialog never shows the risky choice as the one it wants.
- **A state comes with its reason**, in player words: "kept out of this game: not allowed in
  ironman", "off with its plugin", "its author keeps it out of multiplayer".
- **One timing marker.** A switch or an opt-in always takes effect at the next start. A
  setting takes effect at once or at the next start as its `restart` says. In the overlay one
  line says once that settings apply at once, and only a setting that waits for the next start
  says so on its row; the Manager, with the game not running, marks neither. A change that waits is marked next to the control ("at the next start", and
  in the overlay "now: <value>") until the game starts; a line at the top of the tab counts
  the waiting changes and offers to undo them. A change is marked where it was made: turning
  a plugin off marks the plugin, not each of its modules again.
- **One exception: "Approve from the team's list".** That switch acts at once: it fetches
  the list and approves the listed versions that wait. So the switch has no marker of its
  own; each plugin it approved is marked "at the next start", like any approval.
- **Every action answers.** A click that writes a file, approves, removes or downloads ends
  in a visible result where the player clicked: a message, a changed row, or an error that
  says what happened, what it means for the game and what to do next.
- **Notices are for decisions.** The overlay opens a notice only when the player should do or
  know something now (safe mode, an approval waiting, a plugin kept out of an ironman game
  by opt-in). One notice per issue, closable, and not shown again in the same session once
  closed. At most three stand; the rest wait behind one line, "2 more in the Anvil panel".
  One that closes by itself shows its time left as a bar and in words, and stops it under the
  pointer. Closing one loses nothing: the panel's Notices tab keeps every notice of the
  start.

## 4. Interaction

- **Confirm only what is hard to undo, a matter of trust, or more than the player clicked**:
  removing a plugin, uninstalling, approving native code from a mod, turning on a chain of
  dependencies, resetting more than one value. The question lists what will change. The confirm button names the action ("Remove",
  "Approve"), never "OK" or "Yes".
- **Dialog buttons sit at the right, Cancel first**: [Cancel] [Approve], the action last, in
  every dialog of both apps.
- **When the team advises against an action**, the dialog says so on its origin card,
  Cancel becomes the primary button and the action is a danger button named "… anyway"
  ("Approve anyway", "Install anyway"). Nothing else adds a step, except where a checkbox on
  the card must be ticked first (a plugin known to be harmful).
- **One click, one thing.** A control changes one plugin, module or setting. There is no
  switch for a whole group of modules: a group header folds and counts ("7 of 8 on"), it does
  not turn anything on or off.
- **"..." means another step.** A button whose label ends in "..." opens a dialog or a
  confirmation; one without it acts at once.
- **Tooltips add, they do not hold.** Anything the player needs to decide is visible without
  hovering. Tooltips carry ids, paths, authors and longer explanations. A fact chip may
  explain itself in a tooltip ("Changes the game": "Kept out of ironman and multiplayer
  unless you allow it there.") when the rule it explains is said visibly on the Plugins
  page, so the tooltip still adds and does not hold.
- **Keyboard.** The Manager keeps ImGui's keyboard navigation on: every control is reachable
  with Tab and the arrows and acts on Enter or Space. The overlay takes the keyboard only
  while one of its text fields is active, and never steals focus from the game.
- **The overlay serves the game.** It does not pause the game, does not open itself at start
  except for a notice from §3, keeps its windows inside the screen and remembers where the
  player put them.

## 5. Plugins, modules and settings

One model, drawn the same way in the Manager's and the overlay's Plugins tab. The shared
view model lives in `src/ui/` (ADR 0013), so the two apps cannot drift. The prototype that
settled it is variant B5 of `tools/manager/prototype/module-switches.html` on the branch
`prototype/module-switches` (throwaway, never merged).

### The tree

- **Plugin, then its modules, then their settings, in one place.** There is no separate
  Settings tab: a plugin's general settings (no `module`) sit under the plugin, a module's
  settings under the module. The files stay apart (`anvil.toml` for switches and opt-ins,
  `anvil/data/<id>/settings.toml` for values); the player does not need to know that.
- **List and detail.** The left list holds the player's plugins, then "From mods", then
  "Comes with Anvil" (folded unless one of them is selected). A section header is its name
  and a count, plus "▲ 2" and "✕ 1" when entries in it need attention; the entries say why.
  The detail shows the selected plugin.
- **A list entry is two lines, always.** The first: a status glyph in its own column (✓ on,
  ○ off, ▲ needs attention, ✕ cannot load, or a shape of §3), the name, and a dot when
  something waits for the next start. The second: one phrase, the exception if there is one
  ("off: needs Mei", "waits for you", "update 1.1.0 waits for you", "withdrawn · crashes the
  game", "kept out of ironman"), else a summary ("20 of 25 modules on · 2 changed",
  "4 settings", "changes the game"). The version
  is in the detail and in its tooltip. While searching, a third line says where the match
  was found. A plugin that does not load is greyed.
- **Usual states are not repeated.** "On" and "on in this game" are what the glyph says; the
  words are kept for exceptions, on the list's second line and on a module's row. The overlay
  says once, above its list, "As in this game · ● waits for the next start".
- **Module groups** (`group` in `[[modules]]`) are subheadings in the order of their first
  module: a fold arrow, the name and "n of m on". A plugin with more than 12 modules starts
  with its groups folded. A group header has no switch.

### Find and filter

- **A search field above the list**, with a visible label "Find" (a placeholder alone
  disappears as the player types). It looks in plugin names and ids, module names, setting
  labels and descriptions, ignoring case. `Ctrl+F` in the Manager puts the cursor in it;
  `Esc` in the field clears it. The overlay has the same field and takes the keyboard only
  while it is active (§4).
- **A match says where it was found.** A plugin found by its name shows as usual; one found
  inside shows "found in module: Frame pacing at speed 5" or "found in setting: …" under its
  entry. The matching text is highlighted in the list and the detail, the matching
  module's row is marked, and folded groups and settings that hold a match open.
- **Filters are chips under the field**: Needs attention, Changes the game, Changed
  settings, Waits for the next start, Off. Each toggles, shows how many plugins it holds, and
  is shown only while it holds one or is on. Chips combine with each other and with the
  search: a plugin shows when it passes all of them. The chips wrap onto a second line
  rather than being clipped.
- **While searching or filtering**, the list shows only what matches, sections without a
  match are hidden and the others say "n found", and a line under the chips counts "x of y
  plugins" with a Clear button. With nothing found, the list says so in words ("No plugin
  matches “zzz” with these filters."), says where the search looks, and offers "Clear the
  search and filters".
- **Searching never changes the selection** or a choice; the detail of a plugin hidden by
  the search stays open until the player selects another. The search and the chips stay
  while the app is open and start empty at the next start.

### Switches and opt-ins

- **A toggle or a checkbox.** What acts at once is a toggle: a plugin, a module, a yes/no
  setting. A choice the player confirms later with a button (in a dialog, "Remove my data
  too") stays a checkbox, and so does a view option in a dense line ("Panels:", "Follow").
- **The plugin's own switch is a toggle in the detail's header**, at its right edge, with
  its state as a word ("On", "Off"). It decides about every module, so it is bigger than
  theirs. Reset and Remove sit before it, behind a separator. It keeps its place from
  plugin to plugin and when clicked, and stays in sight while the modules scroll. On a
  pane too narrow for them all, the switch takes a line of its own under the buttons (and
  the buttons one each when they do not fit side by side), still at the right edge;
  nothing is drawn over another.
- **A module is one row**: its name, then in weak words what its switch does not say (its
  settings, "1 changed" in the info colour, "changes the game" and its kept opt-ins
  ("allowed in multiplayer") while it is off, and in the overlay what this game does with
  it), a chevron, and its small toggle with its word,
  lined up under the plugin's toggle. A hairline parts the rows. A click anywhere on the row
  opens what it does, where it runs and its settings; a module whose settings were changed
  starts open. On a narrow pane the facts end in "…" (the tooltip has them all), and the
  toggle keeps its place and drops its word before it leaves the row.
- **A module that changes the game** has one choice of where it runs, in its open part, as
  a segmented control without Off (its toggle turns it off): Normal games, + Ironman,
  + Multiplayer, Everywhere. It shows while the module is on. **A plugin without
  modules that changes the game** has the same control under its header; while it is off
  the control keeps showing the choice, greyed. A choice its
  author does not offer is disabled with "its author keeps it out of ironman" in its
  tooltip. The line under it says the choice in a sentence and names each kept-out mode
  once, as the player's choice or as its author's ("Runs in normal games. Kept out of
  multiplayer unless you allow it. Its author keeps it out of ironman.").
- One line above the modules explains the rule once: plugins and modules that change the
  game are kept out of ironman and multiplayer games unless you allow them; in multiplayer
  the players compare the overlay's hash of the ones that act.

### Off means kept

- **A module that is off** keeps its settings: they fold into "Settings (n), kept while it
  is off" and open greyed. Its opt-ins stay as they were, and its row names them
  ("allowed in ironman"), so its toggle never turns on what the player cannot see.
- **A plugin that is off** greys its modules and keeps showing each module's own switch,
  opt-ins and settings, so the player sees what comes back when the plugin is turned on. A
  line says so once: "The plugin is off, so none of its modules load. Each module keeps its
  switch and its settings." The modules' toggles are disabled, not turned off.
### Dependencies

- **A plugin others need** says so next to its switch: "Needed by Anvil Map. Turning it off
  stops it too; it keeps its own switch." Turning it off asks nothing: it is one click to
  undo, and the dependents show at once, greyed, why they do not load.
- **A plugin whose dependency does not load** says through what, with a way out: "Needs Mei
  (through Anvil Map), which is off, so it does not load. [Turn on Mei and Anvil Map...]".
  Its modules are greyed and kept, as under a plugin that is off.
- **Turning on a plugin whose dependencies are off asks first** and names the whole chain,
  dependencies first, each with what needs it; the button says how many plugins it turns on
  ("Turn on 3 plugins").
- **The overlay cannot turn off itself or what it needs.** Those switches are disabled in
  the overlay with "The overlay needs it. Turn it off in Anvil Manager."

### Plugins from mods

- There is no Mods tab: plugins from mods are a section of the Plugins list, with a warning
  line above the list when the playset cannot be read. The section's header shows the state
  of the switch "Approve from the team's list" (on, with the shield, or off) and opens the
  section's own page in the detail pane, in both apps: the playset's count, the switch with
  its "(?)" and its description, the line that says which copy of the team's list is in use,
  and what an approval covers.
- **The switch lives only there.** It is not in the approval prompt, not in Settings and not
  asked at the first start.
- **What needs the player shows from anywhere.** In the Manager the sidebar's Plugins entry
  carries one number, the plugins in the "Needs a look" strip (§2), in the bad colour when
  one is withdrawn for a security problem or known to be harmful and in the warning colour
  otherwise; its tooltip counts both kinds. In the overlay the Plugins tab's label says
  "2 need a look". The strip's pills hold the version that waits ("Trade Tweaks 1.1.0") and
  run from the most serious: known to be harmful, withdrawn for a security problem, other
  withdrawn versions not kept, then plugins that wait. The list entry of an update says
  "update 1.1.0 waits for you" and the detail which version runs until then.
- A plugin that cannot load (invalid, a conflict between mods, a local plugin with its id
  loads instead) is an entry with "cannot load" and the reason and the way out in its detail.
- **The approval prompt and the zip install dialog decide on a few facts.** The name and
  version (an update as "2.3.0 → 2.4.0"), "by {authors} · from the mod {mod}", the origin card
  (§2), fact chips ("Changes the game" or "Doesn't change the game", the number of modules
  and of game hooks) and one quiet footer line with a PC icon, "Plugins run inside the game
  with full access to your PC.", which replaces the native-code banner. Whether it changes
  the game is a fact only where the team stands behind it, a version on the team's list or a
  plugin that comes with Anvil; for any other plugin, a withdrawn or known-harmful version
  included, the chip says whose statement it is: "Its own claim: changes the game" or "Its
  own claim: doesn't change the game", whose tooltip says that nobody checked it and that
  Anvil doesn't keep such a plugin out of ironman and multiplayer. The ID, the mod with
  its Workshop item and the full folder hash fold into "Details". The plugin's description
  and its modules are in the Plugins detail, not in the prompt. The buttons follow §4.
- An update waiting for approval shows the same above the plugin's normal controls, with
  which version runs until then. An approved plugin has the text button "Revoke approval...";
  a withdrawn or known-harmful one has "Revoke..." as a danger button, and a withdrawn one
  "Keep using it" next to it ("Keep using it..." when it confirms), with "Anvil never revokes
  a plugin by itself."
- **Two places invite to the opt-in, and only these**: a line under the strip when listed
  versions wait and the switch is off ("… are on the Anvil team's list. Let Anvil approve
  listed versions for you, now and later? Turn it on..."), and the result of an approval of
  a listed version while the switch is off ("Next time, skip this?"). Both open the
  turn-on confirmation, which always asks. The second shows only right after the player's
  decision, so it needs no "don't ask again"; the prompt itself carries no hint.
- Approving and revoking take effect at the next start and are marked like any other change.
  A plugin from a mod has no Remove: the player disables its mod in the launcher.

### Settings

- **A module that is on shows its settings at once**, under it. Settings marked advanced
  (author and lab options) fold into "Advanced (n)".
- **Each setting** shows its label, a "(?)" with its description and its default, and
  "applies at once" or "next start".
- **A changed value says so in words**: "changed", "default: 100" and Reset next to it. Reset
  of one value acts at once, with no question.
- **Reset of more than one value confirms**: "Reset settings (n)..." on a module and "Reset to
  defaults..." on a plugin list every change, old value to new, before they act. A plugin's
  reset covers its settings, its modules' switches and its opt-ins; never the plugin's own
  switch or an approval. The list entry counts changed settings ("2 changed").

### In the game

- **The overlay edits what the Manager edits**: switches, opt-ins, approvals and settings.
  Only one app writes at a time: while EU4 runs, the Manager is read-only and says so, and
  the overlay writes through `anvil.control`. Both mark what waits for the next start against
  the core's record of the last start (ADR 0013), so the count and Undo work in both.
- **The overlay shows two states**: the state of this game ("on in this game", "kept out of
  this game: not allowed in ironman", "off with its plugin in this game") and, next to it,
  what waits for the next start. A line at the top names the kind of game and the
  multiplayer code of what changes the game and acts; outside a game (the menu, the
  multiplayer lobby) it shows the code a multiplayer game started now would have, so
  players compare it before they start. Where the code is shown to be compared (the
  multiplayer notice), it says what it covers (Anvil's version, and the files and settings
  of what changes the game and acts) and what it cannot prove (a plugin that says it
  doesn't change the game is not in it, and a plugin can do more than it says), design §13.
- **Settings that count for the game are locked in a multiplayer game**, from its start to
  its end, disabled with "locked in a multiplayer game". In the lobby they can still change.
- The overlay's approval confirmation has the same content as the Manager's prompt (card,
  chips, footer, Details); the modules are in the Plugins tab's detail, with the same words
  and tags.

## 6. For plugin authors

How a plugin's manifest makes this UI work. `anvil check` enforces what it can.

- **A feature the player turns on separately is a module**, not a bool or an "off / on"
  setting. The module's switch is the only switch: no setting repeats it, and no setting
  repeats an opt-in (a "game calls in ironman" setting is a module with its own
  `allow_ironman`). What a module needs
  beyond on or off (a budget, an interval, a scope) is a setting with `module = "<id>"`.
- **Lab and author tools belong together.** Timing profiles, self-checks and debug output go
  into one module, off by default (for example "Diagnostics"), with its options as advanced
  settings. A player's module then has nothing a player should not touch.
- **Do not merge what a player may need to turn off alone.** The first advice for a crash or
  a wrong result is "turn X off"; keep X its own module and use groups for order.
- **Names and descriptions.** A module's name has two to four words. Its description is one
  sentence of what the player gets, about 100 characters at most, without the group's name
  ("Simulation: ...") and without how it is built; the details go into the README. The same
  holds for settings' labels and descriptions.
- **Safe defaults and live settings.** A module that may surprise a player is off by
  default. Prefer `restart = false` where the plugin can take a new value at once.
- **Stable names.** Module ids and setting names are what players' files hold; renaming one
  loses the player's choice. A setting a module replaces is listed under `[retired.<name>]`
  (ADR 0013), so the core turns the module off for a player who had the setting off. When
  several retired settings name one module and a player's values disagree, off wins.
- **Settings that change the result** of a module or plugin that changes the game count
  for the multiplayer code and are locked in a multiplayer game (ADR 0013). Mark the others
  `affects_gameplay = false` (keys, logging, drawing), so the player can still change them.
- **Translations** cover module names and descriptions, setting labels, descriptions,
  groups and enum options (design §5.4).

## 7. Checklist for a pull request

- [ ] Labels are short names; explanations are said once; ids are in tooltips.
- [ ] The words match the table in §1; player text never says "verified", "trusted" or
      "safe"; text wraps, nothing meaningful is clipped.
- [ ] Dialog buttons sit at the right with Cancel first; an action the team advises against
      is a danger "… anyway" with Cancel as the primary.
- [ ] No state is shown by colour alone; colours come from the shared definitions; every
      state has its reason.
- [ ] Dependent controls are disabled with a reason, not hidden; what is off is kept and
      greyed; the layout does not jump.
- [ ] Every control changes one thing; no group switches.
- [ ] Long lists scroll inside the window with the shared scrollbar style; the plugin list
      keeps its search field and filters above it.
- [ ] Choices that wait for the next start are marked where they were made.
- [ ] The Manager and the overlay draw the change from the same view model.
- [ ] Dependencies: what stops with a plugin is named; turning on a chain asks first.
- [ ] Changed settings show their default; a reset of more than one value confirms.
- [ ] Screenshots before and after, in English, German and one CJK language (a text not yet
      translated shows in English there), at 100 % and 150 % scaling, from the screenshot mode (`AnvilManager.exe --screenshot`, ADR 0013).
      CI keeps the Manager's as the artefact `anvil-manager-screenshots-<sha>`, drawn from
      the folder `tools/manager/screenshots/fixture.py` lays out, one set in a narrow
      window (`--width 820`) for the sidebar's rail, and Overview's dialogs
      (`--tab Overview --dialog install|uninstall`). The approval prompt opens with
      `--tab Plugins --select sieges --dialog approve`, the zip install dialog with
      `--dialog zip:<out>/zips/army-colors-2.1.0.zip`, a catalog plugin's download prompt (or its
      refusal of a withdrawn pin) with `--dialog download:<id>`, the write gate's refusal
      with `--dialog not-now:reading|elevating|running|series`, and `--origin <case>` gives them and
      the selected plugin's detail a case of the origin card until the team's list exists.
      `fixture.py <build> <out> --held held|overruled|lifted` lays out the folder with a hold on
      Siege overview (ADR 0016 A2), its overrule, or the approval a lifted hold leaves; on it
      `--dialog load-anyway` opens the overrule's dialog and `--dialog mark-cleared` draws the
      banner of a hold the team took back.
      `--team-list <file>` (more than once, in order) hands a copy of the team's list over as a
      fetch would, so the warnings come from the fixture's real folder hashes (`anvil check
      --game <out>/game --format json` prints them); a copy with a newer `schema` is refused
      as a fetch is and shows the "needs a newer Anvil" line. The overlay's are taken in
      the game until its test host exists.
