// anvil-crash.exe: the crash helper process of a game with Anvil (ADR 0022).
//
// The game's crash capture (crash.cpp) starts it with a handle to the game,
// the shared channel (crash_channel.hpp) and two events. It waits:
//  - for a dump request: it writes a small minidump of the game from outside
//    (the crashed process's heap and loader lock play no part), keeps it as
//    <stem>.dmp in the crash folder and answers;
//  - for the game to end: when Anvil did not write the start's end in the
//    start journal, it writes it: `crash` after a crash report or a recent
//    fatal-looking exception; `clean` when Anvil's own exit began;
//    `session_end` when Windows was ending the session; `crash` for an
//    exception code as the exit code; else `outside` (killed, or ended
//    without its exit). Then it exits.
// It opens no window, reads nothing but the game's memory and its own
// arguments, and writes only in the crash folder and the start journal.
#include "core/crash_channel.hpp"
#include "core/safe_mode.hpp"

#include <windows.h>
#include <dbghelp.h>
#include <shellapi.h>

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <optional>
#include <string>

namespace {

using namespace anvil;
using crash::Channel;

using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                          PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);

struct Arguments {
    HANDLE game = nullptr;
    HANDLE channel = nullptr;
    HANDLE wake = nullptr;
    HANDLE done = nullptr;
    std::wstring crashes;
    std::wstring anvil;
    std::string start;
    bool no_answer = false;  // tests only (ANVIL_CRASH_TEST_NO_ANSWER=1): never answer a dump request
    // Tests only (ANVIL_CRASH_TEST_SESSION_ENDING=1): as if Windows were ending the session.
    bool session_ending = false;
};

HANDLE handle_value(const wchar_t* text) {
    wchar_t* end = nullptr;
    const unsigned long long value = std::wcstoull(text, &end, 10);
    return end != text && *end == L'\0' ? reinterpret_cast<HANDLE>(static_cast<uintptr_t>(value)) : nullptr;
}

std::optional<Arguments> parse(int argc, wchar_t** argv) {
    Arguments a;
    for (int i = 1; i < argc; ++i) {
        const std::wstring flag = argv[i];
        if (i + 1 >= argc) return std::nullopt;
        const wchar_t* value = argv[++i];
        if (flag == L"--game") a.game = handle_value(value);
        else if (flag == L"--channel") a.channel = handle_value(value);
        else if (flag == L"--wake") a.wake = handle_value(value);
        else if (flag == L"--done") a.done = handle_value(value);
        else if (flag == L"--crashes") a.crashes = value;
        else if (flag == L"--anvil") a.anvil = value;
        else if (flag == L"--start") {
            for (const wchar_t* c = value; *c != L'\0'; ++c) a.start += static_cast<char>(*c < 0x80 ? *c : L'?');
        } else {
            return std::nullopt;
        }
    }
    if (a.game == nullptr || a.channel == nullptr || a.wake == nullptr || a.done == nullptr || a.crashes.empty() ||
        a.anvil.empty() || a.start.empty()) {
        return std::nullopt;
    }
    wchar_t test[4] = {};
    a.no_answer = GetEnvironmentVariableW(L"ANVIL_CRASH_TEST_NO_ANSWER", test, 4) == 1 && test[0] == L'1';
    a.session_ending = GetEnvironmentVariableW(L"ANVIL_CRASH_TEST_SESSION_ENDING", test, 4) == 1 && test[0] == L'1';
    return a;
}

// pending-<game pid>.helper.dmp, deleted on close unless a dump keeps it.
HANDLE open_pending(const Arguments& a, DWORD game_pid) {
    wchar_t name[64];
    std::swprintf(name, std::size(name), crash::kHelperPending, game_pid);
    const std::wstring path = a.crashes + L"\\" + name;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                    nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return file;
    FILE_DISPOSITION_INFO remove{TRUE};
    if (!SetFileInformationByHandle(file, FileDispositionInfo, &remove, sizeof(remove))) {
        CloseHandle(file);
        DeleteFileW(path.c_str());
        return INVALID_HANDLE_VALUE;
    }
    return file;
}

