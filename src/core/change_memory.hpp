#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace anvil {

// The seam between the change registry and the process it changes (design
// §8.6).
//
// The registry (changes.hpp) is the model: which changes exist, how they chain
// and what every site should hold. It reads the game's bytes, fills the stubs
// it was given memory for and writes a new link's own `next` or `previous`
// (§8.1): no thread reaches those before the request is made. Whatever the
// game's threads already run or read it never writes; it changes no page's
// protection, stops no thread and allocates no executable memory. Each
// request becomes one WritePlan, and a ChangeMemory makes it: ProcessMemory
// in the game, with the other threads stopped (§8.4); in a test, one that
// records the plan or refuses it.

// One request's writes: made together, or not at all.
struct WritePlan {
    // What happens to a thread that stands inside the bytes of a code write,
    // past their first byte (a thread at the first byte runs the new bytes
    // from their start):
    enum class Inside : uint8_t {
        Blocks,  // the request waits for it to leave: the bytes it would go on in change under it
        Moves,   // it goes on at the same offset from `moved_to`: a jump goes in over the
                 // instructions it is in, and the site's trampoline holds their copy
        Stays,   // nothing: the bytes become again what it stood in (a jump comes out), or are data
    };
    // Bytes of the game: a site's jump or the bytes that come back, a patch.
    struct Code {
        uintptr_t address;
        size_t size;
        const uint8_t* bytes;
        Inside inside;
        uintptr_t moved_to;
    };
    // An aligned pointer of the game, in any memory, also read-only.
    struct Slot {
        uintptr_t address;
        uintptr_t value;
    };
    // An aligned pointer in writable memory that is not the game's: the target
    // of one of Anvil's stubs, the callback list of a context stub, a pointer
    // swap's `previous` in its plugin. Each store is atomic and cannot fail.
    struct Store {
        void* volatile* cell;
        void* value;
    };
    const Code* code = nullptr;
    size_t n_code = 0;
    const Slot* slots = nullptr;
    size_t n_slots = 0;
    const Store* stores = nullptr;  // made in this order: a list before the stub that leads to it
    size_t n_stores = 0;
};

enum class WriteFailure : uint8_t {
    None,
    Memory,   // a page cannot be made writable
    Inside,   // a thread stays inside bytes that change under it
    Threads,  // the other threads cannot be stopped
};

struct WriteResult {
    WriteFailure failure = WriteFailure::None;
    // The write that failed: the index of a code write, or n_code + the index
    // of a slot.
    size_t failed = 0;
};

// What a trampoline holds: the copy of the instructions a hook's jump
// overwrites, followed by the jump back and by a jump to the site's entry
// stub. Where the last of those instructions is a call, the registry writes
// a jump to the site's call stub over its copy (fill_trampoline). A
// trampoline lives as long as the process.
struct Trampoline {
    const uint8_t* code = nullptr;
    size_t size = 0;
    const uint8_t* stolen = nullptr;  // the bytes the jump overwrites, as they stood when it was made
    size_t stolen_size = 0;
};

enum class TrampolineError : uint8_t {
    None,
    NoMemory,       // no memory for it
    Unrelocatable,  // the stolen instructions cannot be copied elsewhere
    Other,
};

class ChangeMemory {
public:
    virtual ~ChangeMemory() = default;

    // Whether every byte of the range is committed, readable memory.
    virtual bool readable(uintptr_t address, size_t size) const = 0;
    virtual bool executable(uintptr_t address) const = 0;

    // `size` bytes of executable memory within rel32 reach of the whole image,
    // 16-byte aligned and never freed; nullptr when there is none. The
    // registry fills it before a plan leads any thread there, and says so
    // with flush().
    virtual void* allocate_near(size_t size) = 0;
    // Whether `address` lies in memory allocate_near() took from the system,
    // given out or not. For the crash writer: it neither allocates nor waits.
    virtual bool allocated_near(uintptr_t address) const = 0;
    virtual void flush(const void* code, size_t size) = 0;

    // A trampoline for a jump at `address` whose last jump leads to `entry`.
    // `made` names it from then on; it is never freed. `code` is the
    // implementation's own error number, for the log.
    virtual TrampolineError make_trampoline(uintptr_t address, const uint8_t* entry, const void*& made, int& code) = 0;
    // What the trampoline `made` holds. For the crash writer too: it neither
    // allocates nor waits.
    virtual Trampoline trampoline(const void* made) const = 0;
    // Writes `size` bytes at offset `at` of the trampoline `made`: for a fresh
    // one only, before any plan leads a thread to it. The registry ends the
    // copy of a call there with a jump to the site's call stub (design §8.3).
    // False when the bytes do not lie inside the trampoline.
    virtual bool fill_trampoline(const void* made, size_t at, const uint8_t* bytes, size_t size) = 0;

    // Makes every write of the plan, or none. With stop_threads false the
    // caller found that the threads cannot be stopped: a plan of stores alone
    // is made as it is, any other is refused with Threads.
    virtual WriteResult apply(const WritePlan& plan, bool stop_threads) = 0;

    // How apply() finds the other threads to stop: the system's own walk of
    // the process, or a snapshot taken before (ChangeRegistry::walk_threads).
    virtual void walk_threads(bool system) = 0;
};

// The memory of this process, for an image at [image_base, image_base +
// image_size).
std::unique_ptr<ChangeMemory> make_process_memory(uintptr_t image_base, size_t image_size);

// Writes to code/data pages with a temporary protection change and flushes the
// instruction cache. Returns false when the protection cannot be changed.
bool write_memory(void* address, const void* data, size_t size);

}  // namespace anvil
