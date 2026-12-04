# Panel events and rows: a plugin's window learns when it is looked at

Status: **accepted** (2026-12-03), built in anvil#724 (Anvil 1.29): the header, the overlay, `anvil-sdk` 0.5.1 and
`examples/panel-rust`. The inspector (anvil#727) and the script errors panel (anvil#728) moved to it in pull requests
of their own.

`anvil-overlay.panel` version 1 ([`anvil_panel.h`](../../include/anvil/anvil_panel.h), [ADR 0004](0004-plugins-without-addresses.md)
stage 2, design §15 "Windows of plugins") lets a plugin create a window, hand over rows of four kinds (text with a
value beside it, a button, a separator and, since 1.26, a colour swatch) and hear its buttons' clicks. It tells the
plugin nothing about the window's life: not that the player opened it, not that the player closed it. So a plugin that
wants fresh rows while someone looks, and no work while nobody does, polls `shown()` from a thread of its own. This ADR
decides what the service tells a plugin about its panel, on which thread, and which row kinds it adds, from what the
callers do today.

How to read the evidence. **[code]**: read in this repository or a team repository at `main` of 2026-12-03.
**[hypothesis]**: not checked. No game was started for this ADR.

## What the callers do today

Five plugins in this repository, one Rust example and one team repository call the service [code]:

| Caller | When it refreshes rows | Checks `shown()` | What it fakes with the four kinds |
| --- | --- | --- | --- |
| `anvil-inspector` (`src/panel.cpp`) | A detached thread wakes every second, queues main-thread work to read the world, and hands over rows | Yes, on every wake-up, to notice an open from the Status line | Folding headings as buttons whose label starts with `v ` or `> ` (`rows.cpp`, `Builder::heading`); levels as four spaces per step |
| `anvil-log-throttle`, script errors panel (`src/panel.cpp`) | A detached thread wakes every second, reads what changed in the table, hands over rows | Yes, every second | Folding headings and selectable items as `v `/`> ` buttons; levels as 4 and 8 spaces; a switch as a button whose words flip ("Show only new (12)" / "Show every message"); a count column as `"1 234  " + label` in one button |
| `anvil-script-profiler` | On a day while it measures (at most once a second) and on a click | No: rows go out while the panel is hidden | A table packed into one value: `"12.3 ms, 1 234 calls, mean 10.0 µs, max 1.2 ms"` on every line |
| `anvil-model-reload` | A thread wakes every second; while the panel is shown it looks at the mods' files every 2 s | Yes | Nothing; a status per file as a value |
| `anvil-map` | When the map mode's legend changes; shows the legend's panel with its mode | No | Nothing: it uses the swatch |
| `examples/panel-rust` | At a session's start, every month, on a click | No | Nothing |
| `anvil-plugin-template`, `examples/campaign-panel` | At a session's start, every month, at a war, on a click | No | Nothing |

`bellows`, `smithy`, `tongs`, `mei`, `hamweard`, `lodestone`, `sieve` and `whetstone` do not use the service.

Two of the callers keep a thread alive for the whole process only to refresh a window: a wake-up a second while the
window is hidden, and in the inspector a queued piece of main-thread work per second while it is shown. Two others
build and send rows nobody may be reading. Two fake folding with typed arrows, and two fake columns with spaces or
commas.

## Decision

1. **The service stays `anvil-overlay.panel` version 1 and grows at its end.** Nothing a version 1 caller sees
   changes: its rows, its thread rules, its clicks. CONTRIBUTING's rule for a service is that its table only grows
   within a version and a new version is for a breaking change, so this is not a version 2. A second version
   registered next to the first would make each plugin choose one and the overlay keep two tables over one store, for
   no caller that needs it.
2. **Two functions are appended**: `on_event(panel, handler, context)`, the panel's event handler (replacing the last
   one, as `on_click` does), and `set_refresh(panel, interval_ms)`.
