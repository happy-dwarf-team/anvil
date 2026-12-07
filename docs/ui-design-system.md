# Forge: a design system for the Manager and the overlay (proposal)

Status: decided in parts (§ Decided). The style, the Plugins tab's components and the
Manager's shell (§ Shell) ship in Anvil 1.23.0 (§ Rollout); the rest is a proposal. The skin
was tried as "Skin: Forge" on the throwaway page `tools/manager/prototype/module-switches.html` of the branch
`prototype/module-switches` (variant B5; the button in the bottom bar switches between today's
colours and Forge). It changes how things look, not the rules: [ui-guidelines.md](ui-guidelines.md)
still says what is shown and when.

A second round, Forge 2, was accepted on 2026-12-03: [ui-forge-2.md](ui-forge-2.md). Its
first step (colours, type and components) is built, and the sections Colours, Shape and
spacing, Type and Components below describe it. The other steps change the rest of this
document as they land.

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

The colours of Forge 2 ([ui-forge-2.md](ui-forge-2.md) §3), in `src/ui/imgui_colors.hpp`.
Contrast is WCAG contrast; text needs 4.5:1 and a control's outline 3:1.

| Token | Constant | Hex | Use | Contrast |
|---|---|---|---|---|
| `bg0` | `kBackground` | `#0b0a09` | behind the window, the code view, the sidebar | |
| `window` | `kWindow` | `#121110` | `WindowBg`; the track of an off toggle, a box, a segmented control | |
| `panel` | `kPanel` | `#211f1c` | `ChildBg`, `PopupBg`: cards, panes, dialogs | 1.15 on `window` |
| `raised` | `kRaised` | `#2b2824` | banners, the current tab, table headers, a hovered row | 1.12 on `panel` |
| `frame` | `kFrame` | `#34302b` | `FrameBg`, `Button`: plain buttons, fields | |
| `frame_hovered` | `kFrameHovered` | `#3e3934` | `FrameBgHovered`, `ButtonHovered` | |
| `frame_active` | `kFrameActive` | `#48423c` | `FrameBgActive`, `ButtonActive` | |
| `line` | `kLine` | `#3d3833` | `Separator`, a card's hairline, `TableBorderLight` | 1.63 on `window` |
| `border` | `kBorder` | `#625c54` | `Border`: windows, buttons, fields; the scrollbar's grab | 2.85 (decorative) |
| `border_hovered` | `kBorderHovered` | `#8a8379` | the scrollbar's grab under the mouse | |
| `control_outline` | `kControlOutline` | `#8a8379` | the outline of what can be switched or ticked: an off toggle, a box, a filter chip | 5.0 on `window` |
| `text` | `kText` | `#ece8e1` | `Text` | |
| `text_weak` | `kTextWeak` | `#b6b1a8` | secondary text, "off", counts, section labels | 8.8, 7.7, 6.9, 6.1 on window, panel, raised, frame |
| `text_dim` | `kTextDim` | `#a19b92` | `TextDisabled`, placeholders, meta lines | 6.8, 6.0, 5.3, 4.8 |
| `ember` | `kEmber` | `#e8853d` | the solid button, an on toggle, a ticked box, the selection bar, `NavCursor`, `TabSelectedOverline` | 6.2 on `panel` |
| `ember_hovered`, `ember_active` | `kEmberHovered`, `kEmberActive` | `#f09a57`, `#d0702a` | ember under the mouse and while pressed | |
| `on_ember` | `kOnEmber` | `#1a1209` | text, ticks and knobs on ember | 6.9 on ember |
| `tonal` | `kTonal` | `#f6b98a` | the text of a tonal button and of a selected chip or segment | 9.6 on `panel` |
| `sel` | `kSel` | ember at 14 % | the fill of a selected row, chip, segment and nav entry (`Header`) | |
| `tint` | `kTint` | ember at 12 % | the fill of a tonal button | |
| `good` | `kGood` | `#6cc48a` | loads, allowed | 7.8 on `panel` |
| `warn` | `kWarn` | `#e5c04b` | needs a look, kept out of this game | 9.4 |
| `bad` | `kBad` | `#f0776b` | failed, cannot load | 5.9 |
| `info` | `kInfo` | `#8ab4ea` | waits for the next start, text buttons | 7.7 |

