// The overlay's side of the Plugins tab's view model (ADR 0013, point 9): the
// snapshot built from anvil.control, and beside each plugin what the overlay
// needs to draw and write it (its settings' handles and types, its mod entry).
// The Manager builds the same snapshot from the files
// (tools/manager/src/plugins_snapshot.hpp).
#pragma once

#include "control_client.hpp"
#include "notices.hpp"
#include "core/trusted_list.hpp"
#include "ui/list_origin.hpp"
#include "ui/plugin_model.hpp"

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace overlay {

struct OverlaySetting {
    AnvilSetting id = 0;
    AnvilControlSetting info{};
    std::vector<std::pair<std::string, std::string>> options;  // enum: (name, label in the player's language)
};

struct OverlaySource {
    bool known = false;              // its plugin.toml was read: switches, modules and settings can be shown
    std::string refusal;             // the switch_state refusal of its own switch ("needed", ...)
    std::optional<size_t> mod;       // index into the mod rows it was built from
    std::optional<size_t> row;       // index into the plugin rows it was built from
    std::string authors;             // a plugin of anvil/plugins: plugin.toml's authors, for its facts line
    std::vector<OverlaySetting> settings;  // one per model settings, same order
};

struct OverlayPlugins {
    anvil::ui::Snapshot model;
    std::vector<OverlaySource> sources;  // one per model.plugins, same order
};

// What the team's list says (ADR 0016, design §14.2): the freshest copy of
// this run, the versions the player kept (withdrawn-kept.txt) and the folder
// hashes of the local plugins the list names in a withdrawal or a block, the
// only ones the overlay hashes.
struct ListFacts {
    std::shared_ptr<const anvil::trusted::List> list;  // null: no facts, the declared repository only
    anvil::ui::KeptHashes kept;
    std::map<std::string, std::string, std::less<>> local_hashes;  // id -> folder hash
};

// `standard` lists the ids of the plugins that come with Anvil.
OverlayPlugins build_overlay_plugins(const ControlClient& control, const AnvilControlStatus& status,
                                     const std::vector<PluginRow>& plugins, const std::vector<ModRow>& mods,
                                     const std::vector<std::string>& standard, const ListFacts& lists = {});

// The plugins the team's list warns about (anvil::ui::warned_origin), kept ones
// included, harmful first, then withdrawn for a security problem, then the rest.
// A plugin a hold keeps out is not among them: it has a notice of its own.
std::vector<ListWarning> list_warnings(const OverlayPlugins& plugins);

// The ids of the plugins that come with Anvil (the build's plugins/ folders).
std::vector<std::string> standard_plugin_ids();

}  // namespace overlay
