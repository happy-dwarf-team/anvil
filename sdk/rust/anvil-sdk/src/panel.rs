//! `anvil-overlay.panel`: a window of the plugin in Anvil's overlay. The
//! plugin hands over rows of text and buttons and the overlay draws them
//! (`anvil_panel.h`).
//!
//! Depend on the overlay in plugin.toml (`[[dependencies]] id =
//! "anvil-overlay"`, `optional = true` for a plugin that also works without a
//! window) and look the service up with [`Panels::get`]. A panel changes
//! nothing in the game, so it needs no `affects_gameplay = true`.
//!
//! Text is UTF-8, and Anvil translates none of it: ask
//! [`Panels::language`]. Every call may come from any thread; rows are
//! copied. A panel lives until the process ends. Clicks run on the game's
//! main thread after an outer frame (as anvil-game work), so a click handler
//! may read [`World`](crate::world::World).
//!
//! Since anvil-overlay 1.29.0 a panel also tells the plugin when it is shown
//! and hidden, and refreshes it while it is shown ([`Panel::on_event`],
//! [`Panel::set_refresh`]), so a window that needs fresh rows only while the
//! player looks needs no thread of the plugin's own. It also draws headings
//! that fold, checkboxes, columns and indented rows. Ask
//! [`Panels::has_events`] before using the events and [`Panels::supports`]
//! before using a row (Anvil's ADR 0019 and ADR 0024).

use std::ffi::{c_char, c_void, CString};
use std::fmt;
use std::ptr::{self, NonNull};
use std::sync::atomic::AtomicBool;
use std::time::Duration;

use crate::error::{check, Result};
use crate::host::Host;
use crate::panic::run_callback;
use crate::sys::{
    AnvilPanel, AnvilPanelEvent, AnvilPanelRow, AnvilPanelService, ANVIL_PANEL_BUTTON,
    ANVIL_PANEL_CHECKBOX, ANVIL_PANEL_COLUMNS, ANVIL_PANEL_EVENT_CHANGED, ANVIL_PANEL_EVENT_HIDDEN,
    ANVIL_PANEL_EVENT_REFRESH, ANVIL_PANEL_EVENT_SHOWN, ANVIL_PANEL_HEADING, ANVIL_PANEL_MAX_CELLS,
    ANVIL_PANEL_MAX_INDENT, ANVIL_PANEL_SEPARATOR, ANVIL_PANEL_SERVICE_VERSION, ANVIL_PANEL_SWATCH,
    ANVIL_PANEL_TEXT,
};
use crate::table::Table;
use crate::text::{c_string, static_str};

/// The service's name.
pub const SERVICE: &std::ffi::CStr = c"anvil-overlay.panel";
/// The service's major version.
pub const VERSION: u32 = ANVIL_PANEL_SERVICE_VERSION;
/// The deepest [`Row::Indent`] (anvil-overlay 1.29.0).
pub const MAX_INDENT: u32 = ANVIL_PANEL_MAX_INDENT;
/// The most cells in a [`Row::Columns`] (anvil-overlay 1.29.0).
pub const MAX_CELLS: usize = ANVIL_PANEL_MAX_CELLS as usize;
/// [`Panels::supports`]: [`Row::Swatch`].
pub const CAN_SWATCH: u32 = crate::sys::ANVIL_PANEL_CAN_SWATCH;
/// [`Panels::supports`]: [`Row::Heading`].
pub const CAN_HEADING: u32 = crate::sys::ANVIL_PANEL_CAN_HEADING;
/// [`Panels::supports`]: [`Row::Checkbox`].
pub const CAN_CHECKBOX: u32 = crate::sys::ANVIL_PANEL_CAN_CHECKBOX;
/// [`Panels::supports`]: [`Row::Columns`].
pub const CAN_COLUMNS: u32 = crate::sys::ANVIL_PANEL_CAN_COLUMNS;
/// [`Panels::supports`]: [`Row::Indent`].
pub const CAN_INDENT: u32 = crate::sys::ANVIL_PANEL_CAN_INDENT;

