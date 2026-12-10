#include "player_state.hpp"

#include "settings_toml.hpp"

#include <algorithm>
#include <sstream>

namespace anvil {
namespace {

using detail::in_file_order;

constexpr const char* kKept = "; ignored and kept in the file";
// Of a reserved name that does not hold what format 2 puts there: nothing a
// copy of the plugin could have written, so no writer carries it on.
constexpr const char* kDropped = "; ignored, and the next change of these choices removes it";

bool reserved(std::string_view name) {
    return name == kPlayerFormatKey || name == kModuleSwitchKey || name == kSetAsideKey || name == kDroppedPinsKey;
}

void make_inline(toml::node& node) {
    if (toml::table* table = node.as_table()) {
        table->is_inline(true);
        for (auto&& [key, value] : *table) make_inline(value);
    } else if (toml::array* array = node.as_array()) {
        for (toml::node& value : *array) make_inline(value);
    }
}

// A node as one TOML value, to write after `name = ` on a line of its own.
std::string inline_toml(const toml::node& node) {
    toml::table wrap;
    node.visit([&](const auto& concrete) { wrap.insert("v", concrete); });
    make_inline(*wrap.get("v"));
    std::ostringstream out;
    // Basic strings on one line, so the value's text is the same each time it is written.
    const toml::format_flags plain = toml::format_flags::allow_multi_line_strings | toml::format_flags::allow_literal_strings;
    out << toml::toml_formatter{wrap, toml::toml_formatter::default_flags & ~plain};
    std::string text = out.str();
    const size_t at = text.find(" = ");
    text = at == std::string::npos ? std::string() : text.substr(at + 3);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    return text;
}

// A name as a TOML key: bare where TOML allows it.
std::string toml_key(std::string_view name) {
    const bool bare = !name.empty() && std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
    return bare ? std::string(name) : toml_string(name);
}

// Only the field the type uses, as a value read from a file has it.
SettingValue normalized(const Setting& s, const SettingValue& v) {
    SettingValue out;
    if (s.type == SettingType::Float) out.real = v.real;
    else if (s.type == SettingType::String) out.text = v.text;
    else out.integer = v.integer;
    return out;
}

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
void read_switches(const toml::node& node, uint32_t line, const Manifest& manifest, ChoiceLayer& out,
                   std::vector<std::string>& warnings) {
    const toml::table* table = node.as_table();
    if (table == nullptr) {
        warnings.push_back(at_line(line) + std::string(kModuleSwitchKey) + " must hold a line per module, such as " +
                           std::string(kModuleSwitchKey) + ".<module> = false" + kDropped);
        return;
    }
    for (const auto& [id, value, value_line] : in_file_order(*table)) {
        const std::optional<size_t> index = module_index(manifest, id);
        if (!index) {
            warnings.push_back(at_line(value_line) + "'" + id + "' is not a module of this plugin" + kKept);
            out.kept_modules.push_back({id, inline_toml(*value)});
            continue;
        }
        const auto* on = value->as_boolean();
        if (on == nullptr) {
            warnings.push_back(at_line(value_line) + std::string(kModuleSwitchKey) + "." + id + " must be true or false" + kKept);
            out.kept_modules.push_back({id, inline_toml(*value)});
            continue;
        }
        out.modules[*index] = on->get();
    }
}

// set-aside.value.<setting> = value
void read_values(const toml::node& node, uint32_t line, const SettingsFile& schema, ChoiceLayer& out,
                 std::vector<std::string>& warnings) {
    const toml::table* table = node.as_table();
    if (table == nullptr) {
        warnings.push_back(at_line(line) + std::string(kSetAsideKey) + "." + std::string(kSetAsideValueKey) +
                           " must hold a line per setting" + kDropped);
        return;
    }
    for (const auto& [name, value, value_line] : in_file_order(*table)) {
        const Setting* s = schema.find(name);
        if (s == nullptr || s->profile_selector) {
            warnings.push_back(at_line(value_line) + "'" + name + "' is not a setting of this plugin" + kKept);
            out.kept_values.push_back({name, inline_toml(*value)});
            continue;
        }
        std::string error;
        if (const auto v = detail::setting_from_toml(*s, *value, error)) {
            out.values[s->id] = *v;
        } else {
            warnings.push_back(at_line(value_line) + error + kKept);
            out.kept_values.push_back({name, inline_toml(*value)});
        }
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
            read_switches(*node, line, manifest, out.own, out.warnings);
            continue;
        }
        if (layered && name == kSetAsideKey) {
            const toml::table* aside_table = node->as_table();
            if (aside_table == nullptr) {
                out.warnings.push_back(at_line(line) + std::string(kSetAsideKey) + " must hold values and switches" + kDropped);
                continue;
            }
            ChoiceLayer aside = empty_layer(schema, manifest);
            for (const auto& [key, item, item_line] : in_file_order(*aside_table)) {
                if (key == kSetAsideValueKey) read_values(*item, item_line, schema, aside, out.warnings);
                else if (key == kModuleSwitchKey) read_switches(*item, item_line, manifest, aside, out.warnings);
                else out.warnings.push_back(at_line(item_line) + "'" + std::string(kSetAsideKey) + "." + key + "' is not known" + kDropped);
            }
            if (!aside.empty() || !aside.kept_values.empty() || !aside.kept_modules.empty()) out.set_aside = std::move(aside);
            continue;
        }
        if (layered && name == kDroppedPinsKey) {
            const toml::array* ids = node->as_array();
            const bool strings = ids != nullptr && std::all_of(ids->begin(), ids->end(), [](const toml::node& id) { return id.is_string(); });
            if (!strings) {
                out.warnings.push_back(at_line(line) + std::string(kDroppedPinsKey) + " must be a list of module ids" + kDropped);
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
            if (reserved(name)) {
                out.warnings.push_back(at_line(line) + "'" + name + "' is read only in a file that says " +
                                       std::string(kPlayerFormatKey) + " = " + std::to_string(kPlayerFileFormat) + kDropped);
                continue;
            }
            out.warnings.push_back(at_line(line) + "'" + name + "' is not a setting of this plugin" + kKept);
            out.own.kept_values.push_back({name, inline_toml(*node)});
            continue;
        }
        std::string error;
        const std::optional<SettingValue> v = detail::setting_from_toml(*s, *node, error);
        if (!v) {
            out.warnings.push_back(at_line(line) + error + kKept);
            out.own.kept_values.push_back({name, inline_toml(*node)});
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

PlayerFile player_file_of(const SettingsFile& schema, const Manifest& manifest, const PlayerFileText& file) {
    PlayerFile out = parse_player_file(schema, manifest, file.text);
    if (!file.text && file.unreadable) {
        out.read = PlayerFile::Read::Unreadable;
        out.warnings.push_back(kUnreadablePlayerFile);
    }
    return out;
}

PlayerFile load_player_file(const SettingsFile& schema, const Manifest& manifest, const std::filesystem::path& file) {
    return player_file_of(schema, manifest, read_player_file_text(file));
}

PlayerState read_player_state(const SettingsFile& schema, const Manifest& manifest, const PlayerFile& file,
                              const PlayerInputs& inputs) {
    static const std::vector<PlaysetMod> no_mods;
    PlayerState s;
    const Setting* selector = schema.selector();
    const size_t modules = manifest.modules.size();
    s.has_selector = selector != nullptr;
    s.usable = file.usable();
    s.newer = file.read == PlayerFile::Read::Newer;
    s.on_disk = file.read != PlayerFile::Read::Missing;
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
        // A file that is not read leaves the layers underneath it in effect
        // (ADR 0023, point 7); pins are above it (point 1) and stay, also for
        // a plugin with a selector (#820). While the file is not read its
        // shape is unknown, so entries that may be 1.28's copy of a custom set
        // (point 12) are pins too, as the next start reads them once its
        // record is 1.29's and the file has no selector line. Once a 1.28 file
        // can be read they leave the pins: set aside where it names a profile,
        // own entries under `custom` (the ADR's limits).
        s.pins = in_lists;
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
    // player's own and the lists are pins. With one, 1.28 kept them as a
    // custom set where the file names a profile, or where the plugin had its
    // selector at the last start of an Anvil before 1.29. A plugin whose
    // selector is new since then is read as one without: until now its values
    // and list entries were in effect (#773).
    const bool names_profile = file.read == PlayerFile::Read::Ok && !file.selector.empty();
    const bool as_1_28_kept_it = selector != nullptr && (names_profile || inputs.earlier_selector);
    if (!as_1_28_kept_it) {
        s.selector_is_new = selector != nullptr && file.read == PlayerFile::Read::Ok;
        s.own.values = file.own.values;
        s.own.kept_values = file.own.kept_values;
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
    // What this copy of the plugin cannot use stays where it was, at the top of the file.
    s.own.kept_values = file.own.kept_values;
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
    e.under_values = under;
    e.under_modules = under_modules;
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

std::string choices_log_line(const SettingsFile& schema, const EffectiveChoices& e) {
    if (!e.profile) return {};
    if (!e.profile->custom()) return profile_log_line(schema, *e.profile);
    const std::string under = "'" + e.underneath + "'";
    return "settings profile Custom (" + std::to_string(e.own) + (e.own == 1 ? " own choice on " : " own choices on ") +
           (e.base == kProfileAuto ? "Automatic: " + under : under) + ")" +
           (e.profile->source == ProfileResolution::Source::Environment ? " (environment variable)" : "");
}

// ---- edits (ADR 0023, point 9) -------------------------------------------------------

PlayerEdit PlayerEdit::set_value(uint32_t setting, SettingValue value) {
    PlayerEdit e;
    e.kind = Kind::SetValue;
    e.setting = setting;
    e.value = std::move(value);
    return e;
}

PlayerEdit PlayerEdit::reset_value(uint32_t setting) {
    PlayerEdit e;
    e.kind = Kind::ResetValue;
    e.setting = setting;
    return e;
}

PlayerEdit PlayerEdit::switch_module(size_t module, bool on) {
    PlayerEdit e;
    e.kind = Kind::SwitchModule;
    e.module = module;
    e.on = on;
    return e;
}

PlayerEdit PlayerEdit::reset_switch(size_t module) {
    PlayerEdit e;
    e.kind = Kind::ResetSwitch;
    e.module = module;
    return e;
}

PlayerEdit PlayerEdit::choose_profile(std::string profile) {
    PlayerEdit e;
    e.kind = Kind::ChooseProfile;
    e.profile = std::move(profile);
    return e;
}

PlayerEdit PlayerEdit::reset_module(size_t module) {
    PlayerEdit e;
    e.kind = Kind::ResetModule;
    e.module = module;
    return e;
}

PlayerEdit PlayerEdit::reset_plugin() {
    PlayerEdit e;
    e.kind = Kind::ResetPlugin;
    return e;
}

namespace {

// The profile under the player's layer as saved: an id, or "" without a selector.
std::string underneath_of(const SettingsFile& schema, const PlayerState& state) {
    if (schema.selector() == nullptr) return {};
    return state.base == kProfileAuto || schema.find_profile(state.base) == nullptr ? state.automatic.resolved : state.base;
}

void forget(std::vector<KeptEntry>& kept, std::string_view name) {
    std::erase_if(kept, [&](const KeptEntry& e) { return e.name == name; });
}

// The module's entry in anvil.toml stops counting, and the next save removes it.
void drop_pin(const Manifest& manifest, PlayerState& state, size_t module) {
    if (module >= state.pins.size() || !state.pins[module]) return;
    state.pins[module].reset();
    const std::string& id = manifest.modules[module].id;
    if (!listed(state.dropped_pins, id)) state.dropped_pins.push_back(id);
}

void choose_profile(const SettingsFile& schema, const Manifest& manifest, PlayerState& state, const std::string& profile) {
    const Setting* selector = schema.selector();
    if (profile == kProfileCustom) {
        // The choices come back; over an own layer there is nothing to bring.
        if (state.has_own() || !state.set_aside) return;
        // What was kept with it has no other place left, and joins what is kept at the top.
        ChoiceLayer back = std::move(*state.set_aside);
        state.set_aside.reset();
        for (KeptEntry& e : back.kept_values) state.own.kept_values.push_back(std::move(e));
        for (KeptEntry& e : back.kept_modules) state.own.kept_modules.push_back(std::move(e));
        state.own.values = std::move(back.values);
        state.own.modules = std::move(back.modules);
        return;
    }
    // A selector's value the reader kept for not being a profile goes: this one replaces it.
    forget(state.own.kept_values, selector->name);
    state.base = profile;
    // The player's layer, pins over own switches as they apply, waits for Custom.
    // The entries kept on either side stay where they are.
    if (!state.has_own()) return;
    ChoiceLayer aside = empty_layer(schema, manifest);
    aside.values = std::move(state.own.values);
    aside.modules = std::move(state.own.modules);
    for (size_t i = 0; i < state.pins.size(); ++i) {
        if (!state.pins[i]) continue;
        aside.modules[i] = state.pins[i];
        drop_pin(manifest, state, i);
    }
    if (state.set_aside) {
        aside.kept_values = std::move(state.set_aside->kept_values);
        aside.kept_modules = std::move(state.set_aside->kept_modules);
    }
    state.own.values.assign(schema.settings.size(), std::nullopt);
    state.own.modules.assign(manifest.modules.size(), std::nullopt);
    state.set_aside = std::move(aside);
}

}  // namespace

std::string unread_refusal(const PlayerState& state, std::string_view file, std::string_view consequence) {
    return std::string(file) + (state.newer ? " is from a newer Anvil, so " : " was not read, so ") + std::string(consequence) +
           (state.newer ? ": update Anvil" : "");
}

bool apply_player_edit(const SettingsFile& schema, const Manifest& manifest, PlayerState& state, const PlayerEdit& edit,
                       std::string& error) {
    if (!state.usable) {
        error = unread_refusal(state, "the plugin's settings.toml in anvil/data", "its choices cannot be changed");
        return false;
    }
    const Setting* selector = schema.selector();
    const auto setting = [&]() -> const Setting* {
        const Setting* s = schema.get(edit.setting);
        if (s == nullptr) error = "setting " + std::to_string(edit.setting) + " is not declared";
        return s;
    };
    const auto module = [&]() {
        if (edit.module < manifest.modules.size()) return true;
        error = "module " + std::to_string(edit.module) + " is not declared";
        return false;
    };
    switch (edit.kind) {
    case PlayerEdit::Kind::SetValue: {
        const Setting* s = setting();
        if (s == nullptr) return false;
        const SettingValue value = normalized(*s, edit.value);
        if (const std::string problem = check_setting_value(*s, value); !problem.empty()) {
            error = s->name + ": " + problem;
            return false;
        }
        if (s->profile_selector) {
            choose_profile(schema, manifest, state, s->options[static_cast<size_t>(value.integer)].name);
            return true;
        }
        const std::string under = underneath_of(schema, state);
        forget(state.own.kept_values, s->name);
        if (same(*s, value, profile_values(schema, under, under)[s->id])) state.own.values[s->id].reset();
        else state.own.values[s->id] = value;
        return true;
    }
    case PlayerEdit::Kind::ResetValue: {
        const Setting* s = setting();
        if (s == nullptr) return false;
        if (s->profile_selector) {
            choose_profile(schema, manifest, state, std::string(kProfileAuto));
            return true;
        }
        forget(state.own.kept_values, s->name);
        state.own.values[s->id].reset();
        return true;
    }
    case PlayerEdit::Kind::SwitchModule: {
        if (!module()) return false;
        drop_pin(manifest, state, edit.module);
        forget(state.own.kept_modules, manifest.modules[edit.module].id);
        if (edit.on == profile_modules_on(schema, manifest, underneath_of(schema, state))[edit.module]) state.own.modules[edit.module].reset();
        else state.own.modules[edit.module] = edit.on;
        return true;
    }
    case PlayerEdit::Kind::ResetSwitch:
        if (!module()) return false;
        drop_pin(manifest, state, edit.module);
        forget(state.own.kept_modules, manifest.modules[edit.module].id);
        state.own.modules[edit.module].reset();
        return true;
    case PlayerEdit::Kind::ChooseProfile:
        if (selector == nullptr) {
            error = "the plugin has no settings profiles";
            return false;
        }
        if (!selector_index(*selector, edit.profile)) {
            error = "'" + edit.profile + "' is not a settings profile of this plugin";
            return false;
        }
        choose_profile(schema, manifest, state, edit.profile);
        return true;
    case PlayerEdit::Kind::ResetModule: {
        if (!module()) return false;
        const std::string& id = manifest.modules[edit.module].id;
        for (const Setting& s : schema.settings) {
            if (s.profile_selector || s.module != id) continue;
            forget(state.own.kept_values, s.name);
            state.own.values[s.id].reset();
        }
        return true;
    }
    case PlayerEdit::Kind::ResetPlugin: {
        for (size_t i = 0; i < state.pins.size(); ++i) drop_pin(manifest, state, i);
        // What this copy cannot use stays, unless it is a value or a switch of something it declares.
        ChoiceLayer own = empty_layer(schema, manifest);
        for (KeptEntry& e : state.own.kept_values) {
            if (schema.find(e.name) == nullptr) own.kept_values.push_back(std::move(e));
        }
        for (KeptEntry& e : state.own.kept_modules) {
            if (!module_index(manifest, e.name)) own.kept_modules.push_back(std::move(e));
        }
        state.own = std::move(own);
        state.set_aside.reset();
        state.grants.clear();
        if (selector != nullptr) state.base = kProfileAuto;
        return true;
    }
    }
    error = "unknown edit";
    return false;
}

bool drop_grants(PlayerState& state, std::string_view module, bool ironman) {
    bool changed = false;
    for (RetiredGrant& g : state.grants) {
        bool& grants = ironman ? g.ironman : g.multiplayer;
        if (g.module != module || !grants) continue;
        grants = false;
        changed = true;
    }
    // A value that granted both keeps the other, which the next save hands to anvil.toml.
    std::erase_if(state.grants, [](const RetiredGrant& g) { return !g.ironman && !g.multiplayer; });
    return changed;
}

// ---- the file (point 6) --------------------------------------------------------------

namespace {

// The lines of one layer: `values.` + name and `switches.` + module id.
void layer_lines(std::string& body, const SettingsFile& schema, const Manifest& manifest, const ChoiceLayer& layer,
                 const std::string& values, const std::string& switches, bool top_level, bool selector_written) {
    // `top_level`: the names are the file's own, next to the reserved ones and the selector's line.
    std::vector<std::string> written;
    const auto line = [&](const std::string& key, const std::string& value) {
        // One line per name: a second would not parse.
        if (listed(written, key)) return;
        written.push_back(key);
        body += key + " = " + value + "\n";
    };
    for (const Setting& s : schema.settings) {
        if (s.profile_selector || s.id >= layer.values.size() || !layer.values[s.id]) continue;
        line(values + s.name, setting_toml(s, *layer.values[s.id]));
    }
    for (const KeptEntry& e : layer.kept_values) {
        if (top_level && reserved(e.name)) continue;
        const Setting* s = schema.find(e.name);
        if (top_level && selector_written && s != nullptr && s->profile_selector) continue;
        line(values + toml_key(e.name), e.value);
    }
    for (size_t i = 0; i < manifest.modules.size() && i < layer.modules.size(); ++i) {
        if (layer.modules[i]) line(switches + manifest.modules[i].id, *layer.modules[i] ? "true" : "false");
    }
    for (const KeptEntry& e : layer.kept_modules) line(switches + toml_key(e.name), e.value);
}

}  // namespace

std::string player_file_text(const SettingsFile& schema, const Manifest& manifest, const PlayerState& state) {
    const Setting* selector = schema.selector();
    std::string body;
    const bool named = selector != nullptr && state.base != kProfileAuto && schema.find_profile(state.base) != nullptr;
    if (named) body += selector->name + " = " + toml_string(state.base) + "\n";
    layer_lines(body, schema, manifest, state.own, "", std::string(kModuleSwitchKey) + ".", true, named);
    if (state.set_aside) {
        const std::string aside = std::string(kSetAsideKey) + ".";
        layer_lines(body, schema, manifest, *state.set_aside, aside + std::string(kSetAsideValueKey) + ".",
                    aside + std::string(kModuleSwitchKey) + ".", false, named);
    }
    if (!state.dropped_pins.empty()) {
        std::string ids;
        for (const std::string& id : state.dropped_pins) ids += (ids.empty() ? "" : ", ") + toml_string(id);
        body += std::string(kDroppedPinsKey) + " = [" + ids + "]\n";
    }
    if (body.empty() && !state.on_disk) return {};
    // The plugin's name on one line, whatever plugin.toml put in it: a TOML
    // comment takes no control character but the tab, and DEL (U+007F) is
    // one too (#820), so the file would not parse back.
    std::string name = manifest.name.empty() ? manifest.id : manifest.name;
    for (char& c : name) {
        if (static_cast<unsigned char>(c) < 0x20 || c == '\x7F') c = ' ';
    }
    return "# " + name + ": your own choices. Anvil Manager and the overlay write this file.\n" +
           std::string(kPlayerFormatKey) + " = " + std::to_string(kPlayerFileFormat) + "\n" + body;
}

}  // namespace anvil
