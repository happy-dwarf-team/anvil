// Change registry tests (design §8): chains, mid hooks, block replacements,
// pointer swaps, conflicts, shared byte patches, staging, handles, rollback,
// suspension, call counters and `*_at`, on code written into scratch memory.
#include "core/changes.hpp"
#include "core/discovery.hpp"
#include "core/instructions.hpp"
#include "core/suspension.hpp"
#include "test_support.hpp"

#include <intrin.h>
#include <windows.h>

#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace {

using namespace anvil;

// CHECK for a test that runs over a table of cases: a failure names the case.
#define CHECK_CASE(cond, name)                                                         \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failures;                                                              \
            std::printf("  FAILED %s:%d: [%s] %s\n", __FILE__, __LINE__, name, #cond); \
        }                                                                              \
    } while (0)

// Executable scratch "image".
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

ChangeTarget in_image(uintptr_t address, const std::vector<uint8_t>& expected = {}) {
    return {address, true, expected.empty() ? nullptr : expected.data(), nullptr, expected.size()};
}

ChangeTarget outside(uintptr_t address, const std::vector<uint8_t>& expected = {}) {
    return {address, false, expected.empty() ? nullptr : expected.data(), nullptr, expected.size()};
}

// Detours: each records itself and passes on through its own next.
std::string g_trace;
Fn g_next_a = nullptr, g_next_b = nullptr, g_next_c = nullptr, g_next_a2 = nullptr, g_next_d = nullptr;
int detour_a(int x) { g_trace += 'a'; return g_next_a(x) + 100; }
int detour_a2(int x) { g_trace += 'A'; return g_next_a2(x) + 1000; }
int detour_b(int x) { g_trace += 'b'; return g_next_b(x) * 2; }
int detour_c(int x) { g_trace += 'c'; return g_next_c(x) + 10; }
int detour_d(int x) { g_trace += 'd'; return g_next_d(x) * 3; }

int traced(Fn f, int x) {
    g_trace.clear();
    return f(x);
}

void** slot(Fn& next) { return reinterpret_cast<void**>(&next); }

using TickFn = DWORD(WINAPI*)();
TickFn g_tick_next_a = nullptr, g_tick_next_b = nullptr;
DWORD WINAPI tick_a() { g_trace += 'a'; return g_tick_next_a() == 7u ? 70u : 0u; }
DWORD WINAPI tick_b() { g_trace += 'b'; return 7u; }

// int f(int x) { return x + 1 + 2 + 4 + 8; }, one instruction per step:
// 0x00 lea eax, [rcx+1]; 0x03 add eax, 2; 0x06 add eax, 4; 0x09 add eax, 8; 0x0C ret
const std::vector<uint8_t> kSteps = {0x8D, 0x41, 0x01, 0x83, 0xC0, 0x02, 0x83, 0xC0,
                                     0x04, 0x83, 0xC0, 0x08, 0xC3};

// double g(double x) { return x + xmm1; }: addsd xmm0, xmm1; nop; ret
const std::vector<uint8_t> kAddXmm1 = {0xF2, 0x0F, 0x58, 0xC1, 0x90, 0xC3};
using FnD = double (*)(double);

// What a mid hook or block callback does: record its tag, optionally write
// rax and rip.
struct Probe {
    char tag;
    uintptr_t rip = 0;  // 0: leave rip alone
    uintptr_t rax = 0;  // written with rip
    uintptr_t add = 0;  // added to rax
};

void probe(AnvilCpuContext* cpu, void* user) {
    const auto* p = static_cast<const Probe*>(user);
    g_trace += p->tag;
    cpu->rax += p->add;
    if (p->rip != 0) {
        cpu->rax = p->rax;
        cpu->rip = p->rip;
    }
}

// Seen in a mid hook at a function start, then rcx (the argument) replaced.
uintptr_t g_seen_rcx = 0, g_seen_rsp = 0, g_seen_return = 0;
void set_rcx(AnvilCpuContext* cpu, void* user) {
    g_trace += 'm';
    g_seen_rcx = cpu->rcx;
    g_seen_rsp = cpu->rsp;
    g_seen_return = *reinterpret_cast<const uintptr_t*>(cpu->rsp);
    cpu->rcx = reinterpret_cast<uintptr_t>(user);
}

void set_xmm1(AnvilCpuContext* cpu, void*) { cpu->xmm[1].f64[0] = 40.0; }

// A redirect detour that records where its call returns to.
void* g_return = nullptr;
Fn g_next_r = nullptr;
int detour_r(int x) {
    g_return = _ReturnAddress();
    g_trace += 'r';
    return g_next_r(x) * 2;
}

// Pointer swaps: values a slot can hold, and plugins' previous cells.
int g_values[4] = {};
void* g_prev_a = nullptr;
void* g_prev_b = nullptr;
void* g_prev_c = nullptr;
void* value(int i) { return &g_values[i]; }

DWORD protection(const void* address) {
    MEMORY_BASIC_INFORMATION mbi{};
    VirtualQuery(address, &mbi, sizeof(mbi));
    return mbi.Protect;
}

// Through a swapped function pointer: each reads its previous on every call.
int shipped_fn(int x) { return x + 1; }
int swapped_a(int x) { g_trace += 'a'; return reinterpret_cast<Fn>(g_prev_a)(x) + 100; }
int swapped_b(int x) { g_trace += 'b'; return reinterpret_cast<Fn>(g_prev_b)(x) * 2; }

// Writes one byte at `target`: 1 when the write faulted and the fault reached
// this frame's handler, 0 when it went through.
DWORD WINAPI write_one_byte(void* target) {
    __try {
        *static_cast<volatile uint8_t*>(target) = 0xCC;
        return 0;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return 1;
    }
}

// The write on a thread of its own, bounded: "spun" when it neither finished
// nor faulted within 5 s (the thread is then ended).
std::string write_fault_outcome(void* target) {
    HANDLE thread = CreateThread(nullptr, 0, &write_one_byte, target, 0, nullptr);
    if (thread == nullptr) return "no thread";
    std::string outcome = "spun";
    if (WaitForSingleObject(thread, 5000) == WAIT_OBJECT_0) {
        DWORD code = 2;
        GetExitCodeThread(thread, &code);
        outcome = code == 1 ? "faulted" : "written";
    } else {
        TerminateThread(thread, 3);
    }
    CloseHandle(thread);
    return outcome;
}

// For hooks that other threads call while they are switched: the detour
// touches only atomics.
std::atomic<uint64_t> g_calls_f{0};
Fn g_next_f = nullptr;
int detour_f(int x) {
    g_calls_f.fetch_add(1, std::memory_order_relaxed);
    return g_next_f(x) + 100;
}

// int f(int x) { return x + 1; } whose first instruction covers the hook's
// jump: lea eax, [rcx+0x00000001]; ret. No thread can stand inside the bytes a
// hook rewrites, only at their start.
const std::vector<uint8_t> kAddOneLong = {0x8D, 0x81, 0x01, 0x00, 0x00, 0x00, 0xC3};

// Where a jump stub leads (jmp qword [rip+2]; int3 x2; dq target): for the
// `next` of a function's only hook, SafetyHook's trampoline.
uintptr_t stub_target(Fn next) {
    uintptr_t target = 0;
    std::memcpy(&target, reinterpret_cast<const uint8_t*>(next) + 8, sizeof(target));
    return target;
}

// Calls f(1) on `threads` threads until stopped and sorts the results.
struct Callers {
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> started{0}, plain{0}, hooked{0}, other{0};
    std::vector<std::thread> threads;

    Callers(Fn f, int count) {
        for (int i = 0; i < count; ++i) {
            threads.emplace_back([this, f] {
                uint64_t n_plain = 0, n_hooked = 0, n_other = 0;
                started.fetch_add(1);
                while (!stop.load(std::memory_order_relaxed)) {
                    const int result = f(1);
                    ++(result == 2 ? n_plain : result == 102 ? n_hooked : n_other);
                }
                plain += n_plain;
                hooked += n_hooked;
                other += n_other;
            });
        }
        while (started.load() != static_cast<uint64_t>(count)) std::this_thread::yield();
    }
    void join() {
        stop.store(true);
        for (std::thread& t : threads) t.join();
        threads.clear();
    }
    ~Callers() { join(); }
};

// int f(int x) { return x + 1; } that starts with five one-byte instructions,
// which a hook's jump covers: 5x nop; lea eax, [rcx+1]; ret. A thread can stand
// inside the bytes a hook rewrites.
const std::vector<uint8_t> kNopsAddOne = {0x90, 0x90, 0x90, 0x90, 0x90, 0x8D, 0x41, 0x01, 0xC3};

Fn g_next_g = nullptr;
int detour_g(int x) { return g_next_g(x) + 100; }

// A thread that spins until the test ends, stopped so the test can say where
// it stands: it runs again only where it was stopped.
struct Parked {
    std::atomic<bool> stop{false}, running{false};
    std::thread thread;
    CONTEXT at_rest{};

    Parked() {
        thread = std::thread([this] {
            running.store(true);
            while (!stop.load(std::memory_order_relaxed)) _mm_pause();
        });
        while (!running.load()) std::this_thread::yield();
        at_rest.ContextFlags = CONTEXT_CONTROL;
        CHECK(SuspendThread(thread.native_handle()) != static_cast<DWORD>(-1));
        CHECK(GetThreadContext(thread.native_handle(), &at_rest));
    }
    bool stand_at(uintptr_t rip) {
        CONTEXT context = at_rest;
        context.Rip = rip;
        return SetThreadContext(thread.native_handle(), &context) != 0;
    }
    uintptr_t stands_at() {
        CONTEXT context{};
        context.ContextFlags = CONTEXT_CONTROL;
        return GetThreadContext(thread.native_handle(), &context) ? static_cast<uintptr_t>(context.Rip) : 0;
    }
    ~Parked() {
        SetThreadContext(thread.native_handle(), &at_rest);
        ResumeThread(thread.native_handle());
        stop.store(true);
        thread.join();
    }
};

// The callee of a call site: records where it returns to and the frames a walk
// by unwind data finds from it, and can throw through its caller.
struct CallSeen {
    void* return_address = nullptr;
    void* frames[8] = {};  // [0] is the callee itself
    size_t count = 0;
};
CallSeen g_call_seen;
bool g_call_throws = false;

// The walk a debugger, a profiler and a crash report make: each frame's unwind
// data gives its caller. It ends at code that has none, as a trampoline or a
// stub of Anvil's has none (RtlCaptureStackBackTrace does not read the function
// tables a process adds, so it cannot walk the test's "game").
size_t walk_stack(CONTEXT context, void** frames, size_t max) {
    size_t count = 0;
    while (count < max && context.Rip != 0) {
        frames[count++] = reinterpret_cast<void*>(context.Rip);
        DWORD64 base = 0;
        RUNTIME_FUNCTION* const function = RtlLookupFunctionEntry(context.Rip, &base, nullptr);
        if (function == nullptr) break;
        void* handler_data = nullptr;
        DWORD64 frame = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, function, &context, &handler_data, &frame, nullptr);
    }
    return count;
}

__declspec(noinline) int call_spy(int x) {
    g_call_seen.return_address = _ReturnAddress();
    CONTEXT context;
    RtlCaptureContext(&context);
    g_call_seen.count = walk_stack(context, g_call_seen.frames, 8);
    g_trace += 's';
    if (g_call_throws) throw x;
    return x + 1;
}

// f(x), or minus what the callee threw through f.
__declspec(noinline) int caught(Fn f, int x) {
    g_trace.clear();
    g_call_seen = {};
    try {
        return f(x);
    } catch (int thrown) {
        return -thrown;
    }
}

bool in_this_module(const void* address) {
    void* base = nullptr;
    void* own = nullptr;
    RtlPcToFileHeader(const_cast<void*>(address), &base);
    RtlPcToFileHeader(reinterpret_cast<void*>(&call_spy), &own);
    return base != nullptr && base == own;
}

// Functions of a "game" that make one call each, with the unwind data compiled
// code has: sub rsp,28h; `before`; `site`; add rsp,28h; ret. The system walks
// a stack through them and unwinds an exception, as it does through the game.
struct CallingGame {
    Scratch s{0x2000};
    void* table[20] = {};   // for calls through [rax+disp]: every entry is call_spy
    size_t next = 0x100;
    DWORD functions = 0;

    CallingGame() {
        for (void*& entry : table) entry = reinterpret_cast<void*>(&call_spy);
        // 0x800: mov rax, call_spy; jmp rax, for `call rel32`. 0x880: dq call_spy, for `call [rip+disp]`.
        s.put(0x800, {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0});
        const void* spy = reinterpret_cast<void*>(&call_spy);
        std::memcpy(s.base + 0x802, &spy, sizeof(spy));
        std::memcpy(s.base + 0x880, &spy, sizeof(spy));
        // UNWIND_INFO of every function: version 1, a 4-byte prologue, UWOP_ALLOC_SMALL of 0x28.
        s.put(0x1F00, {0x01, 0x04, 0x01, 0x00, 0x04, 0x42, 0x00, 0x00});
    }
    ~CallingGame() { RtlDeleteFunctionTable(entries()); }
    RUNTIME_FUNCTION* entries() { return reinterpret_cast<RUNTIME_FUNCTION*>(s.base + 0x1800); }

    // mov rax, value
    static std::vector<uint8_t> rax(const void* value) {
        std::vector<uint8_t> code = {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0};
        std::memcpy(code.data() + 2, &value, sizeof(value));
        return code;
    }
    // Adds a function; `site` is where its call site starts. A rel32 at
    // `rel32_at` of the site (the bytes after E8, or the disp32 of FF 15) is
    // set to reach `rel32_to` of the scratch.
    Fn add(const std::vector<uint8_t>& before, std::vector<uint8_t> site_code, size_t& site, size_t rel32_at = 0,
           size_t rel32_to = 0) {
        const size_t start = next;
        std::vector<uint8_t> code = {0x48, 0x83, 0xEC, 0x28};
        code.insert(code.end(), before.begin(), before.end());
        site = start + code.size();
        if (rel32_at != 0) {
            const int32_t rel = static_cast<int32_t>(rel32_to) - static_cast<int32_t>(site + rel32_at + 4);
            std::memcpy(site_code.data() + rel32_at, &rel, sizeof(rel));
        }
        code.insert(code.end(), site_code.begin(), site_code.end());
        const uint8_t epilogue[] = {0x48, 0x83, 0xC4, 0x28, 0xC3};
        code.insert(code.end(), epilogue, epilogue + sizeof(epilogue));
        s.put(start, code);
        entries()[functions++] = {static_cast<DWORD>(start), static_cast<DWORD>(start + code.size()), 0x1F00};
        next = (start + code.size() + 0x3F) & ~static_cast<size_t>(0x3F);
        return reinterpret_cast<Fn>(s.base + start);
    }
    bool registered() { return RtlAddFunctionTable(entries(), functions, s.at(0)) != 0; }
};

// A memory for the registry that records each plan it is asked to make and
// then lets the process's own make it, or refuses it.
struct RecordingMemory final : ChangeMemory {
    struct Seen {
        std::vector<uintptr_t> code;            // where the plan's code writes go, in its order
        std::vector<WritePlan::Inside> inside;  // and what each does to a thread inside its bytes
        size_t slots = 0, stores = 0;
        bool stop_threads = false;
    };
    std::unique_ptr<ChangeMemory> real;
    std::vector<Seen> plans;
    // What apply() answers to a plan that writes the game's memory, instead of
    // making it. A plan of stores alone cannot fail, here as in the game.
    WriteFailure refuse = WriteFailure::None;
    int trampolines = 0, allocations = 0;
    // What allocate_near() gave out, in its order.
    struct Given {
        uintptr_t address;
        size_t size;
    };
    std::vector<Given> given;
    // The next allocation of remote_size bytes is `remote`, memory out of rel32
    // reach of the image, instead of near memory.
    uint8_t* remote = nullptr;
    size_t remote_size = 0;
    // What the registry wrote into a fresh trampoline, how many plans it had
    // asked for by then, and where a jump it wrote leads.
    struct Fill {
        size_t at;
        std::vector<uint8_t> bytes;
        size_t plans;
        uintptr_t jump_to;
    };
    std::vector<Fill> filled;
    bool refuse_fill = false;  // fill_trampoline() writes nothing and answers false

    explicit RecordingMemory(const Scratch& s) : real(make_process_memory(s.at(0), s.size)) {}
    bool readable(uintptr_t address, size_t size) const override { return real->readable(address, size); }
    bool executable(uintptr_t address) const override { return real->executable(address); }
    void* allocate_near(size_t size) override {
        ++allocations;
        void* memory = remote;
        if (remote_size != 0 && size == remote_size) {
            remote_size = 0;
        } else {
            memory = real->allocate_near(size);
        }
        given.push_back({reinterpret_cast<uintptr_t>(memory), size});
        return memory;
    }
    size_t size_of(uintptr_t address) const {
        for (const Given& g : given) {
            if (g.address == address) return g.size;
        }
        return 0;
    }
    size_t given_of(size_t size) const {
        size_t n = 0;
        for (const Given& g : given) n += g.size == size ? 1 : 0;
        return n;
    }
    bool allocated_near(uintptr_t address) const override { return real->allocated_near(address); }
    void flush(const void* code, size_t size) override { real->flush(code, size); }
    TrampolineError make_trampoline(uintptr_t address, const uint8_t* entry, const void*& made, int& code) override {
        ++trampolines;
        return real->make_trampoline(address, entry, made, code);
    }
    Trampoline trampoline(const void* made) const override { return real->trampoline(made); }
    bool fill_trampoline(const void* made, size_t at, const uint8_t* bytes, size_t size) override {
        Fill fill{at, std::vector<uint8_t>(bytes, bytes + size), plans.size(), 0};
        if (size >= 5 && bytes[0] == 0xE9) {
            int32_t rel = 0;
            std::memcpy(&rel, bytes + 1, sizeof(rel));
            fill.jump_to = reinterpret_cast<uintptr_t>(real->trampoline(made).code) + at + 5 + rel;
        }
        filled.push_back(std::move(fill));
        return !refuse_fill && real->fill_trampoline(made, at, bytes, size);
    }
    WriteResult apply(const WritePlan& plan, bool stop_threads) override {
        Seen seen;
        for (size_t i = 0; i < plan.n_code; ++i) {
            seen.code.push_back(plan.code[i].address);
            seen.inside.push_back(plan.code[i].inside);
        }
        seen.slots = plan.n_slots;
        seen.stores = plan.n_stores;
        seen.stop_threads = stop_threads;
        plans.push_back(std::move(seen));
        if (refuse != WriteFailure::None && plan.n_code + plan.n_slots != 0) return {refuse, 0};
        return real->apply(plan, stop_threads);
    }
    void walk_threads(bool system) override { real->walk_threads(system); }
};

}  // namespace

