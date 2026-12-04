#include "crash.hpp"

#include "changes.hpp"
#include "crash_channel.hpp"
#include "control/anvil_control.h"
#include "log.hpp"
#include "plugin_set.hpp"
#include "seh_guard.hpp"

#include <windows.h>
#include <dbghelp.h>
#include <winternl.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <string>
#include <vector>

namespace anvil::crash {
namespace {

constexpr DWORD kWaitMs = 30000;  // how long a crashed thread waits for its report
constexpr size_t kKeep = 10;      // reports kept in the crash folder
constexpr size_t kSeenMax = 8;
constexpr LONG kReportsMax = 4;   // reports a process writes at most

// ---- what the vectored handler records -------------------------------------
// The last kSeenMax fatal-looking exceptions, in a ring: the ones right before
// a crash say the most. A slot holds the 1-based number of the exception in it,
// 0 while a writer fills it, so the helper skips a slot that changes under it.
// Two writers of one slot (kSeenMax exceptions apart, at the same moment) may
// mix their fields.
struct SeenSlot {
    std::atomic<LONG64> number{0};
    SeenException exception;
};
SeenSlot g_seen[kSeenMax];
std::atomic<LONG64> g_seen_count{0};  // fatal-looking exceptions seen in this process
volatile LONG64 g_last_fatal = 0;  // GetTickCount64 of the last fatal-looking exception

// ---- set up at install, read by the helper ---------------------------------
const Setup* g_setup = nullptr;  // lives for the process
std::atomic<const PluginSet*> g_plugins{nullptr};  // attach_plugins

// What reports attribute against: the setup's, with the plugins attached so far.
CrashSources sources_now() {
    CrashSources s = g_setup->sources;
    if (const PluginSet* plugins = g_plugins.load(std::memory_order_acquire)) s.plugins = plugins;
    return s;
}
// ---- the plugins' notes (set_note) -------------------------------------------
// A slot is claimed by its plugin (the record: a plugin's handles share one
// note) once and keeps it. Writers take g_note_lock;
// the helper takes no lock: `version` is odd while a writer changes the pair,
// so the helper reads a note with its own context or skips the slot.
struct NoteSlot {
    std::atomic<const PluginRecord*> owner{nullptr};
    std::atomic<uint32_t> version{0};
    std::atomic<NoteFn> note{nullptr};
    std::atomic<void*> context{nullptr};
};
NoteSlot g_notes[kNoteMax];
SRWLOCK g_note_lock = SRWLOCK_INIT;
constexpr size_t kNoteBytes = 4096;
char g_note_text[kNoteMax][kNoteBytes];
ReportNote g_report_notes[kNoteMax];
// The thread whose fatal-looking exceptions the vectored handler leaves out
// of the report: the helper while it runs the notes, whose faults are their own.
std::atomic<DWORD> g_quiet_thread{0};

wchar_t g_dir[MAX_PATH * 2] = {};  // the crash folder, with a trailing backslash
wchar_t g_log[MAX_PATH * 2] = {};
// Opened at install: the report's files and the log are opened relative to
// these with NtCreateFile. CreateFileW turns a path into an NT path on the
// process heap, whose lock a crash in HeapAlloc may hold (anvil#458).
HANDLE g_dir_handle = INVALID_HANDLE_VALUE;
HANDLE g_log_dir = INVALID_HANDLE_VALUE;
wchar_t g_log_folder[MAX_PATH * 2] = {};  // anvil.log's folder, with a trailing backslash
wchar_t g_log_name[MAX_PATH] = {};          // and its name there
using NtCreateFileFn = NTSTATUS(NTAPI*)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, PLARGE_INTEGER, ULONG,
                                         ULONG, ULONG, ULONG, PVOID, ULONG);
NtCreateFileFn g_nt_create = nullptr;
// A thread that only takes and gives back the process heap's lock, asked
// before the steps that allocate (the minidump, prune, the log line).
HANDLE g_probe_go = nullptr;  // auto-reset
HANDLE g_probe_ok = nullptr;  // manual reset
std::atomic<bool> g_probe_woke{false};  // the probe thread ran since it was asked, before HeapLock
DWORD g_main_thread = 0;
const StageText kLoaderStage{"loader", "the loader starting"};
std::atomic<const StageText*> g_stage{&kLoaderStage};  // set_stage
std::atomic<bool> g_installed{false};
std::atomic<bool> g_game_ready{false};
std::atomic<bool> g_helper_ready{false};  // the helper has dbghelp and the pending dump file

// ---- the filter chain --------------------------------------------------------
using Filter = LPTOP_LEVEL_EXCEPTION_FILTER;
using SetFilterFn = Filter(WINAPI*)(Filter);
SetFilterFn g_real_set = nullptr;  // kernel32's SetUnhandledExceptionFilter
std::atomic<Filter> g_next{nullptr};  // the filter the game set, called after Anvil's

// ---- the helper thread -------------------------------------------------------
HANDLE g_wake = nullptr;  // auto-reset: a request is ready
HANDLE g_done = nullptr;  // manual reset: the report is written (or given up)
DWORD g_helper = 0;
// Kept open: a crash finds out whether the helper still runs. ExitProcess
// ends it, with every other thread, before the DLLs detach.
HANDLE g_helper_thread = nullptr;
using RtlDllShutdownInProgressFn = BOOLEAN(NTAPI*)();
RtlDllShutdownInProgressFn g_shutting_down = nullptr;
// A crash claims the helper while its report is written; a crash meanwhile
// waits for that report and gets none. The claim is given back when the
// report is done, so a later crash gets a report of its own (kReportsMax).
volatile LONG g_claimed = 0;
std::atomic<LONG> g_reports{0};  // reports claimed in this process
struct Request {
    EXCEPTION_POINTERS* pointers = nullptr;
    DWORD thread = 0;
    uintptr_t stack_low = 0, stack_high = 0;
};
Request g_request;
// The exception last handed over: the vectored handler hands a stack overflow
// over at once, and the filter may get the same exception after it.
struct Handed {
    DWORD thread = 0;
    DWORD code = 0;
    uintptr_t address = 0;
};
Handed g_handed;

using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                          PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
MiniDumpWriteDumpFn g_write_dump = nullptr;
HANDLE g_dump = INVALID_HANDLE_VALUE;  // pending-<pid>.dmp, deleted on close unless kept

// ---- the helper process (anvil-crash.exe, ADR 0022) -------------------------
// Set once by the helper thread as it starts; the vectored handler and
// hand_over write to the channel from any thread.
std::atomic<Channel*> g_channel{nullptr};
HANDLE g_process = nullptr;       // the helper process
HANDLE g_process_wake = nullptr;  // auto-reset: a dump request is ready
HANDLE g_process_done = nullptr;  // manual reset: the helper process answered

// The report's buffers and files (one report at a time).
char g_json[256 * 1024];
char g_text[192 * 1024];
char g_tail[12 * 1024];
HANDLE g_json_file = INVALID_HANDLE_VALUE;
HANDLE g_text_file = INVALID_HANDLE_VALUE;
wchar_t g_stem[64] = {};
TextBuffer g_json_text(g_json, sizeof(g_json));
TextBuffer g_text_text(g_text, sizeof(g_text));

// ---- files -------------------------------------------------------------------

constexpr NTSTATUS kNameCollision = static_cast<NTSTATUS>(0xC0000035L);  // STATUS_OBJECT_NAME_COLLISION

// `name` in the folder `dir` with NtCreateFile: no allocation. `disposition`
// is FILE_CREATE, FILE_OVERWRITE_IF or FILE_OPEN; `status` gets the result.
// Without the folder's handle, `folder` (with a trailing backslash) and
// CreateFileW, as before anvil#458.
HANDLE open_in(HANDLE dir, const wchar_t* folder, const wchar_t* name, ACCESS_MASK access, ULONG share, ULONG disposition,
               NTSTATUS& status) {
    status = static_cast<NTSTATUS>(0xC0000001L);  // STATUS_UNSUCCESSFUL
    if (g_nt_create == nullptr || dir == INVALID_HANDLE_VALUE) {
        wchar_t path[MAX_PATH * 2 + 80];
        std::swprintf(path, std::size(path), L"%ls%ls", folder, name);
        const DWORD how = disposition == FILE_CREATE ? CREATE_NEW : disposition == FILE_OVERWRITE_IF ? CREATE_ALWAYS : OPEN_EXISTING;
        const HANDLE file = CreateFileW(path, access, share, nullptr, how, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) status = 0;
        else if (GetLastError() == ERROR_FILE_EXISTS) status = kNameCollision;
        return file;
    }
    UNICODE_STRING object{};
    const size_t length = std::wcslen(name);
    object.Length = static_cast<USHORT>(length * sizeof(wchar_t));
    object.MaximumLength = object.Length;
    object.Buffer = const_cast<wchar_t*>(name);
    OBJECT_ATTRIBUTES attributes{};
    InitializeObjectAttributes(&attributes, &object, OBJ_CASE_INSENSITIVE, dir, nullptr);
    IO_STATUS_BLOCK io{};
    HANDLE file = INVALID_HANDLE_VALUE;
    status = g_nt_create(&file, access | SYNCHRONIZE, &attributes, &io, nullptr, FILE_ATTRIBUTE_NORMAL, share, disposition,
                         FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0);
    return status >= 0 ? file : INVALID_HANDLE_VALUE;
}

HANDLE open_folder(const wchar_t* path) {
    return CreateFileW(path, FILE_LIST_DIRECTORY | FILE_ADD_FILE | FILE_TRAVERSE | SYNCHRONIZE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS, nullptr);
}

// Whether the process heap's lock can be taken now: the probe thread takes
// and gives it back within `ms`. Locked when the crashed thread (or anyone)
// holds it, as at a crash inside HeapAlloc on a corrupted heap; no answer
// when the probe thread did not even run in that time.
enum class HeapCheck { free, locked, no_answer };

HeapCheck check_heap(DWORD ms) {
    if (g_probe_go == nullptr || g_probe_ok == nullptr) return HeapCheck::free;  // no probe: as before
    g_probe_woke.store(false);
    ResetEvent(g_probe_ok);
    SetEvent(g_probe_go);
    if (WaitForSingleObject(g_probe_ok, ms) == WAIT_OBJECT_0) return HeapCheck::free;
    return g_probe_woke.load() ? HeapCheck::locked : HeapCheck::no_answer;
}

DWORD WINAPI probe_main(void*) {
    for (;;) {
        WaitForSingleObject(g_probe_go, INFINITE);
        g_probe_woke.store(true);
        const HANDLE heap = GetProcessHeap();
        if (HeapLock(heap)) HeapUnlock(heap);
        SetEvent(g_probe_ok);
    }
}

void path_of(wchar_t (&out)[MAX_PATH * 2 + 80], const wchar_t* stem, const wchar_t* extension) {
    std::swprintf(out, std::size(out), L"%ls%ls%ls", g_dir, stem, extension);
}

bool write_all(HANDLE file, std::string_view text) {
    while (!text.empty()) {
        DWORD written = 0;
        const DWORD chunk = text.size() > 0x10000000 ? 0x10000000 : static_cast<DWORD>(text.size());
        if (!WriteFile(file, text.data(), chunk, &written, nullptr) || written == 0) return false;
        text.remove_prefix(written);
    }
    return true;
}

// Keeps the newest `keep` reports, by creation time, then name (crash_report_names'
// order: the names are local time, which repeats an hour when the clocks go back).
void prune(size_t keep) {
    static wchar_t stems[128][64];
    static unsigned long long created[128];
    size_t count = 0;
    wchar_t pattern[MAX_PATH * 2 + 80];
    path_of(pattern, L"*", L".json");
    WIN32_FIND_DATAW found{};
    const HANDLE find = FindFirstFileW(pattern, &found);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        const size_t length = std::wcslen(found.cFileName);
        if (length <= 5 || length - 5 >= std::size(stems[0]) || count >= std::size(stems)) continue;
        std::wmemcpy(stems[count], found.cFileName, length - 5);
        stems[count][length - 5] = L'\0';
        created[count] = (static_cast<unsigned long long>(found.ftCreationTime.dwHighDateTime) << 32) |
                         found.ftCreationTime.dwLowDateTime;
        ++count;
    } while (FindNextFileW(find, &found));
    FindClose(find);
    // Newest first.
    for (size_t i = 1; i < count; ++i) {
        for (size_t k = i; k > 0 && (created[k - 1] < created[k] ||
                                     (created[k - 1] == created[k] && std::wcscmp(stems[k - 1], stems[k]) < 0));
             --k) {
            wchar_t swap[64];
            std::wmemcpy(swap, stems[k], 64);
            std::wmemcpy(stems[k], stems[k - 1], 64);
            std::wmemcpy(stems[k - 1], swap, 64);
            const unsigned long long time = created[k];
            created[k] = created[k - 1];
            created[k - 1] = time;
        }
    }
    for (size_t i = keep; i < count; ++i) {
        wchar_t file[MAX_PATH * 2 + 80];
        for (const wchar_t* extension : {L".json", L".txt", L".dmp"}) {
            path_of(file, stems[i], extension);
            DeleteFileW(file);
        }
    }
}

