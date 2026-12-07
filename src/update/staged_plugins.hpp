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

struct SwapResult {
    std::vector<std::string> swapped;  // ids now in anvil/plugins from .staged
    std::vector<std::string> failed;   // ids left as they were
    std::vector<std::string> log;      // both moves of each, or why not, for anvil.log
};

// For each anvil/plugins/.staged/<id>/ (a valid plugin id, a real folder
// with a plugin.toml): moves anvil/plugins/<id> to
// anvil/data/anvil/replaced/<id>-<its version>/ (replacing an older copy of
// that name), then .staged/<id> to anvil/plugins/<id>. A move that fails
// leaves both folders as they were. An empty .staged goes.
SwapResult swap_staged_plugins(const std::filesystem::path& anvil_dir);

}  // namespace anvil::update
