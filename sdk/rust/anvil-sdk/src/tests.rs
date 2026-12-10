//! The crate against a fake host table: what reaches Anvil, what a panic in
//! an adapter does, and what `Drop` removes.
#![allow(clippy::undocumented_unsafe_blocks)]

use std::ffi::{c_char, c_void, CStr};
use std::ptr;
use std::sync::atomic::{AtomicBool, AtomicU32, AtomicUsize, Ordering};
use std::sync::{Mutex, MutexGuard};

use crate::sys::*;
use crate::{
    camera, commands, game, input, log_throttle, map, modset, panel, primitives, script, world,
    Change, ErrorCode, FunctionHook, Host, Payload, Plugin, PointerSwap, Tag,
};

/// One test at a time: the host is global to the crate, as in a plugin DLL.
static SERIAL: Mutex<()> = Mutex::new(());

#[derive(Default)]
struct Recorded {
    log: Vec<String>,
    removed: Vec<usize>,
    mid_hooks: Vec<(usize, usize)>, // (callback, user)
    subscriptions: Vec<(String, usize, usize)>,
    rows: Vec<String>,
    clicks: Vec<(usize, usize)>,
    panel_events: Vec<(usize, usize)>, // (handler, context)
    refresh: Vec<u32>,
    map_infos: Vec<String>,
    describes: Vec<(usize, usize)>,
    colors: Vec<u32>,
    legend: Vec<String>,
    bindings: Vec<(i64, u32, usize, usize)>, // code, flags, handler, context
    day_ends: Vec<(usize, usize, usize)>,    // (self, callback, context)
    effects: Vec<(usize, String, usize, usize, usize)>, // (self, key, execute, describe, context)
    effect_flags: Vec<u32>,                  // of `effects`, in their order
    runs: Vec<ScriptedRun>,
    commands: Vec<String>,
    triggers: Vec<String>, // what the fake triggers service saw, in order
}

static RECORDED: Mutex<Option<Recorded>> = Mutex::new(None);
static NEXT_CHANGE: AtomicUsize = AtomicUsize::new(0x1000);

fn with<R>(f: impl FnOnce(&mut Recorded) -> R) -> R {
    f(RECORDED
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .get_or_insert_with(Recorded::default))
}

fn text(p: *const c_char) -> String {
    unsafe { CStr::from_ptr(p) }.to_string_lossy().into_owned()
}

unsafe extern "C" fn fake_log(_: *mut AnvilPlugin, _: AnvilLogLevel, message: *const c_char) {
    let line = text(message);
    with(|r| r.log.push(line));
}

unsafe extern "C" fn fake_original(x: i32) -> i32 {
    x + 1
}

unsafe extern "C" fn fake_hook_function(
    _: *mut AnvilPlugin,
    symbol: AnvilSymbol,
    _detour: *mut c_void,
    next: *mut *mut c_void,
    out: *mut *mut AnvilChange,
) -> AnvilResult {
    if symbol == 99 {
        return ANVIL_ERROR_NOT_DECLARED;
    }
    let original: unsafe extern "C" fn(i32) -> i32 = fake_original;
    let other: unsafe extern "C" fn(i32) -> i32 = fake_other;
    if symbol == 98 {
        // As the core does when enabling fails: `next` was written, then put
        // back (Anvil after 1.25.0) or cleared (1.25.0 and older).
        unsafe {
            let before = *next;
            *next = other as *mut c_void;
            if let Some(during) = *DURING.lock().unwrap_or_else(|e| e.into_inner()) {
                during();
            }
            *next = if OLD_CORE.load(Ordering::Relaxed) {
                ptr::null_mut()
            } else {
                before
            };
        }
        return ANVIL_ERROR_CONFLICT;
    }
    unsafe {
        *next = if symbol == 97 { other } else { original } as *mut c_void;
        // A game thread may enter the detour once the core enabled the change,
        // before the request returns.
        if let Some(during) = *DURING.lock().unwrap_or_else(|e| e.into_inner()) {
            during();
        }
        *out = NEXT_CHANGE.fetch_add(1, Ordering::Relaxed) as *mut AnvilChange;
    }
    ANVIL_OK
}

unsafe extern "C" fn fake_other(x: i32) -> i32 {
    x + 2
}

/// The fake core of Anvil 1.25.0 and older: a failed request writes NULL
/// into a function hook's `next`.
static OLD_CORE: AtomicBool = AtomicBool::new(false);
/// Runs inside a fake hook request, after `next` was written.
static DURING: Mutex<Option<fn()>> = Mutex::new(None);

unsafe extern "C" fn fake_mid_hook(
    _: *mut AnvilPlugin,
    _site: AnvilSymbol,
    callback: AnvilCpuCallback,
    user: *mut c_void,
    out: *mut *mut AnvilChange,
) -> AnvilResult {
    let change = NEXT_CHANGE.fetch_add(1, Ordering::Relaxed);
    with(|r| {
        r.mid_hooks
            .push((callback.map_or(0, |f| f as usize), user as usize))
    });
    unsafe { *out = change as *mut AnvilChange };
    ANVIL_OK
}

unsafe extern "C" fn fake_remove(_: *mut AnvilPlugin, change: *mut AnvilChange) -> AnvilResult {
    with(|r| r.removed.push(change as usize));
    ANVIL_OK
}

unsafe extern "C" fn fake_subscribe(
    _: *mut AnvilPlugin,
    event: *const c_char,
    callback: AnvilEventCallback,
    context: *mut c_void,
) -> AnvilResult {
    let name = text(event);
    with(|r| {
        r.subscriptions
            .push((name, callback.map_or(0, |f| f as usize), context as usize))
    });
    ANVIL_OK
}

unsafe extern "C" fn fake_unsubscribe(
    _: *mut AnvilPlugin,
    event: *const c_char,
    callback: AnvilEventCallback,
    context: *mut c_void,
) -> AnvilResult {
    let wanted = (
        text(event),
        callback.map_or(0, |f| f as usize),
        context as usize,
    );
    with(
        |r| match r.subscriptions.iter().position(|s| *s == wanted) {
            Some(i) => {
                r.subscriptions.remove(i);
                ANVIL_OK
            }
            None => ANVIL_ERROR_NOT_FOUND,
        },
    )
}

unsafe extern "C" fn fake_publish(
    _: *mut AnvilPlugin,
    _: *const c_char,
    _: *const c_void,
) -> AnvilResult {
    ANVIL_OK
}

unsafe extern "C" fn fake_get_service(
    _: *mut AnvilPlugin,
    name: *const c_char,
    version: u32,
) -> *const c_void {
    let old = OLD_GAME.load(Ordering::Relaxed);
    match (text(name).as_str(), version) {
        ("anvil-game.game", 1) if old == 8 => ptr::from_ref(&*FAKE_GAME_1_8).cast(),
        ("anvil-game.game", 1) if old != 0 => ptr::from_ref(&*FAKE_GAME_OLD).cast(),
        ("anvil-game.world", 1) if old != 0 => ptr::from_ref(&*FAKE_WORLD_OLD).cast(),
        ("anvil-game.commands", v) if old != 0 => {
            if v <= old {
                ptr::from_ref(&*FAKE_COMMANDS_OLD).cast()
            } else {
                ptr::null()
            }
        }
        ("anvil-game.primitives", 1) if old != 0 => ptr::from_ref(&*FAKE_PRIMITIVES_OLD).cast(),
        ("anvil-overlay.panel", 1) => ptr::from_ref(&*FAKE_PANEL).cast(),
        ("anvil-game.world", 1) if FULL_WORLD.load(Ordering::Relaxed) => {
            ptr::from_ref(&*FAKE_WORLD_FULL).cast()
        }
        ("anvil-game.world", 1) => ptr::from_ref(&*FAKE_WORLD).cast(),
        ("anvil-game.world", 2) if WORLD_V2.load(Ordering::Relaxed) => {
            ptr::from_ref(&*FAKE_WORLD).cast()
        }
        ("anvil-game.game", 1) if WITH_GAME.load(Ordering::Relaxed) => {
            ptr::from_ref(&*FAKE_GAME).cast()
        }
        ("anvil-map.modes", 1) => ptr::from_ref(&*FAKE_MAP).cast(),
        ("anvil-overlay.input", 1) => ptr::from_ref(&*FAKE_INPUT).cast(),
        ("anvil-script.day_end", 1) => ptr::from_ref(&*FAKE_DAY_END).cast(),
        ("anvil-script.effects", 1) => ptr::from_ref(&*FAKE_EFFECTS).cast(),
        ("anvil-script.effects", 2) if EFFECTS_V2.load(Ordering::Relaxed) => {
            ptr::from_ref(&*FAKE_EFFECTS).cast()
        }
        ("anvil-script.scripted_effects", 1) => ptr::from_ref(&*FAKE_SCRIPTED).cast(),
        ("anvil-script.triggers", 1) => ptr::from_ref(&*FAKE_TRIGGERS).cast(),
        ("anvil-game.commands", 1..=3) => ptr::from_ref(&*FAKE_COMMANDS).cast(),
        ("anvil-log-throttle.messages", 1) => ptr::from_ref(&*FAKE_LOG_MESSAGES).cast(),
        ("anvil-game.camera", 1) => ptr::from_ref(&*FAKE_CAMERA).cast(),
        ("anvil-game.primitives", 1) => ptr::from_ref(&*FAKE_PRIMITIVES).cast(),
        ("anvil.modset", 1) => ptr::from_ref(&*FAKE_MODSET).cast(),
        _ => ptr::null(),
    }
}

// --- a fake input service ------------------------------------------------------

unsafe extern "C" fn input_bind(
    code: i64,
    flags: u32,
    handler: AnvilInputHandler,
    context: *mut c_void,
    out: *mut *mut AnvilInputBinding,
) -> AnvilResult {
    if code == 0x77 {
        // As the overlay does: the inert binding, with the conflict.
        unsafe { *out = 0x98 as *mut AnvilInputBinding };
        return ANVIL_ERROR_CONFLICT;
    }
    let handler = handler.map_or(0, |f| f as usize);
    with(|r| r.bindings.push((code, flags, handler, context as usize)));
    unsafe { *out = 0x99 as *mut AnvilInputBinding };
    ANVIL_OK
}

unsafe extern "C" fn input_held(code: i64) -> core::ffi::c_int {
    core::ffi::c_int::from(code == 0x241)
}

static FAKE_INPUT: Shared<AnvilInputService> = Shared({
    // SAFETY: a table of Option<fn>: all zero is all None.
    let mut table: AnvilInputService = unsafe { std::mem::zeroed() };
    table.size = std::mem::size_of::<AnvilInputService>() as u32;
    table.bind = Some(input_bind);
    table.held = Some(input_held);
    table
});

// --- a fake commands service ----------------------------------------------------

