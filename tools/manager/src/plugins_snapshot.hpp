// The Manager's side of the Plugins tab's view model (ADR 0013, point 9):
// builds the model's snapshot from what `anvil game` found in the folder,
// anvil.toml and the players' settings files, and keeps beside each plugin
// what the Manager needs to draw and write it (its manifest, schema and
// choices, its folder or its mod).
#pragma once

#include "cli/game.hpp"
#include "core/discovery.hpp"
#include "core/last_start.hpp"
#include "core/manifest.hpp"
#include "core/player_state.hpp"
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
    // The plugin's settings.toml, and an empty one for a plugin that declares
    // no settings file (its player's file can still hold its modules'
    // switches). nullopt while the file cannot be read or does not fit
    // plugin.toml (`settings_error`): the choices wait, as at a start.
    std::optional<SettingsFile> schema;
    // ADR 0023, with `schema`: the player's choices for the plugin as the files
    // hold them, and the values and switches they give at the next start. Both
    // are the core's (player_state_of, effective_choices); the Manager keeps no
    // rule of its own for a profile or for what counts as the player's own.
    std::optional<PlayerState> state;
    std::optional<EffectiveChoices> effective;
    std::filesystem::path player_file;       // anvil/data/<id>/settings.toml
    std::string settings_error;              // the plugin's settings.toml cannot be read
    std::vector<std::string> settings_warnings;  // lines of the player's file that were ignored
    std::optional<std::string> player_text;      // the player's file as read (nullopt: missing or unreadable)
};

struct PluginsSnapshot {
    anvil::ui::Snapshot model;
    std::vector<PluginSource> sources;  // one per model.plugins, same order
};

// `text(folder, english)` gives a plugin's text in the player's language.
using PluginText = std::function<std::string(const std::filesystem::path&, const std::string&)>;

// The plugins of anvil/plugins in discovery order, then those of enabled
// mods, each with the verdict of the report's start plan (ADR 0014), its
// switches as that plan applies anvil.toml and its choices as the next start
// reads them (ADR 0023). Nothing waits for the next start until the core's
// start record is read.
PluginsSnapshot build_plugins_snapshot(const std::filesystem::path& game_dir, const cli::GameReport& report,
                                       const std::vector<std::string>& standard_plugins, const PluginText& text);

// The canonical text of a value, as the model compares values.
std::string value_text(const Setting& setting, const SettingValue& value);

// The selector's value for one of its options ("auto", a profile's id,
// "custom") as the model compares values; "" for a name it does not have.
std::string selector_text(const Setting& selector, std::string_view option);

// One edit of the model as the core's change of the player's choices (ADR
// 0023, point 9): a setting's value, read as the player's settings.toml would
// hold it (the default, the saved one, what is underneath, or the last start's
// for Undo), or the switch of a module. nullopt with `error` for a plugin
// whose choices were not read, and for a setting, a value or a module it does
// not have. An opt-in and a plugin's own switch are lists of anvil.toml, not
// edits of this kind.
std::optional<PlayerEdit> player_edit_of(const PluginSource& source, const anvil::ui::Edit& edit, std::string& error);

// After a save of `source`'s state that changed only values of a plugin
// without a profile selector: what the next start reads now, without reading
// the folder again. Anything else that was saved (a module's switch, a
// profile, entries that left anvil.toml) changes what loads, and the folder is
// read again.
void show_saved_values(PluginSource& source, anvil::ui::PluginSnap& plugin);

// What is in effect, from the record of the last start (ADR 0013, point 8):
// its anvil.toml lists, its approvals, its settings' values and, from 1.29,
// each module's switch and the profile underneath (ADR 0023, point 14).
void apply_last_start(PluginsSnapshot& snapshot, const LastStart& last);

}  // namespace anvil::manager
