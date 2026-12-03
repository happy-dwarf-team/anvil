//! A country panel in Rust: the player's country, read from the world service
//! (`anvil-game.world`) and shown in a panel of Anvil's overlay
//! (`anvil-overlay.panel`).
//!
//! With an overlay that has panel events (1.29, Anvil's ADR 0019) it reads the
//! world only while the player looks: when the panel is shown, once a second
//! while it stays shown (a checkbox turns that off), and on a click. The
//! country folds under a heading, and its values stand in columns beside how
//! much they moved since the panel was shown. With an older overlay it reads
//! at the start of a session, every month and on a click.
//!
//! It has no game addresses and calls no game code: everything goes through
//! the safe `anvil` crate, without `unsafe`. It changes nothing in the game,
//! so `affects_gameplay = false`.
#![forbid(unsafe_code)]

use std::fmt::Write as _;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

use anvil::game::{self, Game, Session, SessionChange};
use anvil::panel::{Panel, PanelEvent, Panels, Row};
use anvil::world::{Milli, UnitKind, World};
use anvil::{Error, ErrorCode, Host, Plugin, Tag};

const REFRESH: u64 = 1;
const SELECTED_UNITS: u64 = 2;
const COUNTRY: u64 = 3; // the heading
const EVERY_SECOND: u64 = 4; // the checkbox

/// How often the panel reads the world while it is shown.
const INTERVAL: Duration = Duration::from_secs(1);

/// The values that stand in columns, in their order, and their names.
const NAMES: [&str; 5] = [
    "Treasury",
    "Monthly income",
    "Stability",
    "Prestige",
    "Manpower",
];

/// What the panel shows, rebuilt from the world on each refresh.
struct View {
    host: Host,
    game: Game,
    world: Option<World>,
    panel: Option<Panel>,
    /// The overlay sends panel events (1.29).
    events: bool,
    /// The heading is open.
    open: AtomicBool,
    /// REFRESH once a second while shown.
    every_second: AtomicBool,
    /// The values when the panel was shown, for the "Since shown" column.
    at_shown: Mutex<Option<[Option<Milli>; 5]>>,
    /// The last summary, so a refresh with nothing new does not log again.
    last: Mutex<String>,
}

/// One refresh: what the rows show and the line for the log.
struct Report {
    tag: Tag,
    date: String,
    capital: String,
    provinces: String,
    values: [Option<Milli>; 5],
    summary: String,
}

fn shown(value: Option<Milli>, index: usize) -> String {
    match value {
        None => "?".to_owned(),
        // Manpower is in thousands of men.
        Some(v) if index == 4 => format!("{v}k"),
        Some(v) => v.to_string(),
    }
}

fn moved(now: Option<Milli>, then: Option<Milli>, index: usize) -> String {
    let (Some(now), Some(then)) = (now, then) else {
        return String::new();
    };
    let delta = Milli(now.0.saturating_sub(then.0));
    let unit = if index == 4 { "k" } else { "" };
    if delta.0 > 0 {
        format!("+{delta}{unit}")
    } else {
        format!("{delta}{unit}")
    }
}

