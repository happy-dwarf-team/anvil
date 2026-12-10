use std::cell::Cell;
use std::ffi::{c_char, c_void, CStr, CString};
use std::fmt::{self, Display, Write as _};
use std::mem::{offset_of, size_of};
use std::path::PathBuf;
use std::ptr::{self, NonNull};
use std::sync::atomic::{AtomicBool, AtomicPtr, Ordering};

use crate::change::{Change, FunctionHook, PointerSwap};
use crate::cpu::Cpu;
use crate::error::{check, Result};
use crate::event::{Event, Payload};
use crate::fnptr::{FnPtr, FnSymbol};
use crate::id::{
    CodeId, FunctionId, PatchId, Setting, SettingId, SettingValue, SiteId, SlotId, SymbolId,
};
use crate::panic::{catch_raw, resume, run_callback};
use crate::sys::{
    AnvilChange, AnvilCpuCallback, AnvilCpuContext, AnvilHost, AnvilLogLevel, AnvilPlugin,
    AnvilResult, AnvilSetting, ANVIL_LOG_DEBUG, ANVIL_LOG_ERROR, ANVIL_LOG_INFO, ANVIL_LOG_WARNING,
};
use crate::table::Table;
use crate::text::{c_string, owned_string, static_str};

static TABLE: AtomicPtr<AnvilHost> = AtomicPtr::new(ptr::null_mut());
static PLUGIN: AtomicPtr<AnvilPlugin> = AtomicPtr::new(ptr::null_mut());

thread_local! {
    /// The module whose callback this thread runs, or null: the plugin's
    /// code. Set around a mid hook's, block replacement's, event handler's
    /// or setting handler's callback that a module's host registered, so
    /// that [`Host::current`] there is that module's.
    static RUNNING: Cell<*mut AnvilPlugin> = const { Cell::new(ptr::null_mut()) };
}

/// The module whose callback this thread runs, or null.
fn running_module() -> *mut AnvilPlugin {
    RUNNING.try_with(Cell::get).unwrap_or(ptr::null_mut())
}

/// For one callback: the thread runs `owner`'s code (null: the plugin's).
/// Written only when it changes, so a plugin's callback outside any
/// module's reads the thread's slot once.
struct RunningAs {
    saved: *mut AnvilPlugin,
    changed: bool,
}

impl RunningAs {
    fn new(owner: *mut AnvilPlugin) -> Self {
        let saved = running_module();
        let changed = saved != owner && RUNNING.try_with(|running| running.set(owner)).is_ok();
        Self { saved, changed }
    }
}

impl Drop for RunningAs {
    fn drop(&mut self) {
        if self.changed {
            let _ = RUNNING.try_with(|running| running.set(self.saved));
        }
    }
}

/// Whether the table has every function of API 2.0 (up to `publish`).
pub(crate) fn covers_api_2_0(table: Table<AnvilHost>) -> bool {
    table.size() as usize
        >= offset_of!(AnvilHost, publish) + size_of::<Option<unsafe extern "C" fn()>>()
}

/// Keeps the host table and the plugin's handle for every later call; Anvil
/// keeps both for the process.
pub(crate) fn install(table: Table<AnvilHost>, plugin: *mut AnvilPlugin) {
    PLUGIN.store(plugin, Ordering::Release);
    TABLE.store(table.as_ptr().cast_mut(), Ordering::Release);
}

/// A log level of `anvil.log`.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum LogLevel {
    /// Debug.
    Debug,
    /// Information.
    Info,
    /// Warning.
    Warning,
    /// Error.
    Error,
}

impl LogLevel {
    const fn raw(self) -> AnvilLogLevel {
        match self {
            Self::Debug => ANVIL_LOG_DEBUG,
            Self::Info => ANVIL_LOG_INFO,
            Self::Warning => ANVIL_LOG_WARNING,
            Self::Error => ANVIL_LOG_ERROR,
        }
    }
}

/// The running game executable.
#[derive(Clone, Copy, Debug)]
pub struct GameInfo {
    /// `eu4-1.37.5-steam-win64`; `None` when unknown.
    pub build_id: Option<&'static str>,
    /// Where eu4.exe is in memory.
    pub image_base: usize,
    /// The size of the image.
    pub image_size: u32,
    /// The SHA-256 of eu4.exe, upper-case hex; `None` until Anvil verified
    /// it off the critical path.
    pub sha256: Option<&'static str>,
}

/// A key binding (settings.toml type `key`): the Windows virtual-key code in
/// bits 0-7 with the modifiers above it; 0 is no binding.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub struct Key(pub i64);

impl Key {
    /// Shift.
    pub const SHIFT: i64 = 0x100;
    /// Ctrl.
    pub const CTRL: i64 = 0x200;
    /// Alt.
    pub const ALT: i64 = 0x400;

    /// The virtual-key code.
    pub const fn vk(self) -> u8 {
        (self.0 & 0xFF) as u8
    }
    /// Whether Shift is part of it.
    pub const fn shift(self) -> bool {
        self.0 & Self::SHIFT != 0
    }
    /// Whether Ctrl is part of it.
    pub const fn ctrl(self) -> bool {
        self.0 & Self::CTRL != 0
    }
    /// Whether Alt is part of it.
    pub const fn alt(self) -> bool {
        self.0 & Self::ALT != 0
    }
    /// Whether a key is bound.
    pub const fn is_bound(self) -> bool {
        self.0 != 0
    }
}

/// The host: Anvil's table and this plugin's handle. It is `Copy`: capture it
/// in callbacks, or get it anywhere with [`Host::current`] once the plugin is
/// loading.
///
/// Logging never fails. Every other call returns the [`Error`](crate::Error)
/// Anvil answered with.
#[derive(Clone, Copy)]
pub struct Host {
    table: Table<AnvilHost>,
    plugin: *mut AnvilPlugin,
    /// The handle [`module`](Host::module) asks with: the plugin's for its
    /// own host and for [`Host::current`], a module's for that module's host
    /// (a module has no modules).
    asks_modules: *mut AnvilPlugin,
}