// "<self> <type> <flags> <id>/<tag>/<kind> ..."; a count of 0 is refused, and a
// drill start skips one.
unsafe extern "C" fn commands_post(
    plugin: *mut AnvilPlugin,
    command: *const AnvilGameCommand,
    out: *mut AnvilGameCommandResult,
) -> AnvilResult {
    let c = unsafe { &*command };
    if c.type_ == ANVIL_GAME_COMMAND_EXPLORE
        || c.type_ == ANVIL_GAME_COMMAND_MOVE
        || c.type_ == ANVIL_GAME_COMMAND_SIEGE_AREA
        || c.type_ == ANVIL_GAME_COMMAND_SUPPRESS_AREA
    {
        let line = format!(
            "{:x} {} {} explore {} province {} region {} units {} size {}",
            plugin as usize, c.type_, c.flags, c.explore, c.province, c.region, c.count, c.size
        );
        with(|r| r.commands.push(line));
        let out = unsafe { &mut *out };
        out.posted = c.count;
        return ANVIL_OK;
    }
    if c.type_ == ANVIL_GAME_COMMAND_SPEED {
        let line = format!("{:x} speed {} size {}", plugin as usize, c.speed, c.size);
        with(|r| r.commands.push(line));
        let out = unsafe { &mut *out };
        out.posted = 2;
        return ANVIL_OK;
    }
    if c.type_ == ANVIL_GAME_COMMAND_EVENT_OPTION {
        let line = format!(
            "{:x} event {} {} size {}",
            plugin as usize, c.pending_event_id, c.option_index, c.size
        );
        with(|r| r.commands.push(line));
        let out = unsafe { &mut *out };
        out.posted = 1;
        return ANVIL_OK;
    }
    if (c.size as usize) < std::mem::offset_of!(AnvilGameCommand, pending_event_id) || c.count == 0
    {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    let units = unsafe { std::slice::from_raw_parts(c.units, c.count as usize) };
    let mut line = format!("{:x} {} {}", plugin as usize, c.type_, c.flags);
    for u in units {
        let tag: String = u.country.text[..3]
            .iter()
            .map(|&b| b as u8 as char)
            .collect();
        line += &format!(" {:x}/{tag}/{}", u.id, u.kind);
    }
    with(|r| r.commands.push(line));
    let out = unsafe { &mut *out };
    let skipped =
        u32::from(c.type_ == ANVIL_GAME_COMMAND_DRILL && c.flags == ANVIL_GAME_COMMAND_START);
    out.posted = c.count - skipped;
    out.skipped = skipped;
    out.refused = 0;
    ANVIL_OK
}

// A type this build lacks, for supports (0: none).
static COMMANDS_ABSENT: AtomicU32 = AtomicU32::new(0);

unsafe extern "C" fn commands_supports(capability: u32) -> core::ffi::c_int {
    core::ffi::c_int::from(
        ((1..=9).contains(&capability) || capability == 0x100 || capability == 0x101)
            && capability != COMMANDS_ABSENT.load(Ordering::SeqCst),
    )
}

static FAKE_COMMANDS: Shared<AnvilGameCommandsService> = Shared(AnvilGameCommandsService {
    size: std::mem::size_of::<AnvilGameCommandsService>() as u32,
    post: Some(commands_post),
    supports: Some(commands_supports),
});

// --- anvil-game 1.28 and older: tables without supports --------------------------

// Nonzero: the services are an older anvil-game's, and anvil-game.commands
// has versions 1 up to this one.
static OLD_GAME: AtomicU32 = AtomicU32::new(0);

static FAKE_COMMANDS_OLD: Shared<AnvilGameCommandsService> = Shared(AnvilGameCommandsService {
    size: std::mem::offset_of!(AnvilGameCommandsService, supports) as u32,
    post: Some(commands_post),
    supports: None,
});

// anvil-game 1.26 to 1.28: province_key, no supports.
static FAKE_WORLD_OLD: Shared<AnvilGameWorldService> = Shared({
    // SAFETY: a table of Option<fn>: all zero is all None.
    let mut table: AnvilGameWorldService = unsafe { std::mem::zeroed() };
    table.size = std::mem::offset_of!(AnvilGameWorldService, supports) as u32;
    table
});

// anvil-game 1.24 to 1.28, and 1.8 to 1.13 (main_menu, no out_of_sync).
static FAKE_GAME_OLD: Shared<AnvilGameService> = Shared({
    // SAFETY: as above.
    let mut table: AnvilGameService = unsafe { std::mem::zeroed() };
    table.size = std::mem::offset_of!(AnvilGameService, supports) as u32;
    table
});
static FAKE_GAME_1_8: Shared<AnvilGameService> = Shared({
    // SAFETY: as above.
    let mut table: AnvilGameService = unsafe { std::mem::zeroed() };
    table.size = std::mem::offset_of!(AnvilGameService, out_of_sync) as u32;
    table
});

// --- a fake anvil-log-throttle.messages ------------------------------------------

static LOG_KEPT: AtomicU32 = AtomicU32::new(0);

unsafe extern "C" fn log_keep() -> AnvilResult {
    LOG_KEPT.store(1, Ordering::SeqCst);
    ANVIL_OK
}

unsafe extern "C" fn log_totals(out: *mut AnvilLogTotals) -> AnvilResult {
    let out = unsafe { &mut *out };
    if out.size < std::mem::size_of::<AnvilLogTotals>() as u32 {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    out.keeping = LOG_KEPT.load(Ordering::SeqCst);
    out.version = 2500;
    out.messages = 2500;
    out.written = 2600;
    out.counted = 7;
    ANVIL_OK
}

// 2500 messages: message i has version i + 1, i written lines and, for the
// first, 7 counted ones.
unsafe extern "C" fn log_read(
    first: u64,
    changed_after: u64,
    out: *mut AnvilLogMessage,
    capacity: u32,
    message_size: u32,
    count: *mut u32,
    next: *mut u64,
) -> AnvilResult {
    if message_size < std::mem::size_of::<AnvilLogMessage>() as u32 {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    let mut n = 0u32;
    let mut i = first;
    while i < 2500 && n < capacity {
        if i + 1 > changed_after {
            let m = unsafe { &mut *out.add(n as usize) };
            m.index = i;
            m.version = i + 1;
            m.written = i;
            m.counted = if i == 0 { 7 } else { 0 };
            m.log = c"error.log".as_ptr();
            m.source = c"gamestate.cpp".as_ptr();
            m.source_line = 7653;
            m.text = c"Undefined event target: destination_province".as_ptr();
            n += 1;
        }
        i += 1;
    }
    unsafe {
        *count = n;
        *next = i;
    }
    ANVIL_OK
}

static FAKE_LOG_MESSAGES: Shared<AnvilLogMessagesService> = Shared(AnvilLogMessagesService {
    size: std::mem::size_of::<AnvilLogMessagesService>() as u32,
    keep: Some(log_keep),
    totals: Some(log_totals),
    read: Some(log_read),
});

// --- a fake modset service ------------------------------------------------------

unsafe extern "C" fn modset_count() -> u32 {
    2
}

unsafe extern "C" fn modset_get(index: u32, out: *mut AnvilMod) -> AnvilResult {
    if index >= 2 || out.is_null() {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    let out = unsafe { &mut *out };
    if index == 0 {
        out.descriptor = c"mod/ugc_2630437525.mod".as_ptr();
        out.name = c"Mod A".as_ptr();
        out.version = c"v3.0".as_ptr();
        out.workshop_id = c"2630437525".as_ptr();
    } else {
        out.descriptor = c"mod/local.mod".as_ptr();
        out.name = c"Local".as_ptr();
        out.version = c"".as_ptr();
        out.workshop_id = ptr::null();
    }
    ANVIL_OK
}

// A plugin's own handle has a selector; any other (a module's, here) none.
static MODSET_SELECTOR: AtomicBool = AtomicBool::new(true);

unsafe extern "C" fn modset_profile(
    _: *mut AnvilPlugin,
    out: *mut AnvilModsetProfile,
) -> AnvilResult {
    if !MODSET_SELECTOR.load(Ordering::Relaxed) {
        return ANVIL_ERROR_NOT_DECLARED;
    }
    let out = unsafe { &mut *out };
    out.selected = c"auto".as_ptr();
    out.resolved = c"mt3".as_ptr();
    out.automatic = c"mt3".as_ptr();
    ANVIL_OK
}

// Mod A has a folder; Local is zipped.
unsafe extern "C" fn modset_folder(index: u32, out: *mut *const c_char) -> AnvilResult {
    if index >= 2 || out.is_null() {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    let out = unsafe { &mut *out };
    if index == 0 {
        *out = c"C:/Workshop/content/236850/2630437525".as_ptr();
        return ANVIL_OK;
    }
    *out = ptr::null();
    ANVIL_ERROR_UNSUPPORTED
}

static FAKE_MODSET: Shared<AnvilModsetService> = Shared(AnvilModsetService {
    size: std::mem::size_of::<AnvilModsetService>() as u32,
    count: Some(modset_count),
    get: Some(modset_get),
    profile: Some(modset_profile),
    folder: Some(modset_folder),
});

// --- a fake camera service ------------------------------------------------------

unsafe extern "C" fn camera_view(out: *mut AnvilGameCameraView) -> AnvilResult {
    let out = unsafe { &mut *out };
    assert_eq!(
        out.size as usize,
        std::mem::size_of::<AnvilGameCameraView>()
    );
    out.position = [10.0, 300.0, 20.0];
    out.look_at = [10.0, 0.0, 40.0];
    out.flags = ANVIL_GAME_CAMERA_LOCKED;
    ANVIL_OK
}

unsafe extern "C" fn camera_pan(right: f32, up: f32) -> AnvilResult {
    if right == 1.0 && up == -0.5 {
        ANVIL_OK
    } else {
        ANVIL_ERROR_WRONG_PHASE
    }
}

static FAKE_CAMERA: Shared<AnvilGameCameraService> = Shared(AnvilGameCameraService {
    size: std::mem::size_of::<AnvilGameCameraService>() as u32,
    view: Some(camera_view),
    pan: Some(camera_pan),
});

// --- a fake primitives service --------------------------------------------------

static PRIMITIVE_CALLS: Mutex<Vec<String>> = Mutex::new(Vec::new());

fn primitive_call(call: String) {
    PRIMITIVE_CALLS.lock().unwrap().push(call);
}

unsafe extern "C" fn prim_alloc(size: u64) -> *mut c_void {
    primitive_call(format!("alloc {size}"));
    0x5000 as *mut c_void
}

unsafe extern "C" fn prim_free(memory: *mut c_void) {
    primitive_call(format!("free {:#x}", memory as usize));
}

unsafe extern "C" fn prim_assign(
    text: *mut AnvilGameString,
    chars: *const c_char,
    count: u64,
) -> *mut AnvilGameString {
    let bytes = unsafe { std::slice::from_raw_parts(chars.cast::<u8>(), count as usize) };
    primitive_call(format!("assign {}", String::from_utf8_lossy(bytes)));
    unsafe { (*text).length = count };
    text
}

unsafe extern "C" fn prim_clear(text: *mut AnvilGameString) {
    primitive_call("clear".to_string());
    unsafe {
        (*text).length = 0;
        (*text).capacity = 15;
    }
}

unsafe extern "C" fn prim_root(out: *mut usize) -> AnvilResult {
    unsafe { *out = 0x7000 };
    ANVIL_OK
}

unsafe extern "C" fn prim_date_now(out: *mut AnvilGameDate, hours: *mut i32) -> AnvilResult {
    unsafe {
        *out = AnvilGameDate {
            size: std::mem::size_of::<AnvilGameDate>() as u32,
            year: 1719,
            month: 3,
            day: 19,
            session: 4,
        };
        *hours = 58_860_288;
    }
    ANVIL_OK
}

unsafe extern "C" fn prim_console(
    tokens: *const *const c_char,
    count: u32,
    utf8: *mut c_char,
    capacity: u32,
    length: *mut u32,
    success: *mut i32,
) -> AnvilResult {
    let words: Vec<String> = (0..count as usize)
        .map(|i| {
            unsafe { CStr::from_ptr(*tokens.add(i)) }
                .to_string_lossy()
                .into_owned()
        })
        .collect();
    if words.iter().any(String::is_empty) {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    let (ok, answer) = match words[0].as_str() {
        "echo" => (true, words[1..].join(" ")),
        "wrong_phase" => return ANVIL_ERROR_WRONG_PHASE,
        other => (false, format!("Unknown command: {other}")),
    };
    let fits = answer.len().min(capacity as usize - 1);
    unsafe {
        ptr::copy_nonoverlapping(answer.as_ptr().cast::<c_char>(), utf8, fits);
        *utf8.add(fits) = 0;
        *length = answer.len() as u32;
        *success = i32::from(ok);
    }
    ANVIL_OK
}

// As anvil-game checks the caller: the test plugin may, "suspended_caller"
// plays a suspended one, any other handle is no gameplay plugin's.
unsafe extern "C" fn prim_console_as(
    plugin: *mut AnvilPlugin,
    tokens: *const *const c_char,
    count: u32,
    utf8: *mut c_char,
    capacity: u32,
    length: *mut u32,
    success: *mut i32,
) -> AnvilResult {
    if plugin != SELF {
        return ANVIL_ERROR_UNSUPPORTED;
    }
    if count > 0 && unsafe { CStr::from_ptr(*tokens) }.to_bytes() == b"suspended_caller" {
        return ANVIL_ERROR_SUSPENDED;
    }
    primitive_call("console_as".to_string());
    unsafe { prim_console(tokens, count, utf8, capacity, length, success) }
}

static FAKE_PRIMITIVES: Shared<AnvilGamePrimitivesService> = Shared(AnvilGamePrimitivesService {
    size: std::mem::size_of::<AnvilGamePrimitivesService>() as u32,
    alloc: Some(prim_alloc),
    free: Some(prim_free),
    string_assign: Some(prim_assign),
    string_free: Some(prim_clear),
    root: Some(prim_root),
    date_now: Some(prim_date_now),
    console: Some(prim_console),
    console_as: Some(prim_console_as),
});

// An anvil-game.primitives from before console_as.
static FAKE_PRIMITIVES_OLD: Shared<AnvilGamePrimitivesService> =
    Shared(AnvilGamePrimitivesService {
        size: std::mem::offset_of!(AnvilGamePrimitivesService, console_as) as u32,
        alloc: Some(prim_alloc),
        free: Some(prim_free),
        string_assign: Some(prim_assign),
        string_free: Some(prim_clear),
        root: Some(prim_root),
        date_now: Some(prim_date_now),
        console: Some(prim_console),
        console_as: None,
    });

// --- a fake panel service -------------------------------------------------------

unsafe extern "C" fn panel_create(_: *const c_char, out: *mut *mut AnvilPanel) -> AnvilResult {
    unsafe { *out = 0x77 as *mut AnvilPanel };
    ANVIL_OK
}

unsafe extern "C" fn panel_set_rows(
    _: *mut AnvilPanel,
    rows: *const AnvilPanelRow,
    count: u32,
    size: u32,
) -> AnvilResult {
    assert_eq!(size as usize, std::mem::size_of::<AnvilPanelRow>());
    let rows = unsafe { std::slice::from_raw_parts(rows, count as usize) };
    let lines: Vec<String> = rows
        .iter()
        .map(|row| {
            let label = if row.label.is_null() {
                String::new()
            } else {
                text(row.label)
            };
            let value = if row.value.is_null() {
                String::new()
            } else {
                format!("={}", text(row.value))
            };
            let indent = if row.indent == 0 {
                String::new()
            } else {
                format!("{}>", row.indent)
            };
            if row.kind == ANVIL_PANEL_SWATCH as u32 {
                format!(
                    "{indent}{}:#{:06X} {label}{value}:{}",
                    row.kind, row.color, row.id
                )
            } else if row.kind == ANVIL_PANEL_COLUMNS as u32 {
                let cells: Vec<String> = (0..row.cell_count as usize)
                    .map(|i| text(unsafe { *row.cells.add(i) }))
                    .collect();
                format!(
                    "{indent}{}:{label}|{}:{}",
                    row.kind,
                    cells.join("|"),
                    row.state
                )
            } else if row.kind >= ANVIL_PANEL_HEADING as u32 {
                format!(
                    "{indent}{}:{label}{value}:{}:{}",
                    row.kind, row.id, row.state
                )
            } else {
                format!("{indent}{}:{label}{value}:{}", row.kind, row.id)
            }
        })
        .collect();
    with(|r| r.rows = lines);
    ANVIL_OK
}

unsafe extern "C" fn panel_on_click(
    _: *mut AnvilPanel,
    click: AnvilPanelClick,
    context: *mut c_void,
) -> AnvilResult {
    with(|r| {
        r.clicks
            .push((click.map_or(0, |f| f as usize), context as usize))
    });
    ANVIL_OK
}

unsafe extern "C" fn panel_show(_: *mut AnvilPanel, _: core::ffi::c_int) -> AnvilResult {
    ANVIL_OK
}

unsafe extern "C" fn panel_on_event(
    _: *mut AnvilPanel,
    handler: AnvilPanelEventHandler,
    context: *mut c_void,
) -> AnvilResult {
    with(|r| {
        r.panel_events
            .push((handler.map_or(0, |f| f as usize), context as usize))
    });
    ANVIL_OK
}

unsafe extern "C" fn panel_set_refresh(_: *mut AnvilPanel, interval_ms: u32) -> AnvilResult {
    with(|r| r.refresh.push(interval_ms));
    if interval_ms != 0 && !(100..=3_600_000).contains(&interval_ms) {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    ANVIL_OK
}

unsafe extern "C" fn panel_supports(capability: u32) -> core::ffi::c_int {
    core::ffi::c_int::from(capability != panel::CAN_INDENT)
}

struct Shared<T>(T);
// SAFETY: test tables of function pointers, never written.
unsafe impl<T> Sync for Shared<T> {}
impl<T> std::ops::Deref for Shared<T> {
    type Target = T;
    fn deref(&self) -> &T {
        &self.0
    }
}

static FAKE_PANEL: Shared<AnvilPanelService> = Shared(AnvilPanelService {
    size: std::mem::size_of::<AnvilPanelService>() as u32,
    create: Some(panel_create),
    set_rows: Some(panel_set_rows),
    on_click: Some(panel_on_click),
    show: Some(panel_show),
    shown: None,
    language: None,
    on_event: Some(panel_on_event),
    set_refresh: Some(panel_set_refresh),
    supports: Some(panel_supports),
});

// --- a fake map modes service: one mode, 0x88 --------------------------------------

const MAP_MODE: *const AnvilMapMode = 0x88 as *const AnvilMapMode;

unsafe extern "C" fn map_register(
    info: *const AnvilMapModeInfo,
    out: *mut *const AnvilMapMode,
) -> AnvilResult {
    let info = unsafe { &*info };
    assert_eq!(info.size as usize, std::mem::size_of::<AnvilMapModeInfo>());
    let optional = |p: *const c_char| if p.is_null() { String::new() } else { text(p) };
    let id = text(info.id);
    if id == "p.taken" {
        return ANVIL_ERROR_ALREADY_EXISTS;
    }
    with(|r| {
        r.map_infos.push(format!(
            "{}:{id}:{}:{}:{}",
            info.tab,
            text(info.label),
            optional(info.description),
            optional(info.sprite)
        ));
        if let Some(describe) = info.describe {
            r.describes.push((describe as usize, info.context as usize));
        }
    });
    unsafe { *out = MAP_MODE };
    ANVIL_OK
}

unsafe extern "C" fn map_set_colors(
    mode: *const AnvilMapMode,
    colors: *const u32,
    count: u32,
) -> AnvilResult {
    assert_eq!(mode, MAP_MODE);
    let colors = unsafe { std::slice::from_raw_parts(colors, count as usize) };
    with(|r| r.colors = colors.to_vec());
    ANVIL_OK
}

unsafe extern "C" fn map_mode_id(number: i32) -> *const c_char {
    if number == 80 {
        c"p.cores".as_ptr()
    } else {
        ptr::null()
    }
}

unsafe extern "C" fn map_shown() -> *const AnvilMapMode {
    MAP_MODE
}

unsafe extern "C" fn map_id(mode: *const AnvilMapMode) -> *const c_char {
    if mode == MAP_MODE {
        c"p.cores".as_ptr()
    } else {
        ptr::null()
    }
}

static MAP_SHOWS: std::sync::atomic::AtomicU32 = std::sync::atomic::AtomicU32::new(0);

unsafe extern "C" fn map_show(mode: *const AnvilMapMode) -> AnvilResult {
    if mode != MAP_MODE {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    MAP_SHOWS.fetch_add(1, Ordering::Relaxed);
    ANVIL_OK
}

unsafe extern "C" fn map_set_legend(
    mode: *const AnvilMapMode,
    entries: *const AnvilMapLegendEntry,
    count: u32,
    size: u32,
) -> AnvilResult {
    assert_eq!(mode, MAP_MODE);
    assert_eq!(size as usize, std::mem::size_of::<AnvilMapLegendEntry>());
    let entries = unsafe { std::slice::from_raw_parts(entries, count as usize) };
    let lines = entries
        .iter()
        .map(|e| format!("#{:06X} {}", e.color, text(e.label)))
        .collect();
    with(|r| r.legend = lines);
    ANVIL_OK
}

static FAKE_MAP: Shared<AnvilMapModesService> = Shared(AnvilMapModesService {
    size: std::mem::size_of::<AnvilMapModesService>() as u32,
    register_mode: Some(map_register),
    set_colors: Some(map_set_colors),
    mode_id: Some(map_mode_id),
    shown: Some(map_shown),
    id: Some(map_id),
    show: Some(map_show),
    set_legend: Some(map_set_legend),
});

// --- a fake day end service: refuses after two subscriptions ----------------------

unsafe extern "C" fn day_end_subscribe(
    plugin: *mut AnvilPlugin,
    callback: AnvilScriptDayEnd,
    context: *mut c_void,
) -> AnvilResult {
    with(|r| {
        if r.day_ends.len() == 2 {
            return ANVIL_ERROR_WRONG_PHASE;
        }
        r.day_ends.push((
            plugin as usize,
            callback.map_or(0, |f| f as usize),
            context as usize,
        ));
        ANVIL_OK
    })
}

static FAKE_DAY_END: Shared<AnvilScriptDayEndService> = Shared(AnvilScriptDayEndService {
    size: std::mem::size_of::<AnvilScriptDayEndService>() as u32,
    subscribe: Some(day_end_subscribe),
});

// --- a fake effects service: copies the key, refuses one that is taken -----------------

// anvil-script 1.29: the same table also as version 2, which takes the block flag.
static EFFECTS_V2: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);

unsafe extern "C" fn effects_register(
    plugin: *mut AnvilPlugin,
    effect: *const AnvilScriptEffect,
) -> AnvilResult {
    let effect = unsafe { &*effect };
    let key = text(effect.key);
    with(|r| {
        if r.effects.iter().any(|e| e.1 == key) {
            return ANVIL_ERROR_ALREADY_EXISTS;
        }
        r.effects.push((
            plugin as usize,
            key,
            effect.execute.map_or(0, |f| f as usize),
            effect.describe.map_or(0, |f| f as usize),
            effect.context as usize,
        ));
        r.effect_flags.push(effect.flags);
        ANVIL_OK
    })
}

static FAKE_EFFECTS: Shared<AnvilScriptEffectsService> = Shared(AnvilScriptEffectsService {
    size: std::mem::size_of::<AnvilScriptEffectsService>() as u32,
    register_effect: Some(effects_register),
});

// --- a fake scripted effects service: records the run, knows no effect "missing" -------

#[derive(Clone, Debug, Default, PartialEq, Eq)]
struct ScriptedRun {
    plugin: usize,
    effect: String,
    arguments: Vec<(String, String)>,
    province: i32,
    country: String,
}

unsafe extern "C" fn scripted_run(
    plugin: *mut AnvilPlugin,
    run: *const AnvilScriptRun,
) -> AnvilResult {
    let run = unsafe { &*run };
    if run.size as usize != std::mem::size_of::<AnvilScriptRun>()
        || (run.argument_count == 0) != run.arguments.is_null()
    {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    let effect = text(run.effect);
    if effect == "missing" {
        return ANVIL_ERROR_NOT_FOUND;
    }
    let arguments = (0..run.argument_count as usize)
        .map(|i| {
            let argument = unsafe { &*run.arguments.add(i) };
            (text(argument.name), text(argument.value))
        })
        .collect();
    let country = text(run.country.as_ptr());
    with(|r| {
        r.runs.push(ScriptedRun {
            plugin: plugin as usize,
            effect,
            arguments,
            province: run.province,
            country,
        });
    });
    ANVIL_OK
}

static FAKE_SCRIPTED: Shared<AnvilScriptScriptedEffectsService> =
    Shared(AnvilScriptScriptedEffectsService {
        size: std::mem::size_of::<AnvilScriptScriptedEffectsService>() as u32,
        run: Some(scripted_run),
    });

// --- a fake triggers service: a trigger is its text; "is_ai = yes" is true on SWE ----

unsafe extern "C" fn triggers_compile(
    plugin: *mut AnvilPlugin,
    text_ptr: *const c_char,
    source: *const c_char,
    out: *mut *mut AnvilScriptTrigger,
) -> AnvilResult {
    let body = text(text_ptr);
    let source = if source.is_null() {
        "-".to_string()
    } else {
        text(source)
    };
    with(|r| {
        r.triggers
            .push(format!("compile {:#x} {source}: {body}", plugin as usize))
    });
    if body.contains('}') && !body.contains('{') {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    let trigger = Box::into_raw(Box::new(body));
    unsafe { *out = trigger.cast() };
    ANVIL_OK
}

unsafe extern "C" fn triggers_evaluate(
    plugin: *mut AnvilPlugin,
    trigger: *const AnvilScriptTrigger,
    scope: *const AnvilScriptTriggerScope,
    out: *mut u32,
) -> AnvilResult {
    let body = unsafe { &*trigger.cast::<String>() };
    let scope = unsafe { &*scope };
    if scope.size as usize != std::mem::size_of::<AnvilScriptTriggerScope>() {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    let country = text(scope.country.as_ptr());
    let root = text(scope.root.as_ptr());
    with(|r| {
        r.triggers.push(format!(
            "evaluate {:#x} {body} on {}/{country}/{root}",
            plugin as usize, scope.province
        ))
    });
    if scope.province >= 5000 {
        return ANVIL_ERROR_NOT_FOUND;
    }
    unsafe { *out = u32::from(body == "is_ai = yes" && (country == "SWE" || root == "SWE")) };
    ANVIL_OK
}

unsafe extern "C" fn triggers_release(plugin: *mut AnvilPlugin, trigger: *mut AnvilScriptTrigger) {
    let body = unsafe { Box::from_raw(trigger.cast::<String>()) };
    with(|r| {
        r.triggers
            .push(format!("release {:#x} {body}", plugin as usize))
    });
}

static FAKE_TRIGGERS: Shared<AnvilScriptTriggersService> = Shared(AnvilScriptTriggersService {
    size: std::mem::size_of::<AnvilScriptTriggersService>() as u32,
    compile: Some(triggers_compile),
    evaluate: Some(triggers_evaluate),
    release: Some(triggers_release),
});

// --- a fake world: a province name that grows between the calls, a list ------------

static NAME_CALLS: AtomicU32 = AtomicU32::new(0);

unsafe extern "C" fn world_province_name(
    id: i32,
    utf8: *mut c_char,
    capacity: u32,
    length: *mut u32,
) -> AnvilResult {
    if id != 295 {
        return ANVIL_ERROR_NOT_FOUND;
    }
    // The first answer says 3 bytes, then the name is longer: the crate asks again.
    let name: &[u8] = if NAME_CALLS.fetch_add(1, Ordering::Relaxed) == 0 {
        b"Mos"
    } else {
        b"Moskva"
    };
    unsafe {
        *length = name.len() as u32;
        let fits = name.len().min(capacity.saturating_sub(1) as usize);
        if capacity > 0 {
            ptr::copy_nonoverlapping(name.as_ptr(), utf8.cast::<u8>(), fits);
            *utf8.add(fits) = 0;
        }
    }
    ANVIL_OK
}

unsafe extern "C" fn world_country_provinces(
    tag: *const c_char,
    ids: *mut i32,
    capacity: u32,
    count: *mut u32,
) -> AnvilResult {
    if text(tag) != "RUS" {
        return ANVIL_ERROR_NOT_FOUND;
    }
    let all = [295, 296, 310];
    unsafe {
        *count = all.len() as u32;
        for (i, id) in all.iter().take(capacity as usize).enumerate() {
            *ids.add(i) = *id;
        }
    }
    ANVIL_OK
}

unsafe extern "C" fn world_country(tag: *const c_char, out: *mut AnvilGameCountry) -> AnvilResult {
    let size = unsafe { (*out).size };
    assert_eq!(size as usize, std::mem::size_of::<AnvilGameCountry>());
    let mut c: AnvilGameCountry = unsafe { std::mem::zeroed() };
    c.size = size;
    c.tag = Tag::new(&text(tag)).unwrap().to_raw();
    c.capital = 295;
    c.province_count = 3;
    c.values = ANVIL_GAME_VALUE_TREASURY;
    c.treasury = 123_450;
    c.stability = 1000; // without its bit: not known on this build
    unsafe { *out = c };
    ANVIL_OK
}

static FAKE_WORLD: Shared<AnvilGameWorldService> = Shared({
    // SAFETY: a table of Option<fn>: all zero is all None.
    let mut table: AnvilGameWorldService = unsafe { std::mem::zeroed() };
    // Only up to war_side: the 1.15 calls are not there.
    table.size = (std::mem::offset_of!(AnvilGameWorldService, war_side) + 8) as u32;
    table.province_name = Some(world_province_name);
    table.country_provinces = Some(world_country_provinces);
    table.country = Some(world_country);
    table
});

// --- a fake world of anvil-game 1.20: a ruler, flags, variable names -----------

static FULL_WORLD: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);
// anvil-game 1.29: the same table also as version 2.
static WORLD_V2: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);

// --- a fake anvil-game.game: speed 3, paused by the player ------------------------

static WITH_GAME: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);

unsafe extern "C" fn game_speed(out: *mut i32) -> core::ffi::c_int {
    unsafe { *out = 3 };
    1
}

unsafe extern "C" fn game_paused(flags: *mut u32) -> core::ffi::c_int {
    unsafe { *flags = ANVIL_GAME_PAUSE_PLAYER };
    1
}

unsafe extern "C" fn game_user_dir() -> *const u16 {
    static DIR: [u16; 9] = [
        b'C' as u16,
        b':' as u16,
        b'\\' as u16,
        b'u' as u16,
        b's' as u16,
        b'e' as u16,
        b'r' as u16,
        0x00EB,
        0,
    ];
    DIR.as_ptr()
}

// A build without the out-of-sync symbols.
unsafe extern "C" fn game_supports(capability: u32) -> core::ffi::c_int {
    core::ffi::c_int::from((1..=16).contains(&capability) && capability != ANVIL_GAME_CAN_EVENT_OOS)
}

// The in-game menu is up.
unsafe extern "C" fn game_in_game_menu() -> core::ffi::c_int {
    1
}

static FAKE_GAME: Shared<AnvilGameService> = Shared({
    let mut table: AnvilGameService = unsafe { std::mem::zeroed() };
    table.size = std::mem::size_of::<AnvilGameService>() as u32;
    table.speed = Some(game_speed);
    table.paused = Some(game_paused);
    table.user_dir = Some(game_user_dir);
    table.supports = Some(game_supports);
    table.in_game_menu = Some(game_in_game_menu);
    table
});

unsafe extern "C" fn world_monarch(
    tag: *const c_char,
    kind: u32,
    out: *mut AnvilGameMonarch,
) -> AnvilResult {
    if text(tag) != "RUS" || kind == ANVIL_GAME_MONARCH_HEIR {
        return ANVIL_ERROR_NOT_FOUND;
    }
    let size = unsafe { (*out).size };
    assert_eq!(size as usize, std::mem::size_of::<AnvilGameMonarch>());
    let mut m: AnvilGameMonarch = unsafe { std::mem::zeroed() };
    m.size = size;
    m.kind = kind;
    m.id = 0x1234_0000_0030;
    m.country = Tag::new("RUS").unwrap().to_raw();
    m.flags = ANVIL_GAME_MONARCH_FEMALE;
    m.adm = 6;
    m.dip = 4;
    m.mil = 5;
    m.birth.year = 1672;
    m.birth.month = 6;
    m.birth.day = 9;
    m.birth.session = 1;
    unsafe { *out = m };
    ANVIL_OK
}

unsafe extern "C" fn world_global_flags(
    out: *mut AnvilGameFlag,
    capacity: u32,
    count: *mut u32,
) -> AnvilResult {
    unsafe {
        *count = 1;
        if capacity > 0 {
            let mut f: AnvilGameFlag = std::mem::zeroed();
            f.id = 2;
            f.date.year = 1700;
            f.date.month = 8;
            f.date.day = 19;
            *out = f;
        }
    }
    ANVIL_OK
}

unsafe extern "C" fn world_country_variable_names(
    _tag: *const c_char,
    names: *mut c_char,
    capacity: u32,
    length: *mut u32,
) -> AnvilResult {
    let all = b"treasury_plan\0war_goal\0";
    unsafe {
        *length = all.len() as u32;
        if capacity as usize >= all.len() {
            ptr::copy_nonoverlapping(all.as_ptr(), names.cast::<u8>(), all.len());
        }
    }
    ANVIL_OK
}

// --- and of anvil-game 1.21: pending events and statistics -------------------------

unsafe extern "C" fn world_pending_events(
    tag: *const c_char,
    ids: *mut i32,
    capacity: u32,
    count: *mut u32,
) -> AnvilResult {
    // The player's own country (null) has 5 and 8; TUR has 7.
    let list: &[i32] = if tag.is_null() {
        &[5, 8]
    } else if text(tag) == "TUR" {
        &[7]
    } else {
        return ANVIL_ERROR_NOT_FOUND;
    };
    unsafe {
        *count = list.len() as u32;
        ptr::copy_nonoverlapping(list.as_ptr(), ids, list.len().min(capacity as usize));
    }
    ANVIL_OK
}

unsafe extern "C" fn world_pending_event(
    pending_id: i32,
    out: *mut AnvilGamePendingEvent,
) -> AnvilResult {
    if pending_id != 7 {
        return ANVIL_ERROR_NOT_FOUND;
    }
    let size = unsafe { (*out).size };
    assert_eq!(size as usize, std::mem::size_of::<AnvilGamePendingEvent>());
    let mut e: AnvilGamePendingEvent = unsafe { std::mem::zeroed() };
    e.size = size;
    e.pending_id = 7;
    e.country = Tag::new("TUR").unwrap().to_raw();
    e.province = 151;
    e.options = 2;
    e.flags = ANVIL_GAME_PENDING_HIDDEN;
    e.auto_select.year = 1719;
    e.auto_select.month = 7;
    e.auto_select.day = 17;
    unsafe { *out = e };
    ANVIL_OK
}

unsafe extern "C" fn world_pending_event_key(
    pending_id: i32,
    utf8: *mut c_char,
    capacity: u32,
    length: *mut u32,
) -> AnvilResult {
    if pending_id != 7 {
        return ANVIL_ERROR_NOT_FOUND;
    }
    let key = b"flavor_tur.203\0";
    unsafe {
        *length = (key.len() - 1) as u32;
        if capacity as usize >= key.len() {
            ptr::copy_nonoverlapping(key.as_ptr(), utf8.cast::<u8>(), key.len());
        }
    }
    ANVIL_OK
}

unsafe extern "C" fn world_country_statistics(
    tag: *const c_char,
    kind: u32,
    out: *mut AnvilGameStatisticPoint,
    capacity: u32,
    count: *mut u32,
) -> AnvilResult {
    if text(tag) != "RUS" || kind != ANVIL_GAME_STATISTIC_INCOME {
        return ANVIL_ERROR_NOT_FOUND;
    }
    let points = [
        AnvilGameStatisticPoint {
            year: 1717,
            value: 0,
        },
        AnvilGameStatisticPoint {
            year: 1718,
            value: 1584,
        },
    ];
    unsafe {
        *count = points.len() as u32;
        ptr::copy_nonoverlapping(points.as_ptr(), out, points.len().min(capacity as usize));
    }
    ANVIL_OK
}

unsafe extern "C" fn world_country_timed_modifiers(
    _tag: *const c_char,
    out: *mut AnvilGameTimedModifier,
    capacity: u32,
    count: *mut u32,
) -> AnvilResult {
    unsafe {
        *count = 2;
        if capacity >= 2 {
            let mut a: AnvilGameTimedModifier = std::mem::zeroed();
            a.flags = ANVIL_GAME_TIMED_HIDDEN;
            a.start.year = 1715;
            a.start.month = 1;
            a.start.day = 1;
            a.end.year = 1725;
            a.end.month = 1;
            a.end.day = 1;
            let mut b: AnvilGameTimedModifier = std::mem::zeroed();
            b.flags = ANVIL_GAME_TIMED_RULER | ANVIL_GAME_TIMED_NO_END | ANVIL_GAME_TIMED_NO_START;
            *out = a;
            *out.add(1) = b;
        }
    }
    ANVIL_OK
}

unsafe extern "C" fn world_country_timed_modifier_keys(
    _tag: *const c_char,
    keys: *mut c_char,
    capacity: u32,
    length: *mut u32,
) -> AnvilResult {
    let all = b"obstacle_shipbuilding\0tsars_reforms\0";
    unsafe {
        *length = all.len() as u32;
        if capacity as usize >= all.len() {
            ptr::copy_nonoverlapping(all.as_ptr(), keys.cast::<u8>(), all.len());
        }
    }
    ANVIL_OK
}

unsafe extern "C" fn world_province_triggered_modifier_keys(
    province: i32,
    keys: *mut c_char,
    capacity: u32,
    length: *mut u32,
) -> AnvilResult {
    let all: &[u8] = if province == 1 {
        b"pr_mughal_tomb\0center_of_trade_modifier\0"
    } else {
        b""
    };
    unsafe {
        *length = all.len() as u32;
        if capacity as usize >= all.len() && !all.is_empty() {
            ptr::copy_nonoverlapping(all.as_ptr(), keys.cast::<u8>(), all.len());
        }
    }
    ANVIL_OK
}

unsafe extern "C" fn world_province_view(province: *mut i32) -> AnvilResult {
    unsafe { *province = 295 };
    ANVIL_OK
}

unsafe extern "C" fn world_selected_province(province: *mut i32) -> AnvilResult {
    unsafe { *province = 1 };
    ANVIL_OK
}

// The fake map: RUS's navy 7 at x = 100, no unit elsewhere.
unsafe extern "C" fn world_unit_at(x: i32, _y: i32, out: *mut AnvilGameUnitRef) -> AnvilResult {
    if x != 100 {
        return ANVIL_ERROR_NOT_FOUND;
    }
    unsafe {
        (*out).id = 7;
        (*out).country = AnvilGameTag {
            text: [b'R' as c_char, b'U' as c_char, b'S' as c_char, 0],
        };
        (*out).kind = ANVIL_GAME_UNIT_NAVY;
    }
    ANVIL_OK
}

// The fake map: the province is x, off the map left of it.
unsafe extern "C" fn world_province_at(x: i32, _y: i32, province: *mut i32) -> AnvilResult {
    unsafe { *province = x.max(0) };
    ANVIL_OK
}

// RUS's alliance with TUR since 1700.1.1, without an end date.
unsafe extern "C" fn world_country_relations(
    tag: *const c_char,
    kind: u32,
    out: *mut AnvilGameRelation,
    capacity: u32,
    count: *mut u32,
) -> AnvilResult {
    if text(tag) != "RUS" {
        return ANVIL_ERROR_NOT_FOUND;
    }
    unsafe {
        *count = u32::from(kind == ANVIL_GAME_RELATION_ALLIANCE);
        if kind == ANVIL_GAME_RELATION_ALLIANCE && capacity >= 1 {
            let mut r: AnvilGameRelation = std::mem::zeroed();
            r.first = Tag::new("RUS").unwrap().to_raw();
            r.second = Tag::new("TUR").unwrap().to_raw();
            r.start.size = std::mem::size_of::<AnvilGameDate>() as u32;
            r.start.year = 1700;
            r.start.month = 1;
            r.start.day = 1;
            *out = r;
        }
    }
    ANVIL_OK
}

unsafe extern "C" fn world_diplomacy_status(
    from: *const c_char,
    to: *const c_char,
    out: *mut AnvilGameDiplomacyStatus,
) -> AnvilResult {
    if text(from) == text(to) {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    unsafe {
        assert_eq!(
            (*out).size,
            std::mem::size_of::<AnvilGameDiplomacyStatus>() as u32
        );
        (*out).opinion = -108;
        (*out).timed_sum = -399;
        (*out).trust = 99;
        (*out).favors = 37590;
        (*out).flags = ANVIL_GAME_DIPLOMACY_TRUCE;
    }
    ANVIL_OK
}

unsafe extern "C" fn world_country_overlord(
    tag: *const c_char,
    out: *mut AnvilGameTag,
) -> AnvilResult {
    if text(tag) != "TUR" {
        return ANVIL_ERROR_NOT_FOUND;
    }
    unsafe { *out = Tag::new("RUS").unwrap().to_raw() };
    ANVIL_OK
}

unsafe extern "C" fn world_country_subjects(
    _tag: *const c_char,
    out: *mut AnvilGameTag,
    capacity: u32,
    count: *mut u32,
) -> AnvilResult {
    unsafe {
        *count = 1;
        if capacity >= 1 {
            *out = Tag::new("TUR").unwrap().to_raw();
        }
    }
    ANVIL_OK
}

unsafe extern "C" fn world_player_tags(out: *mut AnvilGamePlayer) -> AnvilResult {
    unsafe {
        assert_eq!((*out).size, std::mem::size_of::<AnvilGamePlayer>() as u32);
        (*out).tag = Tag::new("RUS").unwrap().to_raw();
        (*out).own = Tag::new("O00").unwrap().to_raw();
        (*out).observed = Tag::new("RUS").unwrap().to_raw();
        (*out).flags = ANVIL_GAME_PLAYER_OBSERVER;
    }
    ANVIL_OK
}

// RUS's navy 7 may explore the coast of regions 12 and 4, the sea of region 30.
unsafe extern "C" fn world_exploration_regions(
    fleet: *const AnvilGameUnitRef,
    explore: i32,
    out: *mut i32,
    capacity: u32,
    count: *mut u32,
) -> AnvilResult {
    let fleet = unsafe { &*fleet };
    if fleet.kind != ANVIL_GAME_UNIT_NAVY {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    if fleet.id != 7
        || Tag::from_raw(&fleet.country).map(|t| t.as_str().to_owned()) != Some("RUS".into())
    {
        return ANVIL_ERROR_NOT_FOUND;
    }
    let list: &[i32] = match explore as u32 {
        ANVIL_GAME_EXPLORE_COAST => &[12, 4],
        ANVIL_GAME_EXPLORE_SEA => &[30],
        _ => return ANVIL_ERROR_INVALID_ARGUMENT,
    };
    unsafe {
        *count = list.len() as u32;
        for (i, region) in list.iter().take(capacity as usize).enumerate() {
            *out.add(i) = *region;
        }
    }
    ANVIL_OK
}

// Region 12 alone: its translation and its key.
unsafe fn region_text(
    region: i32,
    text: &[u8],
    utf8: *mut c_char,
    capacity: u32,
    length: *mut u32,
) -> AnvilResult {
    if region != 12 {
        return ANVIL_ERROR_NOT_FOUND;
    }
    unsafe {
        *length = text.len() as u32;
        if capacity > 0 {
            let fits = text.len().min(capacity as usize - 1);
            ptr::copy_nonoverlapping(text.as_ptr().cast(), utf8, fits);
            *utf8.add(fits) = 0;
        }
    }
    ANVIL_OK
}

unsafe extern "C" fn world_region_name(
    region: i32,
    utf8: *mut c_char,
    capacity: u32,
    length: *mut u32,
) -> AnvilResult {
    unsafe { region_text(region, "Östersjön".as_bytes(), utf8, capacity, length) }
}

unsafe extern "C" fn world_region_key(
    region: i32,
    utf8: *mut c_char,
    capacity: u32,
    length: *mut u32,
) -> AnvilResult {
    unsafe { region_text(region, b"baltic_sea_region", utf8, capacity, length) }
}

unsafe extern "C" fn world_province_key(
    province: i32,
    key: u32,
    utf8: *mut c_char,
    capacity: u32,
    length: *mut u32,
) -> AnvilResult {
    let text: &[u8] = match key {
        0 => b"orthodox",
        1 => b"russian",
        2 => b"grain",
        3 => b"christian",
        4 => b"east_slavic",
        5 => b"moskva_area",
        6 => b"russia_region",
        7 => b"eastern_europe_superregion",
        8 => b"europe",
        9 => b"novgorod",
        _ => return ANVIL_ERROR_INVALID_ARGUMENT,
    };
    unsafe { region_text(province + 11, text, utf8, capacity, length) }
}

unsafe extern "C" fn world_country_key(
    tag: *const c_char,
    key: u32,
    utf8: *mut c_char,
    capacity: u32,
    length: *mut u32,
) -> AnvilResult {
    let text: &[u8] = match key {
        0 => b"orthodox",
        1 => b"russian",
        3 => b"christian",
        4 => b"east_slavic",
        _ => return ANVIL_ERROR_INVALID_ARGUMENT,
    };
    let rus = unsafe { std::ffi::CStr::from_ptr(tag) }.to_bytes() == b"RUS";
    unsafe { region_text(if rus { 12 } else { 0 }, text, utf8, capacity, length) }
}

static FAKE_WORLD_FULL: Shared<AnvilGameWorldService> = Shared({
    let mut table: AnvilGameWorldService = unsafe { std::mem::zeroed() };
    table.size = std::mem::size_of::<AnvilGameWorldService>() as u32;
    table.monarch = Some(world_monarch);
    table.global_flags = Some(world_global_flags);
    table.country_variable_names = Some(world_country_variable_names);
    table.pending_events = Some(world_pending_events);
    table.pending_event = Some(world_pending_event);
    table.pending_event_key = Some(world_pending_event_key);
    table.country_statistics = Some(world_country_statistics);
    table.country_timed_modifiers = Some(world_country_timed_modifiers);
    table.country_timed_modifier_keys = Some(world_country_timed_modifier_keys);
    table.province_view = Some(world_province_view);
    table.country_relations = Some(world_country_relations);
    table.diplomacy_status = Some(world_diplomacy_status);
    table.country_overlord = Some(world_country_overlord);
    table.country_subjects = Some(world_country_subjects);
    table.player_tags = Some(world_player_tags);
    table.selected_province = Some(world_selected_province);
    table.province_at = Some(world_province_at);
    table.unit_at = Some(world_unit_at);
    table.exploration_regions = Some(world_exploration_regions);
    table.region_name = Some(world_region_name);
    table.region_key = Some(world_region_key);
    table.province_triggered_modifier_keys = Some(world_province_triggered_modifier_keys);
    table.province_key = Some(world_province_key);
    table.country_key = Some(world_country_key);
    table.supports = Some(world_supports);
    table.countries = Some(world_countries);
    table.country_name = Some(world_country_name);
    table.country_adjective = Some(world_country_adjective);
    table.localised = Some(world_localised);
    table
});

// A text into the caller's buffer, as the service gives it.
unsafe fn give_fake_text(
    text: &[u8],
    utf8: *mut c_char,
    capacity: u32,
    length: *mut u32,
) -> AnvilResult {
    unsafe {
        *length = text.len() as u32;
        if capacity > 0 {
            let fits = text.len().min(capacity as usize - 1);
            ptr::copy_nonoverlapping(text.as_ptr().cast(), utf8, fits);
            *utf8.add(fits) = 0;
        }
    }
    ANVIL_OK
}

// RUS's name and adjective; any other tag is not found.
unsafe fn fake_country_text(
    tag: *const c_char,
    text: &[u8],
    utf8: *mut c_char,
    capacity: u32,
    length: *mut u32,
) -> AnvilResult {
    if unsafe { std::ffi::CStr::from_ptr(tag) }.to_bytes() != b"RUS" {
        return ANVIL_ERROR_NOT_FOUND;
    }
    unsafe { give_fake_text(text, utf8, capacity, length) }
}

unsafe extern "C" fn world_country_name(
    tag: *const c_char,
    utf8: *mut c_char,
    capacity: u32,
    length: *mut u32,
) -> AnvilResult {
    unsafe { fake_country_text(tag, "Русь".as_bytes(), utf8, capacity, length) }
}

unsafe extern "C" fn world_country_adjective(
    tag: *const c_char,
    utf8: *mut c_char,
    capacity: u32,
    length: *mut u32,
) -> AnvilResult {
    unsafe { fake_country_text(tag, b"Russian", utf8, capacity, length) }
}

unsafe extern "C" fn world_localised(
    key: *const c_char,
    utf8: *mut c_char,
    capacity: u32,
    length: *mut u32,
) -> AnvilResult {
    match unsafe { std::ffi::CStr::from_ptr(key) }.to_bytes() {
        b"prestige" => unsafe { give_fake_text(b"Prestige", utf8, capacity, length) },
        b"" => ANVIL_ERROR_INVALID_ARGUMENT,
        _ => ANVIL_ERROR_NOT_FOUND,
    }
}

unsafe extern "C" fn world_supports(capability: u32) -> core::ffi::c_int {
    core::ffi::c_int::from((1..=4).contains(&capability))
}

// RUS and TUR, of which only RUS owns a province.
unsafe extern "C" fn world_countries(
    which: u32,
    out: *mut AnvilGameTag,
    capacity: u32,
    count: *mut u32,
) -> AnvilResult {
    let all: &[&str] = match which {
        0 => &["RUS", "TUR"],
        1 => &["RUS"],
        _ => return ANVIL_ERROR_INVALID_ARGUMENT,
    };
    unsafe {
        *count = all.len() as u32;
        for (i, tag) in all.iter().take(capacity as usize).enumerate() {
            *out.add(i) = Tag::new(tag).unwrap().to_raw();
        }
    }
    ANVIL_OK
}

/// A fresh host table and record; the crate's host is this one afterwards.
fn fake_host() -> (MutexGuard<'static, ()>, &'static AnvilHost) {
    let guard = SERIAL.lock().unwrap_or_else(|e| e.into_inner());
    FULL_WORLD.store(false, Ordering::Relaxed);
    WORLD_V2.store(false, Ordering::Relaxed);
    EFFECTS_V2.store(false, Ordering::Relaxed);
    OLD_CORE.store(false, Ordering::Relaxed);
    *DURING.lock().unwrap_or_else(|e| e.into_inner()) = None;
    WITH_GAME.store(false, Ordering::Relaxed);
    OLD_GAME.store(0, Ordering::Relaxed);
    COMMANDS_ABSENT.store(0, Ordering::SeqCst);
    *RECORDED.lock().unwrap_or_else(|e| e.into_inner()) = Some(Recorded::default());
    let mut table: AnvilHost = unsafe { std::mem::zeroed() };
    table.size = std::mem::size_of::<AnvilHost>() as u32;
    table.api_version = ANVIL_API_VERSION;
    table.anvil_version = c"9.9.9".as_ptr();
    table.log = Some(fake_log);
    table.hook_function = Some(fake_hook_function);
    table.mid_hook = Some(fake_mid_hook);
    table.remove = Some(fake_remove);
    table.subscribe = Some(fake_subscribe);
    table.unsubscribe = Some(fake_unsubscribe);
    table.publish = Some(fake_publish);
    table.get_service = Some(fake_get_service);
    (guard, Box::leak(Box::new(table)))
}

const SELF: *mut AnvilPlugin = 0x5E1F as *mut AnvilPlugin;

fn load<P: Plugin>(table: &'static AnvilHost) -> AnvilResult {
    unsafe { crate::__private::load::<P>(table, SELF) }
}

fn logged() -> Vec<String> {
    with(|r| r.log.clone())
}

struct Quiet;
impl Plugin for Quiet {
    fn load(_: &mut Host) -> crate::Result<Self> {
        Ok(Quiet)
    }
}

#[test]
fn load_refuses_a_missing_or_foreign_host() {
    let (_guard, table) = fake_host();
    assert_eq!(
        unsafe { crate::__private::load::<Quiet>(ptr::null(), SELF) },
        ANVIL_ERROR_INVALID_ARGUMENT
    );
    let mut old = *table;
    old.api_version = 1;
    assert_eq!(
        load::<Quiet>(Box::leak(Box::new(old))),
        ANVIL_ERROR_UNSUPPORTED
    );
    let mut short = *table;
    short.size = std::mem::offset_of!(AnvilHost, publish) as u32;
    assert_eq!(
        load::<Quiet>(Box::leak(Box::new(short))),
        ANVIL_ERROR_UNSUPPORTED
    );
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
}

#[test]
fn an_error_from_load_is_its_result_and_a_log_line() {
    struct Refuses;
    impl Plugin for Refuses {
        fn load(host: &mut Host) -> crate::Result<Self> {
            unsafe { host.hook(&HOOK, 99, add_two) }?;
            Ok(Refuses)
        }
    }
    static HOOK: FunctionHook<unsafe extern "C" fn(i32) -> i32> = FunctionHook::new();
    unsafe extern "C" fn add_two(x: i32) -> i32 {
        x + 2
    }
    let (_guard, table) = fake_host();
    assert_eq!(load::<Refuses>(table), ANVIL_ERROR_NOT_DECLARED);
    assert_eq!(
        logged(),
        ["load() failed: hook_function symbol 99: not declared in symbols.toml or settings.toml"]
    );
    assert!(!HOOK.is_active());
}

#[test]
fn a_panic_in_load_is_logged_with_its_place_and_does_not_unwind() {
    struct Panics;
    impl Plugin for Panics {
        fn load(_: &mut Host) -> crate::Result<Self> {
            panic!("on purpose")
        }
    }
    let (_guard, table) = fake_host();
    assert_eq!(load::<Panics>(table), ANVIL_ERROR_INTERNAL);
    let log = logged();
    assert_eq!(log.len(), 1, "{log:?}");
    assert!(
        log[0].starts_with("load() panicked: on purpose at "),
        "{log:?}"
    );
    assert!(log[0].contains("tests.rs"), "{log:?}");
}

#[test]
fn a_function_hook_gets_next_and_holds_one_change() {
    static HOOK: FunctionHook<unsafe extern "C" fn(i32) -> i32> = FunctionHook::new();
    unsafe extern "C" fn detour(x: i32) -> i32 {
        unsafe { HOOK.next().unwrap()(x) * 10 }
    }
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    assert!(HOOK.next().is_none());
    unsafe { host.hook(&HOOK, 1, detour) }.unwrap();
    assert!(HOOK.is_active());
    assert_eq!(unsafe { detour(4) }, 50);
    let again = unsafe { host.hook(&HOOK, 1, detour) }.unwrap_err();
    assert_eq!(again.code(), ErrorCode::InvalidArgument);
    HOOK.remove().unwrap();
    assert!(!HOOK.is_active());
    assert_eq!(with(|r| r.removed.len()), 1);
}

#[test]
fn an_innermost_hook_uses_its_own_host_call_and_an_older_anvil_refuses_it() {
    static HOOK: FunctionHook<unsafe extern "C" fn(i32) -> i32> = FunctionHook::new();
    unsafe extern "C" fn detour(x: i32) -> i32 {
        unsafe { HOOK.next().unwrap()(x) * 10 }
    }
    let (_guard, table) = fake_host();
    // Anvil before 1.28.0: the table ends before the field.
    let mut old = *table;
    old.size = std::mem::offset_of!(AnvilHost, hook_function_innermost) as u32;
    old.hook_function_innermost = Some(fake_hook_function);
    assert_eq!(load::<Quiet>(Box::leak(Box::new(old))), ANVIL_OK);
    let refused = unsafe { Host::current().unwrap().hook_innermost(&HOOK, 1, detour) }.unwrap_err();
    assert_eq!(refused.code(), ErrorCode::Unsupported);
    assert!(!HOOK.is_active());
    // Plain hooks only: the innermost field is not the plain hook's.
    let mut plain = *table;
    plain.hook_function_innermost = None;
    assert_eq!(load::<Quiet>(Box::leak(Box::new(plain))), ANVIL_OK);
    let refused = unsafe { Host::current().unwrap().hook_innermost(&HOOK, 1, detour) }.unwrap_err();
    assert_eq!(refused.code(), ErrorCode::Unsupported);
    // 1.28.0: the request goes through hook_function_innermost and the hook gets its next.
    let mut new = *table;
    new.hook_function = None;
    new.hook_function_innermost = Some(fake_hook_function);
    assert_eq!(load::<Quiet>(Box::leak(Box::new(new))), ANVIL_OK);
    let host = Host::current().unwrap();
    unsafe { host.hook_innermost(&HOOK, 1, detour) }.unwrap();
    assert!(HOOK.is_active());
    assert_eq!(unsafe { detour(4) }, 50);
    let again = unsafe { host.hook_innermost(&HOOK, 1, detour) }.unwrap_err();
    assert_eq!(again.code(), ErrorCode::InvalidArgument);
    HOOK.remove().unwrap();
    let undeclared = unsafe { host.hook_innermost(&HOOK, 99, detour) }.unwrap_err();
    assert_eq!(undeclared.code(), ErrorCode::NotDeclared);
    assert!(!HOOK.is_active());
}

#[test]
fn a_failed_request_on_a_reused_hook_leaves_next_to_a_thread_still_in_the_old_detour() {
    static HOOK: FunctionHook<unsafe extern "C" fn(i32) -> i32> = FunctionHook::new();
    unsafe extern "C" fn detour(x: i32) -> i32 {
        unsafe { HOOK.next().unwrap()(x) * 10 }
    }
    // On Anvil 1.25.0 (the core clears the cell) and on a later one (it puts
    // the cell back).
    for (version, old_core) in [(c"1.25.0", true), (c"1.26.0", false)] {
        let (_guard, table) = fake_host();
        let mut versioned = *table;
        versioned.anvil_version = version.as_ptr();
        OLD_CORE.store(old_core, Ordering::Relaxed);
        assert_eq!(load::<Quiet>(Box::leak(Box::new(versioned))), ANVIL_OK);
        let host = Host::current().unwrap();
        assert_eq!(host.restores_next(), !old_core);
        unsafe { host.hook(&HOOK, 1, detour) }.unwrap();
        HOOK.remove().unwrap();
        // The hook is reused and Anvil refuses the new change, after it wrote `next`.
        let refused = unsafe { host.hook(&HOOK, 98, detour) }.unwrap_err();
        assert_eq!(refused.code(), ErrorCode::Conflict);
        assert!(!HOOK.is_active());
        // A thread still inside the removed change's detour passes on as before.
        assert_eq!(unsafe { detour(4) }, 50, "{version:?}");
        // The hook takes a change again.
        unsafe { host.hook(&HOOK, 1, detour) }.unwrap();
        assert!(HOOK.is_active());
        HOOK.remove().unwrap();
    }
}

#[test]
fn a_reused_hook_has_its_new_next_as_soon_as_the_change_is_enabled() {
    static HOOK: FunctionHook<unsafe extern "C" fn(i32) -> i32> = FunctionHook::new();
    static SEEN: AtomicUsize = AtomicUsize::new(0);
    fn enter_detour() {
        SEEN.store(HOOK.next().map_or(0, |f| f as usize), Ordering::Relaxed);
    }
    let other: unsafe extern "C" fn(i32) -> i32 = fake_other;
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    unsafe { host.hook(&HOOK, 1, fake_original) }.unwrap();
    HOOK.remove().unwrap();
    // A game thread enters the detour while the request on the reused hook
    // runs: it reads the new change's next, not the removed one's.
    *DURING.lock().unwrap() = Some(enter_detour);
    unsafe { host.hook(&HOOK, 97, fake_original) }.unwrap();
    assert_eq!(SEEN.load(Ordering::Relaxed), other as usize);
    assert_eq!(unsafe { HOOK.next().unwrap()(1) }, 3);
    HOOK.remove().unwrap();
}

#[test]
fn restores_next_needs_an_anvil_after_1_25_0() {
    use crate::host::restores_next;
    for old in [
        "", "1", "1.25", "1.25.0", "1.24.9", "1.9.99", "0.99.0", "x.y.z", "1.25.x",
    ] {
        assert!(!restores_next(old), "{old}");
    }
    for new in [
        "1.25.1",
        "1.26.0",
        "1.26.0-beta.1",
        "2.0.0",
        "1.100.0",
        "9.9.9",
    ] {
        assert!(restores_next(new), "{new}");
    }
}

#[test]
fn a_hook_object_is_claimed_by_one_request_at_a_time() {
    static HOOK: FunctionHook<unsafe extern "C" fn(i32) -> i32> = FunctionHook::new();
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    // A request on another thread holds the hook while Anvil answers it.
    let claim = HOOK.claim("hook_function").unwrap();
    assert!(HOOK.is_active());
    let second = unsafe { host.hook(&HOOK, 1, fake_original) }.unwrap_err();
    assert_eq!(second.code(), ErrorCode::InvalidArgument);
    assert!(
        second.to_string().contains("already holds a change"),
        "{second}"
    );
    let removed = HOOK.remove().unwrap_err();
    assert!(
        removed.to_string().contains("another thread is installing"),
        "{removed}"
    );
    assert!(with(|r| r.removed.is_empty()));
    // That request fails: the hook is free again.
    drop(claim);
    assert!(!HOOK.is_active());
    unsafe { host.hook(&HOOK, 1, fake_original) }.unwrap();
    HOOK.remove().unwrap();
    assert_eq!(with(|r| r.removed.len()), 1);
}

#[test]
fn dropping_a_change_removes_it_and_keep_keeps_it() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let dropped = host.mid_hook(1, |_| {}).unwrap();
    let id = dropped.as_raw() as usize;
    drop(dropped);
    assert_eq!(with(|r| r.removed.clone()), [id]);
    host.mid_hook(1, |_| {}).unwrap().keep();
    let removed: Change = host.mid_hook(1, |_| {}).unwrap();
    let removed_id = removed.as_raw() as usize;
    removed.remove().unwrap();
    assert_eq!(with(|r| r.removed.clone()), [id, removed_id]);
}

#[test]
fn a_panic_in_a_mid_hook_is_logged_once_and_the_game_carries_on() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    host.mid_hook(5, |cpu| {
        assert!(cpu.rcx != 13, "unlucky {}", cpu.rcx);
        // SAFETY: a test context.
        unsafe { cpu.regs_mut().rax = cpu.rcx + 1 };
    })
    .unwrap()
    .keep();
    let (callback, user) = with(|r| r.mid_hooks[0]);
    let callback: unsafe extern "C" fn(*mut AnvilCpuContext, *mut c_void) =
        unsafe { std::mem::transmute(callback) };
    let mut cpu: AnvilCpuContext = unsafe { std::mem::zeroed() };
    for rcx in [1, 13, 13, 2] {
        cpu.rcx = rcx;
        cpu.rax = 0;
        unsafe { callback(&mut cpu, user as *mut c_void) };
        assert_eq!(cpu.rax, if rcx == 13 { 0 } else { rcx + 1 });
    }
    let log = logged();
    assert_eq!(log.len(), 1, "{log:?}");
    assert!(
        log[0].starts_with("mid_hook symbol 5: the callback panicked (unlucky 13 at "),
        "{log:?}"
    );
}

#[test]
fn a_panic_out_of_a_group_is_logged_once_where_it_is_caught() {
    static ABORTS: AtomicU32 = AtomicU32::new(0);
    unsafe extern "C" fn begin(_: *mut AnvilPlugin) -> AnvilResult {
        ANVIL_OK
    }
    unsafe extern "C" fn commit(_: *mut AnvilPlugin) -> AnvilResult {
        ANVIL_OK
    }
    unsafe extern "C" fn abort(_: *mut AnvilPlugin) {
        ABORTS.fetch_add(1, Ordering::Relaxed);
    }
    let (_guard, table) = fake_host();
    let mut with_groups = *table;
    with_groups.begin_group = Some(begin);
    with_groups.commit_group = Some(commit);
    with_groups.abort_group = Some(abort);
    assert_eq!(load::<Quiet>(Box::leak(Box::new(with_groups))), ANVIL_OK);
    let host = Host::current().unwrap();
    ABORTS.store(0, Ordering::Relaxed);

    // Outside any adapter (a plugin's own thread, say): the group aborts,
    // logs the panic with its place, and the panic goes on.
    let result =
        std::panic::catch_unwind(|| host.group(|| -> crate::Result<()> { panic!("in a group") }));
    assert!(result.is_err());
    assert_eq!(ABORTS.load(Ordering::Relaxed), 1);
    let log = logged();
    assert_eq!(log.len(), 1, "{log:?}");
    assert!(log[0].starts_with("panic: in a group at "), "{log:?}");
    assert!(log[0].contains("tests.rs"), "{log:?}");

    // Inside an adapter: the adapter's line only, with the group's message.
    host.mid_hook(5, move |_| {
        let _ = host.group(|| -> crate::Result<()> { panic!("again") });
    })
    .unwrap()
    .keep();
    let (callback, user) = with(|r| r.mid_hooks[0]);
    let callback: unsafe extern "C" fn(*mut AnvilCpuContext, *mut c_void) =
        unsafe { std::mem::transmute(callback) };
    let mut cpu: AnvilCpuContext = unsafe { std::mem::zeroed() };
    unsafe { callback(&mut cpu, user as *mut c_void) };
    assert_eq!(ABORTS.load(Ordering::Relaxed), 2);
    let log = logged();
    assert_eq!(log.len(), 2, "{log:?}");
    assert!(
        log[1].starts_with("mid_hook symbol 5: the callback panicked (again at "),
        "{log:?}"
    );
    assert_eq!(host.group(|| Ok(7)).unwrap(), 7);
}

#[test]
fn a_group_whose_changes_are_dropped_frees_the_hooks_it_filled() {
    static HOOK: FunctionHook<unsafe extern "C" fn(i32) -> i32> = FunctionHook::new();
    static SWAP: PointerSwap = PointerSwap::new();
    static KEPT: FunctionHook<unsafe extern "C" fn(i32) -> i32> = FunctionHook::new();
    static COMMIT: AtomicU32 = AtomicU32::new(0);
    unsafe extern "C" fn begin(_: *mut AnvilPlugin) -> AnvilResult {
        ANVIL_OK
    }
    unsafe extern "C" fn commit(_: *mut AnvilPlugin) -> AnvilResult {
        COMMIT.load(Ordering::Relaxed) as AnvilResult
    }
    unsafe extern "C" fn abort(_: *mut AnvilPlugin) {}
    unsafe extern "C" fn swap(
        _: *mut AnvilPlugin,
        _slot: AnvilSymbol,
        _value: *mut c_void,
        _previous: *mut *mut c_void,
        out: *mut *mut AnvilChange,
    ) -> AnvilResult {
        unsafe { *out = NEXT_CHANGE.fetch_add(1, Ordering::Relaxed) as *mut AnvilChange };
        ANVIL_OK
    }
    let (_guard, table) = fake_host();
    let mut with_groups = *table;
    with_groups.begin_group = Some(begin);
    with_groups.commit_group = Some(commit);
    with_groups.abort_group = Some(abort);
    with_groups.swap_pointer = Some(swap);
    assert_eq!(load::<Quiet>(Box::leak(Box::new(with_groups))), ANVIL_OK);
    let host = Host::current().unwrap();
    COMMIT.store(ANVIL_OK as u32, Ordering::Relaxed);
    // A hook kept from before the group is not the group's.
    unsafe { host.hook(&KEPT, 1, fake_original) }.unwrap();

    // The body fails: Anvil drops what it requested.
    let failed = host.group(|| -> crate::Result<()> {
        unsafe { host.hook(&HOOK, 1, fake_original) }?;
        unsafe { host.swap_pointer(&SWAP, 2, ptr::null_mut()) }?;
        Err(crate::Error::new(
            ErrorCode::InvalidArgument,
            "the body failed",
        ))
    });
    assert!(failed.is_err());
    assert!(!HOOK.is_active() && !SWAP.is_active());
    assert!(KEPT.is_active());

    // A panic in the body: the same.
    let panicked = std::panic::catch_unwind(|| {
        host.group(|| -> crate::Result<()> {
            unsafe { host.hook(&HOOK, 1, fake_original) }?;
            panic!("in a group")
        })
    });
    assert!(panicked.is_err());
    assert!(!HOOK.is_active());

    // Anvil refuses the commit (enabling failed: none enabled).
    COMMIT.store(ANVIL_ERROR_CONFLICT as u32, Ordering::Relaxed);
    let refused = host.group(|| unsafe { host.hook(&HOOK, 1, fake_original) }.map(|_| ()));
    assert_eq!(refused.unwrap_err().code(), ErrorCode::Conflict);
    assert!(!HOOK.is_active());

    // Committed: the hook keeps its change, and a later failed group leaves it.
    COMMIT.store(ANVIL_OK as u32, Ordering::Relaxed);
    host.group(|| unsafe { host.hook(&HOOK, 1, fake_original) }.map(|_| ()))
        .unwrap();
    assert!(HOOK.is_active());
    let _ = host.group(|| -> crate::Result<()> {
        Err(crate::Error::new(
            ErrorCode::InvalidArgument,
            "nothing requested",
        ))
    });
    assert!(HOOK.is_active() && KEPT.is_active());
    assert!(with(|r| r.removed.is_empty()));
    HOOK.remove().unwrap();
    KEPT.remove().unwrap();
}

/// A fake core for groups whose commit fails only for `FAIL_COMMIT_OF` (an
/// owner handle as an address), and with modules.
static FAIL_COMMIT_OF: AtomicUsize = AtomicUsize::new(0);

fn host_with_groups_and_modules() -> (MutexGuard<'static, ()>, Host) {
    unsafe extern "C" fn begin(_: *mut AnvilPlugin) -> AnvilResult {
        ANVIL_OK
    }
    unsafe extern "C" fn commit(owner: *mut AnvilPlugin) -> AnvilResult {
        if owner as usize == FAIL_COMMIT_OF.load(Ordering::Relaxed) {
            ANVIL_ERROR_CONFLICT
        } else {
            ANVIL_OK
        }
    }
    unsafe extern "C" fn abort(_: *mut AnvilPlugin) {}
    let (guard, table) = fake_host();
    let mut with_groups = *table;
    with_groups.begin_group = Some(begin);
    with_groups.commit_group = Some(commit);
    with_groups.abort_group = Some(abort);
    with_groups.module = Some(fake_module);
    assert_eq!(load::<Quiet>(Box::leak(Box::new(with_groups))), ANVIL_OK);
    FAIL_COMMIT_OF.store(0, Ordering::Relaxed);
    (guard, Host::current().unwrap())
}

#[test]
fn a_hook_filled_on_another_thread_in_a_dropped_group_is_freed() {
    static MINE: FunctionHook<unsafe extern "C" fn(i32) -> i32> = FunctionHook::new();
    static THEIRS: FunctionHook<unsafe extern "C" fn(i32) -> i32> = FunctionHook::new();
    let (_guard, host) = host_with_groups_and_modules();
    let failed = host.group(|| -> crate::Result<()> {
        unsafe { host.hook(&MINE, 1, fake_original) }?;
        // A thread the body started (or a panel click) requests on the same host.
        std::thread::spawn(move || unsafe { host.hook(&THEIRS, 1, fake_original) }.map(|_| ()))
            .join()
            .unwrap()?;
        Err(crate::Error::new(
            ErrorCode::InvalidArgument,
            "the body failed",
        ))
    });
    assert!(failed.is_err());
    assert!(!MINE.is_active() && !THEIRS.is_active());
    // Both take a new request.
    unsafe { host.hook(&THEIRS, 1, fake_original) }.unwrap();
    assert!(THEIRS.is_active());
    THEIRS.remove().unwrap();
}

#[test]
fn a_modules_hook_is_not_part_of_the_plugins_group() {
    static PLUGIN: FunctionHook<unsafe extern "C" fn(i32) -> i32> = FunctionHook::new();
    static MODULE: FunctionHook<unsafe extern "C" fn(i32) -> i32> = FunctionHook::new();
    let (_guard, host) = host_with_groups_and_modules();
    let module = host.module("drill_all").unwrap();
    let failed = host.group(|| -> crate::Result<()> {
        unsafe { host.hook(&PLUGIN, 1, fake_original) }?;
        // The module's own change, enabled at once.
        unsafe { module.hook(&MODULE, 1, fake_original) }?;
        Err(crate::Error::new(
            ErrorCode::InvalidArgument,
            "the body failed",
        ))
    });
    assert!(failed.is_err());
    assert!(!PLUGIN.is_active() && MODULE.is_active());
    MODULE.remove().unwrap();
}

#[test]
fn a_modules_group_inside_the_plugins_keeps_the_plugins_record() {
    static BEFORE: FunctionHook<unsafe extern "C" fn(i32) -> i32> = FunctionHook::new();
    static MODULE: FunctionHook<unsafe extern "C" fn(i32) -> i32> = FunctionHook::new();
    static AFTER: FunctionHook<unsafe extern "C" fn(i32) -> i32> = FunctionHook::new();
    let (_guard, host) = host_with_groups_and_modules();
    let module = host.module("drill_all").unwrap();
    // The module's group commits, the plugin's fails: only the plugin's hooks are freed.
    FAIL_COMMIT_OF.store(host.raw_plugin() as usize, Ordering::Relaxed);
    let refused = host.group(|| -> crate::Result<()> {
        unsafe { host.hook(&BEFORE, 1, fake_original) }?;
        module.group(|| unsafe { module.hook(&MODULE, 1, fake_original) }.map(|_| ()))?;
        unsafe { host.hook(&AFTER, 1, fake_original) }?;
        Ok(())
    });
    assert_eq!(refused.unwrap_err().code(), ErrorCode::Conflict);
    assert!(!BEFORE.is_active() && !AFTER.is_active() && MODULE.is_active());
    MODULE.remove().unwrap();
    // The module's group fails inside the plugin's, which commits: only the module's hook is freed.
    FAIL_COMMIT_OF.store(module.raw_plugin() as usize, Ordering::Relaxed);
    let mut inner = None;
    host.group(|| -> crate::Result<()> {
        unsafe { host.hook(&BEFORE, 1, fake_original) }?;
        inner =
            Some(module.group(|| unsafe { module.hook(&MODULE, 1, fake_original) }.map(|_| ())));
        unsafe { host.hook(&AFTER, 1, fake_original) }?;
        Ok(())
    })
    .unwrap();
    assert_eq!(inner.unwrap().unwrap_err().code(), ErrorCode::Conflict);
    assert!(BEFORE.is_active() && AFTER.is_active() && !MODULE.is_active());
    BEFORE.remove().unwrap();
    AFTER.remove().unwrap();
}

#[test]
fn a_subscription_ends_once_and_only_itself() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let names = || {
        with(|r| {
            r.subscriptions
                .iter()
                .map(|s| s.0.clone())
                .collect::<Vec<_>>()
        })
    };
    host.subscribe(game::DAY, |_| {}).unwrap();
    let day = host.subscription(game::DAY, |_| {}).unwrap();
    let raw = host.subscription_raw("x.y", |_, _| {}).unwrap();
    assert_eq!(names(), ["anvil-game.day", "anvil-game.day", "x.y"]);
    let kept = with(|r| r.subscriptions[0].clone());
    day.end().unwrap();
    assert_eq!(with(|r| r.subscriptions[0].clone()), kept);
    assert_eq!(names(), ["anvil-game.day", "x.y"]);
    assert_eq!(day.end().unwrap_err().code(), ErrorCode::NotFound);
    raw.end().unwrap();
    assert_eq!(names(), ["anvil-game.day"]);
    // Dropping the handle ends nothing.
    drop(host.subscription(game::DAY, |_| {}).unwrap());
    assert_eq!(names(), ["anvil-game.day", "anvil-game.day"]);

    // An Anvil before 1.29.0: subscribing works, ending does not.
    let mut older = *table;
    older.size = std::mem::offset_of!(AnvilHost, unsubscribe) as u32;
    let older: &'static AnvilHost = Box::leak(Box::new(older));
    assert_eq!(load::<Quiet>(older), ANVIL_OK);
    let host = Host::current().unwrap();
    let day = host.subscription(game::DAY, |_| {}).unwrap();
    assert_eq!(day.end().unwrap_err().code(), ErrorCode::Unsupported);
    assert_eq!(names().len(), 3);
}

#[test]
fn an_event_reads_only_the_size_its_publisher_knows() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let seen = std::sync::Arc::new(Mutex::new(Vec::new()));
    let sink = seen.clone();
    host.subscribe(game::SESSION, move |session: &game::Session| {
        sink.lock().unwrap().push(*session)
    })
    .unwrap();
    let (name, callback, context) = with(|r| r.subscriptions[0].clone());
    assert_eq!(name, "anvil-game.session");
    let callback: unsafe extern "C" fn(*const c_char, *const c_void, *mut c_void) =
        unsafe { std::mem::transmute(callback) };
    // An older publisher that knows only size and change; ironman is set behind it.
    let raw = AnvilGameSession {
        size: 8,
        change: ANVIL_GAME_SESSION_STARTED as u32,
        ironman: 1,
        multiplayer: 1,
        number: 7,
    };
    unsafe {
        callback(
            c"anvil-game.session".as_ptr(),
            ptr::from_ref(&raw).cast(),
            context as *mut c_void,
        )
    };
    let raw = AnvilGameSession {
        size: 24,
        change: ANVIL_GAME_SESSION_ENDED as u32,
        ironman: 1,
        multiplayer: 0,
        number: 2,
    };
    unsafe {
        callback(
            c"anvil-game.session".as_ptr(),
            ptr::from_ref(&raw).cast(),
            context as *mut c_void,
        )
    };
    assert_eq!(
        *seen.lock().unwrap(),
        [
            game::Session {
                change: game::SessionChange::Started,
                ironman: false,
                multiplayer: false,
                number: 0
            },
            game::Session {
                change: game::SessionChange::Ended,
                ironman: true,
                multiplayer: false,
                number: 2
            },
        ]
    );
}

#[test]
fn panel_rows_reach_the_overlay_and_a_panicking_click_is_logged_once() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let panels = panel::Panels::get(&host).unwrap();
    assert_eq!(panels.language(), "en"); // no language() in this table
    let p = panels.create("Test").unwrap();
    p.set_rows(&[
        panel::Row::value("Treasury", "12.5"),
        panel::Row::Separator,
        panel::Row::button("Ref\0resh", 3),
        panel::Row::text("plain"),
        panel::Row::swatch(0xE0B000, "Holy site"),
    ])
    .unwrap();
    assert_eq!(
        with(|r| r.rows.clone()),
        [
            "1:Treasury=12.5:0",
            "3::0",
            "2:Refresh:3",
            "1:plain:0",
            "4:#E0B000 Holy site:0"
        ]
    );
    p.on_click(|id| assert!(id != 3, "button {id}")).unwrap();
    let (click, context) = with(|r| r.clicks[0]);
    let click: unsafe extern "C" fn(*mut c_void, u64) = unsafe { std::mem::transmute(click) };
    for id in [1, 3, 3] {
        unsafe { click(context as *mut c_void, id) };
    }
    let log = logged();
    assert_eq!(log.len(), 1, "{log:?}");
    assert!(
        log[0].starts_with("panel click handler: the callback panicked (button 3 at "),
        "{log:?}"
    );
}

#[test]
fn panel_events_and_the_1_29_rows_reach_the_overlay() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let panels = panel::Panels::get(&host).unwrap();
    assert!(panels.has_events());
    assert!(panels.supports(panel::CAN_HEADING) && !panels.supports(panel::CAN_INDENT));
    let p = panels.create("Test").unwrap();
    p.set_rows(&[
        panel::Row::heading("Flags", true, 7),
        panel::Row::Indent(1),
        panel::Row::checkbox("Only new", false, 8),
        panel::Row::header(&["Name", "ms", "calls"]),
        panel::Row::columns(&["on_action", "1.5"]),
        panel::Row::Indent(0),
        panel::Row::Heading {
            label: "Lists",
            value: Some("3"),
            open: false,
            id: 9,
        },
        panel::Row::columns(&[]),
    ])
    .unwrap();
    assert_eq!(
        with(|r| r.rows.clone()),
        [
            "5:Flags:7:1",
            "1>6:Only new:8:0",
            "1>7:Name|ms|calls:1",
            "1>7:on_action|1.5:0",
            "5:Lists=3:9:0",
            "7:|:0"
        ]
    );
    p.set_refresh(Some(std::time::Duration::from_secs(1)))
        .unwrap();
    p.set_refresh(None).unwrap();
    assert_eq!(
        p.set_refresh(Some(std::time::Duration::from_millis(5)))
            .unwrap_err()
            .code(),
        ErrorCode::InvalidArgument
    );
    assert_eq!(with(|r| r.refresh.clone()), [1000, 0, 5]);

    static HEARD: Mutex<Vec<panel::PanelEvent>> = Mutex::new(Vec::new());
    p.on_event(|event| {
        assert!(event != panel::PanelEvent::Refresh, "refresh");
        HEARD.lock().unwrap().push(event);
    })
    .unwrap();
    let (handler, context) = with(|r| r.panel_events[0]);
    let handler: unsafe extern "C" fn(*mut c_void, *const AnvilPanelEvent) =
        unsafe { std::mem::transmute(handler) };
    let event = |kind: AnvilPanelEventKind, id: u64, state: u32| AnvilPanelEvent {
        size: std::mem::size_of::<AnvilPanelEvent>() as u32,
        kind: kind as u32,
        panel: p.as_raw(),
        id,
        state,
        reserved: 0,
    };
    for e in [
        event(ANVIL_PANEL_EVENT_SHOWN, 0, 0),
        event(ANVIL_PANEL_EVENT_CHANGED, 7, 0),
        event(ANVIL_PANEL_EVENT_REFRESH, 0, 0),
        event(ANVIL_PANEL_EVENT_REFRESH, 0, 0),
        event(99, 0, 0),
        event(ANVIL_PANEL_EVENT_HIDDEN, 0, 0),
    ] {
        unsafe { handler(context as *mut c_void, &e) };
    }
    assert_eq!(
        *HEARD.lock().unwrap(),
        [
            panel::PanelEvent::Shown,
            panel::PanelEvent::Changed {
                id: 7,
                state: false
            },
            panel::PanelEvent::Other(99),
            panel::PanelEvent::Hidden
        ]
    );
    let log = logged();
    assert_eq!(log.len(), 1, "{log:?}");
    assert!(
        log[0].starts_with("panel event handler: the callback panicked (refresh at "),
        "{log:?}"
    );
}

#[test]
fn world_version_says_whether_it_answers_inside_the_update() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    // An anvil-game before 1.29 has version 1 only.
    assert_eq!(world::World::get(&host).unwrap().version(), 1);
    WORLD_V2.store(true, Ordering::Relaxed);
    let w = world::World::get(&host).unwrap();
    assert_eq!(w.version(), 2);
    // The same table.
    let rus = Tag::new("RUS").unwrap();
    assert_eq!(w.country_provinces(rus).unwrap(), [295, 296, 310]);
}

#[test]
fn world_reads_grow_their_buffers_and_old_services_answer_unsupported() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let w = world::World::get(&host).unwrap();
    NAME_CALLS.store(0, Ordering::Relaxed);
    assert_eq!(w.province_name(295).unwrap(), "Moskva");
    assert_eq!(w.province_name(1).unwrap_err().code(), ErrorCode::NotFound);
    let rus = Tag::new("RUS").unwrap();
    assert_eq!(w.country_provinces(rus).unwrap(), [295, 296, 310]);
    let country = w.country(rus).unwrap();
    assert_eq!(country.capital, Some(295));
    assert_eq!(country.treasury, Some(world::Milli(123_450)));
    assert_eq!(country.stability, None);
    // war_ids is in the table's size but not set; the 1.15 calls are past it.
    assert_eq!(w.war_ids().unwrap_err().code(), ErrorCode::Unsupported);
    assert_eq!(w.countries().unwrap_err().code(), ErrorCode::Unsupported);
    assert_eq!(
        w.localised("prestige").unwrap_err().code(),
        ErrorCode::Unsupported
    );
    assert_eq!(
        w.selected_units().unwrap_err().code(),
        ErrorCode::Unsupported
    );
    assert!(game::Game::get(&host).is_none());
}

#[test]
fn world_reads_rulers_flags_and_variable_names() {
    let (_guard, table) = fake_host();
    FULL_WORLD.store(true, Ordering::Relaxed);
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let w = world::World::get(&host).unwrap();
    let rus = Tag::new("RUS").unwrap();
    let ruler = w.monarch(rus, world::MonarchKind::Ruler).unwrap();
    assert_eq!(ruler.kind, world::MonarchKind::Ruler);
    assert_eq!((ruler.adm, ruler.dip, ruler.mil), (6, 4, 5));
    assert!(ruler.female && !ruler.regency);
    assert_eq!(ruler.birth.to_string(), "1672.6.9");
    assert_eq!(ruler.leader, None);
    assert_eq!(
        w.monarch(rus, world::MonarchKind::Heir).unwrap_err().code(),
        ErrorCode::NotFound
    );
    let flags = w.global_flags().unwrap();
    assert_eq!(flags.len(), 1);
    assert_eq!(flags[0].id, world::FlagId(2));
    assert_eq!(flags[0].date.to_string(), "1700.8.19");
    assert_eq!(
        w.country_variable_names(rus).unwrap(),
        ["treasury_plan", "war_goal"]
    );
    let timed = w.country_timed_modifiers(rus).unwrap();
    assert_eq!(timed.len(), 2);
    assert_eq!(timed[0].key, "obstacle_shipbuilding");
    assert!(timed[0].hidden && !timed[0].ruler);
    assert_eq!(timed[0].start.unwrap().to_string(), "1715.1.1");
    assert_eq!(timed[0].end.unwrap().to_string(), "1725.1.1");
    assert_eq!(timed[1].key, "tsars_reforms");
    assert!(
        timed[1].ruler && !timed[1].hidden && timed[1].start.is_none() && timed[1].end.is_none()
    );
    assert_eq!(w.province_view().unwrap(), 295);
    assert_eq!(w.selected_province().unwrap(), 1);
    assert_eq!(
        (
            w.province_at(226, 9).unwrap(),
            w.province_at(-5, 9).unwrap()
        ),
        (226, 0)
    );
    let unit = w.unit_at(100, 9).unwrap();
    assert_eq!(
        (unit.id, unit.country.unwrap().as_str(), unit.kind),
        (7, "RUS", world::UnitKind::Navy)
    );
    assert_eq!(w.unit_at(5, 9).unwrap_err().code(), ErrorCode::NotFound);
    use world::ExplorationList::{Coast, Sea};
    assert_eq!(w.exploration_regions(&unit, Coast).unwrap(), vec![12, 4]);
    assert_eq!(w.exploration_regions(&unit, Sea).unwrap(), vec![30]);
    let army = world::UnitRef {
        kind: world::UnitKind::Army,
        ..unit
    };
    assert_eq!(
        w.exploration_regions(&army, Sea).unwrap_err().code(),
        ErrorCode::InvalidArgument
    );
    assert_eq!(
        (w.region_name(12).unwrap(), w.region_key(12).unwrap()),
        ("Östersjön".to_owned(), "baltic_sea_region".to_owned())
    );
    assert_eq!(w.region_name(13).unwrap_err().code(), ErrorCode::NotFound);
    assert_eq!(
        w.province_triggered_modifiers(1).unwrap(),
        ["pr_mughal_tomb", "center_of_trade_modifier"]
    );
    assert!(w.province_triggered_modifiers(2).unwrap().is_empty());
    assert_eq!(
        (
            w.province_religion(1).unwrap(),
            w.province_culture(1).unwrap(),
            w.province_trade_goods(1).unwrap()
        ),
        (
            "orthodox".to_owned(),
            "russian".to_owned(),
            "grain".to_owned()
        )
    );
    assert_eq!(
        w.province_religion(2).unwrap_err().code(),
        ErrorCode::NotFound
    );
    let rus = Tag::new("RUS").unwrap();
    assert_eq!(
        (
            w.country_religion(rus).unwrap(),
            w.country_culture(rus).unwrap()
        ),
        ("orthodox".to_owned(), "russian".to_owned())
    );
    assert_eq!(
        (
            w.province_religion_group(1).unwrap(),
            w.province_culture_group(1).unwrap(),
            w.country_religion_group(rus).unwrap(),
            w.country_culture_group(rus).unwrap()
        ),
        (
            "christian".to_owned(),
            "east_slavic".to_owned(),
            "christian".to_owned(),
            "east_slavic".to_owned()
        )
    );
    assert_eq!(
        (
            w.province_area(1).unwrap(),
            w.province_region(1).unwrap(),
            w.province_superregion(1).unwrap(),
            w.province_continent(1).unwrap()
        ),
        (
            "moskva_area".to_owned(),
            "russia_region".to_owned(),
            "eastern_europe_superregion".to_owned(),
            "europe".to_owned()
        )
    );
    assert_eq!(w.province_trade_node(1).unwrap(), "novgorod");
    assert_eq!(
        w.country_culture(Tag::new("TUR").unwrap())
            .unwrap_err()
            .code(),
        ErrorCode::NotFound
    );
    assert_eq!(
        w.province_timed_modifiers(295).unwrap_err().code(),
        ErrorCode::Unsupported
    );
    // Set in the table's size but not filled in: Unsupported, like an older anvil-game.
    assert_eq!(w.flag_id("x").unwrap_err().code(), ErrorCode::Unsupported);
    FULL_WORLD.store(false, Ordering::Relaxed);
}

#[test]
fn world_reads_diplomacy() {
    let (_guard, table) = fake_host();
    FULL_WORLD.store(true, Ordering::Relaxed);
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let w = world::World::get(&host).unwrap();
    let rus = Tag::new("RUS").unwrap();
    let tur = Tag::new("TUR").unwrap();
    assert_eq!(w.countries().unwrap(), [rus, tur]);
    assert_eq!(w.countries_on_map().unwrap(), [rus]);
    assert_eq!(w.country_name(rus).unwrap(), "Русь");
    assert_eq!(w.country_adjective(rus).unwrap(), "Russian");
    assert_eq!(w.country_name(tur).unwrap_err().code(), ErrorCode::NotFound);
    assert_eq!(w.localised("prestige").unwrap(), "Prestige");
    assert_eq!(
        w.localised("NO_SUCH_KEY").unwrap_err().code(),
        ErrorCode::NotFound
    );
    // A NUL inside the key is dropped, so this asks for "".
    assert_eq!(
        w.localised("\0").unwrap_err().code(),
        ErrorCode::InvalidArgument
    );
    let alliances = w
        .country_relations(rus, world::RelationKind::Alliance)
        .unwrap();
    assert_eq!(alliances.len(), 1);
    assert_eq!(
        (alliances[0].first, alliances[0].second),
        (Some(rus), Some(tur))
    );
    assert_eq!(alliances[0].start.unwrap().to_string(), "1700.1.1");
    assert!(alliances[0].end.is_none());
    assert!(w
        .country_relations(rus, world::RelationKind::Warning)
        .unwrap()
        .is_empty());
    assert_eq!(
        w.country_relations(tur, world::RelationKind::Alliance)
            .unwrap_err()
            .code(),
        ErrorCode::NotFound
    );
    let status = w.diplomacy_status(rus, tur).unwrap();
    assert_eq!(
        status,
        world::DiplomacyStatus {
            opinion: -108,
            timed_sum: -399,
            trust: 99,
            favors: world::Milli(37590),
            truce: true
        }
    );
    assert_eq!(
        w.diplomacy_status(rus, rus).unwrap_err().code(),
        ErrorCode::InvalidArgument
    );
    assert_eq!(w.country_overlord(tur).unwrap(), rus);
    assert_eq!(
        w.country_overlord(rus).unwrap_err().code(),
        ErrorCode::NotFound
    );
    assert_eq!(w.country_subjects(rus).unwrap(), [tur]);
    assert_eq!(
        w.player_tags().unwrap(),
        world::PlayerTags {
            tag: Some(rus),
            own: Tag::new("O00"),
            observed: Some(rus),
            observer: true
        }
    );
    // In the table's size but not filled in: Unsupported.
    assert_eq!(
        w.subject_type(rus, tur).unwrap_err().code(),
        ErrorCode::Unsupported
    );
    assert_eq!(
        w.country_rivals(rus).unwrap_err().code(),
        ErrorCode::Unsupported
    );
    FULL_WORLD.store(false, Ordering::Relaxed);
}

#[test]
fn world_reads_pending_events_and_statistics() {
    let (_guard, table) = fake_host();
    FULL_WORLD.store(true, Ordering::Relaxed);
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let w = world::World::get(&host).unwrap();
    let tur = Tag::new("TUR").unwrap();
    assert_eq!(w.pending_events(None).unwrap(), [5, 8]);
    assert_eq!(w.pending_events(Some(tur)).unwrap(), [7]);
    assert_eq!(
        w.pending_events(Tag::new("SWE")).unwrap_err().code(),
        ErrorCode::NotFound
    );
    let e = w.pending_event(7).unwrap();
    assert_eq!(e.pending_id, 7);
    assert_eq!(e.country, Some(tur));
    assert_eq!(e.province, Some(151));
    assert_eq!(e.options, 2);
    assert!(e.hidden);
    assert_eq!(e.auto_select.to_string(), "1719.7.17");
    assert_eq!(w.pending_event(8).unwrap_err().code(), ErrorCode::NotFound);
    assert_eq!(w.pending_event_key(7).unwrap(), "flavor_tur.203");
    // In the table's size but not filled in: Unsupported.
    assert_eq!(
        w.pending_event_title(7).unwrap_err().code(),
        ErrorCode::Unsupported
    );
    let rus = Tag::new("RUS").unwrap();
    let income = w
        .country_statistics(rus, world::StatisticKind::Income)
        .unwrap();
    assert_eq!(
        income,
        [
            world::StatisticPoint {
                year: 1717,
                value: 0
            },
            world::StatisticPoint {
                year: 1718,
                value: 1584
            }
        ]
    );
    assert_eq!(
        w.country_statistics(rus, world::StatisticKind::Score)
            .unwrap_err()
            .code(),
        ErrorCode::NotFound
    );
    FULL_WORLD.store(false, Ordering::Relaxed);

    let change = AnvilGamePendingChange {
        size: std::mem::size_of::<AnvilGamePendingChange>() as u32,
        change: ANVIL_GAME_PENDING_REMOVED as u32,
        pending_id: 5,
        country: rus.to_raw(),
        session: 3,
    };
    let read = unsafe { game::PendingChange::read(ptr::from_ref(&change).cast()) }.unwrap();
    assert_eq!(read.change, game::PendingChangeKind::Removed);
    assert_eq!(
        (read.pending_id, read.country, read.session),
        (5, Some(rus), 3)
    );

    let owner = crate::sys::AnvilGameProvinceOwnerChange {
        size: std::mem::size_of::<crate::sys::AnvilGameProvinceOwnerChange>() as u32,
        province: 295,
        owner: rus.to_raw(),
        previous: AnvilGameTag { text: [0; 4] },
        session: 3,
    };
    let read = unsafe { game::ProvinceOwnerChange::read(ptr::from_ref(&owner).cast()) }.unwrap();
    assert_eq!(
        read,
        game::ProvinceOwnerChange {
            province: 295,
            owner: Some(rus),
            previous: None,
            session: 3,
        }
    );

    let name = c"autosave";
    let mut save: crate::sys::AnvilGameSave = unsafe { std::mem::zeroed() };
    save.size = std::mem::size_of::<crate::sys::AnvilGameSave>() as u32;
    save.status = 2;
    save.flags = game::SAVE_AUTOSAVE | game::SAVE_COMPRESSED;
    save.name = name.as_ptr();
    save.date.size = std::mem::size_of::<crate::sys::AnvilGameDate>() as u32;
    save.date.year = 1720;
    save.date.month = 1;
    save.date.day = 1;
    save.date.session = 3;
    let read = unsafe { game::Save::read(ptr::from_ref(&save).cast()) }.unwrap();
    assert!(!read.written() && (read.flags & game::SAVE_AUTOSAVE) != 0);
    assert_eq!(
        (
            read.status,
            read.name.as_str(),
            read.date.map(|d| d.to_string())
        ),
        (2, "autosave", Some("1720.1.1".to_owned()))
    );
    // Outside a session the date is all 0.
    save.date = unsafe { std::mem::zeroed() };
    save.status = 0;
    let read = unsafe { game::Save::read(ptr::from_ref(&save).cast()) }.unwrap();
    assert!(read.written() && read.date.is_none());

    let file = c"save games/mp_Russia1719_03_17.eu4";
    let load = crate::sys::AnvilGameLoad {
        size: std::mem::size_of::<crate::sys::AnvilGameLoad>() as u32,
        loaded: 1,
        name: file.as_ptr(),
    };
    let read = unsafe { game::Load::read(ptr::from_ref(&load).cast()) }.unwrap();
    assert_eq!(
        read,
        game::Load {
            loaded: true,
            name: "save games/mp_Russia1719_03_17.eu4".to_owned(),
        }
    );

    let peace = crate::sys::AnvilGamePeace {
        size: std::mem::size_of::<crate::sys::AnvilGamePeace>() as u32,
        flags: crate::sys::ANVIL_GAME_PEACE_DEMAND,
        war: 0x1234,
        giver: Tag::new("TUR").unwrap().to_raw(),
        taker: rus.to_raw(),
        terms: 2,
        reserved: 0,
        session: 3,
    };
    let read = unsafe { game::Peace::read(ptr::from_ref(&peace).cast()) }.unwrap();
    assert_eq!(
        read,
        game::Peace {
            demand: true,
            war: Some(0x1234),
            giver: Tag::new("TUR"),
            taker: Some(rus),
            terms: 2,
            session: 3,
        }
    );
    assert!(!read.white());
}

#[test]
fn input_binds_and_delivers_presses_through_its_adapter() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let i = input::Input::get(&host).unwrap();
    static PRESSES: Mutex<Vec<input::Press>> = Mutex::new(Vec::new());
    let flags = input::BindFlags {
        consume: true,
        repeat: false,
    };
    let binding = i
        .bind(crate::Key(0x24B), flags, |press| {
            PRESSES.lock().unwrap().push(press)
        })
        .unwrap();
    assert_eq!(binding.as_raw() as usize, 0x99);
    assert_eq!(
        i.bind(crate::Key(0x77), flags, |_| {}).unwrap_err().code(),
        ErrorCode::Conflict
    );
    let (inert, conflict) = i.bind_or_inert(crate::Key(0x77), flags, |_| {}).unwrap();
    assert_eq!(inert.as_raw() as usize, 0x98);
    assert_eq!(conflict.unwrap().code(), ErrorCode::Conflict);
    let (held, conflict) = i.bind_or_inert(crate::Key(0x24C), flags, |_| {}).unwrap();
    assert_eq!(held.as_raw() as usize, 0x99);
    assert!(conflict.is_none());
    let (code, raw_flags, handler, context) = with(|r| r.bindings[0]);
    assert_eq!((code, raw_flags), (0x24B, ANVIL_INPUT_CONSUME));
    let handler: unsafe extern "C" fn(*mut c_void, *const AnvilInputEvent) =
        unsafe { std::mem::transmute(handler) };
    let event = AnvilInputEvent {
        size: std::mem::size_of::<AnvilInputEvent>() as u32,
        flags: ANVIL_INPUT_EVENT_REPEAT,
        code: 0x24B,
        x: 10,
        y: 20,
        frame: 7,
    };
    unsafe { handler(context as *mut c_void, &event) };
    let presses = PRESSES.lock().unwrap().clone();
    assert_eq!(
        presses,
        [input::Press {
            code: crate::Key(0x24B),
            repeat: true,
            x: 10,
            y: 20,
            frame: 7
        }]
    );
    assert!(i.held(crate::Key(0x241)) && !i.held(crate::Key(0x242)));
    // state, set_code and unbind are past nothing but unset: Unsupported.
    assert!(i.state().is_none());
    assert_eq!(binding.unbind().unwrap_err().code(), ErrorCode::Unsupported);
}

