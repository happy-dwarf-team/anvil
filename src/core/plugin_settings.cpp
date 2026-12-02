#include "plugin_settings.hpp"

#include <windows.h>

#include <algorithm>

namespace anvil {
namespace {

std::optional<std::string> process_environment(const std::string& name) {
    const std::wstring wide(name.begin(), name.end());  // ASCII: ANVIL_<ID>_<NAME>
    const DWORD size = GetEnvironmentVariableW(wide.c_str(), nullptr, 0);
    if (size == 0) return std::nullopt;
    std::wstring value(size, L'\0');
    const DWORD length = GetEnvironmentVariableW(wide.c_str(), value.data(), size);
    value.resize(length);
    if (value.empty()) return std::string();
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), bytes, nullptr, nullptr);
    return out;
}

// Only the field the type uses, so values compare equal by content.
SettingValue normalized(const Setting& s, const SettingValue& v) {
    SettingValue out;
    if (s.type == SettingType::Float) out.real = v.real;
    else if (s.type == SettingType::String) out.text = v.text;
    else out.integer = v.integer;
    return out;
}

}  // namespace

SharedVariables shared_environment_names(const std::vector<PluginSchema>& plugins) {
    std::map<std::string, std::vector<std::string>> owners;
    for (const PluginSchema& p : plugins) {
        if (p.schema == nullptr) continue;
        const auto add = [&](const std::string& name) {
            auto& list = owners[setting_environment_name(p.plugin_id, name)];
            std::string owner = std::string(p.plugin_id) + "." + name;
            if (std::find(list.begin(), list.end(), owner) == list.end()) list.push_back(std::move(owner));
        };
        for (const Setting& s : p.schema->settings) add(s.name);
        for (const RetiredSetting& r : p.schema->retired) add(r.name);
    }
    SharedVariables out;
    for (auto& [variable, list] : owners) {
        if (list.size() < 2) continue;
        std::string text;
        for (size_t i = 0; i < list.size(); ++i) text += (i == 0 ? "" : i + 1 == list.size() ? " and " : ", ") + list[i];
        out.emplace(variable, std::move(text));
    }
    return out;
}

