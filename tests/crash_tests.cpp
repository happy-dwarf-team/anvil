// Crash capture tests (design §10, §12): attribution of addresses to changes
// and plugins, the stack walk through Anvil's stubs, the four levels, the
// report text, the safe-mode start marker, and real crashes in a child
// process (this executable with --child), which must write the report, chain
// to the filter it set itself and, on a stack overflow, a minidump.
//
// Usage: anvil_crash_tests              (runs everything)
//        anvil_crash_tests --child <mode> <dir>   (internal)
#include "control/anvil_control.h"
#include "core/changes.hpp"
#include "core/crash.hpp"
#include "core/crash_history.hpp"
#include "core/crash_report.hpp"
#include "core/log.hpp"
#include "core/safe_mode.hpp"
#include "core/seh_guard.hpp"
#include "plugin_set_fixture.hpp"

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace anvil;
namespace fs = std::filesystem;

// Executable scratch memory standing in for eu4.exe.
struct Scratch {
    uint8_t* base;
    size_t size;
    explicit Scratch(size_t bytes) : size(bytes) {
        base = static_cast<uint8_t*>(VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
        std::memset(base, 0xCC, bytes);
    }
    ~Scratch() { VirtualFree(base, 0, MEM_RELEASE); }
    uintptr_t at(size_t offset) const { return reinterpret_cast<uintptr_t>(base) + offset; }
    void put(size_t offset, const std::vector<uint8_t>& code) {
        std::memcpy(base + offset, code.data(), code.size());
        FlushInstructionCache(GetCurrentProcess(), base + offset, code.size());
    }
};

// int f(int x) { return x + 1; }: lea eax, [rcx+1]; 9x nop; ret
const std::vector<uint8_t> kAddOne = {0x8D, 0x41, 0x01, 0x90, 0x90, 0x90, 0x90, 0x90,
                                      0x90, 0x90, 0x90, 0x90, 0xC3};
using Fn = int (*)(int);

ChangeTarget in_image(uintptr_t address) { return {address, true, nullptr, nullptr, 0}; }

Fn g_next_a = nullptr, g_next_b = nullptr;
int detour_a(int x) { return g_next_a(x) + 100; }
int detour_b(int x) { return g_next_b(x) * 2; }

void** slot(Fn& next) { return reinterpret_cast<void**>(&next); }

uintptr_t stub_target(void* next) {
    uintptr_t target = 0;
    std::memcpy(&target, static_cast<uint8_t*>(next) + 8, sizeof(target));
    return target;
}

// This executable as a plugin's entry DLL (plugin "crasher" below), so a crash
// in its code is a crash in the plugin's code.
extern "C" __declspec(dllexport) AnvilResult anvil_plugin_load(const AnvilHost*, AnvilPlugin*) { return ANVIL_OK; }

fs::path this_executable() {
    wchar_t self[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)));
    return self;
}

// A plugin of the start with plugin.toml's `extra`; its entry is mod-probe's
// DLL, so it loads, unless `entry` names another (an absolute path).
anvil::ResolvedPlugin& add_plugin(TestStart& start, const std::string& id, const std::string& extra = "",
                                  const fs::path& entry = mod_probe_dir() / "mod-probe.dll") {
    anvil::ResolvedPlugin& r = start.add(plugin_toml(id, extra));
    r.manifest.entry = narrow(entry.wstring());
    return r;
}

// One symbol `name` at `rva` with `size` declared bytes.
PluginSymbols symbols(uintptr_t base, const char* name, uint32_t rva, size_t size) {
    SymbolFile file;
    Symbol s;
    s.name = name;
    s.kind = SymbolKind::Function;
    s.rva = rva;
    s.bytes.assign(size, 0x90);
    s.mask.assign(size, 0xFF);
    file.symbols.push_back(s);
    SymbolVerification verified;
    verified.symbols.push_back({rva, {}});
    return PluginSymbols(file, verified, base);
}

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

// A strict enough JSON check: one value, strings, numbers, literals, nesting.
struct Json {
    std::string_view s;
    size_t i = 0;
    void ws() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i;
    }
    bool literal(std::string_view word) {
        if (s.substr(i, word.size()) != word) return false;
        i += word.size();
        return true;
    }
    bool string() {
        if (i >= s.size() || s[i] != '"') return false;
        for (++i; i < s.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            if (c == '"') return ++i, true;
            if (c < 0x20) return false;
            if (c == '\\') {
                if (++i >= s.size()) return false;
                if (s[i] == 'u') {
                    if (i + 4 >= s.size()) return false;
                    i += 4;
                } else if (std::string_view("\"\\/bfnrt").find(s[i]) == std::string_view::npos) {
                    return false;
                }
            }
        }
        return false;
    }
    bool number() {
        const size_t start = i;
        if (i < s.size() && s[i] == '-') ++i;
        while (i < s.size() && ((s[i] >= '0' && s[i] <= '9') || s[i] == '.' || s[i] == 'e' || s[i] == 'E' || s[i] == '+')) ++i;
        return i > start;
    }
    bool value() {
        ws();
        if (i >= s.size()) return false;
        if (s[i] == '{') {
            ++i;
            ws();
            if (i < s.size() && s[i] == '}') return ++i, true;
            for (;;) {
                ws();
                if (!string()) return false;
                ws();
                if (i >= s.size() || s[i++] != ':') return false;
                if (!value()) return false;
                ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                return i < s.size() && s[i++] == '}';
            }
        }
        if (s[i] == '[') {
            ++i;
            ws();
            if (i < s.size() && s[i] == ']') return ++i, true;
            for (;;) {
                if (!value()) return false;
                ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                return i < s.size() && s[i++] == ']';
            }
        }
        if (s[i] == '"') return string();
        if (literal("true") || literal("false") || literal("null")) return true;
        return number();
    }
    static bool valid(std::string_view text) {
        Json j{text};
        if (!j.value()) return false;
        j.ws();
        return j.i == text.size();
    }
};

