# Forge 2: the prototype's sources

The boards the second design round was decided on (2026-12-03). [../../ui-forge-2.md](../../ui-forge-2.md)
says what was decided and how to build it; these files are the source of every colour, measure,
layout and English string it refers to. Nothing here is built into Anvil or shipped.

## Reading them

- [`forge.css`](forge.css) is the design system: the colour variables in its first rule, then one
  block per component. Lengths are CSS px at 100 % scale, with body text at 14 px. In the apps a
  length of N px is N/19 of `GetFontSize()` (ui-forge-2 §4).
- A board is a `*.dc.html` file: a template inside `<x-dc>` (plain HTML with `{{ value }}` holes,
  `<sc-if>` and `<sc-for>`), then one script whose `renderVals()` returns those values. The
  strings a player reads are in the template and in that script; the state a click changes is
  `this.state`.
- The small boards (`Manager*.dc.html`, `OverlayBellows*.dc.html`) only import `Main` or `Overlay`
  with starting values (`<dc-import name="Main" start-page="plugins" ...>`), so each shows one
  state of the same code.
- The files reference `./support.js`, the runtime of the design canvas they were drawn in. It is
  not part of this repository, so a browser shows a board's raw template. Read the sources, or
  load them into a design canvas; the maintainer keeps the live canvas.

The boards were checked with a template lint and with tests of their logic (24 cases for `Main`,
17 for `Overlay`) and reviewed in the canvas by the maintainer. They are drawn in English at
100 % scale only; the board heights of the long Bellows views are estimates.

## Boards

| File | Size | Shows |
|---|---|---|
| `Main.dc.html` | 1280 × 840 | The Manager, clickable: every page behind the sidebar |
| `ManagerNarrow.dc.html`, `ManagerNarrowDetail.dc.html` | 760 × 840 | The rail and the single pane: the list, then a plugin's detail |
| `ManagerMods.dc.html` | 1280 × 840 | The "From mods" page with the team's list switch |
| `ManagerWithdrawn.dc.html` | 1280 × 840 | A version withdrawn from the team's list |
| `ManagerListOn.dc.html` | 1280 × 840 | A plugin approved by the team's list |
| `Dialogs.dc.html` | 1780 × 1440 | Six decision dialogs: approval (three origins), the list's switch, a refused install, the question about GitHub |
| `Window.dc.html` | 1600 × 1800 | The title bar today and proposed, its states, and the DWM attributes |
| `ManagerUpdate.dc.html` | 1280 × 840 | The update card: a new Manager, an older Anvil in the game folder |
| `ManagerUpdateRun.dc.html`, `ManagerUpdateDone.dc.html` | 1280 × 840 | The update running, and done |
| `ManagerUpdateBlocked.dc.html` | 1280 × 840 | The game runs, so the update waits |
| `ManagerUpdateNewer.dc.html` | 1280 × 840 | The game folder has a newer Anvil than this Manager |
| `ManagerBellowsFolded.dc.html` | 1280 × 920 | Bellows' modules on the first visit: groups folded |
| `ManagerBellowsCustom.dc.html` | 1280 × 1100 | The player's own changes, under the "Changed" filter |
| `ManagerBellows.dc.html` | 1280 × 4600 | Every group open |
| `ManagerBellowsTesting.dc.html` | 1280 × 1900 | The Diagnostics module with its two blocks of checkboxes |
| `Overlay.dc.html` | 1600 × 900 | The panel in the game, clickable: Plugins, Notices, Crashes, Log |
| `OverlayBellows.dc.html` | 1920 × 1080 | The panel with Bellows' modules and their settings |
| `OverlayBellowsChanged.dc.html` | 1920 × 1080 | Changes made in a running game: what waits and what applied |
| `Notices.dc.html` | 1600 × 900 | Start notices, their states, and the badge in the main menu |
| `Foundations.dc.html` | 1600 × 3300 | Type, colour, icons and every component on one sheet |

## Starting values

`Main`: `start-page` (`start`, `plugins`, `catalog`, `crashes`, `benchmark`, `log`, `about`),
`start-plugin` (`bellows`, `tradefix`, `tooltips`, `siege`, `sync`, `tongs`, `overlay`, `mods`),
`start-open` (the single pane shows the detail), `start-list-on` (the team's list approves),
`start-update` (`none`, `ready`, `blocked`, `running`, `done`, `newer`), `start-tab` (`about`,
`modules`), `start-cfg` (`folded`, `open`, `custom`, `testing`).

`Overlay`: `start-tab` (`plugins`, `notices`, `crashes`, `log`), `start-plugin` (`tradefix`,
`bellows`, `tooltips`, `siege`, `sync`, `mods`), `start-detail` (`about`, `modules`), `start-cfg`
(`folded`, `settings`, `changed`), `start-screen` (`1600x900`, `1920x1080`).

## Sample data

Bellows is drawn from the manifest of its release 2.2.0: 38 modules in 5 groups, 8 module
settings, the Diagnostics module's 42 options and the profiles Default and M&T 3.0. The texts of
the team's list are those of Anvil 1.29.

Made up for the boards: the plugins Trade Fix, Ledger Export, Province Tooltips, Siege Overview and
Session Sync with their mods and authors, every withdrawal and "known to be harmful" entry
(Hamweard 1.7.1 among them), Bellows 2.3.0 in the catalog, Anvil 1.30.0, the version numbers of
Tongs and Mei, the group descriptions of Bellows ("While the days pass"), and every date, count
and benchmark result.