std::vector<PluginSettings::Note> PluginSettings::init(SettingsFile schema, const std::filesystem::path& player_file,
                                                       std::string_view plugin_id, const Environment& environment,
                                                       const SharedVariables& shared,
                                                       std::optional<ProfileResolution> profile) {
    std::vector<Note> notes;
    schema_ = std::move(schema);
    player_file_ = player_file;
    if (schema_.selector() != nullptr) profile_ = std::move(profile);
    const size_t count = schema_.settings.size();
    current_.resize(count);
    saved_.resize(count);
    custom_.resize(count);
    slots_.clear();
    for (size_t i = 0; i < count; ++i) slots_.push_back(std::make_unique<Slot>());

    const std::string where = "data/" + std::string(plugin_id) + "/settings.toml";
    const PlayerSettings player = load_player_settings(schema_, player_file_);
    for (const auto& w : player.warnings) {
        warnings_.push_back(where + ", " + w);
        notes.push_back({ANVIL_LOG_WARNING, warnings_.back()});
    }
    for (const auto& s : schema_.settings) custom_[s.id] = normalized(s, player.values[s.id].value_or(s.default_value));
    saved_ = custom_;
    current_ = custom_;
    if (const Setting* selector = schema_.selector()) {
        // ADR 0015: the next start's values follow the file's selector; this
        // start's follow the plan's resolution (an override of it included).
        saved_ = next_values(custom_[selector->id]);
        const std::string in_effect = profile_ ? profile_->resolved : std::string(kProfileDefault);
        if (in_effect != kProfileCustom) current_ = profile_values(schema_, in_effect, in_effect);
        // The plugin reads the resolved profile; the apps compare the selector's
        // saved and in-effect values, so Automatic that gave the profile it names
        // stays Automatic there instead of showing as a change (ADR 0015, point 15).
        resolved_selector_ = current_[selector->id];
        resolved_selector_.integer = selector_index(*selector, in_effect).value_or(0);
        const bool automatic = selector->options[static_cast<size_t>(custom_[selector->id].integer)].name == kProfileAuto &&
                               profile_ && in_effect == profile_->automatic;
        current_[selector->id] = automatic ? custom_[selector->id] : resolved_selector_;
    }
    for (const auto& s : schema_.settings) {
        if (s.profile_selector) {
            // Its variable chose the profile in the plan, which logs it.
            store(s, *slots_[s.id], resolved_selector_);
            continue;
        }
        const std::string variable = setting_environment_name(plugin_id, s.name);
        const auto text = environment ? environment(variable) : process_environment(variable);
        if (text && shared.contains(variable)) {
            warnings_.push_back(variable + " is the variable of " + shared.at(variable) +
                                ", so it cannot say which one it sets; ignored");
            notes.push_back({ANVIL_LOG_WARNING, warnings_.back()});
        } else if (text) {
            std::string error;
            if (const auto value = parse_setting_text(s, *text, error)) {
                current_[s.id] = normalized(s, *value);
                notes.push_back({ANVIL_LOG_INFO, "setting " + s.name + " = " + setting_toml(s, current_[s.id]) + " from " +
                                                     variable + " (environment)"});
            } else {
                warnings_.push_back(variable + ": " + error + "; ignored");
                notes.push_back({ANVIL_LOG_WARNING, warnings_.back()});
            }
        }
        store(s, *slots_[s.id], current_[s.id]);
    }
    // A retired setting's variable (a script from before its module's switch) would
    // otherwise do nothing without a word: the switch is in anvil.toml.
    for (const RetiredSetting& r : schema_.retired) {
        const std::string variable = setting_environment_name(plugin_id, r.name);
        const auto text = environment ? environment(variable) : process_environment(variable);
        if (!text) continue;
        if (shared.contains(variable)) {
            warnings_.push_back(variable + " is the variable of " + shared.at(variable) +
                                ", so it cannot say which one it sets; ignored");
            notes.push_back({ANVIL_LOG_WARNING, warnings_.back()});
            continue;
        }
        const std::string key = std::string(plugin_id) + "." + r.module;
        warnings_.push_back(variable + ": " + r.name + " is a retired setting, replaced by the switch of module " + key +
                            " (enabled_modules or disabled_modules in anvil.toml); ignored");
        notes.push_back({ANVIL_LOG_WARNING, warnings_.back()});
    }
    return notes;
}

void PluginSettings::store(const Setting& setting, Slot& slot, const SettingValue& value) {
    switch (setting.type) {
    case SettingType::Bool:
    case SettingType::Int:
        slot.integer.store(value.integer, std::memory_order_release);
        slot.real.store(static_cast<double>(value.integer), std::memory_order_release);
        break;
    case SettingType::Float:
        slot.real.store(value.real, std::memory_order_release);
        break;
    case SettingType::Enum:
        slot.integer.store(value.integer, std::memory_order_release);
        slot.text.store(setting.options[static_cast<size_t>(value.integer)].name.c_str(), std::memory_order_release);
        break;
    case SettingType::String:
    case SettingType::Key:
        slot.integer.store(value.integer, std::memory_order_release);
        slot.texts.push_back(
            std::make_unique<std::string>(setting.type == SettingType::Key ? key_name(value.integer) : value.text));
        slot.text.store(slot.texts.back()->c_str(), std::memory_order_release);
        break;
    }
}

int PluginSettings::get_bool(AnvilSetting id) const {
    const Setting* s = schema_.get(id);
    return s != nullptr && s->type == SettingType::Bool && slots_[id]->integer.load(std::memory_order_acquire) != 0;
}

