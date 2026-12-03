//! Compile test of `anvil gen --lang rust`: each function below has the type
//! the signature in symbols.toml names, so assigning it to the generated alias
//! only compiles when the translation is exactly right (Windows x64 sizes).
#![allow(dead_code, clippy::too_many_arguments, clippy::type_complexity)]

#[allow(dead_code)]
mod sym {
    include!(concat!(env!("OUT_DIR"), "/symbols.gen.rs"));
}

/// The same symbols.toml with `--lang rust-sdk`: `sym::typed` on top.
#[allow(dead_code)]
mod sym_sdk {
    include!(concat!(env!("OUT_DIR"), "/sdk/symbols.gen.rs"));
}

#[allow(dead_code)]
mod cfg {
    include!(concat!(env!("OUT_DIR"), "/settings.gen.rs"));
}

/// The same settings.toml with `--lang rust-sdk`: `cfg::typed` on top.
#[allow(dead_code)]
mod cfg_sdk {
    include!(concat!(env!("OUT_DIR"), "/sdk/settings.gen.rs"));
}

use core::ffi::{
    c_char, c_int, c_long, c_longlong, c_schar, c_short, c_uchar, c_uint, c_ulong, c_ulonglong,
    c_ushort, c_void,
};

extern "C" fn scalars(
    _a: c_int,
    _b: c_uint,
    _c: c_long,
    _d: c_ulong,
    _e: c_longlong,
    _f: c_ulonglong,
    _g: c_short,
    _h: c_ushort,
    _i: c_schar,
    _j: c_uchar,
    _k: c_char,
    _l: f32,
    _m: bool,
) -> f64 {
    0.0
}
const _: sym::ScalarsFn = scalars;

extern "C" fn fixed_width(
    _a: i8,
    _b: i16,
    _c: i32,
    _d: i64,
    _e: u8,
    _f: u16,
    _g: u32,
    _h: u64,
    _i: usize,
    _j: isize,
    _k: usize,
    _l: c_ulong,
    _m: c_ulong,
) -> u64 {
    0
}
const _: sym::FixedWidthFn = fixed_width;

extern "C" fn pointers(
    _text: *const c_char,
    _user: *mut c_void,
    _out: *mut *mut c_void,
    _names: *const *const c_char,
    _bytes: *mut u8,
    _root: *mut c_void,
    _croot: *const c_void,
    _tagged: *mut c_void,
    _fixed: *mut c_uchar,
) -> *const c_char {
    core::ptr::null()
}
const _: sym::PointersFn = pointers;

extern "C" fn no_args() {}
const _: sym::NoArgsFn = no_args;

extern "C" fn void_args() -> bool {
    true
}
const _: sym::VoidArgsFn = void_args;

extern "C" fn unnamed(_: c_int, _: *const c_char, _: f64) -> c_int {
    0
}
const _: sym::UnnamedFn = unnamed;

extern "C" fn keywords(_type: c_int, _fn: c_int, _match: c_int) -> c_int {
    0
}
const _: sym::KeywordsFn = keywords;

// What gen cannot translate becomes *mut c_void (and a warning).
extern "C" fn unknown_value(_r: *mut c_void, _n: c_int) -> *mut c_void {
    core::ptr::null_mut()
}
const _: sym::UnknownValueFn = unknown_value;

extern "C" fn callback(_cb: *mut c_void, _n: c_int, _table: *mut c_void) {}
const _: sym::CallbackFn = callback;

// A function with "..." can be declared, not defined, on stable Rust.
extern "C" {
    fn variadic(format: *const c_char, ...) -> c_int;
}
const _: sym::VariadicFn = variadic;

// Ids, in declaration order, and the values from the verified bytes.
const _: () = {
    assert!(sym::SCALARS == 0);
    assert!(sym::VARIADIC == 9);
    assert!(sym::ROOT_AND_DATE == 10);
    assert!(sym::TICK_SLOT == 11);
    assert!(sym::ROOT_AND_DATE_ROOT == 0x233FE78);
    assert!(sym::ROOT_AND_DATE_DATE_OFFSET == 0x1DD0);
};

