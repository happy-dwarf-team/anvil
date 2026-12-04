//! The services of the standard plugin anvil-script (`anvil_script.h`).
//!
//! **`anvil-script.effects`** ([`Effects`], ADR 0008): effects of the
//! plugin's own in EU4's script language. A mod writes `chisel_set_terrain =
//! mountain` in an event option, a decision or a scripted effect; the game
//! parses it as one of its own effects and, when it runs it, calls the
//! plugin's handler with the value and the scope. Only an early plugin
//! (`phase = "early"`) with `affects_gameplay = true` registers, and only in
//! its [`Plugin::load`](crate::Plugin), before the game parses its first
//! effect. Keys are `<owner>_<name>`: the plugin's id with `-` as `_`, lower
//! case. The handlers run where the game runs its own effects and tooltips
//! (the main thread, inside a command or the day). There
//! [`World`](crate::world::World) answers since anvil-game 1.29.0
//! ([`World::version`](crate::world::World::version) 2) and answered
//! `WrongPhase` before. In multiplayer every client runs its own copy of the
//! effect, so `execute` must be deterministic. While Anvil suspends the
//! plugin, its effects do nothing.
//!
//! An effect may also take a block, `chisel_shape = { terrain = mountains
//! height = 3 }` (anvil-script 1.29.0, [`Effects::version`] 2):
//! [`Effects::register_block`] registers it, and its handlers get a
//! [`BlockCall`] with the block's members, each a name and a value, in the
//! file's order.
//!
//! **`anvil-script.day_end`** ([`DayEnd`], ADR 0009): a callback at the Day
//! end, once a day after the game has finished the day (with its month and
//! year), on the main thread, when no worker thread of the day runs, before
//! the game compares checksums. Only a plugin with `affects_gameplay = true`
//! subscribes, and only before the first Day end of the process: in its
//! `Plugin::load`. The handler runs inside the game's day command, where
//! `World` answers by the same rule and reads the finished day, must be
//! deterministic for multiplayer, and is not called while Anvil suspends the
//! plugin.
//!
//! **`anvil-script.scripted_effects`** ([`ScriptedEffects`], ADR 0018): how a
//! gameplay plugin changes the world. Inside its own Day end handler or its
//! own effect's `execute` it runs a scripted effect of a mod (a file in
//! `common/scripted_effects`) on a province or on a country, with the values
//! it computed as the effect's arguments. The game's own effects make the
//! change, at a point every multiplayer client reaches in the same order, so
//! what the plugin passes must not depend on what differs between clients.
//! Not in a tooltip handler, not after a frame, and not while Anvil suspends
//! the plugin (its handlers are not called then).
//!
//! **`anvil-script.triggers`** ([`Triggers`], ADR 0020): how a plugin asks
//! the game's script a question. It compiles a trigger once, script text the
//! game's own reader parses (what a mod writes inside `potential = { ... }`),
//! and evaluates it on a province or a country, with `ROOT` the scope or a
//! country it names. Any plugin may ask, also one with `affects_gameplay =
//! false`: a question changes nothing. Compile on the main thread once the
//! game is ready; evaluate where [`World`](crate::world::World) answers.
//!
//! Depend on anvil-script in plugin.toml (`[[dependencies]] id =
//! "anvil-script"`, `version = "^1.16"` for the effects, `"^1.18"` for the Day
//! end, `"^1.29"` for an effect with a block and for the scripted effects,
//! `"^1.29"` for the triggers) and look the services up with
//! [`Effects::get`], [`DayEnd::get`], [`ScriptedEffects::get`] and
//! [`Triggers::get`].
//!
//! ```no_run
//! use anvil::script::{Call, Effects};
//! # fn load(host: &anvil::Host) -> anvil::Result<()> {
//! let effects = Effects::get(host).expect("anvil-script.effects");
//! effects.register_with_tooltip(
//!     host,
//!     "hello_script_log",
//!     |call: &Call<'_>| {
//!         if let Some(host) = anvil::Host::current() {
//!             host.log(anvil::LogLevel::Info, format_args!("{} in {:?}", call.value, call.province));
//!         }
//!     },
//!     |call: &Call<'_>| Some(format!("Writes \"{}\" to anvil.log", call.value)),
//! )?;
//! # Ok(())
//! # }
//! ```

use std::borrow::Cow;
use std::ffi::{c_char, c_void, CStr, CString};
use std::fmt;
use std::ptr;
use std::sync::atomic::AtomicBool;

