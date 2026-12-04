# Anvil design: performance budgets

Part of the [Anvil design](../design.md), whose index lists every file and section. Words in **bold** at first use are defined in [GLOSSARY.md](../../GLOSSARY.md).

## 17. Performance budgets

Decided in [Performance budgets and how the lab measures them](https://github.com/happy-dwarf-team/anvil/issues/20).

| Quantity | Budget |
| --- | --- |
| Core start-up, no plugins (entry point → end of loading) | ≤ 20 ms; no difference in `Running application` detectable within the spread |
| Same with `anvil-game` and `anvil-overlay` | ≤ 50 ms |
| Function hook, call redirect: first / each further link | ≤ 2 ns / ≤ 2 ns |
| Mid hook, block replacement: first / each further link | ≤ 25 ns / ≤ 20 ns |
| Pointer swap, byte patch, import replacement | 0 |
| All changes of the standard plugins in a SIMULATION year | ≤ 0.5% |
| Memory: core / per change | ≤ 2 MB / ≤ 1 KB |
| An ImGui frame with plugin windows shown, per frame | ≤ 200 µs (two windows took 54–62 µs on the lab machine at 3440×1440, 8.6 ms in the frame that first draws CJK text) |

**Method**
- In-game impact is per-call cost × counted calls; the optional counters are enabled with `profile = true`.
- Microbenchmarks run in CI as a ±20% regression check. Binding numbers come from the lab: i9-13900KF, CPU4, median of ≥ 30.
- **Microbenchmarks** (`anvil_bench`, `bench/`; built with the project, not a ctest):
  - each case is a small function in scratch memory, changed through the change registry and called in a dependent loop. The cases are a plain call, a function hook and a call redirect with 1 and 8 links, a mid hook with 1 and 8 empty callbacks, and a block replacement next to the block's own code. The parser cases parse and resolve a typical set (10 `plugin.toml`, a 48-symbol `symbols.toml`);
  - repetitions interleave the cases; each case reports the median in ns per call;
  - a first link = 1 link − the unchanged code; each further link = (8 links − 1 link) / 7.
- **CI gate** (`bench/check-regression.ps1`):
  - Runners differ in CPU model and clock, so the gate never compares nanoseconds. It compares each case's ratio to the plain call of the same run.
  - It compares only against a baseline from the same CPU model: `bench/baseline-ci.json` keeps one entry per runner CPU.
  - Each case takes its lowest ratio of three runs. The baseline keeps the highest ratio seen on that CPU, because a short path can differ by almost 20% between two processes on the same runner (code placement). A case more than 20% slower than its baseline fails the build. A case more than 20% faster prints a notice to lower its baseline.
  - On a CPU model without an entry the gate prints the entry to add and does not fail.
  - A baseline is raised only with a reason in the pull request.
- **Lab:** `bench/run-lab.ps1` runs `anvil_bench` pinned to CPU4 at high priority, with ≥ 30 repetitions and EU4 closed, and checks the budgets above.
- **Memory** (`anvil_bench --memory`; in the lab `bench/run-lab.ps1 -Memory`, which exits 1 over a budget; CI only runs it, as the bytes depend on the Windows build):
  - The budgets count commit charge (`PrivateUsage` of `PROCESS_MEMORY_COUNTERS_EX`). The result also gives the busy heap bytes (`HeapWalk` over every process heap, without the heap's headers) and the committed private executable pages (Anvil's stubs, SafetyHook's trampolines) apart.
  - **Core:** a child process runs the real `anvil::startup()` on a game folder with the shipped `anvil.toml`, no plugins and an empty EU4 user folder (named by the folder's `userdir.txt`, so no playset of the machine's player and none of its mods' plugins count, #461), and compares itself before the call and after the main-phase thread has ended. That covers the runtime, the change registry, the ServiceBus, the log, the settings, safe mode, the gameplay policy, the build table lookup, and crash capture with its helper thread and heap probe (their committed stacks; the 512 KB and 64 KB reservations are reported, not counted) and the DLLs it loads (`dbghelp.dll` and its dependencies, listed with their sizes; their writable pages count). The game may already have some of those DLLs loaded, so the number is an upper bound.
  - `version.dll`'s image is not private memory. Its writable sections (from its headers; mostly the crash writer's static buffers) are added to the core; its code and read-only data are file-backed and shared, so `SizeOfImage` is reported but not budgeted. This is the method of record for the core budget: start-up private bytes plus `version.dll`'s writable sections, without its image.
  - Not in the core number: what the static CRT of `version.dll` allocates before `AnvilEntry`, the transient buffers of the `eu4.exe` SHA-256 check after loading, and a thread-pool worker that loading `dbghelp.dll` sometimes starts (about 40 KB, named in `other_threads_added` when it is in the measurement).
  - **Per change:** for each kind, 1000 changes of one owner at 1000 distinct sites of a synthetic image (functions in executable scratch memory, a PE header with 1000 imports for import replacements), with a snapshot every 100 changes. Bytes per change are the slope of a least-squares line, so a stub arena or a vector's growth counts by its share. The plugin's own memory (its `next` pointers) exists before the first snapshot. Each kind reports the executable bytes per change apart; the budget is the total. Each kind runs in its own child process: in one process, heap commit one kind left behind or a commit step it ended on landed on the next kind's slope (a block replacement read about 1645 B right after the mid hooks, about 1450 B alone).
  - Mid hooks and block replacements fit the same 1 KB since 1.1 (#90). 1.0 used about 1520 B and 1540 B: each code site with them had its own executable context stub (391 B) and about 774 B and 791 B of heap in 12 blocks. Now the context stub is shared (each address adds a 24-byte thunk), a change keeps its label and symbol in one block, a dispatch list is one block, and a site keeps its few original bytes in place (heap about 638 B and 653 B in 9 blocks). About 270 B of a code site's heap is SafetyHook's own: the `InlineHook` object (168 B), its copy of the stolen bytes, and, while Anvil still wrote the jump under SafetyHook's traps (before anvil#711), a node of its thread-trap map (96 B) for every hooked address.
  - **A change put in and taken out again** keeps its record, because a handle is the record's place in the registry's list, and its stub, which a thread still inside its detour may read. One cycle at one site costs about 190 B for a function hook, 210 B for a byte patch and 290 B for a mid hook (20,000 cycles each, the same method). A plugin that toggles its hooks grows by that much: anvil-script-profiler, with three function hooks, by about 0.6 KB per span.
- Start-up: `anvil.log` times everything from `AnvilEntry`: `resolved … at`, `early phase done at`, and `plugins loaded at`, which is the end of the core start-up; `game ready at` follows `anvil-game.ready`.
- Start-up follows the lab procedure, with ≥ 5 runs per variant. The start-up budgets apply to a usual start, with Anvil and the plugins already installed by an earlier start: the lab installs once, starts the game once without measuring, then measures each further start of the same installation.
- The first start after the DLLs were copied is reported apart and has no budget. Loading a freshly written plugin DLL took about 27–30 ms in the 1.3.0 lab run, against about 0.5 ms on later starts of the same installation (probably an antivirus scan of the new file; not verified) (EU4 engine lab, `docs/anvil-1.3-budgets.md`).
- SIMULATION A/B through Tongs, with ≥ 5 valid trials, guards only against ≥ 2% regressions.

Exceeding a budget blocks the release and any change to stubs, chains or core start-up.

**Call counters** (`profile = true` in `anvil/anvil.toml`, default `false`)
- Every function hook, call redirect, mid hook and block replacement requested while it is on counts its calls in its own atomic 64-bit counter, one per cache line.
- Function hooks and call redirects:
  - The chain enters the link through a 32-byte counting stub: `push rax; mov rax, counter; lock inc qword [rax]; pop rax; jmp detour`.
  - Flags are dead at a function entry and at a call, so the stub only saves `rax`.
  - The link's own `next` is unchanged.
- Mid hooks and block replacements: the shared context stub calls a counting copy of the dispatch loop, which counts each callback it calls. A callback skipped because an earlier mid hook changed `rip` is not counted.
- Off, none of this exists: chains enter detours directly and the context stub calls the plain dispatch loop. The setting is read at start-up.
- Pointer swaps, byte patches and import replacements are not counted: their cost is 0 (see the table above).
- **Report:** when the process exits, `anvil.log` gets one line per counted change under its plugin's id (at info level), e.g. `calls: function hook rva 0x8024D0 [speed_object]: 1234 calls`.
  - Removed changes that saw calls are included.
  - The report is written when the game calls `ExitProcess` (its C runtime does when `main` returns: the menu's Exit, `SDL_QUIT`), through the core's own replacement of that import of `eu4.exe`, before Windows stops the other threads and detaches the DLLs. `DLL_PROCESS_DETACH` is only the fallback: in the lab a DLL that detaches before Anvil ended the process there (a graphics driver behind the Epic overlay's detach, [#164](https://github.com/happy-dwarf-team/anvil/issues/164)). The same exit work puts the safe-mode count back for an exit before readiness (§10).
  - The report never waits for a lock: if another thread holds one, the report is skipped with a warning.
  - A process that is terminated (rather than exiting) writes no report.
