#pragma once

// Catalog plugins updated while the game ran (ADR 0026 point 10, spec §7):
// staged in anvil/plugins/.staged/<id>/ and swapped in by the core at the
// next start, before its plugin inventory.
#include <filesystem>
#include <string>
#include <vector>

namespace anvil::update {

inline constexpr const char* kStagedFolder = ".staged";

// anvil/plugins/.staged below the anvil folder.
std::filesystem::path staged_plugins_dir(const std::filesystem::path& anvil_dir);
// anvil/data/anvil/replaced: where a replaced plugin folder goes.
std::filesystem::path replaced_plugins_dir(const std::filesystem::path& anvil_dir);

// A plugin whose installed folder was moved aside and could not be put back:
// it is missing for this start.
struct LostPlugin {
    std::string id;
    std::filesystem::path old_copy;  // anvil/data/anvil/replaced/<id>-<version>
};

struct SwapResult {
    std::vector<std::string> swapped;  // ids now in anvil/plugins from .staged
    std::vector<std::string> failed;   // ids left as they were: the installed copy loads
    std::vector<std::string> dropped;  // staged for a plugin that is no longer installed: removed
    std::vector<LostPlugin> lost;      // neither copy is in anvil/plugins
    std::vector<std::string> log;      // both moves of each, or why not, for anvil.log
};

// For each anvil/plugins/.staged/<id>/ (a valid plugin id, a real folder
// with a plugin.toml whose id is <id>) of an installed plugin: moves
// anvil/plugins/<id> to anvil/data/anvil/replaced/<id>-<its version>/
// (replacing an older copy of that name), then .staged/<id> to
// anvil/plugins/<id>. A move that fails puts the installed folder back. An
// update staged for a plugin with no anvil/plugins/<id> (the player removed
// it after the update was staged) is removed, never installed. An empty
// .staged goes.
SwapResult swap_staged_plugins(const std::filesystem::path& anvil_dir);

}  // namespace anvil::update
