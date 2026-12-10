#include "safe_mode.hpp"

#include "files.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <string>

namespace anvil {
namespace {

namespace fs = std::filesystem;

struct StageName {
    StartStage stage;
    const char* key;
    const char* words;
};
constexpr std::array<StageName, 6> kStages{{
    {StartStage::loader, "loader", "the loader starting"},
    {StartStage::early_plugins, "early_plugins", "loading the early plugins"},
    {StartStage::main_plugins, "main_plugins", "loading the plugins, before the main menu"},
    {StartStage::menu, "menu", "the main menu"},
    {StartStage::loading, "loading", "after the main menu, before a game was running (a save or a new game loading)"},
    {StartStage::in_game, "in_game", "a game running"},
}};

constexpr std::array<const char*, 6> kEnds{"running", "clean", "crash", "outside", "unknown", "session_end"};
constexpr std::array<const char*, 3> kSafes{"none", "plugins_off", "all_off"};

template <typename E, size_t N>
std::optional<E> parse_key(const std::array<const char*, N>& keys, std::string_view key) {
    for (size_t i = 0; i < N; ++i) {
        if (key == keys[i]) return static_cast<E>(i);
    }
    return std::nullopt;
}

// The count the loader kept before the journal (anvil/data/anvil/unfinished-starts.txt).
unsigned read_legacy_count(const fs::path& file) {
    const auto text = read_text_file(file, 64);
    if (!text) return 0;
    unsigned long value = 0;
    for (size_t i = 0; i < text->size() && (*text)[i] >= '0' && (*text)[i] <= '9'; ++i) {
        value = value * 10 + ((*text)[i] - '0');
        if (value > 1000) break;
    }
    return static_cast<unsigned>(value > 1000 ? 1000 : value);
}

fs::path journal_file(const fs::path& anvil_dir) { return anvil_dir / "data" / "anvil" / "start-journal.txt"; }
fs::path legacy_file(const fs::path& anvil_dir) { return anvil_dir / "data" / "anvil" / "unfinished-starts.txt"; }

// The journal as written, or, before there was one, the older count as that
// many starts that failed unseen.
std::vector<JournalEntry> load_journal(const fs::path& anvil_dir) {
    if (const auto text = read_text_file(journal_file(anvil_dir), 64 * 1024)) return parse_journal(*text);
    std::vector<JournalEntry> journal;
    const unsigned legacy = read_legacy_count(legacy_file(anvil_dir));
    for (unsigned i = 0; i < legacy && i < kJournalKept; ++i) {
        JournalEntry e;
        e.start = "legacy";
        e.end = StartEnd::unknown;
        journal.push_back(std::move(e));
    }
    return journal;
}

constexpr const char* kHeader =
    "# Anvil's start journal (docs/design.md, section 10): the last starts, oldest first. Written by the loader.\n";

constexpr std::array<std::string_view, 2> kSafeModePlugins{"anvil-game", "anvil-overlay"};

}  // namespace

const char* stage_key(StartStage stage) { return kStages[static_cast<size_t>(stage)].key; }
const char* stage_words(StartStage stage) { return kStages[static_cast<size_t>(stage)].words; }
std::optional<StartStage> parse_stage(std::string_view key) {
    for (const StageName& s : kStages) {
        if (key == s.key) return s.stage;
    }
    return std::nullopt;
}
const char* end_key(StartEnd end) { return kEnds[static_cast<size_t>(end)]; }
const char* safe_key(SafeStart safe) { return kSafes[static_cast<size_t>(safe)]; }

std::string start_id(DWORD pid, const FILETIME& created) {
    char id[48];
    std::snprintf(id, sizeof(id), "%lu-%08lX%08lX", pid, created.dwHighDateTime, created.dwLowDateTime);
    return id;
}

std::string current_start_id() {
    FILETIME created{}, exited{}, kernel{}, user{};
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    return start_id(GetCurrentProcessId(), created);
}

bool start_running(const std::string& start) {
    const size_t dash = start.find('-');
    if (dash == std::string::npos || dash == 0) return false;
    const unsigned long pid = std::strtoul(start.substr(0, dash).c_str(), nullptr, 10);
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) return false;
    FILETIME created{}, exited{}, kernel{}, user{};
    DWORD code = 0;
    const bool same = GetProcessTimes(process, &created, &exited, &kernel, &user) &&
                      GetExitCodeProcess(process, &code) && code == STILL_ACTIVE && start_id(pid, created) == start;
    CloseHandle(process);
    return same;
}

