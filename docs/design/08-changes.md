# Anvil design: changes

Part of the [Anvil design](../design.md), whose index lists every file and section. Words in **bold** at first use are defined in [GLOSSARY.md](../../GLOSSARY.md).

## 8. Changes

Decided in [Hook API 2: hook kinds, chaining and conflict policy](https://github.com/happy-dwarf-team/anvil/issues/19) and [API 2 gaps from the paper port](https://github.com/happy-dwarf-team/anvil/issues/32). Facts: [SafetyHook research](https://github.com/happy-dwarf-team/anvil/issues/14).

### 8.1 Kinds of change

| Kind | Call | Notes |
| --- | --- | --- |
| Function hook | `hook_function(sym, detour, &next)` | detour with its own `next` |
| Innermost function hook | `hook_function_innermost(sym, detour, &next)` (1.28) | a function hook at the inner end of the chain (§8.2) |
| Mid hook | `mid_hook(sym, callback, user)` | callback gets `AnvilCpuContext`; the original code runs afterwards |
| Block replacement | `replace_block(sym, callback, user)` | the declared block never runs; resume at `resume` or at the block's end |
| Call redirect | `redirect_call(sym, target, &next)` | `call rel32` sites |
| Byte patch | `patch_bytes(sym, bytes, size)` | expected bytes come from the declaration |
| Pointer swap | `swap_pointer(sym, value, &previous)` | atomic; also in read-only memory |
| Import replacement | `replace_import(module, function, replacement, &next)` | `eu4.exe` imports |

In addition, `address_of(sym)` gives a verified address to call or read.

Every call that touches `eu4.exe` takes a declared symbol, never a raw RVA. Raw pointers are accepted only **outside** the `eu4.exe` image (`hook_function_at` and friends, e.g. Direct3D 9 vtables). Those still go through the registry and chains, with an optional prologue check.

**Pointer swap.**
- It takes a slot symbol whose pointer still holds its `points_to`; the slot must be 8-byte aligned.
- The slot is written with one atomic store. In read-only memory, Anvil changes the page's protection only for that store, keeping it executable if it was.
- `previous` is a value, not code, so there is no stub to re-point. Instead Anvil keeps the plugin's `previous` location: it writes the next value of the chain there at the request and again, atomically, whenever the chain changes.
  - When an inner link leaves, the link outside it reads the following value through its `previous`.
  - Anvil stops writing to a location once its change is removed.
  - The location must therefore stay valid while the change lives (a global or a field of a long-lived object), and the plugin reads it each time it passes on, never a copy.
- `previous` may be NULL when the plugin does not pass on.
- When the last link leaves, the slot gets back the pointer it held before the chain began. A slot that the game rewrote while nobody swapped it starts the next chain from its current value.

### 8.2 Chains

- Anvil owns one SafetyHook hook per address and chains the plugins itself.
- Order follows the load order (dependencies, `load_after`): the earlier plugin is outermost. There are no priorities. A plugin's modules that are on (§5.1) come right after it, in `plugin.toml` order, and the core's own changes (its import replacement of `ExitProcess`) come last. The plugin set gives the owners in that order before any plugin's code runs (§8.4).
- An innermost function hook (1.28) sits after every plain function hook at its address, whatever the load order, and its `next` is the game's function, or the next innermost link: among innermost hooks the load order holds. It is for a detour that answers some calls itself without passing on (a faster copy of the function), so the other function hooks of that function still see every call. Mid hooks at the address still run first. Changes inside the function's body and hooks of the functions it calls do not run for the calls such a detour answers.
- Every link has its own `next`. Redirects and pointer swaps chain with `next` being the previous target or value; a pointer swap's `previous` follows the chain as §8.1 describes.
- Links can be removed in any order. Executable memory (stubs, trampolines) is never freed.
- At one address, mid hooks run first, then a block replacement or the function-hook chain or the redirected call.
- A mid hook that changes `rip` ends the chain; the first occurrence per address and session is logged.

### 8.3 Conflicts and unsafe sites

- A change whose bytes overlap another plugin's change at a different address is refused, and both owners are logged. A block replacement owns its whole block.
- The one exception: identical byte patches share ownership.
- A hook whose stolen bytes contain `JRCXZ`, `JECXZ` or `LOOP*` is refused, because SafetyHook mis-encodes them.
- A hook whose stolen bytes hold a short branch (`Jcc rel8`, `JMP rel8`) that is not their last instruction is refused (anvil#535). SafetyHook widens such a branch in the trampoline, so the instructions after it move, and a thread Anvil moves out of the stolen bytes (§8.4) would land at the wrong offset.
- A hook whose stolen bytes hold a short branch to a place inside them is refused (a loop back to the function's first instruction): SafetyHook gives the widened copy the old distance, so in the trampoline it lands 3 or 4 bytes past its target.
- One function holds these three rules (`stolen_bytes`, `src/core/instructions.hpp`). The loader applies it when a hook is requested, for the jump it will write, and `anvil check --exe` applies it for the 5-byte jump (§16), so the two cannot drift apart.
- A `call` among a hook's stolen bytes (`call rel32`, `call r/m64`) is never refused. What happens to it depends on where it stands (1.29; the same function reports both cases):
  - **The last stolen instruction.** Its return address is the first byte after the stolen bytes, so Anvil makes the call through the site's **call stub** and not from the trampoline's copy: the stub pushes that address and jumps to the callee. The callee returns into the game's own code, and while it runs the stack reads as it does without the hook: a stack walk passes the site by the game's unwind data, and so does an exception thrown out of the callee. A trampoline has no unwind data, so before 1.29 both ended there under a function hook or a mid hook.
    - Where the site is the call alone, its mid hooks pass on straight to the stub, and at a `call rel32` with a call redirect the stub leads to the redirect's chain (§8.2). With instructions before the call, the trampoline's copy of them ends in a jump to the stub.
    - The stub changes no register and no flag. It makes a `call` of its own first, so that the processor's return predictions stay right for the callers; the callee's own `ret` is the one mispredicted return a call through the stub costs. A return to an address no `call` pushed needs the processor's shadow stack off, and `eu4.exe` leaves it off (the image is not marked CET compatible).
    - The copy is kept for a call through `rsp` (`call [rsp+x]`), whose operand the stub's push would move, and where the stub lies out of rel32 reach of the trampoline or of the call's RIP-relative operand.
  - **Not the last stolen instruction.** The call ends before the jump's fifth byte, so its return address lies inside the jump and no stub can push it. The hook is made as before 1.29, because plugins in use declare such sites, most of them for a block replacement, which runs no copy of its block. Under a function hook or a mid hook the call runs from the trampoline's copy and returns into it.
  - The loader logs a kept copy once per site, when a function hook or a mid hook is first requested there. §8.4 names what stays uncovered while a change goes in.
- A symbol's declared bytes must cover what the hook copies, including the 14-byte form SafetyHook falls back to when no trampoline fits within ±2 GB, and at least one of the overwritten bytes must be a fixed byte rather than `??` (anvil#536). Otherwise the hook would copy bytes nobody compared.

### 8.4 Staging, handles, suspension

- **The plugin set** (`src/core/plugin_set.hpp`, GLOSSARY) holds every plugin Anvil found at this start: the ones to load in load order, then the skipped and disabled ones. For each plugin to load it makes, before any plugin's code runs, a record (its `plugin.toml`, verified symbols, settings, folders, approved hash) and its handles: one for the plugin and one for each module that is on (a module that is off has none). A handle is the `self` a plugin passes; the core names, counts and suspends changes by it, and each has its own owner in the change registry and its own entry in the gameplay policy (§13). From then on the set does not change; only each plugin's outcome (loaded, failed, skipped, disabled) and its DLL are set as it loads. The rest of the core (the host table, `anvil.control`, the crash report, the benchmark's start record, the log's summary) reads the set.
- Changes requested during `anvil_plugin_load` are staged and enabled together after it returns `ANVIL_OK`; on failure none are enabled.
- Later changes are atomic one by one or as an explicit group.
- Every change returns a handle and can be removed. A failed load rolls back everything the plugin had.
- The core can **suspend and resume all changes of a plugin**: it bypasses its links, reverts its patches and restores its pointers (§13).
  - A suspended link keeps its place in its chain. Its own `next` (or `previous`) still leads to the rest, so a thread inside it passes on.
  - A byte patch shared with a plugin that is not suspended stays written.
  - Suspended changes keep their bytes reserved: a suspended block replacement still owns its block. Changes the plugin requests while suspended are enabled suspended.
  - Suspending and resuming are idempotent. The plugin alone gets `anvil.suspended` after its changes are out of the game and `anvil.resumed` after they are back, once per change of state, so it can stop and restart its threads.
  - Removing a suspended change or rolling the plugin back works as for any other change.
- All kinds are allowed in every phase.
- **A request is one transaction.** A request is one change outside a group, a committed group, a load's staged changes, a removal, a rollback, a suspension or a resume. Whatever it writes to memory the game's threads run or read (a site's jump, patched bytes, pointer slots, Anvil's own stubs and callback lists, the `previous` locations of the links already in a chain) is written together or not at all. A new link's own `next` or `previous` is written when it is requested (§8.1): no thread runs the link before its request is made.
  - With the threads running, Anvil works out every write of the request. Then it stops every other thread of the process, makes the writes, and lets the threads run. A request that comes down to one atomic store (one stub re-pointed, one pointer slot) is made as it is, with nobody stopped.
  - Between stopping the threads and letting them go Anvil only makes system calls and writes memory. It allocates nothing and takes no lock there: a stopped thread may hold the heap's lock, the loader's or any other.
  - The pages a request writes become writable before the threads stop and get their protection back after they run (1.29, anvil#822): security software and overlays hook `VirtualProtect`, and their hook may take a lock a stopped thread holds. With the threads stopped Anvil only looks whether the pages still are writable; where other code changed one back meanwhile, it lets the threads run and starts again, within the same 40 attempts.
  - <a id="tried-pages-and-threads"></a>Tried in the game: see [pages and threads](test-journal.md#pages-and-threads-of-a-request) in the test journal.
  - What holds afterwards:
    - A thread that enters a changed site after the request finds the whole request there. No thread finds a part of it: one that has met one of the request's changes meets the others at every site it reaches from then on. A thread that was past a site's first bytes when the request came goes on from where it stands, through the game's code or the rest of the chain as the request left it.
    - A jump that no longer holds Anvil's bytes when it should come out (another hooker's jump stands over it) stays: writing the game's bytes would take that hook out too. The site's stubs lead past the removed or suspended links, so what the other hook passes on runs the game's code (1.29, anvil#822). The log says so once per site.
    - A thread that stood inside a hook's stolen bytes when its jump went in goes on at the same instruction of the trampoline's copy (§8.3 refuses the hooks where the copy's offsets differ). When a jump comes out nobody moves: a trampoline is never freed, so a thread in one finishes there.
    - A thread that stands inside bytes a byte patch changes, past their first byte, holds the request back: Anvil lets the threads run and stops them again, up to 40 times, most of them a millisecond apart, and then refuses the request (`a thread of the game stays inside the bytes`).
    - A request that cannot be made (a page that cannot be made writable, a thread that stays inside, threads that cannot be stopped) writes nothing: it is refused with `ANVIL_ERROR_INTERNAL` and logged, and every change is as before it. A suspension or resume leaves out the site that failed and makes the rest (anvil#545). A rollback, a group that is given up and the registry's end cannot be refused: a site whose memory cannot be written keeps its bytes. At a hook, Anvil's stubs then lead past the links that left; a byte patch or a pointer stays as it was written until the next request at that site, which writes what the site's links want then. A request that only re-points Anvil's own stubs and lists is made even when the threads cannot be stopped, one atomic store after another, each list before the stub that leads to it.
  - What it does not cover:
    - Return addresses. Anvil looks at where each thread stands, not at its stack. A thread that is inside a call made from the changed bytes returns into the new ones: a byte patch over a `call` must keep the instruction after it where it was, and a `call` among a hook's stolen bytes that is not their last instruction returns into the jump (§8.3). A call that is the last stolen instruction returns past the jump, into bytes no hook changes.
    - A thread the system starts inside the window (a thread-pool worker) is not stopped. Where the system cannot walk the process's threads (no `NtGetNextThread`), Anvil lists them just before it stops them: a thread created in between is missed too, and the list covers every process, so a request takes milliseconds longer, and a tenth of a second or more on a busy system.
- SafetyHook only builds a code site's trampoline. Anvil writes the site's jump and takes it out itself, in the request's transaction, and never calls `InlineHook::enable()` or `disable()`. Those cover threads with page traps that SafetyHook keeps for as long as the process runs: the trap `disable()` set sent threads from the trampoline back to the function's start after a hook was switched off and on (a gameplay suspension and its resume, a second profiling span), where they ran the chain again, and a trap covers one site's page, not a request. With no trap set, SafetyHook's exception handler is never installed.

### 8.5 `AnvilCpuContext`

- The layout is identical to SafetyHook's `Context64` (408 bytes): XMM0–15, RFLAGS, the GPRs, `rsp` (read-only), a reserved slot (`trampoline_rsp`) and `rip` (writable). It is pinned with `static_assert`s.
- YMM upper halves, x87 and MXCSR are not saved.
- Anvil runs a copy of SafetyHook 0.7's stub, so a later SafetyHook cannot change the ABI: one context save for all mid hooks at an address and the block replacement. One copy serves every address; each address enters it through its own 24-byte thunk that pushes the address's state as `rip`, which the dispatch loop replaces with the resume address before any callback runs.
- A lighter, volatile-only context is not offered (§17); the Unicode Patch port counts its text blocks' calls per frame to decide whether one is needed ([#104](https://github.com/happy-dwarf-team/anvil/issues/104#issuecomment-6407336807)).

### 8.6 The registry and the game's memory

- The change registry has one seam, `ChangeMemory` (`src/core/change_memory.hpp`). `ChangeRegistry` is the model: which changes exist, how they chain and what each site should hold. It reads the game's bytes, fills stubs that no thread runs yet and writes a new link's own `next` or `previous` (§8.1). Everything else done to the process is behind the seam: a request's writes and the stopped threads (§8.4), page protections, executable memory near the image, and the trampolines SafetyHook builds. The registry asks for one write into a trampoline, while it is fresh and no thread can be in it: the jump to a call stub (§8.3).
- A request reaches the memory as one `WritePlan`: the code writes, each with what happens to a thread that stands inside its bytes, the game's pointer slots, and the stores to Anvil's own stubs and callback lists. The memory makes all of it or none, and names the write that failed; the registry then puts its records back as they were.
- In the game the memory is the process's own (`make_process_memory`). A test gives the registry another one, which records each plan or refuses it, so what a request writes and what a refused one leaves behind are tested without stopping a thread.
