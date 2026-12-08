#pragma once

// Catalog plugins updated while the game ran (ADR 0026 point 10, spec §7):
// staged in anvil/plugins/.staged/<id>/ and swapped in by the core at the
// next start, before its plugin inventory.
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::update {

inline constexpr const char* kStagedFolder = ".staged";

// anvil/plugins/.staged below the anvil folder.
std::filesystem::path staged_plugins_dir(const std::filesystem::path& anvil_dir);
// anvil/data/anvil/replaced: where a replaced plugin folder goes.
std::filesystem::path replaced_plugins_dir(const std::filesystem::path& anvil_dir);

// A top-level `key = "..."` (a basic or literal string) of `folder`/plugin.toml,
// read line by line up to its first table; nullopt when there is none or the
// file cannot be read. Enough for `id` and `version`, without a TOML library.
std::optional<std::string> plugin_toml_string(const std::filesystem::path& folder, std::string_view key);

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
//
// `held` answers why the team holds a staged folder (ADR 0016 A2: its hash is
// blocked, or withdrawn as harmful, and the player did not overrule it), or ""
// when it does not. A held update is removed rather than swapped in: the start
// plan would skip it, and the installed copy would be gone from anvil/plugins.
using HeldFn = std::function<std::string(const std::filesystem::path& folder, const std::string& id)>;
SwapResult swap_staged_plugins(const std::filesystem::path& anvil_dir, const HeldFn& held = {});

}  // namespace anvil::update
