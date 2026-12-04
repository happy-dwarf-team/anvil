# The crash helper process: the minidump from outside the game, and how a start ended

Status: **accepted** (2026-12-03). The [amendment of 2026-12-04](#amendment-an-end-from-outside-before-the-main-menu-is-a-failed-start-2026-12-04), accepted and built for 1.29.0, replaces point 6 and adds the session's end to point 5: an end from outside before the main menu is a failed start, one Windows caused as it ended the session is not.

Anvil writes its crash report on a helper thread inside the game (design §12). The report needs no allocation, but the minidump does: `MiniDumpWriteDump` of the own process allocates on the process heap and takes the loader lock. A crash inside `HeapAlloc` on a corrupted heap holds the heap's lock (anvil#458), so since 1.26 such a crash gets its report and no minidump ("the process heap was locked at the crash"). A dump written from inside a broken process is also the least trustworthy part of the report. Separately, the start journal (design §10, the safe start) has an end it could not record: a game killed from outside writes nothing, and the next start sees an end nobody saw (`unknown`), which before the main menu counts as a failed start. This ADR decides how Anvil gets both from a second process, and what it costs.

How to read the evidence. **[code]**: read in this repository. **[test]**: the child-process tests of `tests/crash_tests.cpp`. **[live]**: seen in the game, in this feature's pull request. **[hypothesis]**: not checked.

## Decision

1. **`anvil/anvil-crash.exe` ships with Anvil.** It is built from `src/core/crash_helper_main.cpp`, installed by the `anvil` component next to `anvil.toml`, so it is in the release zip, its `SHA256SUMS.txt` and the package the Manager carries and installs, repairs and removes with the other files of the package (its plan works from the package's file list). The zip's build provenance attestation covers it. It is a Windows-subsystem program with no window.
2. **The crash capture starts it once per game process**, from the helper thread as that thread starts (not the game's main thread, so the start-up path does not wait for `CreateProcessW`). It gets four handles and nothing else (`PROC_THREAD_ATTRIBUTE_HANDLE_LIST`): the game process (query, read memory, duplicate handles, wait), a page of shared memory (`crash_channel.hpp`), an event for a request and one for the answer; and on its command line the crash folder, the anvil folder and the start's id. It runs as the game's child, in the game's job, with the game's user, and ends when the game ends.
3. **At a crash the minidump comes from it.** The helper thread writes the report as before, runs the plugins' notes, then asks the helper process for the dump: the crashed thread's id, its `EXCEPTION_POINTERS` in the game's memory (`ClientPointers`) and the report's name. The helper process writes the same small minidump as before (`MiniDumpNormal` with thread info and unloaded modules) into its own pending file, `pending-<pid>.helper.dmp` (deleted on close unless kept), keeps it as `<time>.dmp` and answers. Asking needs no allocation and no lock in the game, so the dump comes even with the heap locked. The report says who wrote it: `"minidump_by": "helper_process"` or `"game_process"`, and "written by Anvil's crash helper process" or "written in the game's process" in the text.
4. **Today's path is the fallback.** The helper thread waits for the answer at most 15 s (`helper_dump_ms`), and less when the helper process ends. Without a helper process (the file is missing, `CreateProcessW` failed, a job forbids child processes), when it is not ready, when it has ended or when it does not answer in time, the helper thread writes the dump itself as before: the minidump writer loaded at its start, the file `pending-<pid>.dmp` (opened at its start when there is no helper process, at the crash otherwise), only while the heap is free. Everything after the dump (pruning, the log line) is as before.
5. **When the game has ended, it records the end Anvil could not write.** The shared page carries the crash reports claimed, the time of the last fatal-looking exception, whether Anvil's own exit began and whether Anvil wrote the start's end. When Anvil did not write it, the helper process sets the start's entry in the journal: `crash` after a report, a fatal-looking exception in the last 30 s, or an exit code that is an exception's (`0xC…`, Windows ending the process for an unhandled exception or a fail-fast); `clean` when Anvil's exit began; otherwise `outside`. The game's own quit runs Anvil's exit (from its replacement of the game's `ExitProcess` import, anvil#164), so `outside` is a process ended by another program, or one that ended without its `ExitProcess`. *(The amendment's A2 adds `session_end`, ahead of the exit code.)* It changes only that start's entry and only from `running` or `unknown`, under a named mutex per anvil folder that each start also takes while it reads and writes the journal at its begin (`journal_lock_name`).
6. *(Replaced by the amendment, A1 and A2.)* **What `outside` means for safe mode stays as decided in design §10:** an end from outside before the main menu neither counts nor resets the count, after it the start passed. A game killed while its plugins load is not a failed start any more, as a load the player ended is not a crash; a hang the player ends looks the same, so two hangs before the menu no longer lead to safe mode.

## Coexistence with the game's crash reporter

[code] Anvil's filter runs before EU4's, and the crashed thread waits for Anvil's report, dump included, before it calls EU4's filter, which starts `CrashReporter.exe`. So the helper process has finished its dump before the game's reporter starts; they never read the game at the same time, and the helper process leaves the game's threads as `MiniDumpWriteDump` leaves them (it suspends them while it reads and resumes them). The helper process does not touch `CrashReporter.exe`, its files or its upload; it stays until the game process ends, like the reporter's own wait, and keeps no file of the game open. Lab scripts that close a crashed game's `CrashReporter.exe` find it by name, not as any child of the game.

## What it costs

- One process per game start: a few MB of private memory, no CPU while it waits (two waits), started off the game's main thread. [hypothesis] `CreateProcessW` takes 5–30 ms on Windows and more under Wine; the start-up budget of design §17 is measured from the main thread and does not include it.
- At a crash: the dump as before, with the round trip of two events. When the helper process hangs mid-dump (it never has in the tests), the game's threads may stay suspended; the crashed thread's 30 s wait still bounds Anvil's part.
- Under Wine/Proton the helper process runs as any Windows program; Wine's `MiniDumpWriteDump` of another process is less complete, and a failed dump falls back to the game's process.

## Considered and not taken

- **Starting the helper only at the crash.** `CreateProcessW` in a crashed process allocates and takes the loader lock: the case that needs the helper most could not start it.
- **Keeping the dump in the game and only adding the journal's end.** The heap-locked crash would still lose its dump.
- **Writing the start's end into a file of its own** (one per start) instead of the journal under a mutex: one more kind of file for every reader of the journal (the Manager, `anvil check --game`).

## Amendment: an end from outside before the main menu is a failed start (2026-12-04)

Status: **accepted** (2026-12-04) by the maintainer, for 1.29.0, and built with it. It replaces point 6, adds to point 5, and changes design §10 and the glossary's *failed start*; the overlay's safe start notices follow from it (below).

**What point 6 did.** Since the helper process records `outside`, a game ended from outside before the main menu was neither a failed start nor a reset. Before it (1.28), such a start was unfinished, and it counted. The helper process sees only that another program ended the game: a load the player stopped and a hang the player ended look the same. Under point 6, a game that hangs before the menu at every start, and that the player ends each time, never led to a safe start, which is the case safe mode is for.

### Decision

A1. **An end from outside before the main menu is a failed start.** `outside` before the main menu counts as `unknown` does; at the menu or after it the start passed, as before. The cost: a player who ends the game twice in a row while it loads, for any reason, gets one safe start. Its notice says the last starts failed and that the next start loads every plugin again, and it lasts one start.

A2. **An end the Windows session caused is not.** When the game ended without its own exit while Windows was ending the session (shut down, restart, sign out), the helper process records the new end `session_end`, which counts as `clean` does: before the menu neither a failed start nor a reset, after it a passed start. It asks `GetSystemMetrics(SM_SHUTTINGDOWN)` when it sees the game end. A crash report or a fatal-looking exception in the last 30 s still make the end `crash`, and Anvil's exit begun still makes it `clean`; the session goes before the exit code, which is not a crash's when Windows ended the process. So that the helper process still runs when the game ends, it sets its shutdown level to 0x100 with `SetProcessShutdownParameters`, the last level of the applications' range: Windows ends a session's processes from the highest level down. [code] `eu4.exe` imports neither `SetProcessShutdownParameters` nor `ShutdownBlockReasonCreate`, so the game keeps the default level, 0x280, and is ended before the helper process.

### What it changes in the decision above

- Point 5: the helper process records `session_end` as well (A2), and checks the session before the exit code.
- Point 6: replaced by A1 and A2.
- [Design §10](../design/10-load-order-and-failure-policy.md#10-load-order-and-failure-policy), the start journal and a failed start; the glossary's *failed start*.
- **The overlay's safe start notices** named the newest crash report in one sentence. After two starts ended before the menu, which write no report, that is an older crash, not why this start is safe. `anvil.control`'s `AnvilControlCrash` gains `of_failed_starts` (appended within v2): the report was written by a failed start this start counted. The notices name the crash only then. The words "the last {0} starts failed" stay true: those starts are failed starts under A1.

### Compatibility

- **The start journal** gets one new end, `session_end`. An Anvil before it leaves out a line it does not know, so after a downgrade that start is not counted: the same as `session_end` before the menu, and no reset after it.
- **`anvil.control`**: `previous_crash` now fills the struct only as far as its `size` says, as the other reads do; it wrote the whole struct before.

### Considered options

- *Keep point 6.* Rejected by the maintainer: two hangs before the menu would never lead to a safe start.
- *Tell a hang from a stopped load*, for example by whether the game's window answered messages in its last seconds (`IsHungAppWindow`). Not taken: it needs a measure of how long a loading game may not answer, which nobody has, and a load stopped while the window did not answer would still count.
- *Watch for `WM_QUERYENDSESSION` and `WM_ENDSESSION`* in a hidden window of the helper process or in the game's window procedure. Not taken: the helper process would get them at its own shutdown level and be ended right after them; the game's window procedure is not Anvil's before the overlay hooks it, and a loading game may not answer. `SM_SHUTTINGDOWN` needs no window.

### Limits

- [test] The child-process tests set the session's end through a test variable of the helper process (`ANVIL_CRASH_TEST_SESSION_ENDING`) and check its end in the journal. [hypothesis] No session was ended for A2: not on CI's runners, whose job would end with it, and not on the lab's machine. If Windows ends the helper process first all the same, the next start reads the start as `unknown`: a failed start before the menu, as without A2.
- Closing the game through the Restart Manager (an installer that closes running programs) does not end the session: the end is `outside`.
- Before the helper process starts, or without it, an end from outside stays `unknown`, which counts as before.