impl View {
    fn show(&self, rows: &[Row<'_>]) {
        if let Some(panel) = self.panel {
            if let Err(error) = panel.set_rows(rows) {
                self.host.warn(format_args!("{error}"));
            }
        }
    }

    fn show_message(&self, message: &str) {
        self.show(&[Row::text(message)]);
    }

    /// Reads the player's country. Runs on the game's main thread: from an
    /// anvil-game event, a panel event or a panel click.
    fn read(&self) -> anvil::Result<Report> {
        let world = self.world.ok_or_else(|| {
            Error::new(
                ErrorCode::Unsupported,
                "no world service (anvil-game 1.11 or later)",
            )
        })?;
        let tag = world
            .player()?
            .ok_or_else(|| Error::new(ErrorCode::NotFound, "the player has no country"))?;
        let country = world.country(tag)?;
        let capital = match country.capital {
            Some(id) => format!("{} ({id})", world.province_name(id)?),
            None => "none".to_owned(),
        };
        let date = self
            .game
            .date()
            .map_or_else(|| "?".to_owned(), |d| d.to_string());
        let values = [
            country.treasury,
            country.monthly_income,
            country.stability,
            country.prestige,
            country.manpower,
        ];
        let summary = format!(
            "{tag} on {date}: capital {capital}, {} provinces, treasury {}, stability {}",
            country.province_count,
            shown(country.treasury, 0),
            shown(country.stability, 2)
        );
        Ok(Report {
            tag,
            date,
            capital,
            provinces: country.province_count.to_string(),
            values,
            summary,
        })
    }

    /// The rows of an overlay before 1.29: label and value.
    fn plain_rows(report: &Report, out: &mut Vec<(String, String)>) {
        out.push(("Country".to_owned(), report.tag.to_string()));
        out.push(("Date".to_owned(), report.date.clone()));
        out.push(("Capital".to_owned(), report.capital.clone()));
        out.push(("Provinces".to_owned(), report.provinces.clone()));
        for (i, name) in NAMES.iter().enumerate() {
            out.push(((*name).to_owned(), shown(report.values[i], i)));
        }
    }

    fn refresh(&self, why: &str) {
        if self.events && self.game.session().is_none() {
            self.show_message("No game is loaded.");
            return;
        }
        match self.read() {
            Ok(report) => {
                if self.events {
                    self.show_folding(&report);
                } else {
                    let mut pairs = Vec::new();
                    Self::plain_rows(&report, &mut pairs);
                    let mut rows: Vec<Row<'_>> = pairs
                        .iter()
                        .map(|(label, value)| Row::value(label, value))
                        .collect();
                    rows.push(Row::Separator);
                    rows.push(Row::button("Refresh", REFRESH));
                    rows.push(Row::button("Log the selected units", SELECTED_UNITS));
                    self.show(&rows);
                }
                let mut last = self.last.lock().unwrap_or_else(|e| e.into_inner());
                if *last != report.summary {
                    self.host.info(format_args!("{why}: {}", report.summary));
                    *last = report.summary;
                }
            }
            Err(error) => {
                self.host
                    .warn(format_args!("{why}: cannot read the country: {error}"));
                self.show(&[
                    Row::value("Cannot read the country", &error.to_string()),
                    Row::button("Refresh", REFRESH),
                ]);
            }
        }
    }

    /// The rows of an overlay with events: the country under a heading, its
    /// values in columns, the checkbox and the buttons.
    fn show_folding(&self, report: &Report) {
        let then = {
            let mut at_shown = self.at_shown.lock().unwrap_or_else(|e| e.into_inner());
            *at_shown.get_or_insert(report.values)
        };
        let title = format!("{} on {}", report.tag, report.date);
        let open = self.open.load(Ordering::Relaxed);
        let texts: Vec<[String; 3]> = (0..NAMES.len())
            .map(|i| {
                [
                    NAMES[i].to_owned(),
                    shown(report.values[i], i),
                    moved(report.values[i], then[i], i),
                ]
            })
            .collect();
        let cells: Vec<[&str; 3]> = texts
            .iter()
            .map(|[a, b, c]| [a.as_str(), b.as_str(), c.as_str()])
            .collect();
        let mut rows = vec![Row::Heading {
            label: &title,
            value: Some(&report.capital),
            open,
            id: COUNTRY,
        }];
        if open {
            rows.push(Row::Indent(1));
            rows.push(Row::value("Provinces", &report.provinces));
            rows.push(Row::header(&["", "Now", "Since shown"]));
            rows.extend(cells.iter().map(|c| Row::columns(c)));
            rows.push(Row::Indent(0));
        }
        rows.push(Row::Separator);
        rows.push(Row::checkbox(
            "Refresh every second",
            self.every_second.load(Ordering::Relaxed),
            EVERY_SECOND,
        ));
        rows.push(Row::button("Refresh", REFRESH));
        rows.push(Row::button("Log the selected units", SELECTED_UNITS));
        self.show(&rows);
    }

    fn session(&self, session: &Session) {
        match session.change {
            SessionChange::Started => {
                // With events, a hidden panel reads nothing: SHOWN will.
                if !self.events || self.panel.is_some_and(|p| p.is_shown()) {
                    self.refresh(&format!("session {}", session.number));
                }
            }
            SessionChange::Ended => {
                self.last.lock().unwrap_or_else(|e| e.into_inner()).clear();
                *self.at_shown.lock().unwrap_or_else(|e| e.into_inner()) = None;
                self.show_message("No game is loaded.");
            }
            SessionChange::Other(_) => {}
        }
    }

    fn event(&self, event: PanelEvent) {
        match event {
            PanelEvent::Shown => {
                *self.at_shown.lock().unwrap_or_else(|e| e.into_inner()) = None;
                self.refresh("shown");
            }
            PanelEvent::Refresh => self.refresh("refresh"),
            PanelEvent::Changed { id: COUNTRY, state } => {
                self.open.store(state, Ordering::Relaxed);
                self.refresh("fold");
            }
            PanelEvent::Changed {
                id: EVERY_SECOND,
                state,
            } => {
                self.every_second.store(state, Ordering::Relaxed);
                if let Some(panel) = self.panel {
                    if let Err(error) = panel.set_refresh(state.then_some(INTERVAL)) {
                        self.host.warn(format_args!("{error}"));
                    }
                }
                self.refresh("checkbox");
            }
            _ => {}
        }
    }

    fn log_selected_units(&self) {
        let Some(world) = self.world else { return };
        let units = match world.selected_units() {
            Ok(units) => units,
            Err(error) => {
                self.host.warn(format_args!("selected units: {error}"));
                return;
            }
        };
        if units.is_empty() {
            self.host.info("selected units: none");
            return;
        }
        for unit in units {
            let Some(tag) = unit.country else { continue };
            let mut line = format!(
                "selected: {}",
                world
                    .unit_name(tag, unit.id)
                    .unwrap_or_else(|e| e.to_string())
            );
            if let Ok(details) = world.unit(tag, unit.id) {
                let kind = match details.kind {
                    UnitKind::Army => "army",
                    UnitKind::Navy => "navy",
                    UnitKind::Other(_) => "unit",
                };
                let _ = write!(
                    line,
                    " ({tag} {kind}, {} subunits, strength {}",
                    details.subunits, details.strength
                );
                if let Some(at) = details.location {
                    let _ = write!(
                        line,
                        ", at {}",
                        world.province_name(at).unwrap_or_else(|_| at.to_string())
                    );
                }
                line.push(')');
            }
            self.host.info(line);
        }
    }

    fn click(&self, id: u64) {
        match id {
            REFRESH => {
                self.last.lock().unwrap_or_else(|e| e.into_inner()).clear();
                self.refresh("refresh");
            }
            SELECTED_UNITS => self.log_selected_units(),
            _ => {}
        }
    }
}

struct CountryPanel;

impl Plugin for CountryPanel {
    fn load(host: &mut Host) -> anvil::Result<Self> {
        let game = Game::get(host)
            .ok_or_else(|| Error::new(ErrorCode::Unsupported, "anvil-game is not loaded"))?;
        let world = World::get(host);
        if world.is_none() {
            host.warn("no world service: the panel shows no country");
        }
        let panels = Panels::get(host);
        let panel = match panels {
            Some(panels) => Some(panels.create("Country (Rust)")?),
            None => {
                host.info("no overlay: the country goes to the log only");
                None
            }
        };
        let events = panels.is_some_and(|p| p.has_events());
        let view = Arc::new(View {
            host: *host,
            game,
            world,
            panel,
            events,
            open: AtomicBool::new(true),
            every_second: AtomicBool::new(true),
            at_shown: Mutex::new(None),
            last: Mutex::new(String::new()),
        });
        view.show_message("No game is loaded.");
        if let Some(panel) = panel {
            let v = Arc::clone(&view);
            panel.on_click(move |id| v.click(id))?;
            if events {
                let v = Arc::clone(&view);
                panel.on_event(move |event| v.event(event))?;
                panel.set_refresh(Some(INTERVAL))?;
            }
            panel.show(true)?;
        }
        let v = Arc::clone(&view);
        host.subscribe(game::SESSION, move |session| v.session(session))?;
        if !events {
            let v = Arc::clone(&view);
            host.subscribe(game::MONTH, move |_| v.refresh("month"))?;
        }
        let v = Arc::clone(&view);
        host.subscribe(game::PLAYER, move |change| {
            let tag = change.tag.as_ref().map_or("none", Tag::as_str);
            v.refresh(&format!("now playing {tag}"));
        })?;
        host.info(format_args!(
            "country panel loaded (world service: {}, panel: {}, events: {})",
            if world.is_some() { "yes" } else { "no" },
            if panel.is_some() { "yes" } else { "no" },
            if events { "yes" } else { "no" }
        ));
        Ok(CountryPanel)
    }
}

anvil::plugin!(CountryPanel);
