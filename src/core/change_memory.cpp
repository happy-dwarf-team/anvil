#include "change_memory.hpp"

#include <anvil/anvil_plugin.h>

#include <safetyhook.hpp>

#include <windows.h>

#include <intrin.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <vector>

// AnvilCpuContext is SafetyHook's Context64, field for field (design §8.5).
static_assert(sizeof(AnvilCpuContext) == 408 && sizeof(AnvilCpuContext) == sizeof(safetyhook::Context64));
static_assert(sizeof(AnvilXmm) == sizeof(safetyhook::Xmm) && sizeof(AnvilXmm) == 16);
static_assert(offsetof(AnvilCpuContext, xmm) == offsetof(safetyhook::Context64, xmm0));
static_assert(offsetof(AnvilCpuContext, xmm) + 15 * sizeof(AnvilXmm) == offsetof(safetyhook::Context64, xmm15));
static_assert(offsetof(AnvilCpuContext, rflags) == offsetof(safetyhook::Context64, rflags) &&
              offsetof(AnvilCpuContext, rflags) == 256);
static_assert(offsetof(AnvilCpuContext, r15) == offsetof(safetyhook::Context64, r15));
static_assert(offsetof(AnvilCpuContext, r14) == offsetof(safetyhook::Context64, r14));
static_assert(offsetof(AnvilCpuContext, r13) == offsetof(safetyhook::Context64, r13));
static_assert(offsetof(AnvilCpuContext, r12) == offsetof(safetyhook::Context64, r12));
static_assert(offsetof(AnvilCpuContext, r11) == offsetof(safetyhook::Context64, r11));
static_assert(offsetof(AnvilCpuContext, r10) == offsetof(safetyhook::Context64, r10));
static_assert(offsetof(AnvilCpuContext, r9) == offsetof(safetyhook::Context64, r9));
static_assert(offsetof(AnvilCpuContext, r8) == offsetof(safetyhook::Context64, r8));
static_assert(offsetof(AnvilCpuContext, rdi) == offsetof(safetyhook::Context64, rdi));
static_assert(offsetof(AnvilCpuContext, rsi) == offsetof(safetyhook::Context64, rsi));
static_assert(offsetof(AnvilCpuContext, rdx) == offsetof(safetyhook::Context64, rdx));
static_assert(offsetof(AnvilCpuContext, rcx) == offsetof(safetyhook::Context64, rcx));
static_assert(offsetof(AnvilCpuContext, rbx) == offsetof(safetyhook::Context64, rbx));
static_assert(offsetof(AnvilCpuContext, rax) == offsetof(safetyhook::Context64, rax));
static_assert(offsetof(AnvilCpuContext, rbp) == offsetof(safetyhook::Context64, rbp));
static_assert(offsetof(AnvilCpuContext, rsp) == offsetof(safetyhook::Context64, rsp) &&
              offsetof(AnvilCpuContext, rsp) == 384);
static_assert(offsetof(AnvilCpuContext, reserved) == offsetof(safetyhook::Context64, trampoline_rsp));
static_assert(offsetof(AnvilCpuContext, rip) == offsetof(safetyhook::Context64, rip) &&
              offsetof(AnvilCpuContext, rip) == 400);

namespace anvil {

namespace {

bool page_readable(uintptr_t address, size_t size) {
    constexpr DWORD kReadable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                                PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    uintptr_t current = address;
    while (current < address + size) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<const void*>(current), &mbi, sizeof(mbi)) == 0) return false;
        if (mbi.State != MEM_COMMIT || (mbi.Protect & PAGE_GUARD) != 0 || (mbi.Protect & kReadable) == 0) return false;
        current = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    return true;
}

