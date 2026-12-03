// The Manager's side of the Plugins tab's view model (ADR 0013, point 9):
// builds the model's snapshot from what `anvil game` found in the folder,
// anvil.toml and the players' settings files, and keeps beside each plugin
// what the Manager needs to draw and write it (its manifest, schema and
// values, its folder or its mod).
#pragma once

#include "cli/game.hpp"
#include "core/discovery.hpp"
#include "core/last_start.hpp"
#include "core/manifest.hpp"
#include "core/settings.hpp"
#include "ui/plugin_model.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace anvil::manager {

struct PluginSource {
    std::string folder;                      // in anvil/plugins; "" for a plugin from a mod
    const cli::GameModPlugin* mod = nullptr; // into the report the snapshot was built from
    std::optional<Manifest> manifest;
    bool standard = false;                   // comes with Anvil
    std::optional<SettingsFile> schema;
    std::vector<SettingValue> values;        // saved, one per setting of `schema`
    std::filesystem::path player_file;       // anvil/data/<id>/settings.toml
    std::string settings_error;              // the plugin's settings.toml cannot be read
    std::vector<std::string> settings_warnings;  // lines of the player's file that were ignored
    std::optional<std::string> player_text;      // the player's file as read (nullopt: missing or unreadable)
    // ADR 0015: what Automatic gives for the mod set (the start plan's), for
    // a plugin with a profile selector; `values` are then the custom set.
    std::string automatic;
};

struct PluginsSnapshot {
    anvil::ui::Snapshot model;
    std::vector<PluginSource> sources;  // one per model.plugins, same order
};

// `text(folder, english)` gives a plugin's text in the player's language.
using PluginText = std::function<std::string(const std::filesystem::path&, const std::string&)>;

// The plugins of anvil/plugins in discovery order, then those of enabled
// mods, each with the verdict of the report's start plan (ADR 0014) and its
// switches as that plan applies anvil.toml. Nothing waits for the next start
// until the core's start record is read.
PluginsSnapshot build_plugins_snapshot(const std::filesystem::path& game_dir, const cli::GameReport& report,
                                       const std::vector<std::string>& standard_plugins, const PluginText& text);

// The canonical text of a value, as the model compares values.
std::string value_text(const Setting& setting, const SettingValue& value);

// Applies one setting edit of the model to `source`'s values: the edit's
// value is the canonical text of a value (the default, the saved one, or the
// last start's for Undo), read as the player's settings.toml would hold it.
bool apply_setting_edit(PluginSource& source, const anvil::ui::Edit& edit, std::string& error);

// ADR 0015: the values the next start reads (`values` under Custom, the
// profile's otherwise), and the switch to Custom from the profile (point 11).
std::vector<SettingValue> next_values(const PluginSource& source);
void to_custom(PluginSource& source);

// Reads `source`'s player file again into its values and `plugin`'s saved
// values: another entry of the plugin's id wrote it (settings_read_only).
void reread_player_settings(PluginSource& source, anvil::ui::PluginSnap& plugin);

// What is in effect, from the record of the last start (ADR 0013, point 8):
// its anvil.toml lists, its approvals and its settings' values.
void apply_last_start(PluginsSnapshot& snapshot, const LastStart& last);

}  // namespace anvil::manager