#[test]
fn commands_post_for_this_plugin_with_the_units_as_given() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let c = commands::Commands::get(&host).unwrap();
    let rus = Tag::new("RUS");
    let army = world::UnitRef {
        id: 0x36,
        country: rus,
        kind: world::UnitKind::Army,
    };
    let navy = world::UnitRef {
        id: 0x37,
        country: rus,
        kind: world::UnitKind::Navy,
    };
    assert_eq!(
        c.drill(&[army, army], true).unwrap(),
        commands::Posted {
            posted: 1,
            skipped: 1,
            refused: 0
        }
    );
    assert_eq!(c.split(&navy).unwrap().posted, 1);
    assert_eq!(c.version(), 3);
    assert_eq!(c.choose_event_option(41, 2).unwrap().posted, 1);
    assert_eq!(c.set_speed(5).unwrap().posted, 2);
    assert_eq!(
        c.explore(&[army], commands::Explore::Land).unwrap().posted,
        1
    );
    assert_eq!(c.move_to(&[army, navy], 1300, true).unwrap().posted, 2);
    assert!(c.supports(commands::CAN_EXPLORE_SEA) && c.supports(commands::CAN_EXPLORE_COAST));
    assert_eq!(
        c.explore(&[navy], commands::Explore::Sea(82))
            .unwrap()
            .posted,
        1
    );
    assert_eq!(
        c.explore(&[navy], commands::Explore::Coast(85))
            .unwrap()
            .posted,
        1
    );
    assert_eq!(c.siege_area(&[army], 151).unwrap().posted, 1);
    assert_eq!(c.suppress_area(&[army], 151).unwrap().posted, 1);
    assert_eq!(c.merge(&[]).unwrap_err().code(), ErrorCode::InvalidArgument);
    assert_eq!(
        with(|r| r.commands.clone()),
        [
            "5e1f 1 1 36/RUS/0 36/RUS/0",
            "5e1f 3 0 37/RUS/1",
            "5e1f event 41 2 size 48",
            "5e1f speed 5 size 48",
            "5e1f 6 0 explore 1 province 0 region 0 units 1 size 48",
            "5e1f 7 2 explore 0 province 1300 region 0 units 2 size 48",
            "5e1f 6 0 explore 2 province 0 region 82 units 1 size 48",
            "5e1f 6 0 explore 3 province 0 region 85 units 1 size 48",
            "5e1f 8 0 explore 0 province 151 region 0 units 1 size 48",
            "5e1f 9 0 explore 0 province 151 region 0 units 1 size 48"
        ]
    );
    assert_eq!(commands::MAX_UNITS, 64);
    assert_eq!(
        ErrorCode::from_result(ANVIL_ERROR_LIMIT),
        Some(ErrorCode::Limit)
    );
    assert_eq!(ErrorCode::Suspended.result(), ANVIL_ERROR_SUSPENDED);
}

