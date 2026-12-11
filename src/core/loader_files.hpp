// The version.dll files of a game folder that Anvil shares with EU4 Harmony
// (design §2, "Anvil and Harmony"): both are loaded through a version.dll next
// to eu4.exe, so one of them runs at a time. The other's file waits beside it,
// parked as version.dll.anvil or version.dll.harmony, and a switch renames the
// two. Both tell a file by the ProductName of its version resource. Windows and
// the C++ library only: the overlay, the updater and the Manager use it
// without the rest of the core.
#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace anvil::loaders {

enum class Loader { Anvil, Harmony };

// "Anvil" or "Harmony": the ProductName, and the name a player reads.
const char* name(Loader loader);

// Whose `dll` is, by its ProductName; nullopt for a file that is not there,
// cannot be read or is another mod's. A Harmony before 1.3.5 names no product,
// so it is another mod's.
std::optional<Loader> loader_of(const std::filesystem::path& dll);

// "version.dll.anvil", "version.dll.harmony".
const char* parked_name(Loader loader);

// Whether `loader`'s file waits parked in `game_dir`: the file is there and it is that loader's.
bool parked(const std::filesystem::path& game_dir, Loader loader);

struct SwitchResult {
    bool ok = false;
    bool denied = false;      // Windows refused access to the game folder
    unsigned long code = 0;   // the Windows error, 0 when `error` says it all
    std::string error;        // English, for anvil.log
};

// Makes `to`, which must be parked, the version.dll of `game_dir`: the other
// loader's version.dll is parked (over an older file of its own there), then
// `to`'s takes its place. A second rename that fails puts the first back. Both
// files may be in use: Windows lets a loaded DLL be renamed, and the game keeps
// the one it loaded until it ends. Refused when version.dll is not the other
// loader's, when another mod's file has a name the switch needs, and while an
// Anvil update works on the folder (after `wait_ms`).
SwitchResult switch_to(const std::filesystem::path& game_dir, Loader to, unsigned long wait_ms = 1000);

}  // namespace anvil::loaders