// The pending file stays, as <stem>.dmp.
DWORD keep(HANDLE file, const std::wstring& target) {
    FILE_DISPOSITION_INFO stay{FALSE};
    if (!SetFileInformationByHandle(file, FileDispositionInfo, &stay, sizeof(stay))) return GetLastError();
    alignas(FILE_RENAME_INFO) unsigned char buffer[sizeof(FILE_RENAME_INFO) + sizeof(wchar_t) * (MAX_PATH * 2 + 80)] = {};
    if (target.size() >= MAX_PATH * 2 + 80) return ERROR_FILENAME_EXCED_RANGE;
    auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(buffer);
    rename->ReplaceIfExists = TRUE;
    rename->FileNameLength = static_cast<DWORD>(target.size() * sizeof(wchar_t));
    std::wmemcpy(rename->FileName, target.data(), target.size());
    if (!SetFileInformationByHandle(file, FileRenameInfo, rename,
                                    static_cast<DWORD>(sizeof(FILE_RENAME_INFO) + target.size() * sizeof(wchar_t)))) {
        return GetLastError();
    }
    return 0;
}

// The game's exception record and its context without the extended state
// (CONTEXT_XSTATE: the AVX, AVX-512 and AMX registers), copied into this
// process: false when the game's memory cannot be read or the context has
// no extended state.
struct PlainException {
    EXCEPTION_RECORD record{};
    alignas(16) CONTEXT context{};
    EXCEPTION_POINTERS pointers{};
};

bool read_without_xstate(HANDLE game, uint64_t remote, PlainException& out) {
    EXCEPTION_POINTERS there{};
    if (!ReadProcessMemory(game, reinterpret_cast<const void*>(static_cast<uintptr_t>(remote)), &there, sizeof(there),
                           nullptr) ||
        !ReadProcessMemory(game, there.ExceptionRecord, &out.record, sizeof(out.record), nullptr) ||
        !ReadProcessMemory(game, there.ContextRecord, &out.context, sizeof(out.context), nullptr)) {
        return false;
    }
    constexpr DWORD kXStateFlag = CONTEXT_XSTATE & ~CONTEXT_AMD64;
    if ((out.context.ContextFlags & kXStateFlag) == 0) return false;
    out.context.ContextFlags &= ~kXStateFlag;
    out.pointers.ExceptionRecord = &out.record;
    out.pointers.ContextRecord = &out.context;
    return true;
}

// One request: the dump into the pending file, kept as <stem>.dmp; a new
// pending file for the next one. 0, or the Win32 error.
DWORD write_dump(const Arguments& a, const Channel& channel, MiniDumpWriteDumpFn write, DWORD game_pid, HANDLE& file) {
    if (write == nullptr) return ERROR_PROC_NOT_FOUND;
    if (file == INVALID_HANDLE_VALUE) file = open_pending(a, game_pid);
    if (file == INVALID_HANDLE_VALUE) return ERROR_OPEN_FAILED;
    LARGE_INTEGER start{};
    if (!SetFilePointerEx(file, start, nullptr, FILE_BEGIN) || !SetEndOfFile(file)) return GetLastError();
    std::wstring stem;
    for (size_t i = 0; i < std::size(channel.stem) && channel.stem[i] != L'\0'; ++i) {
        const wchar_t c = channel.stem[i];
        if (c == L'\\' || c == L'/' || c == L':') return ERROR_INVALID_NAME;  // a name in the crash folder only
        stem += c;
    }
    if (stem.empty()) return ERROR_INVALID_NAME;
    MINIDUMP_EXCEPTION_INFORMATION exception{channel.thread,
                                             reinterpret_cast<PEXCEPTION_POINTERS>(static_cast<uintptr_t>(channel.pointers)),
                                             TRUE};
    const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
    if (!write(a.game, game_pid, file, type, &exception, nullptr, nullptr)) {
        const DWORD error = GetLastError();
        // On a host with AMX the writer failed in about one dump in ten
        // (0x8007012B) over a context with its extended state, as it did in
        // the game's process (crash.cpp, write_dump): such a dump is written
        // once more from this process's copy of the context without it.
        static PlainException plain;
        if (!read_without_xstate(a.game, channel.pointers, plain)) return error != 0 ? error : ERROR_GEN_FAILURE;
        if (!SetFilePointerEx(file, start, nullptr, FILE_BEGIN) || !SetEndOfFile(file)) return GetLastError();
        MINIDUMP_EXCEPTION_INFORMATION copy{channel.thread, &plain.pointers, FALSE};
        if (!write(a.game, game_pid, file, type, &copy, nullptr, nullptr)) {
            const DWORD second = GetLastError();
            return second != 0 ? second : ERROR_GEN_FAILURE;
        }
    }
    const DWORD kept = keep(file, a.crashes + L"\\" + stem + L".dmp");
    if (kept != 0) return kept;
    CloseHandle(file);
    file = open_pending(a, game_pid);
    return 0;
}