#[test]
fn map_modes_register_paint_and_cut_tooltips_at_a_whole_character() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let modes = map::MapModes::get(&host).unwrap();
    let info = map::ModeInfo {
        tab: map::Tab::Trade,
        description: Some("Yours"),
        ..map::ModeInfo::new("p.cores", "Cores")
    };
    let mode = modes
        .register_with_tooltip(&info, |_, province| match province {
            1 => Some("Krak\u{f3}w \u{17c}\nline".to_string()),
            2 => panic!("province 2"),
            _ => None,
        })
        .unwrap();
    assert_eq!(with(|r| r.map_infos.clone()), ["3:p.cores:Cores:Yours:"]);
    modes
        .register(&map::ModeInfo::new("p.plain", "Plain"))
        .unwrap();
    assert_eq!(
        with(|r| (r.map_infos[1].clone(), r.describes.len())),
        ("0:p.plain:Plain::".to_string(), 1)
    );
    assert_eq!(
        modes
            .register(&map::ModeInfo::new("p.taken", "X"))
            .unwrap_err()
            .code(),
        ErrorCode::AlreadyExists
    );

    modes
        .set_colors(mode, &[map::NO_COLOR, map::rgb(1, 2, 3)])
        .unwrap();
    assert_eq!(with(|r| r.colors.clone()), [0xFF00_0000, 0x0001_0203]);
    assert_eq!(
        (modes.mode_id(80), modes.mode_id(1)),
        (Some("p.cores"), None)
    );
    assert_eq!(
        (modes.shown(), modes.id(mode)),
        (Some(mode), Some("p.cores"))
    );
    let shows = MAP_SHOWS.load(Ordering::Relaxed);
    modes.show(mode).unwrap();
    assert_eq!(MAP_SHOWS.load(Ordering::Relaxed), shows + 1);
    modes
        .set_legend(mode, &[(map::rgb(224, 176, 0), "Holy site"), (1, "N\0ul")])
        .unwrap();
    assert_eq!(
        with(|r| r.legend.clone()),
        ["#E0B000 Holy site", "#000001 Nul"]
    );
    assert_eq!(map::LEGEND_MAX, 32);

    let (describe, context) = with(|r| r.describes[0]);
    let describe: unsafe extern "C" fn(
        *mut c_void,
        *const AnvilMapMode,
        i32,
        *mut c_char,
        usize,
    ) -> usize = unsafe { std::mem::transmute(describe) };
    let context = context as *mut c_void;
    // "Kraków " is 8 bytes and "ż" 2 more: 9 fit, so the cut is before "ż".
    let mut buffer = [0x55 as c_char; 10];
    assert_eq!(
        unsafe { describe(context, mode.as_raw(), 1, buffer.as_mut_ptr(), 10) },
        8
    );
    assert_eq!(text(buffer.as_ptr()), "Krak\u{f3}w ");
    let mut wide = [0 as c_char; 64];
    assert_eq!(
        unsafe { describe(context, mode.as_raw(), 1, wide.as_mut_ptr(), 64) },
        15
    );
    assert_eq!(
        unsafe { describe(context, mode.as_raw(), 3, wide.as_mut_ptr(), 64) },
        0
    );
    for _ in 0..2 {
        assert_eq!(
            unsafe { describe(context, mode.as_raw(), 2, wide.as_mut_ptr(), 64) },
            0
        );
    }
    let log = logged();
    assert_eq!(log.len(), 1, "{log:?}");
    assert!(
        log[0].starts_with("map mode tooltip: the callback panicked (province 2 at "),
        "{log:?}"
    );

    let change = AnvilMapModeChange {
        size: std::mem::size_of::<AnvilMapModeChange>() as u32,
        reserved: 0,
        mode: MAP_MODE,
        id: c"p.cores".as_ptr(),
    };
    let read = unsafe { map::ModeChange::read(ptr::from_ref(&change).cast()) }.unwrap();
    assert_eq!((read.mode, read.id), (Some(mode), Some("p.cores")));
    let old = AnvilMapModeChange { size: 8, ..change };
    let read = unsafe { map::ModeChange::read(ptr::from_ref(&old).cast()) }.unwrap();
    assert_eq!((read.mode, read.id), (None, None));
}

