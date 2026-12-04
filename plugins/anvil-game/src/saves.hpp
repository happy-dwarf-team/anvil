// anvil-game.save and anvil-game.load: what the hooks on the game's save and
// load functions see, kept until the main thread publishes it after an outer
// frame. The hooks read the game's arguments before calling the game (guarded
// reads only) and add its answer after; nothing here calls the game.
#pragma once

#include <anvil/anvil_game.h>

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace anvil_game {

struct SaveSeen {
    std::string name;  // the game's text, as the save was named
    std::uint32_t flags = 0;  // ANVIL_GAME_SAVE_*
    std::uint32_t status = 0;  // 0 written, else the game's reason
};

struct LoadSeen {
    std::string name;  // the game's text, the file as the game opened it
    bool loaded = false;
};

// The save's parameters (the game's own struct, 0x48 bytes): its name, a
// std::string at +0, then one byte each for ironman (+0x20), cloud (+0x21),
// compress (+0x22), binary (+0x23), backup (+0x24) and autosave (+0x25).
// False when a read faults or the name is not a string.
bool read_save_parameters(std::uintptr_t parameters, SaveSeen& out);

// The loader's source file (a reference at +0) and that file's name, a
// std::string at +0x18. False when a read faults or the name is not a string.
bool read_load_file(std::uintptr_t loader, LoadSeen& out);

// One entry per save or load in the order the game made them, from any thread.
class SaveLoadQueue {
public:
    struct Entry {
        bool save = false;
        SaveSeen saved;
        LoadSeen loaded;
    };

    void add(SaveSeen seen);
    void add(LoadSeen seen);
    // Everything queued so far, oldest first; the queue is left empty.
    std::vector<Entry> take();

private:
    static constexpr std::size_t kMaxQueued = 64;  // more between two outer frames are dropped
    std::mutex mutex_;
    std::vector<Entry> entries_;
};

}  // namespace anvil_game
