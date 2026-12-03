# Forge: a design system for the Manager and the overlay (proposal)

Status: decided in parts (§ Decided). The style, the Plugins tab's components and the
Manager's shell (§ Shell) ship in Anvil 1.23.0 (§ Rollout); the rest is a proposal. The skin
was tried as "Skin: Forge" on the throwaway page `tools/manager/prototype/module-switches.html` of the branch
`prototype/module-switches` (variant B5; the button in the bottom bar switches between today's
colours and Forge). It changes how things look, not the rules: [ui-guidelines.md](ui-guidelines.md)
still says what is shown and when.

A second round, Forge 2, was accepted on 2026-12-03 and is not built yet:
[ui-forge-2.md](ui-forge-2.md). This document describes what ships until its pull requests
change the sections below.

## Why

- **Nothing says Anvil.** Both apps use ImGui's dark style with a few colours changed
  (`src/ui/imgui_colors.hpp`). They look like a debug window, and they look the same as any
  other ImGui tool a player has seen inside a game.
- **Blue means two things.** The same blue fills frames, buttons, tabs, the selection and the
  checkbox, and it is also the info colour ("at the next start"). An info word next to a
  blue control has nothing to stand out against.
- **Every button looks the same.** "Start EU4", "Approve...", "Cancel" and "Remove" have one
  style, so a dialog does not show which button acts.
- **Pure white text and a cold grey** sit badly over EU4's map and its parchment-and-brass
  interface, which the overlay is drawn on.

## Principles

1. **Warm graphite, one accent.** The surfaces are dark greys with a little warmth. One accent,
   *ember*, marks what the player acts on: the selection, the keyboard cursor, the current tab,
   a checkbox that is on and the one main action of a view. Nothing else is ember.
2. **State colours keep their meanings** (ui-guidelines §3): good, warning, bad, info, weak.
   The accent is never a state, and a state never fills a control.
3. **Every state has a shape, every exception a word.** Colour never stands alone: a list
   entry starts with its state's glyph, and anything but "on" is also said in words (§ Status).
4. **Only what ImGui draws.** Every token is an `ImGuiCol_*` colour or an `ImGuiStyleVar`. Two
   small exceptions are drawn with `ImDrawList`: the status glyphs and the toggle
   (an `InvisibleButton` with a rounded track and a knob, about 30 lines in `src/ui/`). No new
   dependencies.
5. **Say the usual once, mark the exception.** A list or a module row does not repeat "on" or
   "applies at once"; it says what is unusual about it.

## Colours

Contrast is WCAG contrast against the panel (`#181716`), checked with a script on 2026-11-14.
Text needs 4.5:1 and a control's outline 3:1.

| Token | Hex | `ImVec4` | Use | Contrast |
|---|---|---|---|---|
| `bg0` | `#0d0c0b` | 0.051, 0.047, 0.043 | title bars, the code view, behind the window | |
| `window` | `#121110` | 0.071, 0.067, 0.063 | `WindowBg` | |
| `panel` | `#181716` | 0.094, 0.090, 0.086 | `ChildBg`: the list and the detail | |
| `raised` | `#1f1d1b` | 0.122, 0.114, 0.106 | `PopupBg`, dialogs, the current tab, hover on rows | |
| `frame` | `#242220` | 0.141, 0.133, 0.125 | `FrameBg`, the segmented track, secondary buttons | |
| `frame_hovered` | `#2e2b28` | 0.180, 0.169, 0.157 | `FrameBgHovered`, `ButtonHovered` | |
| `frame_active` | `#38342f` | 0.220, 0.204, 0.184 | `FrameBgActive`, `ButtonActive` | |
| `line` | `#2c2926` | 0.173, 0.161, 0.149 | `Separator`, `TableBorderLight`, row lines | |
| `border` | `#4a4540` | 0.290, 0.271, 0.251 | `Border`, `TableBorderStrong`, frame outlines | 1.9 (decorative) |
| `control_outline` | `#756f66` | 0.459, 0.435, 0.400 | the outline of an unticked checkbox, which shows that it can be ticked | 3.6 (3.2 on `frame`) |
| `text` | `#ece8e1` | 0.925, 0.910, 0.882 | `Text` | 14.7 |
| `text_weak` | `#a39e96` | 0.639, 0.620, 0.588 | secondary text, "off", counts | 6.7 |
| `text_dim` | `#8a857e` | 0.541, 0.522, 0.494 | `TextDisabled`, placeholders | 4.9 |
| `ember` | `#e8853d` | 0.910, 0.522, 0.239 | `CheckMark` background, `NavCursor`, `TabSelectedOverline`, `SliderGrab`, primary buttons, the selection bar | 6.7 |
| `ember_hovered` | `#f09a57` | 0.941, 0.604, 0.341 | a primary button under the mouse | |
| `on_ember` | `#1a1209` | 0.102, 0.071, 0.035 | text and ticks on ember | 6.9 on ember |
| `good` | `#6cc48a` | 0.424, 0.769, 0.541 | loads, allowed | 8.4 |
| `warn` | `#e5c04b` | 0.898, 0.753, 0.294 | needs a look, kept out of this game | 10.2 |
| `bad` | `#ef6a5e` | 0.937, 0.416, 0.369 | failed, cannot load | 5.9 |
| `info` | `#7aa7e0` | 0.478, 0.655, 0.878 | waits for the next start, text buttons | 7.2 |

