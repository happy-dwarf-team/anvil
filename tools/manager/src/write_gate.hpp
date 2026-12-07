#pragma once

#include <functional>
#include <string>

namespace anvil::manager {

// Whether the Manager may change its game folder now, and why not.
//
// While EU4 runs from a folder the overlay is the only writer of its files
// (ADR 0013 point 6); a start-up benchmark series starts and quits the game by
// itself; a step running as administrator and a read of the folder are still
// changing what the pages show. Every action that writes the folder asks here
// first, so the reason the player reads is the same for each of them.

// What keeps the Manager from changing the folder, the first that applies.
enum class WriteBlock {
    None,
    Series,       // a start-up benchmark series runs: EU4 starts and quits by itself
    GameRunning,  // EU4 runs from this folder: the overlay is its only writer
    Elevating,    // a step runs as administrator and may still change the folder
    Updating,     // the update card writes the Anvil this Manager carries (Forge 2 §6.4)
    Reading,      // the folder is being read again: the pages show the last read
    NoAnvil,      // no Anvil read in the folder: nothing to add a plugin to
};

// What the Manager knows of its folder, from its last look.
struct FolderActivity {
    bool series = false;
    bool game_running = false;  // as the last poll saw it, every 1.5 s
    bool elevating = false;
    bool updating = false;
    bool reading = false;
    // The folder's Anvil and its report are read. Only adding a plugin (a zip
    // dropped or downloaded) needs them; the other actions are not drawn without.
    bool anvil_read = true;
};

// What the pages may offer while they draw: the last look alone, no probe.
WriteBlock write_block(const FolderActivity& activity);

struct WriteCheck {
    WriteBlock block = WriteBlock::None;
    bool game_seen_now = false;  // the probe found the game the last poll had not seen
};

// What a click may change. The last poll may be 1.5 s old, so the game is
// looked for again through `game_runs_now` (the process list in the Manager)
// unless a series or the last poll already says why not.
WriteCheck check_write_now(const FolderActivity& activity, const std::function<bool()>& game_runs_now);

// The player's words for a block; empty for None.
std::string write_block_reason(WriteBlock block);

}  // namespace anvil::manager