bool page_executable(uintptr_t address) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<const void*>(address), &mbi, sizeof(mbi)) == 0) return false;
    return (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

// ---- the window of a transaction (design §8.4) -------------------------------
//
// Every write a request makes to memory the game's threads run or read happens
// in one window: the other threads of the process are stopped, a thread that
// stands inside bytes about to change is dealt with, every write is made, and
// the threads run again. So no thread ever sees a part of a request.
//
// Between stopping the threads and letting them go the window only makes
// system calls and writes memory it was given. It takes no lock and allocates
// nothing: a stopped thread may hold the heap's lock, the loader's or any
// other, and would never give it back. That counts for the code of others
// too: security software and overlays hook VirtualProtect, and their hook may
// take a lock, so the pages are made writable before the threads stop and get
// their protection back after they run (Pages).

// A run of bytes a window changes, and what happens to a thread that stands
// inside it, past its first byte (WritePlan::Inside).
struct Range {
    uintptr_t address;
    size_t size;
    WritePlan::Inside inside;
    uintptr_t moved_to;
};

using NtGetNextThreadFn = LONG(NTAPI*)(HANDLE process, HANDLE thread, ACCESS_MASK access, ULONG attributes,
                                       ULONG flags, PHANDLE next);

constexpr DWORD kWritablePage = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

// The pages a request writes, writable until the end of the scope. Used with
// the threads running, before a window and after it.
class Pages {
public:
    Pages() = default;
    Pages(const Pages&) = delete;
    Pages& operator=(const Pages&) = delete;
    // In reverse: a page unprotected twice ends as it was the first time.
    ~Pages() {
        for (size_t i = pages_.size(); i-- > 0;) {
            DWORD ignored = 0;
            VirtualProtect(reinterpret_cast<void*>(pages_[i].from), pages_[i].size, pages_[i].old, &ignored);
        }
    }

    // Every range writable; false for the first that cannot be made so
    // (`failed`).
    bool unprotect(const Range* ranges, size_t count, size_t& failed) {
        for (size_t i = 0; i < count; ++i) {
            if (unprotect(ranges[i].address, ranges[i].size)) continue;
            failed = i;
            return false;
        }
        return true;
    }

private:
    struct Page {
        uintptr_t from;
        size_t size;
        DWORD old;
    };

    // Each page on its own, as write_memory does. A page that is writable
    // already is left alone.
    bool unprotect(uintptr_t address, size_t size) {
        constexpr uintptr_t kPage = 0x1000;
        constexpr DWORD kExecutable = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        const uintptr_t end = address + size;
        for (uintptr_t from = address; from < end;) {
            const uintptr_t to = std::min(end, (from & ~(kPage - 1)) + kPage);
            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQuery(reinterpret_cast<const void*>(from), &mbi, sizeof(mbi)) == 0 || mbi.State != MEM_COMMIT ||
                (mbi.Protect & PAGE_GUARD) != 0) {
                return false;
            }
            if ((mbi.Protect & kWritablePage) == 0) {
                DWORD old = 0;
                const DWORD writable = (mbi.Protect & kExecutable) != 0 ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE;
                if (!VirtualProtect(reinterpret_cast<void*>(from), to - from, writable, &old)) return false;
                pages_.push_back({from, static_cast<size_t>(to - from), old});
            }
            from = to;
        }
        return true;
    }

    std::vector<Page> pages_;
};

// Whether every page of the range can be written now. Inside a window.
bool writable(const Range& range) {
    const uintptr_t end = range.address + range.size;
    for (uintptr_t from = range.address; from < end;) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<const void*>(from), &mbi, sizeof(mbi)) == 0 || mbi.State != MEM_COMMIT ||
            (mbi.Protect & PAGE_GUARD) != 0 || (mbi.Protect & kWritablePage) == 0) {
            return false;
        }
        from = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    return true;
}

class ThreadWindow {
public:
    enum class Outcome {
        Open,     // the threads stand still and every range is writable; close() ends it
        NoRoom,   // more threads than room: prepare(true) makes more
        Threads,  // a thread could not be read or moved
        Blocked,  // a thread stands inside a range that blocks (`failed`)
        Protect,  // a range is not writable any more (`failed`): other code gave its page another protection
    };