#[test]
fn milli_tags_and_errors_read_as_people_write_them() {
    assert_eq!(world::Milli(4500).to_string(), "4.5");
    assert_eq!(world::Milli(-12000).to_string(), "-12");
    assert_eq!(world::Milli(125).to_string(), "0.125");
    assert_eq!(world::Milli(-1).to_string(), "-0.001");
    assert_eq!(
        Tag::new("RUS").map(|t| t.to_string()).as_deref(),
        Some("RUS")
    );
    assert!(Tag::new("RU").is_none() && Tag::new("RUSS").is_none() && Tag::new("R-S").is_none());
    assert_eq!(Tag::from_raw(&AnvilGameTag { text: [0; 4] }), None);
    let error = crate::Error::new(ErrorCode::Conflict, "hook_function symbol 0");
    assert_eq!(
        error.to_string(),
        "hook_function symbol 0: conflict with another change"
    );
    assert_eq!(ErrorCode::from_result(ANVIL_OK), None);
    assert_eq!(ErrorCode::from_result(42), Some(ErrorCode::Other(42)));
    assert_eq!(ErrorCode::Other(0).result(), ANVIL_ERROR_INTERNAL);
}

#[test]
fn event_and_service_names_are_the_headers() {
    let pairs: [(&CStr, &[u8]); 14] = [
        (crate::PLUGINS_LOADED.name(), ANVIL_EVENT_PLUGINS_LOADED),
        (crate::SUSPENDED.name(), ANVIL_EVENT_SUSPENDED),
        (crate::RESUMED.name(), ANVIL_EVENT_RESUMED),
        (game::SESSION.name(), ANVIL_GAME_EVENT_SESSION),
        (game::WAR.name(), ANVIL_GAME_EVENT_WAR),
        (game::SERVICE, ANVIL_GAME_SERVICE),
        (world::SERVICE, ANVIL_GAME_WORLD_SERVICE),
        (commands::SERVICE, ANVIL_GAME_COMMANDS_SERVICE),
        (camera::SERVICE, ANVIL_GAME_CAMERA_SERVICE),
        (primitives::SERVICE, ANVIL_GAME_PRIMITIVES_SERVICE),
        (panel::SERVICE, ANVIL_PANEL_SERVICE),
        (input::SERVICE, ANVIL_INPUT_SERVICE),
        (crate::benchmark::SERVICE, ANVIL_BENCHMARK_SERVICE),
        (map::SERVICE, ANVIL_MAP_MODES_SERVICE),
    ];
    for (ours, header) in pairs {
        assert_eq!(ours.to_bytes_with_nul(), header);
    }
    for (ours, header) in [
        (game::READY.name(), ANVIL_GAME_EVENT_READY.as_slice()),
        (game::FRAME.name(), ANVIL_GAME_EVENT_FRAME),
        (game::MAIN_MENU.name(), ANVIL_GAME_EVENT_MAIN_MENU),
        (game::OOS.name(), ANVIL_GAME_EVENT_OOS),
        (game::DAY.name(), ANVIL_GAME_EVENT_DAY),
        (game::MONTH.name(), ANVIL_GAME_EVENT_MONTH),
        (game::YEAR.name(), ANVIL_GAME_EVENT_YEAR),
        (game::PLAYER.name(), ANVIL_GAME_EVENT_PLAYER),
        (game::PENDING_EVENT.name(), ANVIL_GAME_EVENT_PENDING),
        (
            game::PROVINCE_OWNER.name(),
            crate::sys::ANVIL_GAME_EVENT_PROVINCE_OWNER,
        ),
        (game::SAVE.name(), crate::sys::ANVIL_GAME_EVENT_SAVE),
        (game::LOAD.name(), crate::sys::ANVIL_GAME_EVENT_LOAD),
        (game::PEACE.name(), crate::sys::ANVIL_GAME_EVENT_PEACE),
        (
            game::IN_GAME_MENU.name(),
            crate::sys::ANVIL_GAME_EVENT_IN_GAME_MENU,
        ),
        (crate::benchmark::QUIT.name(), ANVIL_BENCHMARK_EVENT_QUIT),
        (map::SHOWN.name(), ANVIL_MAP_EVENT_SHOWN),
        (map::HIDDEN.name(), ANVIL_MAP_EVENT_HIDDEN),
    ] {
        assert_eq!(ours.to_bytes_with_nul(), header);
    }
}

