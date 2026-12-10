#include "plugin_settings.hpp"

#include "discovery.hpp"
#include "player_save.hpp"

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

// The selector's option of a name; Automatic for one the plugin does not declare.
int64_t option_of(const Setting& selector, std::string_view name) { return selector_index(selector, name).value_or(0); }

const char* kLocked = "locked in a multiplayer game";

}  // namespace

PluginChoices read_plugin_choices(const SettingsFile& schema, Manifest manifest, std::filesystem::path player_file,
                                  std::filesystem::path anvil_toml, const std::vector<PlaysetMod>& mods,
                                  const std::optional<std::string>& selector) {
    PluginChoices c;
    c.manifest = std::move(manifest);
    c.player_file = std::move(player_file);
    c.anvil_toml = std::move(anvil_toml);
    std::error_code ec;
    const AnvilSettings lists =
        !c.anvil_toml.empty() && std::filesystem::exists(c.anvil_toml, ec) ? read_anvil_settings(c.anvil_toml) : AnvilSettings{};
    PlayerInputs inputs;
    inputs.lists = &lists;
    inputs.mods = &mods;
    const PlayerFile file = c.player_file.empty() ? parse_player_file(schema, c.manifest, std::nullopt)
                                                  : load_player_file(schema, c.manifest, c.player_file);
    c.state = read_player_state(schema, c.manifest, file, inputs);
    c.start = effective_choices(schema, c.manifest, c.state, selector);
    return c;
}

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
                                                       const SharedVariables& shared) {
    Manifest manifest;
    manifest.id = std::string(plugin_id);
    // anvil/data/<id>/settings.toml: anvil.toml is three folders up.
    const std::filesystem::path anvil_toml =
        player_file.empty() ? std::filesystem::path() : player_file.parent_path().parent_path().parent_path() / "anvil.toml";
    PluginChoices choices = read_plugin_choices(schema, std::move(manifest), player_file, anvil_toml);
    return init(std::move(schema), std::move(choices), environment, shared);
}