// SAFETY: Anvil's host functions may be called from any thread; the handle is an id.
unsafe impl Send for Host {}
// SAFETY: as above.
unsafe impl Sync for Host {}

impl fmt::Debug for Host {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Host")
            .field("anvil_version", &self.anvil_version())
            .finish_non_exhaustive()
    }
}

/// The adapter of a mid hook or block replacement; never freed (a game
/// thread may still run it after the change is removed). `owner`, as in
/// every adapter: the module whose host registered it, null for the
/// plugin's.
struct CpuAdapter<F> {
    callback: F,
    what: String,
    owner: *mut AnvilPlugin,
    panicked: AtomicBool,
}

unsafe extern "C" fn cpu_adapter<F: Fn(&mut Cpu) + Send + Sync + 'static>(
    cpu: *mut AnvilCpuContext,
    user: *mut c_void,
) {
    // SAFETY: `user` is the adapter this crate registered with the change.
    let adapter = unsafe { &*user.cast::<CpuAdapter<F>>() };
    // SAFETY: the context Anvil passes, valid during the callback.
    let Some(cpu) = (unsafe { Cpu::from_raw(cpu) }) else {
        return;
    };
    let _running = RunningAs::new(adapter.owner);
    run_callback(&adapter.what, &adapter.panicked, (), || {
        (adapter.callback)(cpu)
    });
}

struct EventAdapter<P, F> {
    handler: F,
    what: String,
    owner: *mut AnvilPlugin,
    panicked: AtomicBool,
    _payload: std::marker::PhantomData<fn() -> P>,
}

unsafe extern "C" fn event_adapter<P: Payload, F: Fn(&P) + Send + Sync + 'static>(
    _event: *const c_char,
    payload: *const c_void,
    context: *mut c_void,
) {
    // SAFETY: `context` is the adapter this crate subscribed with.
    let adapter = unsafe { &*context.cast::<EventAdapter<P, F>>() };
    let _running = RunningAs::new(adapter.owner);
    run_callback(&adapter.what, &adapter.panicked, (), || {
        // SAFETY: the Event<P> promises that P reads this event's payloads.
        if let Some(payload) = unsafe { P::read(payload) } {
            (adapter.handler)(&payload);
        }
    });
}

/// An event callback as the host calls it.
type EventCallback = unsafe extern "C" fn(*const c_char, *const c_void, *mut c_void);

/// A subscription of [`Host::subscription`] or [`Host::subscription_raw`],
/// which [`end`](Subscription::end) ends. Dropping it does not: the handler
/// stays for the process, as with [`Host::subscribe`].
pub struct Subscription {
    host: Host,
    event: CString,
    callback: EventCallback,
    context: *mut c_void,
}

// SAFETY: the host and the name are; the context points to an adapter that
// lives for the process and whose handler is Send and Sync.
unsafe impl Send for Subscription {}
// SAFETY: as above; the host's functions may be called from any thread.
unsafe impl Sync for Subscription {}

impl fmt::Debug for Subscription {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Subscription")
            .field("event", &self.event)
            .finish_non_exhaustive()
    }
}

impl Subscription {
    /// Stops the calls of the handler: none starts on this thread once this
    /// returns, also inside the event's own publish; a publish under way on
    /// another thread may still call it once. The handler itself is never
    /// freed. `Unsupported` with an Anvil before 1.29.0, which keeps the
    /// subscription; `NotFound` when it ended before.
    pub fn end(&self) -> Result<()> {
        let call = function!(self.host.table, AnvilHost, unsubscribe)?;
        // SAFETY: the name, callback and context this was subscribed with.
        let result = unsafe {
            call(
                self.host.plugin,
                self.event.as_ptr(),
                Some(self.callback),
                self.context,
            )
        };
        check(result, || {
            format!("unsubscribe {}", self.event.to_string_lossy())
        })
    }
}

struct RawEventAdapter<F> {
    handler: F,
    what: String,
    owner: *mut AnvilPlugin,
    panicked: AtomicBool,
}

unsafe extern "C" fn raw_event_adapter<F: Fn(&str, *const c_void) + Send + Sync + 'static>(
    event: *const c_char,
    payload: *const c_void,
    context: *mut c_void,
) {
    // SAFETY: `context` is the adapter this crate subscribed with.
    let adapter = unsafe { &*context.cast::<RawEventAdapter<F>>() };
    let _running = RunningAs::new(adapter.owner);
    run_callback(&adapter.what, &adapter.panicked, (), || {
        // SAFETY: the event name Anvil passes, valid during the call.
        let name = unsafe { owned_string(event) };
        (adapter.handler)(&name, payload);
    });
}

struct SettingAdapter<F> {
    handler: F,
    what: String,
    owner: *mut AnvilPlugin,
    panicked: AtomicBool,
}

unsafe extern "C" fn setting_adapter<F: Fn() + Send + Sync + 'static>(
    _setting: AnvilSetting,
    context: *mut c_void,
) {
    // SAFETY: `context` is the adapter this crate subscribed with.
    let adapter = unsafe { &*context.cast::<SettingAdapter<F>>() };
    let _running = RunningAs::new(adapter.owner);
    run_callback(&adapter.what, &adapter.panicked, (), || (adapter.handler)());
}

/// Writes one log line through the host; never fails.
fn write_log(
    table: Table<AnvilHost>,
    plugin: *mut AnvilPlugin,
    level: LogLevel,
    message: &dyn Display,
) {
    let Some(log) = field!(table, AnvilHost, log).flatten() else {
        return;
    };
    let mut text = String::new();
    if write!(text, "{message}").is_err() {
        text = "(a log line could not be formatted)".to_owned();
    }
    let text = c_string(&text);
    // SAFETY: the host's own function with this plugin and a NUL-terminated UTF-8 line.
    unsafe { log(plugin, level.raw(), text.as_ptr()) };
}

