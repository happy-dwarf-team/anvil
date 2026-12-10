// A player's choices for one plugin as layers (ADR 0023): the player's file
// (anvil/data/<id>/settings.toml) in either format, the module lists of
// anvil.toml as pins, and the values and module switches in effect over the
// settings profile and the plugin's defaults.
//
// Nothing here touches a file but load_player_file, which reads one: a
// format 1 file (every file a released Anvil wrote) is read as the Anvil that
// wrote it meant it, a change is made to the state (apply_player_edit), and
// player_file_text is the file for a state. player_save.hpp carries a state
// out to the files.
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

// An entry of the player's file this copy of the plugin cannot use (ADR 0023,
// point 7): a name that is not a setting, a value that does not fit its
// setting, a module id the plugin does not declare, a switch that is not true
// or false. The value underneath applies, and every writer keeps the entry.
struct KeptEntry {
    std::string name;   // the setting's name or the module's id, as the file has it
    std::string value;  // as one TOML value: 3, "fast", [ 1, 2 ], { x = 1 }
    bool operator==(const KeptEntry&) const = default;
};

// Choices that say something about some settings and modules and nothing
// about the rest: the player's own entries, or what is set aside.
struct ChoiceLayer {
    std::vector<std::optional<SettingValue>> values;  // by setting id; never the selector's
    std::vector<std::optional<bool>> modules;         // by [[modules]] index: on or off
    std::vector<KeptEntry> kept_values;
    std::vector<KeptEntry> kept_modules;
    // The entries that apply. The kept ones do not count: a layer of them
    // alone is empty, and is still written.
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
// The same for a file as read_player_file_text read it (a byte order mark is
// dropped; a file that exists and cannot be read is Unreadable), and from disk.
PlayerFile player_file_of(const SettingsFile& schema, const Manifest& manifest, const PlayerFileText& file);
PlayerFile load_player_file(const SettingsFile& schema, const Manifest& manifest, const std::filesystem::path& file);

// What decides a plugin's choices besides its own files.
struct PlayerInputs {
    // anvil.toml: its enabled_modules and disabled_modules are pins.
    const AnvilSettings* lists = nullptr;
    // The plugin's entries of retired-moved.toml (releases before ADR 0023):
    // such a value is in anvil.toml already and is not applied again.
    const std::vector<MovedRetired>* recorded = nullptr;
    // last-start.toml says the last start was an Anvil before 1.29 and the
    // plugin had its selector at it (an entry in [profiles]). Then 1.28 held
    // the values of a file without a selector line, and the list entries, as
    // a custom set that was not in use (point 12). Without it they were in
    // effect, as for a plugin without a selector, and stay so (the amendment
    // of ADR 0023: a selector the plugin did not have at the last start).
    bool earlier_selector = false;
    // The enabled mods, for what Automatic gives.
    const std::vector<PlaysetMod>* mods = nullptr;
};

// The player's choices for one plugin, whatever shape the files had.
struct PlayerState {
    bool has_selector = false;  // the plugin declares a profile selector
    // False: the player's file was not read (PlayerFile::usable). Nothing of
    // the player's own applies, and an edit is refused.
    bool usable = true;
    // Why it was not read, when usable is false: a newer Anvil wrote it.
    bool newer = false;
    // The file exists. Once there is one it stays, marked with its format,
    // also when nothing is left for it to hold (point 7).
    bool on_disk = false;
    // The file on disk is not format 2, or holds something the next write
    // rewrites (a retired switch): saving this state migrates it.
    bool migrates = false;
    // A format 1 file without a selector line, of a plugin that has a
    // selector now, was read as for a plugin without one (see
    // PlayerInputs::earlier_selector). For the log.
    bool selector_is_new = false;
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
    // The files do not hold this state yet: the plugin's file is to be
    // written in format 2, entries are to leave anvil.toml, or a retired
    // value's opt-in is to reach it. save_player_state does all three.
    bool needs_write() const { return usable && (migrates || !dropped_pins.empty() || !grants.empty()); }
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
    // The layer underneath by itself: what each value and switch is without
    // the player's own entry or pin (the profile's, else the plugin's
    // default). Setting a value or a switch to it removes the own entry
    // (apply_player_edit), so it is what a reset goes back to.
    std::vector<SettingValue> under_values;
    std::vector<bool> under_modules;
};

// `environment`: ANVIL_<ID>_<SELECTOR> for one start (nullopt: none). A
// profile's id or "auto" gives that profile without the player's layer;
// "custom" gives the player's layer, or what is set aside when the layer is
// empty. Other ANVIL_<ID>_<NAME> variables are PluginSettings' to apply.
EffectiveChoices effective_choices(const SettingsFile& schema, const Manifest& manifest, const PlayerState& state,
                                   const std::optional<std::string>& environment = std::nullopt);

// The anvil.log line of a plugin's settings profile at a start, in the
// plugin's name: profile_log_line, and with choices of the player's own
// "settings profile Custom (3 own choices on Automatic: 'default')". "" for a
// plugin without a selector.
std::string choices_log_line(const SettingsFile& schema, const EffectiveChoices& choices);

// One change of a player's choices (ADR 0023, point 9). Both apps make every
// change of a plugin's file through apply_player_edit and save_player_state
// (player_save.hpp); a module's opt-ins and the plugin's own switch are lists
// of anvil.toml and are not edits of this kind.
struct PlayerEdit {
    enum class Kind {
        SetValue,       // `setting` to `value`; of the selector: ChooseProfile of that option
        ResetValue,     // the own value of `setting` goes
        SwitchModule,   // `module` to `on`
        ResetSwitch,    // the own switch of `module` and its pin go
        ChooseProfile,  // `profile`: "auto", a profile's id or "custom"
        ResetModule,    // the own values of the settings of `module` go
        ResetPlugin,    // the selector's line, the own entries, the pins and what is set aside go
    };
    Kind kind = Kind::SetValue;
    uint32_t setting = 0;
    SettingValue value;
    size_t module = 0;  // a [[modules]] index
    bool on = false;
    std::string profile;

