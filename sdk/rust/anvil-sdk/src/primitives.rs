//! `anvil-game.primitives`: the game's own building blocks (anvil-game
//! 1.29.0) for a plugin with hooks of its own, so that it need not declare
//! their addresses again: the game's allocator, its `std::string`, the root of
//! its state with the live date, and its console.
//!
//! The allocator and the strings are the game's functions themselves:
//! callable on any thread, also inside a hook. [`Primitives::console`] only on
//! the game's main thread after an outer frame (from a handler of an
//! anvil-game event or from work queued with [`Game::run_on_main_thread`]), in
//! a session or in the menus; anywhere else [`ErrorCode::WrongPhase`].
//!
//! In multiplayer and ironman the allocator, the strings and the reads change
//! nothing of the campaign. A console command is one player's input outside
//! the game's update: the game refuses most of them there itself, and one it
//! lets through changes this machine only. [`Primitives::console`] runs it for
//! this plugin, with the checks of [`Commands`](crate::commands::Commands):
//! only with `affects_gameplay = true`, and not while Anvil suspends the
//! plugin.
//!
//! [`Game::run_on_main_thread`]: crate::game::Game::run_on_main_thread
//! [`ErrorCode::WrongPhase`]: crate::ErrorCode::WrongPhase

use std::ffi::{c_char, c_void};
use std::fmt;

use crate::error::{check, Result};
use crate::game::Date;
use crate::host::Host;
use crate::sys::{
    AnvilGameDate, AnvilGamePrimitivesService, AnvilPlugin, ANVIL_GAME_CONSOLE_MAX_TOKENS,
    ANVIL_GAME_PRIMITIVES_SERVICE_VERSION,
};
use crate::table::Table;

pub use crate::sys::AnvilGameString as GameString;

/// The service's name.
pub const SERVICE: &std::ffi::CStr = c"anvil-game.primitives";
/// The service's major version.
pub const VERSION: u32 = ANVIL_GAME_PRIMITIVES_SERVICE_VERSION;
/// At most this many tokens in one console line.
pub const CONSOLE_MAX_TOKENS: u32 = ANVIL_GAME_CONSOLE_MAX_TOKENS;

/// How much of a console answer [`Primitives::console`] keeps: a longer one
/// is cut at a whole character (a command runs once, so it is not asked again).
pub const CONSOLE_ANSWER_LIMIT: usize = 64 * 1024;

/// What the game answered to a console line.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ConsoleAnswer {
    /// The game's verdict: the command did what it was asked. An unknown
    /// command and one the game refused are `false`.
    pub success: bool,
    /// The game's answer as UTF-8, without its colour codes.
    pub text: String,
}

/// The `anvil-game.primitives` service, for this plugin.
#[derive(Clone, Copy)]
pub struct Primitives {
    table: Table<AnvilGamePrimitivesService>,
    plugin: *mut AnvilPlugin,
}

// SAFETY: the table lives for the process and its functions may be called from
// any thread (console answers WrongPhase off the main thread); the plugin
// handle is Anvil's, valid for the process, and only passed back to it.
unsafe impl Send for Primitives {}
// SAFETY: as for Send; the value is never written.
unsafe impl Sync for Primitives {}

impl fmt::Debug for Primitives {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Primitives")
            .field("size", &self.table.size())
            .finish()
    }
}

/// An empty game string (length 0, capacity 15), ready for
/// [`Primitives::string_assign`].
pub fn empty_string() -> GameString {
    // SAFETY: all zero is a valid value of the C struct (a buffer, two integers).
    let mut text: GameString = unsafe { std::mem::zeroed() };
    text.capacity = 15;
    text
}

impl Primitives {
    /// The service, running console lines for this plugin (or this module,
    /// for a module's host); `None` without anvil-game 1.29.0 or on a game
    /// build whose symbols for it are declared absent.
    pub fn get(host: &Host) -> Option<Self> {
        // SAFETY: the table type of anvil-game.primitives version 1.
        let table = unsafe { host.service::<AnvilGamePrimitivesService>(SERVICE, VERSION) }?;
        Some(Self {
            table,
            plugin: host.raw_plugin(),
        })
    }

    /// The C table, for what this crate does not wrap, and to hand the game's
    /// functions on (to code of the game's that calls them back).
    pub fn c_api(&self) -> Table<AnvilGamePrimitivesService> {
        self.table
    }

    /// `size` bytes from the game's heap (its operator new), for memory the
    /// game frees itself. When the heap cannot give them, the game's runtime
    /// throws a C++ exception, which cannot cross into Rust: it **ends the
    /// process**, where the game's own code would unwind. So pass a size that
    /// is checked, never one that a file or a save gives as it is.
    pub fn alloc(&self, size: usize) -> Result<*mut c_void> {
        let f = function!(self.table, AnvilGamePrimitivesService, alloc)?;
        // SAFETY: the game's operator new takes any size.
        Ok(unsafe { f(size as u64) })
    }

    /// Frees what [`Primitives::alloc`] or the game gave (its operator
    /// delete); null does nothing.
    ///
    /// # Safety
    /// `memory` is null or came from the game's heap and is not freed yet.
    pub unsafe fn free(&self, memory: *mut c_void) -> Result<()> {
        let f = function!(self.table, AnvilGamePrimitivesService, free)?;
        // SAFETY: the caller's promise.
        unsafe { f(memory) };
        Ok(())
    }