    ThreadWindow() {
        if (const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
            next_ = reinterpret_cast<NtGetNextThreadFn>(GetProcAddress(ntdll, "NtGetNextThread"));
        }
        snapshot_ = next_ == nullptr;
        threads_.resize(64);
    }

    // The system's own walk of the process's threads (NtGetNextThread), or a
    // Toolhelp snapshot taken before each window, which misses a thread
    // created after it and lists the threads of every process: milliseconds
    // on a quiet system, a tenth of a second and more on a busy one.
    void walk_threads(bool system) { snapshot_ = !system || next_ == nullptr; }

    // With every thread running: room for more threads after NoRoom; the
    // snapshot where the system cannot walk.
    void prepare(bool more_threads) {
        if (more_threads) threads_.resize(threads_.size() * 2);
        if (!snapshot_) return;
        listed_.clear();
        listed_ok_ = false;
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return;
        const DWORD process = GetCurrentProcessId();
        THREADENTRY32 entry{};
        entry.dwSize = sizeof(entry);
        for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
            if (entry.th32OwnerProcessID == process) listed_.push_back(entry.th32ThreadID);
        }
        CloseHandle(snapshot);
        listed_ok_ = true;
        if (threads_.size() < listed_.size()) threads_.resize(listed_.size() + 16);
    }

    Outcome open(const Range* ranges, size_t count, size_t& failed) {
        stopped_ = 0;
        if (const Outcome outcome = stop(); outcome != Outcome::Open) return outcome;
        for (size_t t = 0; t < stopped_; ++t) {
            Thread& thread = threads_[t];
            for (size_t i = 0; i < count; ++i) {
                const Range& range = ranges[i];
                if (thread.rip <= range.address || thread.rip - range.address >= range.size) continue;
                if (range.inside == WritePlan::Inside::Blocks) {
                    failed = i;
                    release();
                    return Outcome::Blocked;
                }
                if (range.inside == WritePlan::Inside::Moves) thread.move_to = range.moved_to + (thread.rip - range.address);
                break;  // ranges do not overlap
            }
        }
        // The pages were made writable while the threads ran, so other code
        // may have changed them since: a write would fault in here.
        for (size_t i = 0; i < count; ++i) {
            if (writable(ranges[i])) continue;
            failed = i;
            close();
            return Outcome::Protect;
        }
        // A moved thread runs the trampoline's copy of the instructions it was
        // in and then the code after them, whether or not the writes follow.
        for (size_t t = 0; t < stopped_; ++t) {
            const Thread& thread = threads_[t];
            if (thread.move_to == 0) continue;
            CONTEXT context{};
            context.ContextFlags = CONTEXT_CONTROL;
            if (GetThreadContext(thread.handle, &context)) {
                context.Rip = thread.move_to;
                if (SetThreadContext(thread.handle, &context)) continue;
            }
            close();
            return Outcome::Threads;
        }
        return Outcome::Open;
    }

    // The threads run.
    void close() { release(); }

