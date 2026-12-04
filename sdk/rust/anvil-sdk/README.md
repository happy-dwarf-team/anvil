# anvil-sdk

Safe Rust API for plugins of [Anvil](https://github.com/happy-dwarf-team/anvil),
the native plugin loader for Europa Universalis IV 1.37.5. The package is
`anvil-sdk`; the library is `anvil`, so code says `anvil::…`. It sits on the raw
bindings of [`anvil-sys`](https://crates.io/crates/anvil-sys) and depends on
nothing else.

```toml
[lib]
crate-type = ["cdylib"]

[dependencies]
anvil-sdk = "0.4"
```

```rust
use anvil::{Host, Plugin};
use anvil::game::{self, SessionChange};
use anvil::world::World;

struct Hello;

impl Plugin for Hello {
    fn load(host: &mut Host) -> anvil::Result<Self> {
        let world = World::get(host);
        let log = *host;
        host.subscribe(game::SESSION, move |session| {
            if session.change != SessionChange::Started {
                return;
            }
            // anvil-game events run on the game's main thread: the world may be read.
            if let Some(tag) = world.and_then(|w| w.player().ok().flatten()) {
                log.info(format_args!("session {}: playing {tag}", session.number));
            }
        })?;
        Ok(Hello)
    }
}

anvil::plugin!(Hello);
```

What it gives over the C ABI:

- `anvil::plugin!(Type)` exports `anvil_plugin_load`. `Plugin::load` returns
  the plugin or an `anvil::Error`; an error or a panic becomes the result Anvil
  rolls the plugin back on.
- Every callback runs behind an adapter with `catch_unwind`: a panic in a mid
  hook, block replacement, event, setting or click handler, or in work for the
  main thread, is logged once per callback and never crosses the FFI.
- `Change` removes its change on `Drop`; `keep()` keeps it for the process.
  `FunctionHook<sym::NameFn>` lives in a `static`, where Anvil writes the rest
  of the chain.
- Typed symbols and settings from `anvil gen --lang rust` (`symbols.gen.rs`,
  `settings.gen.rs`, written by a build script). `--lang rust-sdk` adds
  `sym::typed`, each symbol with its kind and each function with its type,
  for the safe `Host::hook_symbol(&HOOK, sym::typed::NAME, detour)`, and
  `cfg::typed`, each setting with its value type, for
  `host.setting(cfg::typed::NAME)`. A typed id fits only the calls of its
  kind (a slot does not compile in `mid_hook`, a setting not in `address`);
  the plain `u32` ids still fit every call.
- `Host::current()` inside a callback that a module's host registered (ADR
  0011) is that module's host, so code there acts under the module's flags.
- Typed wrappers for the services Anvil ships: `anvil::game`
  (`anvil-game.game` and its events), `anvil::world` (`anvil-game.world`),
  `anvil::commands` (`anvil-game.commands`), `anvil::camera`
  (`anvil-game.camera`),
  `anvil::panel` (`anvil-overlay.panel`), `anvil::input`
  (`anvil-overlay.input`), `anvil::benchmark`
  (`anvil.benchmark`), `anvil::map` (`anvil-map.modes` and its events) and
  `anvil::script` (`anvil-script.effects`, `anvil-script.day_end`,
  `anvil-script.scripted_effects` and `anvil-script.triggers`). A
  function a running service is too old to have answers
  `ErrorCode::Unsupported`.

Host and service calls are safe. What reaches the game's memory by address, or
puts raw bytes and pointers into it, stays an `unsafe fn` with its contract:
calling a hook's `next` (the generated function types are `unsafe extern "C"
fn`), `Host::hook` (the symbol id is a plain `u32`: the caller ties it to its
`sym::<Name>Fn`; `Host::hook_symbol` with a typed symbol is the safe form),
`Host::function`, `Host::data`, writing the mid-hook context
(`Cpu::regs_mut`), byte patches, pointer swaps, call redirects, import
replacements, changes at raw addresses and `Host::publish_raw`. Service tables
are `anvil::Table`s, read only as far as the provider's `size` says.

Examples in the Anvil repository: `examples/hello-rust` (a function hook, a
mid hook and an event on declared symbols) and `examples/panel-rust` (the
player's country from the world service in an overlay panel, with no game
addresses).

Versions: an own `0.x` line. Anvil's source compatibility (ADR 0001) covers
the crate from its 1.0, which comes after the first real Rust plugin. A new
Anvil service, or a function appended to one, gets its wrapper here in the
same Anvil pull request as its C header.

From 0.2 to 0.3 (Anvil 1.26), two changes can stop existing code from building:

- `panel::Row` is `#[non_exhaustive]`, for the new `Row::swatch`: a `match`
  over its kinds needs a `_` arm.
- `world::Province` has three new fields, `hre`, `city` and `coastal`: code
  that builds a `Province` itself (in a test, say) sets them or ends with
  `..` from another value.

Code that only reads them, and every other 0.2 call, builds as before.

From 0.3 to 0.4 (Anvil 1.27), `world::Province` has four new fields, `state`,
`local_autonomy`, `devastation` and `trade_power`: code that builds a
`Province` itself sets them or ends with `..` from another value. Everything
else builds as with 0.3.

License: MIT.