/// One row of a panel. Kinds are added with newer overlays, so a `match`
/// needs a `_` arm.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[non_exhaustive]
pub enum Row<'a> {
    /// `label`, and `value` beside it when there is one.
    Text {
        /// The text.
        label: &'a str,
        /// The value beside it.
        value: Option<&'a str>,
    },
    /// A button with `label`; a click gives back `id`.
    Button {
        /// The button's text.
        label: &'a str,
        /// What the click handler receives.
        id: u64,
    },
    /// A line.
    Separator,
    /// A square of `color` (`0x00RRGGBB`) before `label`, and `value` beside
    /// it when there is one. Since anvil-overlay 1.26.0: an older overlay
    /// refuses the rows with `InvalidArgument`.
    Swatch {
        /// The colour, `0x00RRGGBB`.
        color: u32,
        /// The text.
        label: &'a str,
        /// The value beside it.
        value: Option<&'a str>,
    },
    /// A heading that folds, open or closed as `open` says, with `value`
    /// beside it in the dim colour (a count). A click flips the arrow and
    /// sends [`PanelEvent::Changed`] with `id`; the rows under it are the
    /// plugin's to send while it is open. Since anvil-overlay 1.29.0
    /// ([`Panels::has_events`]); an older overlay refuses the rows.
    Heading {
        /// The heading's text.
        label: &'a str,
        /// The value beside it.
        value: Option<&'a str>,
        /// Whether it is open.
        open: bool,
        /// What [`PanelEvent::Changed`] carries.
        id: u64,
    },
    /// A checkbox. A click ticks it and sends [`PanelEvent::Changed`] with
    /// `id`; the next [`Panel::set_rows`] says what stays. Since
    /// anvil-overlay 1.29.0.
    Checkbox {
        /// The checkbox's text.
        label: &'a str,
        /// Whether it is ticked.
        checked: bool,
        /// What [`PanelEvent::Changed`] carries.
        id: u64,
    },
    /// Cells in columns, at most [`MAX_CELLS`]. Consecutive column rows are
    /// one table whose columns line up; a `header` row names them. Since
    /// anvil-overlay 1.29.0.
    Columns {
        /// The cells, left to right.
        cells: &'a [&'a str],
        /// Whether this is a header row.
        header: bool,
    },
    /// Not drawn: the rows after it are indented `0` to [`MAX_INDENT`] steps,
    /// until the next `Indent`. Since anvil-overlay 1.29.0; an older overlay
    /// does not indent.
    Indent(u32),
}

impl<'a> Row<'a> {
    /// A line of text.
    pub const fn text(label: &'a str) -> Self {
        Self::Text { label, value: None }
    }

    /// A label with a value beside it.
    pub const fn value(label: &'a str, value: &'a str) -> Self {
        Self::Text {
            label,
            value: Some(value),
        }
    }

    /// A button.
    pub const fn button(label: &'a str, id: u64) -> Self {
        Self::Button { label, id }
    }

    /// A colour square before a label (anvil-overlay 1.26.0).
    pub const fn swatch(color: u32, label: &'a str) -> Self {
        Self::Swatch {
            color,
            label,
            value: None,
        }
    }

    /// A heading that folds (anvil-overlay 1.29.0).
    pub const fn heading(label: &'a str, open: bool, id: u64) -> Self {
        Self::Heading {
            label,
            value: None,
            open,
            id,
        }
    }

    /// A checkbox (anvil-overlay 1.29.0).
    pub const fn checkbox(label: &'a str, checked: bool, id: u64) -> Self {
        Self::Checkbox { label, checked, id }
    }

    /// A row of cells (anvil-overlay 1.29.0).
    pub const fn columns(cells: &'a [&'a str]) -> Self {
        Self::Columns {
            cells,
            header: false,
        }
    }

    /// A header row of cells (anvil-overlay 1.29.0).
    pub const fn header(cells: &'a [&'a str]) -> Self {
        Self::Columns {
            cells,
            header: true,
        }
    }
}

/// What [`Panel::on_event`] hears (anvil-overlay 1.29.0). New kinds may come
/// with newer overlays, so a `match` needs a `_` arm.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[non_exhaustive]
pub enum PanelEvent {
    /// The panel is now shown: fill its rows. `Shown` and `Hidden` report a
    /// state: they alternate, `Shown` first.
    Shown,
    /// The panel is now hidden.
    Hidden,
    /// Shown and drawn for one more interval of [`Panel::set_refresh`].
    Refresh,
    /// The player folded or opened a heading, or ticked a checkbox.
    Changed {
        /// The row's id.
        id: u64,
        /// Its new state: open or ticked.
        state: bool,
    },
    /// A kind this crate does not know.
    Other(u32),
}