3. **Four events**, each a `const AnvilPanelEvent *` with a `size`, its `kind`, the panel, and the fields of its kind:
   - **`ANVIL_PANEL_EVENT_SHOWN`**: the panel is now shown, by the plugin's `show(1)` or by the player's switch in the
     overlay's status line. The moment to fill the rows.
   - **`ANVIL_PANEL_EVENT_HIDDEN`**: the panel is now hidden, by its close button, the switch or `show(0)`. The moment
     to stop work that only feeds the window.
   - **`ANVIL_PANEL_EVENT_REFRESH`**: while the panel is shown and the overlay draws it, once per interval that
     `set_refresh` set. The overlay's thread drives it, so the plugin needs no thread of its own to keep a window
     current.
   - **`ANVIL_PANEL_EVENT_CHANGED`**: the player folded or opened a heading or ticked a checkbox (point 6), with the
     row's `id` and its new `state`.
4. **Every event runs on the game's main thread after an outer frame**, as `run_on_main_thread` work of `anvil-game`,
   in the same queue as clicks and in the order the overlay saw them. So a handler may read `anvil-game.world`, post
   `anvil-game.commands`, and call every function of this service (`set_rows` included: the handler does not run
   inside the overlay's drawing or under its lock). It must return soon, since the game's next frame waits for it, and
   no exception or panic may leave it. Slow work (files, searches) goes to a thread the plugin starts for that job,
   as the script errors panel's searches do today. Without `anvil-game`, or with one that has no
   `run_on_main_thread`, `on_event` answers `ANVIL_ERROR_UNSUPPORTED`: as with clicks today, nothing could be
   delivered.
5. **The rules of each event:**
   - **SHOWN and HIDDEN report a state, not each change.** The overlay remembers the last state it delivered and
     delivers a change only when `shown()` differs from it at delivery. A handler therefore sees SHOWN and HIDDEN
     strictly alternate, starting with SHOWN, and `shown()` agrees with the event it is handling unless the state
     changed since, in which case the next event follows. A handler set on a panel that is already shown gets SHOWN.
   - **REFRESH comes only after a frame that drew the panel.** A loading screen, the overlay hidden, or the OpenGL
     renderer (where the overlay draws nothing) means no REFRESH, as nobody can read the rows then. The interval is
     0 (off, the default) or 100 ms to 1 hour, else `ANVIL_ERROR_INVALID_ARGUMENT`. The first REFRESH comes one
     interval after SHOWN, which is itself the moment to fill. At most one REFRESH of a panel is queued at a time: a
     main thread that falls behind gets fewer of them, never a backlog.
   - **CHANGED comes once per click**, and the overlay flips the row's state in its own copy at once, so the arrow
     or the tick follows the click in the same frame. The plugin's next `set_rows` says what stays.
   - **Clicks of buttons stay with `on_click`.** A plugin with both handlers gets each event once, in one order.
6. **Three row kinds and two fields, each for what a caller fakes today:**
   - **`ANVIL_PANEL_HEADING`**, a heading that folds: `label`, a `value` beside it in the dim colour (a count), open
     while `state` is nonzero, and `id` for its CHANGED event. Inspector and script errors panel both draw arrows as
     the letters `v` and `>` inside a button, and both keep what is folded themselves. The fold state stays the
     plugin's: the overlay does not hide the rows under a closed heading, the plugin leaves them out. That keeps a
     folded list from counting against the 1024 rows and from being read at all (the inspector reads only what is
     open).
   - **`ANVIL_PANEL_CHECKBOX`**: `label`, ticked while `state` is nonzero, `id` for its CHANGED event. The script
     errors panel's "Show only new (12)" / "Show every message" is a switch whose state is only in its words.
   - **`ANVIL_PANEL_COLUMNS`**, cells in columns: `label` is the first cell and `cells` the others, at most 8 in all.
     A run of consecutive column rows is one table whose columns line up, as a run of labelled values already does;
     a row with `state` nonzero is a header row, drawn as one. The script profiler writes "calls", "mean" and "max"
     into every line of its lists because it has no header to name them once, and the script errors panel pads a
     count with two spaces.
   - **`indent`**, for every kind: 0 to 8 steps before the row. Both folding callers indent with four spaces a step,
     which depends on the font and does not indent a wrapped second line.
   - **`state`**: the open heading, the ticked checkbox, the header row.
7. **Version 1 callers keep working, and a new caller detects the additions by size.** The row grows behind
   `row_size` and the table behind `size`, as both headers promise:
   - The kinds, the fields, `on_event` and `set_refresh` come in the same overlay release, so one check covers them:
     `ANVIL_PANEL_HAS(service, set_refresh)` in C, `Table::has(&AnvilPanelService::set_refresh)` with the guarded
     table of `Host::service_table` in C++ (anvil#713), and the Rust SDK's `Panels::has_events()`.
   - A caller built against the new header passes `row_size = sizeof(AnvilPanelRow)`, which grows. An older overlay
     reads such rows with their larger stride and only its own fields, so the old kinds keep working, and it refuses
     the new kinds with `ANVIL_ERROR_INVALID_ARGUMENT`, as it does today for a kind it does not know. It ignores
     `indent`: a caller that wants it checks first.
   - A caller built against an older header passes the older `row_size`: the new overlay reads `indent` and `state`
     as 0 and refuses the new kinds for it, as it refused a swatch in rows too short for `color`.
   - The service's version stays 1, so `get_service` and every existing check are unchanged.

## Left out, and why

- **An event before the panel is destroyed.** A panel lives until the process ends, like everything in API 2
  ([ADR 0001](0001-plugin-api-2-compatibility.md)); there is no destroy call. At the process's end the main thread
  runs no more work (`run_on_main_thread`: "work still queued when the game quits never runs"), so such an event could
  not keep point 4. A plugin that stops its feature hides its panel; one that stops work while nobody looks has
  HIDDEN.
- **A text field.** No caller fakes one, and the inspector's and the script errors panel's documents keep a filter
  "until modders ask". It would also make the overlay take the keyboard from the game for a plugin's window, which
  only Anvil's own panel does today. It is the first candidate when a modder asks.
- **A progress bar or meter.** One caller (the profiler's "Measuring: 37 of 100 days") reads well as text.
- **A number field or slider.** The values the callers would edit (the profiler's days and list length) are
  settings, and the settings editor already edits them; a second editor of one value in a panel would disagree with
  it.
- **Folding owned by the overlay.** It would hide the rows under a closed heading but still need them sent and
  counted (point 6).
- **A second event for button clicks.** `on_click` already delivers them on the same thread.

## Consequences

- `anvil-inspector` and the script errors panel of `anvil-log-throttle` lose their threads: SHOWN fills the window,
  REFRESH once a second keeps it current while it is shown, HIDDEN and the overlay's silence mean nothing of the
  plugin runs while it is closed. Their typed arrows become headings and their spaces `indent`; the script errors
  panel's switch becomes a checkbox. The playset files the script errors panel reads for its links, and its searches,
  stay on threads started per job.
- The other callers keep version 1 as they are and can adopt it later: the script profiler its lists as columns and
  SHOWN/HIDDEN to stop sending rows while hidden; `anvil-model-reload` SHOWN/HIDDEN to wake its file watch only while
  the window is open (its file reads and its control file stay on its thread); `anvil-map` HIDDEN to learn that the
  player closed a legend; the template's and the Rust example's panels SHOWN, to read the world when the window opens
  rather than every month.
- The overlay keeps per panel the last delivered state, the interval, the time of the last REFRESH and whether one
  is queued: a few bytes, and one comparison per shown panel per frame.
- `anvil-sdk` gets the events, `set_refresh` and the new rows, in the pull request that adds them to the header,
  with regenerated `anvil-sys` bindings.
- Design §15 ("Windows of plugins") says what is built when the overlay pull request lands.