// The last lines of anvil.log, read from the file: no lock of the log.
std::string_view read_log_tail() {
    if (g_log[0] == L'\0' || g_log_name[0] == L'\0') return {};
    NTSTATUS status = 0;
    const HANDLE file = open_in(g_log_dir, g_log_folder, g_log_name, FILE_GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN, status);
    if (file == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER size{};
    DWORD read = 0;
    if (GetFileSizeEx(file, &size)) {
        LARGE_INTEGER from{};
        from.QuadPart = size.QuadPart > static_cast<LONGLONG>(sizeof(g_tail)) ? size.QuadPart - sizeof(g_tail) : 0;
        if (SetFilePointerEx(file, from, nullptr, FILE_BEGIN) && !ReadFile(file, g_tail, sizeof(g_tail), &read, nullptr)) {
            read = 0;
        }
        if (from.QuadPart == 0 && read >= 3 && std::memcmp(g_tail, "\xEF\xBB\xBF", 3) == 0) {
            std::memmove(g_tail, g_tail + 3, read - 3);
            read -= 3;
        }
    }
    CloseHandle(file);
    std::string_view tail(g_tail, read);
    if (read == sizeof(g_tail)) {  // the first line is cut
        const size_t line = tail.find('\n');
        tail = line == std::string_view::npos ? std::string_view() : tail.substr(line + 1);
    }
    // At most the last 40 lines.
    size_t lines = 0;
    for (size_t i = tail.size(); i > 0; --i) {
        if (tail[i - 1] == '\n' && i != tail.size() && ++lines == 40) return tail.substr(i);
    }
    return tail;
}

// The pending dump file becomes <stem>.dmp: kept on close, then renamed.
bool keep_dump(const wchar_t* stem, wchar_t (&name)[80]) {
    FILE_DISPOSITION_INFO keep{FALSE};
    if (!SetFileInformationByHandle(g_dump, FileDispositionInfo, &keep, sizeof(keep))) return false;
    std::swprintf(name, std::size(name), L"%ls.dmp", stem);
    alignas(FILE_RENAME_INFO) uint8_t buffer[sizeof(FILE_RENAME_INFO) + sizeof(wchar_t) * (MAX_PATH * 2 + 80)] = {};
    auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(buffer);
    wchar_t target[MAX_PATH * 2 + 80];
    path_of(target, stem, L".dmp");
    const size_t length = std::wcslen(target);
    rename->ReplaceIfExists = TRUE;
    rename->FileNameLength = static_cast<DWORD>(length * sizeof(wchar_t));
    std::wmemcpy(rename->FileName, target, length);
    return SetFileInformationByHandle(g_dump, FileRenameInfo, rename,
                                      static_cast<DWORD>(sizeof(FILE_RENAME_INFO) + length * sizeof(wchar_t))) != 0;
}

// pending-<pid>.dmp, open for the next minidump and deleted when it is closed
// unless a dump keeps it. Opened with NtCreateFile relative to the crash
// folder, so the helper can open the next one after a crash without the heap.
// `error` gets the NTSTATUS or Windows error of a failure.
HANDLE open_pending(unsigned long* error = nullptr) {
    wchar_t name[40];
    std::swprintf(name, std::size(name), L"pending-%lu.dmp", GetCurrentProcessId());
    NTSTATUS status = 0;
    const HANDLE file = open_in(g_dir_handle, g_dir, name, GENERIC_READ | GENERIC_WRITE | DELETE,
                                FILE_SHARE_READ | FILE_SHARE_DELETE, FILE_OVERWRITE_IF, status);
    if (file == INVALID_HANDLE_VALUE) {
        if (error != nullptr) *error = static_cast<unsigned long>(status);
        return file;
    }
    FILE_DISPOSITION_INFO remove{TRUE};  // gone when the process ends, unless a dump is kept
    if (!SetFileInformationByHandle(file, FileDispositionInfo, &remove, sizeof(remove))) {
        if (error != nullptr) *error = GetLastError();
        CloseHandle(file);
        wchar_t path[MAX_PATH * 2 + 80];
        std::swprintf(path, std::size(path), L"%ls%ls", g_dir, name);
        DeleteFileW(path);
        return INVALID_HANDLE_VALUE;
    }
    return file;
}

// ---- the report ----------------------------------------------------------------

void close_reports() {
    for (HANDLE* file : {&g_json_file, &g_text_file}) {
        if (*file != INVALID_HANDLE_VALUE) CloseHandle(*file);
        *file = INVALID_HANDLE_VALUE;
    }
}

// Opens <time>.json and .txt under a name no report has yet.
bool open_reports() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    for (int attempt = 1; attempt < 10; ++attempt) {
        std::swprintf(g_stem, std::size(g_stem), attempt == 1 ? L"%04u-%02u-%02u_%02u-%02u-%02u" : L"%04u-%02u-%02u_%02u-%02u-%02u-%d",
                      now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, attempt);
        wchar_t name[80];
        std::swprintf(name, std::size(name), L"%ls.json", g_stem);
        NTSTATUS status = 0;
        g_json_file = open_in(g_dir_handle, g_dir, name, FILE_GENERIC_WRITE, FILE_SHARE_READ, FILE_CREATE, status);
        if (g_json_file != INVALID_HANDLE_VALUE) break;
        if (status != kNameCollision) return false;
    }
    if (g_json_file == INVALID_HANDLE_VALUE) return false;
    wchar_t name[80];
    std::swprintf(name, std::size(name), L"%ls.txt", g_stem);
    NTSTATUS status = 0;
    g_text_file = open_in(g_dir_handle, g_dir, name, FILE_GENERIC_WRITE, FILE_SHARE_READ, FILE_OVERWRITE_IF, status);
    return true;
}