// How the game ended, when Anvil did not write it. `session_ending`: Windows
// was ending the session (shut down, restart, sign out) when it ended.
StartEnd ending(const Channel& channel, DWORD exit_code, bool session_ending) {
    const LONG64 last = InterlockedCompareExchange64(const_cast<volatile LONG64*>(&channel.last_fatal), 0, 0);
    const bool recent = last != 0 && GetTickCount64() - static_cast<ULONGLONG>(last) < 30000;
    if (channel.reports > 0 || recent) return StartEnd::crash;
    // Ended with the session: whatever code Windows gave the process, it is
    // not one of a crash.
    if (session_ending) return channel.exiting != 0 ? StartEnd::clean : StartEnd::session_end;
    // An exception's code as the exit code: Windows ended the process for an
    // unhandled exception, or a fail-fast.
    if ((exit_code & 0xF0000000u) == 0xC0000000u) return StartEnd::crash;
    return channel.exiting != 0 ? StartEnd::clean : StartEnd::outside;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    // When Windows ends the session it ends its processes from the highest
    // shutdown level down. The game keeps the default, 0x280; at 0x100, the
    // last level of applications, this process is ended after it, so it can
    // still see that the session ended the game (ADR 0022, A2).
    SetProcessShutdownParameters(0x100, SHUTDOWN_NORETRY);
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) return 2;
    const std::optional<Arguments> parsed = parse(argc, argv);
    LocalFree(argv);
    if (!parsed) return 2;
    const Arguments& a = *parsed;
    auto* channel = static_cast<Channel*>(MapViewOfFile(a.channel, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Channel)));
    if (channel == nullptr || channel->magic != Channel::kMagic || channel->version != Channel::kVersion) return 3;
    const DWORD game_pid = GetProcessId(a.game);
    if (game_pid == 0) return 4;

    MiniDumpWriteDumpFn write = nullptr;
    if (HMODULE dbghelp = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        write = reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(dbghelp, "MiniDumpWriteDump"));
    }
    HANDLE file = open_pending(a, game_pid);
    if (write != nullptr && file != INVALID_HANDLE_VALUE) InterlockedExchange(&channel->ready, 1);

    // The game first: once it has ended, a request left behind is moot.
    const HANDLE waits[2] = {a.game, a.wake};
    for (;;) {
        const DWORD woke = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        if (woke != WAIT_OBJECT_0 + 1) break;  // the game ended, or the wait failed
        if (a.no_answer) continue;
        const LONG number = InterlockedCompareExchange(&channel->requested, 0, 0);
        channel->error = write_dump(a, *channel, write, game_pid, file);
        InterlockedExchange(&channel->answered, number);
        SetEvent(a.done);
    }

    // The game has ended: its end in the journal, unless Anvil wrote it.
    if (WaitForSingleObject(a.game, 0) == WAIT_OBJECT_0 && channel->journal_ended == 0) {
        DWORD code = 0;
        GetExitCodeProcess(a.game, &code);
        record_end(a.anvil, a.start, ending(*channel, code, a.session_ending || GetSystemMetrics(SM_SHUTTINGDOWN) != 0));
    }
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);  // deleted unless kept
    return 0;
}
