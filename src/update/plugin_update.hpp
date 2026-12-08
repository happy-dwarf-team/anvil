#pragma once

// A catalog plugin's update while the game runs (ADR 0026 point 10, spec §7):
// the catalog's updates for a game folder, and staging one of them in
// anvil/plugins/.staged/<id>/, which the core swaps in at the next start
// (swap_staged_plugins). The running game keeps the plugin it loaded.
//
// The checks are the ones a plugin install makes (ADR 0002, design §15): the
// zip has the pinned size and SHA-256, passes the zip checks, and its
// plugin.toml names the pinned id and version. The start that swaps it in
// checks the plugin as it checks every plugin. An update never installs a
// plugin: only an id with a folder in anvil/plugins is staged.
#include "catalog/catalog.hpp"
#include "update/fetch.hpp"
#include "update/outcome.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace anvil::update {

// One update the catalog offers for this game folder.
struct PluginUpdate {
    const catalog::CatalogPlugin* plugin = nullptr;
    std::string installed;  // the version in anvil/plugins/<id>
    bool staged = false;    // .staged/<id> holds the pinned version already: it comes in at the next start
};

// The (id, version) of each plugin folder in anvil/plugins (dot folders such
// as .staged left out), from their plugin.toml; a version it cannot read is "".
std::vector<std::pair<std::string, std::string>> installed_plugins(const std::filesystem::path& anvil_dir);

// The catalog's updates for anvil/plugins, as the Manager counts them
// (ADR 0006: installed at an older version than the pin, which `build` and
// `anvil_version` can run; "" for either when unknown), in the catalog's order.
std::vector<PluginUpdate> plugin_updates(const catalog::Catalog& catalog, const std::filesystem::path& anvil_dir,
                                         std::string_view build, std::string_view anvil_version);

struct PluginStageResult : Outcome {
    std::filesystem::path folder;  // anvil/plugins/.staged/<id>, when ok()
    std::vector<std::string> log;  // for anvil.log
};

// Downloads the pinned zip of `plugin` to anvil/data/anvil/update/, checks it,
// unpacks its plugin folder (the shallowest plugin.toml's, as the Manager's
// install takes it) beside it and moves that to anvil/plugins/.staged/<id>,
// replacing an update staged before. The zip goes afterwards.
// error: FileError when the plugin is not installed in anvil/plugins (or a
// file operation failed), the download's errors (Offline, DownloadFailed,
// HashMismatch, Cancelled), ZipRefused (no plugin.toml, more than one, or the
// zip checks), ManifestMismatch (another id or version than the pin's),
// WriteDenied, DiskFull.
PluginStageResult stage_plugin_update(const std::filesystem::path& game_dir, const catalog::CatalogPlugin& plugin,
                                      const Fetch& fetch, const Progress& progress = {},
                                      const Cancelled& cancelled = {});

}  // namespace anvil::update