#[test]
fn day_end_subscribes_with_the_plugin_and_passes_the_day() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let days = script::DayEnd::get(&host).unwrap();
    static SEEN: Mutex<Vec<script::Day>> = Mutex::new(Vec::new());
    SEEN.lock().unwrap().clear();
    days.subscribe(&host, |day| SEEN.lock().unwrap().push(*day))
        .unwrap();
    days.subscribe(&host, |day| {
        if day.new_year {
            panic!("a new year");
        }
    })
    .unwrap();
    assert_eq!(
        days.subscribe(&host, |_| {}).unwrap_err().code(),
        ErrorCode::WrongPhase
    );
    let subscribed = with(|r| r.day_ends.clone());
    assert_eq!(subscribed.len(), 2);
    assert_eq!(subscribed[0].0, SELF as usize);

    let call = |index: usize, raw: &AnvilScriptDay| {
        let (_, callback, context) = subscribed[index];
        let callback: unsafe extern "C" fn(*mut c_void, *const AnvilScriptDay) =
            unsafe { std::mem::transmute(callback) };
        unsafe { callback(context as *mut c_void, raw) };
    };
    let new_year = AnvilScriptDay {
        size: std::mem::size_of::<AnvilScriptDay>() as u32,
        flags: ANVIL_SCRIPT_DAY_NEW_MONTH | ANVIL_SCRIPT_DAY_NEW_YEAR,
        year: 1445,
        month: 1,
        day: 1,
    };
    call(0, &new_year);
    assert_eq!(
        *SEEN.lock().unwrap(),
        [script::Day {
            year: 1445,
            month: 1,
            day: 1,
            new_month: true,
            new_year: true
        }]
    );
    // A panic stays in the adapter and is logged once.
    call(1, &new_year);
    call(1, &new_year);
    let panics = logged()
        .iter()
        .filter(|l| l.starts_with("day end: the callback panicked"))
        .count();
    assert_eq!(panics, 1);
    let ordinary = AnvilScriptDay {
        flags: 0,
        day: 2,
        ..new_year
    };
    call(1, &ordinary);
    call(0, &ordinary);
    assert_eq!(
        SEEN.lock().unwrap()[1],
        script::Day {
            year: 1445,
            month: 1,
            day: 2,
            new_month: false,
            new_year: false
        }
    );
    // A day of a publisher that knows only `size` and `flags`: nothing past
    // them is read, the date is zero.
    let short = AnvilScriptDay {
        size: std::mem::offset_of!(AnvilScriptDay, year) as u32,
        ..new_year
    };
    call(0, &short);
    assert_eq!(
        *SEEN.lock().unwrap().last().unwrap(),
        script::Day {
            year: 0,
            month: 0,
            day: 0,
            new_month: true,
            new_year: true
        }
    );
}