The selection and the active filter chip are ember at 16 % over the panel (`Header`,
`HeaderHovered` at 22 %, `HeaderActive` at 28 %). The search highlight is ember at 28 % with an
ember underline. White text on ember reaches only 2.7:1, so text on a primary button is
`on_ember`.

Ember and warning are both warm. They stay apart because ember is only ever on controls and
warning only ever on words, glyphs and the left bar of a banner, and every warning carries its
word and its ▲ (ui-guidelines §3).

## Shape and spacing

Today the two apps set their style apart, and differently: the Manager in
`tools/manager/app/main.cpp`, the overlay in `plugins/anvil-overlay/src/ui.cpp`; the rest is
ImGui's default. Forge sets one style for both in `src/ui/`.

| Style variable | Today: Manager | Today: overlay | Forge |
|---|---|---|---|
| `WindowRounding` / `ChildRounding` | 0 / 0 | 6 / 0 | 6 / 6 |
| `PopupRounding` | 0 | 0 | 8 |
| `FrameRounding` / `GrabRounding` | 3 / 0 | 4 / 0 | 4 / 4 |
| `TabRounding` | 3 | 5 | 4 |
| `FrameBorderSize` | 0 | 0 | 1 (frames are outlined in `border`) |
| `FramePadding` | 8, 4 | 4, 3 | 8, 4 |
| `ItemSpacing` | 8, 7 | 8, 4 | 8, 6 |
| `WindowPadding` | 14, 12 | 8, 8 | 12, 12 |
| `ScrollbarSize` / `ScrollbarRounding` | 14 / 9 | 14 / 9 | about 0.75 × font size / 12 (ui-guidelines §2) |
| `TabBarOverlineSize` | 1 | 1 | 2 |

All of them pass through `ScaleAllSizes`, as today.

## Type

- **Segoe UI at 17 px, as today**, and the CJK fonts as today. Windows ships it, so the
  installer does not grow and the CJK fallbacks keep matching it.
- **Segoe UI Semibold** (`seguisb.ttf`, also in Windows) as a second font. The Manager and
  the overlay load it at 1.18 times the text, with the CJK fonts merged into it as into the
  text's font (their regular weight stands in): the Manager's page titles, and in both apps
  the names in list rows and the detail's header and the title of a dialog.
- **Consolas** (`consola.ttf`, also in Windows) at 15 px for logs, crash reports and the
  benchmark's JSON, with the CJK fonts merged into it; the Log page draws a warning's and an
  error's glyph in a gutter before the line, and its chips filter to those levels.
- No uppercase labels: the strings are translated, and uppercase does not exist in CJK.

## Components

The code is the source: `src/ui/forge_widgets.hpp` draws the banner, state row, card, facts,
tag, text button, title, the danger button, the fact chips, the Details fold and the dialog's
frame and button row (`dialog_row`), `src/ui/plugin_widgets.hpp` the glyphs and icons, the
toggle and the segmented control, and `src/ui/origin_view.cpp` the origin card and the parts of
the approval prompt and the zip install dialog around it (the footer line among them). The
Plugins tab (`src/ui/plugins_view.cpp`) draws the pill strip. A view draws a state, an action
or a dialog with these, not with its own colours and spacings. Until the team's list's reader
fills `OriginFacts` (`src/ui/plugin_model.hpp`), the apps fill what `plugin.toml` says: a
declared source or none.