std::string read_file(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

// ---- a mid hook that walks its own stack -------------------------------------

Frame g_walked[32];
size_t g_walked_count = 0;
const CrashSources* g_walk_sources = nullptr;

void walk_here(AnvilCpuContext*, void*) {
    CONTEXT ctx{};
    RtlCaptureContext(&ctx);
    const auto* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    g_walked_count = walk_stack(ctx, reinterpret_cast<uintptr_t>(tib->StackLimit),
                                reinterpret_cast<uintptr_t>(tib->StackBase), *g_walk_sources, g_walked, 32);
}

__declspec(noinline) int call_scratch(Fn f, int x) { return f(x) + 1; }

void quiet(AnvilCpuContext*, void*) {}

// ---- a fault in a call stub ----------------------------------------------------

// The game's function of the call stub test, f(table) calls table[1](table).
using TableFn = int (*)(void* const* table);
int seven(void* const*) { return 7; }

// The walks from a fault in a call stub's jump (+27): from the fault's own
// context, then as if the same thread had stopped at the stub's push (+21) and
// at its call (+0), where the stub has pushed nothing onto the game's stack.
struct StubWalk {
    Frame frames[16];
    size_t count = 0;
};
StubWalk g_stub_walks[3];
uintptr_t g_fault_rip = 0;

int walk_stub_fault(EXCEPTION_POINTERS* e) {
    const auto* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    const auto low = reinterpret_cast<uintptr_t>(tib->StackLimit);
    const auto high = reinterpret_cast<uintptr_t>(tib->StackBase);
    CONTEXT ctx = *e->ContextRecord;
    g_fault_rip = ctx.Rip;
    g_stub_walks[0].count = walk_stack(ctx, low, high, *g_walk_sources, g_stub_walks[0].frames, 16);
    ctx.Rsp += 8;
    for (size_t i = 1; i < 3; ++i) {
        ctx.Rip = g_fault_rip - 27 + (i == 1 ? 21 : 0);
        g_stub_walks[i].count = walk_stack(ctx, low, high, *g_walk_sources, g_stub_walks[i].frames, 16);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

// True when f(table) faults; the walks above are then from that fault.
__declspec(noinline) bool faults(TableFn f, void* const* table, int& result) {
    __try {
        result = f(table);
        return false;
    } __except (walk_stub_fault(GetExceptionInformation())) {
        return true;
    }
}

// Start ids of processes that cannot run (no such pid).
constexpr const char* kGone1 = "999999999-0000000000000001";
constexpr const char* kGone2 = "999999999-0000000000000002";
constexpr const char* kGone3 = "999999999-0000000000000003";
constexpr const char* kGone4 = "999999999-0000000000000004";

// ---- the child process ---------------------------------------------------------

volatile int* volatile g_null = nullptr;
volatile bool g_stop = false;
fs::path g_child_dir;

__declspec(noinline) void crash_here() { *g_null = 1; }

// A plugin's mid-hook callback that crashes: the walk leaves it through the
// context stub.
void crash_in_callback(AnvilCpuContext*, void*) { crash_here(); }

// Notes of the child's plugins: one says whether rsp is in the stack it was
// given, one faults after a line and a half.
size_t note_rsp(void*, const AnvilControlCrashScope* scope, char* out, size_t capacity) {
    const auto& c = *static_cast<const CONTEXT*>(scope->context);
    const bool inside = c.Rsp >= scope->stack_low && c.Rsp < scope->stack_high;
    // The exception, appended in 1.26: crash_here() writes to address 0.
    const auto* e = scope->size >= offsetof(AnvilControlCrashScope, exception) + sizeof(scope->exception)
                        ? static_cast<const EXCEPTION_RECORD*>(scope->exception)
                        : nullptr;
    const bool null_write = e != nullptr && e->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
                            e->NumberParameters >= 2 && e->ExceptionInformation[0] == 1 &&
                            e->ExceptionInformation[1] == 0;
    // The unwound frames, appended in 1.27: the crash address first, then
    // crash_here()'s callers up to the thread's start.
    const bool has_frames = scope->size >= offsetof(AnvilControlCrashScope, frame_count) + sizeof(scope->frame_count);
    const char* frames = !has_frames                                         ? "no frames"
                         : scope->frame_count >= 3 && scope->frames[0] == c.Rip ? "frames from rip"
                                                                                : "other frames";
    // A byte of cp1252 (as in a game's key) must not reach the JSON as it is.
    const int n = std::snprintf(out, capacity, "rsp %s the stack\n%s\n%s\ncaf\xE9\n", inside ? "inside" : "outside",
                                null_write ? "a write to 0" : "another exception", frames);
    return n > 0 ? static_cast<size_t>(n) : 0;
}
// A note with nothing to say this time.
size_t note_silent(void*, const AnvilControlCrashScope*, char*, size_t) { return 0; }
size_t note_fault(void*, const AnvilControlCrashScope*, char* out, size_t) {
    std::memcpy(out, "before the fault\nhalf", 21);
    crash_here();
    return 21;
}

// The size of a CONTEXT with every extended state the host enables: what
// Windows puts on the crashed thread's stack before it calls any handler.
DWORD exception_context_bytes() {
    DWORD length = 0;
    InitializeContext2(nullptr, CONTEXT_ALL | CONTEXT_XSTATE, nullptr, &length, GetEnabledXStateFeatures());
    return length;
}

// The stack guarantee a thread has: SetThreadStackGuarantee with 0 reads it.
ULONG current_guarantee() {
    ULONG size = 0;
    SetThreadStackGuarantee(&size);
    return size;
}

// Runs `body` on a thread with a stack reservation of `reserve` bytes.
DWORD on_thread(SIZE_T reserve, DWORD(WINAPI* body)(LPVOID)) {
    HANDLE thread = CreateThread(nullptr, reserve, body, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (thread == nullptr) return 0;
    WaitForSingleObject(thread, 60000);
    DWORD result = 0;
    GetExitCodeThread(thread, &result);
    CloseHandle(thread);
    return result;
}

__declspec(noinline) int recurse(int depth) {
    volatile char pad[256];
    pad[0] = static_cast<char>(depth);
    if (g_stop) return pad[0];
    return recurse(depth + 1) + pad[0];
}

// The game's own filter in the child: proves Anvil's filter called it.
LONG WINAPI child_next_filter(EXCEPTION_POINTERS*) {
    const HANDLE file = CreateFileW((g_child_dir / "next-filter.txt").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    TerminateProcess(GetCurrentProcess(), 0xC0DE);
    return EXCEPTION_EXECUTE_HANDLER;
}

// As EU4's filter after a crash on one of its other threads: it starts its
// crash reporter and keeps the crashed thread, while the main thread goes on
// to the menu (seen in the game, #82).
HANDLE g_handed_over = nullptr;
LONG WINAPI child_keep_running_filter(EXCEPTION_POINTERS*) {
    SetEvent(g_handed_over);
    Sleep(INFINITE);
    return EXCEPTION_EXECUTE_HANDLER;
}

// A fatal-looking exception a frame handler catches, as the game's own
// handlers catch some: the vectored handler records it all the same.
__declspec(noinline) void raise_handled(DWORD code) {
    __try {
        RaiseException(code, 0, 0, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// A crash as the process exits: the loader calls this executable's TLS
// callbacks with DLL_PROCESS_DETACH after ExitProcess has ended every other
// thread, Anvil's crash helper too (registered below main's namespace).
volatile bool g_overflow_at_exit = false;
void NTAPI exit_overflow(PVOID, DWORD reason, PVOID) {
    if (reason == DLL_PROCESS_DETACH && g_overflow_at_exit) (void)recurse(0);
}

// The non-pending minidumps in the crash folder.
size_t kept_dumps(const fs::path& crashes) {
    size_t count = 0;
    for (const auto& entry : fs::directory_iterator(crashes)) {
        std::error_code ec;
        if (entry.path().extension() == L".dmp" && entry.path().filename().wstring().rfind(L"pending-", 0) != 0 &&
            fs::file_size(entry.path(), ec) > 0 && !ec) {
            ++count;
        }
    }
    return count;
}

int child(const std::string& mode, const fs::path& dir) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    if (mode == "dllmain") {
        // version.dll in a game process: from then on, new threads get the
        // guarantee this host needs (none without AMX), unless their stack is
        // under 256 KB.
        wchar_t dll[MAX_PATH * 2] = {};
        GetEnvironmentVariableW(L"ANVIL_TEST_VERSION_DLL", dll, static_cast<DWORD>(std::size(dll)));
        const auto guarantee = [](LPVOID) -> DWORD { return current_guarantee(); };
        const DWORD before = on_thread(256 * 1024, guarantee);
        SetEnvironmentVariableW(L"ANVIL_ANY_EXE", L"1");
        if (LoadLibraryExW(dll, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH) == nullptr) return 15;
        const ULONG expected = crash::thread_guarantee();
        const DWORD large = on_thread(256 * 1024, guarantee);
        const DWORD small = on_thread(128 * 1024, guarantee);
        std::printf("expected %lu; default %lu, 256 KB thread %lu, 128 KB thread %lu\n", expected, before, large, small);
        const bool ok = (expected == 0 ? large == before : large >= expected) && small == before;
        return ok ? 0 : 16;
    }
    g_child_dir = dir;
    static Scratch image(0x10000);
    image.put(0x100, kAddOne);
    image.put(0x200, kAddOne);
    image.put(0x300, kAddOne);
    // The plugins of the start: crasher, whose DLL is this executable, and
    // patcher, which declares the symbol it patches.
    static TestStart& plugins = *new TestStart(image.at(0), 0x10000);
    add_plugin(plugins, "crasher", "issues = \"https://example.org/crasher/issues\"\n", this_executable());
    add_plugin(plugins, "patcher", "issues = \"https://example.org/patcher/issues\"\n").symbols =
        symbols(image.at(0), "add_one", 0x200, kAddOne.size());
    // silent: a note that writes nothing.
    add_plugin(plugins, "silent", "issues = \"https://example.org/silent/issues\"\n");
    plugins.make();
    if (plugins.load("crasher") == nullptr || plugins.load("patcher") == nullptr || plugins.load("silent") == nullptr) {
        return 17;
    }
    ChangeRegistry& registry = plugins.changes;
    const OwnerId crasher = plugins.handle("crasher")->owner;
    const OwnerId patcher = plugins.handle("patcher")->owner;
    const uint8_t ud2[] = {0x0F, 0x0B};
    if (registry.patch_bytes(patcher, in_image(image.at(0x200)), ud2, sizeof(ud2)) != ChangeStatus::Ok) return 10;
    if (mode == "mid") {
        // Mid hooks at two sites share the context stub; the crash is under the second.
        if (registry.mid_hook(patcher, in_image(image.at(0x300)), quiet, nullptr) != ChangeStatus::Ok) return 15;
        if (registry.mid_hook(crasher, in_image(image.at(0x100)), crash_in_callback, nullptr) != ChangeStatus::Ok) {
            return 16;
        }
    }

    std::ofstream(dir / "anvil.log") << "[    1.0 ms] info  [anvil] line one\r\n[    2.0 ms] info  [anvil] line two\r\n";
    crash::Setup setup;
    setup.crash_dir = dir / "crashes";
    setup.log_file = dir / "anvil.log";
    setup.image = GetModuleHandleW(nullptr);
    setup.sources.changes = &registry;
    setup.sources.plugins = &plugins.set();
    setup.sources.image_base = image.at(0);
    setup.sources.image_size = 0x10000;
    setup.sources.image_name = "game.exe";
    setup.sources.build_id = "test-build";
    setup.anvil_version = "9.9.9";
    QueryPerformanceCounter(&setup.start);
    // The start journal as the runtime keeps it: this start goes in before install.
    static StartJournal journal;
    const StartRecord start = journal.begin(dir, current_start_id());
    setup.unfinished_starts = start.unfinished;
    setup.start_id = current_start_id();
    // The helper process (anvil-crash.exe) when the parent passes it.
    wchar_t helper[MAX_PATH * 2] = {};
    if (GetEnvironmentVariableW(L"ANVIL_TEST_CRASH_HELPER", helper, static_cast<DWORD>(std::size(helper))) > 0) {
        setup.helper = helper;
        setup.anvil_dir = dir;
        wchar_t ms[16] = {};
        if (GetEnvironmentVariableW(L"ANVIL_TEST_HELPER_DUMP_MS", ms, 16) > 0) setup.helper_dump_ms = std::wcstoul(ms, nullptr, 10);
    }
    std::string error;
    if (!crash::install(setup, error)) {
        std::printf("install: %s\n", error.c_str());
        return 11;
    }
    if (!setup.helper.empty()) {
        // Ready before anything can crash; the parent waits for it to end.
        for (int i = 0; i < 1000 && crash::helper_process_id() == 0; ++i) Sleep(10);
        if (crash::helper_process_id() == 0) return 19;
        std::ofstream(dir / "helper-pid.txt") << crash::helper_process_id();
    }
    if (!crash::set_note(plugins.handle("crasher"), note_rsp, nullptr) ||
        !crash::set_note(plugins.handle("patcher"), note_fault, nullptr) ||
        !crash::set_note(plugins.handle("silent"), note_silent, nullptr)) {
        return 18;
    }
    // As the game does after Anvil's entry: through its own import.
    const bool keep_running = mode == "survive" || mode == "again";
    // As the runtime does as the main menu goes away for a game to load.
    static const crash::StageText loading{stage_key(StartStage::loading), stage_words(StartStage::loading)};
    if (mode == "survive") {
        journal.stage(StartStage::loading);
        crash::set_stage(&loading);
    }
    g_handed_over = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SetUnhandledExceptionFilter(keep_running ? child_keep_running_filter : child_next_filter);
    if (mode == "exit-overflow") {
        g_overflow_at_exit = true;
        ExitProcess(0x5AFE);
    }
    // Ended from outside: no exit of its own, no crash.
    if (mode == "killed") TerminateProcess(GetCurrentProcess(), 1);
    // The same with an exception's code as the exit code (STATUS_CONTROL_C_EXIT).
    if (mode == "killed-code") TerminateProcess(GetCurrentProcess(), 0xC000013A);
    // Anvil's exit began but could not write the end (the journal's lock was held).
    if (mode == "exit-unwritten") {
        crash::set_exit(false);
        TerminateProcess(GetCurrentProcess(), 0);
    }

    DWORD (WINAPI *body)(LPVOID) = nullptr;
    if (mode == "av" || mode == "survive" || mode == "again") {
        body = [](LPVOID) -> DWORD {
            crash_here();
            return 0;
        };
    } else if (mode == "seen-ring") {
        body = [](LPVOID) -> DWORD {
            // More fatal-looking exceptions than the report lists, all caught,
            // then the crash: the report keeps the last ones.
            for (int i = 0; i < 12; ++i) raise_handled(EXCEPTION_INT_DIVIDE_BY_ZERO);
            for (int i = 0; i < 7; ++i) raise_handled(EXCEPTION_ARRAY_BOUNDS_EXCEEDED);
            crash_here();
            return 0;
        };
    } else if (mode == "change" || mode == "mid") {
        body = [](LPVOID p) -> DWORD {
            return static_cast<DWORD>(call_scratch(reinterpret_cast<Fn>(p), 1));
        };
    } else if (mode == "heap-locked") {
        body = [](LPVOID) -> DWORD {
            // As a crash inside HeapAlloc on a corrupted heap: this thread
            // holds the process heap's lock (anvil#458).
            for (int i = 0; i < 500 && !crash::helper_ready(); ++i) Sleep(10);
            HeapLock(GetProcessHeap());
            crash_here();
            return 0;
        };
    } else if (mode == "handled-overflow") {
        body = [](LPVOID) -> DWORD {
            crash::guard_thread(crash::thread_guarantee());
            // As a plugin's load that recurses without end: Anvil's guard
            // catches it and the game goes on, until a real crash later.
            unsigned long code = 0;
            if (call_guarded([](void*) { (void)recurse(0); }, nullptr, &code) || code != EXCEPTION_STACK_OVERFLOW) {
                return 21;
            }
            crash_here();
            return 0;
        };
    } else if (mode == "overflow") {
        body = [](LPVOID) -> DWORD {
            // What version.dll's DllMain does as one of the game's threads
            // starts: a guarantee only where the host's exception context
            // does not fit in the default (AMX).
            crash::guard_thread(crash::thread_guarantee());
            return static_cast<DWORD>(recurse(0));
        };
    } else {
        return 12;
    }
    if (mode == "again") {
        // Crashes one after another, each on a thread the game's filter keeps,
        // while the game goes on: each gets a report, up to the process's 4.
        for (int i = 0; i < 5; ++i) {
            ResetEvent(g_handed_over);
            HANDLE crashing = CreateThread(nullptr, 256 * 1024, body, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
            if (crashing == nullptr || WaitForSingleObject(g_handed_over, 60000) != WAIT_OBJECT_0) return 14;
            CloseHandle(crashing);
        }
        ExitProcess(0x5AFE);
    }
    // A thread of its own with the default stack guarantee, like the game's
    // (but see crash::thread_guarantee).
    HANDLE thread = CreateThread(nullptr, 256 * 1024, body,
                                 reinterpret_cast<void*>(image.at(mode == "mid" ? 0x100 : 0x200)),
                                 STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!keep_running) {
        WaitForSingleObject(thread, 60000);
        return 13;  // not reached: the crash ends the process
    }
    // The game goes on after the hand-over: readiness, then a normal exit,
    // as runtime.cpp handles them.
    if (WaitForSingleObject(g_handed_over, 60000) != WAIT_OBJECT_0) return 14;
    if (kept_dumps(dir / "crashes") == 1) std::ofstream(dir / "dump-while-running.txt") << "yes";
    journal.stage(StartStage::in_game);
    // As runtime.cpp's shutdown: after a crash report the end stays for the next start.
    if (journal.active() && !crash::reported()) journal.end(crash::crashed() ? StartEnd::crash : StartEnd::clean);
    ExitProcess(0x5AFE);
}

// ---- the parent side -------------------------------------------------------------

struct ChildResult {
    std::string mode;
    int failures_before = 0;  // g_failures when the child had ended
    std::string output;       // the child's stdout and stderr
    std::string listing;      // the crash folder after the child
    DWORD exit = 0;
    std::string json, text;
    std::vector<fs::path> reports;  // *.json in the crash folder
    bool dump = false;
    bool next_filter = false;
    bool pending_left = false;
    std::string journal;  // the start journal once the child (and its helper process) ended
    bool helper = false;  // the child had a helper process
    ULONGLONG ms = 0;     // from the child's start to its end
};

ChildResult run_child(const char* mode, const fs::path& dir) {
    ChildResult r;
    fs::remove_all(dir);
    fs::create_directories(dir / "crashes");
    fs::create_directories(dir / "data" / "anvil");
    std::ofstream(dir / "data" / "anvil" / "unfinished-starts.txt") << "1\n";  // one failed start before this one
    // Older reports: the oldest go, 10 stay.
    for (int i = 0; i < 12; ++i) {
        char stem[32];
        std::snprintf(stem, sizeof(stem), "2000-01-01_00-00-%02d", i);
        std::ofstream(dir / "crashes" / (std::string(stem) + ".json")) << "{}";
        std::ofstream(dir / "crashes" / (std::string(stem) + ".txt")) << "old";
    }
    wchar_t self[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)));
    std::wstring command = L"\"" + std::wstring(self) + L"\" --child " + widen(mode) + L" \"" + dir.wstring() + L"\"";
    // The child's output goes to a file, printed when a check fails.
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    const fs::path output = dir / "child-output.txt";
    HANDLE out = CreateFileW(output.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOW si{sizeof(si)};
    if (out != INVALID_HANDLE_VALUE) {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        si.hStdOutput = out;
        si.hStdError = out;
    }
    PROCESS_INFORMATION pi{};
    r.mode = mode;
    const ULONGLONG start = GetTickCount64();
    const BOOL started =
        CreateProcessW(nullptr, command.data(), nullptr, nullptr, out != INVALID_HANDLE_VALUE, 0, nullptr, nullptr, &si, &pi);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (!started) return r;
    if (WaitForSingleObject(pi.hProcess, 90000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 99);
    r.ms = GetTickCount64() - start;
    GetExitCodeProcess(pi.hProcess, &r.exit);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    // The helper process records the end and goes right after the child.
    if (const std::string pid = read_file(dir / "helper-pid.txt"); !pid.empty()) {
        r.helper = true;
        if (const HANDLE helper = OpenProcess(SYNCHRONIZE, FALSE, std::strtoul(pid.c_str(), nullptr, 10))) {
            WaitForSingleObject(helper, 10000);
            CloseHandle(helper);
        }
    }
    r.journal = read_file(dir / "data" / "anvil" / "start-journal.txt");
    r.failures_before = g_failures;
    r.output = read_file(output);
    for (const auto& entry : fs::directory_iterator(dir / "crashes")) {
        const auto name = entry.path().filename().wstring();
        if (name.rfind(L"2000-", 0) != 0) {
            // A file another process still holds (an antivirus scanning the
            // dump) can be listed while its size cannot be read.
            std::error_code ec;
            const auto size = fs::file_size(entry.path(), ec);
            r.listing += " " + entry.path().filename().string() + " (" +
                         (ec ? "size unknown: " + ec.message() : std::to_string(size) + " B") + ")";
        }
        if (entry.path().extension() == L".json") r.reports.push_back(entry.path());
        if (name.rfind(L"pending-", 0) == 0) r.pending_left = true;
    }
    r.dump = kept_dumps(dir / "crashes") == 1;
    for (const auto& report : r.reports) {
        if (report.filename().wstring().rfind(L"2000-", 0) == 0) continue;
        r.json = read_file(report);
        auto text = report;
        r.text = read_file(text.replace_extension(L".txt"));
    }
    r.next_filter = fs::exists(dir / "next-filter.txt");
    return r;
}

// After a child test's checks: when one failed, what the child did, so that a
// failure explains itself (#98).
void explain(const ChildResult& r) {
    if (g_failures == r.failures_before) return;
    std::printf("  child %s: exit 0x%08lX after %llu ms, next filter %s, crash folder:%s\n", r.mode.c_str(), r.exit, r.ms,
                r.next_filter ? "called" : "not called", r.listing.empty() ? " (nothing new)" : r.listing.c_str());
    // The report's own word on its minidump: where it went, or why there is none.
    if (const size_t at = r.text.find("Minidump:"); at != std::string::npos) {
        std::printf("  report: %s\n", r.text.substr(at, r.text.find_first_of("\r\n", at) - at).c_str());
    } else if (!r.text.empty()) {
        std::printf("  report: no Minidump line\n");
    }
    if (!r.output.empty()) std::printf("  child output:\n%s\n", r.output.c_str());
}

// The codes of a report's earlier_exceptions, in order.
std::vector<std::string> earlier_codes(const std::string& json) {
    std::vector<std::string> codes;
    const size_t earlier = json.find("\"earlier_exceptions\": [");
    if (earlier == std::string::npos) return codes;
    const std::string list = json.substr(earlier, json.find(']', earlier) - earlier);
    const std::string key = "{\"code\": \"";
    for (size_t at = list.find(key); at != std::string::npos; at = list.find(key, at + 1)) {
        codes.push_back(list.substr(at + key.size(), 10));
    }
    return codes;
}

}  // namespace

#pragma comment(linker, "/INCLUDE:_tls_used")
#pragma comment(linker, "/INCLUDE:anvil_test_exit_overflow")
extern "C" {
#pragma const_seg(".CRT$XLB")
extern const PIMAGE_TLS_CALLBACK anvil_test_exit_overflow;
const PIMAGE_TLS_CALLBACK anvil_test_exit_overflow = exit_overflow;
#pragma const_seg()
}

// The program as a helper process: its mode is on the command line.
int test_mode(int argc, char** argv) {
    if (argc == 4 && std::string(argv[1]) == "--child") return child(argv[2], argv[3]);
    return -1;
}
ANVIL_TEST_MODE(test_mode);

anvil_test::Sequence main_sequence(int argc, char** argv) {

    co_yield "crash: addresses in changed bytes, next stubs and trampolines name their changes";
    anvil_test::guarded([] {
        Scratch image(0x10000);
        image.put(0x100, kAddOne);
        ChangeRegistry r(image.at(0), 0x10000);
        const OwnerId a = r.add_owner("a"), b = r.add_owner("b");
        ChangeTarget t = in_image(image.at(0x100));
        t.symbol = "add_one";
        ChangeId ia = 0, ib = 0;
        CHECK(r.hook_function(a, t, reinterpret_cast<void*>(&detour_a), slot(g_next_a), &ia) == ChangeStatus::Ok);
        CHECK(r.hook_function(b, t, reinterpret_cast<void*>(&detour_b), slot(g_next_b), &ib) == ChangeStatus::Ok);
        CHECK(reinterpret_cast<Fn>(image.at(0x100))(1) == 104);

        AddressAttribution at;
        CHECK(r.attribute(image.at(0x102), at));
        CHECK(at.role == AddressRole::ChangedBytes);
        CHECK(at.site == image.at(0x100));
        CHECK((at.count == 2 && at.total == 2));
        CHECK((at.changes[0].owner == a && at.changes[0].id == ia && at.changes[1].owner == b));
        CHECK(at.changes[0].kind == ChangeKind::FunctionHook);
        CHECK(std::string(at.changes[0].symbol) == "add_one");
        CHECK(contains(at.changes[0].label, "function hook"));

        // A link's own next stub: that link only.
        CHECK(r.attribute(reinterpret_cast<uintptr_t>(g_next_a) + 3, at));
        CHECK((at.role == AddressRole::Stub && at.count == 1 && at.changes[0].owner == a));
        CHECK(!at.context_return);

        // The innermost next leads to the trampoline: the copy of 0x100.
        const uintptr_t trampoline = stub_target(reinterpret_cast<void*>(g_next_b));
        CHECK(r.attribute(trampoline, at));
        CHECK((at.role == AddressRole::Trampoline && at.original == image.at(0x100) && at.count == 2));
        CHECK(r.attribute(trampoline + 3, at));
        CHECK(at.original == image.at(0x103));

        // A short jz, the last stolen instruction, is 4 bytes longer in the
        // copy: any offset inside its 6 bytes there names the jz itself.
        image.put(0x200, {0x90, 0x90, 0x90, 0x74, 0x01, 0x90, 0xC3});
        Fn next_wide = nullptr;
        CHECK(r.hook_function(a, in_image(image.at(0x200)), reinterpret_cast<void*>(&detour_a), slot(next_wide)) ==
              ChangeStatus::Ok);
        const uintptr_t wide = stub_target(reinterpret_cast<void*>(next_wide));
        CHECK(r.attribute(wide + 2, at));
        CHECK((at.role == AddressRole::Trampoline && at.original == image.at(0x202)));
        CHECK(r.attribute(wide + 3, at));
        CHECK((at.role == AddressRole::Trampoline && at.original == image.at(0x203)));
        CHECK(r.attribute(wide + 8, at));
        CHECK((at.role == AddressRole::Trampoline && at.original == image.at(0x203)));

        // Outside everything.
        CHECK(r.attribute(image.at(0x400), at));
        CHECK((at.role == AddressRole::None && at.count == 0));
        CHECK(r.attribute(reinterpret_cast<uintptr_t>(&detour_a), at));
        CHECK(at.role == AddressRole::None);

        // A removed link's stub stays its own; its bytes are no longer changed.
        void* next_a = reinterpret_cast<void*>(g_next_a);
        CHECK(r.remove(b, ib) == ChangeStatus::Ok);
        CHECK(r.remove(a, ia) == ChangeStatus::Ok);
        CHECK(r.attribute(reinterpret_cast<uintptr_t>(next_a), at));
        CHECK((at.role == AddressRole::Stub && at.count == 1 && at.changes[0].owner == a));
        CHECK(r.attribute(image.at(0x102), at));
        CHECK(at.role == AddressRole::None);
    });

    co_yield "crash: byte patches shared by two owners list both";
    anvil_test::guarded([] {
        Scratch image(0x10000);
        image.put(0x100, kAddOne);
        ChangeRegistry r(image.at(0), 0x10000);
        const OwnerId a = r.add_owner("a"), b = r.add_owner("b");
        const uint8_t nop[] = {0x90};
        CHECK(r.patch_bytes(a, in_image(image.at(0x101)), nop, 1) == ChangeStatus::Ok);
        CHECK(r.patch_bytes(b, in_image(image.at(0x101)), nop, 1) == ChangeStatus::Ok);
        AddressAttribution at;
        CHECK(r.attribute(image.at(0x101), at));
        CHECK((at.role == AddressRole::ChangedBytes && at.count == 2));
        CHECK(at.changes[0].kind == ChangeKind::BytePatch);
        CHECK(r.attribute(image.at(0x102), at));
        CHECK(at.role == AddressRole::None);
    });

    co_yield "crash: the stack walk passes a mid hook's context stub to the hooked site and its caller";
    anvil_test::guarded([] {
        Scratch image(0x10000);
        image.put(0x100, kAddOne);
        image.put(0x200, kAddOne);
        TestStart start(image.at(0), 0x10000);
        add_plugin(start, "m").symbols = symbols(image.at(0), "add_one", 0x100, kAddOne.size());
        start.make();
        ChangeRegistry& r = start.changes;
        const OwnerId m = start.handle("m")->owner;
        CrashSources sources;
        sources.changes = &r;
        sources.plugins = &start.set();
        sources.image_base = image.at(0);
        sources.image_size = 0x10000;
        g_walk_sources = &sources;
        // Another site first: both enter one shared context stub, and the
        // walk must still find the site it came from.
        CHECK(r.mid_hook(m, in_image(image.at(0x200)), quiet, nullptr) == ChangeStatus::Ok);
        CHECK(r.mid_hook(m, in_image(image.at(0x100)), walk_here, nullptr) == ChangeStatus::Ok);
        CHECK(reinterpret_cast<Fn>(image.at(0x200))(1) == 2);
        g_walked_count = 0;
        CHECK(call_scratch(reinterpret_cast<Fn>(image.at(0x100)), 1) == 3);
        size_t stub = g_walked_count;
        for (size_t i = 0; i < g_walked_count; ++i) {
            if (g_walked[i].where.change.context_return) {
                stub = i;
                break;
            }
        }
        CHECK(stub + 2 < g_walked_count);
        if (stub + 2 < g_walked_count) {
            const Frame& stub_frame = g_walked[stub];
            CHECK(stub_frame.where.change.role == AddressRole::Stub);
            CHECK(stub_frame.where.change.site == image.at(0x100));
            CHECK((stub_frame.where.change.count == 1 && stub_frame.where.change.changes[0].owner == m));
            CHECK(contains(stub_frame.where.change.changes[0].label, "mid hook"));
            // The shared stub alone names no site; an unknown state is none.
            AddressAttribution shared;
            CHECK(r.attribute(stub_frame.where.address, shared));
            CHECK((shared.role == AddressRole::Stub && shared.context_return && shared.count == 0));
            CHECK(r.attribute(stub_frame.where.address - 1, shared));
            CHECK((shared.role == AddressRole::Stub && !shared.context_return));
            CHECK(!r.attribute_context(image.at(0x100), shared));
            const Frame& site = g_walked[stub + 1];
            CHECK(site.source == FrameSource::ContextStub);
            CHECK(site.where.address == image.at(0x100));
            CHECK((site.where.symbol != nullptr && site.where.symbol_offset == 0 && site.where.inside_symbol));
            CHECK(site.where.change.role == AddressRole::ChangedBytes);
            // The game's caller: call_scratch, found through the site's
            // return address (the scratch "game" has no unwind data).
            const Frame& caller = g_walked[stub + 2];
            CHECK(caller.source == FrameSource::Unwind);
            CHECK((caller.where.address > reinterpret_cast<uintptr_t>(&call_scratch) &&
                  caller.where.address < reinterpret_cast<uintptr_t>(&call_scratch) + 64));
        }
        const CrashVerdict v = assess(g_walked, g_walked_count, sources);
        CHECK((v.level == CrashLevel::OnStack && v.count == 1 && v.handles[0] == start.handle("m")));
    });

    co_yield "crash: a fault in a call stub unwinds into the game after the site, and the scan knows the hooked call";
    anvil_test::guarded([] {
        // The game's function with the unwind data compiled code has:
        //   0x100 sub rsp, 28h
        //   0x104 mov rax, rcx     the site: 6 stolen bytes, the last a call
        //   0x107 call [rax+8]
        //   0x10A add rsp, 28h     where the call returns
        //   0x10E ret
        Scratch image(0x2000);
        image.put(0x100, {0x48, 0x83, 0xEC, 0x28, 0x48, 0x89, 0xC8, 0xFF, 0x50, 0x08, 0x48, 0x83, 0xC4, 0x28, 0xC3});
        // UNWIND_INFO: version 1, a 4-byte prologue, UWOP_ALLOC_SMALL of 0x28.
        image.put(0x1F00, {0x01, 0x04, 0x01, 0x00, 0x04, 0x42, 0x00, 0x00});
        auto* function = reinterpret_cast<RUNTIME_FUNCTION*>(image.base + 0x1800);
        *function = {0x100, 0x10F, 0x1F00};
        CHECK(RtlAddFunctionTable(function, 1, image.at(0)));
        const auto game = reinterpret_cast<TableFn>(image.at(0x100));
        void* const table[2] = {nullptr, reinterpret_cast<void*>(&seven)};
        // Out of the first page: the stub's jmp [rax+8] faults reading 0x18.
        const auto bad = reinterpret_cast<void* const*>(0x10);

        ChangeRegistry r(image.at(0), 0x2000);
        const OwnerId m = r.add_owner("m");
        CrashSources sources;
        sources.changes = &r;
        sources.image_base = image.at(0);
        sources.image_size = 0x2000;
        g_walk_sources = &sources;
        CHECK(r.mid_hook(m, in_image(image.at(0x104)), quiet, nullptr) == ChangeStatus::Ok);
        int result = 0;
        CHECK((!faults(game, table, result) && result == 7));
        CHECK(faults(game, bad, result));

        // The fault is in the call stub's jump; the stub is the site's.
        const uintptr_t stub = g_fault_rip - 27;
        AddressAttribution at;
        CHECK(r.attribute(g_fault_rip, at));
        CHECK((at.role == AddressRole::Stub && at.site == image.at(0x104) && at.count == 1 && at.changes[0].owner == m));
        CHECK((at.call_return == image.at(0x10A) && at.call_pushed == 8));
        for (const size_t offset : {size_t{0}, size_t{21}}) {
            CHECK(r.attribute(stub + offset, at));
            CHECK((at.role == AddressRole::Stub && at.call_return == image.at(0x10A) && at.call_pushed == 0));
        }
        CHECK(r.attribute(stub + 16, at));
        CHECK((at.call_return == image.at(0x10A) && at.call_pushed == 8));

        // Each walk: the stub, the game's function after the site (by its
        // unwind data from there), and the function that called it here.
        const StubWalk& fault = g_stub_walks[0];
        CHECK(fault.count >= 3);
        if (fault.count < 3) return;
        const uintptr_t game_rsp = fault.frames[0].stack + 8;
        for (const StubWalk& w : g_stub_walks) {
            const int failures = g_failures;
            CHECK(w.count >= 3);
            if (w.count < 3) continue;
            CHECK((w.frames[0].source == FrameSource::Context && w.frames[0].where.change.role == AddressRole::Stub));
            CHECK((w.frames[1].source == FrameSource::Unwind && w.frames[1].where.address == image.at(0x10A)));
            CHECK(w.frames[1].stack == game_rsp);
            CHECK(std::string(w.frames[1].where.module.name) == "eu4.exe");
            CHECK((w.frames[2].source == FrameSource::Unwind && w.frames[2].where.address == fault.frames[2].where.address));
            CHECK(w.frames[2].where.module.base == reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)));
            CHECK(w.frames[2].stack == game_rsp + 0x30);
            if (g_failures == failures) continue;
            // The walk as the report would list it.
            std::printf("  walk from stub+%llu:\n", static_cast<unsigned long long>(w.frames[0].where.address - stub));
            for (size_t i = 0; i < w.count && i < 4; ++i) {
                static char data[256];
                TextBuffer line(data, sizeof(data));
                describe_address(w.frames[i].where.address, sources, line);
                std::printf("    %zu %s, %s\n", i, frame_source_name(w.frames[i].source), std::string(line.view()).c_str());
            }
        }

        // The scan, from a stub that has no unwind data and pushes nothing (the
        // site's entry stub): the address after the site is a return address
        // by the shipped bytes, `call [rax+8]`, though the hook's jump stands
        // there now; the one after the site's first instruction is none. The
        // hook's jump leads to the trampoline's last jump, jmp qword [rip+0],
        // whose qword is the entry stub.
        CHECK(image.base[0x104] == 0xE9);
        int32_t rel = 0;
        std::memcpy(&rel, image.base + 0x105, sizeof(rel));
        const auto* tail = reinterpret_cast<const uint8_t*>(image.at(0x109) + static_cast<intptr_t>(rel));
        CHECK((tail[0] == 0xFF && tail[1] == 0x25));
        uintptr_t entry = 0;
        std::memcpy(&entry, tail + 6, sizeof(entry));
        CHECK((r.attribute(entry, at) && at.role == AddressRole::Stub && at.call_return == 0));
        uintptr_t stack[4] = {image.at(0x107), image.at(0x10A), 0, 0};
        CONTEXT ctx{};
        ctx.Rip = entry;
        ctx.Rsp = reinterpret_cast<DWORD64>(&stack[0]);
        Frame frames[8];
        const size_t n = walk_stack(ctx, reinterpret_cast<uintptr_t>(&stack[0]), reinterpret_cast<uintptr_t>(&stack[4]),
                                    sources, frames, 8);
        CHECK(n == 2);
        for (size_t i = 0; n != 2 && i < n; ++i) {
            std::printf("  scan frame %zu: %s, image+0x%llX\n", i, frame_source_name(frames[i].source),
                        static_cast<unsigned long long>(frames[i].where.address - image.at(0)));
        }
        if (n == 2) {
            CHECK((frames[1].source == FrameSource::Scan && frames[1].where.address == image.at(0x10A)));
            CHECK(frames[1].stack == reinterpret_cast<uintptr_t>(&stack[1]));
        }
        // The registry's copy: the bytes around the site as shipped, those
        // outside it as they are.
        uint8_t bytes[8] = {};
        std::memcpy(bytes, image.base + 0x102, sizeof(bytes));
        CHECK(r.shipped_bytes(image.at(0x102), bytes, sizeof(bytes)));
        const uint8_t shipped[] = {0xEC, 0x28, 0x48, 0x89, 0xC8, 0xFF, 0x50, 0x08};
        CHECK(std::memcmp(bytes, shipped, sizeof(shipped)) == 0);
        RtlDeleteFunctionTable(function);
    });

    co_yield "crash: the nearest declared symbol of any plugin";
    anvil_test::guarded([] {
        Scratch image(0x10000);
        TestStart start(image.at(0), 0x10000);
        add_plugin(start, "a").symbols = symbols(image.at(0), "low", 0x100, 8);
        add_plugin(start, "b").symbols = symbols(image.at(0), "high", 0x200, 8);
        add_plugin(start, "c").symbols = symbols(image.at(0), "high_too", 0x200, 4);
        CrashSources sources;
        sources.plugins = &start.make();
        sources.image_base = image.at(0);
        sources.image_size = 0x10000;
        Located at;
        locate(image.at(0x104), sources, at);
        CHECK((at.module.base == image.at(0) && std::string(at.module.name) == "eu4.exe"));
        CHECK((at.symbol != nullptr && at.symbol->declaration.name == "low" && at.symbol_plugin == &start.plugin("a")));
        CHECK((at.symbol_offset == 4 && at.inside_symbol && at.also_declared == 0));
        locate(image.at(0x180), sources, at);
        CHECK((at.symbol != nullptr && at.symbol->declaration.name == "low" && !at.inside_symbol));
        locate(image.at(0x202), sources, at);
        CHECK((at.symbol != nullptr && at.symbol->declaration.name == "high" && at.also_declared == 1));
        locate(image.at(0x80), sources, at);
        CHECK(at.symbol == nullptr);
        locate(reinterpret_cast<uintptr_t>(&detour_a), sources, at);
        CHECK((at.symbol == nullptr && at.module.base == reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))));
        CHECK(at.plugin == nullptr);
    });

    co_yield "crash: the four levels";
    anvil_test::guarded([] {
        TestStart start;
        for (const char* id : {"p0", "p1", "p2", "p3"}) add_plugin(start, id);
        CrashSources sources;
        sources.plugins = &start.make();
        const auto owner = [&](const char* id) { return start.handle(id)->owner; };
        Frame frames[3];
        CHECK(assess(frames, 3, sources).level == CrashLevel::NoPlugin);
        frames[2].where.plugin = &start.plugin("p2");
        CrashVerdict v = assess(frames, 3, sources);
        CHECK((v.level == CrashLevel::OnStack && v.count == 1 && v.handles[0] == start.handle("p2")));
        frames[1].where.change.role = AddressRole::Stub;
        frames[1].where.change.count = 1;
        frames[1].where.change.changes[0].owner = owner("p3");
        v = assess(frames, 3, sources);
        CHECK((v.level == CrashLevel::OnStack && v.count == 2 && v.handles[0] == start.handle("p3") &&
              v.handles[1] == start.handle("p2")));
        frames[0].where.change.role = AddressRole::ChangedBytes;
        frames[0].where.change.count = 2;
        frames[0].where.change.changes[0].owner = owner("p1");
        frames[0].where.change.changes[1].owner = owner("p0");
        v = assess(frames, 3, sources);
        CHECK((v.level == CrashLevel::InChange && v.count == 2 && v.handles[0] == start.handle("p1") &&
              v.handles[1] == start.handle("p0")));
        // The core's own owner is no plugin's.
        frames[0].where.change.changes[1].owner = start.set().core_owner();
        v = assess(frames, 3, sources);
        CHECK((v.level == CrashLevel::InChange && v.count == 1));
        frames[0].where.change.changes[1].owner = owner("p0");
        frames[0].where.plugin = &start.plugin("p2");
        v = assess(frames, 3, sources);
        CHECK((v.level == CrashLevel::InCode && v.count == 1 && v.handles[0] == start.handle("p2")));
        CHECK(std::string(crash_level_key(CrashLevel::InCode)) == "in_plugin_code");
        CHECK(std::string(crash_level_key(CrashLevel::NoPlugin)) == "no_plugin");

        char text[128];
        TextBuffer out(text, sizeof(text));
        frames[0].where.plugin = nullptr;
        describe_verdict(assess(frames, 3, sources), sources, out);
        CHECK(out.view() == "in plugin p1's change (also p0)");
        out.clear();
        describe_verdict(CrashVerdict{}, sources, out);
        CHECK(out.view() == "no plugin involved");
    });

    co_yield "crash: a plugin only frames of the scan name is possibly on the stack, not involved";
    anvil_test::guarded([] {
        TestStart start;
        for (const char* id : {"p0", "p1", "p2"}) add_plugin(start, id);
        CrashSources sources;
        sources.plugins = &start.make();
        Frame frames[4];
        frames[0].source = FrameSource::Context;
        frames[1].source = FrameSource::Unwind;
        frames[2].source = FrameSource::Scan;
        frames[2].where.plugin = &start.plugin("p2");
        frames[3].source = FrameSource::Scan;
        frames[3].where.change.role = AddressRole::Stub;
        frames[3].where.change.count = 1;
        frames[3].where.change.changes[0].owner = start.handle("p1")->owner;
        CrashVerdict v = assess(frames, 4, sources);
        CHECK((v.level == CrashLevel::NoPlugin && v.count == 0));
        CHECK((v.scanned_count == 2 && v.scanned[0] == &start.plugin("p2") && v.scanned_frame[0] == 2 &&
              v.scanned[1] == &start.plugin("p1") && v.scanned_frame[1] == 3));
        char text[128];
        TextBuffer out(text, sizeof(text));
        describe_verdict(v, sources, out);
        CHECK(out.view() == "no plugin involved");
        out.clear();
        describe_scanned(v, out);
        CHECK(out.view() == "; possibly on the stack (scan): p2, p1");
        // An unwound frame puts p2 on the stack; it is listed there only.
        frames[1].where.plugin = &start.plugin("p2");
        v = assess(frames, 4, sources);
        CHECK((v.level == CrashLevel::OnStack && v.count == 1 && v.handles[0] == start.handle("p2")));
        CHECK((v.scanned_count == 1 && v.scanned[0] == &start.plugin("p1")));
        out.clear();
        describe_verdict(v, sources, out);
        CHECK(out.view() == "plugin p2 on the stack");
        // A crash in a plugin's code is that plugin's alone, whatever the scan finds.
        frames[0].where.plugin = &start.plugin("p0");
        v = assess(frames, 4, sources);
        CHECK((v.level == CrashLevel::InCode && v.count == 1 && v.scanned_count == 0));
        out.clear();
        describe_scanned(v, out);
        CHECK(out.view().empty());
    });

    co_yield "crash: the report names a plugin the scan found as possibly on the stack";
    anvil_test::guarded([] {
        // The walk of a frame without a usable unwind (here: a frame pointer
        // that is not on the stack) goes on with a scan of this thread's stack,
        // which finds return addresses in this executable: plugin "scanned"'s DLL.
        auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
        CHECK(page != nullptr);
        if (page == nullptr) return;
        const uint8_t code[] = {0x55, 0x48, 0x8B, 0xEC, 0x90, 0x90, 0x90, 0x90, 0x5D, 0xC3};
        std::memcpy(page, code, sizeof(code));
        const uint8_t info[] = {0x01, 0x04, 0x02, 0x05, 0x04, 0x03, 0x01, 0x50};
        std::memcpy(page + 0x100, info, sizeof(info));
        auto* function = reinterpret_cast<RUNTIME_FUNCTION*>(page + 0x200);
        function->BeginAddress = 0;
        function->EndAddress = sizeof(code);
        function->UnwindData = 0x100;
        CHECK(RtlAddFunctionTable(function, 1, reinterpret_cast<DWORD64>(page)));
        TestStart start;
        add_plugin(start, "scanned", "issues = \"https://example.org/scanned/issues\"\n", this_executable());
        CrashSources sources;
        sources.plugins = &start.make();
        CHECK(start.load("scanned") != nullptr);
        CONTEXT ctx{};
        RtlCaptureContext(&ctx);
        ctx.Rip = reinterpret_cast<DWORD64>(page + 5);
        ctx.Rbp = 0x10;
        const auto* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
        EXCEPTION_RECORD record{};
        record.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
        record.ExceptionAddress = page + 5;
        ReportInput in;
        in.record = &record;
        in.context = &ctx;
        in.stack_low = reinterpret_cast<uintptr_t>(tib->StackLimit);
        in.stack_high = reinterpret_cast<uintptr_t>(tib->StackBase);
        in.sources = &sources;
        static char json_data[256 * 1024], text_data[192 * 1024];
        TextBuffer json(json_data, sizeof(json_data)), text(text_data, sizeof(text_data));
        const CrashVerdict v = build_report(in, json, text);
        const std::string j(json.view()), t(text.view());
        CHECK((v.level == CrashLevel::NoPlugin && v.count == 0));
        CHECK((v.scanned_count == 1 && v.scanned[0] == &start.plugin("scanned")));
        CHECK(Json::valid(j));
        CHECK(contains(j, "\"level\": \"no_plugin\""));
        CHECK(contains(j, "\"plugins_involved\": [],"));
        CHECK(contains(j, "\"plugins_scanned\": [\"scanned\"],"));
        CHECK(contains(j, "\"issues\": []"));
        CHECK(contains(t, "Verdict: no plugin involved."));
        CHECK(contains(t, "  Possibly on the stack: plugin scanned (frame #"));
        CHECK(contains(t, ", found by the scan, may be left over from an earlier call).\r\n"));
        CHECK(!contains(t, "Report it to scanned"));
        RtlDeleteFunctionTable(function);
        VirtualFree(page, 0, MEM_RELEASE);
    });

    co_yield "crash: a plugin whose detour only passed the call on to the game is not involved";
    anvil_test::guarded([] {
        Scratch image(0x10000);
        image.put(0x100, kAddOne);
        TestStart start(image.at(0), 0x10000);
        for (const char* id : {"outer", "inner", "other"}) add_plugin(start, id);
        start.make();
        ChangeRegistry& r = start.changes;
        Fn next_outer = nullptr, next_inner = nullptr;
        CHECK(r.hook_function(start.handle("outer")->owner, in_image(image.at(0x100)), reinterpret_cast<void*>(&detour_a),
                              slot(next_outer)) == ChangeStatus::Ok);
        CrashSources sources;
        sources.changes = &r;
        sources.plugins = &start.set();
        sources.image_base = image.at(0);
        sources.image_size = 0x10000;
        const PluginRecord* outer = &start.plugin("outer");
        const PluginRecord* inner = &start.plugin("inner");
        const PluginRecord* other = &start.plugin("other");
        // The crash deep in the game; inside the hooked function (add_one, whose start the
        // unwind data would give: the scratch image has none); the detour; the game's caller.
        Frame frames[5];
        frames[0].where.address = image.at(0x500);
        frames[1].where.address = image.at(0x104);
        frames[1].where.function = image.at(0x100);
        frames[2].where.plugin = outer;
        frames[3].where.address = image.at(0x600);
        CrashVerdict v = assess(frames, 4, sources);
        CHECK((v.level == CrashLevel::NoPlugin && v.count == 0));
        CHECK((v.passed_on_count == 1 && v.passed_on[0] == outer && v.passed_on_at[0] == image.at(0x100)));

        // Two plugins' detours of one function, the later one inner: both passed it on.
        CHECK(r.hook_function(start.handle("inner")->owner, in_image(image.at(0x100)), reinterpret_cast<void*>(&detour_b),
                              slot(next_inner)) == ChangeStatus::Ok);
        frames[2].where.plugin = inner;
        frames[3].where = Located{};
        frames[3].where.plugin = outer;
        frames[4].where.address = image.at(0x600);
        v = assess(frames, 5, sources);
        CHECK((v.level == CrashLevel::NoPlugin && v.passed_on_count == 2));
        CHECK((v.passed_on[0] == inner && v.passed_on[1] == outer));

        // A plugin that does not hook the function is on the stack, and so is the
        // detour that called into it.
        frames[2].where.plugin = other;
        v = assess(frames, 5, sources);
        CHECK((v.level == CrashLevel::OnStack && v.count == 2 && v.passed_on_count == 0));
        CHECK((v.handles[0] == start.handle("other") && v.handles[1] == start.handle("outer")));

        // Without the function's start (no unwind data) nothing passes on.
        frames[2].where.plugin = outer;
        frames[3].where = Located{};
        frames[3].where.address = image.at(0x600);
        frames[1].where.function = 0;
        v = assess(frames, 4, sources);
        CHECK((v.level == CrashLevel::OnStack && v.count == 1 && v.handles[0] == start.handle("outer")));
        frames[1].where.function = image.at(0x100);

        // A plugin that passed one call on but is involved through another frame counts.
        frames[4].where = Located{};
        frames[4].where.plugin = outer;
        v = assess(frames, 5, sources);
        CHECK((v.level == CrashLevel::OnStack && v.count == 1 && v.handles[0] == start.handle("outer")));
        CHECK(v.passed_on_count == 0);

        // A detour the scan found passes the call on too, marked so; a later
        // scanned frame of the same plugin that does not pass it on makes the
        // plugin possibly on the stack instead.
        frames[2].source = FrameSource::Scan;
        frames[3].source = FrameSource::Scan;
        v = assess(frames, 4, sources);
        CHECK((v.level == CrashLevel::NoPlugin && v.count == 0 && v.scanned_count == 0));
        CHECK((v.passed_on_count == 1 && v.passed_on[0] == outer && v.passed_on_scanned[0]));
        frames[4].source = FrameSource::Scan;
        v = assess(frames, 5, sources);
        CHECK((v.level == CrashLevel::NoPlugin && v.count == 0 && v.passed_on_count == 0));
        CHECK((v.scanned_count == 1 && v.scanned[0] == outer && v.scanned_frame[0] == 4));
        for (Frame& f : frames) f.source = FrameSource::Unwind;

        // The start of a function from the unwind data of this executable.
        CrashSources exe;
        const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        exe.image_base = base;
        exe.image_size = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
                             base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew)
                             ->OptionalHeader.SizeOfImage;
        Located at;
        locate(reinterpret_cast<uintptr_t>(&call_scratch) + 4, exe, at);
        CHECK(at.function == reinterpret_cast<uintptr_t>(&call_scratch));
        locate(image.at(0x104), sources, at);
        CHECK(at.function == 0);  // no unwind data
    });

    co_yield "crash: the report in JSON and text, with issues, plugins, registers and the log";
    anvil_test::guarded([] {
        Scratch image(0x10000);
        image.put(0x100, kAddOne);
        TestStart start(image.at(0), 0x10000);
        add_plugin(start, "quiet");
        add_plugin(start, "patcher", "issues = \"https://example.org/p\\\"q/issues\"\n").symbols =
            symbols(image.at(0), "add_one", 0x100, kAddOne.size());
        start.make();
        CHECK((start.load("quiet") != nullptr && start.load("patcher") != nullptr));
        ChangeRegistry& r = start.changes;
        const OwnerId p = start.handle("patcher")->owner;
        const uint8_t ud2[] = {0x0F, 0x0B};
        CHECK(r.patch_bytes(p, in_image(image.at(0x103)), ud2, 2) == ChangeStatus::Ok);
        CrashSources sources;
        sources.changes = &r;
        sources.plugins = &start.set();
        sources.image_base = image.at(0);
        sources.image_size = 0x10000;
        sources.build_id = "eu4-test";
        EXCEPTION_RECORD record{};
        record.ExceptionCode = EXCEPTION_ILLEGAL_INSTRUCTION;
        record.ExceptionAddress = reinterpret_cast<void*>(image.at(0x103));
        CONTEXT ctx{};
        RtlCaptureContext(&ctx);
        ctx.Rip = image.at(0x103);
        SeenException seen{EXCEPTION_ACCESS_VIOLATION, 7, image.at(0x10), {0, 0}, 2, 0};
        ReportInput in;
        in.record = &record;
        in.context = &ctx;
        in.thread = 42;
        in.sources = &sources;
        in.anvil_version = "1.2.3";
        in.time.wYear = 2026, in.time.wMonth = 10, in.time.wDay = 19;
        in.seen = &seen;
        in.seen_count = 1;
        in.log_tail = "[ 1.0 ms] info  [anvil] \"quoted\" line\r\n[ 2.0 ms] WARN  [x] tab\there\r\n";
        static char json_data[256 * 1024], text_data[192 * 1024];
        TextBuffer json(json_data, sizeof(json_data)), text(text_data, sizeof(text_data));
        const CrashVerdict v = build_report(in, json, text);
        CHECK((v.level == CrashLevel::InChange && v.count == 1 && v.handles[0] == start.handle("patcher")));
        CHECK((!json.truncated() && !text.truncated()));
        CHECK(Json::valid(json.view()));
        const std::string_view j = json.view(), t = text.view();
        CHECK(contains(j, "\"level\": \"in_plugin_change\""));
        CHECK(contains(j, "\"summary\": \"in plugin patcher's change\""));
        CHECK(contains(j, "\"code\": \"0xC000001D\""));
        CHECK(contains(j, "\"game_build\": \"eu4-test\""));
        CHECK(contains(j, "{\"plugin\": \"patcher\", \"url\": \"https://example.org/p\\\"q/issues\"}"));
        CHECK(contains(j, "\"role\": \"changed bytes\""));
        CHECK(contains(j, "\"kind\": \"byte patch\""));
        CHECK(contains(j, "\"symbol\": {\"name\": \"add_one\", \"offset\": \"0x3\", \"declared_by\": \"patcher\""));
        CHECK(contains(j, "\"module\": \"eu4.exe\", \"offset\": \"0x103\""));
        CHECK(contains(j, "\"rip\": \"0x"));
        CHECK(contains(j, "{\"id\": \"quiet\", \"version\": \"1.0.0\", \"state\": \"loaded\""));
        CHECK(contains(j, "\"earlier_exceptions\": [{\"code\": \"0xC0000005\", \"thread\": 7"));
        CHECK(contains(j, "\"[ 1.0 ms] info  [anvil] \\\"quoted\\\" line\""));
        CHECK(contains(j, "tab\\there"));
        CHECK(contains(t, "Verdict: in plugin patcher's change."));
        CHECK(contains(t, "Exception: 0xC000001D illegal instruction"));
        CHECK(contains(t, "Address: eu4.exe+0x103"));
        CHECK(contains(t, "Nearest declared symbol: add_one+0x3 (declared by patcher, inside its declared bytes)"));
        CHECK(contains(t, "Report it to patcher: https://example.org/p\"q/issues"));
        CHECK(contains(t, "changed bytes of patcher's byte patch rva 0x103 (2 B)"));
        CHECK(contains(t, "  quiet 1.0.0, loaded, main phase"));
        CHECK((contains(j, "\"modules_involved\": []") && !contains(t, "Through module")));
        CHECK((contains(j, "\"plugins_passed_on\": [],") && !contains(t, "not involved")));
        CHECK(contains(t, "End of anvil.log:"));
        CHECK((contains(j, "\"notes\": [],") && !contains(t, "Notes from plugins")));

        // The plugins' notes: their lines under the plugin, a failed note named with what it wrote.
        const ReportNote notes[2] = {{"quiet", "Owners of script:\nevent a426.2: immediate\r\n\n"},
                                     {"patcher", "partial \"line\"\n", true, 0xC0000005}};
        in.notes = notes;
        in.note_count = 2;
        json.clear();
        text.clear();
        build_report(in, json, text);
        CHECK(Json::valid(json.view()));
        CHECK(contains(json.view(), "\"notes\": [\n    {\"plugin\": \"quiet\", \"lines\": [\"Owners of script:\", "
                                    "\"event a426.2: immediate\"]},\n    {\"plugin\": \"patcher\", \"failed\": "
                                    "\"0xC0000005\", \"lines\": [\"partial \\\"line\\\"\"]}\n  ],"));
        CHECK(contains(text.view(), "Notes from plugins (what each plugin adds to the report):\r\n  quiet:\r\n"
                                    "    Owners of script:\r\n    event a426.2: immediate\r\n  patcher: (its note "
                                    "failed with exception 0xC0000005; what it wrote before)\r\n    partial \"line\"\r\n"));
        in.notes = nullptr;
        in.note_count = 0;

        // The table of notes: four plugins at most, one note per plugin (a module's handle shares its
        // plugin's); a plugin keeps its slot, may change its note or clear it.
        {
            static char records[5];
            static AnvilPlugin handles[7];
            for (int i = 0; i < 5; ++i) handles[i].record = reinterpret_cast<anvil::PluginRecord*>(&records[i]);
            handles[5].record = handles[0].record;  // a module of plugin 0
            const auto note = [](void*, const AnvilControlCrashScope*, char*, size_t) -> size_t { return 0; };
            const auto other = [](void*, const AnvilControlCrashScope*, char*, size_t) -> size_t { return 1; };
            CHECK(crash::set_note(&handles[4], nullptr, nullptr));  // nothing to clear
            for (int i = 0; i < 4; ++i) CHECK(crash::set_note(&handles[i], note, nullptr));
            CHECK(crash::set_note(&handles[5], other, nullptr));  // plugin 0's slot, not a fifth
            CHECK(!crash::set_note(&handles[4], note, nullptr));
            CHECK(crash::set_note(&handles[1], other, &records[1]));
            CHECK(crash::set_note(&handles[1], nullptr, nullptr));
            CHECK(!crash::set_note(&handles[4], note, nullptr));  // a cleared slot stays its plugin's
            CHECK(!crash::set_note(&handles[6], note, nullptr));  // a handle without a plugin
            CHECK(!crash::set_note(nullptr, note, nullptr));
        }

        // An access violation in code of no plugin, a plugin on the stack.
        record.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
        record.NumberParameters = 2;
        record.ExceptionInformation[0] = 1;
        record.ExceptionInformation[1] = 0x10;
        record.ExceptionAddress = reinterpret_cast<void*>(image.at(0x400));
        ctx.Rip = image.at(0x400);
        json.clear();
        text.clear();
        in.context = nullptr;  // only the address
        const CrashVerdict none = build_report(in, json, text);
        CHECK(none.level == CrashLevel::NoPlugin);
        CHECK(Json::valid(json.view()));
        CHECK(contains(json.view(), "\"access\": \"write\", \"access_address\": \"0x10\""));
        CHECK(contains(json.view(), "\"level\": \"no_plugin\""));
        CHECK(contains(json.view(), "\"issues\": []"));
        CHECK(contains(text.view(), "Verdict: no plugin involved."));
    });

    // ADR 0011: every module that is on has its own owner, right after its
    // plugin's, so owners are no longer positions in the list of plugins.
    co_yield "crash: a crash in a module's change names the module and its plugin, and a later plugin keeps its name";
    anvil_test::guarded([] {
        Scratch image(0x10000);
        TestStart start(image.at(0), 0x10000);
        add_plugin(start, "smithy", "issues = \"https://example.org/smithy\"\n"
                                    "\n[[modules]]\nid = \"ui_fix\"\nname = \"UI fix\"\naffects_gameplay = false\n"
                                    "\n[[modules]]\nid = \"chase\"\nname = \"Chase\"\naffects_gameplay = false\ndefault = false\n"
                                    "\n[[modules]]\nid = \"drill\"\nname = \"Drill\"\naffects_gameplay = false\n");
        add_plugin(start, "tongs", "issues = \"https://example.org/tongs\"\n");
        start.make();
        CHECK((start.load("smithy") != nullptr && start.load("tongs") != nullptr));
        AnvilPlugin* ui_fix = start.module("smithy", "smithy.ui_fix");
        AnvilPlugin* drill = start.module("smithy", "smithy.drill");
        AnvilPlugin* tongs = start.handle("tongs");
        CHECK((ui_fix != nullptr && drill != nullptr && start.module("smithy", "smithy.chase") == nullptr));
        if (ui_fix == nullptr || drill == nullptr) return;
        // A byte patch of each, as the host makes it for the handle that asks.
        const uint8_t ud2[] = {0x0F, 0x0B};
        CHECK(start.changes.patch_bytes(ui_fix->owner, in_image(image.at(0x100)), ud2, 2) == ChangeStatus::Ok);
        CHECK(start.changes.patch_bytes(drill->owner, in_image(image.at(0x200)), ud2, 2) == ChangeStatus::Ok);
        CHECK(start.changes.patch_bytes(tongs->owner, in_image(image.at(0x300)), ud2, 2) == ChangeStatus::Ok);
        CrashSources sources;
        sources.changes = &start.changes;
        sources.plugins = &start.set();
        sources.image_base = image.at(0);
        sources.image_size = 0x10000;
        static char json_data[64 * 1024], text_data[64 * 1024];
        TextBuffer json(json_data, sizeof(json_data)), text(text_data, sizeof(text_data));
        const auto report = [&](size_t offset) {
            EXCEPTION_RECORD record{};
            record.ExceptionCode = EXCEPTION_ILLEGAL_INSTRUCTION;
            record.ExceptionAddress = reinterpret_cast<void*>(image.at(offset));
            ReportInput in;
            in.record = &record;
            in.sources = &sources;
            json.clear();
            text.clear();
            return build_report(in, json, text);
        };

        CrashVerdict v = report(0x100);
        CHECK((v.level == CrashLevel::InChange && v.count == 1 && v.handles[0] == ui_fix));
        CHECK(Json::valid(json.view()));
        // The summary and plugins_involved name the plugin, as before modules:
        // safe mode and the overlay read them; the module is named beside them.
        CHECK(contains(json.view(), "\"summary\": \"in plugin smithy's change\""));
        CHECK(contains(json.view(), "\"plugins_involved\": [\"smithy\"],\n  \"modules_involved\": [\"smithy.ui_fix\"]"));
        CHECK(contains(json.view(), "\"plugin\": \"smithy\", \"module\": \"smithy.ui_fix\", \"kind\": \"byte patch\""));
        CHECK(contains(json.view(), "{\"plugin\": \"smithy\", \"url\": \"https://example.org/smithy\"}"));
        CHECK(contains(text.view(), "Verdict: in plugin smithy's change."));
        CHECK(contains(text.view(), "Through module smithy.ui_fix of plugin smithy."));
        CHECK(contains(text.view(), "changed bytes of smithy.ui_fix's byte patch"));
        CHECK(contains(text.view(), "Report it to smithy: https://example.org/smithy"));
        CHECK((!contains(text.view(), "tongs's") && !contains(json.view(), "\"?\"")));
        const CrashSummary summary = parse_crash_summary(json.view());
        CHECK((summary.plugins == std::vector<std::string>{"smithy"} && summary.issues == "https://example.org/smithy"));
        CHECK((crash_in_plugin(summary, "smithy") && !crash_in_plugin(summary, "tongs")));
        CHECK(i18n::crash_message(summary.level, summary.plugins, summary.summary).code == "crash_in_change");

        v = report(0x200);
        CHECK((v.level == CrashLevel::InChange && v.count == 1 && v.handles[0] == drill));
        CHECK(contains(json.view(), "\"modules_involved\": [\"smithy.drill\"]"));
        CHECK(contains(text.view(), "Through module smithy.drill of plugin smithy."));

        // The plugin after the one with modules.
        v = report(0x300);
        CHECK((v.level == CrashLevel::InChange && v.count == 1 && v.handles[0] == tongs));
        CHECK(contains(json.view(), "\"summary\": \"in plugin tongs's change\""));
        CHECK(contains(json.view(), "\"plugins_involved\": [\"tongs\"],\n  \"modules_involved\": []"));
        CHECK(contains(json.view(), "\"plugin\": \"tongs\", \"kind\": \"byte patch\""));
        CHECK((contains(text.view(), "Report it to tongs: https://example.org/tongs") && !contains(text.view(), "Through module")));
        CHECK(crash_in_plugin(parse_crash_summary(json.view()), "tongs"));
        // The list of plugins: the two of this start, not their modules.
        CHECK(contains(text.view(), "Plugins (2):\r\n  smithy 1.0.0, loaded, main phase"));
    });

    co_yield "crash: text buffers cut what does not fit";
    anvil_test::guarded([] {
        char small[8];
        TextBuffer b(small, sizeof(small));
        b.put("12345");
        b.putf("%d", 678);
        CHECK((b.view() == "12345678" && !b.truncated()));
        b.put("9");
        CHECK((b.view() == "12345678" && b.truncated()));
        char json[32];
        TextBuffer j(json, sizeof(json));
        j.json("a\"\\\x01");
        CHECK(j.view() == "\"a\\\"\\\\\\u0001\"");
    });

    co_yield "start journal: its lines, the stages a start reaches and how it ends";
    anvil_test::guarded([] {
        const fs::path dir = fs::temp_directory_path() / ("anvil-journal-test-" + std::to_string(GetCurrentProcessId()));
        std::error_code ignored;
        fs::remove_all(dir, ignored);
        const fs::path file = dir / "data" / "anvil" / "start-journal.txt";
        // Lines it does not know are left out; a report name goes with its start.
        const auto parsed = parse_journal("# a comment\nstart 1-A stage menu end clean safe none\nnonsense\n"
                                          "start 2-B stage nowhere end clean\nstart 3-C stage loading end crash safe "
                                          "plugins_off report 2026-12-03_01-00-00\r\n");
        CHECK((parsed.size() == 2 && parsed[0].start == "1-A" && parsed[1].stage == StartStage::loading));
        CHECK((parsed.size() == 2 && parsed[1].end == StartEnd::crash && parsed[1].safe == SafeStart::plugins_off &&
              parsed[1].report == "2026-12-03_01-00-00"));
        CHECK((parse_journal(journal_text(parsed)).size() == 2 && contains(journal_text(parsed), "start 1-A stage menu end clean safe none\n")));

        StartJournal j;
        const StartRecord first = j.begin(dir, kGone1);
        CHECK((first.unfinished == 0 && first.safe() == SafeStart::none && j.active()));
        CHECK(j.write_error() == 0);
        // A write Windows refuses keeps its error (anvil#817: a folder the game may not write), until one goes through.
        const fs::path taken = file.wstring() + L".anvil-new";
        fs::create_directories(taken / "x");
        j.stage(StartStage::early_plugins);
        CHECK(j.write_error() == ERROR_ACCESS_DENIED);
        fs::remove_all(taken);
        CHECK(contains(read_file(file), "start " + std::string(kGone1) + " stage loader end running safe none\n"));
        j.stage(StartStage::early_plugins);
        j.stage(StartStage::main_plugins);
        j.stage(StartStage::menu);
        j.stage(StartStage::main_plugins);  // the main phase may finish after the menu: stages up to it only go forward
        CHECK(j.current() == StartStage::menu);
        j.stage(StartStage::loading);
        j.stage(StartStage::menu);  // back to the menu from the nation selection
        CHECK((j.current() == StartStage::menu && contains(read_file(file), "stage loading end running")));
        j.stage(StartStage::in_game);
        CHECK(contains(read_file(file), "stage in_game end running"));
        // Out of the game, back to the menu and loading another save: a crash
        // report says where it is, the journal keeps that a game ran.
        j.stage(StartStage::loading);
        CHECK((j.current() == StartStage::loading && j.furthest() == StartStage::in_game));
        j.stage(StartStage::menu);
        CHECK((j.current() == StartStage::menu && j.furthest() == StartStage::in_game &&
               contains(read_file(file), "stage in_game end running")));
        j.stage(StartStage::in_game);
        j.end(StartEnd::clean);
        j.end(StartEnd::crash);  // once
        CHECK((!j.active() && contains(read_file(file), "start " + std::string(kGone1) + " stage in_game end clean safe none\n")));
        CHECK(!fs::exists(file.wstring() + L".anvil-new"));
        // It keeps the last 8 starts.
        for (int i = 0; i < 9; ++i) {
            StartJournal k;
            k.begin(dir, "999999999-00000000000000" + std::to_string(10 + i));
            k.stage(StartStage::menu);
            k.end(StartEnd::clean);
        }
        const auto kept = parse_journal(read_file(file));
        CHECK((kept.size() == kJournalKept && kept.back().start == "999999999-0000000000000018"));

        // Two games of one anvil folder (#817): each write keeps the other
        // start's line as the file has it now, not as it was at its own begin,
        // and so does a helper process's record of an end.
        fs::remove_all(dir, ignored);
        {
            const std::string running = current_start_id();  // a process that runs: B's begin leaves A running
            StartJournal a, b;
            a.begin(dir, running);
            b.begin(dir, kGone2);
            a.stage(StartStage::menu);         // A's begin knew no B
            b.stage(StartStage::early_plugins);  // B's begin saw A at the loader
            CHECK(record_end(dir, kGone2, StartEnd::outside));  // B's helper process
            a.end(StartEnd::clean);
            const std::string text = read_file(file);
            CHECK(contains(text, "start " + running + " stage menu end clean safe none\n"));
            CHECK(contains(text, "start " + std::string(kGone2) + " stage early_plugins end outside safe none\n"));
            const auto both = parse_journal(text);
            CHECK((both.size() == 2 && both[0].start == running));  // in the order they began
        }
        // Only its own line changes, whatever the others look like: CRLF, an
        // id that its own is the start of, a last line without its end.
        fs::remove_all(dir, ignored);
        {
            StartJournal c;
            c.begin(dir, kGone1);
            const std::string mine = kGone1, longer = std::string(kGone1) + "0";
            const std::string head = "# header\r\nstart " + longer + " stage menu end clean safe none\r\n";
            std::ofstream(file, std::ios::binary) << head << "start " << mine << " stage loader end running safe none\r\n"
                                                  << "start 1-Z stage in_game end clean safe none";
            c.stage(StartStage::menu);
            CHECK(read_file(file) == head + "start " + mine + " stage menu end running safe none\n" +
                                         "start 1-Z stage in_game end clean safe none");
            // Its line gone (another start trimmed it): added at the end, on a line of its own.
            std::ofstream(file, std::ios::binary) << head << "start 1-Z stage in_game end clean safe none";
            c.stage(StartStage::loading);
            CHECK(read_file(file) == head + "start 1-Z stage in_game end clean safe none\nstart " + mine +
                                         " stage loading end running safe none\n");
            // A reader that shares nothing holds the file past the retries: the
            // write is skipped rather than made from begin's copy; the next one writes.
            const std::string held_text = read_file(file);
            const HANDLE held = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            CHECK(held != INVALID_HANDLE_VALUE);
            c.stage(StartStage::in_game);
            if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
            CHECK(read_file(file) == held_text);
            c.end(StartEnd::clean);
            CHECK(read_file(file) == head + "start 1-Z stage in_game end clean safe none\nstart " + mine +
                                         " stage in_game end clean safe none\n");
        }
        fs::remove_all(dir, ignored);
    });

    co_yield "safe mode: decided from how far the failed starts came and what their crashes were in";
    anvil_test::guarded([] {
        const fs::path dir = fs::temp_directory_path() / ("anvil-safe-mode-test-" + std::to_string(GetCurrentProcessId()));
        std::error_code ignored;
        const auto fresh = [&] {
            fs::remove_all(dir, ignored);
            fs::create_directories(dir / "crashes");
            fs::create_directories(dir / "data" / "anvil");
        };
        const auto journal = [&](const std::string& lines) {
            std::ofstream(dir / "data" / "anvil" / "start-journal.txt", std::ios::binary) << lines;
        };
        const auto report = [&](const std::string& name, const std::string& start, const char* stage, const char* level,
                                const char* plugin) {
            std::ofstream(dir / "crashes" / (name + ".json"), std::ios::binary)
                << "{\n  \"format\": 1,\n  \"before_game_ready\": true,\n  \"start\": \"" << start << "\",\n  \"stage\": \""
                << stage << "\",\n  \"level\": \"" << level << "\",\n  \"summary\": \"in plugin " << plugin
                << "'s code\",\n  \"plugins_involved\": [\"" << plugin << "\"]\n}\n";
        };

        // Two starts ended unseen before the menu (killed, hung, or a crash
        // no report caught): safe mode, then every plugin again.
        fresh();
        {
            StartJournal a;
            CHECK(a.begin(dir, kGone1).unfinished == 0);
            a.stage(StartStage::main_plugins);
        }
        {
            StartJournal b;
            CHECK(b.begin(dir, kGone2).unfinished == 1);
        }
        {
            StartJournal c;
            const StartRecord r = c.begin(dir, kGone3);
            CHECK((r.unfinished == 2 && r.safe_mode && !r.plugins_off && r.crashes.empty()));
            CHECK(contains(read_file(dir / "data" / "anvil" / "start-journal.txt"), "end unknown safe none\nstart " + std::string(kGone3) + " stage loader end running safe all_off\n"));
            c.stage(StartStage::main_plugins);  // the safe start fails too
        }
        {
            StartJournal d;
            const StartRecord r = d.begin(dir, kGone4);
            CHECK((r.unfinished == 0 && r.safe() == SafeStart::none));  // counting starts again after safe mode
        }

        // Closed by the player, or ended with the Windows session, before the
        // menu: neither counted nor a reset. Ended from outside before the
        // menu (killed, or hung and killed): counted. Reaching the menu resets.
        fresh();
        journal("start 1-A stage early_plugins end unknown safe none\nstart 1-B stage main_plugins end clean safe none\n"
                "start 1-C stage main_plugins end session_end safe none\n");
        CHECK(read_start_record(dir).unfinished == 1);
        journal("start 1-A stage early_plugins end outside safe none\nstart 1-B stage main_plugins end clean safe none\n"
                "start 1-C stage loader end outside safe none\n");
        const StartRecord killed_twice = read_start_record(dir);
        CHECK((killed_twice.unfinished == 2 && killed_twice.safe_mode && killed_twice.crashes.empty()));
        journal("start 1-A stage early_plugins end unknown safe none\nstart 1-B stage menu end unknown safe none\n");
        CHECK(read_start_record(dir).unfinished == 0);
        journal("start 1-A stage early_plugins end outside safe none\nstart 1-B stage menu end outside safe none\n"
                "start 1-C stage loading end session_end safe none\n");
        CHECK(read_start_record(dir).unfinished == 0);
        const std::vector<JournalEntry> ends = parse_journal("start 1-D stage loader end session_end safe none\n");
        CHECK((ends.size() == 1 && ends[0].end == StartEnd::session_end &&
              contains(journal_text(ends), "\nstart 1-D stage loader end session_end safe none\n")));

        // A crash while a game loads counts; one in a running game does not.
        // Two in a plugin's code leave that plugin out first.
        fresh();
        report("2026-12-03_01-00-00", "2-A", "loading", "in_plugin_code", "x");
        report("2026-12-03_01-00-01", "2-B", "menu", "in_plugin_change", "y");
        journal("start 2-Z stage in_game end clean safe none\nstart 2-A stage loading end running safe none\n"
                "start 2-B stage menu end crash safe none\n");
        StartRecord r = read_start_record(dir);
        CHECK((r.unfinished == 2 && r.plugins_off && !r.safe_mode && r.crashes.size() == 2));
        CHECK(crash_plugins(r.crashes) == std::vector<std::string>({"y", "x"}));
        CHECK((!safe_mode_exclusion("x", r.crashes).empty() && safe_mode_exclusion("z", r.crashes).empty()));
        report("2026-12-03_01-00-02", "2-C", "in_game", "in_plugin_code", "x");
        journal("start 2-A stage loading end crash safe none report 2026-12-03_01-00-00\nstart 2-C stage in_game end crash safe none\n");
        CHECK(read_start_record(dir).unfinished == 0);

        // The start with those plugins off failed too: safe mode.
        {
            fresh();
            report("2026-12-03_01-00-00", "2-A", "loading", "in_plugin_code", "x");
            report("2026-12-03_01-00-01", "2-B", "main_plugins", "in_plugin_code", "x");
            journal("start 2-A stage loading end crash safe none\nstart 2-B stage main_plugins end crash safe none\n");
            StartJournal off;
            CHECK(off.begin(dir, kGone1).plugins_off);
            off.stage(StartStage::early_plugins);
            off.end(StartEnd::crash);  // a fatal-looking exception right before the exit, no report
            StartJournal safe;
            const StartRecord s = safe.begin(dir, kGone2);
            CHECK((s.safe_mode && s.unfinished == 3 && s.crashes.size() == 2));
            CHECK(contains(read_file(dir / "data" / "anvil" / "start-journal.txt"),
                           "start " + std::string(kGone1) + " stage early_plugins end crash safe plugins_off report -\n"));
        }

        // No crash names a plugin: safe mode at once.
        fresh();
        report("2026-12-03_01-00-00", "3-A", "loader", "no_plugin", "x");
        journal("start 3-A stage loader end running safe none\nstart 3-B stage loader end unknown safe none\n");
        r = read_start_record(dir);
        CHECK((r.safe_mode && r.crashes.size() == 1 && crash_plugins(r.crashes).empty()));

        // A start whose process still runs is neither: another game, or this one read by the Manager.
        std::vector<JournalEntry> live = parse_journal("start 4-A stage loader end unknown\nstart 4-B stage loader end running\n");
        CrashReports none(dir / "crashes");
        resolve_journal(live, none, [](const std::string& start) { return start == "4-B"; });
        CHECK((live[1].end == StartEnd::running && judge_start(live[1], nullptr) == StartVerdict::neutral));
        CHECK(decide_start(live, none).unfinished == 1);

        // The report's stage decides: the furthest stage when it crashed. A
        // game that went on after a crash while loading does not clear it
        // (#82), and a report past a lost journal write counts as far as it says.
        {
            CrashSummary at;
            at.stage = "loading";
            CHECK(judge_start(parse_journal("start 5-A stage in_game end crash\n").front(), &at) == StartVerdict::failed);
            at.stage = "in_game";
            CHECK(judge_start(parse_journal("start 5-B stage main_plugins end crash\n").front(), &at) == StartVerdict::passed);
        }

        // The count before the journal (unfinished-starts.txt) counts as that many failed starts, once.
        fresh();
        std::ofstream(dir / "data" / "anvil" / "unfinished-starts.txt") << "2\n";
        CHECK(read_start_record(dir).safe_mode);
        {
            StartJournal m;
            CHECK(m.begin(dir, kGone1).safe_mode);
        }
        CHECK(!fs::exists(dir / "data" / "anvil" / "unfinished-starts.txt"));
        fresh();
        std::ofstream(dir / "data" / "anvil" / "start-journal.txt") << "garbage";
        CHECK(read_start_record(dir).unfinished == 0);
        CHECK((!loads_in_safe_mode("tongs") && loads_in_safe_mode("anvil-game") && loads_in_safe_mode("anvil-overlay")));
        fs::remove_all(dir, ignored);
    });

    const fs::path root = fs::temp_directory_path() / ("anvil-crash-tests-" + std::to_string(GetCurrentProcessId()));

    co_yield "crash: a frame pointer a stack overrun overwrote ends the walk, not the report";
    anvil_test::guarded([] {
        // A function with frame-pointer unwind data: push rbp; mov rbp, rsp;
        // then rbp is overwritten (0x10). RtlVirtualUnwind reads the saved rbp
        // at [rbp], unchecked.
        auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
        CHECK(page != nullptr);
        if (page == nullptr) return;
        const uint8_t code[] = {0x55, 0x48, 0x8B, 0xEC, 0x90, 0x90, 0x90, 0x90, 0x5D, 0xC3};
        std::memcpy(page, code, sizeof(code));
        // UNWIND_INFO: version 1, prolog 4 bytes, 2 codes, frame register rbp at offset 0;
        // UWOP_SET_FPREG at +4, UWOP_PUSH_NONVOL rbp at +1.
        const uint8_t info[] = {0x01, 0x04, 0x02, 0x05, 0x04, 0x03, 0x01, 0x50};
        std::memcpy(page + 0x100, info, sizeof(info));
        auto* function = reinterpret_cast<RUNTIME_FUNCTION*>(page + 0x200);
        function->BeginAddress = 0;
        function->EndAddress = sizeof(code);
        function->UnwindData = 0x100;
        CHECK(RtlAddFunctionTable(function, 1, reinterpret_cast<DWORD64>(page)));
        CONTEXT ctx{};
        RtlCaptureContext(&ctx);
        ctx.Rip = reinterpret_cast<DWORD64>(page + 5);
        ctx.Rbp = 0x10;
        const auto* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
        CrashSources sources{};
        Frame frames[16];
        const size_t n = walk_stack(ctx, reinterpret_cast<uintptr_t>(tib->StackLimit),
                                    reinterpret_cast<uintptr_t>(tib->StackBase), sources, frames, 16);
        // The crashed frame, then what the scan finds on this thread's stack.
        CHECK((n >= 2 && frames[0].where.address == reinterpret_cast<uintptr_t>(page + 5)));
        CHECK((n >= 2 && frames[1].source == FrameSource::Scan));
        // The notes get the report's frames only up to the scan (anvil#603):
        // here the crashed frame alone, none of the scanned return addresses.
        EXCEPTION_RECORD record{};
        record.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
        record.ExceptionAddress = page + 5;
        ReportInput in;
        in.record = &record;
        in.context = &ctx;
        in.stack_low = reinterpret_cast<uintptr_t>(tib->StackLimit);
        in.stack_high = reinterpret_cast<uintptr_t>(tib->StackBase);
        in.sources = &sources;
        static char json_data[256 * 1024], text_data[192 * 1024];
        TextBuffer json(json_data, sizeof(json_data)), text(text_data, sizeof(text_data));
        build_report(in, json, text);
        CHECK(contains(std::string(text.view()), "(scan)"));
        uintptr_t unwound[64] = {};
        CHECK((unwound_addresses(unwound, 64) == 1 && unwound[0] == reinterpret_cast<uintptr_t>(page + 5)));
        CHECK(unwound_addresses(unwound, 0) == 0);
        RtlDeleteFunctionTable(function);
        VirtualFree(page, 0, MEM_RELEASE);
    });

    co_yield "crash capture: a crash with the process heap locked still writes the report (child process)";
    anvil_test::guarded([&] {
        const ULONGLONG start = GetTickCount64();
        const ChildResult r = run_child("heap-locked", root / "heap-locked");
        const ULONGLONG ms = GetTickCount64() - start;
        CHECK(r.exit == 0xC0DE);
        CHECK(Json::valid(r.json));
        CHECK(contains(r.json, "\"code\": \"0xC0000005\""));
        CHECK(contains(r.json, "\"level\": \"in_plugin_code\""));
        CHECK(contains(r.text, "Minidump: none, the process heap was locked at the crash"));
        CHECK(!r.dump);
        // The helper gives up on what needs the heap at once, not after the
        // crashed thread's 30 s wait.
        CHECK(ms < 15000);
        explain(r);
    });

    co_yield "crash capture: an access violation in a plugin's code (child process)";
    anvil_test::guarded([&] {
        const ChildResult r = run_child("av", root / "av");
        CHECK(r.exit == 0xC0DE);  // Anvil's filter called the game's
        CHECK(r.next_filter);
        CHECK(r.reports.size() == 10);  // pruned to the last 10, the new one included
        CHECK((!r.json.empty() && Json::valid(r.json)));
        CHECK(contains(r.json, "\"code\": \"0xC0000005\""));
        CHECK(contains(r.json, "\"level\": \"in_plugin_code\""));
        CHECK(contains(r.json, "\"summary\": \"in plugin crasher's code\""));
        CHECK(contains(r.json, "\"url\": \"https://example.org/crasher/issues\""));
        CHECK(contains(r.json, "\"access\": \"write\""));
        CHECK(contains(r.json, "\"anvil\": \"9.9.9\""));
        CHECK(contains(r.json, "\"unfinished_starts\": 1"));
        CHECK(contains(r.json, "\"main_thread\": false"));
        CHECK(contains(r.json, "line two"));
        CHECK(contains(r.json, "\"minidump\": \"20"));  // <time>.dmp
        CHECK(contains(r.text, "Verdict: in plugin crasher's code."));
        CHECK(contains(r.text, "Minidump: 20"));
        CHECK(contains(r.text,
                       "  crasher:\r\n    rsp inside the stack\r\n    a write to 0\r\n    frames from rip\r\n    caf?\r\n"));
        // The note's own fault, on the helper thread, is not an earlier exception: only the crash is.
        const size_t earlier = r.json.find("\"earlier_exceptions\": [");
        CHECK(earlier != std::string::npos);
        if (earlier != std::string::npos) {
            const std::string list = r.json.substr(earlier, r.json.find(']', earlier) - earlier);
            size_t entries = 0;
            for (size_t at = list.find("{\"code\""); at != std::string::npos; at = list.find("{\"code\"", at + 1)) ++entries;
            CHECK(entries == 1);
        }
        CHECK(contains(r.text, "  patcher: (its note failed with exception 0xC0000005; what it wrote before)\r\n"
                               "    before the fault\r\n"));
        CHECK(!contains(r.text, "half"));
        // A note that wrote nothing gets no heading, in the text or the JSON.
        CHECK((!contains(r.text, "  silent:") && !contains(r.json, "{\"plugin\": \"silent\"")));
        CHECK(contains(r.json, "{\"plugin\": \"patcher\", \"failed\": \"0xC0000005\""));
        CHECK((r.dump && !r.pending_left));
        explain(r);
    });

    // #82: EU4's filter kept the crashed thread and the game reached the menu;
    // readiness reset the safe-mode count, and an access violation got no
    // minidump (only a stack overflow had one).
    co_yield "crash capture: the game goes on to the menu after a crash on another thread (child process)";
    anvil_test::guarded([&] {
        const fs::path dir = root / "survive";
        const ChildResult r = run_child("survive", dir);
        CHECK(r.exit == 0x5AFE);
        CHECK(contains(r.json, "\"unfinished_starts\": 1"));
        CHECK(contains(r.json, "\"before_game_ready\": true"));
        // The crash was while a game loaded, in plugin crasher's code: the game
        // went on, yet this start failed, and with the one before it the next
        // start leaves crasher out.
        CHECK(contains(r.json, "\"stage\": \"loading\""));
        CHECK(contains(r.text, "Stage: after the main menu, before a game was running (a save or a new game loading)\r\n"));
        // The end was left for the next start, which finds the report by the start's id.
        CHECK(contains(read_file(dir / "data" / "anvil" / "start-journal.txt"), " stage in_game end running safe none\n"));
        const StartRecord next = read_start_record(dir);
        CHECK((next.unfinished == 2 && next.plugins_off && !next.safe_mode));
        CHECK((next.crashes.size() == 1 && contains(r.json, "\"start\": \"" + next.crashes[0].start + "\"")));
        CHECK(crash_plugins(next.crashes) == std::vector<std::string>({"crasher"}));
        CHECK(fs::exists(dir / "dump-while-running.txt"));       // the dump was kept before readiness
        CHECK(contains(r.json, "\"minidump\": \"20"));
        CHECK((r.dump && !r.pending_left));
        explain(r);
    });

    co_yield "crash capture: the report lists the last 8 fatal-looking exceptions, oldest first (child process)";
    anvil_test::guarded([&] {
        const ChildResult r = run_child("seen-ring", root / "seen-ring");
        CHECK((r.exit == 0xC0DE && r.next_filter));
        CHECK(Json::valid(r.json));
        CHECK(contains(r.json, "\"earlier_exceptions_total\": 20,"));
        // 12 divisions by zero, then 7 array bounds, then the crash: the last 8.
        const std::vector<std::string> codes = earlier_codes(r.json);
        CHECK(codes.size() == 8);
        for (size_t i = 0; i < codes.size(); ++i) CHECK(codes[i] == (i < 7 ? "0xC000008C" : "0xC0000005"));
        CHECK(!contains(r.json, "0xC0000094"));
        CHECK(contains(r.text,
                       "Fatal-looking exceptions seen first (vectored handler; the last 8 of 20, oldest first; some may "
                       "have been handled):\r\n  0xC000008C "));
        explain(r);
    });

    co_yield "crash capture: each later crash gets a report of its own, up to 4 a process (child process)";
    anvil_test::guarded([&] {
        const fs::path dir = root / "again";
        const ChildResult r = run_child("again", dir);
        CHECK(r.exit == 0x5AFE);
        // Each report lists the crashes before it: 1, 2, 3 and 4 in all.
        std::vector<std::string> totals;
        std::vector<std::string> threads;
        for (const auto& report : r.reports) {
            if (report.filename().wstring().rfind(L"2000-", 0) == 0) continue;
            const std::string json = read_file(report);
            CHECK(Json::valid(json));
            CHECK(contains(json, "\"level\": \"in_plugin_code\""));
            CHECK(contains(json, "\"minidump\": \"20"));
            const size_t total = json.find("\"earlier_exceptions_total\": ");
            if (total != std::string::npos) totals.push_back(json.substr(total + 28, 1));
            const size_t thread = json.find("\n  \"thread\": ");
            if (thread != std::string::npos) threads.push_back(json.substr(thread + 13, json.find(',', thread) - thread - 13));
        }
        std::sort(totals.begin(), totals.end());
        CHECK(totals == std::vector<std::string>({"1", "2", "3", "4"}));
        std::sort(threads.begin(), threads.end());
        CHECK((threads.size() == 4 && std::unique(threads.begin(), threads.end()) == threads.end()));
        CHECK(kept_dumps(dir / "crashes") == 4);
        CHECK(!r.pending_left);
        explain(r);
    });

    co_yield "crash capture: a crash once the process exits gets no report and no wait (child process)";
    anvil_test::guarded([&] {
        if (under_wine()) {
            wine_skip("a stack overflow in a TLS callback as the process exits");
            return;
        }
        const ULONGLONG start = GetTickCount64();
        const ChildResult r = run_child("exit-overflow", root / "exit-overflow");
        const ULONGLONG ms = GetTickCount64() - start;
        // The loader may catch the overflow in its call of the callback and
        // end the process with ExitProcess's code, or the game's filter ends it.
        CHECK((r.exit == 0x5AFE || r.exit == 0xC0DE || r.exit == EXCEPTION_STACK_OVERFLOW));
        CHECK(r.json.empty());  // the helper ended with the other threads
        // Not the crashed thread's 30 s wait for a report nobody writes.
        CHECK(ms < 15000);
        if (ms >= 15000) std::printf("  the child took %llu ms\n", ms);
        explain(r);
    });

    co_yield "crash capture: an illegal instruction in a plugin's byte patch (child process)";
    anvil_test::guarded([&] {
        const ChildResult r = run_child("change", root / "change");
        CHECK((r.exit == 0xC0DE && r.next_filter));
        CHECK(Json::valid(r.json));
        CHECK(contains(r.json, "\"code\": \"0xC000001D\""));
        CHECK(contains(r.json, "\"level\": \"in_plugin_change\""));
        CHECK(contains(r.json, "\"module\": \"game.exe\", \"offset\": \"0x200\""));
        CHECK(contains(r.json, "\"name\": \"add_one\""));
        CHECK(contains(r.text, "Verdict: in plugin patcher's change."));
        // The caller is in the test executable, "crasher"'s module.
        CHECK(contains(r.text, "[plugin crasher]"));
        explain(r);
    });

    co_yield "crash capture: a crash in a mid hook's callback is reported through its context stub (child process)";
    anvil_test::guarded([&] {
        const ChildResult r = run_child("mid", root / "mid");
        CHECK((r.exit == 0xC0DE && r.next_filter));
        CHECK(Json::valid(r.json));
        CHECK(contains(r.json, "\"code\": \"0xC0000005\""));
        CHECK(contains(r.json, "\"level\": \"in_plugin_code\""));
        // The context stub is shared: its spare slot names the site and change
        // of the return into it, the mid hook at 0x100, not the one at 0x300.
        CHECK(contains(r.json, "\"source\": \"context stub\""));
        CHECK(contains(r.json, "\"kind\": \"mid hook\", \"label\": \"mid hook rva 0x100\""));
        CHECK(!contains(r.json, "mid hook rva 0x300"));
        CHECK(contains(r.json, "\"module\": \"game.exe\", \"offset\": \"0x100\""));
        explain(r);
    });

    co_yield "crash: threads get a stack guarantee only where the exception context does not fit (AMX)";
    anvil_test::guarded([] {
        CHECK(crash::thread_guarantee_for(1663) == 0);  // AVX
        CHECK(crash::thread_guarantee_for(3263) == 0);  // AVX-512
        CHECK(crash::thread_guarantee_for(8 * 1024) == 0);
        CHECK(crash::thread_guarantee_for(11567) == 20 * 1024);  // AMX (Xeon 8573C, 6973P-C)
        CHECK(crash::thread_guarantee_for(8 * 1024 + 1) == 20 * 1024);
        CHECK(crash::thread_guarantee_for(13 * 1024) == 24 * 1024);
        CHECK(crash::thread_guarantee() == crash::thread_guarantee_for(exception_context_bytes()));
        // A thread of 256 KB or more gets it; a smaller one keeps the default.
        CHECK(on_thread(256 * 1024, [](LPVOID) -> DWORD {
                  return crash::guard_thread(20 * 1024) ? current_guarantee() : 0;
              }) >= 20 * 1024);
        if (under_wine()) {
            wine_skip("a thread of 128 KB keeps the default guarantee (Wine gives every thread at least 1 MB)");
        } else {
            CHECK(on_thread(128 * 1024, [](LPVOID) -> DWORD {
                      return crash::guard_thread(20 * 1024) ? 1 : current_guarantee() < 20 * 1024 ? 2 : 3;
                  }) == 2);
        }
        CHECK(on_thread(1024 * 1024, [](LPVOID) -> DWORD {
                  return crash::guard_thread(0) ? 1 : current_guarantee() < 20 * 1024 ? 2 : 3;
              }) == 2);
    });

    co_yield "crash: version.dll in the game gives new threads the guarantee where the host needs it (child process)";
    anvil_test::guarded([&] {
        if (argc < 2) {
            std::printf("  (skipped: pass the built version.dll path)\n");
            return;
        }
        SetEnvironmentVariableW(L"ANVIL_TEST_VERSION_DLL", widen(argv[1]).c_str());
        const ChildResult r = run_child("dllmain", root / "dllmain");
        CHECK(r.exit == 0);
        explain(r);
    });

    // The helper process (ADR 0022): the child starts anvil-crash.exe.
    const auto with_helper = [&](const char* mode, const fs::path& dir, const wchar_t* dump_ms = nullptr,
                                 bool no_answer = false) {
        SetEnvironmentVariableW(L"ANVIL_TEST_CRASH_HELPER", widen(argv[2]).c_str());
        SetEnvironmentVariableW(L"ANVIL_TEST_HELPER_DUMP_MS", dump_ms);
        SetEnvironmentVariableW(L"ANVIL_CRASH_TEST_NO_ANSWER", no_answer ? L"1" : nullptr);
        ChildResult r = run_child(mode, dir);
        for (const wchar_t* name : {L"ANVIL_TEST_CRASH_HELPER", L"ANVIL_TEST_HELPER_DUMP_MS", L"ANVIL_CRASH_TEST_NO_ANSWER",
                                    L"ANVIL_CRASH_TEST_SESSION_ENDING"}) {
            SetEnvironmentVariableW(name, nullptr);
        }
        return r;
    };
    const auto kept_dump = [](const fs::path& crashes) {
        for (const auto& entry : fs::directory_iterator(crashes)) {
            if (entry.path().extension() == L".dmp" && entry.path().filename().wstring().rfind(L"pending-", 0) != 0) {
                return read_file(entry.path());
            }
        }
        return std::string();
    };
    const bool helper_built = argc >= 3;
    if (!helper_built) std::printf("  (helper process tests skipped: pass the built anvil-crash.exe path)\n");

    if (helper_built) { co_yield "crash capture: the helper process writes the minidump from outside (child process)";
anvil_test::guarded([&] {
        const fs::path dir = root / "helper-av";
        const ChildResult r = with_helper("av", dir);
        CHECK((r.exit == 0xC0DE && r.next_filter && r.helper));
        CHECK(Json::valid(r.json));
        CHECK(contains(r.json, "\"minidump_by\": \"helper_process\""));
        CHECK(contains(r.text, ".dmp, written by Anvil's crash helper process\r\n"));
        CHECK((r.dump && !r.pending_left));
        CHECK(kept_dump(dir / "crashes").rfind("MDMP", 0) == 0);
        // The child's exit wrote no end; the helper process did, after the report.
        CHECK(contains(r.journal, " stage loader end crash safe none\n"));
        explain(r);
    }); }

    if (helper_built) { co_yield "crash capture: the helper process writes the minidump while the heap is locked (child process)";
anvil_test::guarded([&] {
        const ChildResult r = with_helper("heap-locked", root / "helper-heap-locked");
        CHECK(r.exit == 0xC0DE);
        CHECK(Json::valid(r.json));
        CHECK(contains(r.json, "\"minidump_by\": \"helper_process\""));
        CHECK(!contains(r.text, "the process heap was locked"));
        CHECK((r.dump && !r.pending_left));
        explain(r);
    }); }

    if (helper_built) { co_yield "crash capture: a helper process that does not answer leaves the dump to the game's process (child process)";
anvil_test::guarded([&] {
        const ULONGLONG start = GetTickCount64();
        const ChildResult r = with_helper("av", root / "helper-silent", L"1000", true);
        CHECK(r.exit == 0xC0DE);
        CHECK(Json::valid(r.json));
        CHECK(contains(r.json, "\"minidump_by\": \"game_process\""));
        CHECK(contains(r.text, ".dmp, written in the game's process\r\n"));
        CHECK((r.dump && !r.pending_left));
        CHECK(GetTickCount64() - start < 20000);
        explain(r);
    }); }

    if (helper_built) { co_yield "start journal: the helper process records an end Anvil could not write (child process)";
anvil_test::guarded([&] {
        const ChildResult killed = with_helper("killed", root / "helper-killed");
        CHECK((killed.exit == 1 && killed.helper && killed.json.empty()));  // no report of its own
        CHECK(contains(killed.journal, " stage loader end outside safe none\n"));
        CHECK(!killed.pending_left);
        explain(killed);
        const ChildResult unwritten = with_helper("exit-unwritten", root / "helper-exit");
        CHECK((unwritten.exit == 0 && unwritten.helper));
        CHECK(contains(unwritten.journal, " stage loader end clean safe none\n"));
        explain(unwritten);
        // An exception's code as the exit code is a crash's, unless Windows
        // was ending the session: then the end is the session's, whatever the code.
        const ChildResult code = with_helper("killed-code", root / "helper-code");
        CHECK((code.exit == 0xC000013A && code.helper && code.json.empty()));
        CHECK(contains(code.journal, " stage loader end crash safe none\n"));
        explain(code);
        for (const char* mode : {"killed", "killed-code"}) {
            SetEnvironmentVariableW(L"ANVIL_CRASH_TEST_SESSION_ENDING", L"1");
            const ChildResult session = with_helper(mode, root / (std::string("helper-session-") + mode));
            CHECK((session.helper && session.json.empty()));
            CHECK(contains(session.journal, " stage loader end session_end safe none\n"));
            explain(session);
        }
        SetEnvironmentVariableW(L"ANVIL_CRASH_TEST_SESSION_ENDING", L"1");
        const ChildResult closing = with_helper("exit-unwritten", root / "helper-session-exit");
        CHECK((closing.exit == 0 && contains(closing.journal, " stage loader end clean safe none\n")));
        explain(closing);
        // Without the helper process an end from outside stays unseen.
        const ChildResult alone = run_child("killed", root / "no-helper-killed");
        CHECK((alone.exit == 1 && !alone.helper));
        CHECK(contains(alone.journal, " stage loader end running safe none\n"));
        explain(alone);
    }); }

    co_yield "crash capture: a stack overflow writes the report and a minidump (child process)";
    anvil_test::guarded([&] {
        if (const ULONG guarantee = crash::thread_guarantee(); guarantee != 0) {
            std::printf("  note: the exception context is %lu bytes here; the overflowing thread gets a %lu KB guarantee\n",
                        exception_context_bytes(), guarantee / 1024);
        }
        const ChildResult handled = run_child("handled-overflow", root / "handled-overflow");
        // A stack overflow Anvil's guard caught leaves the one report to the crash after it.
        CHECK(handled.exit == 0xC0DE);
        CHECK(Json::valid(handled.json));
        CHECK(contains(handled.json, "\"code\": \"0xC0000005\""));
        CHECK((handled.dump && !handled.pending_left));
        explain(handled);
        const ChildResult r = run_child("overflow", root / "overflow");
        // Wine ends the process with its own status once the filter returns; the report and dump are still checked.
        CHECK((under_wine() ? r.exit != 0 : (r.exit == 0xC0DE || r.exit == EXCEPTION_STACK_OVERFLOW)));
        CHECK(Json::valid(r.json));
        CHECK(contains(r.json, "\"code\": \"0xC00000FD\""));
        CHECK(contains(r.json, "\"level\": \"in_plugin_code\""));
        CHECK(contains(r.json, ".dmp\""));
        // The recursion is one frame with its repeats; the walk reaches the thread's start.
        CHECK(contains(r.json, "\"repeats\": "));
        CHECK(contains(r.text, "KERNEL32.dll+"));
        CHECK((r.dump && !r.pending_left));
        explain(r);
    });
    std::error_code ignored;
    fs::remove_all(root, ignored);
    co_return 0;
}

ANVIL_SEQUENCE(main_steps, main_sequence(anvil_test::argc(), anvil_test::argv()),
    "crash: addresses in changed bytes, next stubs and trampolines name their changes",
    "crash: byte patches shared by two owners list both",
    "crash: the stack walk passes a mid hook's context stub to the hooked site and its caller",
    "crash: a fault in a call stub unwinds into the game after the site, and the scan knows the hooked call",
    "crash: the nearest declared symbol of any plugin",
    "crash: the four levels",
    "crash: a plugin only frames of the scan name is possibly on the stack, not involved",
    "crash: the report names a plugin the scan found as possibly on the stack",
    "crash: a plugin whose detour only passed the call on to the game is not involved",
    "crash: the report in JSON and text, with issues, plugins, registers and the log",
    "crash: a crash in a module's change names the module and its plugin, and a later plugin keeps its name",
    "crash: text buffers cut what does not fit",
    "start journal: its lines, the stages a start reaches and how it ends",
    "safe mode: decided from how far the failed starts came and what their crashes were in",
    "crash: a frame pointer a stack overrun overwrote ends the walk, not the report",
    "crash capture: a crash with the process heap locked still writes the report (child process)",
    "crash capture: an access violation in a plugin's code (child process)",
    "crash capture: the game goes on to the menu after a crash on another thread (child process)",
    "crash capture: the report lists the last 8 fatal-looking exceptions, oldest first (child process)",
    "crash capture: each later crash gets a report of its own, up to 4 a process (child process)",
    "crash capture: a crash once the process exits gets no report and no wait (child process)",
    "crash capture: an illegal instruction in a plugin's byte patch (child process)",
    "crash capture: a crash in a mid hook's callback is reported through its context stub (child process)",
    "crash: threads get a stack guarantee only where the exception context does not fit (AMX)",
    "crash: version.dll in the game gives new threads the guarantee where the host needs it (child process)",
    "crash capture: the helper process writes the minidump from outside (child process)",
    "crash capture: the helper process writes the minidump while the heap is locked (child process)",
    "crash capture: a helper process that does not answer leaves the dump to the game's process (child process)",
    "start journal: the helper process records an end Anvil could not write (child process)",
    "crash capture: a stack overflow writes the report and a minidump (child process)");
TEST_CASE("crash: addresses in changed bytes, next stubs and trampolines name their changes", "[crash_tests]") { main_steps.step("crash: addresses in changed bytes, next stubs and trampolines name their changes"); }
TEST_CASE("crash: byte patches shared by two owners list both", "[crash_tests]") { main_steps.step("crash: byte patches shared by two owners list both"); }
TEST_CASE("crash: the stack walk passes a mid hook's context stub to the hooked site and its caller", "[crash_tests]") { main_steps.step("crash: the stack walk passes a mid hook's context stub to the hooked site and its caller"); }
TEST_CASE("crash: a fault in a call stub unwinds into the game after the site, and the scan knows the hooked call", "[crash_tests]") { main_steps.step("crash: a fault in a call stub unwinds into the game after the site, and the scan knows the hooked call"); }
TEST_CASE("crash: the nearest declared symbol of any plugin", "[crash_tests]") { main_steps.step("crash: the nearest declared symbol of any plugin"); }
TEST_CASE("crash: the four levels", "[crash_tests]") { main_steps.step("crash: the four levels"); }
TEST_CASE("crash: a plugin only frames of the scan name is possibly on the stack, not involved", "[crash_tests]") { main_steps.step("crash: a plugin only frames of the scan name is possibly on the stack, not involved"); }
TEST_CASE("crash: the report names a plugin the scan found as possibly on the stack", "[crash_tests]") { main_steps.step("crash: the report names a plugin the scan found as possibly on the stack"); }
TEST_CASE("crash: a plugin whose detour only passed the call on to the game is not involved", "[crash_tests]") { main_steps.step("crash: a plugin whose detour only passed the call on to the game is not involved"); }
TEST_CASE("crash: the report in JSON and text, with issues, plugins, registers and the log", "[crash_tests]") { main_steps.step("crash: the report in JSON and text, with issues, plugins, registers and the log"); }
TEST_CASE("crash: a crash in a module's change names the module and its plugin, and a later plugin keeps its name", "[crash_tests]") { main_steps.step("crash: a crash in a module's change names the module and its plugin, and a later plugin keeps its name"); }
TEST_CASE("crash: text buffers cut what does not fit", "[crash_tests]") { main_steps.step("crash: text buffers cut what does not fit"); }
TEST_CASE("start journal: its lines, the stages a start reaches and how it ends", "[crash_tests]") { main_steps.step("start journal: its lines, the stages a start reaches and how it ends"); }
TEST_CASE("safe mode: decided from how far the failed starts came and what their crashes were in", "[crash_tests]") { main_steps.step("safe mode: decided from how far the failed starts came and what their crashes were in"); }
TEST_CASE("crash: a frame pointer a stack overrun overwrote ends the walk, not the report", "[crash_tests]") { main_steps.step("crash: a frame pointer a stack overrun overwrote ends the walk, not the report"); }
TEST_CASE("crash capture: a crash with the process heap locked still writes the report (child process)", "[crash_tests]") { main_steps.step("crash capture: a crash with the process heap locked still writes the report (child process)"); }
TEST_CASE("crash capture: an access violation in a plugin's code (child process)", "[crash_tests]") { main_steps.step("crash capture: an access violation in a plugin's code (child process)"); }
TEST_CASE("crash capture: the game goes on to the menu after a crash on another thread (child process)", "[crash_tests]") { main_steps.step("crash capture: the game goes on to the menu after a crash on another thread (child process)"); }
TEST_CASE("crash capture: the report lists the last 8 fatal-looking exceptions, oldest first (child process)", "[crash_tests]") { main_steps.step("crash capture: the report lists the last 8 fatal-looking exceptions, oldest first (child process)"); }
TEST_CASE("crash capture: each later crash gets a report of its own, up to 4 a process (child process)", "[crash_tests]") { main_steps.step("crash capture: each later crash gets a report of its own, up to 4 a process (child process)"); }
TEST_CASE("crash capture: a crash once the process exits gets no report and no wait (child process)", "[crash_tests]") { main_steps.step("crash capture: a crash once the process exits gets no report and no wait (child process)"); }
TEST_CASE("crash capture: an illegal instruction in a plugin's byte patch (child process)", "[crash_tests]") { main_steps.step("crash capture: an illegal instruction in a plugin's byte patch (child process)"); }
TEST_CASE("crash capture: a crash in a mid hook's callback is reported through its context stub (child process)", "[crash_tests]") { main_steps.step("crash capture: a crash in a mid hook's callback is reported through its context stub (child process)"); }
TEST_CASE("crash: threads get a stack guarantee only where the exception context does not fit (AMX)", "[crash_tests]") { main_steps.step("crash: threads get a stack guarantee only where the exception context does not fit (AMX)"); }
TEST_CASE("crash: version.dll in the game gives new threads the guarantee where the host needs it (child process)", "[crash_tests]") { main_steps.step("crash: version.dll in the game gives new threads the guarantee where the host needs it (child process)"); }
TEST_CASE("crash capture: the helper process writes the minidump from outside (child process)", "[crash_tests]") { main_steps.step("crash capture: the helper process writes the minidump from outside (child process)"); }
TEST_CASE("crash capture: the helper process writes the minidump while the heap is locked (child process)", "[crash_tests]") { main_steps.step("crash capture: the helper process writes the minidump while the heap is locked (child process)"); }
TEST_CASE("crash capture: a helper process that does not answer leaves the dump to the game's process (child process)", "[crash_tests]") { main_steps.step("crash capture: a helper process that does not answer leaves the dump to the game's process (child process)"); }
TEST_CASE("start journal: the helper process records an end Anvil could not write (child process)", "[crash_tests]") { main_steps.step("start journal: the helper process records an end Anvil could not write (child process)"); }
TEST_CASE("crash capture: a stack overflow writes the report and a minidump (child process)", "[crash_tests]") { main_steps.step("crash capture: a stack overflow writes the report and a minidump (child process)"); }

