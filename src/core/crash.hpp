#pragma once

#include "crash_report.hpp"

#include <windows.h>

#include <filesystem>
#include <string>

struct AnvilControlCrashScope;  // src/control/anvil_control.h

namespace anvil::crash {

// Crash capture (design §12). Installed once per process at the entry point:
//
//  - A vectored handler records fatal-looking exceptions (first chance) in
//    memory: no IO, no allocation, the last 8. On a stack overflow it also
//    hands the exception to the helper thread (below), because the crashed
//    thread may have no stack left for the filter.
//  - An unhandled-exception filter ahead of EU4's: Anvil sets it before the
//    game's C runtime starts and replaces eu4.exe's import of
//    SetUnhandledExceptionFilter. The game's own calls (its C runtime, its
//    crash reporter) then only record their filter as Anvil's next one and get
//    back the one they replaced, so Anvil's filter stays on top: it has the
//    report written, then calls the game's filter and returns what that
//    returns. A filter set through another module's import is detected when
//    the game is ready (anvil-game.ready) and logged (check_filter).
//  - A helper thread, started here with its own stack, writes every report
//    while the crashed thread waits, so a crash with little stack or a broken
//    heap is still written. After the report it adds a small minidump and
//    names it in the report. A later crash gets a report of its own, up to 4
//    a process; a crash while a report is written waits for it and gets none,
//    and a crash once the process exits gets none.
//  - A helper process (anvil-crash.exe, ADR 0022), which the helper thread
//    starts: it writes the minidump from outside the crashed process, which
//    needs nothing of the game's heap or loader lock, and records in the
//    start journal how the game ended when Anvil could not (killed, or a
//    crash that ended the process). The helper thread asks it for the dump
//    and waits at most kHelperDumpMs; without it (not started, gone, no
//    answer), the helper thread writes the dump itself, as before the helper
//    process, with the minidump writer it loaded and its own pending file.
//
// Reports go to <crash_dir>/<time>.json, .txt and .dmp; the last 10 are kept.
// While the process runs, the minidump file waits as
// pending-<pid>.helper.dmp (the helper process's) or pending-<pid>.dmp (the
// helper thread's, only without the helper process), which is deleted when
// its process ends unless a crash kept it. Not caught: __fastfail and /GS
// failures (they bypass both handlers), TerminateProcess, and exceptions a
// frame handler of the game catches first.
struct Setup {
    std::filesystem::path crash_dir;  // anvil/crashes
    std::filesystem::path log_file;   // anvil.log: its end goes into the report
    HMODULE image = nullptr;          // whose import of SetUnhandledExceptionFilter is replaced (eu4.exe)
    CrashSources sources;             // what addresses are attributed against
    const char* anvil_version = "";
    LARGE_INTEGER start{};            // time 0 of "seconds since start"
    unsigned unfinished_starts = 0;   // from the start journal (safe_mode.hpp)
    bool safe_mode = false;
    std::string start_id;             // this start's id in the journal: reports carry it
    // anvil-crash.exe, started for this process; empty: no helper process.
    std::filesystem::path helper;
    std::filesystem::path anvil_dir;  // where the helper process finds the start journal
    DWORD helper_dump_ms = 15000;     // how long a report waits for the helper process's minidump
};

// False (with `error`) when a part could not be set up; the rest still works.
// A second call does nothing.
bool install(const Setup& setup, std::string& error);

// The plugins of this start, once the plugin set is made (it comes after
// install, before any plugin's code runs); reports name them from then on.
void attach_plugins(const PluginSet* plugins);

// A stack overflow on a thread reaches the handlers only when the CPU state
// Windows saves with the exception fits in the stack left after the overflow:
// about 12 KB with the default guarantee. That holds the 1.7 KB of AVX and
// the 3.2 KB of AVX-512, but not the 11.5 KB where the host enables AMX: there
// Windows ends the process before any handler runs. The game's main thread
// gets 64 KB at install; its other threads get thread_guarantee() from
// version.dll's DllMain when they start (guard_thread).
//
// The guarantee a thread needs for an exception context of `context_bytes`
// (with every extended state): 0 where the default holds it (8 KB or less),
// otherwise the context and 8 KB for the dispatch and Anvil's handlers,
// rounded up to whole pages (20 KB for AMX's 11.5 KB).
ULONG thread_guarantee_for(DWORD context_bytes);

// thread_guarantee_for this host's exception context. 0 where Windows has no
// InitializeContext2 (before build 20348, which has no AMX either).
ULONG thread_guarantee();

// Gives the calling thread `guarantee` (when not 0) if its stack reservation
// is at least 256 KB; a smaller stack would lose too much of its room.
// Whether it did.
bool guard_thread(ULONG guarantee);

// The game is ready: later reports say "after game_ready".
void set_game_ready();

// How far the start has come (the start journal's stage, safe_mode.hpp):
// reports name it by `key`, as the journal writes it, and in their text by
// `words`. `stage` is a static object; reports read it whole.
struct StageText {
    const char* key;
    const char* words;
};
void set_stage(const StageText* stage);

// A report was written (or is being written) in this process. Such a start
// is not clean even when the game goes on: EU4's handler may let the process
// run after a crash on another thread.
bool reported();

// A report was written, or a fatal-looking exception came in the last 30
// seconds (one the game's own handler caught before exiting). The start
// marker uses it at exit: such an exit is not clean.
bool crashed();
// The helper thread has finished its own start (tests wait for it).
bool helper_ready();

// Anvil's own exit began (from the game's ExitProcess or DLL_PROCESS_DETACH),
// and whether it wrote this start's end in the journal: the helper process
// then leaves the journal alone, or writes the end Anvil could not.
void set_exit(bool journal_ended);

// The helper process's id, once it has its minidump writer and file; 0
// before, and without one (tests wait for it to end).
DWORD helper_process_id();

// Whether Anvil's filter is still the process's top-level filter. When another
// module replaced it, the replacement stays (it was installed later and
// usually chains to the filter it replaced) and `by` names its address.
bool check_filter(std::string& by);

// A plugin's note in every later report (anvil.control set_crash_note,
// anvil#426): the helper thread calls it, guarded, after the report is first
// written, with the crashed thread's context and stack, and the report shows
// its lines under the plugin's id. One note per plugin (its handles share it,
// the last one set counts), kNoteMax plugins; a null `note` removes the
// plugin's note, and the plugin keeps its slot. False for a handle without a
// plugin, or when every slot is held by another plugin. The note is called
// only while its plugin is loaded or loading.
constexpr size_t kNoteMax = 4;
using NoteFn = size_t (*)(void* context, const AnvilControlCrashScope* scope, char* out, size_t capacity);
bool set_note(const AnvilPlugin* handle, NoteFn note, void* context);

}  // namespace anvil::crash