A tone tints what it marks: a tag and an icon square fill with their tone at 12 to 15 %, and a
banner takes a 1 px border of its tone at 35 to 45 %. White text on ember reaches only 2.7:1,
so text on the solid button is `on_ember`.

Ember and warning are both warm. They stay apart because ember is only ever on controls and
warning only ever on words, glyphs and a banner's border and icon, and every warning carries its
word and its ▲ (ui-guidelines §3).

## Shape and spacing

One style for both apps, `use_anvil_style()` in `src/ui/imgui_colors.hpp`, at a scale of 1 and
a body text of 19 px. A length of N px in the prototype's `forge.css` is `px(N)`: N/19 of the
font size.

| Style variable | Forge 2 |
|---|---|
| `FramePadding` | 12, 6.5: a button and a field are 32 px high |
| `ItemSpacing` / `ItemInnerSpacing` | 8, 7 / 7, 4 |
| `WindowPadding` | 14, 14 (a card's is 16) |
| `FrameRounding` | 6: a button and a field |
| `ChildRounding` / `WindowRounding` | 10: a pane, a card, a banner, a notice |
| `PopupRounding` | 12: a dialog |
| `GrabRounding` / `TabRounding` | 4 / 6 |
| `FrameBorderSize`, `WindowBorderSize`, `ChildBorderSize`, `PopupBorderSize` | 1 |
| `ScrollbarSize` / `ScrollbarRounding` | 12 / 12 |
| `TabBarOverlineSize` | 2 |
| `SeparatorTextBorderSize`, `SeparatorTextAlign`, `SeparatorTextPadding` | 1; 0, 0.5; 0, 4: a section label's text at the left, its hairline to the right edge |

A tag and a checkbox are rounded 4, a row 7, a chip is a full pill. All of them pass through
`ScaleAllSizes`, as before. The Manager opens at 1280 × 840 px at 100 % and can be made as small
as 720 × 480; its sidebar is 12 font sizes wide, its rail starts below 53.

## Type

Four sizes and two weights ([ui-forge-2.md](ui-forge-2.md) §4). ImGui's font size is the height
of the face, 1.33 of the em for Segoe UI.

| Role | Size | Code |
|---|---|---|
| Page title | Segoe UI Semibold 29 px | `title()`; a dialog's title uses the heading |
| Heading | Semibold 21 px | `heading()`: a card's or a dialog's title, the plugin's name in the approval prompt |
| Body | Segoe UI 19 px | text, labels, controls |
| Body, strong | Semibold 19 px | `strong()`, `draw_strong()`: a name on a row, a tonal or danger button's label |
| Meta | 16 px | `begin_meta()`/`end_meta()`, `meta_size()`: tags, second lines, hints |
| Mono | Consolas 16 px | `begin_mono()`, `code_text()`: logs, crash reports, file lists |

- Since ImGui 1.92 a font draws at any size. Each app loads Segoe UI and Segoe UI Semibold once
  at the body's size (`g_body_size`) and draws them at the sizes of the scale; Consolas is
  loaded at its own. The CJK fonts stay merged into each at 1.12 of its size. The Manager
  multiplies every size by the display scale, the overlay by its `scale` setting.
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
| **Sidebar entry** | 36 px high, a line icon and the page's name, the full width of the sidebar; hover and selection as a list row (`sel` with a 3 px ember bar). What waits on the page is a pill at the right: on Plugins one number, the plugins in the "Needs a look" strip, in `bad` when one is withdrawn for a security problem or known to be harmful and in `warn` otherwise; "● 1" in `info` for catalog updates; its meaning in the tooltip. |
| **Tabs** (overlay) | Flat text in `text_weak`; the current tab is `raised` with an ember overline (`TabSelectedOverline`) and `text`. A tab that needs attention keeps its count ("Plugins · 2 need a look"). |
| **Page title** | Segoe UI Semibold at 29 px (`title()`), `text`, at the top of the page under its notices. |
| **Primary button** | The solid button (`primary_button`): ember with `on_ember` semibold text, 32 px high, radius 6. One per screen: "Play EU4", the confirm button of a dialog, "Approve...". Always the safe main action: where the team advises against the action (a withdrawn version, a plugin known to be harmful), Cancel is the primary. |
| **Secondary button** | The plain button: `frame` with a 1 px `border` outline, `text`. Everything else, Cancel included. Two more weights sit beside it: the tonal button (`tonal_button`: `tint`, an ember border, `tonal` semibold text) for a page's own main action, quieter than the one solid button of the screen; and the ghost button (`ghost_button`: no frame until hovered, `text_weak`) for "Not now" and "Later". |
| **Danger button** | Transparent, a 1 px `bad` outline and `bad` semibold text (5.5:1 on `raised`); under the mouse and while pressed `bad` at 12 % over the surface, so the text keeps 4.7:1. For an action that takes something away or goes against the team's advice: "Revoke...", "Approve anyway", "Install anyway", "Keep it". Never the primary, at most one per view; disabled, it fades by `DisabledAlpha` like any control (the blocked case waits for its checkbox). |
| **Text button** | No frame, `info` text: "More", "Clear", "Reset settings (2)...", "Revoke approval...". |
| **Toggle** | For what acts at once (ui-guidelines §5). A round track with a round knob, in a cell of the frame's height so it lines up with buttons and text, and its state as a word after it where nothing else names it (`text` while on, `text_weak` while off). Two sizes: 46 × 26 px for the plugin's own switch in the detail's header, 38 × 22 px for a module's row and a yes/no setting (there with its label after it instead of the word). On: an ember track (darker while pressed) and an `on_ember` knob. Off: a `window` track with a `control_outline` outline (5:1) and a `text_weak` knob, both brighter on hover. In the Manager, Tab reaches it and Enter or Space flips it, with the ember keyboard cursor around it (the overlay has no keyboard navigation). Disabled, it fades once, by `DisabledAlpha`. |
| **Module row** | One line: the name in semibold (`text_weak` while off), its facts in `text_weak` ("2 settings", "changes the game" and kept opt-ins such as "allowed in multiplayer" while off; "1 changed" and "at the next start" in `info`), a chevron (› closed, ⌄ open), then the compact toggle with its word, its track under the plugin toggle's. The whole row opens and closes; hover is `frame_hovered`, neutral, since opening a row selects nothing. A `line` hairline parts the rows. The facts end in "…" before the chevron and are left out when fewer than a few letters fit; the tooltip has the name, the facts, what it does and the id. Open, it shows what it does, where it runs (a segmented control without Off, while it is on) and its settings under the name. |
| **Checkbox** | For a choice confirmed later with a button, or a view option in a dense line. `checkbox()` draws it: an 18 px box of radius 4 on `window` with a 1.5 px `control_outline` (5:1, so an unticked one still reads as a control), with what it covers in weak text under its label, aligned with it; ticked, an ember box with an `on_ember` tick. The box and its label are one item the height of a frame; Tab reaches it and Space ticks it. |
| **Segmented control** | Segments 26 px high in a 2 px inset on `window` with a `border`, radius 7; the chosen segment has the `sel` fill, an ember inner line and `tonal` semibold text, the others `text_weak`, `text` under the mouse. |
| **Input and combo** | `frame` with a `border` outline that brightens on hover; the caret is ember (`InputTextCursor`). |
| **List row** | Two lines, always (ui-guidelines §5), in the Plugins list and the Crashes list alike: a status glyph in a column of its own, the name in semibold and an `info` dot when something waits; under it one phrase, in `text_weak` for a summary and in the state colour for an exception. A line that does not fit ends in "…" and the tooltip has it whole. Hover `raised`, the section headers' too; the selection is `sel` with a 3 px ember bar at its left edge. |
| **Section header** in the list | Small text in `text_weak` on no fill, a count in a `frame` pill, and "▲ 2" / "✕ 1" in the state colours when entries need attention ("From mods (3) ▲ 2 ✕ 1"), brighter on hover. |
| **Group header** in the detail | Semibold `text`, a fold arrow, "n of m on", a `line` rule to the right. |
| **Detail header** | The name in semibold at 17 px with version and id under it in `text_weak`; at the right Reset and Remove as secondary buttons, a `line` separator, then the plugin toggle at the right edge in a place as wide as its longer word, so it does not move from plugin to plugin or when clicked. A name that does not fit ends in "…"; on a pane too narrow for both, the buttons and the toggle take the next line, still at the right. Under it, in the overlay, the plugin's state when it is an exception, with its glyph ("▲ kept out of this game: its author keeps it out of ironman"). It stays at the top of the detail (a fixed part above `BeginChild`), so the plugin being changed is always named; everything under it (facts, banners, description, modules, settings) scrolls as one, so a long approval banner never squeezes the settings into a scroll area of their own. |
| **Tag and chip** | A control and a fact have different shapes. A filter chip (`chip`) is a pill 30 px high with a `control_outline` border on `frame`; on, `sel`, an ember border and `tonal` text. A tag (`tag`) is a fact: 22 px high, radius 4, no border, in the meta size, `text_weak` on a 7 % white fill; the "changes the game" tag is `warn` on the warning's tint. |
| **Fact chips** | Tags in a row, in place of a bulleted list of facts, under the origin card of the approval prompt and the install dialog: "Doesn't change the game" (weak) or "Changes the game" (`warn` word and outline), for a plugin outside the team's list "Its own claim: doesn't change the game" or "Its own claim: changes the game" in the same looks (ui-guidelines §5), "{n} modules", "{n} game hooks" (`trn`). They wrap onto a second line rather than being clipped. A chip may carry a tooltip that explains it when the page states its rule visibly (ui-guidelines §4); a chip is never a button. |
| **Origin card** | Where a plugin comes from and what the team's list says about it (§ Origin card): in the approval prompt, the zip install dialog and the Plugins detail, always the same component. `panel` with a `line` hairline, as high as its contents, as a card: an icon of the case at the text's height in a column of its own, a semibold title in `text`, one line in `text_weak` that wraps under the title and not under the icon, and under it the list's reason as a short quote (`text`, a `line` bar at its left) when there is one. Its links (repository, commit, the author's URL) are text buttons inline. A case that needs a choice adds it inside the card, under the reason: the checkbox of a blocked hash. |
| **Footer line** | One quiet line at the foot of the approval prompt and the install dialog, above the buttons: a PC icon and "Plugins run inside the game with full access to your PC." in `text_weak`. It replaces the native-code banner there. |
| **Details fold** | A fold arrow and "Details" in `text_weak`, closed by default, opening facts (§ Facts): the plugin's ID, its mod with the Workshop id or "local mod", the full folder hash. What an author or a bug report needs, kept out of the decision. |
| **Pill strip** | The "Needs a look" strip above a list (ui-guidelines §2): a banner in the `warn` tone (its bar and glyph) whose content is a wrapping row of pills, each an icon of its case and a name (with the version that waits), a button that selects its item; hover `frame_hovered`, the selected item's pill ember at 16 %. The pills run from the most serious case; a line in `text_weak` may close the strip (a failed download of the list). Not drawn while it holds neither. |
| **Banner** | `raised`, radius 10, as high as its contents and at least as high as its icon, with a 1 px border of its tone (35 % for information and good news, 40 % for a warning, 45 % for a failure) and the tone's glyph (§ Status; a dot for information) in a 32 px square of radius 8, tinted with the tone at 14 %. The text stays `text` and wraps under itself, not under the square. Its actions sit inside it, after the text. Every notice of a page is one: a warning, a refusal, an update, a crash. |
| **Notice** (overlay) | 400 px wide at the right of the screen, 16 px from its edges, `panel` at 97 %, radius 10, a 1 px `border` (in `bad` at 55 % for an error, `warn` at 50 % for a warning), 12 px of padding. The tone's icon in its square at the left, the title in semibold beside it, a ghost close button with a cross at the right; its lines in `text_weak`, the rows of the grouped start notice, then its steps: the first step of a decision tonal, the others plain, "Later" a ghost button. One that closes by itself has a 3 px bar at its bottom, `text_weak` on `line`, for the time left, and after its steps "Closes in 9 s. It stays in Notices." in the meta size; the time stops while the pointer is over it and while the game is in the background. The grouped start notice says "It stays until you close it." At most three stand, 10 px apart; the rest wait behind one pill 40 px high under them, a bell and "2 more in the Anvil panel", which opens the panel's Notices tab. That tab keeps every notice of this start in a card, those that closed too, newest first, with its steps but without Later. |
| **State row** | A glyph and one line beside it, outside a banner: a state that is no exception ("You have the latest release", "No crash reports"). |
| **Card** | `panel` with a `line` hairline, radius 10 and 16 px of padding, as high as its contents: one thing to choose among several (a game copy on the first start; the Catalog's entries). A Catalog card is drawn like a list entry: the state's glyph in its own column, the name in semibold with the version and its tags, what it does, its state, then Install or Update as a secondary button (a page of several cards has no primary) and its links as text buttons. |
| **Code view** | A log or a report in Consolas on `bg0` with a `line` hairline; its text can be selected and copied, but it does not look like a field to type in. |
| **Facts** | Names in `text_weak` in a column of their own and values in `text` beside them ("Anvil 1.22.0", "eu4.exe", "Folder"). |
| **Dialog** | `panel` with a `border`, rounded 12, the screen dimmed by `ModalWindowDimBg` at 66 %, no title bar: the title in semibold at the heading's size inside. The buttons sit in a row at the right, Cancel first and the action last ([Cancel] [Approve]); where the team advises against the action, Cancel is the primary and the action a danger button ([Cancel] [Approve anyway]). Notices inside it are banners. A question about a plugin (the approval prompt, the zip install dialog) has a caption in `text_weak` instead of the title, and the name and version as the title under it, at the heading's size. |
| **Overlay window** | `window` at 97 % opacity, rounded 8, a 2 px ember line at the top of its title bar instead of the blue title bar. |
| **Scrollbar** | No track; the grab in `border`, `border_hovered` on hover, ember while dragged. |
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
  caption in `bg0`, the sidebar's colour, so the title bar and the sidebar make one frame
  around the page (`DwmSetWindowAttribute` 35), and round corners. Its border and title follow
  the window's activity, set again on `WM_NCACTIVATE`: `border` and `text` while it is
  active, `line` and `text_dim` while it is not (34, 36). Windows 10 ignores these, so the bar
  keeps the system's dark colour there. The window's title puts the running work first
  ("Benchmark series running - Anvil Manager"), and its taskbar button shows the work's
  progress (`ITaskbarList3`): a benchmark series today, an install with the update card.
  `tools/manager/app/window_chrome.cpp` holds these for the later steps. The window class
  carries the anvil icon (`app/anvil.ico`, the mark of anvil-website's favicon) for the
  caption, the taskbar and Alt+Tab, and a `window` background, so no white shows before the
  first frame or while resizing. A caption drawn by the app (borderless, its own buttons)
  was rejected: it loses Snap Layouts and accessibility for little gain.
- **A sidebar replaces the seven tabs** (Forge 2, step 3). 12 font sizes wide on
  `background`, a `line` at its edge. On top the solid button "Play EU4" ("EU4 is running"
  while the game runs), under it one state line at the meta size with its tone's glyph
  ("Nothing waits for you", "4 plugins need a look"). Then three groups of entries parted
  by a gap and no heading: Overview, Plugins, Catalog; Crashes, Benchmark, Log; About. An
  entry carries a counter when something in it waits: Overview 1 while it offers an Anvil
  update, Plugins the plugins that need a look, Catalog its updates, Crashes 1 when the last
  start crashed. The foot names the game and the installed Anvil in `text_dim` ("EU4 1.37.5,
  Steam", the folder in its tooltip, and "Anvil 1.28.0", or "Anvil 1.28.0 · update ready"
  while an update is offered); the game's "Change..." is on Overview. Play EU4 yields to the
  update card: plain while the card offers the update or runs it, and off while it runs. Each entry has a line icon drawn
  with `ImDrawList` (no font needs it, as with the status glyphs).
- **A rail when narrow.** Below 53 font sizes of width (about 900 px at 100 %) the sidebar
  folds to 3.3 font sizes: the icons alone with their names in tooltips, a play triangle
  for Play EU4, a line between the groups and the counts as corner glyphs; the state line
  and the foot are left out. The Plugins list and detail keep their room down to the
  window's minimum of 720 px.
- **The page.** It scrolls on its own, with 20 by 24 px of padding. It starts with the
  notices that concern every page (a build Anvil does not know, the game running, a
  benchmark series running, Anvil not loaded at the last start), then the page title.
  While a series runs, every entry but Benchmark is disabled.
- **Overview** is the first page and has no page title: its headline is one.
  1. The headline: the state's glyph in a 48 px square of its tone, the title at the
     title's size ("Ready to play", "Ready, with 4 things to look at", "EU4 is running",
     "Anvil is not installed", "Cannot check the plugins") and one weak line ("Anvil 1.29.0
     is installed for EU4 1.37.5 (Steam). 12 plugins load at the next start.", or why the
     plugins cannot be checked). An installation that differs from this Manager's package
     counts as one thing to look at, so "Ready to play" never stands over its banner.
  2. While the game folder has an Anvil of another version, the update card ("Update card",
     below). Else, while this Manager's Anvil is not installed complete, the banner that
     installs, repairs or replaces it, with its solid button. Then the release check's
     question while it is unanswered.
  3. Three counts in `panel` tiles: the plugins that load, those that change the game, those
     that need a look.
  4. **Needs a look:** a card whose first row is the Anvil update the player put aside with
     "Not now" ("Anvil 1.29.0 is ready to install", "This Manager carries it. The game still
     starts with 1.28.0.", a tonal "Update..." that brings the card back), then one row per
     plugin of the strip (`needs_look`): the tone's
     square, a semibold title ("Trade Fix 1.3.0 was withdrawn"), a weak line that says what
     it means and what still happens, and a tonal "Review" that opens the plugin on Plugins.
  5. **Since last time:** the last start's crash ("Open the report"), a plugin update in the
     catalog ("Open the catalog") and a newer Anvil ("Open its page"), each with one button;
     "Nothing new since the last start." when there is none. The last start crashed when the
     newest crash report is younger than `last-start.toml`.
  6. **At the next start:** a glyph and a line each for what loads (and how many of them
     come with Anvil), what changes the game, what waits for approval, whether the team's
     list approves for the player, safe mode and what the start writes first. These lines
     stood above the Plugins list. Under them "In multiplayer every player needs the same
     plugins that change the game." and "Open Plugins".
  7. **Installation:** the facts Game (with "Change..."), Folder, Anvil, Loader and Team's
     list, the Start menu entry, then "Repair...", "Open the folder" and, quiet at the right
     in `bad`, "Uninstall...".
- **Before the shell**, while no game folder is chosen or it cannot be read, the page fills
  the window with "Anvil Manager" and its version as its title.

## Update card

The Anvil update (Forge 2, step 4; `tools/manager/app/update_card.cpp`). The card stands under
Overview's headline while the game folder has an Anvil of another version than this Manager
carries. It replaces the install banner and its dialog for that case: the plan's writes are
behind "Show the file changes" on the card, and Repair and Uninstall keep their dialogs.

| State | The card shows |
|---|---|
| Ready | A `panel` card with an ember edge. "Update Anvil to 1.29.0", the tag "1.28.0 → 1.29.0" at the right, "The game folder has Anvil 1.28.0. This Manager carries 1.29.0.". Two columns, one under the other in a narrow window: "New in 1.29.0" (the first three lines for players of the releases after 1.28.0, from the package's `whats-new.json` in the player's language, and "All changes", which opens the release page) and "What the update does" ("Replaces version.dll, the Manager in the game folder and the 8 plugins that come with Anvil.", "Keeps your 5 plugins, their settings, your approvals and anvil.toml.", and "All 5 of your plugins say they work with Anvil 1.29.0." or, in `warn`, the ones whose `anvil` range leaves 1.29.0 out). The solid "Update to 1.29.0", a ghost "Not now", the hint "Takes a few seconds. Until then the game starts with Anvil 1.28.0." and "Show the file changes", the plan's writes in mono |
| Blocked | The same while EU4 runs from the folder: the button off, the warning row "EU4 is running from this folder. Close the game, then update." and the hint "The running game keeps Anvil 1.28.0 until you close it." |
| Running | A plain card: "Updating Anvil to 1.29.0", the folder, a 6 px progress bar and the steps in the order they run, each with its glyph: "The game is not running", "Anvil's other files: 3 of 3", "Plugins that come with Anvil: 5 of 8", "Anvil Manager in the game folder", "version.dll" (written last, so an update stopped on its way leaves the game on the Anvil it had), "Check of the installed files". Under them "Don't close this window. The Manager's button on the taskbar shows the progress too.". The window's title reads "Updating Anvil - Anvil Manager" and the taskbar button shows the progress |
| Done | A `good` banner: "Anvil 1.29.0 is installed" with the tag "updated just now", "The game starts with it from now on.", "Your 5 plugins, their settings and your approvals are as they were.", "Nothing changes in the game until you play.", the tonal "What's new in 1.29.0", which unfolds every line since 1.28.0, and "Close" |
| Newer | A `warn` banner: "The game folder has a newer Anvil", the tag "1.30.0 installed", "Anvil 1.30.0 is installed. This Manager carries 1.29.0.", "Installing from this Manager would go back to 1.29.0." and, when the game folder has another Manager, "Use the Manager of 1.30.0 instead: its copy is in the game folder, and the Start menu opens that one." with the tonal "Open the Manager in the game folder" (this Manager closes). "Go back to 1.29.0...", quiet in `bad`, opens the install dialog, which confirms |
| After Not now | No card. The first row of Needs a look offers it again; the Manager remembers the version in `manager.toml` (`update_not_now`), so a Manager that carries another version offers that one |

The update runs `apply_plan` on a worker, one step of the plan at a time; the pages are read
only meanwhile (the write gate's "Anvil is being updated in this folder."), every page but Overview
is locked, the game folder cannot be changed and the window does not close. A step Windows
refuses ends it with the message and "Retry as administrator", as the install does. After
the last step the worker reads the folder again; files that still differ from the package end
it with a message that names Repair.

Not built yet: the line about the team's list and "See the team's list" in Done, and the line
that a Manager started from the Downloads folder can be deleted.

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