private:
    struct Thread {
        HANDLE handle;
        uintptr_t rip;      // where it stands
        uintptr_t move_to;  // where it goes on instead, or 0
    };
    static constexpr ACCESS_MASK kAccess =
        THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION;
    static constexpr LONG kNoMoreEntries = static_cast<LONG>(0x8000001AL);  // STATUS_NO_MORE_ENTRIES

    // Stops `thread` (not this one). False when the room is used up. A thread
    // that cannot be stopped is ending and runs no more code; `kept` says
    // whether the handle went into threads_.
    bool stop_one(HANDLE thread, bool& kept) {
        kept = false;
        if (GetThreadId(thread) == GetCurrentThreadId()) return true;
        if (stopped_ == threads_.size()) return false;
        if (SuspendThread(thread) == static_cast<DWORD>(-1)) return true;
        threads_[stopped_++] = {thread, 0, 0};
        kept = true;
        return true;
    }

    // SuspendThread only asks: reading a thread's context waits until it
    // stands still, and says where.
    bool settle(size_t from) {
        for (size_t t = from; t < stopped_; ++t) {
            CONTEXT context{};
            context.ContextFlags = CONTEXT_CONTROL;
            if (!GetThreadContext(threads_[t].handle, &context)) return false;
            threads_[t].rip = context.Rip;
        }
        return true;
    }

    Outcome stop() {
        Outcome outcome = Outcome::Open;
        if (snapshot_) {
            if (!listed_ok_) return Outcome::Threads;  // no list: nobody would be stopped
            // By index: an iterator of a debug build takes the runtime's lock.
            const DWORD* const listed = listed_.data();
            const size_t count = listed_.size();
            const DWORD process = GetCurrentProcessId();
            for (size_t i = 0; i < count && outcome == Outcome::Open; ++i) {
                const HANDLE thread = OpenThread(kAccess, FALSE, listed[i]);
                if (thread == nullptr) continue;  // it ended since the snapshot
                bool kept = false;
                // The id may be another process's thread by now.
                if (GetProcessIdOfThread(thread) == process && !stop_one(thread, kept)) outcome = Outcome::NoRoom;
                if (!kept) CloseHandle(thread);
            }
            if (outcome == Outcome::Open && !settle(0)) outcome = Outcome::Threads;
        } else {
            // The walk gives the threads in the order they were made, so one a
            // thread made before it stood still comes after those seen. Walk on
            // from the last one until nothing new came after all stood still.
            const HANDLE process = GetCurrentProcess();
            HANDLE cursor = nullptr;
            bool cursor_kept = true;
            size_t settled = 0;
            for (bool more = true; more && outcome == Outcome::Open;) {
                more = false;
                HANDLE thread = nullptr;
                LONG status = 0;
                while ((status = next_(process, cursor, kAccess, 0, 0, &thread)) >= 0) {
                    if (!cursor_kept) CloseHandle(cursor);
                    cursor = thread;
                    const size_t before = stopped_;
                    if (!stop_one(thread, cursor_kept)) {
                        outcome = Outcome::NoRoom;
                        break;
                    }
                    more = more || stopped_ != before;
                }
                // Any other end of the walk may have left threads out.
                if (outcome == Outcome::Open && cursor != nullptr && status != kNoMoreEntries) outcome = Outcome::Threads;
                if (outcome == Outcome::Open && !settle(settled)) outcome = Outcome::Threads;
                settled = stopped_;
            }
            if (cursor == nullptr) {
                // Not even this thread: the walk does not work on this system.
                // The next prepare() takes the snapshot instead.
                snapshot_ = true;
                return Outcome::NoRoom;
            }
            if (!cursor_kept) CloseHandle(cursor);
        }
        if (outcome != Outcome::Open) release();
        return outcome;
    }

    void release() {
        while (stopped_ > 0) {
            const HANDLE thread = threads_[--stopped_].handle;
            ResumeThread(thread);
            CloseHandle(thread);
        }
    }

    NtGetNextThreadFn next_ = nullptr;
    bool snapshot_ = false;
    std::vector<Thread> threads_;  // room made before the window
    size_t stopped_ = 0;
    std::vector<DWORD> listed_;
    bool listed_ok_ = false;
};