use crate::error::{check, Error, ErrorCode, Result};
use crate::event::read_sized;
use crate::host::Host;
use crate::panic::run_callback;
use crate::sys::{
    AnvilGameTag, AnvilPlugin, AnvilScriptArgument, AnvilScriptCall, AnvilScriptDay,
    AnvilScriptDayEndService, AnvilScriptEffect, AnvilScriptEffectsService, AnvilScriptMember,
    AnvilScriptRun, AnvilScriptScriptedEffectsService, AnvilScriptTrigger, AnvilScriptTriggerScope,
    AnvilScriptTriggersService, ANVIL_SCRIPT_DAY_END_SERVICE_VERSION, ANVIL_SCRIPT_DAY_NEW_MONTH,
    ANVIL_SCRIPT_DAY_NEW_YEAR, ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION,
    ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION_2, ANVIL_SCRIPT_EFFECT_BLOCK,
    ANVIL_SCRIPT_SCRIPTED_EFFECTS_SERVICE_VERSION, ANVIL_SCRIPT_TRIGGERS_SERVICE_VERSION,
};
use crate::table::Table;
use crate::Tag;

/// The Day end service's name.
pub const SERVICE: &CStr = c"anvil-script.day_end";
/// The Day end service's major version.
pub const VERSION: u32 = ANVIL_SCRIPT_DAY_END_SERVICE_VERSION;

/// The scripted effects service's name.
pub const SCRIPTED_EFFECTS_SERVICE: &CStr = c"anvil-script.scripted_effects";
/// The scripted effects service's major version.
pub const SCRIPTED_EFFECTS_VERSION: u32 = ANVIL_SCRIPT_SCRIPTED_EFFECTS_SERVICE_VERSION;

/// The triggers service's name.
pub const TRIGGERS_SERVICE: &CStr = c"anvil-script.triggers";
/// The triggers service's major version.
pub const TRIGGERS_VERSION: u32 = ANVIL_SCRIPT_TRIGGERS_SERVICE_VERSION;

/// The effects service's name.
pub const EFFECTS_SERVICE: &CStr = c"anvil-script.effects";
/// The effects service's major version.
pub const EFFECTS_VERSION: u32 = ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION;
/// The effects service's second version (anvil-script 1.29.0): the same
/// table, and an effect may take a block.
pub const EFFECTS_VERSION_2: u32 = ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION_2;

// ---- the effects --------------------------------------------------------------

/// One execution or description of one effect: valid only during the call.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Call<'a> {
    /// The registered key, e.g. `chisel_set_terrain`.
    pub key: &'a str,
    /// The right-hand side as the file has it, without quotes: `mountain`,
    /// `yes`. Bytes that are not UTF-8 (a file in the game's own code page)
    /// come as U+FFFD.
    pub value: Cow<'a, str>,
    /// The scope's province ID; `None` when the scope has none.
    pub province: Option<i32>,
    /// The scope's country; `None` when the scope has none.
    pub country: Option<Tag>,
}

impl<'a> Call<'a> {
    /// The call anvil-script passes, `None` for a NULL key.
    ///
    /// # Safety
    /// The call's strings are NUL-terminated and outlive `'a`.
    unsafe fn from_raw(raw: &AnvilScriptCall) -> Option<Self> {
        if raw.key.is_null() {
            return None;
        }
        // SAFETY: NUL-terminated strings anvil-script keeps for the call.
        let key = unsafe { CStr::from_ptr(raw.key) }.to_str().ok()?;
        let value = if raw.value.is_null() {
            Cow::Borrowed("")
        } else {
            // SAFETY: as above.
            unsafe { CStr::from_ptr(raw.value) }.to_string_lossy()
        };
        let province = (raw.scope.province != 0).then_some(raw.scope.province);
        let country = Tag::from_raw(&AnvilGameTag {
            text: raw.scope.country,
        });
        Some(Self {
            key,
            value,
            province,
            country,
        })
    }
}

/// One member of a block effect's block, `name = value`.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Member<'a> {
    /// The left-hand side, as the file has it.
    pub name: Cow<'a, str>,
    /// The right-hand side, without quotes. Bytes that are not UTF-8 come as
    /// U+FFFD, as in [`Call::value`].
    pub value: Cow<'a, str>,
}

/// One execution or description of an effect registered with
/// [`Effects::register_block`]: valid only during the call.
#[derive(Clone, Debug, PartialEq, Eq)]
#[non_exhaustive]
pub struct BlockCall<'a> {
    /// The key and the scope. Its `value` is empty when the file gave a
    /// block, and the plain value for `key = value`, which a block effect
    /// still takes.
    pub call: Call<'a>,
    /// The block's members in the file's order; none for `key = value` and for
    /// `key = { }`. anvil-script leaves out a member past its limits (32
    /// members, a name of 1 to 63 bytes, a value of at most 255) and one whose
    /// value is itself a block, and logs each once per key.
    pub members: Vec<Member<'a>>,
}