impl PanelEvent {
    fn from_raw(event: &AnvilPanelEvent) -> Self {
        match event.kind {
            k if k == ANVIL_PANEL_EVENT_SHOWN as u32 => Self::Shown,
            k if k == ANVIL_PANEL_EVENT_HIDDEN as u32 => Self::Hidden,
            k if k == ANVIL_PANEL_EVENT_REFRESH as u32 => Self::Refresh,
            k if k == ANVIL_PANEL_EVENT_CHANGED as u32 => Self::Changed {
                id: event.id,
                state: event.state != 0,
            },
            other => Self::Other(other),
        }
    }
}

/// The `anvil-overlay.panel` service.
#[derive(Clone, Copy)]
pub struct Panels {
    table: Table<AnvilPanelService>,
}

impl fmt::Debug for Panels {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Panels")
            .field("size", &self.table.size())
            .finish()
    }
}

impl Panels {
    /// The service; `None` without the overlay (or with one older than 1.11).
    pub fn get(host: &Host) -> Option<Self> {
        // SAFETY: the table type of anvil-overlay.panel version 1.
        let table = unsafe { host.service::<AnvilPanelService>(SERVICE, VERSION) }?;
        Some(Self { table })
    }

    /// The C table, for what this crate does not wrap.
    pub fn c_api(&self) -> Table<AnvilPanelService> {
        self.table
    }

    /// Whether this overlay draws a kind of row: `capability` is one of the
    /// `CAN_*` constants (Anvil's ADR 0024). An overlay before 1.29.0 cannot
    /// say, and the answer is no: it has none of them but [`Row::Swatch`],
    /// since 1.26.0, whose rows an older one refuses with `InvalidArgument`.
    pub fn supports(&self, capability: u32) -> bool {
        self.table.supports(capability)
    }

    /// Whether this overlay has the events, [`Panel::set_refresh`] and the
    /// rows of anvil-overlay 1.29.0 (headings, checkboxes, columns, indents).
    pub fn has_events(&self) -> bool {
        field!(self.table, AnvilPanelService, set_refresh)
            .flatten()
            .is_some()
    }

    /// A hidden panel with a title, which also names it in the overlay's
    /// status tab, where the player can show and hide it. At most 64 panels
    /// in a process (`OutOfMemory` after that).
    pub fn create(&self, title: &str) -> Result<Panel> {
        let f = function!(self.table, AnvilPanelService, create)?;
        let title_c = c_string(title);
        let mut raw: *mut AnvilPanel = ptr::null_mut();
        // SAFETY: a NUL-terminated title and an out pointer.
        check(unsafe { f(title_c.as_ptr(), &mut raw) }, || {
            format!("panel create {title:?}")
        })?;
        let raw = NonNull::new(raw).ok_or_else(|| {
            crate::Error::new(
                crate::ErrorCode::Internal,
                format!("panel create {title:?}: no panel"),
            )
        })?;
        Ok(Panel {
            table: self.table,
            raw,
        })
    }

    /// The player's language: "en", "fr", "de", "es", "zh-Hans", "zh-Hant",
    /// "ja" or "ko".
    pub fn language(&self) -> &'static str {
        let language = function!(self.table, AnvilPanelService, language).ok();
        // SAFETY: the service's function; the text lives for the process.
        language
            .and_then(|f| unsafe { static_str(f()) })
            .unwrap_or("en")
    }
}

/// A panel. It is `Copy`: the overlay keeps it until the process ends.
#[derive(Clone, Copy)]
pub struct Panel {
    table: Table<AnvilPanelService>,
    raw: NonNull<AnvilPanel>,
}

// SAFETY: every panel call may come from any thread (anvil_panel.h, "Threads").
unsafe impl Send for Panel {}
// SAFETY: as above.
unsafe impl Sync for Panel {}

impl fmt::Debug for Panel {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_tuple("Panel").field(&self.raw).finish()
    }
}

struct ClickAdapter<F> {
    handler: F,
    panicked: AtomicBool,
}

unsafe extern "C" fn click_adapter<F: Fn(u64) + Send + Sync + 'static>(
    context: *mut c_void,
    id: u64,
) {
    // SAFETY: the adapter on_click registered, never freed.
    let adapter = unsafe { &*context.cast::<ClickAdapter<F>>() };
    run_callback("panel click handler", &adapter.panicked, (), || {
        (adapter.handler)(id)
    });
}

struct EventAdapter<F> {
    handler: F,
    panicked: AtomicBool,
}