    /// Sets `text` to a copy of `bytes`, with the game's allocator (its
    /// `std::string` assign).
    ///
    /// # Safety
    /// `text` points to a valid game string: one the game made, or
    /// [`empty_string`].
    pub unsafe fn string_assign(&self, text: *mut GameString, bytes: &[u8]) -> Result<()> {
        let f = function!(self.table, AnvilGamePrimitivesService, string_assign)?;
        // SAFETY: the caller's promise; `bytes` is valid for its length.
        unsafe { f(text, bytes.as_ptr().cast::<c_char>(), bytes.len() as u64) };
        Ok(())
    }

    /// Frees what a long `text` holds and leaves it empty (length 0,
    /// capacity 15), ready to be assigned again.
    ///
    /// # Safety
    /// `text` points to a valid game string.
    pub unsafe fn string_free(&self, text: *mut GameString) -> Result<()> {
        let f = function!(self.table, AnvilGamePrimitivesService, string_free)?;
        // SAFETY: the caller's promise.
        unsafe { f(text) };
        Ok(())
    }

    /// The address of the game's root object, which holds its state;
    /// [`ErrorCode::WrongPhase`](crate::ErrorCode::WrongPhase) before the
    /// game made it. Callable from any thread.
    pub fn root(&self) -> Result<usize> {
        let f = function!(self.table, AnvilGamePrimitivesService, root)?;
        let mut out = 0usize;
        // SAFETY: the service's function with a valid out pointer.
        check(unsafe { f(&mut out) }, || "primitives root")?;
        Ok(out)
    }

    /// The date in the root now, and the game's own number for it (hours
    /// since 1 January of year -5000 in 365-day years): inside the game's
    /// update the day it works on, where [`Game::date`] keeps the last
    /// frame's. At the main menu the root holds the game's start, 11 November
    /// 1444, with session 0. `WrongPhase` before the game has made its root
    /// and while a save is read into it. Callable from any thread.
    ///
    /// [`Game::date`]: crate::game::Game::date
    pub fn date_now(&self) -> Result<(Date, i32)> {
        let f = function!(self.table, AnvilGamePrimitivesService, date_now)?;
        let mut date = AnvilGameDate {
            size: std::mem::size_of::<AnvilGameDate>() as u32,
            year: 0,
            month: 0,
            day: 0,
            session: 0,
        };
        let mut hours = 0i32;
        // SAFETY: the service's function with valid out pointers.
        check(unsafe { f(&mut date, &mut hours) }, || {
            "primitives date_now"
        })?;
        Ok((Date::from_raw(&date), hours))
    }

    /// Runs one console command for this plugin, as the player's console runs
    /// a line: its name and arguments as `tokens` (1 to
    /// [`CONSOLE_MAX_TOKENS`], none empty). The game's own gates stay: where it
    /// refuses the player a command, it answers `success: false` here.
    ///
    /// Only a plugin with `affects_gameplay = true`, and only while Anvil has
    /// not suspended it (ironman or multiplayer without the player's opt-in):
    /// `Unsupported` and `Suspended` otherwise, and nothing reaches the game.
    /// `anvil.log` names the plugin and the command. The first `console`,
    /// without a caller and its checks, stays in the C table
    /// ([`c_api`](Primitives::c_api)). With an anvil-game whose
    /// service has no `console_as` (a build of 1.29.0's development before
    /// it), the line runs without that check, as its `console` runs it.
    ///
    /// `InvalidArgument` for bad tokens, `WrongPhase` off the moment above or
    /// before the game made its console, `Internal` when the game's answer is
    /// not a string. A fault inside the command goes on to the crash handler,
    /// as from the player's console.
    pub fn console(&self, tokens: &[&str]) -> Result<ConsoleAnswer> {
        let as_plugin = field!(self.table, AnvilGamePrimitivesService, console_as).flatten();
        let owned: Vec<_> = tokens.iter().map(|t| crate::text::c_string(t)).collect();
        let pointers: Vec<*const c_char> = owned.iter().map(|t| t.as_ptr()).collect();
        let mut buffer = vec![0u8; CONSOLE_ANSWER_LIMIT];
        let mut length = 0u32;
        let mut success = 0i32;
        let result = if let Some(f) = as_plugin {
            // SAFETY: `pointers` holds NUL-terminated strings that outlive the
            // call; the service writes at most `capacity` bytes into `buffer`;
            // the plugin handle is Anvil's.
            unsafe {
                f(
                    self.plugin,
                    pointers.as_ptr(),
                    pointers.len() as u32,
                    buffer.as_mut_ptr().cast::<c_char>(),
                    buffer.len() as u32,
                    &mut length,
                    &mut success,
                )
            }
        } else {
            let f = function!(self.table, AnvilGamePrimitivesService, console)?;
            // SAFETY: as above, without the plugin.
            unsafe {
                f(
                    pointers.as_ptr(),
                    pointers.len() as u32,
                    buffer.as_mut_ptr().cast::<c_char>(),
                    buffer.len() as u32,
                    &mut length,
                    &mut success,
                )
            }
        };
        check(result, || {
            format!(
                "primitives console {}",
                tokens.first().copied().unwrap_or("")
            )
        })?;
        let written = buffer.iter().position(|&b| b == 0).unwrap_or(buffer.len());
        buffer.truncate(written);
        Ok(ConsoleAnswer {
            success: success != 0,
            text: String::from_utf8_lossy(&buffer).into_owned(),
        })
    }
}