| Component | Forge |
|---|---|
| **Sidebar entry** (Manager) | A line icon and the page's name, the full width of the sidebar; hover and selection as a list row (ember at 16 % with a 3 px ember bar). What waits on the page is a pill at the right: on Plugins one number, the plugins in the "Needs a look" strip, in `bad` when one is withdrawn for a security problem or known to be harmful and in `warn` otherwise; "● 1" in `info` for catalog updates; its meaning in the tooltip. |
| **Tabs** (overlay) | Flat text in `text_weak`; the current tab is `raised` with an ember overline (`TabSelectedOverline`) and `text`. A tab that needs attention keeps its count ("Plugins · 2 need a look"). |
| **Page title** (Manager) | Segoe UI Semibold at 1.18 times the text, `text`, at the top of the page under its notices. |
| **Primary button** | Ember with `on_ember` semibold text. One per view: "Start EU4", the confirm button of a dialog, "Approve...". Always the safe main action: where the team advises against the action (a withdrawn version, a plugin known to be harmful), Cancel is the primary. |
| **Secondary button** | `frame` with a `border` outline. Everything else, Cancel included. |
| **Danger button** | Transparent, a 1 px `bad` outline and `bad` semibold text (5.5:1 on `raised`); under the mouse and while pressed `bad` at 12 % over the surface, so the text keeps 4.7:1. For an action that takes something away or goes against the team's advice: "Revoke...", "Approve anyway", "Install anyway", "Keep it". Never the primary, at most one per view; disabled, it fades by `DisabledAlpha` like any control (the blocked case waits for its checkbox). |
| **Text button** | No frame, `info` text: "More", "Clear", "Reset settings (2)...", "Revoke approval...". |
| **Toggle** | For what acts at once (ui-guidelines §5). A track 1.9 times as wide as high with a round knob, in a cell of the frame's height so it lines up with buttons and text, and its state as a word after it where nothing else names it. Two sizes: the frame's height for the plugin's own switch in the detail's header, the text's height for a module's row and a yes/no setting (there with its label after it instead of the word). On: an ember track (darker while pressed) and an `on_ember` knob. Off: a `frame` track with a `control_outline` outline (3:1) and a `text_weak` knob, both brighter on hover. The knob's margin grows with the scale. In the Manager, Tab reaches it and Enter or Space flips it, with the ember keyboard cursor around it (the overlay has no keyboard navigation). Disabled, it fades once, by `DisabledAlpha`. |
| **Module row** | One line: the name in semibold (`text_weak` while off), its facts in `text_weak` ("2 settings", "changes the game" and kept opt-ins such as "allowed in multiplayer" while off; "1 changed" and "at the next start" in `info`), a chevron (› closed, ⌄ open), then the compact toggle with its word, its track under the plugin toggle's. The whole row opens and closes; hover is `frame_hovered`, neutral, since opening a row selects nothing. A `line` hairline parts the rows. The facts end in "…" before the chevron and are left out when fewer than a few letters fit; the tooltip has the name, the facts, what it does and the id. Open, it shows what it does, where it runs (a segmented control without Off, while it is on) and its settings under the name. |
| **Checkbox** | For a choice confirmed later with a button, or a view option in a dense line. A box outlined in `control_outline` (3:1, so an unticked one still reads as a control), with what it covers in weak text under its label, aligned with it; on, an ember tick (`CheckMark`) on an ember-tinted box (`CheckboxSelectedBg`, `#5b3e28`: ember at 28 % over `frame`). ImGui draws a radio button's dot in `CheckMark` on `FrameBg` too, so the tick stays light rather than dark on a filled box (as the prototype drew it). |
| **Segmented control** | A `frame` track with a 2 px inset; the chosen segment is ember at 28 % with an ember outline. |
| **Input and combo** | `frame` with a `border` outline that brightens on hover; the caret is ember (`InputTextCursor`). |
| **List row** | Two lines, always (ui-guidelines §5), in the Plugins list and the Crashes list alike: a status glyph in a column of its own, the name in semibold and an `info` dot when something waits; under it one phrase in 12 px, in `text_weak` for a summary and in the state colour for an exception. A line that does not fit ends in "…" and the tooltip has it whole. Hover `raised`, the section headers' too; the selection is ember at 16 % with a 3 px ember bar at its left edge. |
| **Section header** in the list | Small text in `text_weak` on no fill, a count in a `frame` pill, and "▲ 2" / "✕ 1" in the state colours when entries need attention ("From mods (3) ▲ 2 ✕ 1"), brighter on hover. |
| **Group header** in the detail | Semibold `text`, a fold arrow, "n of m on", a `line` rule to the right. |
| **Detail header** | The name in semibold at 17 px with version and id under it in `text_weak`; at the right Reset and Remove as secondary buttons, a `line` separator, then the plugin toggle at the right edge in a place as wide as its longer word, so it does not move from plugin to plugin or when clicked. A name that does not fit ends in "…"; on a pane too narrow for both, the buttons and the toggle take the next line, still at the right. Under it, in the overlay, the plugin's state when it is an exception, with its glyph ("▲ kept out of this game: its author keeps it out of ironman"). It stays at the top of the detail (a fixed part above `BeginChild`), so the plugin being changed is always named; everything under it (facts, banners, description, modules, settings) scrolls as one, so a long approval banner never squeezes the settings into a scroll area of their own. |
| **Tag and chip** | Pills with a hairline. The "changes the game" tag carries the warning colour only in its word and outline. An active filter chip is ember at 16 % with an ember outline. |
| **Fact chips** | Tags in a row, in place of a bulleted list of facts, under the origin card of the approval prompt and the install dialog: "Doesn't change the game" (weak) or "Changes the game" (`warn` word and outline), for a plugin outside the team's list "Its own claim: doesn't change the game" or "Its own claim: changes the game" in the same looks (ui-guidelines §5), "{n} modules", "{n} game hooks" (`trn`). They wrap onto a second line rather than being clipped. A chip may carry a tooltip that explains it when the page states its rule visibly (ui-guidelines §4); a chip is never a button. |
| **Origin card** | Where a plugin comes from and what the team's list says about it (§ Origin card): in the approval prompt, the zip install dialog and the Plugins detail, always the same component. `panel` with a `line` hairline, as high as its contents, as a card: an icon of the case at the text's height in a column of its own, a semibold title in `text`, one line in `text_weak` that wraps under the title and not under the icon, and under it the list's reason as a short quote (`text`, a `line` bar at its left) when there is one. Its links (repository, commit, the author's URL) are text buttons inline. A case that needs a choice adds it inside the card, under the reason: the checkbox of a blocked hash. |
| **Footer line** | One quiet line at the foot of the approval prompt and the install dialog, above the buttons: a PC icon and "Plugins run inside the game with full access to your PC." in `text_weak`. It replaces the native-code banner there. |
| **Details fold** | A fold arrow and "Details" in `text_weak`, closed by default, opening facts (§ Facts): the plugin's ID, its mod with the Workshop id or "local mod", the full folder hash. What an author or a bug report needs, kept out of the decision. |
| **Pill strip** | The "Needs a look" strip above a list (ui-guidelines §2): a banner in the `warn` tone (its bar and glyph) whose content is a wrapping row of pills, each an icon of its case and a name (with the version that waits), a button that selects its item; hover `frame_hovered`, the selected item's pill ember at 16 %. The pills run from the most serious case; a line in `text_weak` may close the strip (a failed download of the list). Not drawn while it holds neither. |
| **Banner** | `raised`, as high as its contents, with a 3 px left bar in the state colour and the state's glyph (§ Status; a dot for information) before its first line; the text stays `text` and wraps under itself, not under the glyph. Its actions sit inside it, after the text. Every notice of a page is one: a warning, a refusal, an update, a crash. |
| **State row** | A glyph and one line beside it, outside a banner: a state that is no exception ("You have the latest release", "No crash reports"). |
| **Card** | `panel` with a `line` hairline, as high as its contents: one thing to choose among several (a game copy on the first start; the Catalog's entries). A Catalog card is drawn like a list entry: the state's glyph in its own column, the name in semibold with the version and its tags, what it does, its state, then Install or Update as a secondary button (a page of several cards has no primary) and its links as text buttons. |
| **Code view** | A log or a report in Consolas on `bg0` with a `line` hairline; its text can be selected and copied, but it does not look like a field to type in. |
| **Facts** | Names in `text_weak` in a column of their own and values in `text` beside them ("Anvil 1.22.0", "eu4.exe", "Folder"). |
| **Dialog** | `raised`, rounded 8, the screen dimmed by `ModalWindowDimBg` at 66 %, no title bar: the title in semibold inside. The buttons sit in a row at the right, Cancel first and the action last ([Cancel] [Approve]); where the team advises against the action, Cancel is the primary and the action a danger button ([Cancel] [Approve anyway]). Notices inside it are banners. A question about a plugin (the approval prompt, the zip install dialog) has a caption in `text_weak` instead of the title, and the name and version as the title under it. |
| **Overlay window** | `window` at 97 % opacity, rounded 8, a 2 px ember line at the top of its title bar instead of the blue title bar. |
| **Scrollbar** | No track; the grab `#3d3935`, `border_hovered` on hover, ember while dragged. |
| **Keyboard cursor** | A 2 px ember outline (`NavCursor`), always visible while navigating with the keyboard. |

### Status

Each list entry starts with a glyph of its own shape, in a column of its own, and an
exception's word in the detail starts with the same glyph. They are drawn with `ImDrawList`
at the text height, so no font has to carry them:

| State | Glyph | Colour |
|---|---|---|
| on, on in this game | tick | `good` |
| off, off: needs X, off in this game | ring | `text_weak` |
| waits for you, update waits for you | clock | `warn` |
| kept out of this game, no source code | triangle | `warn` |
| withdrawn | shield with "!" | `bad` for a security problem, else `warn` |
| withdrawn · kept by you | tick (it loads) | `text_weak` |
| known to be harmful | circle with a slash | `bad` |
| cannot load | cross | `bad` |
| waits for the next start | filled dot | `info` |

The team's list adds five shapes to the tick, ring, triangle, cross and dot, drawn the same
way in `plugin_widgets.hpp`, one per meaning (ui-guidelines §3):

| Glyph | Means | Where |
|---|---|---|
| shield with a tick | on the Anvil team's list | the origin card in `good`; small and in `info` at the right edge of a list row, "approved by the team's list" in its tooltip; the From mods header while the switch is on |
| shield with "!" | withdrawn | the origin card, list entries, the strip, the overlay's notice; `text_weak` once kept |
| circle with a slash | known to be harmful | the same places, always `bad` |
| two links of a chain | the author links to the source, nobody checked it | the origin card, `text_weak`; without a circle, which at the text's height made it read as the slash of "harmful" |
| clock | waits for you; an update not on the list yet | list entries and the strip in `warn`; the origin card in `info` |

Two line icons join them where the card and the footer need them: the anvil of the sidebar's
Anvil entry (a plugin that comes with Anvil) and a PC (the footer line).

### Origin card

One component for the approval prompt, the zip install dialog and the Plugins detail
(ui-guidelines §2). A local plugin in `anvil/plugins` shows the same card for its folder
hash. Every string is a whole sentence through `tr` / `trf`; `{kind}` is worded in each
language ("security problem", "crashes the game", "breaks the game"; `other` has no suffix),
and the list's `reason` stays as the team wrote it, in English.

| Case | Icon | Tone | Title | Line |
|---|---|---|---|---|
| listed, `reviewed` | shield with a tick | `good` | On the Anvil team's list | The team read the code of this exact version. Code: `{owner/repo}` `@{short commit}` |
| listed, `baseline` | shield with a tick | `good` | On the Anvil team's list | One of the team's own plugins. Code: `{owner/repo}` `@{short commit}` |
| declared | two links of a chain | none | Not on the team's list | The author links to `{url}`, but nobody has checked it. |
| no source | triangle | `warn` | No source code | Nobody can check what this plugin does. Only approve it if you trust where you got it. ("install" in the install dialog) |
| withdrawn | shield with "!" | `bad` for `security`, else `warn` | Withdrawn from the team's list · {kind} | The Anvil team pulled this version on {date}. We don't recommend approving it. ("installing"; the second sentence is left out in the Plugins detail) + reason |
| withdrawn, kept | shield with "!", weak | none | Withdrawn · {kind} · you kept it | No more reminders at start. + reason |
| blocked | circle with a slash | `bad` | Known to be harmful | Never on the Anvil team's list. Flagged on {date}. + reason + the checkbox "I know it's harmful and want to approve it anyway" ("install"; not in the Plugins detail) |
| update not listed yet | clock | `info` | Not on the team's list yet | {old} keeps running until the team lists {new}, or until you approve it yourself. |
| standard plugin | anvil | none | Part of Anvil | Comes with Anvil itself. |

- The tone colours the icon and nothing else: the title stays `text` and the line
  `text_weak` (UX change 4). "None" draws the icon in `text_weak`.
- The repository and the commit are links (`<repository>` and `<repository>/tree/<commit>`),
  and so is a declared URL; they replace the button "Open its repository".
- Where the card says the team advises against the action (withdrawn, blocked), the dialog's
  buttons follow (§ Components, "Dialog"): Cancel primary, a danger "Approve anyway" or
  "Install anyway", for a blocked hash enabled only once the card's checkbox is ticked.
- The impersonation banner and "Anvil would still skip it" stay as they are, under the card.

## Shell

Decided on 2026-11-14 as variant B1 of the throwaway page
`tools/manager/prototype/app-shell.html` (branch `prototype/app-shell`), built in
`tools/manager/app/main.cpp`, `manager_app.cpp` and `sidebar.cpp`.

- **The system's title bar, in Forge's colours.** The Manager keeps the Windows caption,
  so snapping, the system menu and the caption buttons behave as everywhere else. It asks
  for the caption's dark mode (Windows 10 20H1 and later) and, on Windows 11, for the
  caption in `window` with `text` and a `line` border (`DwmSetWindowAttribute` 35, 36, 34)
  and round corners, so the title bar and the window read as one surface. The window class
  carries the anvil icon (`app/anvil.ico`, the mark of anvil-website's favicon) for the
  caption, the taskbar and Alt+Tab, and a `window` background, so no white shows before the
  first frame or while resizing. A caption drawn by the app (borderless, its own buttons)
  was rejected: it loses Snap Layouts and accessibility for little gain.
- **A sidebar replaces the seven tabs.** 11.8 font sizes wide on `background`, a `line` at
  its edge. On top the primary button "Play EU4", under it the game in `text_weak` ("Steam
  1.37.5", the folder and the `eu4.exe` build in its tooltip) with "Change...". Then the
  pages a player uses (Anvil, Plugins, Catalog), the heading "Tools" over Benchmark, Crashes
  and Log, and About at the bottom. Each entry has a line icon drawn with `ImDrawList` (no
  font needs it, as with the status glyphs).
- **A rail when narrow.** Below 53 font sizes of width (about 900 px at 100 %) the sidebar
  folds to 3.3 font sizes: the icons alone with their names in tooltips, a play triangle
  for Play EU4, "..." for Change, a line instead of the heading and the counts as corner
  glyphs. The Plugins list and detail keep their room down to the window's minimum of 720 px.
- **The page.** It scrolls on its own. It starts with the notices that concern every page
  (a build Anvil does not know, the game running, a benchmark series running, Anvil not
  loaded at the last start), then the page title. While a series runs, every entry but
  Benchmark is disabled.
- **Before the shell**, while no game folder is chosen or it cannot be read, the page fills
  the window with "Anvil Manager" and its version as its title.

## UX changes that come with it

1. **One primary action per view**, in ember: the player sees at once what a dialog or a card
   wants from them.
2. **The selection is a bar plus a tint** rather than a solid fill, so a selected row that is
   also greyed out or needs attention keeps its own state visible.
3. **The detail header stays put** while the modules scroll.
4. **Warning text is not written in yellow.** A banner says its state with its bar and its
   glyph; the text is body text, readable at length (the approval card was yellow from top to bottom).
5. **Shapes for states** (§ Status), so the list reads in greyscale and for colour-blind
   players.
6. **The keyboard cursor is ember and 2 px**, easy to see on the warm surfaces.
7. **The overlay is more opaque** (97 %) and keeps its body text off pure white, so it reads
   over a bright map without glare.
8. **What acts at once is a toggle**: the plugin's in the header, a module's and a yes/no
   setting's smaller. "Where it runs" loses its Off wherever a toggle says the same.
9. **The list says the usual once** (review of 2026-11-14 below).

## Review of the list and the overlay, 2026-11-14

The overlay's list (248 px wide in an 820 px panel) was read entry by entry in the prototype,
in an ironman game, against the `/ui-ux-pro-max` rules on visual hierarchy, primary action,
truncation and compact labels.

| Found | Change |
|---|---|
| Every entry said "on in this game"; next to a long name the word wrapped under it, so rows had two or three lines at random. | The glyph says "on"; the second line is a summary. Entries are two lines, always. |
| Lodestone had three lines: "kept out of this game", "its author keeps it out of ironman", "changes the game". | One phrase: "▲ kept out of ironman". The full reason is in the detail's header. |
| The "From mods" header ran to three lines ("3 plugins in 3 enabled mods, 2 wait for approval, 1 cannot load"), repeating what its entries said. | "From mods (3) ▲ 2 ✕ 1". |
| Versions ("0.0.0") on every entry, needed only for an update. | In the detail and the tooltip; in the phrase when an update waits ("update 1.1.0 waits for approval"). |
| Every module row in the overlay said "on in this game", and every setting "applies at once". | Rows say only exceptions ("off in this game", "applies at the next start"); one line above says the rule. |
| "Where it runs" said "Kept out of ironman and multiplayer" and then "Its author keeps it out of ironman and multiplayer". | Each mode is named once, as the player's or as the author's choice. |
| "2 plugin(s) or module(s)". | Real plurals: `trn()` picks each language's form (one and other; one, few and many in Polish; one form in Chinese, Japanese and Korean). |

## Review of every page, 2026-11-15

A fresh review of the Manager's pages in English, German at 150 %, Japanese, a narrow window
and the Anvil page's dialogs, against the Plugins page and this document. What it found, and
what changed in Anvil 1.23.0:

| Found | Change |
|---|---|
| Repair, Install Anvil, Replace and the Catalog's Install and Update open a dialog without "...". | "Repair...", "Install Anvil 1.23.0...", "Install...", "Update..." (ui-guidelines §4). |
| The plan dialogs cut the folder off at their edge ("6 change(s) in C:\Users\…"), inside a fold. | The folder on its own wrapped line, broken after its separators; "6 changes" open when there are eight or fewer. |
| The Plugins and Crashes lists drew their selection without the ember bar, and their names in regular weight. | One list row for both (`list_row`, `draw_strong`), as the sidebar draws its page. |
| "1 setting(s)", "6 change(s)", and a line under "From mods" that repeated the header's counts. | Real plurals; the line is gone. |
| Japanese wrapped only at 、 and 。, leaving lines short, and some kanji of the Catalog were drawn in Windows' font, larger than the rest. | Lines break between any two CJK characters, with kinsoku (`src/ui/line_breaks.hpp`); the CJK fonts carry the Catalog's texts too. |
| About named the overlay's setting "Check for new Anvil releases" in English in every language. | Each catalog quotes the overlay's own words, and a test checks that they agree. |
| The crash report looked like a field to type in; the log was on `panel`. | Both are the code view on `bg0`. |
| "Also remove my plugins, their settings and data, crash reports and logs" deleted them with no warning. | "Remove my data too", what it covers under it, and a warning banner while it is ticked. |
| An unticked checkbox's outline was `border`, 1.9:1. | `control_outline`, 3.6:1. |
| In the overlay, five layers above the list (the build, Restart, a panel's checkbox, "Warnings (1)" folded, the approval banner) left the list two rows; the detail's scrolling part shrank to a sliver under a long approval; names were in regular weight; the build showed as "eu4-1.37.5-steam-win64"; a row's line ran under the list's edge. | One status line (Anvil, Steam 1.37.5, "Panels:" with their switches, Restart game... at the right); start-up warnings as a banner line with Show; the approval as one banner shared with the Manager, without the reason that repeats it and with "Open its repository"; the detail scrolls as one under its header; Segoe UI Semibold in the overlay; "…" and a tooltip in list rows; the plugin toggle at a fixed place at the header's right (it moved with the name's width); "Crashes" as in the Manager; a larger first window. |
| Notices above a page were coloured text with small buttons; text buttons at the start of a line sat 8 px in; the Benchmark listed eight green checks and said "per arm". | Banners with text buttons; text buttons line up with the text; one "Ready: all 8 checks pass" that unfolds, and "without and with the plugin". |

## Review of the switches, 2026-11-15

The plugin's toggle, the modules' checkboxes and the yes/no settings, read against the
`/ui-ux-pro-max` rules on keyboard reach, a control's 3:1 outline, distinct states and
progressive disclosure. Twelve layouts of the modules were tried on the throwaway branch
`prototype/module-toggles` (`ANVIL_PROTO_VARIANT`); the player chose C11 (rows that open,
hairlines, the chevron at the right) without "where it runs" on the row.

| Found | Change |
|---|---|
| Tab never reached the plugin's toggle: an `InvisibleButton` without `EnableNav`. | The toggle takes the keyboard; Enter or Space flips it. |
| Off, the toggle's outline was `border` (1.9:1) and its white knob was the brightest thing in the header. | `control_outline` (3.6:1) and a `text_weak` knob; it brightens on hover and darkens while pressed. |
| Disabled, the toggle faded twice (`BeginDisabled` and its own alpha); its knob's margin stayed 3 px at 200 %. | It fades once; the margin grows with the scale. |
| A module's checkbox hung in the left margin, rows that change the game had none, and their Off sat in a segmented control: three controls for one decision, at three places. | Every module is one row with a small toggle under the plugin's; "where it runs" lost its Off and sits in the open part. |
| Yes/no settings were a plain checkbox in the Manager and an outlined one in the overlay. | The compact toggle in both. |

## What came from `/ui-ux-pro-max`, and what did not

- Taken: contrast of at least 4.5:1 for text and 3:1 for the focus ring, a visible keyboard
  cursor, labels next to fields, semantic colour tokens defined once, the dense spacing
  scale for a tool, and hover feedback on every control.
- Not taken: its generated design system was a landing-page pattern with a neon purple and
  rose palette and the display fonts Russo One and Chakra Petch. That suits a game's
  marketing page, not a settings tool drawn over a game, and adding fonts would grow the
  installer and miss the CJK fallbacks. Its palette search had no dark warm palette; the Forge
  palette is our own, checked for contrast above. Its motion advice (scroll reveals,
  transitions) does not apply to an immediate-mode UI redrawn every frame.

## Rollout

Two steps, both in Anvil 1.23.0 (decided on 2026-11-14: the whole of ADR 0013 ships in
1.23.0, so the player sees the new style and the new Plugins tab in one release):

1. **Anvil 1.23.0: the style.** `use_dark_colors()` in `src/ui/imgui_colors.hpp` becomes
   `use_anvil_style()`: the colours and the style variables above, the named colours (`kGood`,
   `kWarn`, `kBad`, `kInfo`, `kEmber` and the surfaces) as constants the two apps share, and
   `primary_button()` for the main actions there are today (Approve, Install, Download, Save,
   Restart now). The Manager and the overlay call it in place of their own style lines.
   ui-guidelines §3 says the colours are defined once there; only the values change.
2. **With the view model of ADR 0013:** what needs the new list and detail: the plugin
   toggle, the status glyphs, the two-line list entries, the detail header and the "where it
   runs" segmented control, drawn by `src/ui/plugin_widgets.hpp` for both apps.
3. **The shell B1** (decided on 2026-11-14, also for 1.23.0), in four pull requests: the
   caption, the icon and the sidebar with Segoe UI Semibold for page titles (§ Shell); the
   shared components of `forge_widgets.hpp` with the Plugins page, Anvil, Crashes, About, the
   first start and the dialogs drawn in them, and "page" for "tab" in the texts; the Catalog
   (cards), Benchmark (a segmented control for the series), Log (levels) and a monospace font
   for logs and crash reports; the overlay's badge, notices, crash report and log.

Each step's pull request has screenshots before and after (ui-guidelines §7).

## Decided

- The accent is ember (`#e8853d`), as in the prototype (2026-11-14).
- The overlay looks like the Manager, not like the game's own interface (2026-11-14).
- The Manager's shell is B1 (2026-11-14): the system's title bar in Forge's colours with the
  anvil icon, and a sidebar with Play EU4 on top that folds to a rail when narrow (§ Shell).
  Not chosen: B2, a 72 px rail with names under the icons and the game in a header above the
  page, and B3, a 230 px sidebar with a state line under each entry.
- The team's list's components (2026-12-02, prototyped in
  [#645](https://github.com/happy-dwarf-team/anvil/issues/645) on a throwaway page, ADR
  0016): the origin card, the five new glyphs, the danger button, fact chips, the footer
  line, the Details fold, the "Needs a look" strip, and dialog buttons at the right with
  Cancel first. They ship with the team's list's implementation
  ([#662](https://github.com/happy-dwarf-team/anvil/issues/662)); design §14 and §15 say
  which screens use them and with what words.
- Forge 2 (2026-12-03, prototyped on the boards of
  [ui-prototype/forge-2/](ui-prototype/forge-2/README.md)): a wider ramp of surfaces and a
  type scale of four sizes, three weights of button, pills for filters and filled tags for
  facts, the Overview page with the Anvil update as a card, a modules view with a profile
  card, filters and settings under their module, the same view in the overlay, notices with a
  limit and a history, and a title bar that follows the window's activity.
  [ui-forge-2.md](ui-forge-2.md) holds the decisions, the changes to each view and the order
  to build them in. Not chosen: a title bar drawn by the app (shell B1 of 2026-11-14 stands).