unsafe extern "C" fn event_adapter<F: Fn(PanelEvent) + Send + Sync + 'static>(
    context: *mut c_void,
    event: *const AnvilPanelEvent,
) {
    // SAFETY: the adapter on_event registered, never freed.
    let adapter = unsafe { &*context.cast::<EventAdapter<F>>() };
    // SAFETY: the overlay's event, valid during the call; its kind and the
    // fields up to `state` are in every version of it.
    let Some(event) = (unsafe { event.as_ref() }) else {
        return;
    };
    let event = PanelEvent::from_raw(event);
    run_callback("panel event handler", &adapter.panicked, (), || {
        (adapter.handler)(event)
    });
}

/// A C row of `kind` with nothing else set.
fn raw_row(kind: i32, indent: u32) -> AnvilPanelRow {
    AnvilPanelRow {
        kind: kind as u32,
        reserved: 0,
        label: ptr::null(),
        value: ptr::null(),
        id: 0,
        color: 0,
        reserved2: 0,
        indent,
        state: 0,
        cells: ptr::null(),
        cell_count: 0,
        reserved3: 0,
    }
}

/// The C rows of `rows`, with the texts and cell lists they point to, which
/// must live until the overlay has copied them.
struct RawRows {
    rows: Vec<AnvilPanelRow>,
    _texts: Vec<CString>,
    _cells: Vec<Vec<*const c_char>>,
}