pub(crate) fn wide_path(text: *const u16) -> PathBuf {
    if text.is_null() {
        return PathBuf::new();
    }
    // SAFETY: a NUL-terminated wide string the host keeps.
    let units = unsafe {
        let mut length = 0;
        while *text.add(length) != 0 {
            length += 1;
        }
        std::slice::from_raw_parts(text, length)
    };
    #[cfg(windows)]
    {
        use std::os::windows::ffi::OsStringExt;
        PathBuf::from(std::ffi::OsString::from_wide(units))
    }
    #[cfg(not(windows))]
    {
        PathBuf::from(String::from_utf16_lossy(units))
    }
}

impl Host {
    pub(crate) fn from_parts(table: Table<AnvilHost>, plugin: *mut AnvilPlugin) -> Self {
        Self {
            table,
            plugin,
            asks_modules: plugin,
        }
    }

    /// The host of the code this thread runs: inside a callback that a
    /// module's host registered (a mid hook, block replacement, event or
    /// setting handler), that module's, as the host that registered it;
    /// everywhere else (`load`, function-hook detours and the other plain
    /// functions the game calls, the plugin's threads) the plugin's, so a
    /// module's code there keeps a copy of its module's `Host`. `None` before
    /// Anvil called `anvil_plugin_load`.
    pub fn current() -> Option<Self> {
        let table = TABLE.load(Ordering::Acquire);
        let plugin = PLUGIN.load(Ordering::Acquire);
        let module = running_module();
        // SAFETY: install() stored Anvil's table, which lives for the process.
        unsafe { Table::from_raw(table) }.map(|table| Self {
            table,
            plugin: if module.is_null() { plugin } else { module },
            asks_modules: plugin,
        })
    }

    /// Whose code a callback this host registers is: the module's for a
    /// module's host, null for the plugin's.
    fn callback_owner(&self) -> *mut AnvilPlugin {
        if self.plugin == PLUGIN.load(Ordering::Acquire) {
            ptr::null_mut()
        } else {
            self.plugin
        }
    }

    /// Anvil's C table, for what this crate does not wrap.
    pub fn c_api(&self) -> Table<AnvilHost> {
        self.table
    }

    /// The handle of every C host call: the plugin's, or a module's for a
    /// module's host.
    pub fn raw_plugin(&self) -> *mut AnvilPlugin {
        self.plugin
    }

    /// The host of module `name`, which `plugin.toml` declares in
    /// `[[modules]]` (Anvil 1.22.0; ADR 0011). Every call on
    /// the returned `Host` acts for the module: Anvil suspends its changes by
    /// the module's own `affects_gameplay`, `allow_ironman` and
    /// `allow_multiplayer`, `anvil.suspended` reaches what it subscribes, and a
    /// service that checks its caller sees the module. Settings, symbols,
    /// folders and the names of services and events stay the plugin's.
    ///
    /// [`ErrorCode::Disabled`](crate::ErrorCode::Disabled) when the player
    /// turned the module off (its code should not run then),
    /// [`ErrorCode::NotDeclared`](crate::ErrorCode::NotDeclared) for a name
    /// `plugin.toml` does not declare or when `self` is a module's host
    /// already ([`Host::current`] asks as the plugin, also inside a module's
    /// callback), and
    /// [`ErrorCode::Unsupported`](crate::ErrorCode::Unsupported) from an Anvil
    /// without modules.
    pub fn module(&self, name: &str) -> Result<Host> {
        let module = function!(self.table, AnvilHost, module)?;
        let text = c_string(name);
        let mut out: *mut AnvilPlugin = ptr::null_mut();
        // SAFETY: the host's function with this plugin, a NUL-terminated name
        // and a place for the handle; the table is long enough (checked above).
        let result = unsafe { module(self.asks_modules, text.as_ptr(), &mut out) };
        check(result, || format!("module {name}"))?;
        Ok(Self {
            table: self.table,
            plugin: out,
            asks_modules: out,
        })
    }

