// Settings profiles that follow the mod set (ADR 0015): matching a plugin's
// [profile.<id>] tables against the enabled mods, and the values and module
// switches a profile gives.
#pragma once

#include "manifest.hpp"
#include "playset.hpp"
#include "settings.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil {

// A mod's `version` as dot-separated numbers after a leading `v` or `V`
// ("v3.0" -> 3, 0; "1.37.5b" -> 1, 37, 5): nullopt when it does not start
// with a number. Missing parts compare as 0.
std::optional<std::vector<uint64_t>> mod_version_parts(std::string_view version);

// A range: comparators (>=, >, <=, <, =) joined by commas, e.g. ">=3.0, <3.1".
struct VersionComparator {
    enum class Op { Ge, Gt, Le, Lt, Eq } op = Op::Eq;
    std::vector<uint64_t> version;
};
// nullopt with `error` when the text is not such a range.
std::optional<std::vector<VersionComparator>> parse_version_range(std::string_view range, std::string& error);
// Whether `version` is inside `range`; a version without a leading number, or
// a range that does not parse, is outside. An empty range holds every version.
bool version_in_range(std::string_view version, std::string_view range);

// What the start plan resolved for a plugin with a selector.
struct ProfileResolution {
    std::string selected;  // "auto", a profile's id or "custom": the player's choice
    std::string resolved;  // the profile in effect: a profile's id, or "custom"
    std::string automatic;  // what Automatic gives for this mod set, whatever is selected
    // Where `selected` comes from: the player's file, ANVIL_<ID>_<NAME>, or
    // neither (Automatic by default).
    enum class Source { Default, File, Environment } source = Source::Default;
    // The mod that chose `automatic` (none for `default`).
    std::string mod_name;
    std::string mod_version;
    std::string mod_workshop_id;
    // Mods that have the identity of an entry of a profile but a
    // version outside its range, as log lines ("mod 'X' 3.1 is outside the
    // range of profile 'mt3' (>=3.0, <3.1)").
    std::vector<std::string> outside;
    // A selected value the plugin does not declare (fell back to Automatic).
    std::string warning;

    bool custom() const { return resolved == kProfileCustom; }
    bool operator==(const ProfileResolution&) const = default;
};

// The selector's value from the player's file text (nullopt: no file) and an
// ANVIL_<ID>_<NAME> override (nullopt: none), resolved against `mods`. An
// unknown value is a warning and falls back to Automatic.
ProfileResolution resolve_profile(const SettingsFile& schema, const std::optional<std::string>& player_text,
                                  const std::optional<std::string>& environment, const std::vector<PlaysetMod>& mods);
// Automatic alone: the first profile in file order whose `match` holds.
ProfileResolution resolve_automatic(const SettingsFile& schema, const std::vector<PlaysetMod>& mods);

// The anvil.log line of a resolution, in the plugin's name:
// "settings profile Automatic: 'mt3' (mod 'MEIOU and Taxes v3.0' v3.0, Workshop 2630437525)".
std::string profile_log_line(const SettingsFile& schema, const ProfileResolution& resolution);

// The values a profile gives (by setting id): every default, then the
// profile's own values; the selector holds `selector` (an option's name).
std::vector<SettingValue> profile_values(const SettingsFile& schema, std::string_view profile, std::string_view selector);

// The switch of each [[modules]] entry under a profile: its `modules`, else
// the module's `default`.
std::vector<bool> profile_modules_on(const SettingsFile& schema, const Manifest& manifest, std::string_view profile);

// The values the next start reads from the player's file values (by id,
// the selector as the file holds it): the file's under Custom, else the
// profile's (Automatic: `automatic`). Without a selector, the file's.
std::vector<SettingValue> next_start_values(const SettingsFile& schema, const std::vector<SettingValue>& file_values,
                                            std::string_view automatic);
// The file's values after switching to Custom from the profile (point 11):
// next_start_values with the selector `custom`.
std::vector<SettingValue> custom_from_profile(const SettingsFile& schema, const std::vector<SettingValue>& file_values,
                                              std::string_view automatic);

// The option index of a selector value ("auto", an id, "custom"); nullopt for none.
std::optional<int64_t> selector_index(const Setting& selector, std::string_view value);

}  // namespace anvil
