#include "player_state.hpp"

#include "settings_toml.hpp"

#include <algorithm>
#include <sstream>

namespace anvil {
namespace {

using detail::in_file_order;

constexpr const char* kKept = "; ignored and kept in the file";

ChoiceLayer empty_layer(const SettingsFile& schema, const Manifest& manifest) {
    ChoiceLayer layer;
    layer.values.resize(schema.settings.size());
    layer.modules.resize(manifest.modules.size());
    return layer;
}

std::optional<size_t> module_index(const Manifest& manifest, std::string_view id) {
    for (size_t i = 0; i < manifest.modules.size(); ++i) {
        if (manifest.modules[i].id == id) return i;
    }
    return std::nullopt;
}

bool listed(const std::vector<std::string>& list, std::string_view id) {
    return std::find(list.begin(), list.end(), id) != list.end();
}

// Values compare by the field their type uses (a float read from an integer
// and one from a profile are the same number).
bool same(const Setting& s, const SettingValue& a, const SettingValue& b) {
    if (s.type == SettingType::Float) return a.real == b.real;
    if (s.type == SettingType::String) return a.text == b.text;
    return a.integer == b.integer;
}

std::string at_line(uint32_t line) { return "line " + std::to_string(line) + ": "; }

// module-switch.<module id> = true|false, of the file or of set-aside.
void read_switches(const toml::node& node, uint32_t line, const Manifest& manifest, std::vector<std::optional<bool>>& out,
                   std::vector<std::string>& warnings) {
    const toml::table* table = node.as_table();
    if (table == nullptr) {
        warnings.push_back(at_line(line) + std::string(kModuleSwitchKey) + " must hold a line per module, such as " +
                           std::string(kModuleSwitchKey) + ".<module> = false" + kKept);
        return;
    }
    for (const auto& [id, value, value_line] : in_file_order(*table)) {
        const std::optional<size_t> index = module_index(manifest, id);
        if (!index) {
            warnings.push_back(at_line(value_line) + "'" + id + "' is not a module of this plugin" + kKept);
            continue;
        }
        const auto* on = value->as_boolean();
        if (on == nullptr) {
            warnings.push_back(at_line(value_line) + std::string(kModuleSwitchKey) + "." + id + " must be true or false" + kKept);
            continue;
        }
        out[*index] = on->get();
    }
}

// set-aside.value.<setting> = value
void read_values(const toml::node& node, uint32_t line, const SettingsFile& schema,
                 std::vector<std::optional<SettingValue>>& out, std::vector<std::string>& warnings) {
    const toml::table* table = node.as_table();
    if (table == nullptr) {
        warnings.push_back(at_line(line) + std::string(kSetAsideKey) + "." + std::string(kSetAsideValueKey) +
                           " must hold a line per setting" + kKept);
        return;
    }
    for (const auto& [name, value, value_line] : in_file_order(*table)) {
        const Setting* s = schema.find(name);
        if (s == nullptr || s->profile_selector) {
            warnings.push_back(at_line(value_line) + "'" + name + "' is not a setting of this plugin" + kKept);
            continue;
        }
        std::string error;
        if (const auto v = detail::setting_from_toml(*s, *value, error)) out[s->id] = *v;
        else warnings.push_back(at_line(value_line) + error + kKept);
    }
}

// What differs from the profile, entry by entry: a whole set of values and
// switches (how 1.28 kept a custom set) as the player's layer over `profile`.
ChoiceLayer differences(const SettingsFile& schema, const Manifest& manifest, const std::vector<SettingValue>& values,
                        const std::vector<bool>& modules, std::string_view profile) {
    ChoiceLayer out = empty_layer(schema, manifest);
    const std::vector<SettingValue> under = profile_values(schema, profile, profile);
    const std::vector<bool> under_modules = profile_modules_on(schema, manifest, profile);
    for (const Setting& s : schema.settings) {
        if (!s.profile_selector && !same(s, values[s.id], under[s.id])) out.values[s.id] = values[s.id];
    }
    for (size_t i = 0; i < modules.size(); ++i) {
        if (modules[i] != under_modules[i]) out.modules[i] = modules[i];
    }
    return out;
}

bool recorded_as_moved(const std::vector<MovedRetired>* recorded, const RetiredMove::Item& item) {
    if (recorded == nullptr) return false;
    return std::any_of(recorded->begin(), recorded->end(),
                       [&](const MovedRetired& m) { return m.name == item.name && m.value == item.value; });
}

bool profile_names_setting(const Profile* profile, uint32_t id) {
    return profile != nullptr && std::any_of(profile->values.begin(), profile->values.end(),
                                             [&](const auto& v) { return v.first == id; });
}

bool profile_names_module(const Profile* profile, std::string_view id) {
    return profile != nullptr && std::any_of(profile->modules.begin(), profile->modules.end(),
                                             [&](const auto& m) { return m.first == id; });
}

}  // namespace

size_t ChoiceLayer::count() const {
    const auto said = [](const auto& entry) { return entry.has_value(); };
    return static_cast<size_t>(std::count_if(values.begin(), values.end(), said) +
                               std::count_if(modules.begin(), modules.end(), said));
}

size_t PlayerState::own_count() const {
    size_t count = 0;
    for (const auto& value : own.values) count += value.has_value() ? 1 : 0;
    for (size_t i = 0; i < pins.size(); ++i) {
        const bool own_switch = i < own.modules.size() && own.modules[i].has_value();
        count += own_switch || pins[i].has_value() ? 1 : 0;
    }
    return count;
}

PlayerFile parse_player_file(const SettingsFile& schema, const Manifest& manifest, const std::optional<std::string>& text) {
    PlayerFile out;
    out.own = empty_layer(schema, manifest);
    if (!text) return out;
    toml::table table;
    try {
        table = toml::parse(*text);
    } catch (const toml::parse_error& e) {
        std::ostringstream message;
        message << "line " << e.source().begin.line << ": " << e.description()
                << "; the file is ignored and every setting has its default";
        out.warnings.push_back(message.str());
        out.read = PlayerFile::Read::Invalid;
        return out;
    }
    out.read = PlayerFile::Read::Ok;
    if (const toml::node* format = table.get(kPlayerFormatKey)) {
        const std::string at = at_line(static_cast<uint32_t>(format->source().begin.line));
        const auto* number = format->as_integer();
        if (number == nullptr || number->get() < 1) {
            out.warnings.push_back(at + std::string(kPlayerFormatKey) + " must be 1 or " + std::to_string(kPlayerFileFormat) +
                                   "; the file is ignored and Anvil does not rewrite it");
            out.read = PlayerFile::Read::Invalid;
            return out;
        }
        out.format = number->get();
        if (out.format > kPlayerFileFormat) {
            out.warnings.push_back(at + "format " + std::to_string(out.format) + " is newer than this Anvil reads (" +
                                   std::to_string(kPlayerFileFormat) +
                                   "): update Anvil; the file is ignored and Anvil does not rewrite it");
            out.read = PlayerFile::Read::Newer;
            return out;
        }
    }
    const bool layered = out.format >= kPlayerFileFormat;
    for (const auto& [name, node, line] : in_file_order(table)) {
        if (name == kPlayerFormatKey) continue;
        if (layered && name == kModuleSwitchKey) {
            read_switches(*node, line, manifest, out.own.modules, out.warnings);
            continue;
        }
        if (layered && name == kSetAsideKey) {
            const toml::table* aside_table = node->as_table();
            if (aside_table == nullptr) {
                out.warnings.push_back(at_line(line) + std::string(kSetAsideKey) + " must hold values and switches" + kKept);
                continue;
            }
            ChoiceLayer aside = empty_layer(schema, manifest);
            for (const auto& [key, item, item_line] : in_file_order(*aside_table)) {
                if (key == kSetAsideValueKey) read_values(*item, item_line, schema, aside.values, out.warnings);
                else if (key == kModuleSwitchKey) read_switches(*item, item_line, manifest, aside.modules, out.warnings);
                else out.warnings.push_back(at_line(item_line) + "'" + std::string(kSetAsideKey) + "." + key + "' is not known" + kKept);
            }
            if (!aside.empty()) out.set_aside = std::move(aside);
            continue;
        }
        if (layered && name == kDroppedPinsKey) {
            const toml::array* ids = node->as_array();
            const bool strings = ids != nullptr && std::all_of(ids->begin(), ids->end(), [](const toml::node& id) { return id.is_string(); });
            if (!strings) {
                out.warnings.push_back(at_line(line) + std::string(kDroppedPinsKey) + " must be a list of module ids" + kKept);
                continue;
            }
            for (const toml::node& id : *ids) {
                std::string module = id.as_string()->get();
                if (!listed(out.dropped_pins, module)) out.dropped_pins.push_back(std::move(module));
            }
            continue;
        }
        const Setting* s = schema.find(name);
        if (s == nullptr) {
            // A retired setting's value is read below, by the reader the move used.
            if (schema.find_retired(name) != nullptr) continue;
            out.warnings.push_back(at_line(line) + "'" + name + "' is not a setting of this plugin" + kKept);
            continue;
        }
        std::string error;
        const std::optional<SettingValue> v = detail::setting_from_toml(*s, *node, error);
        if (!v) {
            out.warnings.push_back(at_line(line) + error + kKept);
            continue;
        }
        if (s->profile_selector) out.selector = s->options[static_cast<size_t>(v->integer)].name;
        else out.own.values[s->id] = *v;
    }
    if (!schema.retired.empty()) {
        std::string error;
        if (std::optional<RetiredMove> move = plan_retired_move(schema, *text, error)) out.retired = std::move(move->items);
        else out.warnings.push_back("retired settings are not read: " + error);
    }
    return out;
}

PlayerFile load_player_file(const SettingsFile& schema, const Manifest& manifest, const std::filesystem::path& file) {
    const PlayerSettings loaded = load_player_settings(schema, file);
    if (!loaded.file_text) {
        PlayerFile out = parse_player_file(schema, manifest, std::nullopt);
        if (std::find(loaded.warnings.begin(), loaded.warnings.end(), kUnreadablePlayerFile) != loaded.warnings.end()) {
            out.read = PlayerFile::Read::Unreadable;
            out.warnings.push_back(kUnreadablePlayerFile);
        }
        return out;
    }
    return parse_player_file(schema, manifest, loaded.file_text);
}

PlayerState read_player_state(const SettingsFile& schema, const Manifest& manifest, const PlayerFile& file,
                              const PlayerInputs& inputs) {
    static const std::vector<PlaysetMod> no_mods;
    PlayerState s;
    const Setting* selector = schema.selector();
    const size_t modules = manifest.modules.size();
    s.has_selector = selector != nullptr;
    s.usable = file.usable();
    s.warnings = file.warnings;
    s.own = empty_layer(schema, manifest);
    s.pins.resize(modules);
    if (selector != nullptr) {
        s.automatic = resolve_automatic(schema, inputs.mods != nullptr ? *inputs.mods : no_mods);
        s.base = kProfileAuto;
    }

    // anvil.toml's entries for this plugin's modules (disabled_modules wins, as module_enabled).
    std::vector<std::optional<bool>> in_lists(modules);
    if (inputs.lists != nullptr) {
        for (size_t i = 0; i < modules; ++i) {
            const std::string key = module_key(manifest, manifest.modules[i]);
            if (listed(inputs.lists->disabled_modules, key)) in_lists[i] = false;
            else if (listed(inputs.lists->enabled_modules, key)) in_lists[i] = true;
        }
    }
    if (!s.usable) {
        // As 1.28 read a file it could not use: a plugin with a selector is on
        // its profile, which does not look at the lists.
        if (selector == nullptr) s.pins = in_lists;
        return s;
    }

    // Retired values (ADR 0013, point 4): a switch of the module where the
    // value is in `off` or `on`, off winning when values of one module
    // disagree; a grant that waits where it is in `ironman` or `multiplayer`.
    std::vector<std::optional<bool>> retired(modules);
    for (const RetiredMove::Item& item : file.retired) {
        if (recorded_as_moved(inputs.recorded, item)) continue;
        const std::optional<size_t> index = module_index(manifest, item.module);
        if (!index) continue;
        if (item.turns_off) retired[*index] = false;
        else if (item.turns_on && retired[*index] != std::optional<bool>(false)) retired[*index] = true;
        if (item.allows_ironman || item.allows_multiplayer) {
            s.grants.push_back({item.name, item.module, item.value, item.allows_ironman, item.allows_multiplayer});
        }
    }
    const auto drop = [&](size_t i) {
        if (!listed(s.dropped_pins, manifest.modules[i].id)) s.dropped_pins.push_back(manifest.modules[i].id);
    };

    const bool layered = file.read == PlayerFile::Read::Ok && file.format >= kPlayerFileFormat;
    s.migrates = (file.read == PlayerFile::Read::Ok && !layered) || !file.retired.empty();
    if (layered) {
        if (selector != nullptr && !file.selector.empty() && file.selector != kProfileCustom) s.base = file.selector;
        s.own = file.own;
        s.set_aside = file.set_aside;
        s.dropped_pins = file.dropped_pins;
        for (size_t i = 0; i < modules; ++i) {
            if (retired[i]) {
                s.own.modules[i] = retired[i];
                if (in_lists[i]) drop(i);
            } else if (in_lists[i] && !listed(s.dropped_pins, manifest.modules[i].id)) {
                s.pins[i] = in_lists[i];
            }
        }
        return s;
    }

    // Format 1, or no file. Without a selector the file's values are the
    // player's own and the lists are pins. So they are for a plugin with a
    // selector and no file, unless 1.28 could have left the entries.
    const bool as_1_28_kept_it = selector != nullptr && (file.read == PlayerFile::Read::Ok || inputs.earlier_start);
    if (!as_1_28_kept_it) {
        s.own.values = file.own.values;
        for (size_t i = 0; i < modules; ++i) {
            if (retired[i]) {
                s.own.modules[i] = retired[i];
                if (in_lists[i]) drop(i);
            } else {
                s.pins[i] = in_lists[i];
            }
        }
        return s;
    }

    // A plugin with a selector under 1.28: the file's values and the plugin's
    // list entries are one whole set. Under `custom` it applied; under
    // Automatic or a profile it waited for Custom. Either way the entries
    // leave anvil.toml, where they would be pins now.
    std::vector<SettingValue> set_values;
    for (const Setting& setting : schema.settings) {
        set_values.push_back(file.own.values[setting.id].value_or(setting.default_value));
    }
    std::vector<bool> set_modules;
    bool any = file.own.count() != 0;
    for (size_t i = 0; i < modules; ++i) {
        const std::optional<bool> said = retired[i] ? retired[i] : in_lists[i];
        set_modules.push_back(said.value_or(manifest.modules[i].enabled_by_default));
        any = any || said.has_value();
        if (in_lists[i]) drop(i);
    }
    const bool custom = file.selector == kProfileCustom;
    if (!custom && !file.selector.empty()) s.base = file.selector;
    const std::string underneath = s.base == kProfileAuto ? s.automatic.resolved : s.base;
    ChoiceLayer differs = differences(schema, manifest, set_values, set_modules, underneath);
    if (custom) s.own = std::move(differs);
    else if (any && !differs.empty()) s.set_aside = std::move(differs);
    if (file.read == PlayerFile::Read::Missing) s.migrates = !s.dropped_pins.empty();
    return s;
}

EffectiveChoices effective_choices(const SettingsFile& schema, const Manifest& manifest, const PlayerState& state,
                                   const std::optional<std::string>& environment) {
    EffectiveChoices e;
    const Setting* selector = schema.selector();
    const size_t modules = manifest.modules.size();
    e.base = state.base;
    e.has_set_aside = state.set_aside && !state.set_aside->empty();

    // The variable of the selector, for one start.
    std::string chosen;
    std::string warning;
    if (selector != nullptr && environment) {
        if (selector_index(*selector, *environment)) chosen = *environment;
        else warning = "the environment variable's value '" + *environment + "' is not a profile; ignored";
    }
    const ChoiceLayer* layer = state.usable ? &state.own : nullptr;
    bool pins_apply = true;
    if (selector != nullptr) {
        e.underneath = state.base == kProfileAuto || schema.find_profile(state.base) == nullptr ? state.automatic.resolved : state.base;
        if (!chosen.empty() && chosen != kProfileCustom) {
            e.underneath = chosen == kProfileAuto ? state.automatic.resolved : chosen;
            layer = nullptr;
            pins_apply = false;
        } else if (chosen == kProfileCustom && !state.has_own() && state.set_aside) {
            layer = &*state.set_aside;
        }
    }
    const Profile* profile = selector != nullptr ? schema.find_profile(e.underneath) : nullptr;
    const std::vector<SettingValue> under = profile_values(schema, e.underneath, e.underneath);
    const std::vector<bool> under_modules = profile_modules_on(schema, manifest, e.underneath);

    e.values = under;
    e.value_from.assign(schema.settings.size(), ChoiceFrom::Default);
    for (const Setting& s : schema.settings) {
        if (s.profile_selector) continue;
        if (profile_names_setting(profile, s.id)) e.value_from[s.id] = ChoiceFrom::Profile;
        if (layer == nullptr || !layer->values[s.id]) continue;
        e.values[s.id] = *layer->values[s.id];
        e.value_from[s.id] = ChoiceFrom::Own;
        ++e.own;
        if (!same(s, e.values[s.id], under[s.id])) ++e.differs;
    }
    e.modules_on = under_modules;
    e.module_from.assign(modules, ChoiceFrom::Default);
    for (size_t i = 0; i < modules; ++i) {
        if (profile_names_module(profile, manifest.modules[i].id)) e.module_from[i] = ChoiceFrom::Profile;
        const std::optional<bool> pin = pins_apply && i < state.pins.size() ? state.pins[i] : std::nullopt;
        const std::optional<bool> own = layer != nullptr ? layer->modules[i] : std::nullopt;
        if (!pin && !own) continue;
        e.modules_on[i] = pin ? *pin : *own;
        e.module_from[i] = pin ? ChoiceFrom::Pin : ChoiceFrom::Own;
        ++e.own;
        if (e.modules_on[i] != under_modules[i]) ++e.differs;
    }
    if (selector == nullptr) return e;

    // Custom is read off the layer in effect; the variable `custom` with nothing
    // of the player's own to apply changes nothing.
    const bool custom = e.own != 0;
    ProfileResolution r = state.automatic;
    r.selected = custom ? std::string(kProfileCustom) : !chosen.empty() && chosen != kProfileCustom ? chosen : state.base;
    r.resolved = custom ? std::string(kProfileCustom) : e.underneath;
    r.source = !chosen.empty()                           ? ProfileResolution::Source::Environment
               : custom || state.base != kProfileAuto ? ProfileResolution::Source::File
                                                      : ProfileResolution::Source::Default;
    r.warning = std::move(warning);
    e.values[selector->id] = SettingValue{};
    e.values[selector->id].integer = selector_index(*selector, r.resolved).value_or(0);
    e.profile = std::move(r);
    return e;
}

}  // namespace anvil