    /// Anvil's version (SemVer).
    pub fn anvil_version(&self) -> &'static str {
        let version = field!(self.table, AnvilHost, anvil_version).unwrap_or(ptr::null());
        // SAFETY: the host fills it for the process.
        unsafe { static_str(version) }.unwrap_or("")
    }

    /// Whether a failed request leaves a hook's `next` cell as it was: Anvil
    /// after 1.25.0 puts the cell's value back for every kind of change;
    /// 1.25.0 and older write NULL into it for a function hook, call redirect
    /// or import replacement.
    pub(crate) fn restores_next(&self) -> bool {
        restores_next(self.anvil_version())
    }

    /// The running game executable.
    pub fn game(&self) -> GameInfo {
        let game = field!(self.table, AnvilHost, game).unwrap_or(ptr::null());
        if game.is_null() {
            return GameInfo {
                build_id: None,
                image_base: 0,
                image_size: 0,
                sha256: None,
            };
        }
        // SAFETY: the host's game info lives for the process. Only sha256
        // changes after load: the core stores it atomically once the hash is
        // verified, on another thread, so it is read atomically through a raw
        // pointer (a reference to the struct would claim it does not change).
        let sha256 = unsafe {
            AtomicPtr::from_ptr(
                ptr::addr_of!((*game).sha256)
                    .cast_mut()
                    .cast::<*mut c_char>(),
            )
            .load(Ordering::Acquire)
        };
        // SAFETY: as above; the other fields are set before any plugin loads.
        let (build_id, image_base, image_size) =
            unsafe { ((*game).build_id, (*game).image_base, (*game).image_size) };
        GameInfo {
            // SAFETY: as above; build_id and sha256 may be null.
            build_id: unsafe { static_str(build_id) },
            image_base,
            image_size,
            // SAFETY: as above.
            sha256: unsafe { static_str(sha256.cast_const()) },
        }
    }

    /// The plugin's folder (read-only).
    pub fn plugin_dir(&self) -> PathBuf {
        // SAFETY: the host's function with this plugin.
        field!(self.table, AnvilHost, plugin_dir)
            .flatten()
            .map_or_else(PathBuf::new, |f| wide_path(unsafe { f(self.plugin) }))
    }

    /// The plugin's writable `anvil/data/<id>/`, created on the first call.
    pub fn data_dir(&self) -> PathBuf {
        // SAFETY: the host's function with this plugin.
        field!(self.table, AnvilHost, data_dir)
            .flatten()
            .map_or_else(PathBuf::new, |f| wide_path(unsafe { f(self.plugin) }))
    }

    // --- log -------------------------------------------------------------------

    /// One line of `anvil.log`, under the plugin's id: `host.log(level, "text")`
    /// or `host.log(level, format_args!(…))`.
    pub fn log(&self, level: LogLevel, message: impl Display) {
        write_log(self.table, self.plugin, level, &message);
    }

    /// A debug line.
    pub fn debug(&self, message: impl Display) {
        self.log(LogLevel::Debug, message);
    }

    /// An information line.
    pub fn info(&self, message: impl Display) {
        self.log(LogLevel::Info, message);
    }

    /// A warning.
    pub fn warn(&self, message: impl Display) {
        self.log(LogLevel::Warning, message);
    }

    /// An error line.
    pub fn error(&self, message: impl Display) {
        self.log(LogLevel::Error, message);
    }

    // --- changes on declared symbols ------------------------------------------------

    /// Hooks a function symbol: the game calls `detour`, which passes on
    /// through `hook.next()`. With `hook` and `detour` of the symbol's
    /// generated type (`sym::<Name>Fn`), a detour of another shape does not
    /// compile; but the symbol id is a plain `u32`, so nothing ties `F` to
    /// `symbol` but the caller. [`hook_symbol`](Self::hook_symbol) is the safe
    /// form, with the typed symbols of `anvil gen --lang rust-sdk`.
    ///
    /// During `load` the change is staged and enabled with the others when
    /// load returns; later it is enabled at once (or with its group).
    ///
    /// # Safety
    /// `symbol` is a function symbol whose declared signature `F` is: the
    /// `sym::<Name>Fn` that `anvil gen --lang rust` writes for the same
    /// symbol as `sym::<NAME>`. The game calls `detour` with the arguments
    /// of that signature, and the hook's `next` is the game's function of it.
    pub unsafe fn hook<F: FnPtr>(
        &self,
        hook: &'static FunctionHook<F>,
        symbol: impl FunctionId,
        detour: F,
    ) -> Result<()> {
        let symbol = symbol.symbol_id();
        let _gate = crate::change::request_gate();
        let claim = hook.claim("hook_function")?;
        let call = function!(self.table, AnvilHost, hook_function)?;
        let mut change: *mut AnvilChange = ptr::null_mut();
        let mut next: *mut c_void = ptr::null_mut();
        let cell = hook.next_cell(&mut next, self.restores_next());
        // SAFETY: Anvil writes `cell` (the hook's own cell or a local) during the call only; the caller vouches that the
        // detour has the symbol's declared type.
        let result = unsafe { call(self.plugin, symbol, detour.into_raw(), cell, &mut change) };
        check(result, || format!("hook_function symbol {symbol}"))?;
        hook.finish(claim, cell, next, change, self.plugin);
        Ok(())
    }

    /// [`hook`](Self::hook) without `unsafe`: the symbol comes with its type,
    /// `sym::typed::<NAME>` from `anvil gen --lang rust-sdk`, so `hook` and
    /// `detour` must be of the symbol's own `sym::<Name>Fn` and a detour of
    /// another shape does not compile.
    ///
    /// ```ignore
    /// static SPEED_OBJECT: FunctionHook<sym::SpeedObjectFn> = FunctionHook::new();
    /// host.hook_symbol(&SPEED_OBJECT, sym::typed::SPEED_OBJECT, on_speed_object)?;
    /// ```
    pub fn hook_symbol<F: FnPtr>(
        &self,
        hook: &'static FunctionHook<F>,
        symbol: FnSymbol<F>,
        detour: F,
    ) -> Result<()> {
        // SAFETY: FnSymbol::new's contract ties `F` to the symbol's declared
        // signature, which is what `hook` asks of its caller.
        unsafe { self.hook(hook, symbol.id(), detour) }
    }

    /// An innermost function hook (Anvil 1.28.0, design §8.2): as
    /// [`hook`](Self::hook), but the link sits after every plain function hook
    /// at the address, whatever the load order. `next` is the game's
    /// function, or the next innermost link (among innermost links the load
    /// order holds). The other function hooks of this function still see
    /// every call, also the ones the detour answers itself; changes inside the
    /// function's body and hooks of the functions it calls do not run for
    /// those. [`ErrorCode::Unsupported`](crate::ErrorCode::Unsupported) on an
    /// older Anvil.
    ///
    /// # Safety
    /// As for [`hook`](Self::hook).
    pub unsafe fn hook_innermost<F: FnPtr>(
        &self,
        hook: &'static FunctionHook<F>,
        symbol: impl FunctionId,
        detour: F,
    ) -> Result<()> {
        let symbol = symbol.symbol_id();
        let _gate = crate::change::request_gate();
        let call = function!(self.table, AnvilHost, hook_function_innermost)?;
        let claim = hook.claim("hook_function_innermost")?;
        let mut change: *mut AnvilChange = ptr::null_mut();
        let mut next: *mut c_void = ptr::null_mut();
        let cell = hook.next_cell(&mut next, self.restores_next());
        // SAFETY: as in `hook`.
        let result = unsafe { call(self.plugin, symbol, detour.into_raw(), cell, &mut change) };
        check(result, || {
            format!("hook_function_innermost symbol {symbol}")
        })?;
        hook.finish(claim, cell, next, change, self.plugin);
        Ok(())
    }

    /// [`hook_innermost`](Self::hook_innermost) without `unsafe`, as
    /// [`hook_symbol`](Self::hook_symbol) is for [`hook`](Self::hook).
    pub fn hook_symbol_innermost<F: FnPtr>(
        &self,
        hook: &'static FunctionHook<F>,
        symbol: FnSymbol<F>,
        detour: F,
    ) -> Result<()> {
        // SAFETY: as in `hook_symbol`.
        unsafe { self.hook_innermost(hook, symbol.id(), detour) }
    }

    /// A mid hook: `callback` runs when the game reaches the site (a function
    /// or site symbol with at least 5 declared bytes), before the code there.
    /// It may run on several game threads at once. A panic in it is logged
    /// once and the game carries on.
    pub fn mid_hook<F>(&self, site: impl CodeId, callback: F) -> Result<Change>
    where
        F: Fn(&mut Cpu) + Send + Sync + 'static,
    {
        let site = site.symbol_id();
        let call = function!(self.table, AnvilHost, mid_hook)?;
        let what = format!("mid_hook symbol {site}");
        self.cpu_change(what, callback, |function, user, out| {
            // SAFETY: a declared symbol; the adapter is never freed and never unwinds.
            unsafe { call(self.plugin, site, function, user, out) }
        })
    }

    /// A block replacement: the symbol's declared bytes never run; `callback`
    /// runs instead and the game resumes at the block's `resume` or end
    /// (unless the callback writes `rip` with [`Cpu::regs_mut`]).
    pub fn replace_block<F>(&self, block: impl CodeId, callback: F) -> Result<Change>
    where
        F: Fn(&mut Cpu) + Send + Sync + 'static,
    {
        let block = block.symbol_id();
        let call = function!(self.table, AnvilHost, replace_block)?;
        let what = format!("replace_block symbol {block}");
        self.cpu_change(what, callback, |function, user, out| {
            // SAFETY: as in mid_hook.
            unsafe { call(self.plugin, block, function, user, out) }
        })
    }

    /// A call redirect at a `call rel32` site symbol: `target` gets the call,
    /// `hook.next()` is the previous target.
    ///
    /// # Safety
    /// A call site declares no signature: `F` must be the type of the
    /// function the site calls.
    pub unsafe fn redirect_call<F: FnPtr>(
        &self,
        hook: &'static FunctionHook<F>,
        call_site: impl SiteId,
        target: F,
    ) -> Result<()> {
        let call_site = call_site.symbol_id();
        let _gate = crate::change::request_gate();
        let claim = hook.claim("redirect_call")?;
        let call = function!(self.table, AnvilHost, redirect_call)?;
        let mut change: *mut AnvilChange = ptr::null_mut();
        let mut next: *mut c_void = ptr::null_mut();
        let cell = hook.next_cell(&mut next, self.restores_next());
        // SAFETY: a declared symbol; the caller vouches for the type.
        let result = unsafe { call(self.plugin, call_site, target.into_raw(), cell, &mut change) };
        check(result, || format!("redirect_call symbol {call_site}"))?;
        hook.finish(claim, cell, next, change, self.plugin);
        Ok(())
    }

    /// A byte patch within the symbol's declared bytes.
    ///
    /// # Safety
    /// The bytes become the game's code or data at the site: they must be
    /// what the game can run or read there.
    pub unsafe fn patch_bytes(&self, site: impl PatchId, bytes: &[u8]) -> Result<Change> {
        let site = site.symbol_id();
        let call = function!(self.table, AnvilHost, patch_bytes)?;
        let mut change: *mut AnvilChange = ptr::null_mut();
        // SAFETY: Anvil copies the bytes during the call; the caller vouches for them.
        let result = unsafe {
            call(
                self.plugin,
                site,
                bytes.as_ptr().cast(),
                bytes.len(),
                &mut change,
            )
        };
        check(result, || format!("patch_bytes symbol {site}"))?;
        Ok(Change::from_raw(change))
    }

    /// A pointer swap on a slot symbol (`points_to`): the slot holds `value`,
    /// `swap.previous()` the rest of the chain.
    ///
    /// # Safety
    /// The game uses `value` as the slot's pointer: it must be what the slot
    /// points to (a function of the vtable entry's type, an object), for as
    /// long as the change lives.
    pub unsafe fn swap_pointer(
        &self,
        swap: &'static PointerSwap,
        slot: impl SlotId,
        value: *mut c_void,
    ) -> Result<()> {
        let slot = slot.symbol_id();
        let _gate = crate::change::request_gate();
        let claim = swap.claim()?;
        let call = function!(self.table, AnvilHost, swap_pointer)?;
        let mut change: *mut AnvilChange = ptr::null_mut();
        // SAFETY: `previous` lives in a static and is 8-byte aligned; the caller vouches for `value`.
        let result = unsafe { call(self.plugin, slot, value, swap.previous_slot(), &mut change) };
        check(result, || format!("swap_pointer symbol {slot}"))?;
        claim.finish(change, self.plugin);
        Ok(())
    }

    /// Replaces an import of eu4.exe, e.g. `("KERNEL32.dll", "GetTickCount")`
    /// (the module ignores case).
    ///
    /// # Safety
    /// `F` must be the type of the imported function.
    pub unsafe fn replace_import<F: FnPtr>(
        &self,
        hook: &'static FunctionHook<F>,
        module: &str,
        function: &str,
        replacement: F,
    ) -> Result<()> {
        let _gate = crate::change::request_gate();
        let claim = hook.claim("replace_import")?;
        let call = function!(self.table, AnvilHost, replace_import)?;
        let (module_c, function_c) = (c_string(module), c_string(function));
        let mut change: *mut AnvilChange = ptr::null_mut();
        let mut next: *mut c_void = ptr::null_mut();
        let cell = hook.next_cell(&mut next, self.restores_next());
        // SAFETY: NUL-terminated names; the caller vouches for the type.
        let result = unsafe {
            call(
                self.plugin,
                module_c.as_ptr(),
                function_c.as_ptr(),
                replacement.into_raw(),
                cell,
                &mut change,
            )
        };
        check(result, || format!("replace_import {module}!{function}"))?;
        hook.finish(claim, cell, next, change, self.plugin);
        Ok(())
    }

    /// A function hook at a raw address outside the eu4.exe image (e.g. a
    /// Direct3D 9 vtable entry); `expected_prologue` may be empty.
    ///
    /// # Safety
    /// `address` is the start of a function of type `F` that lives while the
    /// change does.
    pub unsafe fn hook_at<F: FnPtr>(
        &self,
        hook: &'static FunctionHook<F>,
        address: NonNull<c_void>,
        expected_prologue: &[u8],
        detour: F,
    ) -> Result<()> {
        let _gate = crate::change::request_gate();
        let claim = hook.claim("hook_function_at")?;
        let call = function!(self.table, AnvilHost, hook_function_at)?;
        let mut change: *mut AnvilChange = ptr::null_mut();
        let mut next: *mut c_void = ptr::null_mut();
        let cell = hook.next_cell(&mut next, self.restores_next());
        // SAFETY: the caller's contract; the bytes are read during the call.
        let result = unsafe {
            call(
                self.plugin,
                address.as_ptr(),
                bytes_or_null(expected_prologue),
                expected_prologue.len(),
                detour.into_raw(),
                cell,
                &mut change,
            )
        };
        check(result, || {
            format!("hook_function_at {:p}", address.as_ptr())
        })?;
        hook.finish(claim, cell, next, change, self.plugin);
        Ok(())
    }

    /// A mid hook at a raw address outside the eu4.exe image; `expected` may
    /// be empty.
    ///
    /// # Safety
    /// `address` is the start of an instruction that lives while the change does.
    pub unsafe fn mid_hook_at<F>(
        &self,
        address: NonNull<c_void>,
        expected: &[u8],
        callback: F,
    ) -> Result<Change>
    where
        F: Fn(&mut Cpu) + Send + Sync + 'static,
    {
        let call = function!(self.table, AnvilHost, mid_hook_at)?;
        let what = format!("mid_hook_at {:p}", address.as_ptr());
        self.cpu_change(what, callback, |function, user, out| {
            // SAFETY: the caller's contract; the adapter never unwinds.
            unsafe {
                call(
                    self.plugin,
                    address.as_ptr(),
                    bytes_or_null(expected),
                    expected.len(),
                    function,
                    user,
                    out,
                )
            }
        })
    }

    /// After load: the changes `body` requests are enabled together, or none
    /// when it returns an error or panics (the panic goes on, logged as
    /// `panic: …` unless an adapter of this crate catches it further out,
    /// which logs it itself). Inside `load`
    /// the load itself is the group: `WrongPhase`.
    ///
    /// The group is this host's (the plugin's, or the module's for a
    /// [`module`](Self::module) host), not this thread's: a request on this
    /// host from any thread while it is open (a panel click, a thread `body`
    /// started) joins it, is enabled only with the commit and dropped with an
    /// abort. A request on another host (a module inside the plugin's group)
    /// is not part of it.
    ///
    /// When the group's changes are dropped (an error, a panic, or a commit
    /// Anvil refuses), the [`FunctionHook`]s and [`PointerSwap`]s filled in
    /// the group, on any thread, are free again: `is_active` is false and
    /// they take a new request.
    pub fn group<R>(&self, body: impl FnOnce() -> Result<R>) -> Result<R> {
        let begin = function!(self.table, AnvilHost, begin_group)?;
        let commit = function!(self.table, AnvilHost, commit_group)?;
        let abort = function!(self.table, AnvilHost, abort_group)?;
        {
            let _gate = crate::change::group_gate();
            // SAFETY: the host's functions with this plugin.
            check(unsafe { begin(self.plugin) }, || "begin_group")?;
            crate::change::group_opened(self.plugin);
        }
        let outcome = catch_raw(body);
        let gate = crate::change::group_gate();
        match outcome {
            Ok(Ok(value)) => {
                // SAFETY: as above.
                let committed = check(unsafe { commit(self.plugin) }, || "commit_group");
                crate::change::group_closed(self.plugin, committed.is_err());
                drop(gate);
                committed?;
                Ok(value)
            }
            Ok(Err(error)) => {
                // SAFETY: as above.
                unsafe { abort(self.plugin) };
                crate::change::group_closed(self.plugin, true);
                Err(error)
            }
            Err(panic) => {
                // SAFETY: as above.
                unsafe { abort(self.plugin) };
                crate::change::group_closed(self.plugin, true);
                drop(gate);
                // Logged here when no adapter of this thread catches it further out.
                resume(panic)
            }
        }
    }

    fn cpu_change<F>(
        &self,
        what: String,
        callback: F,
        request: impl FnOnce(AnvilCpuCallback, *mut c_void, *mut *mut AnvilChange) -> AnvilResult,
    ) -> Result<Change>
    where
        F: Fn(&mut Cpu) + Send + Sync + 'static,
    {
        let adapter: &'static CpuAdapter<F> = Box::leak(Box::new(CpuAdapter {
            callback,
            what,
            owner: self.callback_owner(),
            panicked: AtomicBool::new(false),
        }));
        let mut change: *mut AnvilChange = ptr::null_mut();
        let result = request(
            Some(cpu_adapter::<F>),
            ptr::from_ref(adapter).cast_mut().cast(),
            &mut change,
        );
        check(result, || adapter.what.clone())?;
        Ok(Change::from_raw(change))
    }

    // --- addresses -------------------------------------------------------------------

    /// The verified address of a symbol; `None` for an unknown one, or one
    /// symbols.toml declares `absent` on the running game build.
    pub fn address(&self, symbol: impl SymbolId) -> Option<NonNull<c_void>> {
        let symbol = symbol.symbol_id();
        // SAFETY: the host's function with this plugin.
        field!(self.table, AnvilHost, address_of)
            .flatten()
            .and_then(|f| NonNull::new(unsafe { f(self.plugin, symbol) }))
    }

    /// Whether the symbol is there on the running game build: check it before
    /// using a symbol symbols.toml may declare `absent`.
    pub fn present(&self, symbol: impl SymbolId) -> bool {
        let symbol = symbol.symbol_id();
        self.address(symbol).is_some()
    }

    /// The game function of a function symbol, to call.
    ///
    /// # Safety
    /// `F` is the symbol's generated type (`sym::<Name>Fn`).
    pub unsafe fn function<F: FnPtr>(&self, symbol: impl FunctionId) -> Option<F> {
        let symbol = symbol.symbol_id();
        // SAFETY: a verified function of the caller's type.
        self.address(symbol)
            .map(|address| unsafe { F::from_raw(address.as_ptr()) })
    }

    /// The game's data at a data symbol, for the life of the process.
    ///
    /// # Safety
    /// The symbol's memory holds a `T`, and nothing writes it while the
    /// reference is used (data the game never changes, or read only on the
    /// thread that writes it).
    pub unsafe fn data<T>(&self, symbol: impl SymbolId) -> Option<&'static T> {
        let symbol = symbol.symbol_id();
        // SAFETY: the caller's contract.
        self.address(symbol)
            .map(|address| unsafe { address.cast::<T>().as_ref() })
    }

    /// A value of symbols.toml `values` (a `rip_relative` value is an RVA).
    pub fn value(&self, symbol: impl SymbolId, name: &str) -> Result<u64> {
        let symbol = symbol.symbol_id();
        let call = function!(self.table, AnvilHost, symbol_value)?;
        let name_c = c_string(name);
        let mut out = 0u64;
        // SAFETY: the host's function with a NUL-terminated name.
        let result = unsafe { call(self.plugin, symbol, name_c.as_ptr(), &mut out) };
        check(result, || format!("symbol_value symbol {symbol}.{name}"))?;
        Ok(out)
    }

    // --- settings (settings.gen.rs) -----------------------------------------------------

    /// A setting of `cfg::typed` (`anvil gen --lang rust-sdk`), read as its
    /// own type.
    pub fn setting<T: SettingValue>(&self, setting: Setting<T>) -> T {
        T::read(self, setting.id())
    }

    /// A bool setting (false for an unknown one or one of another type).
    pub fn setting_bool(&self, setting: impl SettingId) -> bool {
        let setting = setting.setting_id();
        // SAFETY: the host's function with this plugin.
        field!(self.table, AnvilHost, setting_bool)
            .flatten()
            .is_some_and(|f| unsafe { f(self.plugin, setting) } != 0)
    }

    /// An int, bool, enum index (`<NAME>_<OPTION>`) or key code.
    pub fn setting_int(&self, setting: impl SettingId) -> i64 {
        let setting = setting.setting_id();
        // SAFETY: as above.
        field!(self.table, AnvilHost, setting_int)
            .flatten()
            .map_or(0, |f| unsafe { f(self.plugin, setting) })
    }

    /// A float or int setting.
    pub fn setting_float(&self, setting: impl SettingId) -> f64 {
        let setting = setting.setting_id();
        // SAFETY: as above.
        field!(self.table, AnvilHost, setting_float)
            .flatten()
            .map_or(0.0, |f| unsafe { f(self.plugin, setting) })
    }

    /// A string, an enum option's name or a key ("Ctrl+F12").
    pub fn setting_string(&self, setting: impl SettingId) -> String {
        let setting = setting.setting_id();
        // SAFETY: valid until the next change of the setting; copied at once.
        field!(self.table, AnvilHost, setting_string)
            .flatten()
            .map_or_else(String::new, |f| unsafe {
                owned_string(f(self.plugin, setting))
            })
    }

    /// A key setting.
    pub fn setting_key(&self, setting: impl SettingId) -> Key {
        let setting = setting.setting_id();
        Key(self.setting_int(setting))
    }

    /// `handler` runs after a `restart = false` setting changes (in the
    /// overlay), on the thread that changed it; kept for the process.
    pub fn subscribe_setting<F>(&self, setting: impl SettingId, handler: F) -> Result<()>
    where
        F: Fn() + Send + Sync + 'static,
    {
        let setting = setting.setting_id();
        let call = function!(self.table, AnvilHost, subscribe_setting)?;
        let what = format!("setting {setting} handler");
        let adapter: &'static SettingAdapter<F> = Box::leak(Box::new(SettingAdapter {
            handler,
            what,
            owner: self.callback_owner(),
            panicked: AtomicBool::new(false),
        }));
        // SAFETY: the adapter is never freed and never unwinds.
        let result = unsafe {
            call(
                self.plugin,
                setting,
                Some(setting_adapter::<F>),
                ptr::from_ref(adapter).cast_mut().cast(),
            )
        };
        check(result, || format!("subscribe_setting setting {setting}"))
    }

    // --- events ----------------------------------------------------------------------

    /// `handler(&payload)` runs for each `event`, synchronously on the
    /// publishing thread; kept for the process.
    /// [`subscription`](Host::subscription) is the one that can end.
    pub fn subscribe<P, F>(&self, event: Event<P>, handler: F) -> Result<()>
    where
        P: Payload,
        F: Fn(&P) + Send + Sync + 'static,
    {
        self.subscription(event, handler).map(drop)
    }

    /// [`subscribe`](Host::subscribe), with the handle that ends it.
    pub fn subscription<P, F>(&self, event: Event<P>, handler: F) -> Result<Subscription>
    where
        P: Payload,
        F: Fn(&P) + Send + Sync + 'static,
    {
        let name = event.name();
        let what = format!("{} handler", name.to_string_lossy());
        let adapter: &'static EventAdapter<P, F> = Box::leak(Box::new(EventAdapter {
            handler,
            what,
            owner: self.callback_owner(),
            panicked: AtomicBool::new(false),
            _payload: std::marker::PhantomData,
        }));
        // SAFETY: the adapter is never freed and never unwinds.
        unsafe {
            self.subscribe_adapter(
                name.to_owned(),
                event_adapter::<P, F>,
                ptr::from_ref(adapter).cast_mut().cast(),
            )
        }
    }

    /// `handler(name, payload)` for any event name, with the publisher's raw
    /// payload pointer (valid during the handler).
    /// [`subscription_raw`](Host::subscription_raw) is the one that can end.
    pub fn subscribe_raw<F>(&self, event: &str, handler: F) -> Result<()>
    where
        F: Fn(&str, *const c_void) + Send + Sync + 'static,
    {
        self.subscription_raw(event, handler).map(drop)
    }

    /// [`subscribe_raw`](Host::subscribe_raw), with the handle that ends it.
    pub fn subscription_raw<F>(&self, event: &str, handler: F) -> Result<Subscription>
    where
        F: Fn(&str, *const c_void) + Send + Sync + 'static,
    {
        let what = format!("{event} handler");
        let adapter: &'static RawEventAdapter<F> = Box::leak(Box::new(RawEventAdapter {
            handler,
            what,
            owner: self.callback_owner(),
            panicked: AtomicBool::new(false),
        }));
        // SAFETY: as in subscription.
        unsafe {
            self.subscribe_adapter(
                c_string(event),
                raw_event_adapter::<F>,
                ptr::from_ref(adapter).cast_mut().cast(),
            )
        }
    }

    /// # Safety
    /// `context` is what `callback` reads for the rest of the process, from
    /// any thread, and `callback` never unwinds.
    unsafe fn subscribe_adapter(
        &self,
        event: CString,
        callback: EventCallback,
        context: *mut c_void,
    ) -> Result<Subscription> {
        let call = function!(self.table, AnvilHost, subscribe)?;
        // SAFETY: a NUL-terminated name; the caller's promise.
        let result = unsafe { call(self.plugin, event.as_ptr(), Some(callback), context) };
        check(result, || format!("subscribe {}", event.to_string_lossy()))?;
        Ok(Subscription {
            host: *self,
            event,
            callback,
            context,
        })
    }

    /// Publishes `<plugin-id>.<name>` with no payload (NULL), which every
    /// [`Payload::read`](crate::Payload::read) answers without reading.
    pub fn publish(&self, event: &str) -> Result<()> {
        // SAFETY: a NULL payload, which no subscriber reads.
        unsafe { self.publish_raw(event, ptr::null()) }
    }

    /// Publishes `<plugin-id>.<name>` with a payload its subscribers read
    /// during the call: synchronously, on this thread, before it returns.
    ///
    /// # Safety
    /// `payload` is null or points to a value of the layout this event's
    /// subscribers read it as: the payload type its documentation (or C
    /// header) names, which every [`Event`] of that name declares with
    /// [`Event::new`]. For a type that starts with `uint32_t size`, the
    /// `size` is the value's own and at least that many bytes are readable.
    /// It stays valid and unchanged until the call returns.
    pub unsafe fn publish_raw(&self, event: &str, payload: *const c_void) -> Result<()> {
        let call = function!(self.table, AnvilHost, publish)?;
        let name = c_string(event);
        // SAFETY: a NUL-terminated name; the caller vouches for the payload.
        check(unsafe { call(self.plugin, name.as_ptr(), payload) }, || {
            format!("publish {event}")
        })
    }

    // --- services ----------------------------------------------------------------------

    /// Registers a service `<plugin-id>.<service>` of major `version`.
    ///
    /// # Safety
    /// `service` is a `#[repr(C)]` struct whose first field is `u32 size`
    /// (its size), followed by `extern "C"` functions that never unwind, as
    /// the service's C header describes it.
    pub unsafe fn register_service<T: Sync>(
        &self,
        name: &str,
        version: u32,
        service: &'static T,
    ) -> Result<()> {
        let call = function!(self.table, AnvilHost, register_service)?;
        let name_c = c_string(name);
        // SAFETY: the service lives for the process; the caller vouches for its layout.
        let result = unsafe {
            call(
                self.plugin,
                name_c.as_ptr(),
                version,
                ptr::from_ref(service).cast(),
            )
        };
        check(result, || format!("register_service {name} v{version}"))
    }

    /// A service by name and major version, as a [`Table`]; the typed
    /// wrappers ([`game::Game`](crate::game::Game),
    /// [`world::World`](crate::world::World),
    /// [`panel::Panels`](crate::panel::Panels),
    /// [`benchmark::Benchmark`](crate::benchmark::Benchmark)) use it. Only the
    /// table's `size` is read here: a provider older than `T` has a shorter
    /// table, and [`Table`] reads a field only when that size covers it.
    ///
    /// # Safety
    /// `T` is the service's table type for that version (or a newer
    /// release of the same version): a `#[repr(C)]` struct whose first field
    /// is `u32 size`.
    pub unsafe fn service<T>(&self, name: &CStr, version: u32) -> Option<Table<T>> {
        let call = field!(self.table, AnvilHost, get_service).flatten()?;
        // SAFETY: a NUL-terminated name; a service's table starts with its
        // size, has that many bytes and lives for the process (ADR 0001);
        // the caller vouches for T.
        unsafe { Table::from_raw(call(self.plugin, name.as_ptr(), version).cast::<T>()) }
    }
}

fn bytes_or_null(bytes: &[u8]) -> *const c_void {
    if bytes.is_empty() {
        ptr::null()
    } else {
        bytes.as_ptr().cast()
    }
}

/// See [`Host::restores_next`]: a version above 1.25.0 (a prerelease of a
/// later version counts as that version).
pub(crate) fn restores_next(version: &str) -> bool {
    let mut parts = version.splitn(3, '.');
    let mut number = || -> Option<u64> {
        let part = parts.next()?;
        let digits = part
            .find(|c: char| !c.is_ascii_digit())
            .unwrap_or(part.len());
        if digits == 0 || digits > 7 {
            return None;
        }
        part[..digits].parse().ok()
    };
    let (Some(major), Some(minor), Some(patch)) = (number(), number(), number()) else {
        return false;
    };
    (major, minor, patch) > (1, 25, 0)
}