// An aligned pointer in one atomic store, in any memory: the page is made
// writable for the store (keeping it executable if it was) and restored.
bool store_pointer(uintptr_t address, uintptr_t value) {
    constexpr DWORD kWritable = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<const void*>(address), &mbi, sizeof(mbi)) == 0 || mbi.State != MEM_COMMIT) {
        return false;
    }
    auto* slot = reinterpret_cast<void*>(address);
    const bool code = page_executable(address);
    const bool unprotect = (mbi.Protect & kWritable) == 0;
    DWORD old = 0;
    if (unprotect && !VirtualProtect(slot, sizeof(value), code ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE, &old)) {
        return false;
    }
    InterlockedExchangePointer(static_cast<void* volatile*>(slot), reinterpret_cast<void*>(value));
    DWORD ignored = 0;
    if (unprotect) VirtualProtect(slot, sizeof(value), old, &ignored);
    if (code) FlushInstructionCache(GetCurrentProcess(), slot, sizeof(value));
    return true;
}

// How often a request asks the threads again to leave the bytes it changes
// (or to be stopped at all): at once a few times, then a millisecond apart.
constexpr int kWindowAttempts = 40;
constexpr int kWindowAttemptsAtOnce = 8;

// The memory of this process. Executable memory and trampolines are never
// freed, also when it ends (tests): a thread may still be in them.
class ProcessMemory final : public ChangeMemory {
public:
    ProcessMemory(uintptr_t image_base, size_t image_size) : image_base_(image_base), image_size_(image_size) {}

    bool readable(uintptr_t address, size_t size) const override { return page_readable(address, size); }
    bool executable(uintptr_t address) const override { return page_executable(address); }
    void* allocate_near(size_t size) override;
    bool allocated_near(uintptr_t address) const override {
        for (const Arena& a : arenas_) {
            const auto begin = reinterpret_cast<uintptr_t>(a.base);
            if (address >= begin && address - begin < a.size) return true;
        }
        return false;
    }
    void flush(const void* code, size_t size) override { FlushInstructionCache(GetCurrentProcess(), code, size); }
    TrampolineError make_trampoline(uintptr_t address, const uint8_t* entry, const void*& made, int& code) override;
    Trampoline trampoline(const void* made) const override {
        const auto* hook = static_cast<const safetyhook::InlineHook*>(made);
        return {hook->trampoline().data(), hook->trampoline().size(), hook->original_bytes().data(),
                hook->original_bytes().size()};
    }
    bool fill_trampoline(const void* made, size_t at, const uint8_t* bytes, size_t size) override {
        const auto& trampoline = static_cast<const safetyhook::InlineHook*>(made)->trampoline();
        if (at > trampoline.size() || size > trampoline.size() - at) return false;
        std::memcpy(trampoline.data() + at, bytes, size);
        FlushInstructionCache(GetCurrentProcess(), trampoline.data() + at, size);
        return true;
    }
    WriteResult apply(const WritePlan& plan, bool stop_threads) override;
    void walk_threads(bool system) override { window_.walk_threads(system); }

private:
    struct Arena {
        uint8_t* base;
        size_t used;
        size_t size;
    };
    uintptr_t image_base_;
    size_t image_size_;
    std::vector<Arena> arenas_;
    ThreadWindow window_;  // the room a request's window needs, made before it
    std::vector<Range> ranges_;
};

// SafetyHook only builds the trampoline: the hook starts disabled and stays
// so, and the registry's plan writes the jump (design §8.4).
TrampolineError ProcessMemory::make_trampoline(uintptr_t address, const uint8_t* entry, const void*& made,
                                               int& code) {
    code = 0;
    auto created = safetyhook::InlineHook::create(reinterpret_cast<void*>(address), const_cast<uint8_t*>(entry),
                                                  safetyhook::InlineHook::StartDisabled);
    if (!created) {
        using E = safetyhook::InlineHook::Error;
        code = static_cast<int>(created.error().type);
        switch (created.error().type) {
        case E::BAD_ALLOCATION: return TrampolineError::NoMemory;
        case E::FAILED_TO_DECODE_INSTRUCTION:
        case E::SHORT_JUMP_IN_TRAMPOLINE:
        case E::IP_RELATIVE_INSTRUCTION_OUT_OF_RANGE:
        case E::UNSUPPORTED_INSTRUCTION_IN_TRAMPOLINE:
        case E::NOT_ENOUGH_SPACE: return TrampolineError::Unrelocatable;
        default: return TrampolineError::Other;
        }
    }
    // SafetyHook frees a trampoline with its hook: the hook is kept for good.
    made = new safetyhook::InlineHook(std::move(*created));
    return TrampolineError::None;
}