// Replaces what a report file holds so far.
void rewrite(HANDLE file, std::string_view text) {
    LARGE_INTEGER start{};
    if (file == INVALID_HANDLE_VALUE || !SetFilePointerEx(file, start, nullptr, FILE_BEGIN)) return;
    if (write_all(file, text)) SetEndOfFile(file);
}

// A small minidump of the whole process into the pending file, written from
// this thread (the crashed one may have no stack left), then kept as
// <stem>.dmp. `name` gets its name, or stays empty and `why` says why for the
// report. Guarded on its own: a fault in the dump writer costs only the dump,
// not the report.
struct Dump {
    const Request* request;
    char name[80];
    char why[96];
};

void dump_failed(Dump& dump, const char* step, unsigned long error) {
    std::snprintf(dump.why, sizeof(dump.why), "%s (error 0x%08lX)", step, error);
}

// The exception's context without its extended state (CONTEXT_XSTATE: the
// AVX, AVX-512 and AMX registers), the rest as the exception has it, XMM0-15
// included. One at a time: the helper thread writes one dump after another.
alignas(16) CONTEXT g_plain_context;
EXCEPTION_POINTERS g_plain_pointers;

constexpr DWORD kXStateFlag = CONTEXT_XSTATE & ~CONTEXT_AMD64;

