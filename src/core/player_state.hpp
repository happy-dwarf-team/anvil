// A player's choices for one plugin as layers (ADR 0023): the player's file
// (anvil/data/<id>/settings.toml) in either format, the module lists of
// anvil.toml as pins, and the values and module switches in effect over the
// settings profile and the plugin's defaults.
//
// Reading only. Nothing here writes a file: a format 1 file (every file a
// released Anvil wrote) is read as the Anvil that wrote it meant it, and the
// result is the state a migration would write.
#pragma once

#include "discovery.hpp"
#include "manifest.hpp"
#include "playset.hpp"
#include "profiles.hpp"
#include "retired_move.hpp"
#include "settings.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil {

// The format these rules write. A file without kPlayerFormatKey is format 1.
inline constexpr int64_t kPlayerFileFormat = 2;
// The reserved names of the player's file. Each has a dash, which a setting's
// name cannot ([a-z][a-z0-9_]*), so none can be a setting.
inline constexpr std::string_view kPlayerFormatKey = "anvil-format";
inline constexpr std::string_view kModuleSwitchKey = "module-switch";  // module-switch.<module id> = bool
inline constexpr std::string_view kSetAsideKey = "set-aside";          // set-aside.value.<name>, set-aside.module-switch.<id>
inline constexpr std::string_view kSetAsideValueKey = "value";
inline constexpr std::string_view kDroppedPinsKey = "dropped-pins";    // module ids

// Choices that say something about some settings and modules and nothing
// about the rest: the player's own entries, or what is set aside.
struct ChoiceLayer {
    std::vector<std::optional<SettingValue>> values;  // by setting id; never the selector's
    std::vector<std::optional<bool>> modules;         // by [[modules]] index: on or off
    size_t count() const;
    bool empty() const { return count() == 0; }
    bool operator==(const ChoiceLayer&) const = default;
};

// A retired setting's value in its `ironman` or `multiplayer` list (ADR 0013,
// point 4): an opt-in of its module that waits in the player's file until
// anvil.toml holds it (ADR 0023, point 11).
struct RetiredGrant {
    std::string name;    // the retired setting
    std::string module;  // its module's id
    std::string value;   // as the file wrote it
    bool ironman = false;
    bool multiplayer = false;
    bool operator==(const RetiredGrant&) const = default;
};

// The player's file as it is on disk, in terms of the plugin's settings and modules.
struct PlayerFile {
    enum class Read {
        Missing,
        Ok,
        Unreadable,  // it exists and cannot be read (locked, no access, too large)
        Invalid,     // it does not parse, or its format key is not a format
        Newer,       // a format above kPlayerFileFormat
    };
    Read read = Read::Missing;
    int64_t format = 1;
    // The selector's line: "" without one (or with a value that is not a
    // profile), else "auto", a profile's id or "custom".
    std::string selector;
    ChoiceLayer own;                       // the top-level values; format 2: the module-switch lines
    std::optional<ChoiceLayer> set_aside;  // format 2
    std::vector<std::string> dropped_pins;  // format 2: module ids
    // Values of retired settings, in file order (as plan_retired_move reads them).
    std::vector<RetiredMove::Item> retired;
    // One per entry that was not used (a line of the file, then why), as
    // parse_player_settings words them; one for a file that was not read.
    std::vector<std::string> warnings;

    // False: the file is there and Anvil does not know what it holds. The
    // layers underneath apply, and nothing rewrites it.
    bool usable() const { return read == Read::Missing || read == Read::Ok; }
};

// `text`: the file's text, nullopt when there is none.
PlayerFile parse_player_file(const SettingsFile& schema, const Manifest& manifest, const std::optional<std::string>& text);
// From disk, as load_player_settings reads it (a byte order mark is dropped;
// a file that exists and cannot be read is Unreadable).
PlayerFile load_player_file(const SettingsFile& schema, const Manifest& manifest, const std::filesystem::path& file);