fn raw_rows(rows: &[Row<'_>]) -> RawRows {
    let mut texts: Vec<CString> = Vec::with_capacity(rows.len() * 2);
    let mut cells: Vec<Vec<*const c_char>> = Vec::new();
    let mut keep = |text: &str| {
        let c = c_string(text);
        let pointer = c.as_ptr();
        texts.push(c);
        pointer
    };
    let mut indent = 0;
    let mut raw = Vec::with_capacity(rows.len());
    for row in rows {
        let mut out = match *row {
            Row::Indent(steps) => {
                indent = steps;
                continue;
            }
            Row::Text { label, value } => {
                let mut r = raw_row(ANVIL_PANEL_TEXT, indent);
                r.label = keep(label);
                r.value = value.map_or(ptr::null(), &mut keep);
                r
            }
            Row::Button { label, id } => {
                let mut r = raw_row(ANVIL_PANEL_BUTTON, indent);
                r.label = keep(label);
                r.id = id;
                r
            }
            Row::Separator => raw_row(ANVIL_PANEL_SEPARATOR, indent),
            Row::Swatch {
                color,
                label,
                value,
            } => {
                let mut r = raw_row(ANVIL_PANEL_SWATCH, indent);
                r.label = keep(label);
                r.value = value.map_or(ptr::null(), &mut keep);
                r.color = color;
                r
            }
            Row::Heading {
                label,
                value,
                open,
                id,
            } => {
                let mut r = raw_row(ANVIL_PANEL_HEADING, indent);
                r.label = keep(label);
                r.value = value.map_or(ptr::null(), &mut keep);
                r.state = u32::from(open);
                r.id = id;
                r
            }
            Row::Checkbox { label, checked, id } => {
                let mut r = raw_row(ANVIL_PANEL_CHECKBOX, indent);
                r.label = keep(label);
                r.state = u32::from(checked);
                r.id = id;
                r
            }
            Row::Columns {
                cells: row_cells,
                header,
            } => {
                let mut r = raw_row(ANVIL_PANEL_COLUMNS, indent);
                r.label = keep(row_cells.first().copied().unwrap_or(""));
                r.state = u32::from(header);
                // More than MAX_CELLS reach the overlay, which refuses them.
                let rest: Vec<*const c_char> =
                    row_cells.iter().skip(1).map(|cell| keep(cell)).collect();
                r.cell_count = u32::try_from(rest.len()).unwrap_or(u32::MAX);
                if !rest.is_empty() {
                    r.cells = rest.as_ptr();
                    cells.push(rest);
                }
                r
            }
        };
        out.indent = indent;
        raw.push(out);
    }
    RawRows {
        rows: raw,
        _texts: texts,
        _cells: cells,
    }
}

impl Panel {
    /// The raw panel, for the C table.
    pub fn as_raw(&self) -> *mut AnvilPanel {
        self.raw.as_ptr()
    }

    /// Replaces the rows: at most 1024, each text at most 4096 bytes, else
    /// `InvalidArgument`. A NUL inside a text is dropped.
    pub fn set_rows(&self, rows: &[Row<'_>]) -> Result<()> {
        let f = function!(self.table, AnvilPanelService, set_rows)?;
        // The texts live until the call returns; the overlay copies them.
        let raw = raw_rows(rows);
        let count = u32::try_from(raw.rows.len()).unwrap_or(u32::MAX);
        // SAFETY: `count` rows of row_size bytes whose texts live until the call returns.
        let result = unsafe {
            f(
                self.raw.as_ptr(),
                raw.rows.as_ptr(),
                count,
                std::mem::size_of::<AnvilPanelRow>() as u32,
            )
        };
        drop(raw);
        check(result, || "panel set_rows")
    }

    /// The handler of the panel's buttons (it gets the button's id),
    /// replacing the last one. Clicks run on the game's main thread; without
    /// anvil-game no click is delivered.
    pub fn on_click(&self, handler: impl Fn(u64) + Send + Sync + 'static) -> Result<()> {
        self.click(handler)
    }

    fn click<F: Fn(u64) + Send + Sync + 'static>(&self, handler: F) -> Result<()> {
        let f = function!(self.table, AnvilPanelService, on_click)?;
        // Never freed: a click may still run the replaced handler.
        let adapter: &'static ClickAdapter<F> = Box::leak(Box::new(ClickAdapter {
            handler,
            panicked: AtomicBool::new(false),
        }));
        // SAFETY: the adapter lives for the process and never unwinds.
        let result = unsafe {
            f(
                self.raw.as_ptr(),
                Some(click_adapter::<F>),
                ptr::from_ref(adapter).cast_mut().cast(),
            )
        };
        check(result, || "panel on_click")
    }

    /// The handler of the panel's events, replacing the last one: shown,
    /// hidden, a refresh while shown ([`set_refresh`](Panel::set_refresh)),
    /// a heading or checkbox changed. Events run on the game's main thread
    /// after an outer frame, like clicks, so the handler may read
    /// [`World`](crate::world::World) and call every function of the panel;
    /// return soon, as the game's next frame waits. Set on a shown panel, it
    /// hears [`PanelEvent::Shown`]. `Unsupported` with an overlay older than
    /// 1.29.0 or without anvil-game.
    pub fn on_event(&self, handler: impl Fn(PanelEvent) + Send + Sync + 'static) -> Result<()> {
        self.event(handler)
    }

    fn event<F: Fn(PanelEvent) + Send + Sync + 'static>(&self, handler: F) -> Result<()> {
        let f = function!(self.table, AnvilPanelService, on_event)?;
        // Never freed: an event may still run the replaced handler.
        let adapter: &'static EventAdapter<F> = Box::leak(Box::new(EventAdapter {
            handler,
            panicked: AtomicBool::new(false),
        }));
        // SAFETY: the adapter lives for the process and never unwinds.
        let result = unsafe {
            f(
                self.raw.as_ptr(),
                Some(event_adapter::<F>),
                ptr::from_ref(adapter).cast_mut().cast(),
            )
        };
        check(result, || "panel on_event")
    }

    /// [`PanelEvent::Refresh`] every `interval` while the panel is shown and
    /// drawn; `None` for none (the default). The interval is 100 ms to one
    /// hour, else `InvalidArgument`. `Unsupported` with an overlay older than
    /// 1.29.0.
    pub fn set_refresh(&self, interval: Option<Duration>) -> Result<()> {
        let f = function!(self.table, AnvilPanelService, set_refresh)?;
        let ms = interval.map_or(0, |d| u32::try_from(d.as_millis()).unwrap_or(u32::MAX));
        // SAFETY: the service's function with its panel.
        check(unsafe { f(self.raw.as_ptr(), ms) }, || "panel set_refresh")
    }

    /// Shows or hides the panel. The player may close it at any time: ask
    /// [`is_shown`](Panel::is_shown).
    pub fn show(&self, shown: bool) -> Result<()> {
        let f = function!(self.table, AnvilPanelService, show)?;
        // SAFETY: the service's function with its panel.
        check(unsafe { f(self.raw.as_ptr(), i32::from(shown)) }, || {
            "panel show"
        })
    }

    /// Whether the panel is shown.
    pub fn is_shown(&self) -> bool {
        // SAFETY: the service's function with its panel.
        function!(self.table, AnvilPanelService, shown)
            .is_ok_and(|f| unsafe { f(self.raw.as_ptr()) } != 0)
    }
}