EXCEPTION_POINTERS* without_xstate(EXCEPTION_POINTERS* pointers) {
    std::memcpy(&g_plain_context, pointers->ContextRecord, sizeof(CONTEXT));
    g_plain_context.ContextFlags &= ~kXStateFlag;
    g_plain_pointers.ExceptionRecord = pointers->ExceptionRecord;
    g_plain_pointers.ContextRecord = &g_plain_context;
    return &g_plain_pointers;
}

void write_dump(void* argument) {
    auto& dump = *static_cast<Dump*>(argument);
    // With the helper process this thread opened no file of its own at its
    // start: NtCreateFile relative to the crash folder needs no heap.
    unsigned long error = 0;
    if (g_dump == INVALID_HANDLE_VALUE) g_dump = open_pending(&error);
    if (g_write_dump == nullptr) {
        std::snprintf(dump.why, sizeof(dump.why), "dbghelp.dll's MiniDumpWriteDump was not found");
        return;
    }
    if (g_dump == INVALID_HANDLE_VALUE) return dump_failed(dump, "its file could not be opened", error);
    // From the start: an earlier report's dump may have failed half-way.
    LARGE_INTEGER start{};
    if (!SetFilePointerEx(g_dump, start, nullptr, FILE_BEGIN) || !SetEndOfFile(g_dump)) {
        return dump_failed(dump, "its file could not be emptied", GetLastError());
    }
    MINIDUMP_EXCEPTION_INFORMATION exception{dump.request->thread, dump.request->pointers, FALSE};
    const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
    wchar_t name[80] = {};
    // MiniDumpWriteDump's last error is an HRESULT.
    const auto write = [&] {
        return g_write_dump(GetCurrentProcess(), GetCurrentProcessId(), g_dump, type, &exception, nullptr, nullptr) != FALSE;
    };
    if (!write()) {
        const unsigned long error = GetLastError();
        // On a host with AMX, whose exception context is 11.5 KB, the writer
        // failed in about one dump in ten (0x8007045D) when the exception's
        // context had its extended state, on a thread that had caught a stack
        // overflow before; without that state it never failed. Such a dump is
        // written again without it (the crash helper process does the same).
        if ((dump.request->pointers->ContextRecord->ContextFlags & kXStateFlag) == 0) {
            return dump_failed(dump, "the minidump writer failed", error);
        }
        exception.ExceptionPointers = without_xstate(dump.request->pointers);
        if (!SetFilePointerEx(g_dump, start, nullptr, FILE_BEGIN) || !SetEndOfFile(g_dump)) {
            return dump_failed(dump, "its file could not be emptied", GetLastError());
        }
        if (!write()) return dump_failed(dump, "the minidump writer failed", GetLastError());
    }
    if (!keep_dump(g_stem, name)) return dump_failed(dump, "its file could not be kept", GetLastError());
    for (size_t i = 0; i + 1 < std::size(dump.name) && name[i] != L'\0'; ++i) dump.name[i] = static_cast<char>(name[i]);
    // The kept dump is closed; a later report gets a pending file of its own.
    CloseHandle(g_dump);
    g_dump = open_pending();
}

// The minidump from the helper process, which reads this process from
// outside: nothing here allocates or takes a lock. False when there is no
// helper process, it is not ready or has ended, or it gave no dump within
// helper_dump_ms; the helper thread then writes the dump itself.
bool dump_by_helper(const Request& request, Dump& dump) {
    Channel* channel = g_channel.load(std::memory_order_acquire);
    if (channel == nullptr || channel->ready == 0 || WaitForSingleObject(g_process, 0) != WAIT_TIMEOUT) return false;
    ResetEvent(g_process_done);
    channel->thread = request.thread;
    channel->pointers = reinterpret_cast<uint64_t>(request.pointers);
    size_t i = 0;
    for (; i + 1 < std::size(channel->stem) && g_stem[i] != L'\0'; ++i) channel->stem[i] = g_stem[i];
    channel->stem[i] = L'\0';
    channel->error = ERROR_IO_PENDING;
    const LONG number = InterlockedIncrement(&channel->requested);  // a full barrier: the request is complete
    SetEvent(g_process_wake);
    const HANDLE waits[2] = {g_process_done, g_process};
    if (WaitForMultipleObjects(2, waits, FALSE, g_setup->helper_dump_ms) != WAIT_OBJECT_0) return false;
    if (InterlockedCompareExchange(&channel->answered, 0, 0) != number || channel->error != 0) return false;
    std::snprintf(dump.name, sizeof(dump.name), "%ls.dmp", g_stem);
    return true;
}

// The command line's value for a path: no trailing backslash, which would
// escape the closing quote.
std::wstring quoted(std::wstring path) {
    while (!path.empty() && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
    return L"\"" + path + L"\"";
}

// Starts anvil-crash.exe for this process, with the channel, the two events
// and a handle to this process, inherited by it alone. On the helper thread
// as it starts, before any crash: it allocates. False without a helper
// process; the helper thread then keeps its own pending dump file.
bool start_helper_process() {
    const Setup& setup = *g_setup;
    if (setup.helper.empty()) return false;
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Channel), nullptr);
    if (mapping == nullptr) return false;
    auto* channel = static_cast<Channel*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Channel)));
    HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE game = nullptr;
    DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(), &game,
                    PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_DUP_HANDLE | SYNCHRONIZE, FALSE, 0);
    const auto close_all = [&] {
        for (HANDLE h : {mapping, wake, done, game}) {
            if (h != nullptr) CloseHandle(h);
        }
    };
    if (channel == nullptr || wake == nullptr || done == nullptr || game == nullptr) {
        if (channel != nullptr) UnmapViewOfFile(channel);
        close_all();
        return false;
    }
    channel->magic = Channel::kMagic;
    channel->version = Channel::kVersion;
    HANDLE inherited[4] = {game, mapping, wake, done};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<unsigned char> buffer(size);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
    bool started = false;
    PROCESS_INFORMATION pi{};
    if (InitializeProcThreadAttributeList(attributes, 1, 0, &size)) {
        if (UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof(inherited),
                                      nullptr, nullptr)) {
            const auto number = [](HANDLE h) { return std::to_wstring(reinterpret_cast<uintptr_t>(h)); };
            std::wstring command = quoted(setup.helper.wstring()) + L" --game " + number(game) + L" --channel " +
                                   number(mapping) + L" --wake " + number(wake) + L" --done " + number(done) +
                                   L" --crashes " + quoted(setup.crash_dir.wstring()) + L" --anvil " +
                                   quoted(setup.anvil_dir.wstring()) + L" --start " +
                                   std::wstring(setup.start_id.begin(), setup.start_id.end());
            // Inheritable only for this call; the attribute list names them.
            for (HANDLE h : inherited) SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
            STARTUPINFOEXW si{};
            si.StartupInfo.cb = sizeof(si);
            si.lpAttributeList = attributes;
            started = CreateProcessW(setup.helper.c_str(), command.data(), nullptr, nullptr, TRUE,
                                     EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, nullptr,
                                     &si.StartupInfo, &pi) != 0;
            for (HANDLE h : inherited) SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);
        }
        DeleteProcThreadAttributeList(attributes);
    }
    // The helper process has its own copies; the view stays mapped here.
    CloseHandle(mapping);
    CloseHandle(game);
    if (!started) {
        UnmapViewOfFile(channel);
        CloseHandle(wake);
        CloseHandle(done);
        return false;
    }
    CloseHandle(pi.hThread);
    g_process = pi.hProcess;
    g_process_wake = wake;
    g_process_done = done;
    g_channel.store(channel, std::memory_order_release);
    return true;
}

