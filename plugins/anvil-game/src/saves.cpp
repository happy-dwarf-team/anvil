#include "saves.hpp"

#include <windows.h>

#include <cstddef>
#include <cstring>
#include <utility>

namespace anvil_game {

namespace {

constexpr std::uint64_t kMaxName = 4096;  // a longer name is taken as garbage

constexpr std::uintptr_t kSaveName = 0x0;
constexpr std::uintptr_t kSaveFlags = 0x20;  // ironman, cloud, compress, binary, backup, autosave
constexpr std::uintptr_t kFileName = 0x18;

// Reads only (docs/design.md, "Faults"). No objects with destructors here:
// the body runs under __try.
bool guarded_read(std::uintptr_t address, void* out, std::size_t size) {
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(address), size);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                                  : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

// MSVC std::string: a 16-byte buffer or a pointer, its length at +0x10, its capacity at +0x18.
bool read_game_string(std::uintptr_t address, std::string& out) {
    AnvilGameString raw{};
    static_assert(sizeof(raw) == 0x20);
    if (address == 0 || !guarded_read(address, &raw, sizeof raw)) return false;
    if (raw.length > raw.capacity || raw.length > kMaxName || raw.capacity < 15) return false;
    if (raw.capacity < 16) {
        out.assign(raw.text.buffer, static_cast<std::size_t>(raw.length));
        return true;
    }
    out.resize(static_cast<std::size_t>(raw.length));
    return out.empty() || guarded_read(reinterpret_cast<std::uintptr_t>(raw.text.pointer), out.data(), out.size());
}

}  // namespace

bool read_save_parameters(std::uintptr_t parameters, SaveSeen& out) {
    std::uint8_t flags[6] = {};
    if (parameters == 0 || !guarded_read(parameters + kSaveFlags, flags, sizeof flags)) return false;
    if (!read_game_string(parameters + kSaveName, out.name)) return false;
    out.flags = 0;
    if (flags[0] != 0) out.flags |= ANVIL_GAME_SAVE_IRONMAN;
    if (flags[1] != 0) out.flags |= ANVIL_GAME_SAVE_CLOUD;
    if (flags[2] != 0) out.flags |= ANVIL_GAME_SAVE_COMPRESSED;
    if (flags[3] != 0) out.flags |= ANVIL_GAME_SAVE_BINARY;
    if (flags[5] != 0) out.flags |= ANVIL_GAME_SAVE_AUTOSAVE;
    return true;
}

bool read_load_file(std::uintptr_t loader, LoadSeen& out) {
    std::uintptr_t file = 0;
    if (loader == 0 || !guarded_read(loader, &file, sizeof file) || file == 0) return false;
    return read_game_string(file + kFileName, out.name);
}

void SaveLoadQueue::add(SaveSeen seen) {
    std::lock_guard lock(mutex_);
    if (entries_.size() >= kMaxQueued) return;
    Entry e;
    e.save = true;
    e.saved = std::move(seen);
    entries_.push_back(std::move(e));
}

void SaveLoadQueue::add(LoadSeen seen) {
    std::lock_guard lock(mutex_);
    if (entries_.size() >= kMaxQueued) return;
    Entry e;
    e.loaded = std::move(seen);
    entries_.push_back(std::move(e));
}

std::vector<SaveLoadQueue::Entry> SaveLoadQueue::take() {
    std::lock_guard lock(mutex_);
    return std::exchange(entries_, {});
}

}  // namespace anvil_game
