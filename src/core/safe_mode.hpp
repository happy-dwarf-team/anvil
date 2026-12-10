#pragma once

#include "crash_history.hpp"

#include "i18n/message.hpp"
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil {

// The start journal and safe mode (design §10, §12).
//
// The journal, anvil/data/anvil/start-journal.txt, holds the last starts that
// loaded the core: for each, how far it came and how it ended. Each start adds
// itself at the beginning and records each stage it reaches; it is written
// whole each time, through a flushed temporary file that replaces it.
//
// A start failed when it crashed before a game was running (a crash report,
// or a fatal-looking exception right before its exit), or ended before the
// main menu without its own exit: ended from outside (killed), or unseen
// (hung, or a crash no report caught). A start the player closed, or one that
// ended with the Windows session, before the main menu neither counts nor
// resets the count; a start that reached the main menu without failing resets
// it. After kSafeModeAfter failed starts in a row:
//
//  - when a crash of those starts was in a plugin's own code or change, only
//    those plugins are left out (a safe start with plugins off);
//  - otherwise, or when that start failed too, only the standard plugins load
//    (safe mode), minus one a crash was in.
//
// Safe mode lasts one start: the next one loads every plugin again.
inline constexpr unsigned kSafeModeAfter = 2;
inline constexpr size_t kJournalKept = 8;  // starts the journal keeps

// How far a start came, in order.
enum class StartStage : uint8_t {
    loader,         // the core starting, before any plugin
    early_plugins,  // loading the early plugins
    main_plugins,   // loading the other plugins, until the game is ready
    menu,           // the main menu is up (anvil-game.ready)
    loading,        // the menu went away and no game runs yet: a save or a new game loading
    in_game,        // a game runs (anvil-game.session)
};
// How a start ended.
enum class StartEnd : uint8_t {
    running,      // not yet: the process runs, or ended unseen until the next start looked
    clean,        // the process exited without a crash
    crash,        // a crash report, or a fatal-looking exception right before the exit
    outside,      // ended from outside the process (Task Manager, a launcher), without a crash
    unknown,      // ended unseen: no exit, no report
    session_end,  // ended from outside as Windows ended the session (shut down, restart, sign out)
};
// How a start was made safe.
enum class SafeStart : uint8_t {
    none,
    plugins_off,  // the plugins a crash was in were left out
    all_off,      // safe mode: only the standard plugins
};

const char* stage_key(StartStage stage);
const char* stage_words(StartStage stage);  // for a report's text
std::optional<StartStage> parse_stage(std::string_view key);
const char* end_key(StartEnd end);
const char* safe_key(SafeStart safe);

struct JournalEntry {
    std::string start;  // start_id of its process
    StartStage stage = StartStage::loader;
    StartEnd end = StartEnd::running;
    SafeStart safe = SafeStart::none;
    std::string report;  // the name of its crash report, once found
};

// "<pid>-<process creation time as 16 hex digits>": unique while the system
// runs and after, and enough to ask whether the process still runs.
std::string start_id(DWORD pid, const FILETIME& created);
std::string current_start_id();
// Whether the process of `start` still runs (another game, or this one).
bool start_running(const std::string& start);

// The journal's text and back. Lines it does not know are left out.
std::vector<JournalEntry> parse_journal(std::string_view text);
std::string journal_text(const std::vector<JournalEntry>& journal);
// One entry's line, for StartJournal's writes: at most kLineMax bytes.
inline constexpr size_t kLineMax = 256;
size_t journal_line(const JournalEntry& entry, char* out, size_t capacity);

// The reports of anvil/crashes, read when a start asks for them.
class CrashReports {
public:
    explicit CrashReports(std::filesystem::path crash_dir) : dir_(std::move(crash_dir)) {}
    const CrashSummary* by_name(const std::string& name);
    // The newest report a start wrote, or nullptr.
    const CrashSummary* by_start(const std::string& start);

private:
    struct Loaded {
        std::string name;
        std::optional<CrashSummary> summary;
    };
    const Loaded& load(const std::string& name);
    std::filesystem::path dir_;
    std::optional<std::vector<std::string>> names_;
    std::vector<Loaded> loaded_;
};

// Settles what the journal could not know: a start still `running` whose
// process is gone ended with a crash when it wrote a report, else unseen
// (unknown); a start that ended with a crash gets its report's name.
void resolve_journal(std::vector<JournalEntry>& journal, CrashReports& reports,
                     const std::function<bool(const std::string&)>& running = start_running);

// Failed, neither, or reached the menu (see above).
enum class StartVerdict { failed, neutral, passed };
StartVerdict judge_start(const JournalEntry& entry, const CrashSummary* report);

struct StartRecord {
    unsigned unfinished = 0;  // failed starts in a row before this one
    bool safe_mode = false;   // only the standard plugins load
    bool plugins_off = false;  // only the plugins a crash was in are left out
    // The reports of those failed starts, newest first: a plugin one of them
    // was in (crash_in_plugin) is left out of a safe start.
    std::vector<CrashSummary> crashes;
    SafeStart safe() const {
        return safe_mode ? SafeStart::all_off : plugins_off ? SafeStart::plugins_off : SafeStart::none;
    }
};

// The start after a resolved journal (oldest first).
StartRecord decide_start(const std::vector<JournalEntry>& journal, CrashReports& reports);

// The next start as the journal and the reports say, without adding one:
// what the Manager and anvil check --game say. StartJournal::begin decides
// the same way.
StartRecord read_start_record(const std::filesystem::path& anvil_dir);

// The standard plugins that still load in safe mode: anvil-game and
// anvil-overlay, so the overlay can explain it (design §10, #58).
bool loads_in_safe_mode(std::string_view id);

// Why a plugin is left out of a safe start: one of `crashes` (the reports of
// the starts that led to it) was in the plugin's own code or in its change,
// so loading it again could end this start the same way. Empty when it loads.
i18n::Message safe_mode_exclusion(std::string_view id, const std::vector<CrashSummary>& crashes);

// The plugins `crashes` were in (crash_in_plugin), each once.
std::vector<std::string> crash_plugins(const std::vector<CrashSummary>& crashes);

// How a start ended, as its crash helper process (anvil-crash.exe, ADR 0022)
// records it once the game has ended without writing its own end: the entry
// of `start` gets `end` when it is still running or unknown. Read, changed and
// written under the journal's lock (journal_lock), which StartJournal::begin
// takes too. False when the journal has no such entry or cannot be written.
bool record_end(const std::filesystem::path& anvil_dir, const std::string& start, StartEnd end);

// The named mutex that orders the journal's whole-file changes between a
// start's begin and an earlier start's helper process: one per anvil folder.
std::wstring journal_lock_name(const std::filesystem::path& anvil_dir);

// This start's entry in the journal. The stages and the end are written from
// the runtime's threads and at exit (from the game's ExitProcess or from
// DllMain): those writes take no allocation and no lock but their own and the
// journal's named mutex, under which each re-reads the file and replaces only
// its own line, so two games of one anvil folder keep each other's lines.
class StartJournal {
public:
    // Reads and resolves the journal, decides this start and writes the
    // journal with this start added (as `start`). An older
    // unfinished-starts.txt counts as that many failed starts and goes.
    StartRecord begin(const std::filesystem::path& anvil_dir, const std::string& start);
    // This start reached `stage`. Stages up to the menu only go forward. The
    // journal keeps the furthest stage, written when it moves on; current()
    // follows the game past the menu, back to it and to loading too.
    void stage(StartStage stage);
    // The process exits: clean, or crash. Written once.
    void end(StartEnd end);
    bool active() const { return active_.load(); }
    // The stage in effect: what stage() last took.
    StartStage current() const { return current_.load(); }
    // The Win32 error of the last write of the journal, 0 when it was written:
    // with ERROR_ACCESS_DENIED the game cannot write in its own folder.
    unsigned long write_error() const { return write_error_.load(); }
    // The furthest stage this start reached, as the journal has it.
    StartStage furthest() const { return furthest_.load(); }

private:
    // Writes this start's line under the journal's lock. `reread`: the other
    // lines as the file has them now (another game's start or an earlier
    // start's helper process may have written them since begin); otherwise,
    // and when there is no file, as begin left them.
    void write(bool reread);
    // The journal file's bytes now, in read_ (ok); none when there is no file
    // or it is larger than read_ (begin's copy stands in); failed when it
    // exists and stays unreadable for 250 ms (the write is skipped).
    enum class Reread { ok, none, failed };
    Reread read_now(std::string_view& out);
    static constexpr size_t kReadMax = 64 * 1024;  // as load_journal reads it
    std::wstring file_;
    std::wstring temporary_;
    std::wstring lock_name_;
    std::string before_;  // the earlier entries' lines, as begin resolved them
    std::string read_;    // read_now's buffer, allocated at begin
    JournalEntry entry_;
    SRWLOCK lock_ = SRWLOCK_INIT;
    std::atomic<bool> active_{false};  // added, not yet ended
    std::atomic<unsigned long> write_error_{0};
    std::atomic<StartStage> current_{StartStage::loader};
    std::atomic<StartStage> furthest_{StartStage::loader};
};

}  // namespace anvil