// A plugin's note may run while its plugin is loaded or still loading; a
// failed plugin's DLL may be gone.
bool note_allowed(const PluginRecord* owner) {
    if (owner == nullptr) return false;
    const Outcome* outcome = owner->outcome();
    return outcome == nullptr || outcome->kind == Outcome::Kind::loaded;
}

struct NoteCall {
    NoteFn note = nullptr;
    void* context = nullptr;
    const AnvilControlCrashScope* scope = nullptr;
    char* out = nullptr;
    size_t written = 0;
};

void call_note(void* argument) {
    auto& call = *static_cast<NoteCall*>(argument);
    const size_t n = call.note(call.context, call.scope, call.out, kNoteBytes);
    call.written = n < kNoteBytes ? n : kNoteBytes;
}

// A slot's note and context as one pair; false while a writer changes it.
bool read_slot(const NoteSlot& slot, NoteFn& note, void*& context) {
    for (int attempt = 0; attempt < 3; ++attempt) {
        const uint32_t before = slot.version.load(std::memory_order_acquire);
        if ((before & 1) != 0) continue;
        note = slot.note.load(std::memory_order_acquire);
        context = slot.context.load(std::memory_order_acquire);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (slot.version.load(std::memory_order_relaxed) == before) return true;
    }
    return false;
}

// Bytes that are not UTF-8 become '?', so the JSON stays valid; a note may
// copy the game's cp1252 text, or be cut in a character.
void keep_utf8(char* text, size_t size) {
    for (size_t i = 0; i < size;) {
        const auto c = static_cast<unsigned char>(text[i]);
        size_t length = c < 0x80 ? 1 : c >= 0xC2 && c <= 0xDF ? 2 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
        // The second byte's range rules out overlong forms, surrogates and code points past U+10FFFF.
        const unsigned char low = c == 0xE0 ? 0xA0 : c == 0xF0 ? 0x90 : 0x80;
        const unsigned char high = c == 0xED ? 0x9F : c == 0xF4 ? 0x8F : 0xBF;
        for (size_t k = 1; k < length; ++k) {
            const auto b = i + k < size ? static_cast<unsigned char>(text[i + k]) : 0;
            if (b < (k == 1 ? low : 0x80) || b > (k == 1 ? high : 0xBF)) length = 0;
        }
        if (length == 0) {
            text[i++] = '?';
            continue;
        }
        i += length;
    }
}

// The notes of the plugins that set one, each called guarded.
size_t gather_notes(const Request& request) {
    static uintptr_t frames[64];  // the crash helper's, one report at a time
    const size_t frame_count = unwound_addresses(frames, std::size(frames));
    AnvilControlCrashScope scope{sizeof(AnvilControlCrashScope), request.pointers->ContextRecord, request.stack_low,
                                 request.stack_high, request.pointers->ExceptionRecord, frames, frame_count};
    g_quiet_thread.store(GetCurrentThreadId());
    size_t count = 0;
    for (size_t i = 0; i < kNoteMax; ++i) {
        const PluginRecord* owner = g_notes[i].owner.load(std::memory_order_acquire);
        NoteCall call{nullptr, nullptr, &scope, g_note_text[count]};
        if (!read_slot(g_notes[i], call.note, call.context) || call.note == nullptr || !note_allowed(owner)) continue;
        std::memset(call.out, 0, kNoteBytes);
        ReportNote& note = g_report_notes[count++];
        note.plugin = owner->id().c_str();
        unsigned long code = 0;
        note.failed = !call_guarded(&call_note, &call, &code);
        note.code = code;
        // What a faulting note wrote before the fault is kept up to its last whole line.
        size_t size = call.written;
        if (note.failed) {
            size = 0;
            for (size_t k = kNoteBytes; k > 0; --k) {
                if (call.out[k - 1] == '\n') {
                    size = k;
                    break;
                }
            }
        }
        // A note that wrote nothing has nothing to say: no heading for it in the report.
        if (!note.failed && size == 0) {
            --count;
            continue;
        }
        keep_utf8(call.out, size);
        note.text = std::string_view(call.out, size);
    }
    g_quiet_thread.store(0);
    return count;
}

// The ring's exceptions, oldest first; `total` gets how many the process saw.
size_t seen_snapshot(SeenException (&out)[kSeenMax], size_t& total) {
    const LONG64 count = g_seen_count.load(std::memory_order_acquire);
    total = static_cast<size_t>(count);
    size_t n = 0;
    for (LONG64 number = count > static_cast<LONG64>(kSeenMax) ? count - static_cast<LONG64>(kSeenMax) + 1 : 1;
         number <= count; ++number) {
        const SeenSlot& slot = g_seen[static_cast<size_t>(number - 1) % kSeenMax];
        if (slot.number.load(std::memory_order_acquire) != number) continue;  // being written, or replaced
        const SeenException copy = slot.exception;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (slot.number.load(std::memory_order_relaxed) != number) continue;
        out[n++] = copy;
    }
    return n;
}