std::vector<JournalEntry> parse_journal(std::string_view text) {
    std::vector<JournalEntry> journal;
    while (!text.empty()) {
        const size_t eol = text.find('\n');
        std::string_view line = text.substr(0, eol);
        text.remove_prefix(eol == std::string_view::npos ? text.size() : eol + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        std::vector<std::string_view> words;
        while (!line.empty()) {
            const size_t space = line.find(' ');
            if (space != 0) words.push_back(line.substr(0, space));
            line.remove_prefix(space == std::string_view::npos ? line.size() : space + 1);
        }
        if (words.size() < 2 || words[0] != "start") continue;
        JournalEntry e;
        e.start = std::string(words[1]);
        bool known = true;
        for (size_t i = 2; i + 1 < words.size(); i += 2) {
            const std::string_view key = words[i], value = words[i + 1];
            if (key == "stage") {
                const auto stage = parse_stage(value);
                known = known && stage.has_value();
                if (stage) e.stage = *stage;
            } else if (key == "end") {
                const auto end = parse_key<StartEnd>(kEnds, value);
                known = known && end.has_value();
                if (end) e.end = *end;
            } else if (key == "safe") {
                e.safe = parse_key<SafeStart>(kSafes, value).value_or(SafeStart::none);
            } else if (key == "report") {
                e.report = std::string(value);
            }
        }
        if (known) journal.push_back(std::move(e));
    }
    return journal;
}

size_t journal_line(const JournalEntry& entry, char* out, size_t capacity) {
    const bool report = !entry.report.empty() && entry.report.size() < 96;
    const int n = std::snprintf(out, capacity, "start %.64s stage %s end %s safe %s%s%s\n", entry.start.c_str(),
                                stage_key(entry.stage), end_key(entry.end), safe_key(entry.safe), report ? " report " : "",
                                report ? entry.report.c_str() : "");
    return n > 0 && static_cast<size_t>(n) < capacity ? static_cast<size_t>(n) : 0;
}

std::string journal_text(const std::vector<JournalEntry>& journal) {
    std::string text = kHeader;
    char line[kLineMax];
    for (const JournalEntry& e : journal) text.append(line, journal_line(e, line, sizeof(line)));
    return text;
}

const CrashReports::Loaded& CrashReports::load(const std::string& name) {
    for (const Loaded& l : loaded_) {
        if (l.name == name) return l;
    }
    loaded_.push_back({name, load_crash_summary(dir_, name)});
    return loaded_.back();
}

const CrashSummary* CrashReports::by_name(const std::string& name) {
    if (name.empty()) return nullptr;
    const Loaded& l = load(name);
    return l.summary ? &*l.summary : nullptr;
}

const CrashSummary* CrashReports::by_start(const std::string& start) {
    if (start.empty()) return nullptr;
    if (!names_) names_ = crash_report_names(dir_);
    for (const std::string& name : *names_) {  // newest first
        const Loaded& l = load(name);
        if (l.summary && l.summary->start == start) return &*l.summary;
    }
    return nullptr;
}

void resolve_journal(std::vector<JournalEntry>& journal, CrashReports& reports,
                     const std::function<bool(const std::string&)>& running) {
    for (JournalEntry& e : journal) {
        if (e.end == StartEnd::running) {
            if (running(e.start)) continue;
            const CrashSummary* report = reports.by_start(e.start);
            e.end = report != nullptr ? StartEnd::crash : StartEnd::unknown;
            if (report != nullptr) e.report = report->name;
        } else if (e.end == StartEnd::crash && e.report.empty()) {
            const CrashSummary* report = reports.by_start(e.start);
            e.report = report != nullptr ? report->name : "-";  // looked for once
        }
    }
}

StartVerdict judge_start(const JournalEntry& entry, const CrashSummary* report) {
    switch (entry.end) {
    case StartEnd::running:
        return StartVerdict::neutral;  // its process still runs
    case StartEnd::crash: {
        // How far it had come when it crashed: the report says (the furthest
        // stage then, so a crash after a game ran passes); without one, as far
        // as the journal says. The journal's stage may be past the crash: the
        // game can go on after a crash on another thread.
        StartStage at = entry.stage;
        if (report != nullptr) at = parse_stage(report->stage).value_or(at);
        return at < StartStage::in_game ? StartVerdict::failed : StartVerdict::passed;
    }
    case StartEnd::unknown:
    case StartEnd::outside:
        // Killed, or hung and then killed: the two look the same (ADR 0022, A1).
        return entry.stage < StartStage::menu ? StartVerdict::failed : StartVerdict::passed;
    case StartEnd::clean:
    case StartEnd::session_end:
        return entry.stage < StartStage::menu ? StartVerdict::neutral : StartVerdict::passed;
    }
    return StartVerdict::neutral;
}

std::vector<std::string> crash_plugins(const std::vector<CrashSummary>& crashes) {
    std::vector<std::string> ids;
    for (const CrashSummary& crash : crashes) {
        for (const std::string& id : crash.plugins) {
            if (crash_in_plugin(crash, id) && std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
        }
    }
    return ids;
}

StartRecord decide_start(const std::vector<JournalEntry>& journal, CrashReports& reports) {
    StartRecord record;
    bool newest_failed_safe = false;
    for (auto it = journal.rbegin(); it != journal.rend(); ++it) {
        if (it->safe == SafeStart::all_off) break;  // safe mode lasts one start; counting starts again after it
        const CrashSummary* report = it->report == "-" ? nullptr : reports.by_name(it->report);
        const StartVerdict verdict = judge_start(*it, report);
        if (verdict == StartVerdict::passed) break;
        if (verdict != StartVerdict::failed) continue;
        if (record.unfinished == 0) newest_failed_safe = it->safe != SafeStart::none;
        ++record.unfinished;
        if (report != nullptr) record.crashes.push_back(*report);
    }
    if (record.unfinished >= kSafeModeAfter) {
        // The plugins the crashes were in go first; when that start failed
        // too, or no crash names a plugin, only the standard plugins load.
        if (!newest_failed_safe && !crash_plugins(record.crashes).empty()) {
            record.plugins_off = true;
        } else {
            record.safe_mode = true;
        }
    }
    return record;
}

StartRecord read_start_record(const fs::path& anvil_dir) {
    std::vector<JournalEntry> journal = load_journal(anvil_dir);
    CrashReports reports(anvil_dir / "crashes");
    resolve_journal(journal, reports);
    return decide_start(journal, reports);
}

bool loads_in_safe_mode(std::string_view id) {
    for (const std::string_view standard : kSafeModePlugins) {
        if (id == standard) return true;
    }
    return false;
}

i18n::Message safe_mode_exclusion(std::string_view id, const std::vector<CrashSummary>& crashes) {
    for (const CrashSummary& crash : crashes) {
        if (crash_in_plugin(crash, id)) {
            const std::string& summary = crash.summary.empty() ? crash.level : crash.summary;
            return i18n::Message("safe_mode_crash", {i18n::crash_message(crash.level, crash.plugins, summary), crash.name});
        }
    }
    return {};
}

std::wstring journal_lock_name(const fs::path& anvil_dir) {
    // FNV-1a of the folder's absolute path in lower case: the same folder
    // gives the same name to the game and to its helper process.
    std::error_code ec;
    std::wstring path = fs::absolute(anvil_dir, ec).lexically_normal().wstring();
    if (ec) path = anvil_dir.wstring();
    while (!path.empty() && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
    uint64_t hash = 14695981039346656037ull;
    for (wchar_t c : path) {
        hash ^= static_cast<uint64_t>(towlower(c == L'/' ? L'\\' : c));
        hash *= 1099511628211ull;
    }
    wchar_t name[64];
    std::swprintf(name, std::size(name), L"Local\\anvil-start-journal-%016llx", static_cast<unsigned long long>(hash));
    return name;
}

namespace {

// Holds the journal's named mutex while it lives; a writer that waited 2 s
// goes on without it rather than lose its own entry.
class JournalLock {
public:
    explicit JournalLock(const fs::path& anvil_dir) : JournalLock(journal_lock_name(anvil_dir)) {}
    // From a name made earlier: no allocation (a start's writes at exit).
    explicit JournalLock(const std::wstring& name) : mutex_(CreateMutexW(nullptr, FALSE, name.c_str())) {
        if (mutex_ == nullptr) return;
        const DWORD wait = WaitForSingleObject(mutex_, 2000);
        held_ = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
    }
    ~JournalLock() {
        if (held_) ReleaseMutex(mutex_);
        if (mutex_ != nullptr) CloseHandle(mutex_);
    }
    JournalLock(const JournalLock&) = delete;
    JournalLock& operator=(const JournalLock&) = delete;

private:
    HANDLE mutex_;
    bool held_ = false;
};

}  // namespace

bool record_end(const fs::path& anvil_dir, const std::string& start, StartEnd end) {
    JournalLock lock(anvil_dir);
    const auto text = read_text_file(journal_file(anvil_dir), 64 * 1024);
    if (!text) return false;
    std::vector<JournalEntry> journal = parse_journal(*text);
    bool found = false;
    for (JournalEntry& e : journal) {
        if (e.start != start) continue;
        found = true;
        if (e.end != StartEnd::running && e.end != StartEnd::unknown) return true;  // it wrote its own end
        e.end = end;
    }
    // The whole journal, through a flushed temporary file (the crash helper
    // process: allocating is fine there).
    std::string error;
    return found && write_file_atomic(journal_file(anvil_dir), journal_text(journal), error);
}

StartRecord StartJournal::begin(const fs::path& anvil_dir, const std::string& start) {
    std::error_code ignored;
    fs::create_directories(anvil_dir / "data" / "anvil", ignored);
    file_ = journal_file(anvil_dir).wstring();
    temporary_ = file_ + L".anvil-new";
    lock_name_ = journal_lock_name(anvil_dir);
    read_.assign(kReadMax, '\0');  // write's buffer, made here: later writes do not allocate
    // An earlier start's helper process may be recording that start's end.
    JournalLock lock(lock_name_);
    std::vector<JournalEntry> journal = load_journal(anvil_dir);
    CrashReports reports(anvil_dir / "crashes");
    resolve_journal(journal, reports);
    const StartRecord record = decide_start(journal, reports);
    if (journal.size() >= kJournalKept) journal.erase(journal.begin(), journal.end() - (kJournalKept - 1));
    before_ = journal_text(journal);
    entry_ = JournalEntry{};
    entry_.start = start;
    entry_.safe = record.safe();
    active_ = true;
    write(false);  // the journal as resolved and trimmed above, with this start added
    DeleteFileW(legacy_file(anvil_dir).c_str());
    return record;
}

void StartJournal::stage(StartStage stage) {
    AcquireSRWLockExclusive(&lock_);
    // Stages up to the menu only go forward. Past it the stage in effect
    // follows the game (a crash report's words say where it was), while the
    // entry and furthest() keep the furthest stage (a report's stage key): a
    // start that ran a game does not become a failed one by a crash after
    // it, back in the menu or loading another save (design §10).
    const StartStage now = current_.load();
    const bool back = stage < StartStage::menu && stage < now;
    if (active_ && stage != now && !back) {
        current_.store(stage);
        if (stage > entry_.stage) {
            entry_.stage = stage;
            furthest_.store(stage);
            write(true);
        }
    }
    ReleaseSRWLockExclusive(&lock_);
}

void StartJournal::end(StartEnd end) {
    // At exit a thread ExitProcess ended may have held the lock: then the
    // entry stays running and the next start settles it.
    if (!TryAcquireSRWLockExclusive(&lock_)) return;
    if (active_) {
        entry_.end = end;
        write(true);
        active_ = false;
    }
    ReleaseSRWLockExclusive(&lock_);
}

StartJournal::Reread StartJournal::read_now(std::string_view& out) {
    // A reader that shares nothing (a virus scanner) holds the file for a
    // moment: tried again for up to 250 ms, as the replace below is.
    const ULONGLONG until = GetTickCount64() + 250;
    HANDLE in = INVALID_HANDLE_VALUE;
    for (;;) {
        in = CreateFileW(file_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (in != INVALID_HANDLE_VALUE) break;
        const DWORD code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) return Reread::none;
        if ((code == ERROR_SHARING_VIOLATION || code == ERROR_ACCESS_DENIED) && GetTickCount64() < until) {
            Sleep(1);
            continue;
        }
        return Reread::failed;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(in, &size) || size.QuadPart < 0) {
        CloseHandle(in);
        return Reread::failed;
    }
    if (static_cast<unsigned long long>(size.QuadPart) > read_.size()) {
        CloseHandle(in);
        return Reread::none;  // no journal this Anvil wrote: begin's copy replaces it, as begin did
    }
    DWORD got = 0;
    const bool ok = ReadFile(in, read_.data(), static_cast<DWORD>(size.QuadPart), &got, nullptr) &&
                    got == static_cast<DWORD>(size.QuadPart);
    CloseHandle(in);
    if (!ok) return Reread::failed;
    out = std::string_view(read_.data(), got);
    return Reread::ok;
}

// Win32 only and no allocation: it runs at exit too, so it writes its
// buffers itself rather than through write_file_atomic, which allocates.
void StartJournal::write(bool reread) {
    char line[kLineMax];
    const size_t n = journal_line(entry_, line, sizeof(line));
    // Another game's start, or an earlier start's helper process, may have
    // changed the other lines since begin: they are taken as the file has
    // them now, under the journal's lock, and only this start's line is
    // replaced (or added at the end). Without the file, as begin left them.
    // The lock may be held by another game's begin, which reads crash
    // reports under it: this write then waits for it (2 s at most).
    JournalLock lock(lock_name_);
    std::string_view others = before_;
    if (reread) {
        std::string_view now;
        switch (read_now(now)) {
        case Reread::ok: others = now; break;
        case Reread::none: break;
        case Reread::failed:
            // begin's copy would undo the other lines; this entry's next
            // write, or its helper process, records it instead.
            return;
        }
    }
    const std::string_view id = std::string_view(entry_.start).substr(0, 64);  // as journal_line writes it
    size_t at = others.size(), after = others.size();
    for (size_t pos = 0; pos < others.size();) {
        const size_t eol = others.find('\n', pos);
        const size_t next = eol == std::string_view::npos ? others.size() : eol + 1;
        const std::string_view l = others.substr(pos, next - pos);
        constexpr std::string_view kStart = "start ";
        if (l.size() > kStart.size() + id.size() && l.substr(0, kStart.size()) == kStart &&
            l.substr(kStart.size(), id.size()) == id) {
            const char c = l[kStart.size() + id.size()];
            if (c == ' ' || c == '\r' || c == '\n') {
                at = pos;
                after = next;
                break;
            }
        }
        pos = next;
    }
    // A last line without its end of line would run into this start's line.
    const bool newline = at == others.size() && !others.empty() && others.back() != '\n';
    const HANDLE out =
        CreateFileW(temporary_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        write_error_ = GetLastError();
        return;
    }
    const auto put = [out](const char* data, size_t size) {
        DWORD written = 0;
        return size < MAXDWORD && (size == 0 || (WriteFile(out, data, static_cast<DWORD>(size), &written, nullptr) &&
                                                 written == size));
    };
    bool ok = put(others.data(), at) && put("\n", newline ? 1 : 0) && put(line, n) &&
              put(others.data() + after, others.size() - after);
    ok = ok && FlushFileBuffers(out);
    const DWORD failed = ok ? 0 : GetLastError();
    CloseHandle(out);
    if (!ok) {
        write_error_ = failed;
        DeleteFileW(temporary_.c_str());
        return;
    }
    // A reader (the Manager, anvil check --game, a virus scanner) holding the
    // journal makes the replace fail for a moment: tried again for up to
    // 250 ms, as write_file_atomic does. A lost stage or end would count this
    // start as failed.
    const ULONGLONG until = GetTickCount64() + 250;
    while (!MoveFileExW(temporary_.c_str(), file_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        if ((code == ERROR_ACCESS_DENIED || code == ERROR_SHARING_VIOLATION) && GetTickCount64() < until) {
            Sleep(1);
            continue;
        }
        write_error_ = code;
        DeleteFileW(temporary_.c_str());
        return;
    }
    write_error_ = 0;
}

}  // namespace anvil