    static PlayerEdit set_value(uint32_t setting, SettingValue value);
    static PlayerEdit reset_value(uint32_t setting);
    static PlayerEdit switch_module(size_t module, bool on);
    static PlayerEdit reset_switch(size_t module);
    static PlayerEdit choose_profile(std::string profile);
    static PlayerEdit reset_module(size_t module);
    static PlayerEdit reset_plugin();
};

// The refusal of a change over a file that was not read (usable is false):
// `file`, why, then `consequence`; for a file of a newer Anvil also what to do.
std::string unread_refusal(const PlayerState& state, std::string_view file, std::string_view consequence);

// Applies `edit` to `state`, by the table of point 9:
// - a value or a switch set to what is underneath (the profile, else the
//   plugin's default) removes the own entry instead of writing one, so the
//   last own entry to go puts the plugin back on its profile;
// - switching a pinned module drops the pin (PlayerState::dropped_pins);
// - choosing Automatic or a profile moves a player's layer that is not empty
//   to `set_aside`, replacing what was there, pins included;
// - choosing Custom with an empty layer brings back what is set aside, and
//   otherwise changes nothing;
// - a retired value's waiting opt-in goes with ResetPlugin.
// False with `error`, and `state` as it was, for a state that is not usable,
// a setting or module the plugin does not have, a value that does not fit,
// or a profile it does not declare.
bool apply_player_edit(const SettingsFile& schema, const Manifest& manifest, PlayerState& state, const PlayerEdit& edit,
                       std::string& error);

// Taking an opt-in of `module` back (point 11): the retired values that
// still grant it leave the state, so the next save removes them from the
// player's file before anvil.toml loses the opt-in. True when one did.
bool drop_grants(PlayerState& state, std::string_view module, bool ironman);

// The player's file for `state`, in format 2 (point 6): the marker, the
// selector's line for a named profile, the own values in declaration order,
// the own switches in [[modules]] order, what is set aside, `dropped-pins`,
// and with each group the entries the reader kept. "" when there is no file
// and nothing for one to hold. Reading the text back gives `state` again.
std::string player_file_text(const SettingsFile& schema, const Manifest& manifest, const PlayerState& state);

}  // namespace anvil