void write_report(void*) {
    const Request request = g_request;
    const EXCEPTION_RECORD* record = request.pointers->ExceptionRecord;
    if (!open_reports()) return;

    const Setup& setup = *g_setup;
    const CrashSources sources = sources_now();
    LARGE_INTEGER now{}, frequency{};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    ReportInput in;
    in.record = record;
    in.context = request.pointers->ContextRecord;
    in.thread = request.thread;
    in.main_thread = request.thread == g_main_thread;
    in.stack_low = request.stack_low;
    in.stack_high = request.stack_high;
    in.sources = &sources;
    in.anvil_version = setup.anvil_version;
    GetLocalTime(&in.time);
    in.seconds = frequency.QuadPart != 0 && setup.start.QuadPart != 0
                     ? static_cast<double>(now.QuadPart - setup.start.QuadPart) / static_cast<double>(frequency.QuadPart)
                     : 0.0;
    in.before_game_ready = !g_game_ready.load();
    in.unfinished_starts = setup.unfinished_starts;
    in.safe_mode = setup.safe_mode;
    in.start = setup.start_id.c_str();
    const StageText* stage = g_stage.load(std::memory_order_acquire);
    in.stage = stage->key;
    in.stage_words = stage->words;
    static SeenException seen[kSeenMax];  // the helper's, one report at a time
    in.seen = seen;
    in.seen_count = seen_snapshot(seen, in.seen_total);
    in.log_tail = read_log_tail();
    in.minidump = nullptr;
    in.notes = g_report_notes;
    in.note_count = 0;

    // The report first, then the plugins' notes, then the minidump, each
    // written again when it adds something: a note that hangs, or a minidump
    // writer stuck on a lock the crashed thread holds, costs only what comes
    // after it, within the crashed thread's wait (kWaitMs).
    g_json_text.clear();
    g_text_text.clear();
    CrashVerdict verdict = build_report(in, g_json_text, g_text_text);
    write_all(g_json_file, g_json_text.view());
    if (g_text_file != INVALID_HANDLE_VALUE) write_all(g_text_file, g_text_text.view());
    const auto write_again = [&] {
        g_json_text.clear();
        g_text_text.clear();
        verdict = build_report(in, g_json_text, g_text_text);
        rewrite(g_json_file, g_json_text.view());
        rewrite(g_text_file, g_text_text.view());
    };
    in.note_count = gather_notes(request);
    if (in.note_count > 0) write_again();
    // The minidump: from the helper process, which needs nothing of this
    // process's heap, or else from this thread. The minidump writer here,
    // prune and the log allocate on the process heap. If its lock is held,
    // they would wait for good, and the crashed thread with them for kWaitMs:
    // the report says so and ends here.
    Dump dump{&request, {}, {}};
    if (dump_by_helper(request, dump)) {
        in.minidump = dump.name;
        in.minidump_by = kByHelperProcess;
        write_again();
    }
    if (const HeapCheck heap = check_heap(250); heap != HeapCheck::free) {
        if (in.minidump == nullptr) {
            in.no_minidump = heap == HeapCheck::locked ? "the process heap was locked at the crash"
                                                       : "the heap check's thread did not run within 250 ms";
            write_again();
        }
        close_reports();
        return;
    }
    unsigned long dump_fault = 0;
    if (in.minidump == nullptr) {
        if (!call_guarded(&write_dump, &dump, &dump_fault)) {
            std::snprintf(dump.why, sizeof(dump.why), "the minidump writer failed with exception 0x%08lX", dump_fault);
        }
        if (dump.name[0] != '\0') {
            in.minidump = dump.name;
            in.minidump_by = kByGameProcess;
            write_again();
        } else if (dump.why[0] != '\0') {
            in.no_minidump = dump.why;
            write_again();
        }
    }
    close_reports();
    prune(kKeep);

    // Last, in anvil.log too; the log may be held by the crashed thread.
    char line[512];
    TextBuffer message(line, sizeof(line));
    message.putf("crash 0x%08lX %s at ", record->ExceptionCode, exception_name(record->ExceptionCode));
    describe_address(reinterpret_cast<uintptr_t>(record->ExceptionAddress), sources, message);
    message.put(": ");
    describe_verdict(verdict, sources, message);
    describe_scanned(verdict, message);
    message.putf("; report crashes\\%ls.txt", g_stem);
    Log::instance().try_write(ANVIL_LOG_ERROR, "anvil", message.view());
}

// After the report writer itself faulted: what was written so far, and why it stops.
void write_partial(unsigned long code) {
    char note[160];
    const int n = std::snprintf(note, sizeof(note), "\r\n[the report writer failed with exception 0x%08lX; the report is incomplete]\r\n", code);
    if (g_text_file != INVALID_HANDLE_VALUE) {
        rewrite(g_text_file, g_text_text.view());
        write_all(g_text_file, std::string_view(note, n > 0 ? static_cast<size_t>(n) : 0));
    }
    // The JSON is all or nothing: a stub that says so.
    if (g_json_file != INVALID_HANDLE_VALUE) {
        char json[160];
        const int k = std::snprintf(json, sizeof(json), "{\n  \"format\": 1,\n  \"incomplete\": true,\n  \"writer_exception\": \"0x%08lX\"\n}\n", code);
        rewrite(g_json_file, std::string_view(json, k > 0 ? static_cast<size_t>(k) : 0));
    }
    close_reports();
}

DWORD WINAPI helper_main(void*) {
    // Prepared before any crash: the minidump writer, loaded as the game would
    // load it (its own folder first, so a later LoadLibrary("dbghelp.dll") of
    // the game gets the same module), and the helper process; without one,
    // an open file for this thread's dumps.
    if (HMODULE dbghelp = LoadLibraryExW(L"dbghelp.dll", nullptr,
                                         LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        g_write_dump = reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(dbghelp, "MiniDumpWriteDump"));
    }
    if (!start_helper_process()) g_dump = open_pending();
    g_helper_ready.store(true, std::memory_order_release);
    for (;;) {
        WaitForSingleObject(g_wake, INFINITE);
        unsigned long code = 0;
        if (!call_guarded(&write_report, nullptr, &code)) write_partial(code);
        SetEvent(g_done);
    }
}

// Whether a report can still be written: not once the process exits
// (ExitProcess ends the helper with every other thread before the DLLs
// detach), nor after the helper ended. A crash then would wait kWaitMs for a
// report nobody writes.
bool helper_alive() {
    if (g_shutting_down != nullptr && g_shutting_down()) return false;
    return g_helper_thread != nullptr && WaitForSingleObject(g_helper_thread, 0) == WAIT_TIMEOUT;
}

// A crash while another report is written: wait until that report is done
// (the claim is given back), at most kWaitMs, and go on without one.
void wait_for_report() {
    const ULONGLONG until = GetTickCount64() + kWaitMs;
    while (g_claimed != 0) {
        const ULONGLONG now = GetTickCount64();
        if (now >= until) return;
        const DWORD step = until - now < 20 ? static_cast<DWORD>(until - now) : 20;
        if (WaitForSingleObject(g_helper_thread, step) != WAIT_TIMEOUT) return;  // the helper ended
    }
}