#[test]
fn triggers_compile_once_evaluate_on_a_scope_and_release_when_dropped() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    assert_eq!(
        script::TRIGGERS_SERVICE.to_bytes_with_nul(),
        ANVIL_SCRIPT_TRIGGERS_SERVICE
    );
    let triggers = script::Triggers::get(&host).unwrap();
    let swe = Tag::new("SWE").unwrap();
    let rus = Tag::new("RUS").unwrap();
    {
        let ai = triggers
            .compile(&host, "is_ai = yes", Some("map_modes/ai.txt"))
            .unwrap();
        assert!(ai
            .evaluate(&host, script::TriggerScope::country(swe))
            .unwrap());
        assert!(!ai
            .evaluate(&host, script::TriggerScope::country(rus))
            .unwrap());
        assert!(ai
            .evaluate(&host, script::TriggerScope::province(295).with_root(swe))
            .unwrap());
        // The service's answer comes back as the error's code.
        assert_eq!(
            ai.evaluate(&host, script::TriggerScope::province(5000))
                .unwrap_err()
                .code(),
            ErrorCode::NotFound
        );
        let other = triggers
            .compile(&host, "owner = { is_core = ROOT }", None)
            .unwrap();
        assert!(!other
            .evaluate(&host, script::TriggerScope::province(295))
            .unwrap());
    }
    assert_eq!(
        triggers.compile(&host, "a }", None).unwrap_err().code(),
        ErrorCode::InvalidArgument
    );
    // A text or a source with a NUL never reaches the service.
    for (body, source) in [("a\0b", None), ("a = b", Some("x\0"))] {
        assert_eq!(
            triggers.compile(&host, body, source).unwrap_err().code(),
            ErrorCode::InvalidArgument
        );
    }
    let me = format!("{:#x}", SELF as usize);
    assert_eq!(
        with(|r| r.triggers.clone()),
        [
            format!("compile {me} map_modes/ai.txt: is_ai = yes"),
            format!("evaluate {me} is_ai = yes on 0/SWE/"),
            format!("evaluate {me} is_ai = yes on 0/RUS/"),
            format!("evaluate {me} is_ai = yes on 295//SWE"),
            format!("evaluate {me} is_ai = yes on 5000//"),
            format!("compile {me} -: owner = {{ is_core = ROOT }}"),
            format!("evaluate {me} owner = {{ is_core = ROOT }} on 295//"),
            format!("release {me} owner = {{ is_core = ROOT }}"),
            format!("release {me} is_ai = yes"),
            format!("compile {me} -: a }}"),
        ]
    );
}

#[test]
fn scripted_effects_run_passes_the_name_the_arguments_and_one_target() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    assert_eq!(
        script::SCRIPTED_EFFECTS_SERVICE.to_bytes_with_nul(),
        ANVIL_SCRIPT_SCRIPTED_EFFECTS_SERVICE
    );
    let scripted = script::ScriptedEffects::get(&host).unwrap();
    let province = script::Target::Province(295);
    scripted
        .run(
            &host,
            "hello_add_base_tax",
            &[("AMOUNT", "2"), ("WHO", "RUS")],
            province,
        )
        .unwrap();
    scripted
        .run(
            &host,
            "hello_new_year",
            &[],
            script::Target::Country(Tag::new("RUS").unwrap()),
        )
        .unwrap();
    // The service's answer comes back as the error's code.
    assert_eq!(
        scripted
            .run(&host, "missing", &[], province)
            .unwrap_err()
            .code(),
        ErrorCode::NotFound
    );
    // A text with a NUL never reaches the service.
    for (effect, arguments) in [
        ("a\0b", &[][..]),
        ("x", &[("A\0", "1")][..]),
        ("x", &[("A", "1\0")][..]),
    ] {
        assert_eq!(
            scripted
                .run(&host, effect, arguments, province)
                .unwrap_err()
                .code(),
            ErrorCode::InvalidArgument
        );
    }
    let argument = |name: &str, value: &str| (name.to_string(), value.to_string());
    assert_eq!(
        with(|r| r.runs.clone()),
        [
            ScriptedRun {
                plugin: SELF as usize,
                effect: "hello_add_base_tax".to_string(),
                arguments: vec![argument("AMOUNT", "2"), argument("WHO", "RUS")],
                province: 295,
                country: String::new(),
            },
            ScriptedRun {
                plugin: SELF as usize,
                effect: "hello_new_year".to_string(),
                arguments: Vec::new(),
                province: 0,
                country: "RUS".to_string(),
            },
        ]
    );
}

fn raw_call(key: &CStr, value: &CStr, province: i32, country: &[u8; 4]) -> AnvilScriptCall {
    AnvilScriptCall {
        size: std::mem::size_of::<AnvilScriptCall>() as u32,
        reserved: 0,
        key: key.as_ptr(),
        value: value.as_ptr(),
        scope: AnvilScriptScope {
            size: std::mem::size_of::<AnvilScriptScope>() as u32,
            province,
            country: country.map(|b| b as c_char),
        },
        members: ptr::null(),
        member_count: 0,
    }
}

#[test]
fn block_effects_need_version_2_and_get_the_members_in_the_files_order() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();

    // Version 1 of the service (an anvil-script before 1.29): no call is made.
    let old = script::Effects::get(&host).unwrap();
    assert_eq!(old.version(), 1);
    let refused = old
        .register_block(&host, "chisel_shape", |_| {})
        .unwrap_err();
    assert_eq!(refused.code(), ErrorCode::Unsupported);
    assert!(refused.to_string().contains("version 2"), "{refused}");
    assert_eq!(
        old.register_block_with_tooltip(&host, "chisel_shape", |_| {}, |_| None)
            .unwrap_err()
            .code(),
        ErrorCode::Unsupported
    );
    assert!(with(|r| r.effects.is_empty()));

    EFFECTS_V2.store(true, Ordering::Relaxed);
    let effects = script::Effects::get(&host).unwrap();
    assert_eq!(effects.version(), script::EFFECTS_VERSION_2);
    type Seen = (String, String, Vec<(String, String)>, Option<String>);
    static SEEN: Mutex<Vec<Seen>> = Mutex::new(Vec::new());
    static PLAIN: Mutex<Vec<String>> = Mutex::new(Vec::new());
    SEEN.lock().unwrap().clear();
    PLAIN.lock().unwrap().clear();
    effects
        .register_block_with_tooltip(
            &host,
            "chisel_shape",
            |call| {
                SEEN.lock().unwrap().push((
                    call.call.key.to_owned(),
                    call.call.value.clone().into_owned(),
                    call.members
                        .iter()
                        .map(|m| (m.name.clone().into_owned(), m.value.clone().into_owned()))
                        .collect(),
                    call.member("height").map(str::to_owned),
                ));
            },
            |call| Some(format!("{} member(s)", call.members.len())),
        )
        .unwrap();
    // A plain effect through version 2 is what it was: the flags stay 0.
    effects
        .register(&host, "chisel_plain", |call| {
            PLAIN.lock().unwrap().push(call.value.clone().into_owned());
        })
        .unwrap();
    assert_eq!(
        with(|r| r.effect_flags.clone()),
        [ANVIL_SCRIPT_EFFECT_BLOCK, 0]
    );
    let registered = with(|r| r.effects.clone());

    let execute = |index: usize, call: &AnvilScriptCall| {
        let (_, _, f, _, context) = registered[index].clone();
        let f: unsafe extern "C" fn(*mut c_void, *const AnvilScriptCall) =
            unsafe { std::mem::transmute(f) };
        unsafe { f(context as *mut c_void, call) };
    };

    // A block: the members in the file's order, a name twice, a value that is
    // missing; the call's value is empty.
    let members = [
        AnvilScriptMember {
            name: c"terrain".as_ptr(),
            value: c"mountains".as_ptr(),
        },
        AnvilScriptMember {
            name: c"height".as_ptr(),
            value: c"3".as_ptr(),
        },
        AnvilScriptMember {
            name: c"height".as_ptr(),
            value: c"4".as_ptr(),
        },
        AnvilScriptMember {
            name: c"note".as_ptr(),
            value: ptr::null(),
        },
    ];
    let block = AnvilScriptCall {
        members: members.as_ptr(),
        member_count: members.len() as u32,
        ..raw_call(c"chisel_shape", c"", 295, b"RUS\0")
    };
    execute(0, &block);
    let pair = |name: &str, value: &str| (name.to_owned(), value.to_owned());
    assert_eq!(
        *SEEN.lock().unwrap(),
        [(
            "chisel_shape".to_owned(),
            String::new(),
            vec![
                pair("terrain", "mountains"),
                pair("height", "3"),
                pair("height", "4"),
                pair("note", ""),
            ],
            Some("3".to_owned()),
        )]
    );

    // `key = value` on the same effect: no members.
    execute(0, &raw_call(c"chisel_shape", c"flat", 295, b"RUS\0"));
    assert_eq!(
        SEEN.lock().unwrap().last().unwrap(),
        &("chisel_shape".to_owned(), "flat".to_owned(), vec![], None)
    );

    // A call whose size ends before the members (an anvil-script that knows
    // none): they are not read.
    let short = AnvilScriptCall {
        size: std::mem::offset_of!(AnvilScriptCall, members) as u32,
        ..block
    };
    execute(0, &short);
    assert_eq!(SEEN.lock().unwrap().last().unwrap().2, vec![]);

    // The tooltip handler gets the members too.
    {
        let (_, _, _, f, context) = registered[0].clone();
        let f: unsafe extern "C" fn(*mut c_void, *const AnvilScriptCall, *mut c_char, u32) -> u32 =
            unsafe { std::mem::transmute(f) };
        let mut buffer = [0u8; 32];
        let whole = unsafe {
            f(
                context as *mut c_void,
                &block,
                buffer.as_mut_ptr().cast(),
                32,
            )
        };
        assert_eq!(whole, 11);
        assert_eq!(&buffer[..12], b"4 member(s)\0");
    }

    // The plain effect gets its value, whatever the call's members are.
    execute(1, &raw_call(c"chisel_plain", c"yes", 0, b"\0\0\0\0"));
    assert_eq!(*PLAIN.lock().unwrap(), ["yes".to_owned()]);
}

#[test]
fn effects_register_with_the_plugin_and_pass_the_call() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let effects = script::Effects::get(&host).unwrap();
    type Seen = (String, String, Option<i32>, Option<Tag>);
    static SEEN: Mutex<Vec<Seen>> = Mutex::new(Vec::new());
    SEEN.lock().unwrap().clear();
    effects
        .register_with_tooltip(
            &host,
            "chisel_set_terrain",
            |call| {
                SEEN.lock().unwrap().push((
                    call.key.to_owned(),
                    call.value.clone().into_owned(),
                    call.province,
                    call.country,
                ));
                if call.value == "boom" {
                    panic!("a bad value");
                }
            },
            |call| match call.value.as_ref() {
                "none" => None,
                "boom" => panic!("a bad tooltip"),
                value => Some(format!("Terrain becomes {value}\nignored")),
            },
        )
        .unwrap();
    effects
        .register(&host, "chisel_reset_terrain", |_| {})
        .unwrap();
    // A taken key, and a key the C API cannot carry (no call made).
    assert_eq!(
        effects
            .register(&host, "chisel_set_terrain", |_| {})
            .unwrap_err()
            .code(),
        ErrorCode::AlreadyExists
    );
    assert_eq!(
        effects
            .register(&host, "chisel\0x", |_| {})
            .unwrap_err()
            .code(),
        ErrorCode::InvalidArgument
    );

    let registered = with(|r| r.effects.clone());
    assert_eq!(registered.len(), 2);
    assert_eq!(registered[0].0, SELF as usize);
    assert_eq!(registered[0].1, "chisel_set_terrain");
    assert_ne!(registered[0].3, 0); // a describe callback
    assert_eq!(registered[1].1, "chisel_reset_terrain");
    assert_eq!(registered[1].3, 0); // none: no tooltip line

    let execute = |index: usize, call: &AnvilScriptCall| {
        let (_, _, f, _, context) = registered[index].clone();
        let f: unsafe extern "C" fn(*mut c_void, *const AnvilScriptCall) =
            unsafe { std::mem::transmute(f) };
        unsafe { f(context as *mut c_void, call) };
    };
    let describe = |call: &AnvilScriptCall, capacity: usize| -> (u32, String) {
        let (_, _, _, f, context) = registered[0].clone();
        let f: unsafe extern "C" fn(*mut c_void, *const AnvilScriptCall, *mut c_char, u32) -> u32 =
            unsafe { std::mem::transmute(f) };
        let mut buffer = vec![0x55u8; capacity.max(1)];
        let whole = unsafe {
            f(
                context as *mut c_void,
                call,
                if capacity == 0 {
                    ptr::null_mut()
                } else {
                    buffer.as_mut_ptr().cast()
                },
                capacity as u32,
            )
        };
        let end = buffer.iter().position(|&b| b == 0).unwrap_or(0);
        (whole, String::from_utf8(buffer[..end].to_vec()).unwrap())
    };

    // A province scope and a country scope; a NULL call is ignored.
    execute(
        0,
        &raw_call(c"chisel_set_terrain", c"mountain", 295, b"\0\0\0\0"),
    );
    execute(0, &raw_call(c"chisel_set_terrain", c"hills", 0, b"RUS\0"));
    {
        let (_, _, f, _, context) = registered[0].clone();
        let f: unsafe extern "C" fn(*mut c_void, *const AnvilScriptCall) =
            unsafe { std::mem::transmute(f) };
        unsafe { f(context as *mut c_void, ptr::null()) };
    }
    assert_eq!(
        *SEEN.lock().unwrap(),
        [
            (
                "chisel_set_terrain".to_owned(),
                "mountain".to_owned(),
                Some(295),
                None
            ),
            (
                "chisel_set_terrain".to_owned(),
                "hills".to_owned(),
                None,
                Tag::new("RUS")
            ),
        ]
    );
    // A call of an anvil-script that knows no scope: the scope is not read.
    let unscoped = AnvilScriptCall {
        size: std::mem::offset_of!(AnvilScriptCall, scope) as u32,
        ..raw_call(c"chisel_set_terrain", c"steppe", 295, b"RUS\0")
    };
    execute(0, &unscoped);
    assert_eq!(
        SEEN.lock().unwrap().last().unwrap(),
        &(
            "chisel_set_terrain".to_owned(),
            "steppe".to_owned(),
            None,
            None
        )
    );

    // The first line only, its whole length, cut at a whole character.
    let call = raw_call(c"chisel_set_terrain", c"desert", 183, b"\0\0\0\0");
    assert_eq!(
        describe(&call, 64),
        (22, "Terrain becomes desert".to_owned())
    );
    assert_eq!(describe(&call, 8), (22, "Terrain".to_owned()));
    assert_eq!(describe(&call, 0).0, 22);
    let wide = raw_call(
        c"chisel_set_terrain",
        c"\xc3\xa9t\xc3\xa9",
        183,
        b"\0\0\0\0",
    );
    // "Terrain becomes été": 16 + 5 bytes; 18 bytes of room cut before the second byte of é.
    assert_eq!(describe(&wide, 18), (21, "Terrain becomes ".to_owned()));
    assert_eq!(
        describe(
            &raw_call(c"chisel_set_terrain", c"none", 1, b"\0\0\0\0"),
            64
        )
        .0,
        0
    );

    // Panics stay in the adapters and are logged once per callback.
    let boom = raw_call(c"chisel_set_terrain", c"boom", 1, b"\0\0\0\0");
    execute(0, &boom);
    execute(0, &boom);
    assert_eq!(describe(&boom, 64).0, 0);
    assert_eq!(describe(&boom, 64).0, 0);
    let log = logged();
    assert_eq!(
        log.iter()
            .filter(|l| l.starts_with("script effect: the callback panicked"))
            .count(),
        1
    );
    assert_eq!(
        log.iter()
            .filter(|l| l.starts_with("script effect tooltip: the callback panicked"))
            .count(),
        1
    );
}

#[test]
fn modset_mods_and_the_settings_profile() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let m = modset::Modset::get(&host).unwrap();
    let mods = m.mods().unwrap();
    assert_eq!(mods.len(), 2);
    assert_eq!(
        (
            mods[0].name.as_str(),
            mods[0].version.as_str(),
            mods[0].workshop_id.as_str()
        ),
        ("Mod A", "v3.0", "2630437525")
    );
    assert_eq!(mods[0].descriptor, "mod/ugc_2630437525.mod");
    assert_eq!(
        (mods[1].version.as_str(), mods[1].workshop_id.as_str()),
        ("", "")
    );
    assert_eq!(
        m.folder(0).unwrap().as_deref(),
        Some("C:/Workshop/content/236850/2630437525")
    );
    assert_eq!(m.folder(1).unwrap(), None);
    assert!(m.folder(2).is_err());
    MODSET_SELECTOR.store(true, Ordering::Relaxed);
    let p = m.profile(&host).unwrap().unwrap();
    assert_eq!(
        (
            p.selected.as_str(),
            p.resolved.as_str(),
            p.automatic.as_str()
        ),
        ("auto", "mt3", "mt3")
    );
    MODSET_SELECTOR.store(false, Ordering::Relaxed);
    assert_eq!(m.profile(&host).unwrap(), None);
    MODSET_SELECTOR.store(true, Ordering::Relaxed);
}

#[test]
fn log_messages_keep_totals_and_what_changed() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let m = log_throttle::Messages::get(&host).unwrap();
    m.keep().unwrap();
    let totals = m.totals().unwrap();
    assert!(totals.keeping);
    assert_eq!(
        (
            totals.version,
            totals.messages,
            totals.written,
            totals.counted
        ),
        (2500, 2500, 2600, 7)
    );
    let (part, next) = m.read(0, 0, 3).unwrap();
    assert_eq!(next, 3);
    assert_eq!(part.len(), 3);
    assert_eq!(part[0].count(), 7);
    assert_eq!(part[0].text, "Undefined event target: destination_province");
    assert_eq!(
        (
            part[0].log.as_str(),
            part[0].source.as_str(),
            part[0].source_line
        ),
        ("error.log", "gamestate.cpp", 7653)
    );
    // The whole table in pieces, and only what changed after a version.
    assert_eq!(m.changed_since(0).unwrap().len(), 2500);
    let changed = m.changed_since(2400).unwrap();
    assert_eq!(changed.len(), 100);
    assert_eq!(changed[0].index, 2400);
    assert!(m.read(0, 0, 0).unwrap().0.is_empty());
}