// What decides a plugin's choices besides its own files.
struct PlayerInputs {
    // anvil.toml: its enabled_modules and disabled_modules are pins.
    const AnvilSettings* lists = nullptr;
    // The plugin's entries of retired-moved.toml (releases before ADR 0023):
    // such a value is in anvil.toml already and is not applied again.
    const std::vector<MovedRetired>* recorded = nullptr;
    // last-start.toml says the last start was an Anvil before 1.29. It
    // matters for one case: a plugin with a selector, no file and list
    // entries, which 1.28 held as a custom set that was not in use.
    bool earlier_start = false;
    // The enabled mods, for what Automatic gives.
    const std::vector<PlaysetMod>* mods = nullptr;
};

// The player's choices for one plugin, whatever shape the files had.
struct PlayerState {
    bool has_selector = false;  // the plugin declares a profile selector
    // False: the player's file was not read (PlayerFile::usable). Nothing of
    // the player's own applies, and an edit is refused.
    bool usable = true;
    // The file on disk is not format 2, or holds something the next write
    // rewrites (a retired switch): saving this state migrates it.
    bool migrates = false;
    // The profile under the player's layer as saved: "auto" or a profile's
    // id; "" without a selector.
    std::string base;
    ChoiceLayer own;
    std::optional<ChoiceLayer> set_aside;
    // By [[modules]] index: the entries of anvil.toml that count.
    std::vector<std::optional<bool>> pins;
    // Module ids whose entries in anvil.toml do not count: the file's
    // dropped-pins, and those this reading drops (a retired value replaced
    // the entry, or 1.28 held it as part of a copy of a profile).
    std::vector<std::string> dropped_pins;
    std::vector<RetiredGrant> grants;
    // What Automatic gives for the mod set (resolve_automatic), with the
    // mod that chose it and the mods outside a range.
    ProfileResolution automatic;
    std::vector<std::string> warnings;  // the file's

    // The player's layer: own entries and pins.
    size_t own_count() const;
    bool has_own() const { return own_count() != 0; }
};

PlayerState read_player_state(const SettingsFile& schema, const Manifest& manifest, const PlayerFile& file,
                              const PlayerInputs& inputs);

// Where a value or a switch in effect comes from, lowest first.
enum class ChoiceFrom : uint8_t {
    Default,  // the plugin's (settings.toml, [[modules]])
    Profile,  // the profile underneath names it
    Own,      // the player's own entry in the plugin's file
    Pin,      // an entry of anvil.toml (modules only)
};

// The values and switches in effect at the next start, and what the apps say
// about the profile: which one, and in how many places the player differs.
struct EffectiveChoices {
    // nullopt without a selector. `selected` and `resolved` are "custom"
    // exactly when the player's layer is not empty (ADR 0023, point 3), or
    // when the selector's variable says so.
    std::optional<ProfileResolution> profile;
    std::string base;        // "auto" or a profile's id, as saved
    std::string underneath;  // the profile under the player's layer: an id
    size_t own = 0;          // entries of the player's layer
    size_t differs = 0;      // those that differ from the profile underneath now
    bool has_set_aside = false;
    // By setting id. The selector's slot holds the option of `resolved`.
    std::vector<SettingValue> values;
    std::vector<ChoiceFrom> value_from;
    // By [[modules]] index.
    std::vector<bool> modules_on;
    std::vector<ChoiceFrom> module_from;
};

// `environment`: ANVIL_<ID>_<SELECTOR> for one start (nullopt: none). A
// profile's id or "auto" gives that profile without the player's layer;
// "custom" gives the player's layer, or what is set aside when the layer is
// empty. Other ANVIL_<ID>_<NAME> variables are PluginSettings' to apply.
EffectiveChoices effective_choices(const SettingsFile& schema, const Manifest& manifest, const PlayerState& state,
                                   const std::optional<std::string>& environment = std::nullopt);

}  // namespace anvil