// On the crashed thread: the helper writes the report while it waits. A crash
// on another thread meanwhile waits for that report and goes on without one;
// a later crash gets a report of its own, up to kReportsMax a process. The
// same exception twice (a stack overflow the vectored handler handed over,
// then the filter) gets one.
void hand_over(EXCEPTION_POINTERS* pointers) {
    if (g_wake == nullptr || GetCurrentThreadId() == g_helper || !helper_alive()) return;
    if (InterlockedCompareExchange(&g_claimed, 1, 0) != 0) {
        wait_for_report();
        return;
    }
    const EXCEPTION_RECORD* record = pointers->ExceptionRecord;
    const Handed handed{GetCurrentThreadId(), record->ExceptionCode, reinterpret_cast<uintptr_t>(record->ExceptionAddress)};
    if ((handed.thread == g_handed.thread && handed.code == g_handed.code && handed.address == g_handed.address) ||
        g_reports.load(std::memory_order_acquire) >= kReportsMax) {
        InterlockedExchange(&g_claimed, 0);
        return;
    }
    g_handed = handed;
    const auto* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    g_request.pointers = pointers;
    g_request.thread = handed.thread;
    g_request.stack_low = reinterpret_cast<uintptr_t>(tib->StackLimit);
    g_request.stack_high = reinterpret_cast<uintptr_t>(tib->StackBase);
    ResetEvent(g_done);
    g_reports.fetch_add(1, std::memory_order_release);
    if (Channel* channel = g_channel.load(std::memory_order_acquire)) InterlockedIncrement(&channel->reports);
    SetEvent(g_wake);
    const HANDLE waits[2] = {g_done, g_helper_thread};
    // The claim is given back only when the report is done: a helper still
    // busy after kWaitMs keeps it, so its request is never replaced under it.
    if (WaitForMultipleObjects(2, waits, FALSE, kWaitMs) == WAIT_OBJECT_0) InterlockedExchange(&g_claimed, 0);
}

// First chance, before any frame handler: records only.
LONG CALLBACK vectored(EXCEPTION_POINTERS* pointers) {
    const EXCEPTION_RECORD* record = pointers->ExceptionRecord;
    if (record == nullptr || !is_fatal_looking(record->ExceptionCode)) return EXCEPTION_CONTINUE_SEARCH;
    // The helper's own faults (a note's, the walk's on a broken stack) are its
    // own, caught where they happen.
    const DWORD thread = GetCurrentThreadId();
    if (thread == g_quiet_thread.load() || (g_helper != 0 && thread == g_helper)) return EXCEPTION_CONTINUE_SEARCH;
    InterlockedExchange64(&g_last_fatal, static_cast<LONG64>(GetTickCount64()));
    if (Channel* channel = g_channel.load(std::memory_order_acquire)) {
        InterlockedExchange64(&channel->last_fatal, static_cast<LONG64>(GetTickCount64()));
    }
    const LONG64 number = g_seen_count.fetch_add(1, std::memory_order_acq_rel) + 1;
    SeenSlot& slot = g_seen[static_cast<size_t>(number - 1) % kSeenMax];
    slot.number.store(0, std::memory_order_release);
    SeenException& seen = slot.exception;
    seen.code = record->ExceptionCode;
    seen.thread = thread;
    seen.address = reinterpret_cast<uintptr_t>(record->ExceptionAddress);
    seen.parameters = record->NumberParameters;
    for (DWORD i = 0; i < 2 && i < record->NumberParameters; ++i) seen.info[i] = record->ExceptionInformation[i];
    seen.tick = GetTickCount64();
    slot.number.store(number, std::memory_order_release);
    // The filter may never run on an overflowed stack: the report is written
    // now, unless one of Anvil's own guards (a plugin's load) catches it, so a
    // caught overflow does not use up one of the process's reports.
    if (record->ExceptionCode == EXCEPTION_STACK_OVERFLOW && !inside_guard()) hand_over(pointers);
    return EXCEPTION_CONTINUE_SEARCH;
}

LONG WINAPI filter(EXCEPTION_POINTERS* pointers) {
    hand_over(pointers);
    const Filter next = g_next.load();
    if (next != nullptr && next != &filter) return next(pointers);
    return EXCEPTION_CONTINUE_SEARCH;
}

// Replaces eu4.exe's import: the game's filter becomes Anvil's next one, and
// the game gets back the filter it replaced, as from the real function.
Filter WINAPI set_filter(Filter replacement) {
    if (replacement == &filter) return g_next.load();
    return g_next.exchange(replacement);
}

// Points every import of `function` in `image` at `replacement`.
size_t replace_imports(HMODULE image, const char* function, void* replacement) {
    auto* base = reinterpret_cast<uint8_t*>(image);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (dir.VirtualAddress == 0) return 0;
    size_t replaced = 0;
    for (auto* desc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); desc->Name != 0; ++desc) {
        if (desc->OriginalFirstThunk == 0) continue;
        const auto* names = reinterpret_cast<const IMAGE_THUNK_DATA64*>(base + desc->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + desc->FirstThunk);
        for (; names->u1.AddressOfData != 0; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal)) continue;
            const auto* by_name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(by_name->Name), function) != 0) continue;
            if (write_memory(&slots->u1.Function, &replacement, sizeof(replacement))) ++replaced;
        }
    }
    return replaced;
}

}  // namespace