unsafe extern "C" fn fake_module(
    plugin: *mut AnvilPlugin,
    name: *const c_char,
    out: *mut *mut AnvilPlugin,
) -> AnvilResult {
    assert_eq!(plugin, SELF);
    unsafe { *out = ptr::null_mut() };
    match text(name).as_str() {
        "drill_all" => {
            unsafe { *out = 0x40D as *mut AnvilPlugin };
            ANVIL_OK
        }
        "chase" => ANVIL_ERROR_DISABLED,
        _ => ANVIL_ERROR_NOT_DECLARED,
    }
}

#[test]
fn a_module_is_a_host_of_its_own_handle() {
    let (_guard, table) = fake_host();
    let mut with_modules = *table;
    with_modules.module = Some(fake_module);
    let host = Host::from_parts(leak_table(with_modules), SELF);
    let drill = host.module("drill_all").unwrap();
    assert_eq!(drill.raw_plugin(), 0x40D as *mut AnvilPlugin);
    assert_eq!(
        host.module("chase").unwrap_err().code(),
        ErrorCode::Disabled
    );
    assert_eq!(
        host.module("nope").unwrap_err().code(),
        ErrorCode::NotDeclared
    );
    assert_eq!(ErrorCode::Disabled.result(), ANVIL_ERROR_DISABLED);
    assert_eq!(
        ErrorCode::from_result(ANVIL_ERROR_DISABLED),
        Some(ErrorCode::Disabled)
    );
    // A host table that ends before the field: the call is not there.
    let mut short = with_modules;
    short.size = std::mem::offset_of!(AnvilHost, module) as u32;
    let old = Host::from_parts(leak_table(short), SELF);
    assert_eq!(
        old.module("drill_all").unwrap_err().code(),
        ErrorCode::Unsupported
    );
}

#[test]
fn host_current_inside_a_module_callback_is_the_module() {
    static SEEN: Mutex<Vec<(usize, Option<usize>)>> = Mutex::new(Vec::new());
    fn seen() {
        let current = Host::current().unwrap();
        // module() asks as the plugin, also from a module's callback.
        let module = current
            .module("drill_all")
            .ok()
            .map(|m| m.raw_plugin() as usize);
        SEEN.lock()
            .unwrap()
            .push((current.raw_plugin() as usize, module));
    }
    let (_guard, table) = fake_host();
    let mut with_modules = *table;
    with_modules.module = Some(fake_module);
    let table: &'static AnvilHost = Box::leak(Box::new(with_modules));
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    SEEN.lock().unwrap().clear();
    let host = Host::current().unwrap();
    let drill = host.module("drill_all").unwrap();
    drill.mid_hook(5, |_| seen()).unwrap().keep();
    host.mid_hook(6, |_| seen()).unwrap().keep();
    let mut cpu: AnvilCpuContext = unsafe { std::mem::zeroed() };
    for index in [0, 1, 0] {
        let (callback, user) = with(|r| r.mid_hooks[index]);
        let callback: unsafe extern "C" fn(*mut AnvilCpuContext, *mut c_void) =
            unsafe { std::mem::transmute(callback) };
        unsafe { callback(&mut cpu, user as *mut c_void) };
    }
    // Outside the callbacks the plugin again.
    assert_eq!(Host::current().unwrap().raw_plugin(), SELF);
    let module = 0x40D_usize;
    assert_eq!(
        *SEEN.lock().unwrap(),
        [
            (module, Some(module)),
            (SELF as usize, Some(module)),
            (module, Some(module))
        ]
    );
}

unsafe extern "C" fn fake_setting_int(_: *mut AnvilPlugin, setting: AnvilSetting) -> i64 {
    0x200 + i64::from(setting)
}

unsafe extern "C" fn fake_setting_bool(_: *mut AnvilPlugin, setting: AnvilSetting) -> i32 {
    i32::from(setting == 1)
}

#[test]
fn a_typed_setting_reads_with_its_type_and_a_plain_id_still_fits() {
    let (_guard, table) = fake_host();
    let mut with_settings = *table;
    with_settings.setting_int = Some(fake_setting_int);
    with_settings.setting_bool = Some(fake_setting_bool);
    let host = Host::from_parts(leak_table(with_settings), SELF);
    const ON: crate::Setting<bool> = crate::Setting::new(1);
    const BUDGET: crate::Setting<i64> = crate::Setting::new(2);
    const TOGGLE: crate::Setting<crate::Key> = crate::Setting::new(0x41);
    assert!(host.setting(ON));
    assert_eq!(host.setting(BUDGET), 0x202);
    assert_eq!(host.setting(TOGGLE), crate::Key(0x241));
    // The plain ids of settings.gen.rs, and a typed one in a call of its own.
    assert_eq!(host.setting_int(2), 0x202);
    assert_eq!(host.setting_int(BUDGET), 0x202);
    assert!(!host.setting_bool(2));
    assert_eq!(BUDGET.id(), 2);
}

#[test]
fn typed_symbols_carry_their_ids() {
    use crate::{CodeId, PatchId, SiteId, SlotId};
    fn code(id: impl CodeId) -> u32 {
        id.symbol_id()
    }
    fn site(id: impl SiteId) -> u32 {
        id.symbol_id()
    }
    fn slot(id: impl SlotId) -> u32 {
        id.symbol_id()
    }
    fn patch(id: impl PatchId) -> u32 {
        id.symbol_id()
    }
    let s = crate::SiteSymbol::new(3);
    assert_eq!((code(s), site(s), patch(s)), (3, 3, 3));
    assert_eq!(slot(crate::SlotSymbol::new(4)), 4);
    assert_eq!(patch(crate::DataSymbol::new(5)), 5);
    assert_eq!(code(crate::RawFnSymbol::new(6)), 6);
    // A plain id fits every kind; Anvil checks it when the call runs.
    assert_eq!((code(7), site(7), slot(7), patch(7)), (7, 7, 7, 7));
}

#[test]
fn game_reads_the_speed_and_the_pause() {
    let (_guard, table) = fake_host();
    WITH_GAME.store(true, Ordering::Relaxed);
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let g = game::Game::get(&host).unwrap();
    assert_eq!(g.speed(), Some(3));
    let pause = g.paused().unwrap();
    assert!(pause.player() && !pause.game());
    assert_eq!(
        g.user_dir(),
        Some(std::path::PathBuf::from("C:\\user\u{EB}"))
    );
    // In the table's size but not filled in: None.
    assert_eq!(g.out_of_sync(), None);
}

#[test]
fn supports_asks_the_provider_and_answers_for_an_older_one() {
    let (_guard, table) = fake_host();
    WITH_GAME.store(true, Ordering::Relaxed);
    FULL_WORLD.store(true, Ordering::Relaxed);
    COMMANDS_ABSENT.store(commands::CAN_SIEGE_AREA, Ordering::SeqCst);
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    // anvil-game 1.29: each table answers for its game build.
    let g = game::Game::get(&host).unwrap();
    assert!(g.c_api().has_supports());
    assert!(g.supports(game::CAN_EVENT_READY) && g.supports(game::CAN_EVENT_PENDING));
    assert!(g.supports(game::CAN_EVENT_PROVINCE_OWNER));
    assert!(g.supports(game::CAN_EVENT_SAVE) && g.supports(game::CAN_EVENT_LOAD));
    assert!(g.supports(game::CAN_EVENT_PEACE));
    // anvil-game 1.29: the in-game menu.
    assert!(g.supports(game::CAN_EVENT_IN_GAME_MENU) && g.in_game_menu() == Some(true));
    assert!(!g.supports(game::CAN_EVENT_OOS) && !g.supports(0) && !g.supports(17));
    let w = world::World::get(&host).unwrap();
    assert!(w.supports(world::CAN_PROVINCE_HRE) && w.supports(world::CAN_PROVINCE_STATE));
    assert!(!w.supports(5) && w.c_api().supports(world::CAN_PROVINCE_CITY));
    let c = commands::Commands::get(&host).unwrap();
    assert!(
        c.supports(commands::CAN_MOVE) && !c.supports(commands::CAN_SIEGE_AREA) && !c.supports(10)
    );
    // A type this build lacks: refused before the post, as the service would.
    let army = world::UnitRef {
        id: 0x36,
        country: Tag::new("RUS"),
        kind: world::UnitKind::Army,
    };
    let err = c.siege_area(&[army], 151).unwrap_err();
    assert_eq!(err.code(), ErrorCode::NotDeclared);
    assert!(with(|r| r.commands.is_empty()));
    assert_eq!(c.suppress_area(&[army], 151).unwrap().posted, 1);

    // anvil-game 1.24 to 1.28 have no supports: the C header's answers.
    OLD_GAME.store(3, Ordering::Relaxed);
    let g = game::Game::get(&host).unwrap();
    assert!(!g.c_api().has_supports() && !g.c_api().supports(game::CAN_EVENT_READY));
    for e in 1..=11 {
        assert!(g.supports(e), "event {e}");
    }
    // An anvil-game before 1.29.0 never publishes PROVINCE_OWNER.
    assert!(!g.supports(game::CAN_EVENT_PROVINCE_OWNER) && !g.supports(game::CAN_EVENT_SAVE));
    assert!(!g.supports(game::CAN_EVENT_LOAD) && !g.supports(game::CAN_EVENT_PEACE));
    assert!(!g.supports(game::CAN_EVENT_IN_GAME_MENU) && g.in_game_menu().is_none());
    let w = world::World::get(&host).unwrap();
    assert!(w.supports(world::CAN_PROVINCE_HRE) && w.supports(world::CAN_PROVINCE_COASTAL));
    assert!(!w.supports(world::CAN_PROVINCE_STATE));
    let c = commands::Commands::get(&host).unwrap();
    assert_eq!(c.version(), 3);
    assert!((1..=9).all(|t| c.supports(t)) && !c.supports(10));
    // Sea and coast came with supports: an older anvil-game never posts them.
    assert!(!c.supports(commands::CAN_EXPLORE_SEA) && !c.supports(commands::CAN_EXPLORE_COAST));
    let navy = world::UnitRef {
        id: 0x37,
        country: Tag::new("RUS"),
        kind: world::UnitKind::Navy,
    };
    let err = c
        .explore(&[navy], commands::Explore::Coast(85))
        .unwrap_err();
    assert_eq!(err.code(), ErrorCode::Unsupported);
    // Version 2 alone (anvil-game 1.17 to 1.21): the event option, not the speed.
    OLD_GAME.store(2, Ordering::Relaxed);
    let c = commands::Commands::get(&host).unwrap();
    assert!(c.supports(commands::CAN_EVENT_OPTION) && !c.supports(commands::CAN_SPEED));
    assert_eq!(c.set_speed(3).unwrap_err().code(), ErrorCode::Unsupported);
    assert_eq!(c.split(&army).unwrap().posted, 1);
    // anvil-game 1.8 to 1.13: the main menu, not yet the events of 1.11 it cannot tell.
    OLD_GAME.store(8, Ordering::Relaxed);
    let g = game::Game::get(&host).unwrap();
    assert!(g.supports(game::CAN_EVENT_MAIN_MENU) && g.supports(game::CAN_EVENT_SESSION));
    assert!(!g.supports(game::CAN_EVENT_DAY) && !g.supports(game::CAN_EVENT_PENDING));
    // anvil-game 1.11 to 1.25: no province_key, so no later flag.
    OLD_GAME.store(0, Ordering::Relaxed);
    FULL_WORLD.store(false, Ordering::Relaxed);
    let w = world::World::get(&host).unwrap();
    assert!(!w.supports(world::CAN_PROVINCE_HRE) && !w.supports(world::CAN_PROVINCE_STATE));
}

#[test]
fn camera_reads_the_view_and_pans() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let c = camera::Camera::get(&host).unwrap();
    assert_eq!(
        c.view().unwrap(),
        camera::View {
            position: [10.0, 300.0, 20.0],
            look_at: [10.0, 0.0, 40.0],
            locked: true,
        }
    );
    assert!(c.pan(1.0, -0.5).is_ok());
    assert_eq!(c.pan(0.0, 1.0).unwrap_err().code(), ErrorCode::WrongPhase);
}

#[test]
fn primitives_hand_out_the_game_functions_and_run_a_console_line() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    let host = Host::current().unwrap();
    let p = primitives::Primitives::get(&host).unwrap();
    PRIMITIVE_CALLS.lock().unwrap().clear();
    let block = p.alloc(0x40).unwrap();
    assert_eq!(block as usize, 0x5000);
    unsafe { p.free(block) }.unwrap();
    let mut text = primitives::empty_string();
    assert_eq!((text.length, text.capacity), (0, 15));
    unsafe { p.string_assign(&mut text, b"Moskva") }.unwrap();
    assert_eq!(text.length, 6);
    unsafe { p.string_free(&mut text) }.unwrap();
    assert_eq!((text.length, text.capacity), (0, 15));
    assert_eq!(
        *PRIMITIVE_CALLS.lock().unwrap(),
        ["alloc 64", "free 0x5000", "assign Moskva", "clear"]
    );
    assert_eq!(p.root().unwrap(), 0x7000);
    let (date, hours) = p.date_now().unwrap();
    assert_eq!(
        (date.year, date.month, date.day, date.session),
        (1719, 3, 19, 4)
    );
    assert_eq!(hours, 58_860_288);
    assert_eq!(
        p.console(&["echo", "a", "line"]).unwrap(),
        primitives::ConsoleAnswer {
            success: true,
            text: "a line".to_string(),
        }
    );
    let unknown = p.console(&["no_such_command"]).unwrap();
    assert!(!unknown.success && unknown.text == "Unknown command: no_such_command");
    assert_eq!(
        p.console(&["echo", ""]).unwrap_err().code(),
        ErrorCode::InvalidArgument
    );
    assert_eq!(
        p.console(&["wrong_phase"]).unwrap_err().code(),
        ErrorCode::WrongPhase
    );
    assert_eq!(primitives::CONSOLE_MAX_TOKENS, 64);
    // Each line ran through console_as, for this plugin (#821); a suspended
    // caller is refused.
    assert_eq!(
        PRIMITIVE_CALLS
            .lock()
            .unwrap()
            .iter()
            .filter(|c| *c == "console_as")
            .count(),
        4
    );
    assert_eq!(
        p.console(&["suspended_caller"]).unwrap_err().code(),
        ErrorCode::Suspended
    );
    // An anvil-game from before console_as: the first console, as before.
    OLD_GAME.store(1, Ordering::Relaxed);
    let old = primitives::Primitives::get(&host).unwrap();
    PRIMITIVE_CALLS.lock().unwrap().clear();
    assert_eq!(old.console(&["echo", "x"]).unwrap().text, "x");
    assert!(PRIMITIVE_CALLS.lock().unwrap().is_empty());
}

/// A host table for the life of the test process, as Anvil keeps its own.
fn leak_table(table: AnvilHost) -> crate::Table<AnvilHost> {
    let table: &'static AnvilHost = Box::leak(Box::new(table));
    unsafe { crate::Table::from_raw(table) }.unwrap()
}

#[test]
fn a_shorter_table_is_read_only_as_far_as_its_size() {
    // An older provider's table: `view` only, and no bytes for `pan` behind it.
    #[repr(C)]
    struct OldCamera {
        size: u32,
        view: Option<unsafe extern "C" fn(*mut AnvilGameCameraView) -> AnvilResult>,
    }
    static OLD: OldCamera = OldCamera {
        size: std::mem::size_of::<OldCamera>() as u32,
        view: Some(camera_view),
    };
    let table =
        unsafe { crate::Table::from_raw(ptr::from_ref(&OLD).cast::<AnvilGameCameraService>()) }
            .unwrap();
    assert_eq!(table.size() as usize, std::mem::size_of::<OldCamera>());
    assert!(table.get().is_none());
    assert!(function!(table, AnvilGameCameraService, view).is_ok());
    assert_eq!(
        function!(table, AnvilGameCameraService, pan)
            .unwrap_err()
            .code(),
        ErrorCode::Unsupported
    );
    assert!(unsafe { crate::Table::<AnvilGameCameraService>::from_raw(ptr::null()) }.is_none());
    let full = unsafe { crate::Table::from_raw(ptr::from_ref(&FAKE_CAMERA.0)) }.unwrap();
    assert!(full.get().is_some());
}

#[test]
fn a_detour_entered_as_soon_as_a_first_hook_is_enabled_has_next() {
    static HOOK: FunctionHook<unsafe extern "C" fn(i32) -> i32> = FunctionHook::new();
    static SEEN_AT_ENABLE: AtomicU32 = AtomicU32::new(0); // 1 = None, 2 = Some
    unsafe extern "C" fn detour(x: i32) -> i32 {
        match HOOK.next() {
            Some(next) => (unsafe { next(x) }) * 10,
            None => -1,
        }
    }
    // As the core does after load, outside a group: *next is written, then the
    // change is enabled inside the call; a game thread may enter the detour at once.
    unsafe extern "C" fn hook_and_enable(
        _: *mut AnvilPlugin,
        _: AnvilSymbol,
        detour: *mut c_void,
        next: *mut *mut c_void,
        out: *mut *mut AnvilChange,
    ) -> AnvilResult {
        let original: unsafe extern "C" fn(i32) -> i32 = fake_original;
        unsafe { *next = original as *mut c_void };
        // enable(): the game's next call goes through the detour.
        let d: unsafe extern "C" fn(i32) -> i32 = unsafe { std::mem::transmute(detour) };
        let r = unsafe { d(4) };
        SEEN_AT_ENABLE.store(if r == -1 { 1 } else { 2 }, Ordering::Relaxed);
        unsafe { *out = NEXT_CHANGE.fetch_add(1, Ordering::Relaxed) as *mut AnvilChange };
        ANVIL_OK
    }
    let (_guard, table) = fake_host();
    let mut t = *table;
    t.hook_function = Some(hook_and_enable);
    assert_eq!(load::<Quiet>(Box::leak(Box::new(t))), ANVIL_OK);
    let host = Host::current().unwrap();
    unsafe { host.hook(&HOOK, 1, detour) }.unwrap();
    // The game call that came right after enabling (inside the request) has next.
    assert_eq!(
        SEEN_AT_ENABLE.load(Ordering::Relaxed),
        2,
        "detour ran with next() == None"
    );
    HOOK.remove().unwrap();
}

#[test]
fn a_panic_the_plugin_caught_inside_an_adapter_does_not_name_a_later_one() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    crate::catch_panic("first", (), || {
        let _ = std::panic::catch_unwind(|| panic!("swallowed by the plugin"));
    });
    crate::catch_panic("second", (), || {
        std::panic::resume_unwind(Box::new("the real one"))
    });
    let log = logged();
    let line = log.iter().find(|l| l.starts_with("second")).unwrap();
    assert!(line.contains("the real one"), "{line}");
}

#[test]
fn a_kept_panic_text_names_a_later_panic_only_when_it_is_that_panics_text() {
    let (_guard, table) = fake_host();
    assert_eq!(load::<Quiet>(table), ANVIL_OK);
    for (swallowed, later, kind) in [("boom!!!", "boom", "prefix"), ("anything", "", "empty")] {
        crate::catch_panic("first", (), || {
            let _ = std::panic::catch_unwind(|| panic!("{swallowed}"));
        });
        crate::catch_panic(kind, (), || std::panic::resume_unwind(Box::new(later)));
        let log = logged();
        let line = log.iter().rev().find(|l| l.starts_with(kind)).unwrap();
        assert!(!line.contains(swallowed), "{line}");
    }
}

#[test]
fn every_mission_of_the_header_has_its_constant() {
    use world::Mission;
    // The numbers of ANVIL_GAME_MISSION_* in anvil_game.h, written out so a
    // renumbered or missing constant fails here.
    let all = [
        (Mission::UNKNOWN, -1),
        (Mission::NONE, 0),
        (Mission::PROTECT_TRADE, 1),
        (Mission::PRIVATEER, 2),
        (Mission::HUNT_PIRATES, 3),
        (Mission::PATROL, 4),
        (Mission::EXPLORE, 5),
        (Mission::EVADE, 6),
        (Mission::HUNT_FLEETS, 7),
        (Mission::BLOCKADE, 8),
        (Mission::INTERCEPT, 9),
        (Mission::REPAIR, 10),
        (Mission::CIRCUMNAVIGATE, 11),
        (Mission::EXPLORE_LAND, 12),
        (Mission::HUNT_REBELS, 13),
        (Mission::SIEGE, 14),
        (Mission::DRILL, 15),
    ];
    for (mission, number) in all {
        assert_eq!(mission, Mission(number));
    }
    let distinct: std::collections::HashSet<_> = all.iter().map(|(m, _)| *m).collect();
    assert_eq!(distinct.len(), all.len());
}
