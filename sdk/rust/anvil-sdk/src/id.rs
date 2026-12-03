//! The ids host calls take. `anvil gen` writes a symbol of `symbols.toml` as
//! `sym::<NAME>`, a plain `u32` whose kind Anvil checks when the call runs
//! ([`ErrorCode::WrongKind`](crate::ErrorCode::WrongKind)), and a setting of
//! `settings.toml` as `cfg::<NAME>`, a `u32` too, so either fits where the
//! other belongs. With `--lang rust-sdk` it also writes `sym::typed::<NAME>`
//! and `cfg::typed::<NAME>`, which carry their kind or type: a call that
//! needs another kind of symbol, or a setting where a symbol belongs, does
//! not compile.
//!
//! The host calls take both: `impl SymbolId` (or one of the kind traits) and
//! `impl SettingId`.

use std::fmt;
use std::marker::PhantomData;

use crate::fnptr::{FnPtr, FnSymbol};
use crate::host::{Host, Key};
use crate::sys::{AnvilSetting, AnvilSymbol};

/// A symbol of this plugin's `symbols.toml`: `sym::<NAME>` (a plain `u32`) or
/// a typed symbol of `sym::typed`.
pub trait SymbolId: Copy {
    /// The id the C host call takes.
    fn symbol_id(self) -> AnvilSymbol;
}

/// Code a mid hook or a block replacement can go to: a function or a site.
pub trait CodeId: SymbolId {}

/// A function: what a function hook or [`Host::function`] takes.
pub trait FunctionId: CodeId {}

/// A site: what a call redirect takes (a `call rel32`).
pub trait SiteId: CodeId {}

/// A pointer slot (`points_to`): what a pointer swap takes.
pub trait SlotId: SymbolId {}

/// Bytes a byte patch may write: any symbol but a pointer slot.
pub trait PatchId: SymbolId {}

impl SymbolId for AnvilSymbol {
    fn symbol_id(self) -> AnvilSymbol {
        self
    }
}
impl CodeId for AnvilSymbol {}
impl FunctionId for AnvilSymbol {}
impl SiteId for AnvilSymbol {}
impl SlotId for AnvilSymbol {}
impl PatchId for AnvilSymbol {}

impl<F: FnPtr> SymbolId for FnSymbol<F> {
    fn symbol_id(self) -> AnvilSymbol {
        self.id()
    }
}
impl<F: FnPtr> CodeId for FnSymbol<F> {}
impl<F: FnPtr> FunctionId for FnSymbol<F> {}
impl<F: FnPtr> PatchId for FnSymbol<F> {}

macro_rules! symbol_kind {
    ($(#[$doc:meta])* $name:ident: $($kind:ident),*) => {
        $(#[$doc])*
        #[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
        pub struct $name(AnvilSymbol);

        impl $name {
            /// The symbol `id` (`sym::<NAME>`) as this kind; Anvil still
            /// checks the kind when a call runs.
            pub const fn new(id: AnvilSymbol) -> Self {
                Self(id)
            }

            /// The symbol's id, `sym::<NAME>`.
            pub const fn id(self) -> AnvilSymbol {
                self.0
            }
        }

        impl SymbolId for $name {
            fn symbol_id(self) -> AnvilSymbol {
                self.0
            }
        }
        $(impl $kind for $name {})*
    };
}

symbol_kind!(
    /// A function symbol whose signature `anvil gen` does not translate
    /// exactly, so that it has no [`FnSymbol`]: a mid hook, a block
    /// replacement, a byte patch or the unsafe [`Host::hook`] and
    /// [`Host::function`] take it.
    RawFnSymbol: CodeId, FunctionId, PatchId
);
symbol_kind!(
    /// A site symbol: code without a signature, for a mid hook, a block
    /// replacement, a call redirect or a byte patch.
    SiteSymbol: CodeId, SiteId, PatchId
);
symbol_kind!(
    /// A pointer slot (`points_to`), for a pointer swap.
    SlotSymbol: SlotId
);
symbol_kind!(
    /// A data symbol, for [`Host::data`], [`Host::address`] or a byte patch.
    DataSymbol: PatchId
);

/// A setting of this plugin's `settings.toml`: `cfg::<NAME>` (a plain `u32`)
/// or a typed setting of `cfg::typed`.
pub trait SettingId: Copy {
    /// The id the C host call takes.
    fn setting_id(self) -> AnvilSetting;
}

impl SettingId for AnvilSetting {
    fn setting_id(self) -> AnvilSetting {
        self
    }
}

/// What a setting's value reads as: `bool`, `i64` (an int, or the index of
/// an enum's option), `f64`, `String` or [`Key`].
pub trait SettingValue: Sized {
    #[doc(hidden)]
    fn read(host: &Host, setting: AnvilSetting) -> Self;
}

impl SettingValue for bool {
    fn read(host: &Host, setting: AnvilSetting) -> Self {
        host.setting_bool(setting)
    }
}
impl SettingValue for i64 {
    fn read(host: &Host, setting: AnvilSetting) -> Self {
        host.setting_int(setting)
    }
}
impl SettingValue for f64 {
    fn read(host: &Host, setting: AnvilSetting) -> Self {
        host.setting_float(setting)
    }
}
impl SettingValue for String {
    fn read(host: &Host, setting: AnvilSetting) -> Self {
        host.setting_string(setting)
    }
}
impl SettingValue for Key {
    fn read(host: &Host, setting: AnvilSetting) -> Self {
        host.setting_key(setting)
    }
}

/// A setting with the type its value reads as, as `anvil gen --lang rust-sdk`
/// writes it in `cfg::typed`: [`Host::setting`] reads it.
pub struct Setting<T: SettingValue> {
    id: AnvilSetting,
    value: PhantomData<fn() -> T>,
}

impl<T: SettingValue> Setting<T> {
    /// The setting `id` (`cfg::<NAME>`) as a value of `T`; Anvil answers the
    /// default of `T` for a setting of another type.
    pub const fn new(id: AnvilSetting) -> Self {
        Self {
            id,
            value: PhantomData,
        }
    }

    /// The setting's id, `cfg::<NAME>`.
    pub const fn id(self) -> AnvilSetting {
        self.id
    }
}

impl<T: SettingValue> Clone for Setting<T> {
    fn clone(&self) -> Self {
        *self
    }
}

impl<T: SettingValue> Copy for Setting<T> {}

impl<T: SettingValue> fmt::Debug for Setting<T> {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_tuple("Setting").field(&self.id).finish()
    }
}

impl<T: SettingValue> SettingId for Setting<T> {
    fn setting_id(self) -> AnvilSetting {
        self.id
    }
}