bool install(const Setup& setup, std::string& error) {
    if (g_installed.exchange(true)) return true;
    g_setup = new Setup(setup);  // lives for the process
    g_main_thread = GetCurrentThreadId();
    std::error_code ignored;
    std::filesystem::create_directories(setup.crash_dir, ignored);
    std::swprintf(g_dir, std::size(g_dir), L"%ls\\", setup.crash_dir.wstring().c_str());
    std::swprintf(g_log, std::size(g_log), L"%ls", setup.log_file.wstring().c_str());
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        g_nt_create = reinterpret_cast<NtCreateFileFn>(GetProcAddress(ntdll, "NtCreateFile"));
        g_shutting_down = reinterpret_cast<RtlDllShutdownInProgressFn>(GetProcAddress(ntdll, "RtlDllShutdownInProgress"));
    }
    g_dir_handle = open_folder(setup.crash_dir.wstring().c_str());
    if (!setup.log_file.empty()) {
        g_log_dir = open_folder(setup.log_file.parent_path().wstring().c_str());
        std::swprintf(g_log_folder, std::size(g_log_folder), L"%ls\\", setup.log_file.parent_path().wstring().c_str());
        std::swprintf(g_log_name, std::size(g_log_name), L"%ls", setup.log_file.filename().wstring().c_str());
    }
    prune(kKeep);

    bool ok = true;
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_probe_go = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_probe_ok = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (g_probe_go != nullptr && g_probe_ok != nullptr) {
        HANDLE probe = CreateThread(nullptr, 64 * 1024, probe_main, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
        if (probe != nullptr) {
            CloseHandle(probe);
        } else {
            g_probe_go = g_probe_ok = nullptr;  // heap_available answers true: the report goes on as before
        }
    }
    HANDLE helper = g_wake != nullptr && g_done != nullptr
                        ? CreateThread(nullptr, 512 * 1024, helper_main, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, &g_helper)
                        : nullptr;
    if (helper == nullptr) {
        error = "cannot start the crash helper thread; no crash reports";
        g_wake = nullptr;
        ok = false;
    } else {
        g_helper_thread = helper;  // kept for the process: hand_over asks whether it still runs
    }
    if (AddVectoredExceptionHandler(1, vectored) == nullptr) {
        error = "cannot register the vectored exception handler";
        ok = false;
    }
    // Room for the handlers when this thread (the game's main thread)
    // overflows its stack. It also holds the CPU state Windows saves with the
    // exception, 11.5 KB with AMX, which the default leaves no room for; the
    // game's other threads get thread_guarantee() as they start.
    ULONG guarantee = 64 * 1024;
    SetThreadStackGuarantee(&guarantee);

    g_real_set = reinterpret_cast<SetFilterFn>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetUnhandledExceptionFilter"));
    if (g_real_set == nullptr) {
        error = "SetUnhandledExceptionFilter not found";
        return false;
    }
    const Filter previous = g_real_set(&filter);
    if (previous != &filter) g_next.store(previous);
    if (setup.image != nullptr &&
        replace_imports(setup.image, "SetUnhandledExceptionFilter", reinterpret_cast<void*>(&set_filter)) == 0) {
        error = "the game does not import SetUnhandledExceptionFilter; a filter it sets replaces Anvil's";
        ok = false;
    }
    return ok;
}

ULONG thread_guarantee_for(DWORD context_bytes) {
    constexpr DWORD kDefaultHolds = 8 * 1024;  // the default leaves about 12 KB
    constexpr DWORD kHandlers = 8 * 1024;      // dispatch ~1 KB, Anvil's handlers ~2 KB, the rest margin
    constexpr DWORD kPage = 4096;
    if (context_bytes <= kDefaultHolds) return 0;
    return (context_bytes + kHandlers + kPage - 1) / kPage * kPage;
}

ULONG thread_guarantee() {
    // Looked up: Windows 10 before build 20348 has no InitializeContext2, and
    // an import of it would keep version.dll (and the game) from loading.
    using InitializeContext2Fn = BOOL(WINAPI*)(PVOID, DWORD, PCONTEXT*, PDWORD, ULONG64);
    const auto initialize = reinterpret_cast<InitializeContext2Fn>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "InitializeContext2"));
    if (initialize == nullptr) return 0;
    DWORD length = 0;
    initialize(nullptr, CONTEXT_ALL | CONTEXT_XSTATE, nullptr, &length, GetEnabledXStateFeatures());
    return thread_guarantee_for(length);
}

bool guard_thread(ULONG guarantee) {
    constexpr ULONG_PTR kSmallestGuarded = 256 * 1024;
    if (guarantee == 0) return false;
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    if (high - low < kSmallestGuarded) return false;
    return SetThreadStackGuarantee(&guarantee) != FALSE;
}

void set_game_ready() { g_game_ready.store(true); }

void set_stage(const StageText* stage) {
    if (stage != nullptr) g_stage.store(stage, std::memory_order_release);
}

bool reported() { return g_reports.load(std::memory_order_acquire) > 0; }

bool helper_ready() { return g_helper_ready.load(std::memory_order_acquire); }

void set_exit(bool journal_ended) {
    Channel* channel = g_channel.load(std::memory_order_acquire);
    if (channel == nullptr) return;
    InterlockedExchange(&channel->journal_ended, journal_ended ? 1 : 0);
    InterlockedExchange(&channel->exiting, 1);
}

DWORD helper_process_id() {
    Channel* channel = g_channel.load(std::memory_order_acquire);
    return channel != nullptr && channel->ready != 0 ? GetProcessId(g_process) : 0;
}

bool crashed() {
    // A crash the game's own handler caught ends the process soon after.
    const auto last = static_cast<ULONGLONG>(InterlockedCompareExchange64(&g_last_fatal, 0, 0));
    return reported() || (last != 0 && GetTickCount64() - last < 30000);
}

void attach_plugins(const PluginSet* plugins) { g_plugins.store(plugins, std::memory_order_release); }

bool set_note(const AnvilPlugin* handle, NoteFn note, void* context) {
    const PluginRecord* owner = handle != nullptr ? handle->record : nullptr;
    if (owner == nullptr) return false;
    AcquireSRWLockExclusive(&g_note_lock);
    NoteSlot* slot = nullptr;
    for (NoteSlot& s : g_notes) {
        if (s.owner.load(std::memory_order_acquire) == owner) slot = &s;
    }
    for (size_t i = 0; slot == nullptr && note != nullptr && i < kNoteMax; ++i) {
        if (g_notes[i].owner.load(std::memory_order_acquire) == nullptr) {
            slot = &g_notes[i];
            slot->owner.store(owner, std::memory_order_release);
        }
    }
    const bool done = slot != nullptr || note == nullptr;
    if (slot != nullptr) {
        const uint32_t version = slot->version.load(std::memory_order_relaxed);
        slot->version.store(version + 1, std::memory_order_relaxed);  // odd: changing
        std::atomic_thread_fence(std::memory_order_release);
        slot->note.store(note, std::memory_order_relaxed);
        slot->context.store(context, std::memory_order_relaxed);
        slot->version.store(version + 2, std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&g_note_lock);
    return done;
}

bool check_filter(std::string& by) {
    if (g_real_set == nullptr) return true;
    const Filter current = g_real_set(&filter);
    if (current == &filter) return true;
    if (current == nullptr) {
        by = "a module cleared it; Anvil's filter is set again";
        return false;
    }
    g_real_set(current);  // the later filter stays on top
    char text[160];
    TextBuffer out(text, sizeof(text));
    describe_address(reinterpret_cast<uintptr_t>(current), sources_now(), out);
    by = std::string(out.view());
    return false;
}

}  // namespace anvil::crash