impl<'a> BlockCall<'a> {
    /// The value of the first member called `name` (the game's script keys
    /// are case-sensitive, and so is this); `None` when the block has none.
    pub fn member(&self, name: &str) -> Option<&str> {
        self.members
            .iter()
            .find(|member| member.name == name)
            .map(|member| member.value.as_ref())
    }

    /// The call anvil-script passes, `None` for a NULL pointer or a key.
    ///
    /// # Safety
    /// `raw` is NULL or points to a call whose strings and members are valid
    /// and outlive `'a`.
    unsafe fn from_raw(raw: *const AnvilScriptCall) -> Option<Self> {
        // SAFETY: the caller's pointer, NULL or valid for the call, starts with
        // the size anvil-script knows: a call of an older anvil-script is read
        // only that far, the rest zero (no strings, no scope, no members).
        let raw = unsafe { read_sized::<AnvilScriptCall>(raw.cast()) }?;
        // SAFETY: the caller's strings.
        let call = unsafe { Call::from_raw(&raw) }?;
        let mut members = Vec::new();
        if !raw.members.is_null() {
            members.reserve_exact(raw.member_count as usize);
            for index in 0..raw.member_count as usize {
                // SAFETY: `member_count` members anvil-script keeps for the call.
                let member: AnvilScriptMember = unsafe { raw.members.add(index).read() };
                if member.name.is_null() {
                    continue;
                }
                // SAFETY: NUL-terminated strings anvil-script keeps for the call.
                let name = unsafe { CStr::from_ptr(member.name) }.to_string_lossy();
                let value = if member.value.is_null() {
                    Cow::Borrowed("")
                } else {
                    // SAFETY: as above.
                    unsafe { CStr::from_ptr(member.value) }.to_string_lossy()
                };
                members.push(Member { name, value });
            }
        }
        Some(Self { call, members })
    }
}

/// The `anvil-script.effects` service.
#[derive(Clone, Copy)]
pub struct Effects {
    table: Table<AnvilScriptEffectsService>,
    version: u32,
}

impl fmt::Debug for Effects {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Effects")
            .field("size", &self.table.size())
            .field("version", &self.version)
            .finish()
    }
}

struct EffectAdapter<E, D> {
    execute: E,
    describe: Option<D>,
    execute_panicked: AtomicBool,
    describe_panicked: AtomicBool,
}