std::vector<PluginSettings::Note> PluginSettings::init(SettingsFile schema, PluginChoices choices,
                                                       const Environment& environment, const SharedVariables& shared) {
    std::vector<Note> notes;
    schema_ = std::move(schema);
    manifest_ = std::move(choices.manifest);
    player_file_ = std::move(choices.player_file);
    anvil_toml_ = std::move(choices.anvil_toml);
    state_ = std::move(choices.state);
    start_ = std::move(choices.start);
    const std::string& plugin_id = manifest_.id;
    const size_t count = schema_.settings.size();
    // Choices that were read for another copy of the plugin are read again as this one's.
    if (state_.own.values.size() != count || state_.own.modules.size() != manifest_.modules.size()) {
        PluginChoices again = read_plugin_choices(schema_, manifest_, player_file_, anvil_toml_);
        state_ = std::move(again.state);
        start_ = std::move(again.start);
    } else if (start_.values.size() != count || start_.modules_on.size() != manifest_.modules.size()) {
        start_ = effective_choices(schema_, manifest_, state_);
    }
    next_ = effective_choices(schema_, manifest_, state_);
    has_choices_ = true;
    current_.resize(count);
    slots_.clear();
    for (size_t i = 0; i < count; ++i) slots_.push_back(std::make_unique<Slot>());

    const std::string where = "data/" + plugin_id + "/settings.toml";
    for (const auto& w : state_.warnings) {
        warnings_.push_back(where + ", " + w);
        notes.push_back({ANVIL_LOG_WARNING, warnings_.back()});
    }
    for (const auto& s : schema_.settings) current_[s.id] = normalized(s, start_.values[s.id]);
    SettingValue resolved_selector;  // the selector's slot: the profile in effect
    if (const Setting* selector = schema_.selector()) {
        resolved_selector = current_[selector->id];
        // The plugin reads the profile in effect; the apps compare the selector's
        // value now with the next start's, so Automatic stays Automatic there
        // instead of showing as a change (ADR 0015, point 15).
        if (start_.profile && start_.profile->selected == kProfileAuto) {
            current_[selector->id].integer = option_of(*selector, kProfileAuto);
        }
    }
    for (const auto& s : schema_.settings) {
        if (s.profile_selector) {
            // Its variable chose the profile in the plan, which logs it.
            store(s, *slots_[s.id], resolved_selector);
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
    // otherwise do nothing without a word: the module's switch replaced it.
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
                            "; ignored");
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
    if (id >= next_.values.size() || id >= schema_.settings.size()) return std::nullopt;
    const Setting& s = schema_.settings[id];
    if (s.profile_selector && next_.profile) {
        SettingValue chosen;
        chosen.integer = option_of(s, next_.profile->selected);
        return chosen;
    }
    return normalized(s, next_.values[id]);
}

std::optional<SettingValue> PluginSettings::underneath(AnvilSetting id) const {
    const std::lock_guard lock(mutex_);
    if (id >= next_.under_values.size() || id >= schema_.settings.size()) return std::nullopt;
    const Setting& s = schema_.settings[id];
    if (s.profile_selector) {
        SettingValue base;
        base.integer = option_of(s, next_.base);
        return base;
    }
    return normalized(s, next_.under_values[id]);
}

EffectiveChoices PluginSettings::next() const {
    const std::lock_guard lock(mutex_);
    return next_;
}

PlayerState PluginSettings::choices() const {
    const std::lock_guard lock(mutex_);
    return state_;
}

ChoiceFrom PluginSettings::value_from(AnvilSetting id) const {
    const std::lock_guard lock(mutex_);
    return id < next_.value_from.size() ? next_.value_from[id] : ChoiceFrom::Default;
}

bool PluginSettings::grants(std::string_view module, bool ironman) const {
    const std::lock_guard lock(mutex_);
    return std::any_of(state_.grants.begin(), state_.grants.end(), [&](const RetiredGrant& g) {
        return g.module == module && (ironman ? g.ironman : g.multiplayer);
    });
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

PluginSettings::Change PluginSettings::edit(const PlayerEdit& edit, const EditOptions& options) {
    Change change;
    const bool sets = edit.kind == PlayerEdit::Kind::SetValue;
    // The setting the edit names, which the plugin reads at once when it is restart = false.
    const Setting* named = sets || edit.kind == PlayerEdit::Kind::ResetValue ? schema_.get(edit.setting) : nullptr;
    if (sets || edit.kind == PlayerEdit::Kind::ResetValue) {
        if (Change refused = check(edit.setting, sets ? edit.value : named != nullptr ? named->default_value : SettingValue{});
            refused.result != ANVIL_OK) {
            return refused;
        }
    }
    const auto locked = [&](uint32_t id) { return id < options.locked.size() && options.locked[id]; };
    if (named != nullptr && locked(named->id)) {
        change.result = ANVIL_ERROR_WRONG_PHASE;
        change.error = kLocked;
        return change;
    }
    struct Fire {
        AnvilSetting id;
        std::vector<Slot::Subscriber> subscribers;
    };
    std::vector<Fire> fire;
    {
        std::unique_lock<std::mutex> files;
        if (options.files != nullptr) files = std::unique_lock<std::mutex>(*options.files);
        const std::lock_guard lock(mutex_);
        const auto apply = [&](const Setting& s, const SettingValue& value) {
            if (s.profile_selector || s.restart || save_only_) return;
            current_[s.id] = normalized(s, value);
            store(s, *slots_[s.id], current_[s.id]);
            change.applied = true;
            fire.push_back({s.id, slots_[s.id]->subscribers});
        };
        // What the plugin reads of `named` from now on, also when the change cannot be saved.
        std::optional<SettingValue> session;
        if (!state_.usable) {
            // Nothing of the player's own applies, so what is underneath is the next start's value.
            change.error = unread_refusal(state_, "the plugin's settings.toml in anvil/data", "the change is not saved");
            if (named != nullptr && !named->profile_selector) session = sets ? edit.value : next_.values[named->id];
        } else {
            PlayerState state = state_;
            std::string error;
            if (!apply_player_edit(schema_, manifest_, state, edit, error)) {
                change.result = ANVIL_ERROR_INVALID_ARGUMENT;
                change.error = std::move(error);
                return change;
            }
            EffectiveChoices next = effective_choices(schema_, manifest_, state);
            for (const Setting& s : schema_.settings) {
                if (s.profile_selector || !locked(s.id)) continue;
                if (normalized(s, next.values[s.id]) == normalized(s, next_.values[s.id])) continue;
                change.result = ANVIL_ERROR_WRONG_PHASE;
                change.error = "it would change " + s.name + ", which is " + kLocked;
                return change;
            }
            if (named != nullptr && !named->profile_selector) session = next.values[named->id];
            bool keep = true;  // without a file the change holds for the session
            if (!player_file_.empty()) {
                PlayerSaveTarget target;
                target.player_file = player_file_;
                target.anvil_toml = anvil_toml_;
                PlayerSave saved = save_player_state(schema_, manifest_, state, target);
                change.saved = keep = saved.saved;
                change.error = std::move(saved.error);
                change.list_edits = std::move(saved.list_edits);
                for (PlayerSave::Note& note : saved.notes) change.notes.push_back({note.level, std::move(note.message)});
            }
            if (keep) {
                for (const Setting& s : schema_.settings) {
                    if (&s == named || normalized(s, next.values[s.id]) == normalized(s, next_.values[s.id])) continue;
                    apply(s, next.values[s.id]);
                }
                state_ = std::move(state);
                next_ = std::move(next);
            }
        }
        if (session) apply(*named, *session);
    }
    for (const Fire& f : fire) {
        for (const auto& subscriber : f.subscribers) subscriber.callback(f.id, subscriber.context);
        change.notified += f.subscribers.size();
    }
    return change;
}

PluginSettings::Change PluginSettings::set(AnvilSetting id, const SettingValue& value) {
    return edit(PlayerEdit::set_value(id, value));
}

PluginSettings::Change PluginSettings::set_text(AnvilSetting id, std::string_view text) {
    if (Change refused = check_text(id, text); refused.result != ANVIL_OK) return refused;
    std::string error;
    return set(id, *parse_setting_text(*schema_.get(id), text, error));
}

PluginSettings::Change PluginSettings::reset(AnvilSetting id) { return edit(PlayerEdit::reset_value(id)); }

PluginSettings::Change PluginSettings::revoke_grant(std::string_view module, bool ironman) {
    Change change;
    const std::lock_guard lock(mutex_);
    PlayerState state = state_;
    if (!drop_grants(state, module, ironman)) return change;
    if (player_file_.empty()) {
        state_ = std::move(state);
        return change;
    }
    PlayerSaveTarget target;
    target.player_file = player_file_;
    target.anvil_toml = anvil_toml_;
    PlayerSave saved = save_player_state(schema_, manifest_, state, target);
    change.error = std::move(saved.error);
    change.list_edits = std::move(saved.list_edits);
    for (PlayerSave::Note& note : saved.notes) change.notes.push_back({note.level, std::move(note.message)});
    if (!saved.saved) {
        change.result = ANVIL_ERROR_INTERNAL;
        return change;
    }
    change.saved = true;
    state_ = std::move(state);
    next_ = effective_choices(schema_, manifest_, state_);
    return change;
}

}  // namespace anvil