int64_t PluginSettings::get_int(AnvilSetting id) const {
    const Setting* s = schema_.get(id);
    if (s == nullptr || s->type == SettingType::Float || s->type == SettingType::String) return 0;
    return slots_[id]->integer.load(std::memory_order_acquire);
}

double PluginSettings::get_float(AnvilSetting id) const {
    const Setting* s = schema_.get(id);
    if (s == nullptr || (s->type != SettingType::Float && s->type != SettingType::Int)) return 0.0;
    return slots_[id]->real.load(std::memory_order_acquire);
}

const char* PluginSettings::get_string(AnvilSetting id) const {
    return id < slots_.size() ? slots_[id]->text.load(std::memory_order_acquire) : "";
}

std::optional<SettingValue> PluginSettings::current(AnvilSetting id) const {
    const std::lock_guard lock(mutex_);
    if (id >= current_.size()) return std::nullopt;
    return current_[id];
}

std::optional<SettingValue> PluginSettings::saved(AnvilSetting id) const {
    const std::lock_guard lock(mutex_);
    if (id >= saved_.size()) return std::nullopt;
    return saved_[id];
}

AnvilResult PluginSettings::subscribe(AnvilSetting id, AnvilSettingCallback callback, void* context) {
    const Setting* s = schema_.get(id);
    if (s == nullptr) return ANVIL_ERROR_NOT_DECLARED;
    if (s->restart) return ANVIL_ERROR_WRONG_KIND;
    if (callback == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
    const std::lock_guard lock(mutex_);
    slots_[id]->subscribers.push_back({callback, context});
    return ANVIL_OK;
}

void PluginSettings::drop_subscriptions() {
    const std::lock_guard lock(mutex_);
    for (auto& slot : slots_) slot->subscribers.clear();
}

PluginSettings::Change PluginSettings::check(AnvilSetting id, const SettingValue& value) const {
    Change change;
    const Setting* s = schema_.get(id);
    if (s == nullptr) {
        change.result = ANVIL_ERROR_NOT_DECLARED;
        change.error = "setting " + std::to_string(id) + " is not declared";
    } else if (std::string problem = check_setting_value(*s, normalized(*s, value)); !problem.empty()) {
        change.result = ANVIL_ERROR_INVALID_ARGUMENT;
        change.error = s->name + ": " + problem;
    }
    return change;
}

PluginSettings::Change PluginSettings::check_text(AnvilSetting id, std::string_view text) const {
    const Setting* s = schema_.get(id);
    if (s == nullptr) return check(id, {});
    Change change;
    std::string error;
    if (!parse_setting_text(*s, text, error)) {
        change.result = ANVIL_ERROR_INVALID_ARGUMENT;
        change.error = s->name + ": " + error;
    }
    return change;
}

PluginSettings::Change PluginSettings::set(AnvilSetting id, const SettingValue& value) {
    if (Change refused = check(id, value); refused.result != ANVIL_OK) return refused;
    Change change;
    const Setting* s = schema_.get(id);
    const SettingValue v = normalized(*s, value);
    std::vector<Slot::Subscriber> notify;
    {
        const std::lock_guard lock(mutex_);
        if (const Setting* selector = schema_.selector()) {
            const int64_t custom = static_cast<int64_t>(selector->options.size() - 1);
            if (s->profile_selector) {
                // ADR 0015, point 12: the custom set stays in the file whatever is chosen.
                saved_ = next_values(v);
                if (v.integer == custom) custom_ = saved_;
                else custom_[id] = v;
            } else {
                // Point 11: an option changed under a profile switches to Custom,
                // starting from that profile's values.
                if (saved_[selector->id].integer != custom) custom_ = saved_;
                custom_[selector->id].integer = custom;
                custom_[id] = v;
                saved_ = custom_;
            }
            if (!player_file_.empty()) change.saved = write_player_settings(schema_, custom_, player_file_, change.error);
        } else {
            saved_[id] = v;
            if (!player_file_.empty()) change.saved = write_player_settings(schema_, saved_, player_file_, change.error);
        }
        if (!s->restart && !save_only_) {
            current_[id] = v;
            store(*s, *slots_[id], v);
            change.applied = true;
            notify = slots_[id]->subscribers;
        }
    }
    for (const auto& subscriber : notify) subscriber.callback(id, subscriber.context);
    change.notified = notify.size();
    return change;
}

PluginSettings::Change PluginSettings::set_text(AnvilSetting id, std::string_view text) {
    if (Change refused = check_text(id, text); refused.result != ANVIL_OK) return refused;
    std::string error;
    return set(id, *parse_setting_text(*schema_.get(id), text, error));
}

PluginSettings::Change PluginSettings::reset(AnvilSetting id) {
    const Setting* s = schema_.get(id);
    return set(id, s != nullptr ? s->default_value : SettingValue{});
}

std::vector<SettingValue> PluginSettings::next_values(const SettingValue& selector_value) const {
    const Setting* selector = schema_.selector();
    if (selector == nullptr) return custom_;
    const std::string& name = selector->options[static_cast<size_t>(selector_value.integer)].name;
    if (name == kProfileCustom) {
        // Choosing Custom returns to the custom set; with none yet, it starts
        // from the profile the file chose so far (point 12).
        std::vector<SettingValue> values = custom_;
        if (!custom_values_locked()) {
            const std::string& before = selector->options[static_cast<size_t>(saved_.empty() ? 0 : saved_[selector->id].integer)].name;
            if (before != kProfileCustom) {
                const std::string target = before == kProfileAuto ? (profile_ ? profile_->automatic : std::string(kProfileDefault)) : before;
                values = profile_values(schema_, target, kProfileCustom);
            }
        }
        values[selector->id] = selector_value;
        return values;
    }
    const std::string target = name == kProfileAuto ? (profile_ ? profile_->automatic : std::string(kProfileDefault)) : name;
    std::vector<SettingValue> values = profile_values(schema_, target, name);
    for (const Setting& s : schema_.settings) values[s.id] = normalized(s, values[s.id]);
    return values;
}

std::vector<SettingValue> PluginSettings::custom_set() const {
    const std::lock_guard lock(mutex_);
    return custom_;
}

bool PluginSettings::has_custom_values() const {
    const std::lock_guard lock(mutex_);
    return custom_values_locked();
}

bool PluginSettings::custom_values_locked() const {
    for (const Setting& s : schema_.settings) {
        if (!s.profile_selector && s.id < custom_.size() && normalized(s, custom_[s.id]) != normalized(s, s.default_value)) {
            return true;
        }
    }
    return false;
}

std::optional<std::string> PluginSettings::next_profile() const {
    const Setting* selector = schema_.selector();
    if (selector == nullptr) return std::nullopt;
    const std::lock_guard lock(mutex_);
    const auto index = static_cast<size_t>(saved_.empty() ? 0 : saved_[selector->id].integer);
    const std::string& name = index < selector->options.size() ? selector->options[index].name : std::string(kProfileAuto);
    if (name == kProfileCustom) return std::nullopt;
    if (name == kProfileAuto) return profile_ ? profile_->automatic : std::string(kProfileDefault);
    return name;
}

PluginSettings::Change PluginSettings::to_custom() {
    Change change;
    const Setting* selector = schema_.selector();
    if (selector == nullptr) return change;
    const std::lock_guard lock(mutex_);
    const int64_t custom = static_cast<int64_t>(selector->options.size() - 1);
    if (saved_[selector->id].integer == custom) return change;
    custom_ = saved_;
    custom_[selector->id].integer = custom;
    saved_ = custom_;
    if (!player_file_.empty()) change.saved = write_player_settings(schema_, custom_, player_file_, change.error);
    return change;
}

}  // namespace anvil