unsafe extern "C" fn execute_adapter<E, D>(context: *mut c_void, call: *const AnvilScriptCall)
where
    E: Fn(&BlockCall<'_>) + Send + Sync + 'static,
    D: Fn(&BlockCall<'_>) -> Option<String> + Send + Sync + 'static,
{
    // SAFETY: the adapter register leaked, never freed.
    let adapter = unsafe { &*context.cast::<EffectAdapter<E, D>>() };
    // SAFETY: anvil-script's call, valid for this call.
    let Some(call) = (unsafe { BlockCall::from_raw(call) }) else {
        return;
    };
    run_callback("script effect", &adapter.execute_panicked, (), || {
        (adapter.execute)(&call)
    });
}

/// Writes the first line of `line` into the caller's buffer, cut at a whole
/// character, and gives the whole line's length in bytes, as `snprintf` does.
///
/// # Safety
/// `utf8` has room for `capacity` bytes, or `capacity` is 0.
unsafe fn write_line(line: &str, utf8: *mut c_char, capacity: u32) -> u32 {
    let end = line.find(['\n', '\r', '\0']).unwrap_or(line.len());
    let line = &line[..end];
    if capacity > 0 && !utf8.is_null() {
        let mut length = line.len().min(capacity as usize - 1);
        while !line.is_char_boundary(length) {
            length -= 1;
        }
        // SAFETY: `length` < `capacity` bytes into the caller's buffer.
        unsafe {
            ptr::copy_nonoverlapping(line.as_ptr(), utf8.cast::<u8>(), length);
            *utf8.add(length) = 0;
        }
    }
    u32::try_from(line.len()).unwrap_or(u32::MAX)
}

unsafe extern "C" fn describe_adapter<E, D>(
    context: *mut c_void,
    call: *const AnvilScriptCall,
    utf8: *mut c_char,
    capacity: u32,
) -> u32
where
    E: Fn(&BlockCall<'_>) + Send + Sync + 'static,
    D: Fn(&BlockCall<'_>) -> Option<String> + Send + Sync + 'static,
{
    // SAFETY: the adapter register leaked, never freed.
    let adapter = unsafe { &*context.cast::<EffectAdapter<E, D>>() };
    let Some(describe) = adapter.describe.as_ref() else {
        return 0;
    };
    // SAFETY: anvil-script's call, valid for this call.
    let Some(call) = (unsafe { BlockCall::from_raw(call) }) else {
        return 0;
    };
    run_callback(
        "script effect tooltip",
        &adapter.describe_panicked,
        0,
        || {
            match describe(&call) {
                // SAFETY: anvil-script's buffer of `capacity` bytes.
                Some(line) if !line.is_empty() => unsafe { write_line(&line, utf8, capacity) },
                _ => 0,
            }
        },
    )
}

/// The type of the describe handler of an effect without a tooltip. The
/// adapters take every effect's call as a [`BlockCall`]; a plain effect's
/// handlers get its `call`.
type NoDescribe = fn(&BlockCall<'_>) -> Option<String>;

impl Effects {
    /// The service, its newest version first; `None` without anvil-script or
    /// on an Anvil older than 1.16.
    pub fn get(host: &Host) -> Option<Self> {
        [EFFECTS_VERSION_2, EFFECTS_VERSION]
            .into_iter()
            .find_map(|version| {
                // SAFETY: the table type of anvil-script.effects; version 2 is
                // the same table.
                let table =
                    unsafe { host.service::<AnvilScriptEffectsService>(EFFECTS_SERVICE, version) }?;
                Some(Self { table, version })
            })
    }

    /// The service version found: with 2 (anvil-script 1.29.0) an effect may
    /// take a block ([`register_block`](Self::register_block)); with 1 only
    /// `key = value`.
    pub fn version(&self) -> u32 {
        self.version
    }

    /// The C table, for what this crate does not wrap.
    pub fn c_api(&self) -> Table<AnvilScriptEffectsService> {
        self.table
    }

    /// Registers the effect `key` with no line of its own in tooltips.
    /// `execute` runs each time the game runs the effect. Results, in the order
    /// anvil-script checks them: `WrongKind` for a plugin with
    /// `affects_gameplay = false`; `WrongPhase` for a plugin that is not early,
    /// or once the game has parsed an effect; `InvalidArgument` for a key that
    /// is not `<owner>_<name>` (or holds a NUL); `AlreadyExists` for a taken
    /// key; `OutOfMemory` past 256 keys. The handler is kept for the process;
    /// a panic in it is logged once and the game's command goes on.
    pub fn register<E>(&self, host: &Host, key: &str, execute: E) -> Result<()>
    where
        E: Fn(&Call<'_>) + Send + Sync + 'static,
    {
        self.register_raw::<_, NoDescribe>(
            host,
            key,
            0,
            move |call: &BlockCall<'_>| execute(&call.call),
            None,
        )
    }

    /// Registers the effect `key` as [`register`](Self::register) does, with
    /// a tooltip line: `describe` gives the line (UTF-8, its first line only)
    /// or `None` for none, for the scope the tooltip is built for. Text past
    /// anvil-script's buffer is cut at a whole character.
    pub fn register_with_tooltip<E, D>(
        &self,
        host: &Host,
        key: &str,
        execute: E,
        describe: D,
    ) -> Result<()>
    where
        E: Fn(&Call<'_>) + Send + Sync + 'static,
        D: Fn(&Call<'_>) -> Option<String> + Send + Sync + 'static,
    {
        self.register_raw(
            host,
            key,
            0,
            move |call: &BlockCall<'_>| execute(&call.call),
            Some(move |call: &BlockCall<'_>| describe(&call.call)),
        )
    }

    /// Registers the effect `key` as one that also takes a block, with no line
    /// of its own in tooltips: a mod writes `key = { name = value ... }`, and
    /// `execute` gets the members in [`BlockCall::members`]. `key = value`
    /// still reaches it, with no members. Results as for
    /// [`register`](Self::register), and `Unsupported` when the service is
    /// version 1 (an anvil-script older than 1.29.0; nothing is registered) or
    /// when anvil-script does not know the block reader of this build of the
    /// game.
    pub fn register_block<E>(&self, host: &Host, key: &str, execute: E) -> Result<()>
    where
        E: Fn(&BlockCall<'_>) + Send + Sync + 'static,
    {
        self.needs_blocks(key)?;
        self.register_raw::<E, NoDescribe>(host, key, ANVIL_SCRIPT_EFFECT_BLOCK, execute, None)
    }

    /// Registers the effect `key` as [`register_block`](Self::register_block)
    /// does, with a tooltip line as in
    /// [`register_with_tooltip`](Self::register_with_tooltip); `describe` gets
    /// the members too.
    pub fn register_block_with_tooltip<E, D>(
        &self,
        host: &Host,
        key: &str,
        execute: E,
        describe: D,
    ) -> Result<()>
    where
        E: Fn(&BlockCall<'_>) + Send + Sync + 'static,
        D: Fn(&BlockCall<'_>) -> Option<String> + Send + Sync + 'static,
    {
        self.needs_blocks(key)?;
        self.register_raw(
            host,
            key,
            ANVIL_SCRIPT_EFFECT_BLOCK,
            execute,
            Some(describe),
        )
    }

    /// `Unsupported` when the service found is version 1, which takes no flag.
    fn needs_blocks(&self, key: &str) -> Result<()> {
        if self.version >= EFFECTS_VERSION_2 {
            return Ok(());
        }
        Err(Error::new(
            ErrorCode::Unsupported,
            format!(
                "register effect {key:?}: an effect that takes a block needs version 2 of \
                 anvil-script.effects (anvil-script 1.29.0)"
            ),
        ))
    }

    fn register_raw<E, D>(
        &self,
        host: &Host,
        key: &str,
        flags: u32,
        execute: E,
        describe: Option<D>,
    ) -> Result<()>
    where
        E: Fn(&BlockCall<'_>) + Send + Sync + 'static,
        D: Fn(&BlockCall<'_>) -> Option<String> + Send + Sync + 'static,
    {
        let f = function!(self.table, AnvilScriptEffectsService, register_effect)?;
        let c_key = CString::new(key).map_err(|_| {
            Error::new(
                ErrorCode::InvalidArgument,
                format!("register effect {key:?}: the key holds a NUL"),
            )
        })?;
        let has_describe = describe.is_some();
        // Never freed: anvil-script keeps the callbacks and the context for the
        // process (it copies the key and the table's fields).
        let adapter: &'static EffectAdapter<E, D> = Box::leak(Box::new(EffectAdapter {
            execute,
            describe,
            execute_panicked: AtomicBool::new(false),
            describe_panicked: AtomicBool::new(false),
        }));
        let effect = AnvilScriptEffect {
            size: std::mem::size_of::<AnvilScriptEffect>() as u32,
            flags,
            key: c_key.as_ptr(),
            execute: Some(execute_adapter::<E, D>),
            describe: if has_describe {
                Some(describe_adapter::<E, D>)
            } else {
                None
            },
            context: ptr::from_ref(adapter).cast_mut().cast(),
        };
        // SAFETY: this plugin's handle and an effect whose key lives until the
        // call returns, with callbacks and a context that live for the process.
        check(unsafe { f(host.raw_plugin(), &effect) }, || {
            format!("register effect {key:?}")
        })
    }
}

// ---- the Day end --------------------------------------------------------------

/// The day that just ended: the date the game computed it for, which
/// `anvil-game.day` reports after the frame.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub struct Day {
    /// The year.
    pub year: i32,
    /// 1–12.
    pub month: i32,
    /// 1–31.
    pub day: i32,
    /// The 1st of a month: the game ran its monthly update in this day.
    pub new_month: bool,
    /// 1 January: the game also ran its yearly update.
    pub new_year: bool,
}

impl Day {
    fn from_raw(raw: &AnvilScriptDay) -> Self {
        Self {
            year: raw.year,
            month: raw.month,
            day: raw.day,
            new_month: raw.flags & ANVIL_SCRIPT_DAY_NEW_MONTH != 0,
            new_year: raw.flags & ANVIL_SCRIPT_DAY_NEW_YEAR != 0,
        }
    }
}

/// The `anvil-script.day_end` service.
#[derive(Clone, Copy)]
pub struct DayEnd {
    table: Table<AnvilScriptDayEndService>,
}

impl fmt::Debug for DayEnd {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("DayEnd")
            .field("size", &self.table.size())
            .finish()
    }
}

struct Adapter<F> {
    handler: F,
    panicked: AtomicBool,
}

unsafe extern "C" fn day_end_adapter<F>(context: *mut c_void, day: *const AnvilScriptDay)
where
    F: Fn(&Day) + Send + Sync + 'static,
{
    // SAFETY: the adapter subscribe leaked, never freed.
    let adapter = unsafe { &*context.cast::<Adapter<F>>() };
    // SAFETY: anvil-script passes its day for the call (or NULL, never seen),
    // read only as far as its size.
    let Some(raw) = (unsafe { read_sized::<AnvilScriptDay>(day.cast()) }) else {
        return;
    };
    let day = Day::from_raw(&raw);
    run_callback("day end", &adapter.panicked, (), || (adapter.handler)(&day));
}

impl DayEnd {
    /// The service; `None` without anvil-script, on an Anvil older than 1.18,
    /// or on a build without the Day end's symbols.
    pub fn get(host: &Host) -> Option<Self> {
        // SAFETY: the table type of anvil-script.day_end version 1.
        let table = unsafe { host.service::<AnvilScriptDayEndService>(SERVICE, VERSION) }?;
        Some(Self { table })
    }

    /// The C table, for what this crate does not wrap.
    pub fn c_api(&self) -> Table<AnvilScriptDayEndService> {
        self.table
    }

    /// Calls `handler` at every Day end, after the handlers that subscribed
    /// before it. `WrongKind` for a plugin with `affects_gameplay = false`,
    /// `WrongPhase` once the game has ended a day. The handler is kept for
    /// the process; a panic in it is logged once and that Day end goes on.
    pub fn subscribe<F>(&self, host: &Host, handler: F) -> Result<()>
    where
        F: Fn(&Day) + Send + Sync + 'static,
    {
        let f = function!(self.table, AnvilScriptDayEndService, subscribe)?;
        // Never freed: anvil-script keeps the subscription for the process.
        let adapter: &'static Adapter<F> = Box::leak(Box::new(Adapter {
            handler,
            panicked: AtomicBool::new(false),
        }));
        // SAFETY: this plugin's handle, a callback of the C type and its
        // context, which live for the process.
        check(
            unsafe {
                f(
                    host.raw_plugin(),
                    Some(day_end_adapter::<F>),
                    ptr::from_ref(adapter).cast_mut().cast(),
                )
            },
            || "day end subscribe".to_string(),
        )
    }
}

// ---- a mod's scripted effects -------------------------------------------------

/// What a scripted effect runs on: the scope and its `ROOT`. There is no
/// `FROM`.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Target {
    /// A province, by its ID (above 0). Needs anvil-game, which checks the ID.
    Province(i32),
    /// A country, by its tag in upper case, as the game writes it.
    Country(Tag),
}

/// The `anvil-script.scripted_effects` service.
#[derive(Clone, Copy)]
pub struct ScriptedEffects {
    table: Table<AnvilScriptScriptedEffectsService>,
}

impl fmt::Debug for ScriptedEffects {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("ScriptedEffects")
            .field("size", &self.table.size())
            .finish()
    }
}

impl ScriptedEffects {
    /// The service; `None` without anvil-script, on an Anvil older than 1.29,
    /// or on a build without the service's symbols.
    pub fn get(host: &Host) -> Option<Self> {
        // SAFETY: the table type of anvil-script.scripted_effects version 1.
        let table = unsafe {
            host.service::<AnvilScriptScriptedEffectsService>(
                SCRIPTED_EFFECTS_SERVICE,
                SCRIPTED_EFFECTS_VERSION,
            )
        }?;
        Some(Self { table })
    }

    /// The C table, for what this crate does not wrap.
    pub fn c_api(&self) -> Table<AnvilScriptScriptedEffectsService> {
        self.table
    }

    /// Runs the mod's scripted effect `effect` on `target`, with each
    /// `(name, value)` of `arguments` in place of `$name$`. The effect has run
    /// when this returns `Ok`.
    ///
    /// A name is `[A-Za-z0-9_]`, a value `[A-Za-z0-9_.:@-]` (a number, a name
    /// or a tag), at most 16 of them. anvil-script keeps each effect it has
    /// built, by name and arguments, so round computed numbers to few values.
    /// A random choice inside the effect comes from a seed anvil-script
    /// derives, the same on every client.
    ///
    /// Results, in the order anvil-script checks them: `WrongKind` for a
    /// plugin with `affects_gameplay = false`; `WrongPhase` outside the
    /// plugin's own Day end handler or effect `execute`; `Limit` for more than
    /// 16 arguments, or a run from inside a run more than 4 deep;
    /// `InvalidArgument` for a name or a value that is not as above (or holds
    /// a NUL), the same argument twice, or a province ID that is not above 0;
    /// `Unsupported` for a province without anvil-game's world to check it
    /// (also while a save loads); `NotFound` for a scripted effect, a country
    /// or a province the game does not have; `OutOfMemory`.
    pub fn run(
        &self,
        host: &Host,
        effect: &str,
        arguments: &[(&str, &str)],
        target: Target,
    ) -> Result<()> {
        let f = function!(self.table, AnvilScriptScriptedEffectsService, run)?;
        let text = |what: &str, text: &str| {
            CString::new(text).map_err(|_| {
                Error::new(
                    ErrorCode::InvalidArgument,
                    format!("run scripted effect {effect:?}: {what} holds a NUL"),
                )
            })
        };
        let c_effect = text("the name", effect)?;
        let mut texts = Vec::with_capacity(arguments.len());
        for (name, value) in arguments {
            texts.push((
                text("an argument's name", name)?,
                text("an argument's value", value)?,
            ));
        }
        let raw: Vec<AnvilScriptArgument> = texts
            .iter()
            .map(|(name, value)| AnvilScriptArgument {
                name: name.as_ptr(),
                value: value.as_ptr(),
            })
            .collect();
        let (province, country) = match target {
            Target::Province(id) => (id, [0; 4]),
            Target::Country(tag) => (0, tag.to_raw().text),
        };
        let run = AnvilScriptRun {
            size: std::mem::size_of::<AnvilScriptRun>() as u32,
            argument_count: raw.len() as u32,
            effect: c_effect.as_ptr(),
            arguments: if raw.is_empty() {
                ptr::null()
            } else {
                raw.as_ptr()
            },
            province,
            country,
        };
        // SAFETY: this plugin's handle and a run whose texts live until the
        // call returns; anvil-script reads them during the call only.
        check(unsafe { f(host.raw_plugin(), &run) }, || {
            format!("run scripted effect {effect:?}")
        })
    }
}

// ---- game triggers ------------------------------------------------------------

/// What a trigger is evaluated on: the scope, and its `ROOT`.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub struct TriggerScope {
    /// The province or the country the trigger reads.
    pub target: Target,
    /// `ROOT`: a country, or `None` for the scope itself.
    pub root: Option<Tag>,
}

impl TriggerScope {
    /// A province, its own `ROOT`. A province's scope has no country of its
    /// own; `owner = { ... }` reads its owner.
    pub fn province(id: i32) -> Self {
        Self {
            target: Target::Province(id),
            root: None,
        }
    }

    /// A country, its own `ROOT`.
    pub fn country(tag: Tag) -> Self {
        Self {
            target: Target::Country(tag),
            root: None,
        }
    }

    /// The same scope with `ROOT` the country `root`: for a province, the form
    /// the game uses when it highlights a decision's provinces, so that
    /// `is_core = ROOT` asks about that country.
    pub fn with_root(self, root: Tag) -> Self {
        Self {
            root: Some(root),
            ..self
        }
    }

    fn to_raw(self) -> AnvilScriptTriggerScope {
        let (province, country) = match self.target {
            Target::Province(id) => (id, [0; 4]),
            Target::Country(tag) => (0, tag.c_text()),
        };
        AnvilScriptTriggerScope {
            size: std::mem::size_of::<AnvilScriptTriggerScope>() as u32,
            province,
            country,
            root: self.root.map_or([0; 4], Tag::c_text),
        }
    }
}

/// The `anvil-script.triggers` service.
#[derive(Clone, Copy)]
pub struct Triggers {
    table: Table<AnvilScriptTriggersService>,
}

impl fmt::Debug for Triggers {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Triggers")
            .field("size", &self.table.size())
            .finish()
    }
}

impl Triggers {
    /// The service; `None` without anvil-script, on an Anvil older than 1.29,
    /// or on a build without the service's symbols.
    pub fn get(host: &Host) -> Option<Self> {
        // SAFETY: the table type of anvil-script.triggers version 1.
        let table = unsafe {
            host.service::<AnvilScriptTriggersService>(TRIGGERS_SERVICE, TRIGGERS_VERSION)
        }?;
        Some(Self { table })
    }

    /// The C table, for what this crate does not wrap.
    pub fn c_api(&self) -> Table<AnvilScriptTriggersService> {
        self.table
    }

    /// Compiles `text`, what a mod writes inside a trigger block, with the
    /// game's own reader: `owner = { is_core = ROOT } NOT = { owned_by = ROOT
    /// }`. A mod's scripted trigger is named inside the text, with its
    /// arguments. `source` names the text in `anvil.log`'s line when the game
    /// refuses it (`None`: the plugin's id); the game's own lines in
    /// `error.log` name no file and count lines from the text's first. The
    /// [`Trigger`] is released when it is dropped.
    ///
    /// The text is ASCII (tab, line breaks and 0x20-0x7E), at most 16384
    /// bytes, its braces balanced and its quotes closed outside comments; a
    /// source is printable ASCII, 1-255 bytes.
    ///
    /// Results, in the order anvil-script checks them: `Unsupported` without
    /// anvil-game's game service; `WrongPhase` before the game is ready or off
    /// its main thread; `InvalidArgument` for a text or a source that is not
    /// as above (or holds a NUL); `Limit` when the plugin holds 1024 compiled
    /// triggers; `InvalidArgument` when the game's reader reported a fault in
    /// the text (its lines are in `error.log`) or the game refused the trigger
    /// it read; `OutOfMemory`.
    pub fn compile(&self, host: &Host, text: &str, source: Option<&str>) -> Result<Trigger> {
        let f = function!(self.table, AnvilScriptTriggersService, compile)?;
        let release = function!(self.table, AnvilScriptTriggersService, release)?;
        let c_text = CString::new(text).map_err(|_| {
            Error::new(
                ErrorCode::InvalidArgument,
                "compile a trigger: the text holds a NUL",
            )
        })?;
        let c_source = source
            .map(|s| {
                CString::new(s).map_err(|_| {
                    Error::new(
                        ErrorCode::InvalidArgument,
                        format!("compile trigger {s:?}: the source holds a NUL"),
                    )
                })
            })
            .transpose()?;
        let mut raw: *mut AnvilScriptTrigger = ptr::null_mut();
        // SAFETY: this plugin's handle, texts that live until the call
        // returns, and a place for the trigger.
        let result = unsafe {
            f(
                host.raw_plugin(),
                c_text.as_ptr(),
                c_source.as_ref().map_or(ptr::null(), |s| s.as_ptr()),
                &mut raw,
            )
        };
        check(result, || {
            format!("compile trigger {}", source.unwrap_or("of this plugin"))
        })?;
        if raw.is_null() {
            return Err(Error::new(
                ErrorCode::Internal,
                "compile a trigger: anvil-script answered OK without a trigger",
            ));
        }
        Ok(Trigger {
            raw,
            plugin: host.raw_plugin(),
            table: self.table,
            release,
        })
    }
}

type ReleaseFn = unsafe extern "C" fn(*mut AnvilPlugin, *mut AnvilScriptTrigger);

/// A compiled trigger, the plugin's until it is dropped.
pub struct Trigger {
    raw: *mut AnvilScriptTrigger,
    plugin: *mut AnvilPlugin,
    table: Table<AnvilScriptTriggersService>,
    release: ReleaseFn,
}

// SAFETY: anvil-script's evaluate checks the thread itself (it answers
// WrongPhase off the main thread) and its release works from any thread, also
// while another thread evaluates the same trigger.
unsafe impl Send for Trigger {}
// SAFETY: as above; evaluate only reads the trigger.
unsafe impl Sync for Trigger {}

impl fmt::Debug for Trigger {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Trigger").field("raw", &self.raw).finish()
    }
}

impl Trigger {
    /// Evaluates the trigger on `scope`: `true` or `false`, as the game's own
    /// evaluation answers. It writes nothing of the game's state and draws no
    /// random number.
    ///
    /// Where [`World`](crate::world::World) answers: on the main thread after
    /// an outer frame, and inside anvil-script's Day end and an effect's
    /// handlers. Results, in the order anvil-script checks them:
    /// `Unsupported` without anvil-game's world; `WrongPhase` where it does
    /// not answer; `InvalidArgument` for a province ID that is not above 0;
    /// `NotFound` for a province or a country the game does not have.
    pub fn evaluate(&self, host: &Host, scope: TriggerScope) -> Result<bool> {
        let f = function!(self.table, AnvilScriptTriggersService, evaluate)?;
        let raw_scope = scope.to_raw();
        let mut answer = 0u32;
        // SAFETY: this plugin's handle, its trigger, a scope and a place for
        // the answer that live until the call returns.
        let result = unsafe { f(host.raw_plugin(), self.raw, &raw_scope, &mut answer) };
        check(result, || format!("evaluate a trigger on {scope:?}"))?;
        Ok(answer != 0)
    }

    /// The C handle, for what this crate does not wrap. It stays the
    /// trigger's: do not release it.
    pub fn as_raw(&self) -> *mut AnvilScriptTrigger {
        self.raw
    }
}

impl Drop for Trigger {
    fn drop(&mut self) {
        // SAFETY: the handle anvil-script gave this plugin, released once.
        unsafe { (self.release)(self.plugin, self.raw) };
    }
}