// A plan of one atomic store is made as it is: no thread can see half of it.
// Any other is made in one window, with the other threads stopped, so no
// thread runs between two of its writes: one that enters any changed site
// afterwards finds the whole request, and one that stood inside the stolen
// bytes of a jump that went in goes on in the trampoline's copy of them.
WriteResult ProcessMemory::apply(const WritePlan& plan, bool stop_threads) {
    // Plain arrays: inside the window nothing may take a lock, and a debug
    // build's container iterators take the runtime's.
    const WritePlan::Code* const code = plan.code;
    const size_t n_code = plan.n_code;
    const WritePlan::Slot* const slots = plan.slots;
    const size_t n_slots = plan.n_slots;
    const WritePlan::Store* const stores = plan.stores;
    const size_t n_stores = plan.n_stores;
    // Stores that cannot fail, in the plan's order.
    const auto store = [=] {
        for (size_t i = 0; i < n_stores; ++i) InterlockedExchangePointer(stores[i].cell, stores[i].value);
    };
    if (n_code == 0 && n_slots + n_stores <= 1) {
        if (n_slots == 0) {
            store();
        } else if (!store_pointer(slots[0].address, slots[0].value)) {
            return {WriteFailure::Memory, 0};
        }
        return {};
    }
    if (!stop_threads) {
        // The caller found that the threads cannot be stopped and planned only
        // stores: each is whole by itself.
        if (n_code + n_slots != 0) return {WriteFailure::Threads, 0};
        store();
        return {};
    }
    ranges_.clear();
    ranges_.reserve(n_code + n_slots);
    for (size_t i = 0; i < n_code; ++i) {
        ranges_.push_back({code[i].address, code[i].size, code[i].inside, code[i].moved_to});
    }
    for (size_t i = 0; i < n_slots; ++i) {
        ranges_.push_back({slots[i].address, sizeof(uintptr_t), WritePlan::Inside::Stays, 0});
    }
    const Range* const ranges = ranges_.data();
    const size_t n_ranges = ranges_.size();
    Pages pages;  // writable until this request returns, after the window
    size_t failed = 0;
    if (!pages.unprotect(ranges, n_ranges, failed)) return {WriteFailure::Memory, failed};
    bool more_threads = false;
    for (int attempt = 0;;) {
        window_.prepare(more_threads);
        more_threads = false;
        const ThreadWindow::Outcome outcome = window_.open(ranges, n_ranges, failed);
        if (outcome == ThreadWindow::Outcome::Open) break;
        if (outcome == ThreadWindow::Outcome::NoRoom) {
            more_threads = true;
            continue;
        }
        if (outcome == ThreadWindow::Outcome::Protect && !pages.unprotect(ranges, n_ranges, failed)) {
            return {WriteFailure::Memory, failed};
        }
        if (++attempt == kWindowAttempts) {
            if (outcome == ThreadWindow::Outcome::Protect) return {WriteFailure::Memory, failed};
            if (n_ranges == 0) {
                // Only stores: each is whole by itself, so they are made with
                // the threads running rather than not at all.
                store();
                return {};
            }
            if (outcome == ThreadWindow::Outcome::Blocked) return {WriteFailure::Inside, failed};
            return {WriteFailure::Threads, 0};
        }
        if (attempt < kWindowAttemptsAtOnce) {
            SwitchToThread();
        } else {
            Sleep(1);
        }
    }
    // The window is open: only writes to memory until it closes.
    for (size_t i = 0; i < n_code; ++i) {
        std::memcpy(reinterpret_cast<void*>(code[i].address), code[i].bytes, code[i].size);
    }
    for (size_t i = 0; i < n_slots; ++i) {
        InterlockedExchangePointer(reinterpret_cast<void* volatile*>(slots[i].address),
                                   reinterpret_cast<void*>(slots[i].value));
    }
    store();
    for (size_t i = 0; i < n_code; ++i) {
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void*>(code[i].address), code[i].size);
    }
    window_.close();
    return {};
}