void change_tests() {
    run("changes: a real write fault on a hooked page reaches the handlers (anvil#545 C5)", [] {
        Scratch s(0x1000);
        s.put(0x40, kAddOne);
        ChangeRegistry reg(s.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a");
        ChangeId ha = 0;
        CHECK(reg.hook_function(a, in_image(s.at(0x40), kAddOne), reinterpret_cast<void*>(&detour_a), slot(g_next_a),
                                &ha) == ChangeStatus::Ok);
        // The page is read-only code again, as the game's is. Anvil sets no
        // trap on it, so SafetyHook's exception handler is never installed
        // (design §8.4): a write there must fault, not be continued forever
        // as that handler did for every access violation on a trapped page.
        DWORD old = 0;
        CHECK(VirtualProtect(s.base, 0x1000, PAGE_EXECUTE_READ, &old) != 0);
        CHECK(write_fault_outcome(s.base + 0x800) == "faulted");  // on the hooked page
        CHECK(write_fault_outcome(s.base + 0x41) == "faulted");   // in the hook's own bytes
        CHECK(VirtualProtect(s.base, 0x1000, PAGE_EXECUTE_READWRITE, &old) != 0);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        g_trace.clear();
        CHECK(f(1) == 102 && g_trace == "a");  // the hook still runs
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok);
    });

    run("changes: function hook chain in load order with its own next per link", [] {
        Scratch s(0x1000);
        s.put(0x40, kAddOne);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        ChangeRegistry reg(s.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b"), c = reg.add_owner("c");
        ChangeId ha = 0, hb = 0, hc = 0;
        // Requested out of load order: the chain still follows the owners.
        CHECK(reg.hook_function(c, in_image(s.at(0x40), {0x8D, 0x41, 0x01, 0x90, 0x90}), reinterpret_cast<void*>(&detour_c),
                                slot(g_next_c), &hc) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 12 && g_trace == "c");
        CHECK(reg.hook_function(a, in_image(s.at(0x40), kAddOne), reinterpret_cast<void*>(&detour_a), slot(g_next_a),
                                &ha) == ChangeStatus::Ok);
        CHECK(reg.hook_function(b, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_b), slot(g_next_b), &hb) ==
              ChangeStatus::Ok);
        CHECK(ha != 0 && hb != 0 && hc != 0 && ha != hb && hb != hc);
        CHECK(traced(f, 1) == 124 && g_trace == "abc");  // ((1 + 1 + 10) * 2) + 100
        CHECK((reg.chain_at(s.at(0x40)) == std::vector<OwnerId>{a, b, c}));
        CHECK(reg.count(a) == 1 && reg.count(b) == 1 && reg.count(c) == 1);

        // The middle link leaves; a's next now leads to c.
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 112 && g_trace == "ac");
        // A removed link's next still works (a thread may still be inside it).
        CHECK(traced(g_next_b, 1) == 12 && g_trace == "c");
        CHECK(reg.remove(b, hb) == ChangeStatus::NotFound);  // stale handle
        CHECK(reg.remove(c, ha) == ChangeStatus::NotFound);  // not c's
        CHECK(reg.remove(a, 0) == ChangeStatus::NotFound);

        // The outermost link leaves, then b comes back between nobody.
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 12 && g_trace == "c");
        CHECK(reg.hook_function(b, in_image(s.at(0x40), kAddOne), reinterpret_cast<void*>(&detour_b), slot(g_next_b),
                                &hb) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 24 && g_trace == "bc");

        // Same owner twice: the later request sits further in.
        CHECK(reg.hook_function(a, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a), slot(g_next_a), &ha) ==
              ChangeStatus::Ok);
        ChangeId ha2 = 0;
        CHECK(reg.hook_function(a, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a2), slot(g_next_a2), &ha2) ==
              ChangeStatus::Ok);
        CHECK(traced(f, 1) == 1124 && g_trace == "aAbc");
        CHECK((reg.chain_at(s.at(0x40)) == std::vector<OwnerId>{a, a, b, c}));

        // The bytes read as shipped while hooked; the last link restores them.
        CHECK(std::memcmp(s.base + 0x40, kAddOne.data(), 5) != 0);
        uint8_t shipped[13] = {};
        CHECK(reg.read_original(s.at(0x40), shipped, sizeof(shipped)));
        CHECK(std::memcmp(shipped, kAddOne.data(), sizeof(shipped)) == 0);
        CHECK(reg.remove(c, hc) == ChangeStatus::Ok);
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok);
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 1002 && g_trace == "A");
        CHECK(reg.remove(a, ha2) == ChangeStatus::Ok);
        CHECK(std::memcmp(s.base + 0x40, kAddOne.data(), kAddOne.size()) == 0);
        CHECK(traced(f, 1) == 2 && g_trace.empty());
        CHECK(reg.chain_at(s.at(0x40)).empty());

        // The site is reused: hooking again works after an empty chain.
        CHECK(reg.hook_function(c, in_image(s.at(0x40), kAddOne), reinterpret_cast<void*>(&detour_c), slot(g_next_c)) ==
              ChangeStatus::Ok);
        CHECK(traced(f, 1) == 12 && g_trace == "c");
        CHECK(reg.rollback(c) == 1);
        CHECK(traced(f, 1) == 2);
    });

    run("changes: an innermost function hook sits after every other hook, whatever the load order", [] {
        Scratch s(0x1000);
        s.put(0x40, kAddOne);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        ChangeRegistry reg(s.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b"), c = reg.add_owner("c");
        ChangeId ha = 0, hb = 0, hc = 0, ha2 = 0;
        // a loads first, so a plain hook of a's would be outermost; innermost, it
        // is inside b and c, and its next is the function itself.
        CHECK(reg.hook_function(a, in_image(s.at(0x40), kAddOne), reinterpret_cast<void*>(&detour_a), slot(g_next_a),
                                &ha, true) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 102 && g_trace == "a");
        CHECK(reg.hook_function(c, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_c), slot(g_next_c), &hc) ==
              ChangeStatus::Ok);
        CHECK(reg.hook_function(b, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_b), slot(g_next_b), &hb) ==
              ChangeStatus::Ok);
        CHECK(traced(f, 1) == 224 && g_trace == "bca");  // ((1 + 1 + 100) + 10) * 2
        CHECK((reg.chain_at(s.at(0x40)) == std::vector<OwnerId>{b, c, a}));
        CHECK(traced(g_next_a, 1) == 2 && g_trace.empty());
        // Among innermost links the load order holds: a's second one, requested
        // later, sits further in; a later owner's would too.
        CHECK(reg.hook_function(a, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a2), slot(g_next_a2), &ha2,
                                true) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 2224 && g_trace == "bcaA");
        CHECK((reg.chain_at(s.at(0x40)) == std::vector<OwnerId>{b, c, a, a}));
        const std::vector<std::string> described = reg.describe(a);
        CHECK(described.size() == 2 && described[0].starts_with("innermost function hook "));

        // Suspended, the innermost link is skipped and the chain goes on.
        CHECK(reg.suspend(a) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 24 && g_trace == "bc");
        CHECK(reg.resume(a) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 2224 && g_trace == "bcaA");

        // Removed in any order.
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 2024 && g_trace == "bcA");
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);
        CHECK(reg.remove(a, ha2) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 12 && g_trace == "c");
        CHECK(reg.remove(c, hc) == ChangeStatus::Ok);
        CHECK(std::memcmp(s.base + 0x40, kAddOne.data(), kAddOne.size()) == 0);
        CHECK(reg.chain_at(s.at(0x40)).empty());
    });

    run("changes: innermost hooks of two owners keep the load order, also staged in a group", [] {
        Scratch s(0x1000);
        s.put(0x40, kAddOne);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        ChangeRegistry reg(s.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b"), d = reg.add_owner("d");
        ChangeId ha = 0, hb = 0, hd = 0;
        // d (later in the load order) asks first; a's innermost link still goes outside d's.
        CHECK(reg.hook_function(d, in_image(s.at(0x40), kAddOne), reinterpret_cast<void*>(&detour_d), slot(g_next_d),
                                &hd, true) == ChangeStatus::Ok);
        CHECK(reg.begin_group(a) == ChangeStatus::Ok);
        CHECK(reg.hook_function(a, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a), slot(g_next_a), &ha,
                                true) == ChangeStatus::Ok);
        // Staged, not yet in the chain.
        CHECK(traced(f, 1) == 6 && g_trace == "d");
        CHECK(reg.commit_group(a) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 106 && g_trace == "ad");  // (1 + 1) * 3 + 100
        CHECK(reg.hook_function(b, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_b), slot(g_next_b), &hb) ==
              ChangeStatus::Ok);
        CHECK(traced(f, 1) == 212 && g_trace == "bad");
        CHECK((reg.chain_at(s.at(0x40)) == std::vector<OwnerId>{b, a, d}));
        CHECK(traced(g_next_a, 1) == 6 && g_trace == "d");
        CHECK(traced(g_next_d, 1) == 2 && g_trace.empty());
        // An aborted group drops its staged innermost link.
        ChangeId hd2 = 0;
        Fn next_d2 = nullptr;
        CHECK(reg.begin_group(d) == ChangeStatus::Ok);
        CHECK(reg.hook_function(d, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_c), slot(next_d2), &hd2,
                                true) == ChangeStatus::Ok);
        reg.abort_group(d);
        CHECK(traced(f, 1) == 212 && g_trace == "bad");
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok);
        CHECK(reg.remove(d, hd) == ChangeStatus::Ok);
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);
        CHECK(std::memcmp(s.base + 0x40, kAddOne.data(), kAddOne.size()) == 0);
    });

    run("changes: function hooks check the original prologue and refuse unsafe sites", [] {
        Scratch s(0x1000);
        s.put(0x40, kAddOne);
        // jrcxz +2; ... and loop +2; ...: SafetyHook would mis-relocate them.
        s.put(0x80, {0xE3, 0x02, 0x90, 0x90, 0x90, 0x90, 0xC3});
        s.put(0xC0, {0x90, 0xE2, 0x02, 0x90, 0x90, 0x90, 0xC3});
        ChangeRegistry reg(s.at(0), 0x1000);
        std::vector<std::string> refusals;
        reg.set_refusal_sink([&](OwnerId, const std::string& m) { refusals.push_back(m); });
        const OwnerId a = reg.add_owner("a");
        Fn next = nullptr;
        CHECK(reg.hook_function(a, in_image(s.at(0x40), {0x8D, 0x42}), reinterpret_cast<void*>(&detour_a), slot(next)) ==
              ChangeStatus::BytesMismatch);
        CHECK(!refusals.empty() && refusals.back() == "function hook rva 0x40: byte +0x1: expected 0x42, found 0x41");
        CHECK(reg.hook_function(a, in_image(s.at(0x80)), reinterpret_cast<void*>(&detour_a), slot(next)) ==
              ChangeStatus::UnsafeSite);
        CHECK(reg.hook_function(a, in_image(s.at(0xC0)), reinterpret_cast<void*>(&detour_a), slot(next)) ==
              ChangeStatus::UnsafeSite);
        CHECK(refusals.back().find("JRCXZ/LOOP") != std::string::npos);
        // Short branches SafetyHook widens and gives their old rel8 inside the stolen bytes:
        // dec ecx; jnz back to it (a loop head), and jz over another short jz.
        s.put(0x100, {0xFF, 0xC9, 0x75, 0xFC, 0x90, 0x90, 0xC3});
        s.put(0x140, {0x74, 0x02, 0x74, 0x00, 0x90, 0x90, 0xC3});
        CHECK(reg.hook_function(a, in_image(s.at(0x100)), reinterpret_cast<void*>(&detour_a), slot(next)) ==
              ChangeStatus::UnsafeSite);
        CHECK(refusals.back().find("short branch at +0x2 to +0x0") != std::string::npos);
        CHECK(reg.hook_function(a, in_image(s.at(0x140)), reinterpret_cast<void*>(&detour_a), slot(next)) ==
              ChangeStatus::UnsafeSite);
        CHECK(refusals.back().find("short branch at +0x0 to +0x4") != std::string::npos);
        // A short branch that is not the last stolen instruction: the copy runs longer
        // after it, so a thread SafetyHook moves between code and copy would land inside
        // an instruction (anvil#535). As the last one it keeps every offset before it,
        // and a target past the stolen bytes is relocated by its address: hooked.
        s.put(0x180, {0x74, 0x01, 0x90, 0x90, 0x90, 0x90, 0xC3});
        s.put(0x1C0, {0x90, 0x90, 0x90, 0x74, 0x01, 0x90, 0xC3});
        CHECK(reg.hook_function(a, in_image(s.at(0x180)), reinterpret_cast<void*>(&detour_a), slot(next)) ==
              ChangeStatus::UnsafeSite);
        CHECK(refusals.back() == "function hook rva 0x180: the stolen bytes hold a short branch at +0x0 that is not "
                                 "their last instruction; hook the code at or after it instead");
        Fn next2 = nullptr;
        CHECK(reg.hook_function(a, in_image(s.at(0x1C0)), reinterpret_cast<void*>(&detour_a), slot(next2)) ==
              ChangeStatus::Ok);
        // A short branch into itself is no instruction of the copy either: jmp to its own second byte.
        s.put(0x240, {0x90, 0x90, 0x90, 0xEB, 0xFF, 0xC3});
        CHECK(reg.hook_function(a, in_image(s.at(0x240)), reinterpret_cast<void*>(&detour_a), slot(next)) ==
              ChangeStatus::UnsafeSite);
        CHECK(refusals.back().find("short branch at +0x3 to +0x4 inside them") != std::string::npos);
        // The declared bytes a hook overwrites (anvil#536): they cover what SafetyHook
        // copies, and one of them is fixed. mov rax, [rcx+0x418] (7 bytes); ret.
        s.put(0x200, {0x4A, 0x8B, 0x81, 0x18, 0x04, 0x00, 0x00, 0xC3});
        const std::vector<uint8_t> mov = {0x4A, 0x8B, 0x81, 0x18, 0x04, 0x00, 0x00, 0xC3};
        const auto declared = [&](size_t size, const uint8_t* mask) {
            return ChangeTarget{s.at(0x200), true, mov.data(), mask, size};
        };
        CHECK(reg.hook_function(a, declared(5, nullptr), reinterpret_cast<void*>(&detour_a), slot(next)) ==
              ChangeStatus::UnsafeSite);
        CHECK(refusals.back() == "function hook rva 0x200: the hook copies 7 bytes, past the 5 declared; declare them all");
        const uint8_t any_but_ret[] = {0, 0, 0, 0, 0, 0, 0, 0xFF};
        CHECK(reg.hook_function(a, declared(8, any_but_ret), reinterpret_cast<void*>(&detour_a), slot(next)) ==
              ChangeStatus::UnsafeSite);
        CHECK(refusals.back() == "function hook rva 0x200: the 7 bytes the hook overwrites are all \"??\"; declare at "
                                 "least one of them as a fixed byte");
        const uint8_t one_fixed[] = {0, 0xFF, 0, 0, 0, 0, 0, 0};
        Fn next3 = nullptr;
        CHECK(reg.hook_function(a, declared(8, one_fixed), reinterpret_cast<void*>(&detour_a), slot(next3)) ==
              ChangeStatus::Ok);
        // A second hook at the hooked site is held to the same bytes.
        const OwnerId b = reg.add_owner("b");
        Fn next4 = nullptr;
        CHECK(reg.hook_function(b, declared(8, any_but_ret), reinterpret_cast<void*>(&detour_b), slot(next4)) ==
              ChangeStatus::UnsafeSite);
        CHECK(reg.hook_function(b, declared(7, nullptr), reinterpret_cast<void*>(&detour_b), slot(next4)) ==
              ChangeStatus::Ok);
        CHECK(reg.rollback(b) == 1);
        CHECK(reg.rollback(a) == 2);
        CHECK(reg.hook_function(a, in_image(s.at(0xFFE)), reinterpret_cast<void*>(&detour_a), slot(next)) ==
              ChangeStatus::InvalidArgument);  // 5 bytes run past the image end
        CHECK(reg.hook_function(a, in_image(s.at(0x40)), nullptr, slot(next)) == ChangeStatus::InvalidArgument);
        CHECK(reg.hook_function(a, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a), nullptr) ==
              ChangeStatus::InvalidArgument);
        CHECK(reg.hook_function(7, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a), slot(next)) ==
              ChangeStatus::InvalidArgument);  // unknown owner
        CHECK(reg.count(a) == 0 && std::memcmp(s.base + 0x40, kAddOne.data(), kAddOne.size()) == 0);
    });

    run("changes: the jump a code site holds, for both forms of SafetyHook's trampoline", [] {
        Scratch s(0x1000);
        const uintptr_t target = s.at(0x40), entry = 0x1122334455667788;
        uint8_t out[kMaxStolenBytes];
        // Within reach: 7 stolen bytes, then jmp rel32 back, jmp qword [rip+0], dq entry.
        uint8_t* const near_one = s.base + 0x800;
        const size_t near_size = 7 + 5 + 6 + 8;
        std::memcpy(near_one + near_size - 8, &entry, sizeof(entry));
        CHECK(code_site_jump(target, 7, near_one, near_size, entry, out));
        const int32_t rel = static_cast<int32_t>((0x800 + 7 + 5) - (0x40 + 5));  // to the jmp qword [rip+0]
        uint8_t expected_near[7] = {0xE9, 0, 0, 0, 0, 0x90, 0x90};
        std::memcpy(expected_near + 1, &rel, sizeof(rel));
        CHECK(std::memcmp(out, expected_near, sizeof(expected_near)) == 0);
        // Out of reach: 15 stolen bytes, then jmp qword [rip+0], dq the address after them.
        uint8_t far_one[15 + 6 + 8] = {};
        const uintptr_t back = target + 15;
        std::memcpy(far_one + sizeof(far_one) - 8, &back, sizeof(back));
        CHECK(code_site_jump(target, 15, far_one, sizeof(far_one), entry, out));
        uint8_t expected_far[15] = {0xFF, 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x90};
        std::memcpy(expected_far + 6, &entry, sizeof(entry));
        CHECK(std::memcmp(out, expected_far, sizeof(expected_far)) == 0);
        // Neither form, or bytes too few for the jump: nothing to write.
        CHECK(!code_site_jump(target, 13, far_one, sizeof(far_one), entry, out));
        CHECK(!code_site_jump(target, 4, near_one, near_size, entry, out));
        CHECK(!code_site_jump(target, 7, near_one, 8, entry, out));
        CHECK(!code_site_jump(target, 7, nullptr, near_size, entry, out));
        // The in-reach form as SafetyHook itself builds it: the jump leads to the entry stub.
        s.put(0x100, kAddOne);
        ChangeRegistry reg(s.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a");
        CHECK(reg.hook_function(a, in_image(s.at(0x100), kAddOne), reinterpret_cast<void*>(&detour_a), slot(g_next_a)) ==
              ChangeStatus::Ok);
        CHECK(s.base[0x100] == 0xE9 && traced(reinterpret_cast<Fn>(s.base + 0x100), 1) == 102 && g_trace == "a");
        CHECK(reg.rollback(a) == 1 && std::memcmp(s.base + 0x100, kAddOne.data(), kAddOne.size()) == 0);
    });

    run("changes: call redirect chain, next = the previous target", [] {
        Scratch s(0x1000);
        // int caller(int x) { return callee(x); }: sub rsp,28h; call 0x200; add rsp,28h; ret
        s.put(0x10, {0x48, 0x83, 0xEC, 0x28, 0xE8, 0, 0, 0, 0, 0x48, 0x83, 0xC4, 0x28, 0xC3});
        const int32_t rel = 0x200 - (0x14 + 5);
        std::memcpy(s.base + 0x15, &rel, 4);
        s.put(0x200, kAddOne);
        s.put(0x300, {0x90, 0x90, 0x90, 0x90, 0x90, 0xC3});
        const auto caller = reinterpret_cast<Fn>(s.base + 0x10);
        CHECK(caller(1) == 2);
        ChangeRegistry reg(s.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        CHECK(reg.redirect_call(a, in_image(s.at(0x14)), s.at(0x300), reinterpret_cast<void*>(&detour_a),
                                slot(g_next_a)) == ChangeStatus::BytesMismatch);
        CHECK(reg.redirect_call(a, in_image(s.at(0x10)), 0, reinterpret_cast<void*>(&detour_a), slot(g_next_a)) ==
              ChangeStatus::WrongKind);  // not a call rel32
        ChangeId ha = 0, hb = 0;
        CHECK(reg.redirect_call(b, in_image(s.at(0x14)), s.at(0x200), reinterpret_cast<void*>(&detour_b),
                                slot(g_next_b), &hb) == ChangeStatus::Ok);
        CHECK(traced(caller, 1) == 4 && g_trace == "b");
        CHECK(reinterpret_cast<uintptr_t>(g_next_b) != s.at(0x200) && traced(g_next_b, 1) == 2);  // a stub to the callee
        // The original callee stays the expected one for a later plugin.
        CHECK(reg.redirect_call(a, in_image(s.at(0x14)), s.at(0x200), reinterpret_cast<void*>(&detour_a),
                                slot(g_next_a), &ha) == ChangeStatus::Ok);
        CHECK(traced(caller, 1) == 104 && g_trace == "ab");
        uint8_t shipped[5] = {};
        CHECK(reg.read_original(s.at(0x14), shipped, 5) && shipped[0] == 0xE8 && std::memcmp(shipped + 1, &rel, 4) == 0);
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok);  // the outer one first
        CHECK(traced(caller, 1) == 4 && g_trace == "b");
        CHECK(reg.redirect_call(a, in_image(s.at(0x14)), 0, reinterpret_cast<void*>(&detour_a), slot(g_next_a), &ha) ==
              ChangeStatus::Ok);
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);  // now the inner one
        CHECK(traced(caller, 1) == 102 && g_trace == "a");
        CHECK(reg.rollback(a) == 1);
        int32_t now = 0;
        std::memcpy(&now, s.base + 0x15, 4);
        CHECK(s.base[0x14] == 0xE8 && now == rel && traced(caller, 1) == 2);
    });

    run("changes: byte patches, shared when identical", [] {
        Scratch s(0x1000);
        ChangeRegistry reg(s.at(0), 0x1000);
        std::vector<std::string> refusals;
        reg.set_refusal_sink([&](OwnerId, const std::string& m) { refusals.push_back(m); });
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b"), c = reg.add_owner("c");
        const std::vector<uint8_t> cc = {0xCC, 0xCC, 0xCC, 0xCC};
        const uint8_t patch[4] = {1, 2, 3, 4};
        const uint8_t other[4] = {1, 2, 3, 5};
        ChangeId ha = 0, hb = 0;
        CHECK(reg.patch_bytes(a, in_image(s.at(0x100), cc), patch, 4, &ha) == ChangeStatus::Ok);
        CHECK(std::memcmp(s.base + 0x100, patch, 4) == 0);
        // The same bytes at the same address: shared. Expected bytes are the original ones.
        CHECK(reg.patch_bytes(b, in_image(s.at(0x100), cc), patch, 4, &hb) == ChangeStatus::Ok);
        CHECK(reg.count(a) == 1 && reg.count(b) == 1);
        CHECK((reg.chain_at(s.at(0x100)) == std::vector<OwnerId>{a, b}));
        // Different bytes at the same address, or an overlap at another address: refused.
        CHECK(reg.patch_bytes(c, in_image(s.at(0x100)), other, 4) == ChangeStatus::Conflict);
        CHECK(refusals.back() ==
              "byte patch rva 0x100 (4 B) overlaps the byte patch rva 0x100 (4 B) of 'a', 'b' with different bytes; "
              "refused");
        CHECK(reg.patch_bytes(c, in_image(s.at(0x102)), patch, 4) == ChangeStatus::Conflict);
        CHECK(refusals.back().find("of 'a', 'b'") != std::string::npos);
        CHECK(reg.patch_bytes(c, in_image(s.at(0x100)), patch, 2) == ChangeStatus::Conflict);  // a different size
        CHECK(reg.patch_bytes(a, in_image(s.at(0x0FE)), patch, 4) == ChangeStatus::Conflict);  // the owner itself too
        CHECK(reg.patch_bytes(c, in_image(s.at(0x110), {1, 2, 3, 4}), patch, 4) == ChangeStatus::BytesMismatch);
        CHECK(reg.patch_bytes(c, in_image(s.at(0xFFE)), patch, 4) == ChangeStatus::InvalidArgument);
        CHECK(reg.patch_bytes(c, in_image(s.at(0x200)), patch, 0) == ChangeStatus::InvalidArgument);

        // One owner leaves: the bytes stay for the other.
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok);
        CHECK(std::memcmp(s.base + 0x100, patch, 4) == 0);
        CHECK(reg.patch_bytes(c, in_image(s.at(0x102)), patch, 4) == ChangeStatus::Conflict);
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);
        CHECK(std::memcmp(s.base + 0x100, cc.data(), 4) == 0);
        CHECK(reg.patch_bytes(c, in_image(s.at(0x102), cc), other, 4) == ChangeStatus::Ok);  // free again
        CHECK(reg.rollback(c) == 1 && std::memcmp(s.base + 0x102, cc.data(), 4) == 0);
    });

    run("changes: overlaps between kinds name both owners", [] {
        Scratch s(0x1000);
        s.put(0x40, kAddOne);
        ChangeRegistry reg(s.at(0), 0x1000);
        std::vector<std::pair<OwnerId, std::string>> refusals;
        reg.set_refusal_sink([&](OwnerId o, const std::string& m) { refusals.push_back({o, m}); });
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        Fn next = nullptr;
        CHECK(reg.hook_function(a, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a), slot(g_next_a)) ==
              ChangeStatus::Ok);
        const uint8_t two[2] = {0x41, 0x01};
        CHECK(reg.patch_bytes(b, in_image(s.at(0x41)), two, 2) == ChangeStatus::Conflict);
        CHECK(refusals.back().first == b &&
              refusals.back().second == "byte patch rva 0x41 (2 B) overlaps the function hook rva 0x40 (5 B) of 'a'; "
                                        "refused");
        CHECK(reg.patch_bytes(b, in_image(s.at(0x40)), two, 2) == ChangeStatus::Conflict);  // same address, other kind
        CHECK(reg.hook_function(b, in_image(s.at(0x43)), reinterpret_cast<void*>(&detour_b), slot(next)) ==
              ChangeStatus::Conflict);
        CHECK(reg.patch_bytes(b, in_image(s.at(0x45)), two, 2) == ChangeStatus::Ok);  // past the 5 stolen bytes
        CHECK(reg.hook_function(a, in_image(s.at(0x46)), reinterpret_cast<void*>(&detour_b), slot(next)) ==
              ChangeStatus::Conflict);
        CHECK(refusals.back().first == a && refusals.back().second.find("of 'b'") != std::string::npos);
        CHECK(reg.rollback(a) == 1 && reg.rollback(b) == 1);
        CHECK(std::memcmp(s.base + 0x40, kAddOne.data(), kAddOne.size()) == 0);
    });

    run("changes: staging enables a group together or not at all", [] {
        Scratch s(0x2000);
        s.put(0x40, kAddOne);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        ChangeRegistry reg(s.at(0), 0x2000);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        const uint8_t patch[2] = {0x90, 0x90};
        CHECK(reg.commit_group(a) == ChangeStatus::WrongPhase);
        CHECK(reg.begin_group(a) == ChangeStatus::Ok);
        CHECK(reg.begin_group(a) == ChangeStatus::WrongPhase);
        CHECK(reg.group_open(a) && !reg.group_open(b));
        CHECK(reg.hook_function(a, in_image(s.at(0x40), kAddOne), reinterpret_cast<void*>(&detour_a), slot(g_next_a)) ==
              ChangeStatus::Ok);
        CHECK(reg.patch_bytes(a, in_image(s.at(0x100)), patch, 2) == ChangeStatus::Ok);
        // Staged: nothing changed yet, but next already leads to the original.
        CHECK(reg.staged_count(a) == 2 && reg.count(a) == 0);
        CHECK(std::memcmp(s.base + 0x40, kAddOne.data(), kAddOne.size()) == 0 && s.base[0x100] == 0xCC);
        CHECK(traced(f, 1) == 2 && g_trace.empty());
        CHECK(traced(g_next_a, 1) == 2);
        // Staged changes reserve their bytes against other owners.
        CHECK(reg.patch_bytes(b, in_image(s.at(0x101)), patch, 2) == ChangeStatus::Conflict);
        CHECK(reg.commit_group(a) == ChangeStatus::Ok);
        CHECK(!reg.group_open(a) && reg.staged_count(a) == 0 && reg.count(a) == 2);
        CHECK(traced(f, 1) == 102 && g_trace == "a" && s.base[0x100] == 0x90);

        // Aborted: none of the group is enabled, and its bytes are free again.
        CHECK(reg.begin_group(b) == ChangeStatus::Ok);
        CHECK(reg.hook_function(b, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_b), slot(g_next_b)) ==
              ChangeStatus::Ok);
        CHECK(reg.patch_bytes(b, in_image(s.at(0x200)), patch, 2) == ChangeStatus::Ok);
        reg.abort_group(b);
        CHECK(reg.count(b) == 0 && reg.staged_count(b) == 0 && s.base[0x200] == 0xCC);
        CHECK(traced(f, 1) == 102 && g_trace == "a");
        CHECK(reg.patch_bytes(a, in_image(s.at(0x200)), patch, 2) == ChangeStatus::Ok);

        // A group whose memory cannot be written at commit: none enabled.
        CHECK(reg.begin_group(b) == ChangeStatus::Ok);
        CHECK(reg.hook_function(b, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_b), slot(g_next_b)) ==
              ChangeStatus::Ok);
        CHECK(reg.patch_bytes(b, in_image(s.at(0x300)), patch, 2) == ChangeStatus::Ok);
        CHECK(reg.patch_bytes(b, in_image(s.at(0x1000)), patch, 2) == ChangeStatus::Ok);
        CHECK(VirtualFree(s.base + 0x1000, 0x1000, MEM_DECOMMIT));
        CHECK(reg.commit_group(b) == ChangeStatus::Internal);
        CHECK(reg.count(b) == 0 && s.base[0x300] == 0xCC);
        CHECK(traced(f, 1) == 102 && g_trace == "a");
        CHECK((reg.chain_at(s.at(0x40)) == std::vector<OwnerId>{a}));
    });

    run("changes: rollback removes staged and enabled changes of one owner", [] {
        Scratch s(0x1000);
        s.put(0x40, kAddOne);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        ChangeRegistry reg(s.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        const uint8_t patch[2] = {0x90, 0x90};
        CHECK(reg.hook_function(b, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_b), slot(g_next_b)) ==
              ChangeStatus::Ok);
        CHECK(reg.hook_function(a, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a), slot(g_next_a)) ==
              ChangeStatus::Ok);
        CHECK(reg.patch_bytes(a, in_image(s.at(0x100)), patch, 2) == ChangeStatus::Ok);
        CHECK(reg.begin_group(a) == ChangeStatus::Ok);
        CHECK(reg.patch_bytes(a, in_image(s.at(0x200)), patch, 2) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 104 && g_trace == "ab");
        CHECK(reg.rollback(a) == 2);  // the enabled ones; the staged one is dropped
        CHECK(!reg.group_open(a) && reg.staged_count(a) == 0 && reg.count(a) == 0);
        CHECK(s.base[0x100] == 0xCC && s.base[0x200] == 0xCC);
        CHECK(traced(f, 1) == 4 && g_trace == "b");
        CHECK(reg.describe(b).size() == 1 && reg.describe(b)[0] == "function hook rva 0x40");
        CHECK(reg.rollback(b) == 1 && traced(f, 1) == 2);
    });

    run("changes: *_at outside the image, raw pointers into it refused", [] {
        Scratch image(0x1000);
        Scratch elsewhere(0x1000);  // e.g. a Direct3D 9 vtable target
        image.put(0x40, kAddOne);
        elsewhere.put(0x40, kAddOne);
        const auto g = reinterpret_cast<Fn>(elsewhere.base + 0x40);
        ChangeRegistry reg(image.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        CHECK(reg.hook_function(a, outside(image.at(0x40)), reinterpret_cast<void*>(&detour_a), slot(g_next_a)) ==
              ChangeStatus::NotDeclared);
        CHECK(reg.hook_function(a, outside(image.at(0) - 2), reinterpret_cast<void*>(&detour_a), slot(g_next_a)) ==
              ChangeStatus::NotDeclared);  // runs into the image
        const uint8_t two[2] = {0x90, 0x90};
        CHECK(reg.patch_bytes(a, outside(image.at(0x100)), two, 2) == ChangeStatus::NotDeclared);
        CHECK(reg.hook_function(a, in_image(elsewhere.at(0x40)), reinterpret_cast<void*>(&detour_a), slot(g_next_a)) ==
              ChangeStatus::InvalidArgument);  // a symbol must lie in the image
        CHECK(reg.hook_function(a, outside(elsewhere.at(0x40), {0x8D, 0x42}), reinterpret_cast<void*>(&detour_a),
                                slot(g_next_a)) == ChangeStatus::BytesMismatch);
        ChangeId hb = 0;
        CHECK(reg.hook_function(b, outside(elsewhere.at(0x40)), reinterpret_cast<void*>(&detour_b), slot(g_next_b),
                                &hb) == ChangeStatus::Ok);
        // The expected prologue is compared with the original bytes, so a chain can grow.
        CHECK(reg.hook_function(a, outside(elsewhere.at(0x40), {0x8D, 0x41, 0x01}), reinterpret_cast<void*>(&detour_a),
                                slot(g_next_a)) == ChangeStatus::Ok);
        CHECK(traced(g, 1) == 104 && g_trace == "ab");
        CHECK(reg.patch_bytes(b, outside(elsewhere.at(0x42)), two, 2) == ChangeStatus::Conflict);
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);
        CHECK(traced(g, 1) == 102 && g_trace == "a");
        CHECK(reg.rollback(a) == 1 && traced(g, 1) == 2);
        CHECK(std::memcmp(elsewhere.base + 0x40, kAddOne.data(), kAddOne.size()) == 0);
    });

    run("changes: import replacement chain", [] {
        HMODULE self = GetModuleHandleW(nullptr);
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(self);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(reinterpret_cast<const uint8_t*>(self) + dos->e_lfanew);
        ChangeRegistry reg(reinterpret_cast<uintptr_t>(self), nt->OptionalHeader.SizeOfImage);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        const DWORD real = GetTickCount();
        ChangeId ha = 0, hb = 0;
        CHECK(reg.replace_import(b, self, "kernel32.dll", "GetTickCount", reinterpret_cast<void*>(&tick_b),
                                 reinterpret_cast<void**>(&g_tick_next_b), &hb) == ChangeStatus::Ok);
        CHECK(GetTickCount() == 7u);
        CHECK(g_tick_next_b != nullptr && g_tick_next_b() - real < 60000u);  // the original import
        CHECK(reg.replace_import(a, self, "KERNEL32.dll", "GetTickCount", reinterpret_cast<void*>(&tick_a),
                                 reinterpret_cast<void**>(&g_tick_next_a), &ha) == ChangeStatus::Ok);
        g_trace.clear();
        CHECK(GetTickCount() == 70u && g_trace == "ab");
        void* next = nullptr;
        CHECK(reg.replace_import(a, self, "kernel32.dll", "NoSuchFunction", reinterpret_cast<void*>(&tick_a), &next) ==
              ChangeStatus::NotFound);
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);  // the inner one: a's next leads to the original
        CHECK(GetTickCount() == 0u);                   // tick_a: the original is not 7
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok);
        CHECK(GetTickCount() - real < 60000u);
    });

    run("changes: owners, names and the end of the registry", [] {
        Scratch s(0x1000);
        s.put(0x40, kAddOne);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        {
            ChangeRegistry reg(s.at(0), 0x1000);
            CHECK(reg.add_owner("first") == 0 && reg.owner("second") == 1 && reg.owner("first") == 0);
            CHECK(reg.owner_name(1) == "second" && reg.owner_name(9) == "?");
            CHECK(reg.hook_function(1, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a), slot(g_next_a)) ==
                  ChangeStatus::Ok);
            CHECK(traced(f, 1) == 102);
            CHECK(reg.alloc_near(32) != nullptr && reg.alloc_near(0) == nullptr);
        }
        // Destroying the registry (tests only) removes its changes.
        CHECK(traced(f, 1) == 2 && std::memcmp(s.base + 0x40, kAddOne.data(), kAddOne.size()) == 0);
    });

    run("pointer swap: chain in load order, previous follows the removal of any link", [] {
        Scratch s(0x2000);
        uint64_t* const slot_ptr = reinterpret_cast<uint64_t*>(s.base + 0x1000);
        *slot_ptr = reinterpret_cast<uint64_t>(value(0));
        DWORD old = 0;
        CHECK(VirtualProtect(s.base + 0x1000, 0x1000, PAGE_READONLY, &old));  // a read-only slot, as in .rdata
        const uintptr_t slot = s.at(0x1000);
        const auto now = [&] { return reinterpret_cast<void*>(*slot_ptr); };
        ChangeRegistry reg(s.at(0), 0x2000);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b"), c = reg.add_owner("c");
        ChangeId ha = 0, hb = 0, hc = 0;
        // Requested out of load order: the chain still follows the owners.
        CHECK(reg.swap_pointer(c, in_image(slot), reinterpret_cast<uintptr_t>(value(0)), value(3), &g_prev_c, &hc) ==
              ChangeStatus::Ok);
        CHECK(now() == value(3) && g_prev_c == value(0));
        CHECK(protection(s.base + 0x1000) == PAGE_READONLY);
        CHECK(reg.swap_pointer(a, in_image(slot), 0, value(1), &g_prev_a, &ha) == ChangeStatus::Ok);
        CHECK(reg.swap_pointer(b, in_image(slot), 0, value(2), &g_prev_b, &hb) == ChangeStatus::Ok);
        CHECK(now() == value(1) && g_prev_a == value(2) && g_prev_b == value(3) && g_prev_c == value(0));
        CHECK((reg.chain_at(slot) == std::vector<OwnerId>{a, b, c}));
        CHECK(reg.describe(b) == std::vector<std::string>{"pointer swap rva 0x1000"});
        uint64_t shipped = 0;
        CHECK(reg.read_original(slot, &shipped, sizeof(shipped)) && shipped == reinterpret_cast<uint64_t>(value(0)));

        // The middle link leaves: a's previous now holds c's value; b's keeps
        // its last value (a thread may still pass through b).
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);
        CHECK(now() == value(1) && g_prev_a == value(3) && g_prev_b == value(3));
        // The outermost link leaves: the slot holds c's value.
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok);
        CHECK(now() == value(3) && g_prev_c == value(0));
        // The innermost link leaves under a new outer one.
        CHECK(reg.swap_pointer(a, in_image(slot), 0, value(1), &g_prev_a, &ha) == ChangeStatus::Ok);
        CHECK(g_prev_a == value(3));
        CHECK(reg.remove(c, hc) == ChangeStatus::Ok);
        CHECK(now() == value(1) && g_prev_a == value(0));
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok);
        CHECK(now() == value(0) && protection(s.base + 0x1000) == PAGE_READONLY);
        CHECK(reg.chain_at(slot).empty());

        // `previous` is optional; a staged swap leaves the slot alone, but its
        // previous already holds the rest of the chain.
        CHECK(reg.swap_pointer(c, in_image(slot), 0, value(3), nullptr, &hc) == ChangeStatus::Ok);
        CHECK(reg.begin_group(a) == ChangeStatus::Ok);
        CHECK(reg.swap_pointer(a, in_image(slot), 0, value(1), &g_prev_a) == ChangeStatus::Ok);
        CHECK(now() == value(3) && g_prev_a == value(3));
        CHECK(reg.commit_group(a) == ChangeStatus::Ok);
        CHECK(now() == value(1));
        CHECK(reg.rollback(a) == 1 && reg.rollback(c) == 1 && now() == value(0));

        // The game set another pointer while nobody swapped it: that is the
        // original for the next chain.
        CHECK(VirtualProtect(s.base + 0x1000, 0x1000, PAGE_READWRITE, &old));
        *slot_ptr = reinterpret_cast<uint64_t>(value(2));
        CHECK(VirtualProtect(s.base + 0x1000, 0x1000, PAGE_READONLY, &old));
        CHECK(reg.swap_pointer(a, in_image(slot), reinterpret_cast<uintptr_t>(value(0)), value(1), &g_prev_a) ==
              ChangeStatus::BytesMismatch);
        CHECK(reg.swap_pointer(a, in_image(slot), reinterpret_cast<uintptr_t>(value(2)), value(1), &g_prev_a, &ha) ==
              ChangeStatus::Ok);
        CHECK(now() == value(1) && g_prev_a == value(2));
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok && now() == value(2));
    });

    run("changes: a bad pointer of the plugin fails its request and leaves the registry free", [] {
        // Touched under the lock, it was an access violation that left the lock held
        // (no destructor runs for a structured exception under /EHsc).
        Scratch s(0x2000);
        auto* const slot_ptr = reinterpret_cast<void**>(s.base + 0x200);
        *slot_ptr = value(0);
        const uintptr_t slot = s.at(0x200);
        ChangeRegistry reg(s.at(0), 0x2000);
        const OwnerId a = reg.add_owner("a");
        auto* const bad_cell = reinterpret_cast<void**>(0x10);
        const auto* const bad_bytes = reinterpret_cast<const uint8_t*>(0x10);
        void* previous = nullptr;
        ChangeId h = 0;
        CHECK(reg.swap_pointer(a, in_image(slot), 0, value(1), bad_cell, &h) == ChangeStatus::InvalidArgument);
        CHECK(reg.swap_pointer(a, in_image(slot), 0, value(1), &previous, reinterpret_cast<ChangeId*>(0x10)) ==
              ChangeStatus::InvalidArgument);
        ChangeTarget expecting = in_image(slot);
        expecting.expected = bad_bytes;
        expecting.expected_size = sizeof(void*);
        CHECK(reg.swap_pointer(a, expecting, 0, value(1), &previous, &h) == ChangeStatus::InvalidArgument);
        CHECK(reg.patch_bytes(a, in_image(s.at(0x100)), bad_bytes, 4, &h) == ChangeStatus::InvalidArgument);
        CHECK(reg.replace_import(a, GetModuleHandleW(nullptr), reinterpret_cast<const char*>(0x10), "x", value(1),
                                 &previous, &h) == ChangeStatus::InvalidArgument);
        CHECK(*slot_ptr == value(0) && previous == nullptr && h == 0);
        // Another thread still gets the registry.
        ChangeStatus other = ChangeStatus::NotFound;
        std::thread([&] { other = reg.swap_pointer(a, in_image(slot), 0, value(1), &previous, &h); }).join();
        CHECK(other == ChangeStatus::Ok && *slot_ptr == value(1) && previous == value(0));
        CHECK(reg.remove(a, h) == ChangeStatus::Ok && *slot_ptr == value(0));
    });

    run("pointer swap: refusals, conflicts, executable and outside memory", [] {
        Scratch s(0x2000);
        Scratch elsewhere(0x1000);  // e.g. a Direct3D 9 vtable
        void* const shipped_value = value(0);
        std::memcpy(s.base + 0x200, &shipped_value, sizeof(shipped_value));
        ChangeRegistry reg(s.at(0), 0x2000);
        std::vector<std::string> refusals;
        reg.set_refusal_sink([&](OwnerId, const std::string& m) { refusals.push_back(m); });
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        alignas(8) uint8_t cells[16] = {};
        CHECK(reg.swap_pointer(a, in_image(s.at(0x204)), 0, value(1), &g_prev_a) == ChangeStatus::UnsafeSite);
        CHECK(refusals.back() == "pointer swap rva 0x204: not 8-byte aligned, so not atomic");
        CHECK(reg.swap_pointer(a, in_image(s.at(0x200)), 0, value(1), reinterpret_cast<void**>(cells + 4)) ==
              ChangeStatus::InvalidArgument);  // an unaligned previous
        CHECK(reg.swap_pointer(a, in_image(s.at(0x1FFC)), 0, value(1), &g_prev_a) == ChangeStatus::InvalidArgument);
        CHECK(reg.swap_pointer(a, outside(s.at(0x200)), 0, value(1), &g_prev_a) == ChangeStatus::NotDeclared);
        CHECK(reg.swap_pointer(9, in_image(s.at(0x200)), 0, value(1), &g_prev_a) == ChangeStatus::InvalidArgument);
        CHECK(reg.swap_pointer(a, in_image(s.at(0x200)), reinterpret_cast<uintptr_t>(value(3)), value(1), &g_prev_a) ==
              ChangeStatus::BytesMismatch);
        CHECK(refusals.back().find("pointer swap rva 0x200: holds at 0x") == 0);

        // Executable read-only memory stays executable.
        DWORD old = 0;
        CHECK(VirtualProtect(s.base, 0x1000, PAGE_EXECUTE_READ, &old));
        ChangeId ha = 0;
        CHECK(reg.swap_pointer(a, in_image(s.at(0x200)), reinterpret_cast<uintptr_t>(value(0)), value(1), &g_prev_a,
                               &ha) == ChangeStatus::Ok);
        CHECK(*reinterpret_cast<void**>(s.base + 0x200) == value(1) && protection(s.base) == PAGE_EXECUTE_READ);
        CHECK(VirtualProtect(s.base, 0x1000, PAGE_EXECUTE_READWRITE, &old));
        // The slot is owned against other kinds and other addresses.
        const uint8_t two[2] = {0x90, 0x90};
        CHECK(reg.patch_bytes(b, in_image(s.at(0x206)), two, 2) == ChangeStatus::Conflict);
        CHECK(refusals.back() == "byte patch rva 0x206 (2 B) overlaps the pointer swap rva 0x200 (8 B) of 'a'; refused");
        CHECK(reg.patch_bytes(b, in_image(s.at(0x1FE)), two, 2) == ChangeStatus::Ok);
        CHECK(reg.swap_pointer(a, in_image(s.at(0x1F8)), 0, value(1), &g_prev_b) == ChangeStatus::Conflict);
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok && *reinterpret_cast<void**>(s.base + 0x200) == value(0));
        CHECK(reg.rollback(b) == 1);

        // A function pointer outside the image: callers pass on through previous.
        const uintptr_t entry = elsewhere.at(0x10);
        const Fn shipped = &shipped_fn;
        std::memcpy(elsewhere.base + 0x10, &shipped, sizeof(shipped));
        const auto call = [&](int x) {
            g_trace.clear();
            return (*reinterpret_cast<Fn*>(entry))(x);
        };
        ChangeId hb = 0;
        CHECK(reg.swap_pointer(b, outside(entry), reinterpret_cast<uintptr_t>(shipped),
                               reinterpret_cast<void*>(&swapped_b), &g_prev_b, &hb) == ChangeStatus::Ok);
        CHECK(reg.swap_pointer(a, outside(entry), 0, reinterpret_cast<void*>(&swapped_a), &g_prev_a, &ha) ==
              ChangeStatus::Ok);
        CHECK(call(1) == 104 && g_trace == "ab");
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);
        CHECK(call(1) == 102 && g_trace == "a");
        CHECK(reg.rollback(a) == 1 && call(1) == 2 && g_trace.empty());
    });

    run("write_memory: bytes across pages leave each page its own protection", [] {
        // .rdata ends, .data begins, .text after it: three pages of three kinds.
        auto* base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x3000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        CHECK(base != nullptr);
        if (base == nullptr) return;
        DWORD old = 0;
        CHECK(VirtualProtect(base, 0x1000, PAGE_READONLY, &old));
        CHECK(VirtualProtect(base + 0x2000, 0x1000, PAGE_EXECUTE_READ, &old));
        uint8_t bytes[0x1010];
        for (size_t i = 0; i < sizeof(bytes); ++i) bytes[i] = static_cast<uint8_t>(i * 7 + 1);
        // From 8 bytes before the end of the first page to 8 bytes into the third.
        CHECK(write_memory(base + 0xFF8, bytes, sizeof(bytes)));
        CHECK(std::memcmp(base + 0xFF8, bytes, sizeof(bytes)) == 0);
        CHECK(protection(base) == PAGE_READONLY);
        CHECK(protection(base + 0x1000) == PAGE_READWRITE);
        CHECK(protection(base + 0x2000) == PAGE_EXECUTE_READ);
        // The middle page is still writable, as the game's own stores need (skipped when it is not,
        // so the check above fails instead of the store ending the test).
        if (protection(base + 0x1000) == PAGE_READWRITE) {
            base[0x1800] = 0x5A;
            CHECK(base[0x1800] == 0x5A);
        }
        // Within one page, and an empty write, as before.
        const uint8_t one[4] = {1, 2, 3, 4};
        CHECK(write_memory(base + 0x2100, one, sizeof(one)) && std::memcmp(base + 0x2100, one, 4) == 0);
        CHECK(protection(base + 0x2000) == PAGE_EXECUTE_READ);
        CHECK(write_memory(base + 0x10, one, 0));
        // A page that cannot be unprotected (reserved, not committed) fails the write and restores the
        // pages before it.
        auto* half = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x2000, MEM_RESERVE, PAGE_NOACCESS));
        CHECK(half != nullptr && VirtualAlloc(half, 0x1000, MEM_COMMIT, PAGE_READONLY) == half);
        CHECK(!write_memory(half + 0xFFE, one, sizeof(one)));
        CHECK(protection(half) == PAGE_READONLY);
        VirtualFree(half, 0, MEM_RELEASE);
        VirtualFree(base, 0, MEM_RELEASE);
    });

    run("changes: a removal that cannot restore the memory keeps the change and its handle", [] {
        // A slot in a section view; the view is mapped again read-only at the
        // same address, so the removal's store fails.
        HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 0x1000, nullptr);
        CHECK(section != nullptr);
        auto* base = static_cast<uint8_t*>(MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, 0x1000));
        CHECK(base != nullptr);
        if (base == nullptr) return;
        void* const shipped_value = value(0);
        std::memcpy(base + 0x100, &shipped_value, sizeof(shipped_value));
        const uintptr_t slot = reinterpret_cast<uintptr_t>(base) + 0x100;
        const auto now = [&] { return *reinterpret_cast<void* const*>(slot); };
        ChangeRegistry reg(reinterpret_cast<uintptr_t>(base), 0x1000);
        std::vector<std::string> refusals;
        reg.set_refusal_sink([&](OwnerId, const std::string& m) { refusals.push_back(m); });
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        ChangeId ha = 0, hb = 0;
        CHECK(reg.swap_pointer(a, in_image(slot), reinterpret_cast<uintptr_t>(value(0)), value(1), &g_prev_a, &ha) ==
              ChangeStatus::Ok);
        CHECK(reg.swap_pointer(b, in_image(slot), 0, value(2), &g_prev_b, &hb) == ChangeStatus::Ok);
        const std::vector<OwnerId> both = reg.chain_at(slot);
        CHECK(both.size() == 2);
        void* const head = now();
        const auto remap = [&](DWORD access) {
            UnmapViewOfFile(base);
            return static_cast<uint8_t*>(MapViewOfFileEx(section, access, 0, 0, 0x1000, base)) == base;
        };
        CHECK(remap(FILE_MAP_READ));
        // Removing either link needs a store only for the head; b is the head when it was the last asked.
        const ChangeId head_id = head == value(2) ? hb : ha;
        const OwnerId head_owner = head == value(2) ? b : a;
        CHECK(reg.remove(head_owner, head_id) == ChangeStatus::Internal);
        CHECK(!refusals.empty() && refusals.back().ends_with(": cannot restore the game's memory; the change stays in place"));
        CHECK(now() == head && reg.chain_at(slot) == both);
        CHECK(reg.describe(head_owner).size() == 1);
        // Writable again: the same handle removes it.
        CHECK(remap(FILE_MAP_WRITE));
        CHECK(reg.remove(head_owner, head_id) == ChangeStatus::Ok);
        CHECK(reg.chain_at(slot).size() == 1 && now() != head);
        CHECK(reg.rollback(a) + reg.rollback(b) == 1 && now() == value(0) && reg.chain_at(slot).empty());
        UnmapViewOfFile(base);
        CloseHandle(section);
        g_prev_a = g_prev_b = nullptr;
    });

    run("pointer swap: a request whose slot cannot be written leaves previous as it was", [] {
        // A read-only view of a section: the slot reads, but no protection
        // change makes it writable, so enabling the swap fails.
        HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 0x1000, nullptr);
        CHECK(section != nullptr);
        auto* const writer = static_cast<uint8_t*>(MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, 0x1000));
        auto* const reader = static_cast<uint8_t*>(MapViewOfFile(section, FILE_MAP_READ, 0, 0, 0x1000));
        CHECK(writer != nullptr && reader != nullptr);
        void* const shipped_value = value(0);
        std::memcpy(writer + 0x100, &shipped_value, sizeof(shipped_value));
        const uintptr_t slot = reinterpret_cast<uintptr_t>(reader) + 0x100;
        ChangeRegistry reg(reinterpret_cast<uintptr_t>(reader), 0x1000);
        const OwnerId a = reg.add_owner("a");
        // The cell an earlier, removed swap of the plugin left pointing on: a
        // thread inside that value's code may still read it.
        g_prev_a = value(2);
        ChangeId ha = 7;
        CHECK(reg.swap_pointer(a, in_image(slot), reinterpret_cast<uintptr_t>(value(0)), value(1), &g_prev_a, &ha) ==
              ChangeStatus::Internal);
        CHECK(g_prev_a == value(2) && ha == 0);
        CHECK(*reinterpret_cast<void**>(slot) == value(0));
        CHECK(reg.chain_at(slot).empty());
        UnmapViewOfFile(reader);
        UnmapViewOfFile(writer);
        CloseHandle(section);
        g_prev_a = nullptr;
    });

    run("changes: a chained request whose code cannot be written leaves next as it was", [] {
        // As above for code: a read-only view, so enabling the change fails
        // after Anvil wrote the new link's next into the cell. The cell is the
        // next of a reused hook object, which a thread inside the removed
        // change's detour still reads (anvil#534). A call redirect stands for
        // every code site: Anvil writes them all itself (design §8.4).
        HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 0x1000, nullptr);
        CHECK(section != nullptr);
        auto* const writer = static_cast<uint8_t*>(MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, 0x1000));
        auto* const reader = static_cast<uint8_t*>(MapViewOfFile(section, FILE_MAP_READ, 0, 0, 0x1000));
        CHECK(writer != nullptr && reader != nullptr);
        if (writer == nullptr || reader == nullptr) return;
        std::memset(writer, 0xCC, 0x1000);
        // sub rsp,28h; call +0x200; add rsp,28h; ret
        const uint8_t caller[] = {0x48, 0x83, 0xEC, 0x28, 0xE8, 0, 0, 0, 0, 0x48, 0x83, 0xC4, 0x28, 0xC3};
        std::memcpy(writer + 0x10, caller, sizeof(caller));
        const int32_t rel = 0x200 - (0x14 + 5);
        std::memcpy(writer + 0x15, &rel, sizeof(rel));
        std::vector<uint8_t> shipped(reader, reader + 0x100);
        const auto at = [&](size_t offset) { return reinterpret_cast<uintptr_t>(reader) + offset; };
        ChangeRegistry reg(at(0), 0x1000);
        const OwnerId a = reg.add_owner("a");
        g_next_b = &detour_c;  // the removed change's chain
        ChangeId hb = 7;
        CHECK(reg.redirect_call(a, in_image(at(0x14)), at(0x200), reinterpret_cast<void*>(&detour_b), slot(g_next_b),
                                &hb) == ChangeStatus::Internal);
        CHECK(g_next_b == &detour_c && hb == 0);
        // An empty cell stays empty.
        g_next_b = nullptr;
        CHECK(reg.redirect_call(a, in_image(at(0x14)), at(0x200), reinterpret_cast<void*>(&detour_b), slot(g_next_b),
                                &hb) == ChangeStatus::Internal);
        CHECK(g_next_b == nullptr && hb == 0);
        CHECK(std::memcmp(reader, shipped.data(), shipped.size()) == 0);
        CHECK(reg.chain_at(at(0x14)).empty());
        UnmapViewOfFile(reader);
        UnmapViewOfFile(writer);
        CloseHandle(section);
        g_next_b = nullptr;
    });

    run("mid hooks: registers written in the callback are loaded on the way out", [] {
        Scratch s(0x1000);
        s.put(0x40, kSteps);
        s.put(0x80, kAddXmm1);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        const auto g = reinterpret_cast<FnD>(s.base + 0x80);
        ChangeRegistry reg(s.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a");
        CHECK(traced(f, 0) == 15);
        // At the function start: the argument is rcx; rsp points at the return address.
        ChangeId start = 0;
        CHECK(reg.mid_hook(a, in_image(s.at(0x40), {0x8D, 0x41, 0x01, 0x83, 0xC0, 0x02}), &set_rcx, reinterpret_cast<void*>(100),
                           &start) == ChangeStatus::Ok);
        CHECK(traced(f, 7) == 115 && g_trace == "m" && g_seen_rcx == 7);
        CHECK(g_seen_rsp % 16 == 8 && g_seen_return != 0);
        CHECK(reg.describe(a) == std::vector<std::string>{"mid hook rva 0x40"});
        // In the middle: the instructions after the site still run.
        Probe plus{'p', 0, 0, 1000};
        CHECK(reg.mid_hook(a, in_image(s.at(0x43)), &probe, &plus) == ChangeStatus::Conflict);  // inside 0x40's jump
        CHECK(reg.remove(a, start) == ChangeStatus::Ok);
        CHECK(reg.mid_hook(a, in_image(s.at(0x43), {0x83, 0xC0, 0x02, 0x83, 0xC0, 0x04}), &probe, &plus) == ChangeStatus::Ok);
        CHECK(traced(f, 0) == 1015 && g_trace == "p");
        // XMM registers: g(x) = x + xmm1.
        CHECK(reg.mid_hook(a, in_image(s.at(0x80), kAddXmm1), &set_xmm1, nullptr) == ChangeStatus::Ok);
        CHECK(g(2.0) == 42.0);
        CHECK(reg.mid_hook(a, in_image(s.at(0x80)), nullptr, nullptr) == ChangeStatus::InvalidArgument);
        CHECK(reg.rollback(a) == 2);
        CHECK(std::memcmp(s.base + 0x40, kSteps.data(), kSteps.size()) == 0 && traced(f, 0) == 15);
        CHECK(std::memcmp(s.base + 0x80, kAddXmm1.data(), kAddXmm1.size()) == 0);
    });

    run("mid hooks: chain order, any link removed, a rip change ends the chain once logged", [] {
        Scratch s(0x1000);
        s.put(0x40, kSteps);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        ChangeRegistry reg(s.at(0), 0x1000);
        std::vector<std::pair<OwnerId, std::string>> notices;
        reg.set_notice_sink([&](OwnerId o, const std::string& m) { notices.push_back({o, m}); });
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b"), c = reg.add_owner("c");
        Probe pa{'a'}, pb{'b'}, pc{'c'};
        ChangeId ha = 0, hb = 0, hc = 0;
        // Requested out of load order; one context for all of them.
        CHECK(reg.mid_hook(c, in_image(s.at(0x43)), &probe, &pc, &hc) == ChangeStatus::Ok);
        CHECK(reg.mid_hook(a, in_image(s.at(0x43)), &probe, &pa, &ha) == ChangeStatus::Ok);
        CHECK(reg.mid_hook(b, in_image(s.at(0x43)), &probe, &pb, &hb) == ChangeStatus::Ok);
        CHECK(traced(f, 0) == 15 && g_trace == "abc");
        CHECK((reg.chain_at(s.at(0x43)) == std::vector<OwnerId>{a, b, c}));
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);  // the middle one
        CHECK(traced(f, 0) == 15 && g_trace == "ac");
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok);  // the outermost one
        CHECK(traced(f, 0) == 15 && g_trace == "c");
        CHECK(reg.remove(a, ha) == ChangeStatus::NotFound);

        // a writes rip: past `add eax, 2` and `add eax, 4`, with rax = 50.
        Probe jump{'a', s.at(0x49), 50};
        CHECK(reg.mid_hook(a, in_image(s.at(0x43)), &probe, &jump, &ha) == ChangeStatus::Ok);
        CHECK(reg.mid_hook(b, in_image(s.at(0x43)), &probe, &pb, &hb) == ChangeStatus::Ok);
        CHECK(traced(f, 0) == 58 && g_trace == "a");  // b and c skipped
        CHECK(traced(f, 0) == 58 && g_trace == "a");
        CHECK(notices.size() == 1 && notices[0].first == a &&
              notices[0].second ==
                  "mid hook rva 0x43 changed rip to rva 0x49: the rest of the chain at this address is skipped "
                  "(reported once)");
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok);
        CHECK(traced(f, 0) == 15 && g_trace == "bc");

        // A group: staged mid hooks run only after the commit, all together.
        CHECK(reg.begin_group(a) == ChangeStatus::Ok);
        CHECK(reg.mid_hook(a, in_image(s.at(0x43)), &probe, &pa) == ChangeStatus::Ok);
        CHECK(reg.mid_hook(a, in_image(s.at(0x46)), &probe, &pa) == ChangeStatus::Conflict);  // inside the jump
        CHECK(reg.mid_hook(a, in_image(s.at(0x49)), &probe, &pa) == ChangeStatus::Ok);
        CHECK(traced(f, 0) == 15 && g_trace == "bc");
        CHECK(reg.commit_group(a) == ChangeStatus::Ok);
        CHECK(traced(f, 0) == 15 && g_trace == "abca");
        CHECK(reg.rollback(a) == 2 && reg.rollback(b) == 1 && reg.rollback(c) == 1);
        CHECK(std::memcmp(s.base + 0x40, kSteps.data(), kSteps.size()) == 0 && traced(f, 0) == 15);
        CHECK(reg.chain_at(s.at(0x43)).empty() && notices.size() == 1);
    });

    run("mid hooks run before the function-hook chain at the same address", [] {
        Scratch s(0x1000);
        s.put(0x40, kAddOne);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        ChangeRegistry reg(s.at(0), 0x1000);
        std::vector<std::string> notices;
        reg.set_notice_sink([&](OwnerId, const std::string& m) { notices.push_back(m); });
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        ChangeId ha = 0, hb = 0;
        // b is later in the load order, yet its mid hook runs before a's function hook.
        CHECK(reg.hook_function(a, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a), slot(g_next_a), &ha) ==
              ChangeStatus::Ok);
        CHECK(reg.mid_hook(b, in_image(s.at(0x40)), &set_rcx, reinterpret_cast<void*>(10), &hb) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 111 && g_trace == "ma" && g_seen_rcx == 1);  // (10 + 1) + 100
        CHECK((reg.chain_at(s.at(0x40)) == std::vector<OwnerId>{b, a}));
        CHECK(traced(g_next_a, 1) == 2 && g_trace.empty());  // a's next: the original, past the mid hook
        // A rip change skips the function hooks too.
        Probe skip{'s', s.at(0x4C), 7};
        ChangeId hs = 0;
        CHECK(reg.mid_hook(b, in_image(s.at(0x40)), &probe, &skip, &hs) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 7 && g_trace == "ms" && notices.size() == 1);
        CHECK(reg.remove(b, hs) == ChangeStatus::Ok);
        // Either part leaves on its own.
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 102 && g_trace == "a");
        CHECK(reg.mid_hook(b, in_image(s.at(0x40)), &set_rcx, reinterpret_cast<void*>(10), &hb) == ChangeStatus::Ok);
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 11 && g_trace == "m");
        // A block replacement and function hooks exclude each other at one address.
        CHECK(reg.hook_function(a, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a), slot(g_next_a), &ha) ==
              ChangeStatus::Ok);
        Probe block{'B'};
        CHECK(reg.replace_block(b, in_image(s.at(0x40)), 4, 0, &probe, &block) == ChangeStatus::UnsafeSite);
        CHECK(reg.replace_block(b, in_image(s.at(0x40)), 6, 0, &probe, &block) == ChangeStatus::Conflict);
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);
        CHECK(reg.rollback(a) == 1 && traced(f, 1) == 2);
        CHECK(std::memcmp(s.base + 0x40, kAddOne.data(), kAddOne.size()) == 0);
    });

    run("block replacement: the block never runs, the game resumes at its end or at resume", [] {
        Scratch s(0x1000);
        s.put(0x40, kSteps);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        ChangeRegistry reg(s.at(0), 0x1000);
        std::vector<std::string> refusals;
        reg.set_refusal_sink([&](OwnerId, const std::string& m) { refusals.push_back(m); });
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b"), c = reg.add_owner("c");
        const std::vector<uint8_t> block = {0x83, 0xC0, 0x02, 0x83, 0xC0, 0x04};  // add eax, 2; add eax, 4
        Probe pb{'B', 0, 0, 1000};
        ChangeId hb = 0;
        // Longer than a block replacement may take: refused with the reason (anvil#545 Y4).
        CHECK(reg.replace_block(b, in_image(s.at(0x43)), 4097, 0, &probe, &pb, &hb) == ChangeStatus::InvalidArgument);
        CHECK(!refusals.empty() && refusals.back() == "block replacement rva 0x43 (4097 B): longer than the 4096 bytes a "
                                                      "block replacement may take");
        const uint8_t nops[1] = {0x90};
        CHECK(reg.patch_bytes(b, in_image(s.at(0x43)), nops, 4097, &hb) == ChangeStatus::InvalidArgument);
        CHECK(refusals.back() == "byte patch rva 0x43 (4097 B): longer than the 4096 bytes a byte patch may take");
        CHECK(reg.describe(b).empty() && hb == 0);
        CHECK(reg.replace_block(b, in_image(s.at(0x43), block), 6, 0, &probe, &pb, &hb) == ChangeStatus::Ok);
        CHECK(traced(f, 0) == 1009 && g_trace == "B");  // 1 + 1000 + 8
        CHECK(reg.describe(b) == std::vector<std::string>{"block replacement rva 0x43 (6 B)"});
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);
        CHECK(traced(f, 0) == 15 && g_trace.empty());
        // resume: here the final `ret`, past `add eax, 8`.
        CHECK(reg.replace_block(b, in_image(s.at(0x43), block), 6, s.at(0x4C), &probe, &pb, &hb) == ChangeStatus::Ok);
        CHECK(traced(f, 0) == 1001 && g_trace == "B");

        // Mid hooks at the block's address run first, whatever the load order.
        Probe pc{'c'};
        ChangeId hc = 0;
        CHECK(reg.mid_hook(c, in_image(s.at(0x43)), &probe, &pc, &hc) == ChangeStatus::Ok);
        CHECK(traced(f, 0) == 1001 && g_trace == "cB");
        CHECK((reg.chain_at(s.at(0x43)) == std::vector<OwnerId>{c, b}));
        Probe jump{'j', s.at(0x49), 50};
        ChangeId hj = 0;
        CHECK(reg.mid_hook(a, in_image(s.at(0x43)), &probe, &jump, &hj) == ChangeStatus::Ok);
        CHECK(traced(f, 0) == 58 && g_trace == "j");  // the rest of the chain, the block included, skipped
        CHECK(reg.remove(a, hj) == ChangeStatus::Ok);

        // The owner holds the whole block.
        const uint8_t nop = 0x90;
        CHECK(reg.patch_bytes(a, in_image(s.at(0x47)), &nop, 1) == ChangeStatus::Conflict);
        CHECK(refusals.back() ==
              "byte patch rva 0x47 (1 B) overlaps the mid hook and block replacement rva 0x43 (6 B) of 'b', 'c'; "
              "refused");
        CHECK(reg.mid_hook(a, in_image(s.at(0x46)), &probe, &pc) == ChangeStatus::Conflict);
        CHECK(reg.hook_function(a, in_image(s.at(0x43)), reinterpret_cast<void*>(&detour_a), slot(g_next_a)) ==
              ChangeStatus::Conflict);
        CHECK(refusals.back() == "function hook rva 0x43: rva 0x43 already has a block replacement of 'b'; refused");
        CHECK(reg.replace_block(a, in_image(s.at(0x43)), 6, 0, &probe, &pb) == ChangeStatus::Conflict);
        CHECK(reg.replace_block(b, in_image(s.at(0x43)), 6, 0, &probe, &pb) == ChangeStatus::Conflict);  // also its owner
        CHECK(reg.replace_block(a, in_image(s.at(0x40)), 6, 0, &probe, &pb) == ChangeStatus::Conflict);
        // Blocks that cannot be replaced safely.
        CHECK(reg.replace_block(a, in_image(s.at(0x49)), 4, 0, &probe, &pb) == ChangeStatus::UnsafeSite);
        CHECK(reg.replace_block(a, in_image(s.at(0x40)), 5, 0, &probe, &pb) == ChangeStatus::UnsafeSite);
        CHECK(refusals.back() == "block replacement rva 0x40 (5 B): does not end on an instruction boundary");
        CHECK(reg.replace_block(a, in_image(s.at(0x40), {0x8D, 0x42}), 3, 0, &probe, &pb) == ChangeStatus::UnsafeSite);
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);
        CHECK(reg.replace_block(a, in_image(s.at(0x43), {0x83, 0xC1}), 6, 0, &probe, &pb) ==
              ChangeStatus::BytesMismatch);
        CHECK(reg.replace_block(a, in_image(s.at(0x43)), 6, s.at(0x45), &probe, &pb) == ChangeStatus::InvalidArgument);
        CHECK(refusals.back() == "block replacement rva 0x43 (6 B): resumes inside the block");
        CHECK(reg.replace_block(a, in_image(s.at(0x43)), 6, 0, nullptr, &pb) == ChangeStatus::InvalidArgument);

        // Without the block the original code runs again; the mid hook stays.
        CHECK(traced(f, 0) == 15 && g_trace == "c");
        CHECK(reg.replace_block(a, in_image(s.at(0x43), block), 6, 0, &probe, &pb) == ChangeStatus::Ok);  // free again
        CHECK(traced(f, 0) == 1009 && g_trace == "cB");
        CHECK(reg.rollback(a) == 1 && reg.rollback(c) == 1);
        CHECK(std::memcmp(s.base + 0x40, kSteps.data(), kSteps.size()) == 0 && traced(f, 0) == 15);
    });

    run("mid hooks at a redirected call run first and keep the call's return address", [] {
        Scratch s(0x1000);
        // int caller(int x) { return callee(x); }: sub rsp,28h; call 0x200; add rsp,28h; ret
        s.put(0x10, {0x48, 0x83, 0xEC, 0x28, 0xE8, 0, 0, 0, 0, 0x48, 0x83, 0xC4, 0x28, 0xC3});
        const int32_t rel = 0x200 - (0x14 + 5);
        std::memcpy(s.base + 0x15, &rel, 4);
        s.put(0x200, kAddOne);
        const auto caller = reinterpret_cast<Fn>(s.base + 0x10);
        const std::vector<uint8_t> shipped(s.base + 0x10, s.base + 0x1E);
        ChangeRegistry reg(s.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        ChangeId ha = 0, hb = 0;
        // The mid hook first, then the redirect joins it.
        CHECK(reg.mid_hook(a, in_image(s.at(0x14)), &set_rcx, reinterpret_cast<void*>(5), &ha) == ChangeStatus::Ok);
        CHECK(traced(caller, 1) == 6 && g_trace == "m");
        CHECK(reg.redirect_call(b, in_image(s.at(0x14)), s.at(0x200), reinterpret_cast<void*>(&detour_r),
                                slot(g_next_r), &hb) == ChangeStatus::Ok);
        g_return = nullptr;
        CHECK(traced(caller, 1) == 12 && g_trace == "mr" && g_return == s.base + 0x19);
        CHECK((reg.chain_at(s.at(0x14)) == std::vector<OwnerId>{a, b}));
        // Function hooks and block replacements at the call stay a conflict.
        CHECK(reg.hook_function(a, in_image(s.at(0x14)), reinterpret_cast<void*>(&detour_a), slot(g_next_a)) ==
              ChangeStatus::Conflict);
        Probe pb{'B'};
        CHECK(reg.replace_block(a, in_image(s.at(0x14)), 5, 0, &probe, &pb) == ChangeStatus::Conflict);
        // The mid hook leaves: the redirect writes its own call again.
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok);
        CHECK(s.base[0x14] == 0xE8 && traced(caller, 1) == 4 && g_trace == "r" && g_return == s.base + 0x19);
        // The mid hook comes back over the installed redirect.
        CHECK(reg.mid_hook(a, in_image(s.at(0x14)), &set_rcx, reinterpret_cast<void*>(5), &ha) == ChangeStatus::Ok);
        CHECK(traced(caller, 1) == 12 && g_trace == "mr");
        uint8_t original[5] = {};
        CHECK(reg.read_original(s.at(0x14), original, 5) && std::memcmp(original, shipped.data() + 4, 5) == 0);
        // The redirect leaves under the mid hook, then the mid hook.
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);
        CHECK(traced(caller, 1) == 6 && g_trace == "m");
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok);
        CHECK(std::memcmp(s.base + 0x10, shipped.data(), shipped.size()) == 0 && traced(caller, 1) == 2);
        // Redirect first, mid hook second, removed in that order.
        CHECK(reg.redirect_call(b, in_image(s.at(0x14)), 0, reinterpret_cast<void*>(&detour_r), slot(g_next_r), &hb) ==
              ChangeStatus::Ok);
        CHECK(reg.mid_hook(a, in_image(s.at(0x14)), &set_rcx, reinterpret_cast<void*>(5), &ha) == ChangeStatus::Ok);
        CHECK(traced(caller, 1) == 12 && g_trace == "mr");
        CHECK(reg.remove(b, hb) == ChangeStatus::Ok);
        CHECK(traced(caller, 1) == 6 && g_trace == "m");
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok);
        CHECK(std::memcmp(s.base + 0x10, shipped.data(), shipped.size()) == 0 && traced(caller, 1) == 2);
    });

    run("stolen bytes: the calls among them are reported, the last one apart", [] {
        const auto rule = [](const std::vector<uint8_t>& code) { return stolen_bytes(code.data(), code.size()); };
        const size_t none = StolenBytes::kNoCall;
        // lea ecx,[rcx+1]; call rel32
        StolenBytes r = rule({0x8D, 0x49, 0x01, 0xE8, 0, 0, 0, 0, 0x90});
        CHECK(r.problem == StolenBytes::Problem::None && r.length == 8 && r.last_call == 3 && r.earlier_call == none);
        // call [rax+90h] alone
        r = rule({0xFF, 0x90, 0x90, 0, 0, 0, 0x90});
        CHECK(r.length == 6 && r.last_call == 0 && r.earlier_call == none);
        // call [rax+38h]; mov rbx,rax: the call returns to +3, inside a 5-byte jump
        r = rule({0xFF, 0x50, 0x38, 0x48, 0x89, 0xC3, 0x90});
        CHECK(r.problem == StolenBytes::Problem::None && r.length == 6 && r.last_call == none && r.earlier_call == 0);
        // call rax; call rax; nop: the first is the earlier one
        r = rule({0xFF, 0xD0, 0xFF, 0xD0, 0x90, 0x90});
        CHECK(r.length == 5 && r.last_call == none && r.earlier_call == 0);
        // lea eax,[rcx+1]; nops: no call
        r = rule(kAddOne);
        CHECK(r.length == 5 && r.last_call == none && r.earlier_call == none);
    });

    run("call stub: a call that is the last stolen instruction returns into the game's code", [] {
        CallingGame game;
        Scratch& s = game.s;
        struct Form {
            const char* name;
            Fn f;
            size_t site, stolen;
            int result;  // of f(1) without a change
        };
        std::vector<Form> forms;
        const auto form = [&](const char* name, const std::vector<uint8_t>& before, const std::vector<uint8_t>& site,
                              int result, size_t rel32_at = 0, size_t rel32_to = 0) {
            Form added{name, nullptr, 0, site.size(), result};
            added.f = game.add(before, site, added.site, rel32_at, rel32_to);
            forms.push_back(added);
        };
        const std::vector<uint8_t> table = CallingGame::rax(game.table);
        form("call rel32", {}, {0xE8, 0, 0, 0, 0}, 2, 1, 0x800);
        form("lea; call rel32", {}, {0x8D, 0x49, 0x01, 0xE8, 0, 0, 0, 0}, 3, 4, 0x800);
        form("call [rax+90h]", table, {0xFF, 0x90, 0x90, 0, 0, 0}, 2);
        form("mov rdx,rax; call [rax+8]", table, {0x48, 0x89, 0xC2, 0xFF, 0x50, 0x08}, 2);
        form("mov rdx,rax; call rax", CallingGame::rax(reinterpret_cast<void*>(&call_spy)),
             {0x48, 0x89, 0xC2, 0xFF, 0xD0}, 2);
        form("call [rip+disp]", {}, {0xFF, 0x15, 0, 0, 0, 0}, 2, 2, 0x880);
        form("lea; call [rip+disp]", {}, {0x8D, 0x49, 0x01, 0xFF, 0x15, 0, 0, 0, 0}, 3, 5, 0x880);
        form("mov r9,rax; call [r9+60h]", table, {0x49, 0x89, 0xC1, 0x41, 0xFF, 0x51, 0x60}, 2);
        CHECK(game.registered());
        ChangeRegistry reg(s.at(0), 0x2000);
        const OwnerId a = reg.add_owner("a");
        // What the callee sees: its return address is the instruction after
        // the site, the system walks from there into this test, and what the
        // callee throws passes through the site's function.
        const auto as_shipped = [&](const Form& f) {
            g_call_throws = false;
            const int result = caught(f.f, 1);
            const CallSeen seen = g_call_seen;
            g_call_throws = true;
            const int thrown = caught(f.f, 1);
            g_call_throws = false;
            const void* const after = s.base + f.site + f.stolen;
            const bool ok = result == f.result && seen.return_address == after && seen.count >= 3 &&
                            seen.frames[1] == after && in_this_module(seen.frames[2]) && thrown == -(f.result - 1);
            if (!ok) {
                std::printf("  [%s] result %d, thrown %d, returns to %p (the site ends at %p), %zu frames: %p %p %p\n",
                            f.name, result, thrown, seen.return_address, after, seen.count, seen.frames[0],
                            seen.frames[1], seen.frames[2]);
            }
            return ok;
        };
        for (const Form& f : forms) {
            const std::vector<uint8_t> shipped(s.base + f.site, s.base + f.site + f.stolen);
            CHECK_CASE(as_shipped(f), f.name);
            // Under a mid hook the call is the same call.
            Probe pm{'m'};
            ChangeId h = 0;
            CHECK_CASE(reg.mid_hook(a, in_image(s.at(f.site)), &probe, &pm, &h) == ChangeStatus::Ok, f.name);
            CHECK_CASE(s.base[f.site] == 0xE9 && as_shipped(f), f.name);
            CHECK_CASE(caught(f.f, 1) == f.result && g_trace == "ms", f.name);
            CHECK_CASE(reg.remove(a, h) == ChangeStatus::Ok && as_shipped(f) &&
                              std::memcmp(s.base + f.site, shipped.data(), shipped.size()) == 0,
                          f.name);
        }
        // A function hook over a function that starts sub rsp,28h; call: the
        // callee returns into the function, under the detour's frame.
        const Form& first = forms[0];
        const size_t start = first.site - 4;
        ChangeId h = 0;
        CHECK(reg.hook_function(a, in_image(s.at(start)), reinterpret_cast<void*>(&detour_a), slot(g_next_a), &h) ==
              ChangeStatus::Ok);
        g_call_throws = false;
        CHECK(caught(first.f, 1) == 102 && g_trace == "as");
        CHECK(g_call_seen.return_address == s.base + first.site + 5 && g_call_seen.count >= 4 &&
              g_call_seen.frames[1] == s.base + first.site + 5 && in_this_module(g_call_seen.frames[2]));
        g_call_throws = true;
        CHECK(caught(first.f, 1) == -1);
        g_call_throws = false;
        CHECK(reg.remove(a, h) == ChangeStatus::Ok && as_shipped(first));
    });

    run("call stub: a call that is not the last stolen instruction, or goes through rsp, keeps its copy", [] {
        CallingGame game;
        Scratch& s = game.s;
        const std::vector<uint8_t> table = CallingGame::rax(game.table);
        // call [rax+8]; mov rdx,rax: the call's return address, +3, is inside the hook's jump.
        size_t early = 0;
        const Fn f_early = game.add(table, {0xFF, 0x50, 0x08, 0x48, 0x89, 0xC2}, early);
        // mov [rsp+30h],rax before; nop; call [rsp+30h]: the stub's push would move the operand.
        std::vector<uint8_t> before = CallingGame::rax(reinterpret_cast<void*>(&call_spy));
        before.insert(before.end(), {0x48, 0x89, 0x44, 0x24, 0x30});
        size_t through_rsp = 0;
        const Fn f_rsp = game.add(before, {0x90, 0xFF, 0x54, 0x24, 0x30}, through_rsp);
        CHECK(game.registered());
        ChangeRegistry reg(s.at(0), 0x2000);
        std::vector<std::string> notices;
        reg.set_notice_sink([&](OwnerId, const std::string& message) { notices.push_back(message); });
        const OwnerId a = reg.add_owner("a");
        g_call_throws = false;
        CHECK(caught(f_early, 1) == 2 && g_call_seen.return_address == s.base + early + 3);
        CHECK(caught(f_rsp, 1) == 2 && g_call_seen.return_address == s.base + through_rsp + 5);
        // A block replacement runs no copy of the block: nothing to say.
        Probe pb{'B', 0, 0, 0};
        ChangeId hb = 0;
        CHECK(reg.replace_block(a, in_image(s.at(early)), 6, 0, &probe, &pb, &hb) == ChangeStatus::Ok && notices.empty());
        CHECK(reg.remove(a, hb) == ChangeStatus::Ok);
        // A mid hook is made as before: the copy of the call runs in the
        // trampoline and returns there. The first one at the site says so.
        Probe pm{'m'};
        ChangeId h1 = 0, h2 = 0, h3 = 0;
        CHECK(reg.mid_hook(a, in_image(s.at(early)), &probe, &pm, &h1) == ChangeStatus::Ok);
        CHECK(notices.size() == 1 && notices[0].find("mid hook") == 0 &&
              notices[0].find("the call at +0x0 runs from Anvil's copy") != std::string::npos);
        CHECK(reg.mid_hook(a, in_image(s.at(early)), &probe, &pm, &h2) == ChangeStatus::Ok && notices.size() == 1);
        CHECK(caught(f_early, 1) == 2 && g_trace == "mms");
        // The callee and the trampoline it returns into: the walk ends there.
        const auto* returned = static_cast<const uint8_t*>(g_call_seen.return_address);
        CHECK(returned != nullptr && (returned < s.base || returned >= s.base + s.size));
        CHECK(g_call_seen.count == 2 && g_call_seen.frames[1] == returned);
        CHECK(reg.mid_hook(a, in_image(s.at(through_rsp)), &probe, &pm, &h3) == ChangeStatus::Ok);
        CHECK(notices.size() == 2 && notices[1].find("the call at +0x1 runs from Anvil's copy") != std::string::npos);
        CHECK(caught(f_rsp, 1) == 2 && g_trace == "ms");
        returned = static_cast<const uint8_t*>(g_call_seen.return_address);
        CHECK(returned != nullptr && (returned < s.base || returned >= s.base + s.size));
        CHECK(g_call_seen.count == 2 && g_call_seen.frames[1] == returned);
        CHECK(reg.rollback(a) == 3 && caught(f_early, 1) == 2 && caught(f_rsp, 1) == 2);
        CHECK(g_call_seen.return_address == s.base + through_rsp + 5);
    });

    run("mid_hook_at outside the image, raw pointers into it refused", [] {
        Scratch image(0x1000);
        Scratch elsewhere(0x1000);
        image.put(0x40, kSteps);
        elsewhere.put(0x40, kSteps);
        const auto g = reinterpret_cast<Fn>(elsewhere.base + 0x40);
        ChangeRegistry reg(image.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        Probe pa{'a', 0, 0, 100}, pb{'b'};
        CHECK(reg.mid_hook(a, outside(image.at(0x43)), &probe, &pa) == ChangeStatus::NotDeclared);
        CHECK(reg.mid_hook(a, in_image(elsewhere.at(0x43)), &probe, &pa) == ChangeStatus::InvalidArgument);
        CHECK(reg.mid_hook(a, outside(elsewhere.at(0x43), {0x83, 0xC0, 0x03}), &probe, &pa) ==
              ChangeStatus::BytesMismatch);
        CHECK(reg.mid_hook(b, outside(elsewhere.at(0x43), {0x83, 0xC0, 0x02}), &probe, &pb) == ChangeStatus::Ok);
        CHECK(reg.mid_hook(a, outside(elsewhere.at(0x43)), &probe, &pa) == ChangeStatus::Ok);
        CHECK(traced(g, 0) == 115 && g_trace == "ab");
        CHECK(reg.rollback(a) == 1 && reg.rollback(b) == 1 && traced(g, 0) == 15);
        CHECK(std::memcmp(elsewhere.base + 0x40, kSteps.data(), kSteps.size()) == 0);
    });

    run("suspend: a middle link is skipped and comes back in place; idempotent", [] {
        Scratch s(0x1000);
        s.put(0x40, kAddOne);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        ChangeRegistry reg(s.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b"), c = reg.add_owner("c");
        for (const auto& [owner, detour, next] : {std::tuple{a, &detour_a, &g_next_a}, std::tuple{b, &detour_b, &g_next_b},
                                                   std::tuple{c, &detour_c, &g_next_c}}) {
            CHECK(reg.hook_function(owner, in_image(s.at(0x40)), reinterpret_cast<void*>(detour), slot(*next)) ==
                  ChangeStatus::Ok);
        }
        CHECK(traced(f, 1) == 124 && g_trace == "abc");
        bool changed = false;
        CHECK(reg.suspend(b, &changed) == ChangeStatus::Ok && changed && reg.suspended(b));
        CHECK(traced(f, 1) == 112 && g_trace == "ac");
        CHECK(traced(g_next_b, 1) == 12 && g_trace == "c");  // a thread still inside b passes on
        CHECK(reg.count(b) == 0 && reg.suspended_count(b) == 1 && reg.describe(b).empty());
        CHECK((reg.chain_at(s.at(0x40)) == std::vector<OwnerId>{a, c}));
        CHECK(reg.suspend(b, &changed) == ChangeStatus::Ok && !changed);
        CHECK(traced(f, 1) == 112 && g_trace == "ac");
        // Every link suspended: the original bytes are back.
        CHECK(reg.suspend(a) == ChangeStatus::Ok && reg.suspend(c) == ChangeStatus::Ok);
        CHECK(std::memcmp(s.base + 0x40, kAddOne.data(), kAddOne.size()) == 0 && traced(f, 1) == 2);
        CHECK(reg.resume(b, &changed) == ChangeStatus::Ok && changed && !reg.suspended(b));
        CHECK(traced(f, 1) == 4 && g_trace == "b");
        CHECK(reg.resume(a) == ChangeStatus::Ok && reg.resume(c) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 124 && g_trace == "abc");
        CHECK(reg.resume(b, &changed) == ChangeStatus::Ok && !changed);
        CHECK(reg.count(b) == 1 && reg.suspended_count(b) == 0);
        CHECK(reg.suspend(9) == ChangeStatus::InvalidArgument && !reg.suspended(9));
        CHECK(reg.rollback(a) == 1 && reg.rollback(b) == 1 && reg.rollback(c) == 1 && traced(f, 1) == 2);
    });

    run("suspend: a shared byte patch stays while another owner keeps it; the bytes stay reserved", [] {
        Scratch s(0x1000);
        ChangeRegistry reg(s.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b"), c = reg.add_owner("c");
        const uint8_t patch[4] = {1, 2, 3, 4};
        const uint8_t cc[4] = {0xCC, 0xCC, 0xCC, 0xCC};
        CHECK(reg.patch_bytes(a, in_image(s.at(0x100)), patch, 4) == ChangeStatus::Ok);
        CHECK(reg.patch_bytes(b, in_image(s.at(0x100)), patch, 4) == ChangeStatus::Ok);
        CHECK(reg.suspend(a) == ChangeStatus::Ok);
        CHECK(std::memcmp(s.base + 0x100, patch, 4) == 0);  // b still has it
        CHECK((reg.chain_at(s.at(0x100)) == std::vector<OwnerId>{b}));
        CHECK(reg.suspend(b) == ChangeStatus::Ok);
        CHECK(std::memcmp(s.base + 0x100, cc, 4) == 0);  // nobody acting: reverted
        CHECK(reg.chain_at(s.at(0x100)).empty());
        uint8_t shipped[4] = {};
        CHECK(reg.read_original(s.at(0x100), shipped, 4) && std::memcmp(shipped, cc, 4) == 0);
        // Suspended changes keep their bytes: other bytes there conflict, the same ones share.
        const uint8_t other[4] = {1, 2, 3, 5};
        CHECK(reg.patch_bytes(c, in_image(s.at(0x100)), other, 4) == ChangeStatus::Conflict);
        CHECK(reg.patch_bytes(c, in_image(s.at(0x102)), patch, 2) == ChangeStatus::Conflict);
        ChangeId hc = 0;
        CHECK(reg.patch_bytes(c, in_image(s.at(0x100)), patch, 4, &hc) == ChangeStatus::Ok);
        CHECK(std::memcmp(s.base + 0x100, patch, 4) == 0);
        CHECK(reg.remove(c, hc) == ChangeStatus::Ok && std::memcmp(s.base + 0x100, cc, 4) == 0);
        CHECK(reg.resume(a) == ChangeStatus::Ok && std::memcmp(s.base + 0x100, patch, 4) == 0);
        CHECK(reg.resume(b) == ChangeStatus::Ok && reg.rollback(a) == 1);
        CHECK(std::memcmp(s.base + 0x100, patch, 4) == 0);
        CHECK(reg.rollback(b) == 1 && std::memcmp(s.base + 0x100, cc, 4) == 0);
    });

    run("suspend: a pointer swap in a chain leaves the slot to the others", [] {
        Scratch s(0x2000);
        uint64_t* const slot_ptr = reinterpret_cast<uint64_t*>(s.base + 0x1000);
        *slot_ptr = reinterpret_cast<uint64_t>(value(0));
        DWORD old = 0;
        CHECK(VirtualProtect(s.base + 0x1000, 0x1000, PAGE_READONLY, &old));
        const uintptr_t slot = s.at(0x1000);
        const auto now = [&] { return reinterpret_cast<void*>(*slot_ptr); };
        ChangeRegistry reg(s.at(0), 0x2000);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b"), c = reg.add_owner("c");
        CHECK(reg.swap_pointer(a, in_image(slot), 0, value(1), &g_prev_a) == ChangeStatus::Ok);
        CHECK(reg.swap_pointer(b, in_image(slot), 0, value(2), &g_prev_b) == ChangeStatus::Ok);
        CHECK(reg.swap_pointer(c, in_image(slot), 0, value(3), &g_prev_c) == ChangeStatus::Ok);
        CHECK(reg.suspend(b) == ChangeStatus::Ok);
        CHECK(now() == value(1) && g_prev_a == value(3) && g_prev_b == value(3) && g_prev_c == value(0));
        CHECK(reg.suspend(a) == ChangeStatus::Ok);
        CHECK(now() == value(3) && g_prev_a == value(3));
        CHECK(reg.suspend(c) == ChangeStatus::Ok);
        CHECK(now() == value(0) && g_prev_a == value(0) && g_prev_b == value(0));
        CHECK(protection(s.base + 0x1000) == PAGE_READONLY);
        CHECK(reg.resume(b) == ChangeStatus::Ok);
        CHECK(now() == value(2) && g_prev_b == value(0) && g_prev_a == value(2));
        CHECK(reg.resume(a) == ChangeStatus::Ok && reg.resume(c) == ChangeStatus::Ok);
        CHECK(now() == value(1) && g_prev_a == value(2) && g_prev_b == value(3) && g_prev_c == value(0));
        CHECK(reg.rollback(a) == 1 && reg.rollback(b) == 1 && reg.rollback(c) == 1 && now() == value(0));
    });

    run("suspend: a hook stays out when its bytes changed while it was out", [] {
        Scratch s(0x1000);
        s.put(0x40, kAddOne);
        s.put(0x80, kAddOne);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        const auto g = reinterpret_cast<Fn>(s.base + 0x80);
        ChangeRegistry reg(s.at(0), 0x1000);
        std::vector<std::string> refusals;
        reg.set_refusal_sink([&](OwnerId, const std::string& message) { refusals.push_back(message); });
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        CHECK(reg.hook_function(a, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a), slot(g_next_a)) ==
              ChangeStatus::Ok);
        CHECK(reg.hook_function(a, in_image(s.at(0x80)), reinterpret_cast<void*>(&detour_b), slot(g_next_b)) ==
              ChangeStatus::Ok);
        CHECK(reg.suspend(a) == ChangeStatus::Ok);
        // Something outside Anvil rewrites the first function while its hook
        // is out: lea eax, [rcx+5]. The trampoline still holds [rcx+1].
        s.put(0x40, {0x8D, 0x41, 0x05});
        CHECK(reg.resume(a) == ChangeStatus::Internal);
        CHECK(traced(f, 1) == 6 && g_trace.empty());  // the new bytes run, and no jump went over them
        CHECK(traced(g, 1) == 4 && g_trace == "b");   // the owner's other site is back
        CHECK(refusals.size() == 1 &&
              refusals[0].find("the bytes there are no longer the ones the hook was made for; not resumed there") !=
                  std::string::npos);
        // Another plugin's hook there is refused for the same reason.
        CHECK(reg.hook_function(b, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_d), slot(g_next_d)) ==
              ChangeStatus::Internal);
        CHECK(traced(f, 1) == 6 && g_trace.empty() && refusals.size() == 2 &&
              refusals[1].find("no longer the ones the hook was made for; none enabled") != std::string::npos);
        // With the bytes back the site takes a hook again; the link that
        // stayed out keeps its place and is passed by.
        s.put(0x40, kAddOne);
        CHECK(reg.hook_function(b, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_d), slot(g_next_d)) ==
              ChangeStatus::Ok);
        CHECK(traced(f, 1) == 6 && g_trace == "d");
        CHECK(reg.rollback(b) == 1 && reg.rollback(a) == 2 && traced(f, 1) == 2 && traced(g, 1) == 2);
    });

    run("pointer swap: a previous cell the plugin freed is left alone by later requests", [] {
        Scratch s(0x2000);
        uint64_t* const slot_ptr = reinterpret_cast<uint64_t*>(s.base + 0x1000);
        *slot_ptr = reinterpret_cast<uint64_t>(value(0));
        const uintptr_t slot = s.at(0x1000);
        const auto now = [&] { return reinterpret_cast<void*>(*slot_ptr); };
        // The first plugin keeps its `previous` in memory it gives back later.
        auto* const cell = static_cast<void**>(VirtualAlloc(nullptr, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        CHECK(cell != nullptr);
        ChangeRegistry reg(s.at(0), 0x2000);
        std::vector<std::string> refusals;
        reg.set_refusal_sink([&](OwnerId, const std::string& message) { refusals.push_back(message); });
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        CHECK(reg.swap_pointer(a, in_image(slot), 0, value(1), cell) == ChangeStatus::Ok);
        CHECK(now() == value(1) && *cell == value(0));
        VirtualFree(cell, 0, MEM_RELEASE);
        // b's swap sits further in, so a's `previous` would be pointed at it.
        g_prev_b = nullptr;
        CHECK(reg.swap_pointer(b, in_image(slot), 0, value(2), &g_prev_b) == ChangeStatus::Ok);
        CHECK(now() == value(1) && g_prev_b == value(0));
        CHECK(refusals.size() == 1 &&
              refusals[0].find("its previous cell cannot be written any more") != std::string::npos);
        CHECK(reg.rollback(b) == 1 && reg.rollback(a) == 1 && now() == value(0));
        g_prev_b = nullptr;
    });

    run("suspend: every kind of one owner leaves the game, a suspended block keeps its range", [] {
        Scratch s(0x2000);
        s.put(0x40, kSteps);
        s.put(0x80, kAddOne);
        // int caller(int x) { return callee(x); }: sub rsp,28h; call 0x200; add rsp,28h; ret
        s.put(0x10, {0x48, 0x83, 0xEC, 0x28, 0xE8, 0, 0, 0, 0, 0x48, 0x83, 0xC4, 0x28, 0xC3});
        const int32_t rel = 0x200 - (0x14 + 5);
        std::memcpy(s.base + 0x15, &rel, 4);
        s.put(0x200, kAddOne);
        void* const shipped_value = value(0);
        std::memcpy(s.base + 0x1000, &shipped_value, sizeof(shipped_value));
        const std::vector<uint8_t> shipped(s.base, s.base + 0x2000);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        const auto g = reinterpret_cast<Fn>(s.base + 0x80);
        const auto caller = reinterpret_cast<Fn>(s.base + 0x10);
        ChangeRegistry reg(s.at(0), 0x2000);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        Probe block{'B', 0, 0, 1000}, mid{'m'};
        const uint8_t patch[2] = {0x90, 0x90};
        CHECK(reg.replace_block(b, in_image(s.at(0x43)), 6, 0, &probe, &block) == ChangeStatus::Ok);
        CHECK(reg.mid_hook(b, in_image(s.at(0x43)), &probe, &mid) == ChangeStatus::Ok);
        CHECK(reg.hook_function(b, in_image(s.at(0x80)), reinterpret_cast<void*>(&detour_b), slot(g_next_b)) ==
              ChangeStatus::Ok);
        CHECK(reg.redirect_call(b, in_image(s.at(0x14)), 0, reinterpret_cast<void*>(&detour_c), slot(g_next_c)) ==
              ChangeStatus::Ok);
        CHECK(reg.patch_bytes(b, in_image(s.at(0x300)), patch, 2) == ChangeStatus::Ok);
        CHECK(reg.swap_pointer(b, in_image(s.at(0x1000)), 0, value(1), &g_prev_b) == ChangeStatus::Ok);
        CHECK(traced(f, 0) == 1009 && g_trace == "mB");
        CHECK(traced(g, 1) == 4 && traced(caller, 1) == 12);
        CHECK(reg.count(b) == 6);

        CHECK(reg.suspend(b) == ChangeStatus::Ok);
        CHECK(reg.count(b) == 0 && reg.suspended_count(b) == 6);
        CHECK(std::memcmp(s.base, shipped.data(), shipped.size()) == 0);  // the game as shipped
        CHECK(traced(f, 0) == 15 && g_trace.empty() && traced(g, 1) == 2 && traced(caller, 1) == 2);
        // The suspended block still owns its range, its site too.
        CHECK(reg.patch_bytes(a, in_image(s.at(0x47)), patch, 1) == ChangeStatus::Conflict);
        CHECK(reg.hook_function(a, in_image(s.at(0x43)), reinterpret_cast<void*>(&detour_a), slot(g_next_a)) ==
              ChangeStatus::Conflict);
        CHECK(reg.swap_pointer(a, in_image(s.at(0x1000)), 0, value(2), &g_prev_a) == ChangeStatus::Ok);  // chains
        // Changes requested while suspended are enabled suspended.
        ChangeId later = 0;
        CHECK(reg.patch_bytes(b, in_image(s.at(0x400)), patch, 2, &later) == ChangeStatus::Ok);
        CHECK(s.base[0x400] == 0xCC && reg.suspended_count(b) == 7);
        CHECK(reg.remove(b, later) == ChangeStatus::Ok && reg.suspended_count(b) == 6);

        CHECK(reg.resume(b) == ChangeStatus::Ok && reg.count(b) == 6);
        CHECK(traced(f, 0) == 1009 && g_trace == "mB");
        CHECK(traced(g, 1) == 4 && traced(caller, 1) == 12 && s.base[0x300] == 0x90);
        CHECK(*reinterpret_cast<void**>(s.base + 0x1000) == value(2) && g_prev_a == value(1) && g_prev_b == value(0));
        // Rolling back counts the enabled changes, suspended or not.
        CHECK(reg.suspend(b) == ChangeStatus::Ok && reg.rollback(b) == 6 && reg.rollback(a) == 1);
        CHECK(std::memcmp(s.base, shipped.data(), shipped.size()) == 0);
    });

    run("suspend: threads call a hook that was off and on while its neighbours and the hook itself toggle", [] {
        // f on one code page, four neighbours on another: toggling a
        // neighbour never touches f's bytes. SafetyHook hands out trampolines
        // back to back, so with neighbours created before and after f's, one of
        // them starts on the page where f's trampoline starts.
        Scratch s(0x3000);
        s.put(0x40, kAddOneLong);
        for (size_t i = 0; i < 4; ++i) s.put(0x1040 + i * 0x40, kAddOneLong);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        ChangeRegistry reg(s.at(0), 0x3000);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        Fn next_neighbour[4] = {};
        const auto hook_neighbour = [&](size_t i) {
            return reg.hook_function(b, in_image(s.at(0x1040 + i * 0x40), kAddOneLong), reinterpret_cast<void*>(&detour_b),
                                     slot(next_neighbour[i]));
        };
        CHECK(hook_neighbour(0) == ChangeStatus::Ok && hook_neighbour(1) == ChangeStatus::Ok);
        CHECK(reg.hook_function(a, in_image(s.at(0x40), kAddOneLong), reinterpret_cast<void*>(&detour_f),
                                slot(g_next_f)) == ChangeStatus::Ok);
        CHECK(hook_neighbour(2) == ChangeStatus::Ok && hook_neighbour(3) == ChangeStatus::Ok);
        const auto page = [](uintptr_t address) { return address & ~static_cast<uintptr_t>(0xFFF); };
        bool shared = false;
        for (const Fn next : next_neighbour) shared = shared || page(stub_target(next)) == page(stub_target(g_next_f));
        CHECK(shared);

        // Off and on once, as a gameplay suspension and its resume do.
        CHECK(reg.suspend(a) == ChangeStatus::Ok && reg.resume(a) == ChangeStatus::Ok);
        g_calls_f.store(0);
        {
            // f stays hooked while the neighbours toggle: every call runs the
            // chain exactly once. A thread on its way through f's trampoline
            // must not be sent back to f's start (the chain twice).
            Callers callers(f, 2);
            for (int i = 0; i < 500; ++i) {
                CHECK(reg.suspend(b) == ChangeStatus::Ok && reg.resume(b) == ChangeStatus::Ok);
            }
            callers.join();
            CHECK(callers.hooked.load() > 0 && callers.plain.load() == 0 && callers.other.load() == 0);
            CHECK(g_calls_f.load() == callers.hooked.load());
        }
        g_calls_f.store(0);
        {
            // f's own hook toggles under its callers: each call runs the
            // chain once or not at all.
            Callers callers(f, 2);
            for (int i = 0; i < 500; ++i) {
                CHECK(reg.suspend(a) == ChangeStatus::Ok && reg.resume(a) == ChangeStatus::Ok);
                CHECK(reg.suspend(b) == ChangeStatus::Ok && reg.resume(b) == ChangeStatus::Ok);
            }
            callers.join();
            CHECK(callers.hooked.load() > 0 && callers.other.load() == 0);
            CHECK(g_calls_f.load() == callers.hooked.load());
        }
        CHECK(reg.rollback(a) == 1 && reg.rollback(b) == 4);
        CHECK(std::memcmp(s.base + 0x40, kAddOneLong.data(), kAddOneLong.size()) == 0 && f(1) == 2);
        g_next_f = nullptr;
    });

    run("transaction: threads stand inside the bytes of hooks that toggle on their code page", [] {
        // f and four neighbours on one code page, each starting with five
        // one-byte instructions under the hook's jump, so a calling thread is
        // often inside them when a request stops it. Once with the system's
        // walk of the threads and once, for a few rounds, with the snapshot,
        // which lists the threads of every process and takes that long.
        for (const bool system_walk : {true, false}) {
            Scratch s(0x2000);
            s.put(0x40, kNopsAddOne);
            for (size_t i = 0; i < 4; ++i) s.put(0x80 + i * 0x40, kNopsAddOne);
            const auto f = reinterpret_cast<Fn>(s.base + 0x40);
            ChangeRegistry reg(s.at(0), 0x2000);
            reg.walk_threads(system_walk);
            const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
            Fn next_neighbour[4] = {};
            CHECK(reg.hook_function(a, in_image(s.at(0x40), kNopsAddOne), reinterpret_cast<void*>(&detour_f),
                                    slot(g_next_f)) == ChangeStatus::Ok);
            for (size_t i = 0; i < 4; ++i) {
                CHECK(reg.hook_function(b, in_image(s.at(0x80 + i * 0x40), kNopsAddOne),
                                        reinterpret_cast<void*>(&detour_b), slot(next_neighbour[i])) == ChangeStatus::Ok);
            }
            const int rounds = system_walk ? 500 : 10;
            g_calls_f.store(0);
            {
                // f stays hooked while its neighbours toggle: every call runs
                // the chain exactly once, none passes it by.
                Callers callers(f, 2);
                for (int i = 0; i < rounds; ++i) {
                    CHECK(reg.suspend(b) == ChangeStatus::Ok && reg.resume(b) == ChangeStatus::Ok);
                }
                callers.join();
                CHECK(callers.hooked.load() > 0 && callers.plain.load() == 0 && callers.other.load() == 0);
                CHECK(g_calls_f.load() == callers.hooked.load());
            }
            g_calls_f.store(0);
            {
                // f's own hook toggles: a thread inside its first bytes goes
                // on in the trampoline, so each call runs the chain once or
                // not at all, and none lands inside the jump.
                Callers callers(f, 2);
                for (int i = 0; i < rounds; ++i) {
                    CHECK(reg.suspend(a) == ChangeStatus::Ok && reg.resume(a) == ChangeStatus::Ok);
                }
                callers.join();
                CHECK(callers.hooked.load() > 0 && callers.other.load() == 0);
                CHECK(g_calls_f.load() == callers.hooked.load());
            }
            CHECK(reg.rollback(a) == 1 && reg.rollback(b) == 4);
            CHECK(std::memcmp(s.base + 0x40, kNopsAddOne.data(), kNopsAddOne.size()) == 0 && f(1) == 2);
            g_next_f = nullptr;
        }
    });

    run("transaction: a thread inside the stolen bytes goes on in the trampoline when the jump goes in", [] {
        Scratch s(0x1000);
        s.put(0x40, kNopsAddOne);
        ChangeRegistry reg(s.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a");
        Parked parked;
        // Past the second of the five stolen instructions.
        CHECK(parked.stand_at(s.at(0x42)));
        ChangeId h = 0;
        CHECK(reg.hook_function(a, in_image(s.at(0x40), kNopsAddOne), reinterpret_cast<void*>(&detour_f), slot(g_next_f),
                                &h) == ChangeStatus::Ok);
        const uintptr_t trampoline = stub_target(g_next_f);
        CHECK(std::memcmp(reinterpret_cast<const void*>(trampoline), kNopsAddOne.data(), 5) == 0);
        CHECK(parked.stands_at() == trampoline + 2);
        // At their first byte a thread stays where it is: it runs what is
        // there when it goes on, the jump or the game's instruction.
        CHECK(parked.stand_at(s.at(0x40)));
        CHECK(reg.suspend(a) == ChangeStatus::Ok && parked.stands_at() == s.at(0x40));
        CHECK(reg.resume(a) == ChangeStatus::Ok && parked.stands_at() == s.at(0x40));
        // The jump comes out: nobody moves. A thread in the trampoline ends
        // its way there, and the bytes come back under one that stands in them.
        CHECK(parked.stand_at(trampoline + 3));
        CHECK(reg.suspend(a) == ChangeStatus::Ok && parked.stands_at() == trampoline + 3);
        CHECK(reg.resume(a) == ChangeStatus::Ok && parked.stand_at(s.at(0x44)));
        CHECK(reg.remove(a, h) == ChangeStatus::Ok && parked.stands_at() == s.at(0x44));
        CHECK(std::memcmp(s.base + 0x40, kNopsAddOne.data(), kNopsAddOne.size()) == 0);
        g_next_f = nullptr;
    });

    run("transaction: a byte patch waits for a thread inside its bytes and fails while it stays", [] {
        Scratch s(0x1000);
        s.put(0x40, kSteps);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        ChangeRegistry reg(s.at(0), 0x1000);
        std::vector<std::string> refusals;
        reg.set_refusal_sink([&](OwnerId, const std::string& m) { refusals.push_back(m); });
        const OwnerId a = reg.add_owner("a");
        // add eax, 2; add eax, 4 become add eax, 6; nop: other instructions
        // from the second byte on.
        const std::vector<uint8_t> patch = {0x05, 0x06, 0x00, 0x00, 0x00, 0x90};
        Parked parked;
        // The thread stands at the second of the two instructions and never
        // leaves, so the request gives up and writes nothing.
        CHECK(parked.stand_at(s.at(0x46)));
        ChangeId h = 7;
        CHECK(reg.patch_bytes(a, in_image(s.at(0x43)), patch.data(), patch.size(), &h) == ChangeStatus::Internal);
        CHECK(h == 0 && reg.count(a) == 0);
        CHECK(!refusals.empty() &&
              refusals.back().ends_with(": a thread of the game stays inside the bytes; none enabled"));
        CHECK(std::memcmp(s.base + 0x40, kSteps.data(), kSteps.size()) == 0);
        // At the first byte it is not in the way: it runs the new bytes whole.
        CHECK(parked.stand_at(s.at(0x43)));
        CHECK(reg.patch_bytes(a, in_image(s.at(0x43)), patch.data(), patch.size(), &h) == ChangeStatus::Ok);
        CHECK(std::memcmp(s.base + 0x43, patch.data(), patch.size()) == 0 && f(0) == 15);
        // Taking the patch out waits the same way, and the change stays.
        CHECK(parked.stand_at(s.at(0x48)));
        CHECK(reg.remove(a, h) == ChangeStatus::Internal && reg.count(a) == 1);
        CHECK(refusals.back().ends_with(": a thread of the game stays inside the bytes; the change stays in place"));
        CHECK(std::memcmp(s.base + 0x43, patch.data(), patch.size()) == 0);
        // Past its last byte the thread is out of it.
        CHECK(parked.stand_at(s.at(0x49)));
        CHECK(reg.remove(a, h) == ChangeStatus::Ok && reg.count(a) == 0);
        CHECK(std::memcmp(s.base + 0x40, kSteps.data(), kSteps.size()) == 0 && f(0) == 15);
    });

    run("transaction: a patch a rollback could not take out gives way to the next request there", [] {
        Scratch s(0x1000);
        s.put(0x40, kSteps);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        ChangeRegistry reg(s.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        const std::vector<uint8_t> six = {0x05, 0x06, 0x00, 0x00, 0x00, 0x90};    // add eax, 6; nop
        const std::vector<uint8_t> seven = {0x05, 0x07, 0x00, 0x00, 0x00, 0x90};  // add eax, 7; nop
        CHECK(reg.patch_bytes(a, in_image(s.at(0x43)), six.data(), six.size()) == ChangeStatus::Ok);
        {
            // A rollback cannot be refused: with a thread inside the patch the
            // bytes stay, and the owner's change is gone all the same.
            Parked parked;
            CHECK(parked.stand_at(s.at(0x48)));
            CHECK(reg.rollback(a) == 1 && reg.count(a) == 0);
            CHECK(std::memcmp(s.base + 0x43, six.data(), six.size()) == 0);
        }
        // The next patch there is written over what was left, and taking it
        // out brings back the game's bytes, not the first patch.
        ChangeId h = 0;
        CHECK(reg.patch_bytes(b, in_image(s.at(0x43)), seven.data(), seven.size(), &h) == ChangeStatus::Ok);
        CHECK(std::memcmp(s.base + 0x43, seven.data(), seven.size()) == 0 && f(0) == 16);
        CHECK(reg.remove(b, h) == ChangeStatus::Ok);
        CHECK(std::memcmp(s.base + 0x40, kSteps.data(), kSteps.size()) == 0 && f(0) == 15);
    });

    run("transaction: a thread that finds one change of a group finds them all", [] {
        // f and g are hooked in one group and unhooked together while threads
        // call f and then g. `epoch` is odd while a request runs: 1 mod 4 for
        // the hooks going in, 3 mod 4 for them coming out.
        Scratch s(0x1000);
        s.put(0x40, kNopsAddOne);
        s.put(0x80, kNopsAddOne);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40), g = reinterpret_cast<Fn>(s.base + 0x80);
        ChangeRegistry reg(s.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a");
        std::atomic<uint32_t> epoch{0};
        std::atomic<bool> stop{false};
        std::atomic<uint64_t> torn{0}, judged{0};
        std::vector<std::thread> threads;
        for (int i = 0; i < 3; ++i) {
            threads.emplace_back([&] {
                uint64_t n_torn = 0, n_judged = 0;
                while (!stop.load(std::memory_order_relaxed)) {
                    const uint32_t before = epoch.load();
                    const bool in_f = f(1) == 102;
                    const bool in_g = g(1) == 102;
                    const uint32_t after = epoch.load();
                    if (before == after && (before & 1) == 0) {
                        // No request ran meanwhile: both or neither.
                        n_torn += in_f != in_g ? 1 : 0;
                    } else if (after - before <= ((before & 1) != 0 ? 1u : 2u)) {
                        // One request ran meanwhile: f was entered first, so
                        // g cannot be behind it.
                        const bool going_in = ((before | 1) & 3) == 1;
                        n_torn += (going_in ? in_f && !in_g : !in_f && in_g) ? 1 : 0;
                        ++n_judged;
                    }
                }
                torn += n_torn;
                judged += n_judged;
            });
        }
        for (int i = 0; i < 400; ++i) {
            ++epoch;
            CHECK(reg.begin_group(a) == ChangeStatus::Ok);
            CHECK(reg.hook_function(a, in_image(s.at(0x40), kNopsAddOne), reinterpret_cast<void*>(&detour_f),
                                    slot(g_next_f)) == ChangeStatus::Ok);
            CHECK(reg.hook_function(a, in_image(s.at(0x80), kNopsAddOne), reinterpret_cast<void*>(&detour_g),
                                    slot(g_next_g)) == ChangeStatus::Ok);
            CHECK(reg.commit_group(a) == ChangeStatus::Ok);
            ++epoch;
            ++epoch;
            CHECK(reg.rollback(a) == 2);
            ++epoch;
        }
        stop.store(true);
        for (std::thread& t : threads) t.join();
        CHECK(judged.load() > 0 && torn.load() == 0);
        CHECK(f(1) == 2 && g(1) == 2);
        g_next_f = g_next_g = nullptr;
    });

    run("transaction: a request's window takes no lock of the heap", [] {
        // A thread that holds the process heap's lock nearly all the time is
        // stopped holding it by most requests. A window that allocated or freed
        // would then wait for a thread it stopped itself, and this test would
        // never end.
        Scratch s(0x1000);
        s.put(0x40, kNopsAddOne);
        s.put(0x80, kSteps);
        ChangeRegistry reg(s.at(0), 0x1000);
        const OwnerId a = reg.add_owner("a");
        Probe plus{'p', 0, 0, 1000};
        const uint8_t patch[3] = {0x83, 0xC0, 0x05};
        CHECK(reg.hook_function(a, in_image(s.at(0x40), kNopsAddOne), reinterpret_cast<void*>(&detour_f), slot(g_next_f)) ==
              ChangeStatus::Ok);
        CHECK(reg.mid_hook(a, in_image(s.at(0x80)), &probe, &plus) == ChangeStatus::Ok);
        CHECK(reg.patch_bytes(a, in_image(s.at(0x89)), patch, sizeof(patch)) == ChangeStatus::Ok);
        std::atomic<bool> stop{false};
        std::atomic<uint64_t> held{0};
        std::thread locker([&] {
            const HANDLE heap = GetProcessHeap();
            while (!stop.load(std::memory_order_relaxed)) {
                if (!HeapLock(heap)) continue;
                for (int i = 0; i < 4000; ++i) _mm_pause();
                held.fetch_add(1, std::memory_order_relaxed);
                HeapUnlock(heap);
                std::this_thread::yield();
            }
        });
        while (held.load() == 0) std::this_thread::yield();
        for (int i = 0; i < 200; ++i) {
            CHECK(reg.suspend(a) == ChangeStatus::Ok && reg.resume(a) == ChangeStatus::Ok);
        }
        stop.store(true);
        locker.join();
        CHECK(reg.rollback(a) == 3);
        g_next_f = nullptr;
    });

    run("suspend_plugin and resume_plugin tell only the plugin, once per change of state", [] {
        Scratch s(0x1000);
        ChangeRegistry reg(s.at(0), 0x1000);
        ServiceBus bus;
        const OwnerId p = reg.add_owner("p");
        reg.add_owner("q");
        const uint8_t patch[2] = {0x90, 0x90};
        CHECK(reg.patch_bytes(p, in_image(s.at(0x100)), patch, 2) == ChangeStatus::Ok);
        static std::vector<std::string> events;
        events.clear();
        const AnvilEventCallback record = [](const char* event, const void*, void* who) {
            events.push_back(std::string(static_cast<const char*>(who)) + ":" + event);
        };
        CHECK(bus.subscribe("p", kEventSuspended, record, const_cast<char*>("p")) == ANVIL_OK);
        CHECK(bus.subscribe("p", kEventResumed, record, const_cast<char*>("p")) == ANVIL_OK);
        CHECK(bus.subscribe("q", kEventSuspended, record, const_cast<char*>("q")) == ANVIL_OK);
        CHECK(suspend_plugin(reg, bus, p, "p") == ChangeStatus::Ok);
        CHECK(s.base[0x100] == 0xCC && reg.suspended(p));
        CHECK(suspend_plugin(reg, bus, p, "p") == ChangeStatus::Ok);
        CHECK(events == std::vector<std::string>{"p:anvil.suspended"});
        CHECK(resume_plugin(reg, bus, p, "p") == ChangeStatus::Ok && resume_plugin(reg, bus, p, "p") == ChangeStatus::Ok);
        CHECK(s.base[0x100] == 0x90 && !reg.suspended(p));
        CHECK((events == std::vector<std::string>{"p:anvil.suspended", "p:anvil.resumed"}));
        CHECK(bus.publish_to("q", kEventSuspended, nullptr) == 1 && events.back() == "q:anvil.suspended");
        CHECK(reg.rollback(p) == 1);
    });

    run("profile: calls counted per change, without counting code when off", [] {
        Scratch s(0x1000);
        s.put(0x40, kAddOne);
        s.put(0x80, kSteps);
        // int caller(int x) { return callee(x); }: sub rsp,28h; call 0x200; add rsp,28h; ret
        s.put(0x10, {0x48, 0x83, 0xEC, 0x28, 0xE8, 0, 0, 0, 0, 0x48, 0x83, 0xC4, 0x28, 0xC3});
        const int32_t rel = 0x200 - (0x14 + 5);
        std::memcpy(s.base + 0x15, &rel, 4);
        s.put(0x200, kAddOne);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        const auto g = reinterpret_cast<Fn>(s.base + 0x80);
        const auto caller = reinterpret_cast<Fn>(s.base + 0x10);
        // Where a next stub leads (its target at +8).
        const auto leads_to = [](Fn next) { return *reinterpret_cast<const uintptr_t*>(reinterpret_cast<const uint8_t*>(next) + 8); };
        {
            ChangeRegistry reg(s.at(0), 0x1000);
            const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
            CHECK(reg.hook_function(a, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a), slot(g_next_a)) ==
                  ChangeStatus::Ok);
            CHECK(reg.hook_function(b, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_b), slot(g_next_b)) ==
                  ChangeStatus::Ok);
            CHECK(leads_to(g_next_a) == reinterpret_cast<uintptr_t>(&detour_b));  // straight to the detour
            CHECK(traced(f, 1) == 104 && g_trace == "ab");
            std::vector<CallCount> counts{{}};
            CHECK(reg.call_counts(counts) && counts.empty());
        }

        ChangeRegistry reg(s.at(0), 0x1000);
        reg.set_profile(true);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        ChangeTarget hooked = in_image(s.at(0x40));
        hooked.symbol = "add_one";
        ChangeId ha = 0, hm = 0;
        CHECK(reg.hook_function(a, hooked, reinterpret_cast<void*>(&detour_a), slot(g_next_a), &ha) == ChangeStatus::Ok);
        CHECK(reg.hook_function(b, hooked, reinterpret_cast<void*>(&detour_b), slot(g_next_b)) == ChangeStatus::Ok);
        CHECK(leads_to(g_next_a) != reinterpret_cast<uintptr_t>(&detour_b));  // b's counting stub
        Probe pm{'m'}, block{'B', 0, 0, 1000}, jump{'j', s.at(0x8C), 50};  // to the final ret
        CHECK(reg.mid_hook(a, in_image(s.at(0x83)), &probe, &pm, &hm) == ChangeStatus::Ok);
        CHECK(reg.replace_block(b, in_image(s.at(0x83)), 6, 0, &probe, &block) == ChangeStatus::Ok);
        CHECK(reg.redirect_call(b, in_image(s.at(0x14)), 0, reinterpret_cast<void*>(&detour_c), slot(g_next_c)) ==
              ChangeStatus::Ok);
        const uint8_t nop = 0x90;
        CHECK(reg.patch_bytes(a, in_image(s.at(0x300)), &nop, 1) == ChangeStatus::Ok);  // not counted
        for (int i = 0; i < 5; ++i) CHECK(traced(f, 1) == 104 && g_trace == "ab");
        for (int i = 0; i < 3; ++i) CHECK(traced(g, 0) == 1009 && g_trace == "mB");
        CHECK(traced(caller, 1) == 12);
        CHECK(traced(g_next_a, 1) == 4 && g_trace == "b");  // a thread passing on from a counts b only
        // A mid hook that ends the chain: the block is not called, not counted.
        ChangeId hj = 0;
        CHECK(reg.mid_hook(a, in_image(s.at(0x83)), &probe, &jump, &hj) == ChangeStatus::Ok);
        CHECK(traced(g, 0) == 50 && g_trace == "mj");

        std::vector<CallCount> counts;
        CHECK(reg.call_counts(counts));
        std::vector<std::string> lines;
        for (const CallCount& c : counts) lines.push_back(reg.owner_name(c.owner) + " " + describe_call_count(c));
        CHECK((lines == std::vector<std::string>{
                            "a function hook rva 0x40 [add_one]: 5 calls",
                            "b function hook rva 0x40 [add_one]: 6 calls",
                            "a mid hook rva 0x83: 4 calls",
                            "b block replacement rva 0x83 (6 B): 3 calls",
                            "b call redirect rva 0x14: 1 call",
                            "a mid hook rva 0x83: 1 call",
                        }));
        CHECK(counts[0].kind == ChangeKind::FunctionHook && counts[0].symbol == "add_one" && counts[2].symbol.empty());
        // Removed changes keep their count; a removed one never called is left out.
        CHECK(reg.remove(a, ha) == ChangeStatus::Ok && reg.remove(a, hj) == ChangeStatus::Ok);
        ChangeId unused = 0;
        CHECK(reg.hook_function(a, hooked, reinterpret_cast<void*>(&detour_a), slot(g_next_a), &unused) ==
              ChangeStatus::Ok);
        CHECK(reg.remove(a, unused) == ChangeStatus::Ok);
        CHECK(traced(f, 1) == 4 && g_trace == "b");
        CHECK(reg.call_counts(counts, false) && counts.size() == 6 && counts[0].calls == 5 && counts[1].calls == 7);
        CHECK(reg.rollback(a) == 2 && reg.rollback(b) == 3);
        CHECK(traced(f, 1) == 2 && traced(g, 0) == 15 && traced(caller, 1) == 2);
        (void)hm;
    });

    run("profile: anvil.toml profile = true, false by default", [] {
        const auto file = std::filesystem::temp_directory_path() /
                          ("anvil_profile_" + std::to_string(GetCurrentProcessId()) + ".toml");
        const auto settings = [&](const char* text) {
            std::ofstream(file, std::ios::binary) << text;
            return read_anvil_settings(file);
        };
        CHECK(!settings("log_level = \"debug\"\n").profile);
        CHECK(settings("profile = true\n").profile);
        CHECK(!settings("profile = false\n").profile);
        std::error_code ignored;
        std::filesystem::remove(file, ignored);
    });

    run("anvil.toml: unknown keys and values not understood warn with the nearest name", [] {
        const auto file = std::filesystem::temp_directory_path() /
                          ("anvil_toml_warn_" + std::to_string(GetCurrentProcessId()) + ".toml");
        const auto settings = [&](const char* text) {
            std::ofstream(file, std::ios::binary) << text;
            return read_anvil_settings(file);
        };
        const AnvilSettings typo = settings("enabled = true\ndisabled_plugin = [\"bellows\"]\nlog_level = \"warn\"\n"
                                            "profile = \"yes\"\ntrusted_list = 1\n[extra]\nx = 1\n");
        CHECK(typo.error.empty() && typo.disabled_plugins.empty());
        CHECK(typo.log_level == ANVIL_LOG_INFO && !typo.profile && !typo.trusted_list);
        CHECK(typo.warnings.size() == 5);
        if (typo.warnings.size() == 5) {
            CHECK(typo.warnings[0].line == 2 &&
                  typo.warnings[0].text == "unknown key 'disabled_plugin' (did you mean 'disabled_plugins'?); ignored");
            CHECK(typo.warnings[1].line == 3 &&
                  typo.warnings[1].text ==
                      "log_level is not \"debug\", \"info\", \"warning\" or \"error\" (did you mean \"warning\"?); "
                      "\"info\" is used");
            CHECK(typo.warnings[2].line == 4 && typo.warnings[2].text == "profile is not true or false; false is used");
            CHECK(typo.warnings[3].line == 5 && typo.warnings[3].text == "trusted_list is not true or false; false is used");
            CHECK(typo.warnings[4].line == 6 && typo.warnings[4].text == "unknown key 'extra'; ignored");
        }
        // The shipped keys and values give no warning.
        const AnvilSettings shipped = settings(
            "enabled = true\ndisabled_plugins = []\nlog_level = \"info\"\nprofile = false\nallow_ironman = []\n"
            "allow_multiplayer = []\nenabled_modules = []\ndisabled_modules = []\ntrusted_list = true\n");
        CHECK(shipped.error.empty() && shipped.warnings.empty() && shipped.trusted_list);
        CHECK(settings("log_level = \"error\"\n").log_level == ANVIL_LOG_ERROR);
        // K3 (#537) holds: a list of the wrong type is still the broken file,
        // whose warnings are not kept.
        const AnvilSettings broken = settings("disabled_plugins = \"bellows\"\nextra = 1\n");
        CHECK(!broken.error.empty() && broken.line == 1 && broken.warnings.empty());
        std::error_code ignored;
        std::filesystem::remove(file, ignored);
    });

    run("memory: a request reaches the memory as one plan", [] {
        Scratch s(0x2000);
        s.put(0x40, kAddOne);
        s.put(0x80, kAddOne);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        const auto g = reinterpret_cast<Fn>(s.base + 0x80);
        RecordingMemory memory(s);
        ChangeRegistry reg(s.at(0), 0x2000, memory);
        const OwnerId a = reg.add_owner("a"), b = reg.add_owner("b");
        // A group of two hooks and a patch: nothing is asked of the memory
        // until it is committed, then one plan with the three code writes.
        const uint8_t patch[4] = {1, 2, 3, 4};
        CHECK(reg.begin_group(a) == ChangeStatus::Ok);
        CHECK(reg.hook_function(a, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a), slot(g_next_a)) ==
              ChangeStatus::Ok);
        CHECK(reg.hook_function(a, in_image(s.at(0x80)), reinterpret_cast<void*>(&detour_b), slot(g_next_b)) ==
              ChangeStatus::Ok);
        CHECK(reg.patch_bytes(a, in_image(s.at(0x100)), patch, sizeof(patch)) == ChangeStatus::Ok);
        CHECK(memory.plans.empty() && memory.trampolines == 2 && memory.allocations > 0);
        CHECK(reg.commit_group(a) == ChangeStatus::Ok);
        using Inside = WritePlan::Inside;
        CHECK(memory.plans.size() == 1 && memory.plans[0].stop_threads &&
              (memory.plans[0].code == std::vector<uintptr_t>{s.at(0x40), s.at(0x80), s.at(0x100)}) &&
              memory.plans[0].slots == 0);
        // A thread inside a hook's stolen bytes moves to their copy; one inside the patch holds the request back.
        CHECK((memory.plans[0].inside == std::vector<Inside>{Inside::Moves, Inside::Moves, Inside::Blocks}));
        CHECK(traced(f, 1) == 102 && traced(g, 1) == 4 && std::memcmp(s.base + 0x100, patch, 4) == 0);
        // Another plugin's link at a hooked site: one store, no code.
        CHECK(reg.hook_function(b, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_c), slot(g_next_c)) ==
              ChangeStatus::Ok);
        CHECK(memory.plans.size() == 2 && memory.plans[1].code.empty() && memory.plans[1].slots == 0 &&
              memory.plans[1].stores == 1 && memory.trampolines == 2);
        CHECK(traced(f, 1) == 112 && g_trace == "ac");
        // A suspension is one plan for all of the owner's sites: its jump and
        // its patch come out; the site it shares only gets its stubs moved.
        CHECK(reg.suspend(a) == ChangeStatus::Ok);
        CHECK(memory.plans.size() == 3 &&
              (memory.plans[2].code == std::vector<uintptr_t>{s.at(0x80), s.at(0x100)}) && memory.plans[2].stores > 0);
        // Nobody moves when a jump comes out: the bytes become again what a thread there stood in.
        CHECK((memory.plans[2].inside == std::vector<Inside>{Inside::Stays, Inside::Blocks}));
        CHECK(traced(f, 1) == 12 && g_trace == "c" && traced(g, 1) == 2);
        CHECK(reg.rollback(a) == 3 && reg.rollback(b) == 1 && traced(f, 1) == 2);
    });

    run("memory: the jump to a call stub goes into the fresh trampoline, before the request's plan", [] {
        CallingGame game;
        Scratch& s = game.s;
        size_t lone = 0, prefixed = 0;
        const Fn f_lone = game.add({}, {0xE8, 0, 0, 0, 0}, lone, 1, 0x800);
        const Fn f_prefixed = game.add({}, {0x8D, 0x49, 0x01, 0xE8, 0, 0, 0, 0}, prefixed, 4, 0x800);
        CHECK(game.registered());
        RecordingMemory memory(s);
        ChangeRegistry reg(s.at(0), 0x2000, memory);
        const OwnerId a = reg.add_owner("a");
        Probe pm{'m'};
        // The call alone: the chain ends in the stub, and the trampoline stays as it was made.
        CHECK(reg.mid_hook(a, in_image(s.at(lone)), &probe, &pm) == ChangeStatus::Ok);
        CHECK(memory.trampolines == 1 && memory.filled.empty() && memory.plans.size() == 1);
        // lea ecx,[rcx+1]; call: one write, over the copy of the call at +3,
        // made while no plan has led a thread to the trampoline.
        CHECK(reg.mid_hook(a, in_image(s.at(prefixed)), &probe, &pm) == ChangeStatus::Ok);
        CHECK(memory.trampolines == 2 && memory.plans.size() == 2 && memory.filled.size() == 1);
        if (memory.filled.size() == 1) {
            const RecordingMemory::Fill& fill = memory.filled[0];
            CHECK(fill.at == 3 && fill.bytes.size() == 5 && fill.bytes[0] == 0xE9 && fill.plans == 1);
        }
        g_call_throws = false;
        CHECK(caught(f_lone, 1) == 2 && g_trace == "ms" && caught(f_prefixed, 1) == 3 && g_trace == "ms");
        CHECK(g_call_seen.return_address == s.base + prefixed + 8);
        // The site keeps its trampoline: another change there writes nothing into it.
        CHECK(reg.mid_hook(a, in_image(s.at(prefixed)), &probe, &pm) == ChangeStatus::Ok);
        CHECK(memory.trampolines == 2 && memory.filled.size() == 1);
        CHECK(reg.rollback(a) == 3 && caught(f_prefixed, 1) == 3 && g_trace == "s");
    });

    run("memory: a call stub its site could not use serves the next site in reach", [] {
        CallingGame game;
        Scratch& s = game.s;
        // Five functions of one shape: lea ecx,[rcx+1]; call.
        size_t site[5] = {};
        Fn f[5] = {};
        for (size_t i = 0; i < 5; ++i) f[i] = game.add({}, {0x8D, 0x49, 0x01, 0xE8, 0, 0, 0, 0}, site[i], 4, 0x800);
        CHECK(game.registered());
        // Memory more than 4 GB from the image: no trampoline's jump reaches it.
        struct Remote {
            uint8_t* code = nullptr;
            explicit Remote(const uint8_t* from) {
                const uintptr_t start = reinterpret_cast<uintptr_t>(from) & ~uintptr_t{0xFFFF};
                for (uintptr_t step = 0x180000000; code == nullptr && step < 0x400000000; step += 0x10000000) {
                    for (const uintptr_t at : {start + step, start - step}) {
                        if (code == nullptr && at > 0x10000 && at < 0x7FFF00000000) {
                            void* const wanted = reinterpret_cast<void*>(at);
                            code = static_cast<uint8_t*>(
                                VirtualAlloc(wanted, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
                        }
                    }
                }
            }
            ~Remote() {
                if (code != nullptr) VirtualFree(code, 0, MEM_RELEASE);
            }
        } remote(s.base);
        CHECK(remote.code != nullptr);
        RecordingMemory memory(s);
        ChangeRegistry reg(s.at(0), 0x2000, memory);
        std::vector<std::string> notices;
        reg.set_notice_sink([&](OwnerId, const std::string& message) { notices.push_back(message); });
        const OwnerId a = reg.add_owner("a");
        Probe pm{'m'};
        g_call_throws = false;
        const auto hook = [&](size_t i) {
            return reg.mid_hook(a, in_image(s.at(site[i])), &probe, &pm) == ChangeStatus::Ok;
        };
        // The game's result under the hook, and where the callee returned: after
        // the site, as through a stub, or outside the game, as from the copy.
        const auto through_stub = [&](size_t i) {
            return caught(f[i], 1) == 3 && g_trace == "ms" && g_call_seen.return_address == s.base + site[i] + 8;
        };
        const auto through_copy = [&](size_t i) {
            const bool same = caught(f[i], 1) == 3 && g_trace == "ms";
            const auto* returned = static_cast<const uint8_t*>(g_call_seen.return_address);
            return same && returned != nullptr && (returned < s.base || returned >= s.base + s.size);
        };
        // A site as the memory gives it. Its stub is the allocation its trampoline's jump leads to.
        CHECK(hook(0) && memory.filled.size() == 1 && through_stub(0) && notices.empty());
        const uintptr_t stub0 = memory.filled.empty() ? 0 : memory.filled[0].jump_to;
        const size_t stub_size = memory.size_of(stub0);
        CHECK(stub_size != 0);

        // The memory refuses the write into the second site's trampoline: the
        // call keeps its copy, and the stub made for it is left over.
        size_t before = memory.given_of(stub_size);
        memory.refuse_fill = true;
        CHECK(hook(1));
        memory.refuse_fill = false;
        const size_t with_stub = memory.given_of(stub_size) - before;
        CHECK(memory.filled.size() == 2 && notices.size() == 1 && through_copy(1));
        CHECK(!notices.empty() && notices[0].find("the call at +0x3 runs from Anvil's copy") != std::string::npos);
        const uintptr_t stub1 = memory.filled.size() == 2 ? memory.filled[1].jump_to : 0;
        CHECK(stub1 != 0 && stub1 != stub0 && memory.size_of(stub1) == stub_size);
        // The third site takes that stub: one allocation of its size fewer, and
        // the trampoline's jump leads to it.
        before = memory.given_of(stub_size);
        CHECK(hook(2) && memory.given_of(stub_size) - before + 1 == with_stub);
        CHECK(memory.filled.size() == 3 && memory.filled.back().jump_to == stub1 && through_stub(2));

        // A stub out of reach of the fourth site's trampoline: the copy is kept
        // and nothing is written into the trampoline.
        memory.remote = remote.code;
        memory.remote_size = stub_size;
        CHECK(hook(3) && memory.remote_size == 0 && memory.filled.size() == 3);
        CHECK(notices.size() == 2 && through_copy(3));
        // The fifth site cannot reach it either, so it gets a stub of its own.
        before = memory.given_of(stub_size);
        CHECK(hook(4) && memory.given_of(stub_size) - before == with_stub && memory.filled.size() == 4);
        const uintptr_t stub4 = memory.filled.size() == 4 ? memory.filled[3].jump_to : 0;
        CHECK(stub4 != reinterpret_cast<uintptr_t>(remote.code) && stub4 != stub1 && stub4 != stub0 &&
              memory.size_of(stub4) == stub_size);
        CHECK(through_stub(4) && notices.size() == 2);
        // The sites made before still run as they did.
        CHECK(through_stub(0) && through_copy(1) && through_stub(2) && through_copy(3));
        CHECK(reg.rollback(a) == 5);
        for (size_t i = 0; i < 5; ++i) CHECK(caught(f[i], 1) == 3 && g_trace == "s");
    });

    run("memory: a plan the memory refuses leaves the registry and the game as they were", [] {
        Scratch s(0x1000);
        s.put(0x40, kAddOne);
        const auto f = reinterpret_cast<Fn>(s.base + 0x40);
        RecordingMemory memory(s);
        ChangeRegistry reg(s.at(0), 0x1000, memory);
        std::vector<std::string> refusals;
        reg.set_refusal_sink([&](OwnerId, const std::string& message) { refusals.push_back(message); });
        const OwnerId a = reg.add_owner("a");
        const auto refused = [&](WriteFailure failure, const char* text) {
            memory.refuse = failure;
            ChangeId h = 7;
            g_next_a = nullptr;
            const ChangeStatus status =
                reg.hook_function(a, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a), slot(g_next_a), &h);
            memory.refuse = WriteFailure::None;
            return status == ChangeStatus::Internal && h == 0 && g_next_a == nullptr && reg.count(a) == 0 &&
                   traced(f, 1) == 2 && !refusals.empty() && refusals.back().find(text) != std::string::npos;
        };
        CHECK(refused(WriteFailure::Inside, "a thread of the game stays inside the bytes; none enabled"));
        CHECK(refused(WriteFailure::Threads, "cannot stop the game's threads; none enabled"));
        CHECK(refused(WriteFailure::Memory, "cannot write the game's memory; none enabled"));
        ChangeId h = 0;
        CHECK(reg.hook_function(a, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a), slot(g_next_a), &h) ==
              ChangeStatus::Ok);
        CHECK(traced(f, 1) == 102);
        // A removal the memory refuses keeps the change, with its handle.
        memory.refuse = WriteFailure::Memory;
        CHECK(reg.remove(a, h) == ChangeStatus::Internal && traced(f, 1) == 102 && reg.count(a) == 1);
        CHECK(refusals.back().find("cannot restore the game's memory; the change stays in place") != std::string::npos);
        // A rollback cannot be refused: the jump stays, and Anvil's stubs lead past the link that left.
        CHECK(reg.rollback(a) == 1 && reg.count(a) == 0 && traced(f, 1) == 2 && g_trace.empty());
        CHECK(s.base[0x40] == 0xE9);
        // The next request there finds the jump in place and only moves the stubs.
        memory.refuse = WriteFailure::None;
        const size_t before = memory.plans.size();
        CHECK(reg.hook_function(a, in_image(s.at(0x40)), reinterpret_cast<void*>(&detour_a), slot(g_next_a), &h) ==
              ChangeStatus::Ok);
        CHECK(memory.plans.size() == before + 1 && memory.plans.back().code.empty() && traced(f, 1) == 102);
        CHECK(reg.remove(a, h) == ChangeStatus::Ok && traced(f, 1) == 2 && s.base[0x40] == kAddOne[0]);
    });
}
