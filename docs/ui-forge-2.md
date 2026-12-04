# Forge 2: the second design round of the Manager and the overlay

Status: **accepted** by the maintainer on 2026-12-03, after two rounds on a prototype. Nothing
of it is built. Until its pull requests land, [ui-design-system.md](ui-design-system.md) and
[ui-guidelines.md](ui-guidelines.md) describe what ships and stay the rules for every other
pull request.

This document says what was decided (§1), why (§2), what each part becomes (§3 to §7), what it
needs beyond drawing (§8), where that goes in the code (§9), an order to build it in (§10), which
standing rules it changes (§11) and what is still open (§12). A pull request that builds a part
moves that part's rules into the two standing documents and removes them from here.

The prototype's sources are in [ui-prototype/forge-2/](ui-prototype/forge-2/README.md).
`forge.css` there is the source of every colour and measure, and each board's file is the source
of its layout and its English strings. This document names the board of each view and repeats
only what a decision needs.

## 1. Decided

1. **Colours.** The same warm graphite and ember, with a wider ramp of surfaces and lighter
   secondary text (§3).
2. **Type.** A scale of four sizes in place of one size and a title. Body text grows from an em
   of 12.8 px to 14.3 px (§4).
3. **Three weights of button.** Solid ember for the one action a screen wants (Play EU4, a
   dialog's confirm). Tonal, an ember outline on an ember tint, for a page's main action. Plain
   for the rest. Danger and text buttons stay. A screen shows one solid button: Play EU4 turns
   plain while its page holds a more urgent solid action (the Anvil update).
4. **A control and a fact have different shapes.** A filter chip is a pill with an outline, a
   tag is a small filled rectangle without one, and a pill of the "Needs a look" strip selects
   its plugin. Today all three are outlined rectangles.
5. **Icons.** Drawn stroke icons of one weight in the sidebar, the list, tabs, buttons and rows.
   A banner, a notice and an action row start with their icon in a tinted square. The shapes of
   ui-guidelines §3 keep their meanings.
6. **The Anvil page becomes Overview.** It answers "can I play?" in its headline, then shows
   what needs a look, what happened since last time, what the next start loads, and the
   installation (§6.3).
7. **One strip and one line above the Plugins list**, where four banners can stand today. The
   lines about the next start move to Overview (§6.5).
8. **The Anvil update is a card on Overview**, in the first screen of a new Manager: what is
   new, what the update does and keeps, one button, steps with progress, and the result (§6.4).
9. **A plugin with more than six modules has two parts**, About and Modules, and its modules
   get a view of their own: a profile card, filters, groups that start folded, rows of two
   lines with facts as tags, settings under their module, and dependencies said in words (§6.6).
10. **The overlay draws that same view**, with the game's rules: a switch, a profile change and
    an ordinary setting wait for the next start and are counted in a footer; a setting that
    applies at once does (§6.9).
11. **Notices**: at most three stacked, a bar that shows the time left, a Notices tab that keeps
    what closed, status lines as one quiet line at the bottom, and a menu badge that says its
    state in words (§6.10).
12. **The title bar stays the system's** (the decision of 2026-11-14, shell B1). Its colour
    becomes the sidebar's, the border and the title follow the window's activity, and the title
    and the taskbar button show work in progress (§6.1).
13. **A dialog dims the page, not the title bar**, and has one solid button (§6.8).
14. **Words.** The words and rules of Anvil 1.29 for the team's list stay as they are. The new
    strings are in §7.

Not part of this round, and not to be built from it: a Manager that downloads a newer Manager
(the update card covers only what a Manager the player already downloaded does), a split of the
benchmark, and keyboard navigation or a new layout for the overlay. The prototype's idea of a
helper that finds the module behind a problem by halving the modules that are on is only an
idea.

## 2. What the review found

Read from the CI screenshots of `main` before the release of 1.29 and from the code.

| Found | Change |
|---|---|
| ImGui's 17 px is the height of the whole face. Segoe UI's is 1.33 of its em, so text has an em of 12.8 px, the title (1.18×) 15 px, and a row's second line the size of its first. Colour alone carries the hierarchy. | The scale of §4. |
| The longest explanations are in the darkest text colour (dim: 4.3 to 5.2:1). A panel differs from the window by 1.05:1 and a line by 1.3:1, so panels read as one plane. Measured in the review: dim on a selected row 3.8:1, a disabled label 3.2:1, a disabled primary button 2.1:1. | The ramp of §3: dim passes 4.5:1 on every surface, panels and lines separate. |
| A page with a main action shows two solid ember buttons (Play EU4 and its own). A plugin that waits for approval shows a large switch that is on, next to the line that says it does not load. The Anvil page is nearly empty and does not say whether the player can play. | Decisions 3 and 6; a plugin that waits has no switch until it is approved. |
| A filter, a pill of the strip, a tag and a fact chip are the same outlined rectangle. The filters take three lines. A setting's row holds a switch, a label, "(?)", a state and Reset on one line, cut in a narrow window. | Decision 4; one row for the search and the chips; a setting's row of §6.6. |
| A banner speaks of `anvil.toml`, not of what the player will see. In "From mods (2) ▲1 ✕1 off ›" nothing says that "off" is the team's list switch. Crash dates are ISO stamps with seconds. A plugin's own "Doesn't change the game" reads as a checked fact, also for a plugin that is not on the team's list. | "Team's list: off" on the header, dates in words ("Yesterday, 21:14"), and "its own claim: ..." for a plugin outside the list. |
| Up to four banners stand above the Plugins list (the Steam folder, "The next start first...", "Needs a look", the list's offer): about 290 px of a 1040 × 900 window, all alike, one of them a decision. | Decision 7. |
| Notices are 440 px windows stacked without a limit, closed with the letter "x". Those without a decision close after a time nothing shows, and are gone. Status lines (ironman, multiplayer) look like decisions. The menu badge shows its state by a glyph. | Decision 11. |
| Bellows 2.2.0 has 38 modules in 5 groups. A module is one line; what it does and its settings show only when the row is opened. Nothing shows what the player changed and what the profile did, or what depends on what. | Decision 9. |
| A new Manager with an older Anvil in the game folder looks as always. A banner on the Anvil page says so, and its button opens a dialog with a tree of file writes. | Decision 8. |

## 3. Colours

`forge.css`, first rule. The constants are those of `src/ui/imgui_colors.hpp`.

| Token | Constant | Today | Forge 2 |
|---|---|---|---|
| `bg0` | `kBackground` | `#0d0c0b` | `#0b0a09` |
| `window` | `kWindow` | `#121110` | `#121110` |
| `panel` | `kPanel` | `#181716` | `#211f1c` |
| `raised` | `kRaised` | `#1f1d1b` | `#2b2824` |
| `frame` | `kFrame` | `#242220` | `#34302b` |
| `frame_hovered` | `kFrameHovered` | `#2e2b28` | `#3e3934` |
| `line` | `kLine` | `#2c2926` | `#3d3833` |
| `border` | `kBorder` | `#4a4540` | `#625c54` |
| `control_outline` | `kControlOutline` | `#756f66` | `#8a8379` |
| `text` | `kText` | `#ece8e1` | `#ece8e1` |
| `text_weak` | `kTextWeak` | `#a39e96` | `#b6b1a8` |
| `text_dim` | `kTextDim` | `#8a857e` | `#a19b92` |
| `ember`, `ember_hovered`, `on_ember` | `kEmber`, `kEmberHovered`, `kOnEmber` | `#e8853d`, `#f09a57`, `#1a1209` | unchanged |
| `tonal` | new | | `#f6b98a`: the text of a tonal button and of a selected chip, segment or pill |
| `sel` | new | | ember at 14 %: the fill of a selected row, chip, segment and nav entry |
| `tint` | new | | ember at 12 %: the fill of a tonal button and of the "changed by you" tag |
| `good`, `warn` | `kGood`, `kWarn` | `#6cc48a`, `#e5c04b` | unchanged |
| `bad` | `kBad` | `#ef6a5e` | `#f0776b` |
| `info` | `kInfo` | `#7aa7e0` | `#8ab4ea` |

What the ramp gives, as contrast ratios today → Forge 2:

- panel on window 1.05 → 1.15, raised on panel 1.07 → 1.12, line on window 1.30 → 1.63, border
  on window 1.99 → 2.85, control outline on window 3.79 → 5.03.
- weak text on window, panel, raised, frame: 7.1, 6.7, 6.3, 6.0 → 8.8, 7.7, 6.9, 6.1.
- dim text on the same four: 5.2, 4.9, 4.6, 4.3 → 6.8, 6.0, 5.3, 4.8.
- on panel: tonal 9.6, ember 6.2, good 7.8, warn 9.4, bad 5.9, info 7.7; `on_ember` on ember 6.9.

A tone tints what it marks: a tag and an icon square fill with their tone at 12 to 15 % alpha, a
banner takes a 1 px border of its tone at 35 to 45 % alpha, and a counter that needs the eye is
filled with the tone and written in a dark text of its own (`.count` in `forge.css`).

The prototype has no value for `kFrameActive`, `kBorderHovered`, `kEmberActive` and the literals
inside `use_anvil_style()` (the scrollbar grab, the selected checkbox, the three button fills).
Choose them on the new ramp when building, and add them to the table of ui-design-system.

## 4. Type

ImGui's font size is the height of the face, 1.33 of the em for Segoe UI, so the table gives
both: the size to load, then the em a designer would name.

| Role | Today | Forge 2 | Used for |
|---|---|---|---|
| Page title | Semibold 20 px (em 15) | Semibold 29 px (em 22) | a page's title, a plugin's name in its detail, a card's headline (`.t1`) |
| Heading | none | Semibold 21 px (em 16) | titles of cards and sections (`.t2`) |
| Body | 17 px (em 12.8) | 19 px (em 14.3) | text, labels, controls |
| Body, strong | the title font | Semibold 19 px | the name on a row, a title inside a banner (`.b`) |
| Meta | none (body) | 16 px (em 12) | second lines, descriptions on rows, tags, counts, hints (`.meta`, `.d`, `.tag`) |
| Mono | Consolas 15 px | Consolas 16 px (em 13.5) | logs, crash reports, file lists |

- The stylesheet has two in-between sizes: 13 px for section labels and small buttons, and 11 px
  for the list's group labels. Draw the first as body and the second as meta, so the scale stays
  at four sizes. This rounding is not in the prototype.
- The Manager still multiplies every size by the display scale and the overlay by its `scale`
  setting; the CJK fonts stay merged at 1.12 of each size.
- A paragraph in the prototype has a line height of 1.45. ImGui's line is the face's height, so
  wrapped text comes out tighter than drawn: look at descriptions and banners when building.
- A length of N px in `forge.css` is N/19 of `GetFontSize()` (ui-guidelines §2, sizes in font
  units). The sidebar's 228 px is 12 font sizes (11.8 today). The rail below 1000 px is today's
  53 font sizes, unchanged. Below 860 px, 45 font sizes, the Plugins page shows one pane (§6.2).
- Everything measured in font sizes grows by 12 %, so today's default window of 1040 × 720 px
  opens on the edge of the rail. The boards are drawn at 1280 × 840 px: make that the default
  size at 100 %. The minimum of 720 × 480 px is not drawn (the narrow boards are 760 px wide).

## 5. Components

Classes are those of `forge.css`; `Foundations.dc.html` shows each on one sheet.

| Component | Today | Forge 2 |
|---|---|---|
| Button (`.btn`) | `primary_button`, a plain button, `danger_button`, `text_button`; frame rounding 4 | 32 px high, radius 6, 1 px `border` on `frame`. `.solid` ember; `.tonal` `tint` with an ember border and `tonal` text; `.danger` a `bad` outline and text; `.ghost` no frame, weak text; `.sm` 28 px. Disabled: `raised`, a `line` border, dim text |
| Filter chip (`.chip`) | `chip`, an outlined rectangle | A pill 30 px high with a `control_outline` border and its count. On: `sel`, an ember border, `tonal` text |
| Tag (`.tag`) | `tag`, an outlined rectangle | 22 px high, radius 4, no border, a 7 % white fill and weak text; a tone fills and colours it; `.em` is the ember "changed by you" |
| Pill of the strip (`.pill`) | an `InvisibleButton` in the banner | A pill 28 px high (24 px in the list's group header), with its icon, the name and a weak word ("waits", "withdrawn", "harmful") |
| Counter (`.count`) | a number in the label | A pill 20 px high; filled with its tone when it needs the eye |
| Banner (`.ban`) | `begin_banner`: `raised` with a 3 px bar on the left | `raised`, radius 10, a 1 px border of its tone, the icon in a square, a bold title and a weak line, actions at the right |
| Icon square (`.bi`) | none | 32 px, radius 8, a tint of its tone; 48 px with radius 12 on a headline |
| Card and pane (`.card`, `.pane`) | `begin_card` | `panel`, a 1 px `line` border, radius 10, 16 px of padding |
| Section label (`.sec`) | `SeparatorText` | Weak semibold text with a hairline to the right edge |
| Toggle (`.tog`) | `toggle` | 38 × 22 px (46 × 26 px for a plugin), with its word. Off: a `window` fill and a `control_outline` border. On: ember with a dark knob |
| Checkbox (`.box`) | `checkbox` | 18 px, radius 4, a 1.5 px outline; ticked: ember with a dark tick |
| Segmented control (`.seg`) | `segmented` | Segments 26 px high in a 2 px inset on `window`. On: `sel`, an ember inner line, `tonal` semibold text |
| Tabs of a detail | none | A segmented control with a count on a segment ("Modules 31 of 38") |
| Tabs of the overlay's panel (`.tab`) | ImGui's tab bar | 40 px high with an icon and a counter; the chosen one is bold over a 2 px ember line |
| Text field (`.inp`) | `InputText` | 32 px high on `window` with a `border`, a leading icon, an ember border while focused |
| Number field (`.numf`) | `InputScalar` in the Manager, a slider or a field in the overlay | Less and More buttons of 28 px around the value with its unit, at least 84 px wide: "2048 MB", "100 ms". It moves by the setting's `step` |
| List row (`.lrow`) | `list_row` | Two lines, the status icon in its own column, the state word at the right in meta. Selected: `sel` and a 3 px ember bar at the left |
| Nav entry (`.nav`) | `nav_item` | 36 px high, radius 7; selected as a list row. In the rail the icon alone, its counter in the corner |
| Module group (`.mgrp`, `.mghd`) | a `TreeNodeEx` line | A `raised` box of radius 10. Its header is 44 px high: a chevron, the name, a description in meta, "12 of 13 on" |
| Module row (`.mrow2`) | one line that opens | The name with its tags, one sentence, the toggle with its word; then a note, then its settings. A hairline between rows |
| Settings of a module (`.sets`, `.srow`) | rows under an opened module | A `panel` box inside the row; a setting is its label and tags, its description in meta, and its control at the right |
| Checkbox block (`.fold`, `.ckg`) | one row per setting | A folding block with a title, a note and "3 of 32 on", over a grid of checkboxes in columns of at least 230 px |
| Progress and steps (`.prog`, `.steps`) | none | A 6 px ember bar; under it the steps, each done (a tick, weak), running (bold, a turning icon) or waiting (dim) |
| Dialog (`.scrim`, `.dlg`) | `begin_dialog`, `dialog_row` | 520 px wide on `panel` with a `border`, radius 12, over the page dimmed to 66 %. The title bar is not dimmed |
| Notice (`.toast`) | a 440 px window | 400 px wide, radius 10, the icon in a square, and at the bottom a 3 px bar for the time left |
| Status line (`.snack`), menu badge (`.badge`) | a notice window; a glyph and a number | A pill 40 px high at the bottom of the screen; a pill 36 px high with an icon and words |

Rounding is no longer one number: 4 for a tag and a checkbox, 6 for a button and a field, 7 for
a row, 10 for a pane, a banner and a notice, 12 for a dialog, and a full pill for chips. The
focus ring is a 2 px ember outline, 2 px away from the control.

## 6. Views

### 6.1 The window and its title bar

Board `Window`. The title bar stays the system's, coloured through `DwmSetWindowAttribute`.

| | Today | Forge 2 |
|---|---|---|
| 35, caption | `window` | `bg0`, the sidebar's colour, so the title bar and the sidebar make one frame around the page |
| 34, border | `line`, always | `border` while the window is active, `line` while it is not |
| 36, caption text | `text`, always | `text` while the window is active, `text_dim` while it is not |
| 20 dark mode, 33 round corners | on | unchanged |
| Window title | "Anvil Manager" | The running work first: "Updating Anvil - Anvil Manager" |
| Taskbar button | the icon | Progress of an install and of a benchmark series (`ITaskbarList3`) |

The two attributes that follow activity are set again on `WM_NCACTIVATE`. Unchanged: the window
style, the anvil icon in the bar, on the taskbar and in Alt+Tab, the class background in the
window colour, and no title bar drawn by the app. On Windows 10 only attribute 20 works, so the
bar keeps the system's dark colour there. The CI screenshots are taken without a caption
(`WS_POPUP`), so the title bar needs a screenshot from a real window.

### 6.2 The shell

Board `Main`; narrow in `ManagerNarrow` and `ManagerNarrowDetail`.

- The sidebar: Play EU4, one state line under it ("4 plugins need a look"), then three groups
  of entries parted by a gap and no heading: Overview, Plugins, Catalog; Crashes, Benchmark,
  Log; About. Crashes now stands before Benchmark. An entry carries a counter when something in
  it waits (Plugins 4, Catalog 1, Crashes 1, and Overview 1 while an update is ready).
- The foot of the sidebar names the game and the installed Anvil: "EU4 1.37.5, Steam" and
  "Anvil 1.28.0 · update ready". The game's "Change..." is on Overview (§6.3).
- Play EU4 is solid. It is plain while the update card is ready, blocked or running, and its
  label is "EU4 is running" while the game runs.
- Below 53 font sizes the sidebar is today's rail. New below 45 font sizes: the Plugins page
  shows one pane, the list or the detail, and the detail starts with a "‹ All plugins" button.
- A page's padding is 20 × 24 px, 16 px in the single pane.

### 6.3 Overview

Board `Main` with `start-page="start"`. It replaces the Anvil page; its content moves here.

1. **Headline**: the state's icon in a 48 px square, the title ("Ready to play", "Ready, with 4
   things to look at", "EU4 is running") and one line ("Anvil 1.29.0 is installed for EU4 1.37.5
   (Steam). 12 plugins load at the next start.").
2. **The update card**, when there is an update (§6.4).
3. **Three counts**: "12 plugins load", "1 changes the game", "4 need a look".
4. **Needs a look**: one row per item with its icon, a bold title ("Trade Fix 1.3.0 was
   withdrawn"), a weak line that says what it means and what still happens ("The Anvil team
   pulled it: it crashes the game. It still loads until you disable it.") and one button
   ("Review"). After "Not now" the update is the first row here.
5. **Since last time**: the last crash ("The game crashed last time", "Yesterday at 21:14, in the
   game itself."), a plugin update in the catalog, a newer Anvil. Each row has one button.
6. **At the next start**: how many plugins load and how many of them are part of Anvil, which
   change the game, which wait for approval, whether the team's list approves for the player,
   and the steps Anvil takes first ("First, Anvil makes the approved copy of ..."). These are
   the lines that stand above the Plugins list today. Under them: "In multiplayer every player
   needs the same plugins that change the game." and "Open Plugins".
7. **Installation**: Game with "Change...", Folder, Anvil, Loader, Team's list; then
   "Repair...", "Open the folder" and, quiet and at the right, "Uninstall...".

### 6.4 The Anvil update

Boards `ManagerUpdate`, `ManagerUpdateRun`, `ManagerUpdateDone`, `ManagerUpdateBlocked`,
`ManagerUpdateNewer`. The card stands under the headline when the Anvil in the game folder
differs from the one this Manager carries.

| State | The card shows |
|---|---|
| Ready | An ember edge. "Update Anvil to 1.29.0", "The game folder has Anvil 1.28.0. This Manager carries 1.29.0.", a tag "1.28.0 → 1.29.0". Two columns: "New in 1.29.0" (three points and "All changes") and "What the update does" ("Replaces version.dll, the 8 plugins that come with Anvil and the Manager in the game folder.", "Keeps your 5 plugins, their settings, your approvals and anvil.toml.", "All 5 of your plugins say they work with Anvil 1.29.0."). The solid "Update to 1.29.0", a quiet "Not now", the hint "Takes a few seconds. Until then the game starts with Anvil 1.28.0.", and "Show the file changes", which opens the list of writes as mono text |
| Blocked | The same, with the button disabled, a warning line "EU4 is running from this folder. Close the game, then update." and the hint "The running game keeps Anvil 1.28.0 until you close it." |
| Running | A plain edge. "Updating Anvil to 1.29.0", the folder, the progress bar, the steps ("The game is not running", "version.dll", "Plugins that come with Anvil: 5 of 8", "Anvil Manager in the game folder", "Check of the installed files") and "Don't close this window. The Manager's button on the taskbar shows the progress too." The window title and the taskbar button follow (§6.1) |
| Done | "Anvil 1.29.0 is installed", "The game starts with it from now on.", a tag "updated just now", then what stayed ("Your 5 plugins, their settings and your approvals are as they were."), what is new ("New here: the team's list. Siege Overview 2.1.0 is on it.", or "None of your plugins from mods is on it yet.") and "Nothing changes in the game until you play." Buttons: the tonal "See the team's list", "What's new in 1.29.0", "Close". Play EU4 is solid again. Started from the Downloads folder, the card adds that the copy in the game folder is current and the download can be deleted |
| Newer in the game folder | A warning edge. "The game folder has a newer Anvil", "Anvil 1.30.0 is installed. This Manager carries 1.29.0.", a tag "1.30.0 installed", "Installing from this Manager would go back to 1.29.0." and "Use the Manager of 1.30.0 instead: its copy is in the game folder, and the Start menu opens that one." Buttons: the tonal "Open the Manager in the game folder" and, quiet and in the bad colour, "Go back to 1.29.0...", which confirms. Play EU4 stays solid |
| After "Not now" | No card. The first row of "Needs a look" is "Anvil 1.29.0 is ready to install", "This Manager carries it. The game still starts with 1.28.0.", with the button "Update...". Play EU4 is solid and the player keeps playing on 1.28 |

The dialog with the tree of file changes is no longer the way in: the list of writes is behind
"Show the file changes" on the card. Repair and Uninstall keep their dialogs.

### 6.5 Plugins: the list and a plugin's detail

Board `Main` with `start-page="plugins"`; `ManagerMods`, `ManagerWithdrawn`, `ManagerListOn`.

- **Header**: the title and "Add from a zip..." at the right.
- **Above the list**: the "Needs a look" strip as one line of pills, and at most one more line,
  a quiet banner with one tonal action and a close button (the offer of the team's list, or its
  result "The team's list approved Siege Overview just now. It loads when you play.").
- **One row for the search and the filters.** The field has a magnifier and the placeholder
  "Search plugins". The chips are All, Needs a look, Changes the game and Off, each with its
  count, one at a time. "Changed settings" and "Waits for the next start" are gone as chips.
- **The list** is 340 px wide. A group header is its name and count in meta. "From mods" also
  carries the pill "Team's list: on" or "Team's list: off" with a shield, which opens that
  section's page. "Comes with Anvil" carries a pill that folds it. The counts of problems that
  stand on a header today are in the strip.
- **A list entry** is two lines. The second starts with the version, then the exception when
  there is one, else the author: "2.2.0 · Happy Dwarf", "1.3.0 · withdrawn · crashes the game",
  "2.1.0 · waits for approval", and for a version that a hold keeps out (ADR 0016 A2) "1.0.2 ·
  known to be harmful · not loaded". The state is a word at the right in meta ("On", "Off",
  "Waits", "Withdrawn", "Harmful"), with a small shield before it when the team's list approved
  the plugin.
- **The detail's header** is a tile with the plugin's initials, its name as a page title, a
  byline ("by mapstaring · from the mod Better Tooltips · version 2.1.0") and the plugin's
  switch. A plugin that waits for approval has no switch.
- **About** is the description, the fact tags, and one card for where the plugin comes from and
  the player's decision on it. A plugin on the team's list says "doesn't change the game"; one
  outside it says "its own claim: changes the game" and "kept out of ironman and multiplayer
  unless you allow it there". The card holds the origin's icon, title, line and "Code:
  owner/repo @commit" link, the team's reason as a quote, the actions on a withdrawn version
  ("Disable", "Remove...", "Keep using it", "Anvil never revokes a plugin by itself."; for a
  held version, ADR 0016 A3 and A4, "Anvil doesn't load it." with "Load it anyway..." in the
  Manager, or "You chose to load it anyway on 2026-12-08." with "Stop loading it"), then the
  approval ("Waits for your approval. It doesn't load yet." with "Approve...", or "Approved by
  you · 3 December · loads at the next start" with "Revoke approval...") and the facts. With
  tabs, About also shows a line that leads to the modules: "31 of 38 modules on", "Settings
  profile: Automatic (Default). Start-up 12 of 13, Loading 3 of 4, ...", "Open modules".
- **The foot of the detail** is a quiet row: "Reset to defaults...", "Open its folder" and, at
  the right in the bad colour, "Remove...". They leave the header.
- **The "From mods" page** (`ManagerMods`) is the switch "Approve from the team's list" as a
  large toggle on a card with its four points, the line about the list's copy with "Get the
  current list", and the plugins from mods as rows with a state tag and "Open".

### 6.6 A plugin's modules and settings

Boards `ManagerBellowsFolded`, `ManagerBellows`, `ManagerBellowsCustom`,
`ManagerBellowsTesting`. One view for both apps, in `src/ui/plugins_view.cpp`.

- **Tabs.** A plugin with more than six modules shows "About" and "Modules 31 of 38" under its
  header. A plugin with fewer shows everything on one page, its modules under the section label
  "Modules" with "1 of 1 on".
- **The profile card**, only for a plugin that declares profiles: "Settings profile" with a
  segmented control (Automatic, Default, M&T 3.0, Custom) and one line that explains the choice:
  "Automatic chose Default: none of your enabled mods has a profile of its own. On top of the
  plugin's own defaults it turns on 10 modules and 2 options that passed their checks on the
  base game." A profile whose mod is not enabled says so ("That mod is not enabled, so Automatic
  would not choose it."). After a change of the player's own the control stands on Custom, the
  line counts ("Custom: your own choices. They differ from Automatic (Default) in 3 places.")
  and a row "Yours differs in" lists each difference as a small pill ("Path check cache: off")
  whose click takes that one change back, then "Back to Automatic".
- **Find and filter**, for a plugin with tabs: a field "Find a module or a setting" and the
  chips All, On, Off, Changed, With settings, Prototypes, each with its count, one at a time.
  Under a filter the groups that hold a match stay and open, and the others go. A filter with
  no row says "No module matches this filter." with "Show all".
- **A chip takes its rows when it is chosen.** A module switched on under "Off" stays in view
  until the player chooses a filter again, so a row never leaves from under the pointer. The
  counts on the chips stay current.
- **Groups** start folded on the first visit of a plugin with tabs. A header is a chevron, the
  name, a description of when the group works ("From the launcher to the main menu", "While the
  days pass") and "12 of 13 on". It has no switch.
- **A module** is two lines that are always there: its name with its tags, then one sentence,
  with the toggle and its word at the right. A module that is off has a weak name.
- **Tags on a module**, in this order: "changes the game", "prototype", "on by Default" (good:
  the active profile turned it on over the plugin's own default), "changed by you" (ember),
  "2 settings". The overlay adds "at the next start" (info).
- **A note under a module** says a dependency in words. On the module that needs another:
  "Needs Path check cache.", and once that one is off, as a warning, "Needs Path check cache,
  which is off, so it does nothing." On the module others need: "Needed by Lookups from
  listings and Path checks after start-up. Turning it off stops them too."
- **Settings sit under their module** while it is on, in a box inside the row, without opening
  anything. Off, the module says "Its setting is kept while it is off." A plugin's settings
  without a module follow the groups under the section label "Settings".
- **A setting** is its label, an ember dot when the player changed it, its tags ("applies at
  once", "prototype"), its description in meta, "Reset" when changed, and its control: a toggle
  for yes or no, a segmented control for a choice of a few short options, the number field for a
  number. The prototype draws no longer choice; it stays a combo.
- **A block of checkboxes** draws a long list of yes or no options of one kind: Diagnostics shows
  its 10 timing profiles and its 32 checks as the folding blocks "Profiles" and "Checks", each
  with one line about the whole block ("Each writes a table of timings next to the Anvil log.")
  and its count ("1 of 10 on"), in place of 42 rows.
- **One line under it all** says the timing once: "Changes apply the next time the game starts,
  except settings marked "applies at once"."
- A module that changes the game keeps its "where it runs" control (ui-guidelines §5). The
  boards do not draw it: put it under the module's sentence, above its settings.

### 6.7 The other pages

Board `Main`, by `start-page`. They take the new components; their content is 1.29's.

- **Catalog**: the title with its line, the list's copy with "Get the current list", filter
  chips, then a card per plugin: the tile, the name, "Happy Dwarf · version", the description,
  a tag, one action ("Install...", the tonal "Update to 2.3.0..." with "You have 2.2.0", or
  "Installed" in the good colour) and the links "Its page" and "On Steam Workshop". Under the
  cards, the line about what a download does and checks.
- **Crashes**: the list at the left with dates in words ("Yesterday, 21:14", "28 November,
  19:02"), the verdict as the second line ("In the game itself", "Trade Fix was on the stack")
  and a tag "new". The report is titled by its date ("Crash on 2 December, 21:14") and opens
  with the verdict in a banner ("The crash was in the game itself", "Plugin Trade Fix was on the
  stack when the game crashed") with what follows from it. Then the actions ("Report it to the
  author..." and "Disable Trade Fix" when a plugin is named, "Copy the report", "Open the
  folder"), the facts, and "Top of the stack" in mono.
- **Benchmark**: two cards. "New series" has three numbered rows (Save, Game time, Runs of
  each), the tonal "Start the series" once a save is chosen, and the hint "About 25 minutes.
  The game starts and closes by itself." "Last series" opens with the result as a sentence
  ("Faster with your plugins: 11 % (between 9 and 14 %)"), then two bars with their times and
  the conditions in one line.
- **Log**: the title with "Copy" and "Open the file", the levels as a segmented control, a
  search field and the file's name, then rows in four columns (time, level, source, text) in
  mono, a warning and an error row tinted. In the single pane the source column goes.
- **About**: the icon, the version and the note about Paradox, then the settings as rows with
  their control at the right: "Check GitHub for updates" (a toggle), "Approve from the team's
  list" (a button that says its state and opens the From mods page), "Language" and "Text
  size" (Automatic, 100 %, 125 %, 150 %; "Automatic follows the display scale of Windows.").
  Then "Source code", "Report a problem" and "Licenses". Text size is a new setting.

### 6.8 Dialogs

Board `Dialogs`: the approval of a plugin outside the team's list, of a listed version, of one
known to be harmful, the list's switch on and off, the catalog's refusal of a withdrawn version,
and the question about GitHub. They keep 1.29's words and order. What changes:

- The origin's icon stands in a tinted square, and the team's reason is a quote, apart from the
  plugin's own claim.
- A plugin's declaration outside the list is "its own claim: changes the game".
- One solid button per dialog. For a plugin known to be harmful, Cancel keeps the focus and the
  danger button wakes after the box is ticked, as in 1.29. A held version's **Load it anyway...**
  (ADR 0016 A4) is that dialog with the title "Load Free Ducats 1.0.2 anyway?", the box "I know
  it's harmful and want to load it anyway" and the danger button "Load anyway".
- Turning the list on names what it approves at once: "Turning it on approves Siege Overview
  2.1.0 now."
- The catalog's refusal has the title "Can't install Hamweard 1.7.1" in place of "Install
  Hamweard", and the way out as its solid button.
- The question about GitHub stays a card at the top of Overview on the first start. "Yes" is
  solid there: without it a withdrawal never reaches the player.

### 6.9 The overlay's panel

Boards `Overlay`, `OverlayBellows`, `OverlayBellowsChanged`.

- **The panel** is 900 px wide and 740 px high on a 1600 × 900 screen (880 × 640 today), 900 px
  high on 1920 × 1080. Its header has the name, what loaded ("12 plugins loaded"), and the key
  that closes it. Its tabs are Plugins, Notices (new), Crashes and Log, each with a counter
  when something in it is new (Plugins with the number that need a look), and at the right a
  "Panels" button with "1 of 2" that lists the plugins' own panels.
- **The Plugins tab is the Manager's view**: the list is 290 px wide and the detail has 538 px
  where the Manager's has 608 px, so one layout serves both.
- **In the game a change waits.** A module's switch, a change of profile and an ordinary setting
  take effect at the next start. Each gets the tag "at the next start" where it was made and
  counts in the footer.
- **A setting that applies at once changes the running game.** It keeps its tag "applies at
  once" and is not counted.
- **The footer** shows while something waits: "2 changes wait for the next start", "Undo these
  changes" and "Restart game...". Undo takes back what waits and keeps what applied at once.
- **The profile card is compact**: the control and its line, and where the Manager lists pills,
  the links "Show them" (it chooses the "Changed" filter) and "Back to Automatic".
- **The line under the modules** reads: "The running game keeps its modules and settings until a
  restart, except settings marked "applies at once"."
- **A plugin's state in this game** is said in words in its detail: "Loaded in this game",
  "Not loaded in this game. It loads at the next start.", "Loaded in this game. It turns off at
  the next start."
- On a 1600 × 900 screen the Modules tab shows the profile card, the chips and about three
  group headers before it scrolls.

### 6.10 Notices and the menu badge

Board `Notices`.

- **A decision** (safe mode, plugins that need a look) stays until the player answers or closes
  it: an icon in a square, a bold title, a line, its buttons, and a close button with an icon.
- **The grouped start notice of 1.29** keeps its rows and its rule (the worst row sets the
  colour). Each row gets an icon and a count ("2 withdrawn or harmful", "2 wait for your
  approval") with the names on a second line, and the notice has "Review" and "Later".
- **News** (a newer Anvil, an approval by the team's list) closes by itself. A 3 px bar at the
  bottom shows the time left and stops under the pointer, and the notice says "Closes in 9 s.
  It stays in Notices."
- **At most three notices stack.** More become one line: "2 more in the Anvil panel".
- **The Notices tab** of the panel keeps the notices of this start, also those that closed.
- **A status line** has nothing to decide (which plugins that change the game act, an ironman
  game): one pill at the bottom of the screen that closes by itself.
- **With notices turned off**, withdrawals for a security problem and harmful plugins still
  show, and say "Other news is in the Plugins tab."
- **The badge in the main menu** says its state in words next to the icon: "Anvil 1.29.0 · 12
  loaded", "4 need a look", "2 wait for you", "1 failed". Its tooltip keeps the counts.

## 7. New words

To add to the table of ui-guidelines §1 when each is built.

| Word | Means | Not |
|---|---|---|
| Overview | the Manager's first page | Anvil, Home, Dashboard |
| update (of Anvil) | a Manager installing the Anvil it carries over an older one | upgrade, reinstall |
| Not now | puts an offer aside; it stays reachable | Later, Skip, Dismiss |
| changed by you | a switch or a value the player set against the active profile | modified, custom, overridden |
| on by Default, on by M&T 3.0 | a module the named profile turned on over the plugin's own default | enabled by profile |
| prototype | a module or a setting its author marks as not proven yet | experimental, beta |
| its own claim | what a plugin outside the team's list declares about itself | unverified, self-declared |
| Team's list: on, Team's list: off | the state of "Approve from the team's list" on the "From mods" header | on, off |
| Yours differs in | the row of the player's differences from Automatic | Overrides, Changes |

## 8. What needs more than drawing

**The update card.**

- The install runs on the UI thread today (`run_plan` calls `apply_plan`), with no progress and
  a "Done" message. The card needs it on a worker thread that reports its steps.
- "All 4 of your plugins say they work with Anvil 1.29.0." needs the plugins' `anvil`
  requirement compared with the carried version before the install. A plugin that does not fit
  is named in the card's warning line.
- "New in 1.29.0" needs three points per release inside the Manager, as translatable strings.
- "Not now" needs a place that remembers it for that version, and the row in "Needs a look".
- The line about the Downloads folder needs the Manager to know where it was started from.

**The window.** `SetWindowTextW` for the title, `WM_NCACTIVATE` for the two colours,
`ITaskbarList3` for the progress. None exists today.

**Type.** Four sizes and two weights in place of three fonts. Dear ImGui is pinned at v1.93.0,
and since 1.92 it can draw one loaded font at any size; the code still loads one font per size,
each with its CJK merge. Decide how the sizes are loaded before the first screen is redrawn,
and watch the overlay's memory.

**The modules view.**

- The filter and its snapshot are view state of `PluginsTab`, like the search.
- The tags "on by ..." and "changed by you" and the pills of "Yours differs in" come from what
  the model already has (`by_profile`, `saved`, `default_on` on a module; `by_profile`, `saved`,
  `default_value` on a setting).
- The number field replaces the Manager's `InputScalar` and the overlay's slider. The overlay
  does not honour `step` today.
- A setting's unit ("MB", "ms") is written into the label or the description today.

**The manifest.** These are in the boards and have no key. Each needs a design decision and a
`feat(manifest)` change, and a plugin that uses a new key has to require the Anvil that reads it
(an unknown key is an error).

| The boards show | Today | Needs |
|---|---|---|
| A group's description ("While the days pass") | A group is only a name on a module | A description for a module group |
| The tag "prototype" and the "Prototypes" chip | A sentence that starts with "Prototype:" in a description | A stage on a module and on a setting |
| "Needs Path check cache, which is off, so it does nothing." | "Needs Path check cache." in a description | A module's list of the modules it needs |
| A check shown at its module | A setting "Check: <module>" under Diagnostics | A link from a setting to the module it checks |
| A block's title and its line | A setting's group is only a name | A description for a settings group |
| A unit on a number | Part of the text | A unit on a setting |

Without them the view still works: a group header shows its name and count, no module is tagged
"prototype" and the chip is not drawn, and a dependency stays a sentence in the description.

**Notices.** The Notices tab needs the notices of this start kept after they close; the stack
limit and the time bar are drawing.

## 9. Where it goes in the code

Function names as on `main` at the time of writing.

| Part | Code |
|---|---|
| Colours and style variables | `src/ui/imgui_colors.hpp`: the `k...` constants, `use_anvil_style()`, `primary_button` |
| Shared components | `src/ui/forge_widgets.hpp` (`chip`, `tag`, `fact_chips`, `text_button`, `danger_button`, `begin_banner`, `begin_card`, `list_row`, `begin_dialog`, `dialog_row`, `state_row`), `src/ui/plugin_widgets.hpp` (`draw_icon`, `draw_glyph`, `toggle`, `segmented`) |
| Fonts | `load_fonts` in `tools/manager/app/main.cpp`; `build_fonts` and `ensure_imgui` in `plugins/anvil-overlay/src/ui.cpp`; the globals `g_title_font` and `g_mono_font` in `forge_widgets.hpp` |
| The window | `tools/manager/app/main.cpp`: `style_caption`, the `CreateWindowExW` call (title, default size), the window procedure (minimum size, DPI) |
| The shell | `tools/manager/app/manager_app.cpp`: `ManagerApp::draw` (the rail's rule), `draw_sidebar`, `draw_page`, `draw_notices`; `tools/manager/app/sidebar.cpp`: `nav_item`, `draw_nav_icon` |
| Overview and the update | `draw_anvil_tab`, `draw_plan_modal`, `start_plan`, `run_plan` in `manager_app.cpp`; `apply_plan` and `inspect_installation` in `tools/manager/src/install.cpp`; `load_embedded_package` in `tools/manager/app/platform.cpp` |
| The Plugins list and detail, both apps | `src/ui/plugins_view.cpp`: `draw_panes`, `draw_list`, `draw_needs_look`, `draw_pending`, `draw_detail`, `draw_module`, `draw_where`, `draw_settings_of`, `draw_setting`; the model in `src/ui/plugin_model.hpp` (`PluginSnap`, `ModuleSnap`, `SettingSnap`, `ModuleGroup`, `ProfileSnap`, `kFoldGroupsAbove`), filled for both apps by `plugin_snap` in `src/ui/plugin_facts.hpp` from the `PluginFacts` each app gathers (`build_overlay_plugins` in `plugins/anvil-overlay/src/plugins_model.cpp`, `build_plugins_snapshot` in `tools/manager/src/plugins_snapshot.cpp`) |
| A setting's control | `src/ui/setting_field.hpp`: `flag_field`, `number_field` (its `NumberField` holds what the apps draw differently today: the overlay's slider between two limits, the Manager's step buttons), `choice_field`, `text_field`. Each host picks the field for the setting's type and writes the value it returns: the Manager's `ManagerApp::draw_setting_control` in `tools/manager/app/plugins_tab.cpp`, the overlay's `setting_control` in `plugins/anvil-overlay/src/ui.cpp`. The key's control stays each host's |
| A plugin from a mod in the detail, both apps | `src/ui/plugins_host.hpp`: `ModsHost` (the facts line, the approval line, the banner with [Approve...], the Revoke question, the offer of the opt-in), `mod_state_text` (the banner's words, today the overlay's and the Manager's own), `mod_approval`, `approve_confirm` (the approval prompt's question), `revoke_question_of`. Each app's host gives a `ModEntry` per plugin and carries out the answer |
| The Manager's Plugins page | `ManagerApp::draw_plugins_tab` and `PluginsHost` (a `ModsHost`) in `plugins_tab.cpp`; the approval prompt's dialog is `draw_approve_modal` in `manager_app.cpp` |
| The overlay's panel | `plugins/anvil-overlay/src/ui.cpp`: `draw_panel`, `draw_plugins`, `OverlayHost` (a `ModsHost`), `draw_restart_button`, `draw_restart` |
| Notices and the badge | `ui.cpp`: `draw_notices`, `draw_notice`, `notice_alive`, `draw_badge`; `plugins/anvil-overlay/src/notices.cpp`: `start_notices`, `session_notices`, `menu_badge_rect`, `menu_badge_tooltip` |
| The other pages | `manager_app.cpp`: `draw_catalog_tab`, `draw_crashes_tab`, `draw_log_tab`, `draw_about_tab`; `benchmark_tab.cpp`: `BenchmarkTab::draw` |
| The manifest | `src/core/manifest.cpp` (`kKnownModuleKeys`), `src/core/settings.cpp` (`kSettingKeys`, `kProfileKeys`); design §5.1, §5.3 and §11; ADR 0011, 0013 and 0015 |
| Tests | `tests/ui_widgets_tests.cpp` (the widgets and the plugins view, drawn headless), `tests/ui_model_tests.cpp`, `tests/overlay_tests.cpp`, `tests/overlay_d3d_tests.cpp`; the Manager's screenshots from `tools/manager/screenshots/fixture.py` in the CI step "Manager screenshots" |

## 10. An order to build it in

Each step is one pull request with the screenshots of ui-guidelines §7. It rewrites the sections
of the standing documents it changes (§11) and removes its part from this document. Whether the
steps ship in one release, as Forge did in 1.23.0, is the maintainer's call when they are ready.

1. **Colours, type and components.** The constants and the style, the fonts, and the shared
   widgets of §5. Every page changes its look and nothing changes its place, so the screenshots
   of every page are the evidence. The default window size goes with it.
2. **The window.** The caption's colours by activity, the title and the taskbar progress as
   functions the later steps call.
3. **Overview.** The page of §6.3 in place of the Anvil page, the sidebar's order and state
   line, Play EU4 yielding, and the lines that leave the Plugins page.
4. **The update card.** The worker thread and its steps, the requirement check, "New in", "Not
   now", and the card's states.
5. **The Plugins page.** The strip and the one line, the search row with four chips, the group
   headers, the detail's header and foot, the origin and approval card, and the single pane.
6. **Modules and settings.** The tabs, the module row, the settings under their module, the
   number field, the module filter with its snapshot, the folded groups and the checkbox block.
   The view is shared, so the overlay changes in the same pull request and needs its screenshots
   from the game.
7. **The profile card**, with the Manager's pills and the overlay's compact form.
8. **The overlay.** The panel's size and header, the footer, the tag "at the next start", the
   Notices tab, the notices and the badge.
9. **Dialogs and the other pages**, where step 1 did not already bring them all the way.
10. **The manifest's new keys** of §8, after their own decision, with the tags, the notes and
    the chip that read them. Bellows then declares them.

Steps 2, 3 and 5 need only step 1. Step 4 needs 2 and 3. Step 7 needs 6.

## 11. Rules this round changes

The standing rules a step rewrites when it lands. What is not listed stays.

| Rule today | Becomes |
|---|---|
| ui-guidelines §2: the pages are Anvil, Plugins, Catalog, then Benchmark, Crashes, Log | Overview, Plugins, Catalog, then Crashes, Benchmark, Log |
| §2: one "Needs a look" strip above the list | The strip and at most one more line; the lines about the next start are on Overview |
| §3: the Manager marks neither "applies at once" nor "next start" on a setting | Both apps tag a setting that applies at once, and one line under the modules says when the rest applies |
| §3: in the overlay a waiting change is marked beside the control, and a line at the top counts them | The mark is the tag "at the next start"; the count, the undo and the restart are in a footer |
| §3: one notice per issue, closable | Also: at most three stacked, a bar for the time left, and the Notices tab |
| ui-guidelines §2: the sidebar has the game it starts under Play EU4, the heading "Tools", and About at the bottom | One state line under Play EU4, three groups parted by a gap, and a foot that names the game and the installed Anvil |
| §5: a section header carries "▲ 2" and "✕ 1" | The header is a name and a count; "From mods" carries "Team's list: on"; the problems are in the strip |
| §5: a list entry's second line is the exception, else a summary; the version is in the detail | The second line starts with the version, then the exception, else the author; the state is a word at the right |
| §5: the search field has the visible label "Find" | A magnifier that stays while the player types, and a placeholder that names what is searched |
| §5: five filter chips that toggle and combine | All, Needs a look, Changes the game, Off, one at a time |
| §5: Reset and Remove sit before the plugin's switch | They are a quiet row at the foot of the detail, with "Open its folder" |
| §5: a module is one row; a click opens what it does and its settings | Two lines that are always there, with the settings under the module while it is on |
| §5: groups fold for a plugin with more than 12 modules | Groups start folded for a plugin with tabs (more than six modules), and a header may carry a description |
| §5: a setting shows "(?)" with its description | The description is the setting's second line |
| §5: a yes or no setting is a toggle | Also: a long list of them in one group is a block of checkboxes |
| §5: an off module's settings fold into "Settings (n), kept while it is off" | One line: "Its setting is kept while it is off." |
| ui-design-system: Colours, Shape and spacing, Type, Components | §3, §4 and §5 here |
| ui-design-system, Shell: the caption in `window`, a `line` border, the sidebar at 11.8 font sizes | The caption in `bg0`, the border and the title by activity, the sidebar at 12 font sizes |

Two rules stand although the boards do not show them. A changed value still says so in words
with its default ("changed by you · default: 100"): the boards mark it with an ember dot and "Reset"
only, and a dot alone is colour alone (§3). A reset of more than one value still confirms.

## 12. Open

- **Windows 11 and an inactive title.** Whether the system dims a title by itself once the app
  gave its own text colour. The window's icon cannot be dimmed; the board dims it only as a
  drawing.
- **German, CJK and 150 %.** The boards are English at 100 %. The chip rows, the tabs with their
  counts, the tags on a module's name and the profile's segmented control need a look at a text
  40 % longer and at CJK line breaking.
- **The minimum window** of 720 × 480 px with the larger type.
- **The colours the prototype does not have** (§3) and the two in-between text sizes (§4).
- **How a choice with many options looks.** The boards draw choices of two to four.
- **Where a module's "where it runs" control sits** (§6.6).
- **The manifest's keys** of §8, each a decision of its own.
- **One release or several** (§10).