// Settings: ids in declaration order, enum option indices and the key flags.
const _: anvil_sys::AnvilSetting = cfg::MODE;
const _: () = {
    assert!(cfg::BUDGET_MB == 0);
    assert!(cfg::MODE == 1);
    assert!(cfg::TOGGLE == 2);
    assert!(cfg::MODE_FAST == 0);
    assert!(cfg::MODE_SLOW == 1);
    assert!(cfg::KEY_SHIFT == 0x100);
    assert!(cfg::KEY_CTRL == 0x200);
    assert!(cfg::KEY_ALT == 0x400);
    assert!(cfg::KEY_VK_MASK == 0xFF);
};

// --lang rust-sdk: a typed symbol of each function whose Rust type is exactly
// its signature, with the type of the same file's alias. Scalars and
// fixed_width (13 parameters), unknown_value and callback (a guessed type) and
// variadic get a RawFnSymbol instead: an FnSymbol of their types would not
// compile (no FnPtr) or would not be sound.
const _: anvil::FnSymbol<sym_sdk::PointersFn> = sym_sdk::typed::POINTERS;
const _: anvil::FnSymbol<sym_sdk::NoArgsFn> = sym_sdk::typed::NO_ARGS;
const _: anvil::FnSymbol<sym_sdk::VoidArgsFn> = sym_sdk::typed::VOID_ARGS;
const _: anvil::FnSymbol<sym_sdk::UnnamedFn> = sym_sdk::typed::UNNAMED;
const _: anvil::FnSymbol<sym_sdk::KeywordsFn> = sym_sdk::typed::KEYWORDS;
const _: anvil::RawFnSymbol = sym_sdk::typed::SCALARS;
const _: anvil::RawFnSymbol = sym_sdk::typed::FIXED_WIDTH;
const _: anvil::RawFnSymbol = sym_sdk::typed::UNKNOWN_VALUE;
const _: anvil::RawFnSymbol = sym_sdk::typed::CALLBACK;
const _: anvil::RawFnSymbol = sym_sdk::typed::VARIADIC;
// The other kinds: a code site and a pointer slot.
const _: anvil::SiteSymbol = sym_sdk::typed::ROOT_AND_DATE;
const _: anvil::SlotSymbol = sym_sdk::typed::TICK_SLOT;
const _: () = {
    assert!(sym_sdk::typed::POINTERS.id() == sym::POINTERS);
    assert!(sym_sdk::typed::KEYWORDS.id() == sym::KEYWORDS);
    assert!(sym_sdk::typed::VARIADIC.id() == sym::VARIADIC);
    assert!(sym_sdk::typed::ROOT_AND_DATE.id() == sym::ROOT_AND_DATE);
    assert!(sym_sdk::typed::TICK_SLOT.id() == sym::TICK_SLOT);
};

// Settings of --lang rust-sdk: each with the type its value reads as.
const _: anvil::Setting<i64> = cfg_sdk::typed::BUDGET_MB;
const _: anvil::Setting<i64> = cfg_sdk::typed::MODE;
const _: anvil::Setting<anvil::Key> = cfg_sdk::typed::TOGGLE;
const _: () = {
    assert!(cfg_sdk::typed::MODE.id() == cfg::MODE);
    assert!(cfg_sdk::typed::TOGGLE.id() == cfg::TOGGLE);
};

/// A typed id fits only the calls of its kind: each of these takes it, and
/// a plain u32 id still fits every one of them.
fn takes_kinds(host: anvil::Host) {
    let _ = host.present(sym_sdk::typed::TICK_SLOT);
    let _ = host.present(sym::TICK_SLOT);
    let _: i64 = host.setting(cfg_sdk::typed::MODE);
    let _ = host.setting_int(cfg_sdk::typed::BUDGET_MB);
    let _ = host.setting_int(cfg::BUDGET_MB);
}
// The rest of the file is the --lang rust output, alias for alias.
const _: sym_sdk::PointersFn = pointers;
const _: () = assert!(sym_sdk::ROOT_AND_DATE_ROOT == sym::ROOT_AND_DATE_ROOT);
