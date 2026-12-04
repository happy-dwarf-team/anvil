//! The core's mod set service (`anvil_modset.h`, Anvil 1.28; ADR 0015).
//!
//! **`anvil.modset`** ([`Modset`]): the mods enabled in the playset the game
//! starts with, as their descriptors name them, and the settings profile the
//! plugin runs when its `settings.toml` has a profile selector. The list is
//! read once before any plugin loads and does not change during the process.
//! Any thread.
//!
//! ```no_run
//! use anvil::modset::Modset;
//! # fn load(host: &anvil::Host) -> anvil::Result<()> {
//! if let Some(modset) = Modset::get(host) {
//!     for m in modset.mods()? {
//!         host.log(anvil::LogLevel::Info, format_args!("{} {} ({})", m.name, m.version, m.workshop_id));
//!     }
//!     if let Some(p) = modset.profile(host)? {
//!         host.log(anvil::LogLevel::Info, format_args!("profile {} ({})", p.resolved, p.selected));
//!     }
//! }
//! # Ok(())
//! # }
//! ```

use std::ffi::{c_char, CStr};
use std::fmt;
use std::ptr;

use crate::error::{check, Result};
use crate::host::Host;
use crate::sys::{
    AnvilMod, AnvilModsetProfile, AnvilModsetService, ANVIL_ERROR_NOT_DECLARED,
    ANVIL_ERROR_NOT_FOUND, ANVIL_ERROR_UNSUPPORTED, ANVIL_MODSET_SERVICE_VERSION,
};
use crate::table::Table;

/// The service's name.
pub const SERVICE: &CStr = c"anvil.modset";
/// The service's major version.
pub const VERSION: u32 = ANVIL_MODSET_SERVICE_VERSION;

/// An enabled mod, as its descriptor says it.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Mod {
    /// As `dlc_load.json` lists it, `mod/ugc_2630437525.mod`.
    pub descriptor: String,
    /// Its `name`, or the descriptor's file name without one.
    pub name: String,
    /// Its `version` as written (`v3.0`, `1`); empty without one.
    pub version: String,
    /// The Steam Workshop item; empty for a local mod.
    pub workshop_id: String,
}

/// The plugin's settings profile.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Profile {
    /// The player's choice: `auto`, a profile's id or `custom`.
    pub selected: String,
    /// The profile in effect at this start: a profile's id or `custom`.
    pub resolved: String,
    /// What Automatic gives for this mod set.
    pub automatic: String,
}

fn owned(p: *const c_char) -> String {
    if p.is_null() {
        return String::new();
    }
    // SAFETY: a NUL-terminated string the service keeps until the process ends.
    unsafe { CStr::from_ptr(p) }.to_string_lossy().into_owned()
}

/// The `anvil.modset` service.
#[derive(Clone, Copy)]
pub struct Modset {
    table: Table<AnvilModsetService>,
}

impl fmt::Debug for Modset {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Modset")
            .field("size", &self.table.size())
            .finish()
    }
}

impl Modset {
    /// The service; `None` before Anvil 1.28.0.
    pub fn get(host: &Host) -> Option<Self> {
        // SAFETY: the table type of anvil.modset version 1.
        let table = unsafe { host.service::<AnvilModsetService>(SERVICE, VERSION) }?;
        Some(Self { table })
    }

    /// The C table, for what this crate does not wrap.
    pub fn c_api(&self) -> Table<AnvilModsetService> {
        self.table
    }

    /// The enabled mods, in the playset's order.
    pub fn mods(&self) -> Result<Vec<Mod>> {
        let count = function!(self.table, AnvilModsetService, count)?;
        let get = function!(self.table, AnvilModsetService, get)?;
        // SAFETY: no arguments.
        let n = unsafe { count() };
        let mut out = Vec::with_capacity(n as usize);
        for index in 0..n {
            let mut raw = AnvilMod {
                descriptor: ptr::null(),
                name: ptr::null(),
                version: ptr::null(),
                workshop_id: ptr::null(),
            };
            // SAFETY: an index below count() and a struct to fill.
            check(unsafe { get(index, &mut raw) }, || {
                format!("modset get {index}")
            })?;
            out.push(Mod {
                descriptor: owned(raw.descriptor),
                name: owned(raw.name),
                version: owned(raw.version),
                workshop_id: owned(raw.workshop_id),
            });
        }
        Ok(out)
    }

    /// The folder of the mod at `index` of [`mods`](Self::mods) (Anvil 1.29):
    /// its descriptor's `path`, absolute; the folder may not exist. `None` for
    /// a mod without one: a zipped mod, or a descriptor that cannot be read or
    /// names no path. An older Anvil gives an error.
    pub fn folder(&self, index: u32) -> Result<Option<String>> {
        let f = function!(self.table, AnvilModsetService, folder)?;
        let mut out: *const c_char = ptr::null();
        // SAFETY: an index and a pointer to fill.
        let result = unsafe { f(index, &mut out) };
        if result == ANVIL_ERROR_NOT_FOUND || result == ANVIL_ERROR_UNSUPPORTED {
            return Ok(None);
        }
        check(result, || format!("modset folder {index}"))?;
        Ok(Some(owned(out)))
    }

    /// The settings profile of the plugin (or module) of `host`; `None` when
    /// its `settings.toml` has no profile selector.
    pub fn profile(&self, host: &Host) -> Result<Option<Profile>> {
        let f = function!(self.table, AnvilModsetService, profile)?;
        let mut raw = AnvilModsetProfile {
            selected: ptr::null(),
            resolved: ptr::null(),
            automatic: ptr::null(),
        };
        // SAFETY: the plugin's own handle and a struct to fill.
        let result = unsafe { f(host.raw_plugin(), &mut raw) };
        if result == ANVIL_ERROR_NOT_DECLARED {
            return Ok(None);
        }
        check(result, || "modset profile".to_owned())?;
        Ok(Some(Profile {
            selected: owned(raw.selected),
            resolved: owned(raw.resolved),
            automatic: owned(raw.automatic),
        }))
    }
}