void* ProcessMemory::allocate_near(size_t size) {
    size = (size + 15) & ~static_cast<size_t>(15);
    if (size == 0 || size > 0x10000) return nullptr;
    for (auto& a : arenas_) {
        if (a.size - a.used >= size) {
            void* p = a.base + a.used;
            a.used += size;
            return p;
        }
    }
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const uintptr_t granularity = info.dwAllocationGranularity;
    const uintptr_t span = 0x7FF00000;  // stay within rel32 reach of the whole image
    const uintptr_t low = image_base_ > span ? ((image_base_ - span) & ~(granularity - 1)) : granularity;
    const uintptr_t high = image_base_ + image_size_ + span - 0x10000;
    // Try above the image first, then below.
    for (int direction = 0; direction < 2; ++direction) {
        uintptr_t candidate = direction == 0 ? ((image_base_ + image_size_ + granularity - 1) & ~(granularity - 1))
                                             : ((image_base_ - granularity) & ~(granularity - 1));
        while (candidate >= low && candidate <= high) {
            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQuery(reinterpret_cast<void*>(candidate), &mbi, sizeof(mbi)) == 0) break;
            if (mbi.State == MEM_FREE) {
                void* block = VirtualAlloc(reinterpret_cast<void*>(candidate), 0x10000, MEM_RESERVE | MEM_COMMIT,
                                           PAGE_EXECUTE_READWRITE);
                if (block != nullptr) {
                    arenas_.push_back({static_cast<uint8_t*>(block), size, 0x10000});
                    std::memset(static_cast<uint8_t*>(block) + size, 0xCC, 0x10000 - size);
                    return block;
                }
            }
            if (direction == 0) {
                candidate = (reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize + granularity - 1) &
                            ~(granularity - 1);
            } else {
                if (candidate < granularity) break;
                candidate -= granularity;
            }
        }
    }
    return nullptr;
}

}  // namespace

std::unique_ptr<ChangeMemory> make_process_memory(uintptr_t image_base, size_t image_size) {
    return std::make_unique<ProcessMemory>(image_base, image_size);
}

// Each page the bytes cover is unprotected and restored on its own:
// VirtualProtect answers only the first page's old protection, so one call
// over a range that crosses into a page of another kind (.rdata into .data)
// gave the later pages the first one's protection when it restored them.
bool write_memory(void* address, const void* data, size_t size) {
    if (size == 0) return true;
    constexpr uintptr_t kPage = 0x1000;
    const uintptr_t start = reinterpret_cast<uintptr_t>(address);
    const uintptr_t end = start + size;
    struct Page {
        uintptr_t from;
        size_t size;
        DWORD old;
    };
    std::vector<Page> pages;
    const auto restore = [&] {
        for (const Page& page : pages) {
            DWORD ignored = 0;
            VirtualProtect(reinterpret_cast<void*>(page.from), page.size, page.old, &ignored);
        }
    };
    for (uintptr_t from = start; from < end;) {
        const uintptr_t to = std::min(end, (from & ~(kPage - 1)) + kPage);
        DWORD old = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(from), to - from, PAGE_EXECUTE_READWRITE, &old)) {
            restore();
            return false;
        }
        pages.push_back({from, static_cast<size_t>(to - from), old});
        from = to;
    }
    std::memcpy(address, data, size);
    restore();
    FlushInstructionCache(GetCurrentProcess(), address, size);
    return true;
}

}  // namespace anvil
