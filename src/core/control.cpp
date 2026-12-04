#include "control.hpp"
#include "c_api.hpp"
#include "catalog_signature.hpp"

#include "anvil_toml_edit.hpp"
#include "crash.hpp"
#include "discovery.hpp"
#include "game_build.hpp"
#include "log.hpp"
#include "plugin_set.hpp"
#include "plugin_settings.hpp"
#include "plugin_hash.hpp"
#include "services.hpp"
#include "symbols.hpp"
#include "withdrawn_kept.hpp"

#include <anvil/anvil_game.h>

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstddef>
#include <cstring>

namespace anvil {
namespace {

Control* g_control = nullptr;

constexpr size_t kTailBytes = 64 * 1024;

// The overlay does not turn itself or what it needs off (ADR 0013, point 7).
constexpr const char* kOverlayId = "anvil-overlay";
const char* kNeeded = "needed";
const char* kNotOffered = "not-offered";

void copy_error(AnvilControlResult* out, const std::string& error) {
    if (out == nullptr) return;
    const size_t n = std::min(error.size(), sizeof(out->error) - 1);
    std::memcpy(out->error, error.data(), n);
    out->error[n] = '\0';
}

void reset_result(AnvilControlResult* out) {
    if (out == nullptr) return;
    *out = AnvilControlResult{};
    out->size = sizeof(*out);
}

// ADR 0013, point 14: a setting that counts, in a multiplayer session.
AnvilResult locked(AnvilControlResult* out) {
    copy_error(out, "locked in a multiplayer game");
    return ANVIL_ERROR_WRONG_PHASE;
}

AnvilResult finish_change(const PluginSettings::Change& change, AnvilControlResult* out) {
    if (out != nullptr) {
        out->applied = change.applied ? 1 : 0;
        out->saved = change.saved ? 1 : 0;
        out->notified = static_cast<uint32_t>(change.notified);
        copy_error(out, change.error);
    }
    return change.result;
}

// ---- the C table ---------------------------------------------------------------

// Only as far as the caller's `size` says, since fields are appended (1.23).
// A `size` of 0 gets nothing: v1 filled the whole struct then, for callers
// from before 1.23, and wrote past an older caller's struct (v2, 1.29).
void svc_status(AnvilControlStatus* out) {
    if (out == nullptr || out->size < sizeof(uint32_t)) return;
    const uint32_t size = std::min<uint32_t>(out->size, sizeof(AnvilControlStatus));
    AnvilControlStatus full{};
    full.size = sizeof(full);
    if (g_control != nullptr) g_control->status(full);
    std::memcpy(out, &full, size);
    out->size = size;
}

// Fills the caller's struct only as far as its `size` says (an overlay built
// before fields were appended passes a smaller one).
template <typename T, typename Fill> int fill_sized(T* out, Fill&& fill) {
    if (g_control == nullptr || out == nullptr || out->size < sizeof(uint32_t)) return 0;
    T full{};
    if (!fill(full)) return 0;
    const uint32_t size = out->size;
    std::memcpy(out, &full, std::min<size_t>(size, sizeof(T)));
    out->size = std::min<uint32_t>(size, sizeof(T));
    return 1;
}

int svc_plugin(uint32_t index, AnvilControlPlugin* out) {
    return fill_sized(out, [&](AnvilControlPlugin& full) { return g_control->plugin(index, full); });
}

int svc_warning(uint32_t index, AnvilControlSink sink, void* context) {
    if (g_control == nullptr || sink == nullptr) return 0;
    const auto line = g_control->warning(index);
    if (!line) return 0;
    sink(context, line->data(), line->size());
    return 1;
}

PluginSettings* settings_of(const char* plugin_id) {
    return g_control != nullptr && plugin_id != nullptr ? g_control->settings_of(plugin_id) : nullptr;
}

uint32_t svc_setting_count(const char* plugin_id) {
    const PluginSettings* s = settings_of(plugin_id);
    return s == nullptr ? 0 : static_cast<uint32_t>(s->size());
}

int svc_setting_info(const char* plugin_id, AnvilSetting setting, AnvilControlSetting* out) {
    if (plugin_id == nullptr) return 0;
    return fill_sized(out, [&](AnvilControlSetting& full) { return g_control->setting_info(plugin_id, setting, full); });
}

int svc_setting_option(const char* plugin_id, AnvilSetting setting, uint32_t index, const char** name,
                       const char** label) {
    const PluginSettings* s = settings_of(plugin_id);
    const Setting* d = s == nullptr ? nullptr : s->schema().get(setting);
    if (d == nullptr || index >= d->options.size()) return 0;
    const SettingOption& o = d->options[index];
    if (name != nullptr) *name = o.name.c_str();
    if (label != nullptr) *label = o.label.empty() ? o.name.c_str() : o.label.c_str();
    return 1;
}

int svc_setting_value(const char* plugin_id, AnvilSetting setting, uint32_t which, AnvilControlSink sink,
                      void* context) {
    const PluginSettings* s = settings_of(plugin_id);
    const Setting* d = s == nullptr ? nullptr : s->schema().get(setting);
    if (d == nullptr || sink == nullptr) return 0;
    std::optional<SettingValue> value;
    switch (which) {
    case ANVIL_CONTROL_VALUE_CURRENT: value = s->current(setting); break;
    case ANVIL_CONTROL_VALUE_SAVED: value = s->saved(setting); break;
    case ANVIL_CONTROL_VALUE_DEFAULT: value = d->default_value; break;
    default: return 0;
    }
    if (!value) return 0;
    const std::string text = setting_text(*d, *value);
    sink(context, text.data(), text.size());
    return 1;
}

// ---- the writes (AnvilControlWrites, design §15 "Who writes") --------------------

const char* kOnlyOverlay = "only the overlay Anvil ships writes through anvil.control";

// A write's line in anvil.log names its caller.
std::string by_line(const std::string& line, std::string_view by) { return line + " (by " + std::string(by) + ")"; }

// Each write's first step: its caller is the shipped overlay (Control::writer,
// which notes any other in anvil.log), else UNSUPPORTED and nothing changes.
bool may_write(AnvilPlugin* self, AnvilControlResult* out) {
    reset_result(out);
    if (g_control != nullptr && g_control->writer(self)) return true;
    copy_error(out, kOnlyOverlay);
    return false;
}

// A setting change the settings took, in anvil.log: which setting and who
// changed it. Not the value: a string setting may hold what the player keeps
// to themselves, and players attach the log to reports.
AnvilResult setting_logged(const AnvilPlugin* self, const char* plugin_id, AnvilSetting setting, const char* what,
                           AnvilResult r) {
    if (r != ANVIL_OK) return r;
    const PluginSettings* s = settings_of(plugin_id);
    const Setting* d = s != nullptr ? s->schema().get(setting) : nullptr;
    Log::instance().write(ANVIL_LOG_INFO, "anvil",
                          std::string(plugin_id) + "'s setting " + (d != nullptr ? d->name : std::to_string(setting)) +
                              " " + what + " (by " + self->name + ")");
    return r;
}

// ADR 0015, point 11: a change a profile would override switches to Custom
// first, and only a change the settings take: `check` is theirs (an unknown
// setting, a value that does not fit), made before anything is written, so a
// refused change leaves the profile, anvil.toml and the player's file alone.
AnvilResult leave_profile(const char* plugin_id, AnvilSetting setting, const PluginSettings::Change& check,
                          std::string_view by, AnvilControlResult* out) {
    if (check.result != ANVIL_OK) return finish_change(check, out);
    if (!g_control->leaves_profile(plugin_id, setting)) return ANVIL_OK;
    std::string error;
    const AnvilResult r = g_control->profile_to_custom(plugin_id, by, error);
    if (r != ANVIL_OK) copy_error(out, error);
    return r;
}

// Point 12: choosing Custom with no custom set starts from the profile, its
// module switches too. True when the selector `setting` is set to Custom so.
bool starts_custom(const char* plugin_id, AnvilSetting setting, bool to_custom) {
    if (!to_custom) return false;
    const PluginSettings* s = settings_of(plugin_id);
    const Setting* selector = s != nullptr ? s->schema().selector() : nullptr;
    if (selector == nullptr || selector->id != setting || !s->next_profile()) return false;
    AnvilControlProfile p{};
    p.size = sizeof(p);
    return g_control->profile(plugin_id, p) && p.has_custom_set == 0;
}

bool is_custom_index(const PluginSettings& s, AnvilSetting setting, int64_t index) {
    const Setting* selector = s.schema().selector();
    return selector != nullptr && selector->id == setting && index == static_cast<int64_t>(selector->options.size() - 1);
}

AnvilResult custom_from_profile(const char* plugin_id, std::string_view by, AnvilControlResult* out) {
    std::string error;
    const AnvilResult r = g_control->profile_to_custom(plugin_id, by, error);
    if (out != nullptr) {
        out->saved = r == ANVIL_OK ? 1 : 0;
        copy_error(out, error);
    }
    return r;
}

AnvilResult set_value(const char* plugin_id, AnvilSetting setting, const AnvilControlValue* value, std::string_view by,
                      AnvilControlResult* out) {
    PluginSettings* s = settings_of(plugin_id);
    if (s == nullptr) {
        copy_error(out, "no such plugin");
        return ANVIL_ERROR_NOT_FOUND;
    }
    if (value == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
    if (g_control->setting_locked(plugin_id, setting)) return locked(out);
    SettingValue v;
    v.integer = value->integer;
    v.real = value->real;
    if (value->text != nullptr) v.text = value->text;
    if (starts_custom(plugin_id, setting, is_custom_index(*s, setting, v.integer))) {
        return custom_from_profile(plugin_id, by, out);
    }
    if (const AnvilResult r = leave_profile(plugin_id, setting, s->check(setting, v), by, out); r != ANVIL_OK) return r;
    return finish_change(s->set(setting, v), out);
}

AnvilResult svc_setting_set(AnvilPlugin* self, const char* plugin_id, AnvilSetting setting,
                            const AnvilControlValue* value, AnvilControlResult* out) {
    if (!may_write(self, out)) return ANVIL_ERROR_UNSUPPORTED;
    return setting_logged(self, plugin_id, setting, "is changed", set_value(plugin_id, setting, value, self->name, out));
}

AnvilResult set_text(const char* plugin_id, AnvilSetting setting, const char* text, std::string_view by,
                     AnvilControlResult* out) {
    PluginSettings* s = settings_of(plugin_id);
    if (s == nullptr) {
        copy_error(out, "no such plugin");
        return ANVIL_ERROR_NOT_FOUND;
    }
    if (text == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
    if (g_control->setting_locked(plugin_id, setting)) return locked(out);
    if (starts_custom(plugin_id, setting, std::string_view(text) == kProfileCustom)) {
        return custom_from_profile(plugin_id, by, out);
    }
    if (const AnvilResult r = leave_profile(plugin_id, setting, s->check_text(setting, text), by, out); r != ANVIL_OK) {
        return r;
    }
    return finish_change(s->set_text(setting, text), out);
}

AnvilResult svc_setting_set_text(AnvilPlugin* self, const char* plugin_id, AnvilSetting setting, const char* text,
                                 AnvilControlResult* out) {
    if (!may_write(self, out)) return ANVIL_ERROR_UNSUPPORTED;
    return setting_logged(self, plugin_id, setting, "is changed", set_text(plugin_id, setting, text, self->name, out));
}

AnvilResult reset_value(const char* plugin_id, AnvilSetting setting, std::string_view by, AnvilControlResult* out) {
    PluginSettings* s = settings_of(plugin_id);
    if (s == nullptr) {
        copy_error(out, "no such plugin");
        return ANVIL_ERROR_NOT_FOUND;
    }
    if (g_control->setting_locked(plugin_id, setting)) return locked(out);
    const Setting* d = s->schema().get(setting);
    const PluginSettings::Change check = s->check(setting, d != nullptr ? d->default_value : SettingValue{});
    if (const AnvilResult r = leave_profile(plugin_id, setting, check, by, out); r != ANVIL_OK) return r;
    return finish_change(s->reset(setting), out);
}

AnvilResult svc_setting_reset(AnvilPlugin* self, const char* plugin_id, AnvilSetting setting, AnvilControlResult* out) {
    if (!may_write(self, out)) return ANVIL_ERROR_UNSUPPORTED;
    return setting_logged(self, plugin_id, setting, "is reset to its default", reset_value(plugin_id, setting, self->name, out));
}

int svc_setting_warning(const char* plugin_id, uint32_t index, AnvilControlSink sink, void* context) {
    const PluginSettings* s = settings_of(plugin_id);
    if (s == nullptr || sink == nullptr || index >= s->warnings().size()) return 0;
    const std::string& line = s->warnings()[index];
    sink(context, line.data(), line.size());
    return 1;
}

int svc_previous_crash(AnvilControlCrash* out) {
    if (g_control == nullptr || out == nullptr) return 0;
    const AnvilControlCrash* crash = g_control->previous_crash();
    if (crash == nullptr) return 0;
    *out = *crash;
    return 1;
}

uint32_t svc_log_tail(uint32_t max_lines, AnvilControlSink sink, void* context) {
    if (g_control == nullptr || sink == nullptr) return 0;
    const std::string tail = g_control->log_tail(max_lines);
    sink(context, tail.data(), tail.size());
    return static_cast<uint32_t>(std::count(tail.begin(), tail.end(), '\n') +
                                 (!tail.empty() && tail.back() != '\n' ? 1 : 0));
}

AnvilResult svc_disable_next_start(AnvilPlugin* self, const char* plugin_id, AnvilControlResult* out) {
    if (!may_write(self, out)) return ANVIL_ERROR_UNSUPPORTED;
    if (plugin_id == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
    std::string error;
    const AnvilResult r = g_control->disable_next_start(plugin_id, self->name, error);
    if (out != nullptr) out->saved = r == ANVIL_OK ? 1 : 0;
    copy_error(out, error);
    return r;
}

uint32_t svc_mod_plugin_count() { return g_control != nullptr ? g_control->mod_plugin_count() : 0; }

int svc_mod_plugin(uint32_t index, AnvilControlModPlugin* out) {
    return fill_sized(out, [&](AnvilControlModPlugin& full) { return g_control->mod_plugin(index, full); });
}

AnvilResult svc_approve_mod_plugin(AnvilPlugin* self, uint32_t index, const char* hash, AnvilControlResult* out) {
    if (!may_write(self, out)) return ANVIL_ERROR_UNSUPPORTED;
    if (hash == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
    std::string error;
    const AnvilResult r = g_control->approve_mod_plugin(index, hash, self->name, error);
    if (out != nullptr) out->saved = r == ANVIL_OK ? 1 : 0;
    copy_error(out, error);
    return r;
}

AnvilResult svc_revoke_mod_plugin(AnvilPlugin* self, uint32_t index, AnvilControlResult* out) {
    if (!may_write(self, out)) return ANVIL_ERROR_UNSUPPORTED;
    std::string error;
    const AnvilResult r = g_control->revoke_mod_plugin(index, self->name, error);
    if (out != nullptr) out->saved = r == ANVIL_OK ? 1 : 0;
    copy_error(out, error);
    return r;
}

int svc_trusted_list() { return g_control != nullptr && g_control->trusted_list() ? 1 : 0; }

AnvilResult svc_set_trusted_list(AnvilPlugin* self, int on, AnvilControlResult* out) {
    if (!may_write(self, out)) return ANVIL_ERROR_UNSUPPORTED;
    std::string error;
    const AnvilResult r = g_control->set_trusted_list(on != 0, self->name, error);
    if (out != nullptr) out->saved = r == ANVIL_OK ? 1 : 0;
    copy_error(out, error);
    return r;
}

AnvilResult svc_approve_mod_plugin_by_list(AnvilPlugin* self, uint32_t index, const char* hash,
                                           AnvilControlResult* out) {
    if (!may_write(self, out)) return ANVIL_ERROR_UNSUPPORTED;
    if (hash == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
    std::string error;
    const AnvilResult r = g_control->approve_mod_plugin(index, hash, self->name, error, ApprovedBy::List);
    if (out != nullptr) out->saved = r == ANVIL_OK ? 1 : 0;
    copy_error(out, error);
    return r;
}

AnvilResult svc_revoke_mod_plugin_declined(AnvilPlugin* self, uint32_t index, AnvilControlResult* out) {
    if (!may_write(self, out)) return ANVIL_ERROR_UNSUPPORTED;
    std::string error;
    const AnvilResult r = g_control->revoke_mod_plugin(index, self->name, error, true);
    if (out != nullptr) out->saved = r == ANVIL_OK ? 1 : 0;
    copy_error(out, error);
    return r;
}

const char* svc_language() { return g_control != nullptr ? g_control->language() : "en"; }

int svc_plugin_of(const AnvilPlugin* plugin, AnvilControlPlugin* out) {
    return fill_sized(out, [&](AnvilControlPlugin& full) { return g_control->plugin_of(plugin, full); });
}

const char* svc_plugin_text(const char* plugin_id, const char* english) {
    if (g_control == nullptr || plugin_id == nullptr) return english;
    return g_control->plugin_text(plugin_id, english);
}

const char* svc_mod_plugin_text(uint32_t index, const char* english) {
    return g_control != nullptr ? g_control->mod_plugin_text(index, english) : english;
}

uint32_t svc_module_count(const char* plugin_id) {
    return g_control != nullptr && plugin_id != nullptr ? g_control->module_count(plugin_id) : 0;
}

int svc_module(const char* plugin_id, uint32_t index, AnvilControlModule* out) {
    if (plugin_id == nullptr) return 0;
    return fill_sized(out, [&](AnvilControlModule& full) { return g_control->module(plugin_id, index, full); });
}

uint32_t svc_mod_plugin_module_count(uint32_t index) {
    return g_control != nullptr ? g_control->mod_plugin_module_count(index) : 0;
}

int svc_mod_plugin_module(uint32_t index, uint32_t module, AnvilControlModule* out) {
    return fill_sized(out, [&](AnvilControlModule& full) { return g_control->mod_plugin_module(index, module, full); });
}

int svc_switch_state(const char* key, uint32_t which, AnvilControlSwitch* out) {
    if (key == nullptr) return 0;
    return fill_sized(out, [&](AnvilControlSwitch& full) { return g_control->switch_state(key, which, full); });
}

AnvilResult svc_switch_set(AnvilPlugin* self, const char* key, uint32_t which, int on, AnvilControlSwitch* state,
                           AnvilControlResult* out) {
    if (!may_write(self, out)) return ANVIL_ERROR_UNSUPPORTED;
    if (key == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
    std::string error;
    const AnvilResult r = g_control->switch_set(key, which, on != 0, self->name, error);
    if (out != nullptr) out->saved = r == ANVIL_OK ? 1 : 0;
    copy_error(out, error);
    if (state != nullptr) svc_switch_state(key, which, state);
    return r;
}

int svc_last_start(AnvilControlSink sink, void* context) {
    if (g_control == nullptr || sink == nullptr || g_control->last_start().empty()) return 0;
    const std::string& text = g_control->last_start();
    sink(context, text.data(), text.size());
    return 1;
}

int svc_requirement(const char* plugin_id, uint32_t index, AnvilControlRequirement* out) {
    if (plugin_id == nullptr) return 0;
    return fill_sized(out, [&](AnvilControlRequirement& full) { return g_control->requirement(plugin_id, index, full); });
}

int svc_next_start(const char* plugin_id, AnvilControlNextStart* out) {
    if (plugin_id == nullptr) return 0;
    return fill_sized(out, [&](AnvilControlNextStart& full) { return g_control->next_start(plugin_id, full); });
}

int svc_mod_plugin_next_start(uint32_t index, AnvilControlNextStart* out) {
    return fill_sized(out, [&](AnvilControlNextStart& full) { return g_control->mod_plugin_next_start(index, full); });
}

AnvilResult svc_set_crash_note(AnvilPlugin* self, AnvilControlCrashNote note, void* context) {
    if (self == nullptr || self->record == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
    return crash::set_note(self, note, context) ? ANVIL_OK : ANVIL_ERROR_ALREADY_EXISTS;
}

int svc_profile(const char* plugin_id, AnvilControlProfile* out) {
    if (g_control == nullptr || plugin_id == nullptr) return 0;
    return fill_sized(out, [&](AnvilControlProfile& full) { return g_control->profile(plugin_id, full); });
}

AnvilResult svc_profile_to_custom(AnvilPlugin* self, const char* plugin_id, AnvilControlResult* out) {
    if (!may_write(self, out)) return ANVIL_ERROR_UNSUPPORTED;
    if (plugin_id == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
    return custom_from_profile(plugin_id, self->name, out);
}

int svc_plugin_hash(const char* plugin_id, AnvilControlSink sink, void* context) {
    if (g_control == nullptr || plugin_id == nullptr || sink == nullptr) return 0;
    const std::string hash = g_control->plugin_hash(plugin_id);
    if (hash.empty()) return 0;
    sink(context, hash.data(), hash.size());
    return 1;
}

AnvilResult svc_keep_withdrawn(AnvilPlugin* self, const char* hash, AnvilControlResult* out) {
    if (!may_write(self, out)) return ANVIL_ERROR_UNSUPPORTED;
    if (hash == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
    std::string error;
    const AnvilResult r = g_control->keep_withdrawn(hash, self->name, error);
    if (out != nullptr) out->saved = r == ANVIL_OK ? 1 : 0;
    copy_error(out, error);
    return r;
}

AnvilResult svc_record_catalog_seen(AnvilPlugin* self, const char* file, int64_t sequence, AnvilControlResult* out) {
    if (!may_write(self, out)) return ANVIL_ERROR_UNSUPPORTED;
    if (file == nullptr || sequence < 1) return ANVIL_ERROR_INVALID_ARGUMENT;
    std::string error;
    const AnvilResult r = g_control->record_catalog_seen(file, sequence, self->name, error);
    if (out != nullptr) out->saved = r == ANVIL_OK ? 1 : 0;
    copy_error(out, error);
    return r;
}

const AnvilControlWrites* svc_writes(AnvilPlugin* self) { return g_control != nullptr ? g_control->writes(self) : nullptr; }

uint64_t svc_generation() { return g_control != nullptr ? g_control->generation() : 0; }

// A write moves the generation once it is over, whatever it answers or
// throws: one that failed half way may still have changed something.
template <auto F> struct Writing;
template <typename... A, AnvilResult (*F)(A...)> struct Writing<F> {
    static AnvilResult call(A... a) {
        struct Moved {
            ~Moved() {
                if (g_control != nullptr) g_control->changed();
            }
        } moved;
        return F(a...);
    }
};
template <auto F> inline constexpr auto writing = &Writing<F>::call;

const AnvilControlWrites kWrites{
    sizeof(AnvilControlWrites),
    c_api<writing<svc_setting_set>>,
    c_api<writing<svc_setting_set_text>>,
    c_api<writing<svc_setting_reset>>,
    c_api<writing<svc_disable_next_start>>,
    c_api<writing<svc_approve_mod_plugin>>,
    c_api<writing<svc_revoke_mod_plugin>>,
    c_api<writing<svc_switch_set>>,
    c_api<writing<svc_profile_to_custom>>,
    c_api<writing<svc_keep_withdrawn>>,
    c_api<writing<svc_set_trusted_list>>,
    c_api<writing<svc_approve_mod_plugin_by_list>>,
    c_api<writing<svc_revoke_mod_plugin_declined>>,
    c_api<writing<svc_record_catalog_seen>>,
};

const AnvilControlService kService{
    sizeof(AnvilControlService),
    c_api<svc_status>,
    c_api<svc_plugin>,
    c_api<svc_warning>,
    c_api<svc_setting_count>,
    c_api<svc_setting_info>,
    c_api<svc_setting_option>,
    c_api<svc_setting_value>,
    c_api<svc_setting_warning>,
    c_api<svc_previous_crash>,
    c_api<svc_log_tail>,
    c_api<svc_mod_plugin_count>,
    c_api<svc_mod_plugin>,
    c_api<svc_language>,
    c_api<svc_plugin_of>,
    c_api<svc_plugin_text>,
    c_api<svc_mod_plugin_text>,
    c_api<svc_module_count>,
    c_api<svc_module>,
    c_api<svc_mod_plugin_module_count>,
    c_api<svc_mod_plugin_module>,
    c_api<svc_switch_state>,
    c_api<svc_last_start>,
    c_api<svc_requirement>,
    c_api<svc_next_start>,
    c_api<svc_mod_plugin_next_start>,
    c_api<svc_set_crash_note>,
    c_api<svc_profile>,
    c_api<svc_plugin_hash>,
    c_api<svc_trusted_list>,
    c_api<svc_writes>,
    c_api<svc_generation>,
};

// The reason as a message for the overlay (i18n::serialize).
std::string reason_message(const Outcome& o) { return i18n::serialize(o.why.empty() ? i18n::Message(o.reason) : o.why); }

}  // namespace

// ---- Control ---------------------------------------------------------------------

namespace {

// The translation's own copy of the words, which lives as long as `t`.
const char* translated(const PluginTranslation& t, const char* english) {
    if (english == nullptr) return english;
    const auto it = t.text.find(std::string_view(english));
    return it != t.text.end() ? it->second.c_str() : english;
}

}  // namespace

const char* Control::plugin_text(std::string_view plugin_id, const char* english) const {
    const auto it = sources_.translations.find(plugin_id);
    return it != sources_.translations.end() ? translated(it->second, english) : english;
}

const char* Control::mod_plugin_text(uint32_t index, const char* english) const {
    const auto it = sources_.mod_translations.find(index);
    return it != sources_.mod_translations.end() ? translated(it->second, english) : english;
}

Control::Control(ControlSources sources) : sources_(std::move(sources)) {
    if (sources_.plugins != nullptr) {
        for (const PluginRecord& p : *sources_.plugins) {
            const bool skipped = p.handle() == nullptr;
            versions_.push_back(p.declared() ? p.manifest().version.to_string() : std::string());
            std::string authors;
            if (p.declared()) {
                for (const std::string& a : p.manifest().authors) authors += (authors.empty() ? "" : ", ") + a;
            }
            authors_.push_back(std::move(authors));
            messages_.push_back(skipped ? reason_message(*p.outcome()) : std::string());
        }
    }
    disabled_next_.insert(sources_.disabled.begin(), sources_.disabled.end());
    start_.ironman.insert(sources_.allow_ironman.begin(), sources_.allow_ironman.end());
    start_.multiplayer.insert(sources_.allow_multiplayer.begin(), sources_.allow_multiplayer.end());
    start_.enabled_modules.insert(sources_.enabled_modules.begin(), sources_.enabled_modules.end());
    start_.disabled_modules.insert(sources_.disabled_modules.begin(), sources_.disabled_modules.end());
    next_ = start_;
    // anvil-overlay and every plugin it depends on, also optionally (today
    // anvil-game): the overlay is where the player turns things back on.
    if (sources_.plugins != nullptr) {
        std::vector<std::string> todo{kOverlayId};
        while (!todo.empty()) {
            const std::string id = std::move(todo.back());
            todo.pop_back();
            if (!needed_.insert(id).second) continue;
            if (const PluginRecord* p = sources_.plugins->find(id)) {
                for (const Dependency& d : p->manifest().dependencies) {
                    if (!d.implied) todo.push_back(d.id);
                }
            }
        }
    }
    if (sources_.mods != nullptr) {
        for (const TrustEntry& e : sources_.mods->trust.entries) bindings_[e.id] = {e.mod, e.hash, e.by == "list"};
        for (const ModPlugin& p : sources_.mods->plugins) {
            ModView v;
            if (p.manifest) {
                const Manifest& m = *p.manifest;
                v.name = m.name;
                v.version = m.version.to_string();
                for (const auto& a : m.authors) v.authors += (v.authors.empty() ? "" : ", ") + a;
                v.description = m.description;
                v.repository = m.repository;
                v.issues = m.issues;
                for (const Module& mod : m.modules) v.module_keys.push_back(module_key(m, mod));
                if (!m.symbols.empty()) {
                    // plugin.toml is UTF-8: not through the ANSI code page
                    const SymbolFileResult symbols =
                        load_symbols(p.folder / std::filesystem::path(std::u8string(m.symbols.begin(), m.symbols.end())));
                    if (symbols.file) v.symbols = static_cast<uint32_t>(symbols.file->symbols.size());
                }
            }
            for (const auto& o : p.others) v.others += (v.others.empty() ? "" : ", ") + o;
            v.reason_message = i18n::serialize(p.why.empty() ? p.reason : p.why);
            if (p.approval && p.bound) {
                v.approved_version = p.approval->version;
                v.approved_hash = p.approval->hash;
                v.approved_date = p.approval->approved;
                v.approved_by = p.approval->by == "list" ? "list" : "player";
            }
            mod_views_.push_back(std::move(v));
        }
    }
    g_control = this;
}

Control::~Control() {
    if (g_control == this) g_control = nullptr;
}

const AnvilControlService* Control::service() const { return &kService; }

const AnvilControlWrites* Control::writes(const AnvilPlugin* caller) const { return writer(caller) ? &kWrites : nullptr; }

bool Control::writer(const AnvilPlugin* caller) const {
    if (caller != nullptr && caller == sources_.overlay) return true;
    // Named by its plugin's entry: a caller may pass any pointer, so it is
    // only compared, never read.
    AnvilControlPlugin entry{};
    entry.size = sizeof(entry);
    const std::string who = plugin_of(caller, entry) ? "plugin " + std::string(entry.id) : std::string("a caller without a plugin's handle");
    // Noted once per caller, and for the first few only: a plugin that passes
    // a new pointer at each call fills neither the memory nor anvil.log.
    constexpr size_t kMaxRefusedNoted = 16;
    std::lock_guard lock(mutex_);
    if (refused_.size() < kMaxRefusedNoted && refused_.insert(caller).second) {
        Log::instance().write(ANVIL_LOG_WARNING, "anvil",
                              who + " asked to change the player's choices through anvil.control: refused, only the "
                                    "overlay Anvil ships writes (design §15)");
    }
    return false;
}

const AnvilPlugin* shipped_overlay(const PluginSet& plugins, const std::filesystem::path& plugins_dir) {
    const PluginRecord* p = plugins.find(kOverlayId);
    if (p == nullptr || p->handle() == nullptr || !p->mod().empty() || !p->approved_hash().empty()) return nullptr;
    // Its folder is anvil/plugins/anvil-overlay, whatever case the file system gives it.
    const std::wstring folder = std::filesystem::path(p->plugin_dir()).lexically_normal().wstring();
    const std::wstring shipped = (plugins_dir / kOverlayId).lexically_normal().wstring();
    return _wcsicmp(folder.c_str(), shipped.c_str()) == 0 ? p->handle() : nullptr;
}

void Control::loading_done() {
    if (sources_.plugins != nullptr && !loading_done_.load(std::memory_order_acquire)) {
        for (size_t i = 0; i < sources_.plugins->resolved_count(); ++i) {
            const Outcome* o = sources_.plugins->at(i).outcome();
            messages_[i] = o != nullptr ? reason_message(*o) : std::string();
        }
    }
    loading_done_.store(true, std::memory_order_release);
    changed();
}

// Both parts only grow (the log keeps at most Log::kMaxWarnings warnings and
// then none), so their sum moves whenever one of them does.
uint64_t Control::generation() const {
    return changes_.load(std::memory_order_acquire) + Log::instance().warning_count();
}

void Control::changed() { changes_.fetch_add(1, std::memory_order_acq_rel); }

void Control::follow_sessions(ServiceBus& bus) {
    bus.subscribe(
        "anvil", ANVIL_GAME_EVENT_SESSION,
        [](const char*, const void*, void* context) { static_cast<Control*>(context)->changed(); }, this);
}

const PluginRecord* Control::loadable(std::string_view plugin_id) const {
    const PluginRecord* p = sources_.plugins != nullptr ? sources_.plugins->find(plugin_id) : nullptr;
    return p != nullptr && p->handle() != nullptr ? p : nullptr;
}

const PluginRecord* Control::declared(std::string_view plugin_id) const {
    const PluginRecord* p = sources_.plugins != nullptr ? sources_.plugins->find(plugin_id) : nullptr;
    return p != nullptr && p->declared() ? p : nullptr;
}

void Control::status(AnvilControlStatus& out) const {
    out = AnvilControlStatus{};
    out.size = sizeof(out);
    out.anvil_version = sources_.anvil_version;
    out.game_build = sources_.game_build;
    out.safe_mode = sources_.safe_mode ? 1 : 0;
    out.unfinished_starts = sources_.unfinished_starts;
    const size_t all = sources_.plugins ? sources_.plugins->size() : 0;
    const size_t resolved = sources_.plugins ? sources_.plugins->resolved_count() : 0;
    out.plugins = static_cast<uint32_t>(all);
    out.skipped = static_cast<uint32_t>(all - resolved);
    out.warnings = static_cast<uint32_t>(Log::instance().warning_count());
    const bool done = loading_done_.load(std::memory_order_acquire);
    out.loading_done = done ? 1 : 0;
    if (sources_.policy != nullptr) {
        if (const auto session = sources_.policy->session()) {
            out.session = 1;
            out.ironman = session->ironman ? 1 : 0;
            out.multiplayer = session->multiplayer ? 1 : 0;
        }
    }
    out.settings_locked = out.multiplayer;
    if (!done || sources_.plugins == nullptr) return;
    out.loaded = static_cast<uint32_t>(sources_.plugins->count(Outcome::Kind::loaded));
    out.failed = static_cast<uint32_t>(sources_.plugins->count(Outcome::Kind::failed));
    std::vector<std::string> active;
    // A multiplayer game started now (ADR 0013, point 14): the handles this
    // start's allow_multiplayer keeps acting in such a session.
    std::vector<std::string> multiplayer;
    const GameplayOptIns opt_ins{sources_.allow_ironman, sources_.allow_multiplayer};
    for (size_t i = 0; i < resolved; ++i) {
        const PluginRecord& p = sources_.plugins->at(i);
        const Outcome* o = p.outcome();
        if (o == nullptr || o->kind != Outcome::Kind::loaded) continue;
        // One line for the plugin's own handle and one per module that
        // affects gameplay and acts now (ADR 0011): "<plugin>.<module> <version>",
        // with the values of its settings that count (ADR 0013).
        const auto acting = [&](const AnvilPlugin& h) {
            // Out of the game only when none of its changes stayed in (anvil#545 Y2).
            return h.affects_gameplay && (sources_.policy == nullptr || !sources_.policy->out_of_game(h.owner));
        };
        const auto in_multiplayer = [&](const Manifest& m) {
            return m.affects_gameplay && suspension_reason(m, SessionMode{false, true}, opt_ins).empty();
        };
        if (acting(*p.handle())) active.push_back(hash_line(p, p.id(), nullptr));
        if (in_multiplayer(p.manifest())) multiplayer.push_back(hash_line(p, p.id(), nullptr));
        for (const auto& m : p.modules()) {
            if (m.handle == nullptr) continue;
            if (acting(*m.handle)) active.push_back(hash_line(p, m.key, m.declared));
            if (in_multiplayer(module_manifest(p.manifest(), *m.declared))) {
                multiplayer.push_back(hash_line(p, m.key, m.declared));
            }
        }
    }
    out.gameplay_active = static_cast<uint32_t>(active.size());
    const char* version = sources_.anvil_version != nullptr ? sources_.anvil_version : "";
    const std::string hash = multiplayer_code(version, std::move(active));
    std::snprintf(out.gameplay_hash, sizeof(out.gameplay_hash), "%s", hash.c_str());
    const std::string next = multiplayer_code(version, std::move(multiplayer));
    std::snprintf(out.next_game_hash, sizeof(out.next_game_hash), "%s", next.c_str());
}

std::string Control::hash_line(const PluginRecord& p, const std::string& key, const Module* module) const {
    // The bytes that loaded (design §13): two builds with the same id and
    // version differ here. '?' when the folder could not be hashed.
    std::string line = key + " " + p.manifest().version.to_string() + " " +
                       (p.loaded_hash().empty() ? std::string("?") : p.loaded_hash());
    const PluginSettings& values = p.settings();
    std::vector<std::string> counted;
    for (const Setting& s : values.schema().settings) {
        if (s.module != (module != nullptr ? module->id : std::string()) || !setting_counts(s, p.manifest())) continue;
        if (const auto v = values.current(s.id)) counted.push_back(s.name + "=" + setting_text(s, *v));
    }
    std::sort(counted.begin(), counted.end());
    for (const auto& c : counted) line += " " + c;
    return line;
}

bool Control::multiplayer_session() const {
    if (sources_.policy == nullptr) return false;
    const auto session = sources_.policy->session();
    return session && session->multiplayer;
}

bool Control::setting_locked(std::string_view plugin_id, AnvilSetting setting) const {
    if (!multiplayer_session()) return false;
    const PluginRecord* p = loadable(plugin_id);
    const Setting* d = p == nullptr ? nullptr : p->settings().schema().get(setting);
    return d != nullptr && setting_counts(*d, p->manifest());
}

bool Control::plugin(uint32_t index, AnvilControlPlugin& out) const {
    if (sources_.plugins == nullptr || index >= sources_.plugins->size()) return false;
    const PluginRecord& p = sources_.plugins->at(index);
    out = AnvilControlPlugin{};
    out.size = sizeof(out);
    out.id = p.id().c_str();
    out.version = versions_[index].c_str();
    if (const AnvilPlugin* self = p.handle()) {
        const Manifest& m = p.manifest();
        out.name = m.name.c_str();
        out.issues = m.issues.c_str();
        out.early = m.phase == Phase::Early ? 1 : 0;
        out.affects_gameplay = m.affects_gameplay ? 1 : 0;
        out.offers_ironman = m.allow_ironman == Allow::OptIn ? 1 : 0;
        out.offers_multiplayer = m.allow_multiplayer == Allow::OptIn ? 1 : 0;
        out.settings = static_cast<uint32_t>(p.settings().size());
        const Outcome* o = loading_done_.load(std::memory_order_acquire) ? p.outcome() : nullptr;
        out.state = outcome_name(o);
        out.reason = o != nullptr ? o->reason.c_str() : "";
        out.reason_message = o != nullptr ? messages_[index].c_str() : "";
        out.suspended = sources_.policy != nullptr && sources_.policy->suspended(self->owner) ? 1 : 0;
        out.mod = "";
        if (sources_.mods != nullptr && !p.approved_hash().empty()) {
            for (const ModPlugin& mp : sources_.mods->plugins) {
                if (mp.loads() && mp.load_folder.wstring() == p.plugin_dir()) out.mod = mp.mod.name.c_str();
            }
        }
    } else {
        // Skipped, or disabled (by the player or a benchmark arm): "skipped"
        // with the `disabled` flag on the wire; what plugin.toml says when it
        // is known (ADR 0013).
        const Outcome& o = *p.outcome();
        out.name = "";
        out.issues = "";
        if (p.declared()) {
            const Manifest& m = p.manifest();
            out.name = m.name.c_str();
            out.issues = m.issues.c_str();
            out.early = m.phase == Phase::Early ? 1 : 0;
            out.affects_gameplay = m.affects_gameplay ? 1 : 0;
            out.offers_ironman = m.allow_ironman == Allow::OptIn ? 1 : 0;
            out.offers_multiplayer = m.allow_multiplayer == Allow::OptIn ? 1 : 0;
            out.settings = static_cast<uint32_t>(p.settings().size());
        }
        out.state = "skipped";
        out.reason = o.reason.c_str();
        out.reason_message = messages_[index].c_str();
        out.disabled = o.kind == Outcome::Kind::disabled ? 1 : 0;
        out.mod = p.mod().c_str();
        out.awaiting_approval = p.awaiting_approval() ? 1 : 0;
    }
    out.disabled_next_start = disabled_next_start(p.id()) ? 1 : 0;
    out.repository = p.declared() ? p.manifest().repository.c_str() : "";
    out.description = p.declared() ? p.manifest().description.c_str() : "";
    out.authors = authors_[index].c_str();
    return true;
}

bool Control::plugin_of(const AnvilPlugin* plugin, AnvilControlPlugin& out) const {
    // Only compared: a caller may pass any pointer.
    if (plugin == nullptr || sources_.plugins == nullptr) return false;
    for (size_t i = 0; i < sources_.plugins->resolved_count(); ++i) {
        const PluginRecord& p = sources_.plugins->at(i);
        if (p.handle() == plugin) return this->plugin(static_cast<uint32_t>(i), out);
        // A module's handle (ADR 0011): its plugin's entry with the module's
        // key and flags, so a service that checks its caller
        // (anvil-game.commands, anvil-script) gates the module, not the plugin.
        // A module that is on shares its plugin's outcome, so the state stays
        // the plugin's: "failed" also when the plugin failed before
        // anvil_plugin_load ran (a dependency, the approved copy, the DLL).
        for (const auto& m : p.modules()) {
            if (m.handle == nullptr || m.handle != plugin) continue;
            if (!this->plugin(static_cast<uint32_t>(i), out)) return false;
            out.id = m.key.c_str();
            out.name = m.name.c_str();
            out.affects_gameplay = m.handle->affects_gameplay ? 1 : 0;
            out.suspended = sources_.policy != nullptr && sources_.policy->suspended(m.handle->owner) ? 1 : 0;
            return true;
        }
    }
    return false;
}

std::optional<std::string> Control::warning(uint32_t index) const { return Log::instance().warning(index); }

PluginSettings* Control::settings_of(std::string_view plugin_id) const {
    const PluginRecord* p = declared(plugin_id);
    return p != nullptr ? &p->settings() : nullptr;
}

const AnvilControlCrash* Control::previous_crash() {
    std::lock_guard lock(mutex_);
    if (crash_loaded_) return crash_ ? &crash_->view : nullptr;
    crash_loaded_ = true;
    if (sources_.previous_crash.empty()) return nullptr;
    const std::filesystem::path dir = sources_.anvil_dir / "crashes";
    auto summary = load_crash_summary(dir, sources_.previous_crash);
    if (!summary) return nullptr;
    auto cache = std::make_unique<CrashCache>();
    cache->summary = std::move(*summary);
    for (const auto& id : cache->summary.plugins) {
        if (!cache->plugins.empty()) cache->plugins += ", ";
        cache->plugins += id;
    }
    cache->path = (dir / (sources_.previous_crash + ".txt")).wstring();
    cache->report = read_text_file(cache->path, 1 << 20).value_or(std::string());
    // Shown before? The marker holds the name of the last report a start showed.
    const std::filesystem::path shown = sources_.anvil_dir / "data" / "anvil" / "crash-shown.txt";
    std::string marker = read_text_file(shown, 256).value_or(std::string());
    while (!marker.empty() && (marker.back() == '\n' || marker.back() == '\r')) marker.pop_back();
    const bool is_new = marker != sources_.previous_crash;
    if (is_new) {
        std::error_code ignored;
        std::filesystem::create_directories(shown.parent_path(), ignored);
        const std::string text = sources_.previous_crash + "\n";
        const HANDLE h = CreateFileW(shown.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                     nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
            CloseHandle(h);
        }
    }
    AnvilControlCrash& v = cache->view;
    v.size = sizeof(v);
    v.name = sources_.previous_crash.c_str();
    v.level = cache->summary.level.c_str();
    v.summary = cache->summary.summary.c_str();
    v.plugins = cache->plugins.c_str();
    v.issues = cache->summary.issues.c_str();
    v.report = cache->report.c_str();
    v.path = cache->path.c_str();
    v.before_game_ready = cache->summary.before_game_ready ? 1 : 0;
    v.is_new = is_new ? 1 : 0;
    crash_ = std::move(cache);
    return &crash_->view;
}

std::string Control::log_tail(uint32_t max_lines) const {
    return read_text_tail(sources_.anvil_dir / "anvil.log", max_lines, kTailBytes);
}

bool Control::disabled_next_start(std::string_view plugin_id) const {
    std::lock_guard lock(mutex_);
    return disabled_next_.contains(plugin_id);
}

AnvilResult Control::disable_next_start(std::string_view plugin_id, std::string_view by, std::string& error) {
    if (sources_.plugins == nullptr || sources_.plugins->find(plugin_id) == nullptr) {
        error = "no plugin '" + std::string(plugin_id) + "' at this start";
        return ANVIL_ERROR_NOT_FOUND;
    }
    std::lock_guard lock(mutex_);
    // As switch_set refuses it: the overlay is where the player turns things
    // back on, so it keeps itself and what it needs (ADR 0013, point 7).
    if (needed_.contains(plugin_id) && !disabled_next_.contains(plugin_id)) {
        error = "the overlay needs " + std::string(plugin_id) + "; turn it off in Anvil Manager";
        return ANVIL_ERROR_UNSUPPORTED;
    }
    if (!add_disabled_plugin(sources_.anvil_dir / "anvil.toml", plugin_id, error)) {
        Log::instance().write(ANVIL_LOG_WARNING, "anvil", "cannot disable " + std::string(plugin_id) +
                                                              " at the next start: " + error);
        return ANVIL_ERROR_INTERNAL;
    }
    disabled_next_.insert(std::string(plugin_id));
    next_plan_.reset();
    Log::instance().write(ANVIL_LOG_INFO, "anvil",
                          by_line(std::string(plugin_id) + " is disabled from the next start (disabled_plugins in anvil.toml)", by));
    return ANVIL_OK;
}

std::string Control::plugin_hash(std::string_view plugin_id) const {
    const PluginRecord* p = sources_.plugins != nullptr ? sources_.plugins->find(plugin_id) : nullptr;
    // A local plugin: one from a mod runs from its approved copy, whose hash trust.toml has.
    if (p == nullptr || !p->mod().empty() || !p->approved_hash().empty() || p->plugin_dir().empty()) return {};
    const FolderHash hash = hash_plugin_folder(p->plugin_dir());
    if (!hash.error.empty()) {
        Log::instance().write(ANVIL_LOG_WARNING, "anvil", "cannot hash the folder of " + std::string(plugin_id) + ": " + hash.error);
        return {};
    }
    return hash.sha256;
}

AnvilResult Control::keep_withdrawn(std::string_view hash, std::string_view by, std::string& error) {
    std::lock_guard lock(mutex_);
    if (!add_withdrawn_kept(sources_.anvil_dir, hash, error)) {
        Log::instance().write(ANVIL_LOG_WARNING, "anvil", "cannot keep " + std::string(hash) + " in withdrawn-kept.txt: " + error);
        return error.find("not a folder hash") != std::string::npos ? ANVIL_ERROR_INVALID_ARGUMENT : ANVIL_ERROR_INTERNAL;
    }
    Log::instance().write(ANVIL_LOG_INFO, "anvil", by_line("the player keeps using the withdrawn version " + std::string(hash) +
                                                               " (withdrawn-kept.txt): no more reminders at start", by));
    return ANVIL_OK;
}

AnvilResult Control::record_catalog_seen(std::string_view file, int64_t sequence, std::string_view by, std::string& error) {
    trusted::CatalogFile which = trusted::CatalogFile::Trusted;
    if (file == trusted::plain_name(trusted::CatalogFile::Plugins)) {
        which = trusted::CatalogFile::Plugins;
    } else if (file != trusted::plain_name(trusted::CatalogFile::Trusted)) {
        error = "'" + std::string(file) + "' is not a signed catalog file";
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard lock(mutex_);
    if (!trusted::record_catalog_seen(sources_.anvil_dir, which, sequence, error)) {
        Log::instance().write(ANVIL_LOG_WARNING, "anvil", "cannot record " + std::string(file) + "'s sequence in catalog-seen.toml: " + error);
        return ANVIL_ERROR_INTERNAL;
    }
    Log::instance().write(ANVIL_LOG_INFO, "anvil",
                          by_line(std::string(file) + ": the signed sequence " + std::to_string(sequence) +
                                      " is this game folder's floor (catalog-seen.toml)",
                                  by));
    return ANVIL_OK;
}

// ---- plugins in mods ---------------------------------------------------------------

uint32_t Control::mod_plugin_count() const {
    return sources_.mods != nullptr ? static_cast<uint32_t>(sources_.mods->plugins.size()) : 0;
}

std::string Control::running_hash(const std::string& id) const {
    if (sources_.mods == nullptr || sources_.plugins == nullptr) return {};
    for (const ModPlugin& m : sources_.mods->plugins) {
        if (m.id != id || !m.loads()) continue;
        for (size_t i = 0; i < sources_.plugins->resolved_count(); ++i) {
            const PluginRecord& p = sources_.plugins->at(i);
            if (p.plugin_dir() == m.load_folder.wstring()) return p.approved_hash();
        }
    }
    return {};
}

bool Control::mod_plugin(uint32_t index, AnvilControlModPlugin& out) const {
    if (index >= mod_plugin_count()) return false;
    const ModPlugin& p = sources_.mods->plugins[index];
    const ModView& v = mod_views_[index];
    out = AnvilControlModPlugin{};
    out.size = sizeof(out);
    out.id = p.id.c_str();
    out.name = v.name.c_str();
    out.version = v.version.c_str();
    out.authors = v.authors.c_str();
    out.description = v.description.c_str();
    out.repository = v.repository.c_str();
    out.issues = v.issues.c_str();
    out.mod = p.mod.name.c_str();
    out.workshop_id = p.mod.workshop_id.c_str();
    out.state = state_name(p.state);
    out.reason = p.reason.c_str();
    out.reason_message = v.reason_message.c_str();
    out.hash = p.hash.c_str();
    out.others = v.others.c_str();
    out.approved_version = v.approved_version.c_str();
    out.approved_hash = v.approved_hash.c_str();
    out.approved_date = v.approved_date.c_str();
    out.approved_by = v.approved_by.c_str();
    out.affects_gameplay = p.manifest && p.manifest->affects_gameplay ? 1 : 0;
    out.symbols = v.symbols;
    if (p.loads() && loading_done_.load(std::memory_order_acquire) && sources_.plugins != nullptr) {
        for (size_t i = 0; i < sources_.plugins->resolved_count(); ++i) {
            const PluginRecord& r = sources_.plugins->at(i);
            const Outcome* o = r.outcome();
            if (r.plugin_dir() == p.load_folder.wstring() && o != nullptr && o->kind == Outcome::Kind::loaded) out.loaded = 1;
        }
    }
    std::lock_guard lock(mutex_);
    const auto it = bindings_.find(p.id);
    const bool bound_now = it != bindings_.end() && it->second.mod == p.mod.descriptor;
    const bool bound_at_start = p.bound;
    out.approved_next_start = bound_now && it->second.hash == p.hash && !(bound_at_start && p.approval->hash == p.hash);
    out.revoked_next_start = bound_at_start && !bound_now;
    const bool approvable = p.problem.empty() && !p.hash.empty() && p.manifest && p.state != ModPluginState::Shadowed;
    out.can_approve = approvable && !(bound_now && it->second.hash == p.hash) ? 1 : 0;
    out.can_revoke = bound_now ? 1 : 0;
    out.list_approved_next_start = out.approved_next_start && it->second.by_list ? 1 : 0;
    std::optional<anvil::Binding> binding;
    if (it != bindings_.end()) binding = anvil::Binding{it->second.mod, it->second.hash};
    const ListDeclinedFile& declined = declined_locked();
    out.list_declined = declined.holds(p.id, p.mod.descriptor) ? 1 : 0;
    out.list_may_approve = declined.error.empty() && list_eligible(p, binding, declined) == ListSkip::None ? 1 : 0;
    return true;
}

const ListDeclinedFile& Control::declined_locked() const {
    if (!declined_) {
        declined_ = read_list_declined(sources_.anvil_dir);
        if (!declined_->error.empty()) {
            Log::instance().write(ANVIL_LOG_WARNING, "anvil",
                                  "anvil/data/anvil/list-declined.toml does not parse (" + declined_->error +
                                      "), so the team's list approves nothing; fix or remove it");
        }
    }
    return *declined_;
}

bool Control::trusted_list() const {
    std::lock_guard lock(mutex_);
    if (!trusted_list_) trusted_list_ = read_anvil_settings(sources_.anvil_dir / "anvil.toml").trusted_list;
    return *trusted_list_;
}

AnvilResult Control::set_trusted_list(bool on, std::string_view by, std::string& error) {
    std::lock_guard lock(mutex_);
    if (!anvil::set_trusted_list(sources_.anvil_dir / "anvil.toml", on, error)) {
        Log::instance().write(ANVIL_LOG_WARNING, "anvil", std::string("cannot turn ") + (on ? "on" : "off") +
                                                              " Approve from the team's list (trusted_list in anvil.toml): " + error);
        return ANVIL_ERROR_INTERNAL;
    }
    trusted_list_ = on;
    Log::instance().write(ANVIL_LOG_INFO, "anvil",
                          by_line(on ? "the player turned on Approve from the team's list (trusted_list in anvil.toml)"
                                     : "the player turned off Approve from the team's list (trusted_list in anvil.toml); "
                                       "its approvals stay",
                                  by));
    return ANVIL_OK;
}

// ---- modules (ADR 0011) ------------------------------------------------------------

namespace {

void fill_declared(const Module& m, const char* key, AnvilControlModule& out) {
    out = AnvilControlModule{};
    out.size = sizeof(out);
    out.key = key;
    out.id = m.id.c_str();
    out.name = m.name.c_str();
    out.description = m.description.c_str();
    out.affects_gameplay = m.affects_gameplay ? 1 : 0;
    out.offers_ironman = m.allow_ironman == Allow::OptIn ? 1 : 0;
    out.offers_multiplayer = m.allow_multiplayer == Allow::OptIn ? 1 : 0;
    out.on_by_default = m.enabled_by_default ? 1 : 0;
    out.state = "";
    out.group = m.group.c_str();
}


}  // namespace

uint32_t Control::module_count(std::string_view plugin_id) const {
    const PluginRecord* p = declared(plugin_id);
    return p != nullptr ? static_cast<uint32_t>(p->modules().size()) : 0;
}

bool Control::module(std::string_view plugin_id, uint32_t index, AnvilControlModule& out) const {
    const PluginRecord* p = declared(plugin_id);
    if (p == nullptr || index >= p->modules().size()) return false;
    const PluginRecord::ModuleSlot& m = p->modules()[index];
    fill_declared(*m.declared, m.key.c_str(), out);
    out.enabled = m.handle != nullptr ? 1 : 0;
    out.state = p->handle() == nullptr                           ? "skipped"
                : m.handle == nullptr                            ? "disabled"
                : loading_done_.load(std::memory_order_acquire) ? outcome_name(p->outcome())
                                                                : "pending";
    out.suspended = sources_.policy != nullptr && m.handle != nullptr && sources_.policy->suspended(m.handle->owner) ? 1 : 0;
    return true;
}

bool Control::setting_info(std::string_view plugin_id, AnvilSetting setting, AnvilControlSetting& out) const {
    const PluginRecord* p = declared(plugin_id);
    const Setting* d = p == nullptr ? nullptr : p->settings().schema().get(setting);
    if (d == nullptr) return false;
    out = AnvilControlSetting{};
    out.size = sizeof(out);
    out.name = d->name.c_str();
    out.label = d->label.c_str();
    out.description = d->description.c_str();
    out.group = d->group.c_str();
    out.type = static_cast<uint32_t>(d->type);
    out.restart = d->restart ? 1 : 0;
    const bool is_int = d->type == SettingType::Int;
    const auto number = [&](const SettingValue& v) { return is_int ? static_cast<double>(v.integer) : v.real; };
    if (d->min) out.has_min = 1, out.min = number(*d->min);
    if (d->max) out.has_max = 1, out.max = number(*d->max);
    if (d->step) out.has_step = 1, out.step = number(*d->step);
    out.options = static_cast<uint32_t>(d->options.size());
    out.module = -1;
    const auto& modules = p->manifest().modules;
    for (size_t i = 0; i < modules.size(); ++i) {
        if (!d->module.empty() && modules[i].id == d->module) out.module = static_cast<int32_t>(i);
    }
    out.advanced = d->advanced ? 1 : 0;
    out.counts = setting_counts(*d, p->manifest()) ? 1 : 0;
    // A plugin that is off does not act in this game: never locked.
    out.locked = out.counts && p->handle() != nullptr && multiplayer_session() ? 1 : 0;
    return true;
}

bool Control::requirement(std::string_view plugin_id, uint32_t index, AnvilControlRequirement& out) const {
    const PluginRecord* p = declared(plugin_id);
    if (p == nullptr || index >= p->manifest().dependencies.size()) return false;
    const Dependency& d = p->manifest().dependencies[index];
    out = AnvilControlRequirement{};
    out.size = sizeof(out);
    out.id = d.id.c_str();
    out.version = d.range.text().c_str();
    out.optional = d.optional ? 1 : 0;
    out.implied = d.implied ? 1 : 0;
    return true;
}

// ---- switches and opt-ins (ADR 0013, point 7) -------------------------------------

std::optional<Control::Target> Control::target(std::string_view key) const {
    if (sources_.plugins == nullptr) return std::nullopt;
    const size_t dot = key.find('.');
    if (dot == std::string_view::npos) {
        const PluginRecord* p = sources_.plugins->find(key);
        if (p == nullptr) return std::nullopt;
        return Target{p, nullptr, std::string(key)};
    }
    const PluginRecord* p = declared(key.substr(0, dot));
    if (p == nullptr) return std::nullopt;
    for (const Module& m : p->manifest().modules) {
        if (m.id == key.substr(dot + 1)) return Target{p, &m, std::string(key)};
    }
    return std::nullopt;
}

bool Control::state_of(const Target& t, uint32_t which, AnvilControlSwitch& out) const {
    out = AnvilControlSwitch{};
    out.size = sizeof(out);
    out.refusal = "";
    if (which == ANVIL_CONTROL_SWITCH_ON) {
        if (t.module == nullptr) {
            out.this_start = std::find(sources_.disabled.begin(), sources_.disabled.end(), t.key) == sources_.disabled.end();
            out.next_start = !disabled_next_.contains(t.key);
            out.can_set = !(out.next_start && needed_.contains(t.key));
            if (!out.can_set) out.refusal = kNeeded;
        } else {
            const auto on = [&](const Lists& l) {
                return !l.disabled_modules.contains(t.key) && (t.module->enabled_by_default || l.enabled_modules.contains(t.key));
            };
            out.this_start = on(start_);
            out.next_start = on(next_);
            // ADR 0015: under a profile its switches are the profile's.
            const size_t index = static_cast<size_t>(t.module - t.plugin->manifest().modules.data());
            if (const auto now = profile_modules(*t.plugin, false); now && index < now->size()) out.this_start = (*now)[index];
            if (const auto next = profile_modules(*t.plugin, true); next && index < next->size()) out.next_start = (*next)[index];
            out.can_set = 1;
        }
        return true;
    }
    if (which != ANVIL_CONTROL_SWITCH_IRONMAN && which != ANVIL_CONTROL_SWITCH_MULTIPLAYER) return false;
    const bool ironman = which == ANVIL_CONTROL_SWITCH_IRONMAN;
    const Manifest& m = t.plugin->manifest();
    const Allow allow = t.module != nullptr ? (ironman ? t.module->allow_ironman : t.module->allow_multiplayer)
                                            : (ironman ? m.allow_ironman : m.allow_multiplayer);
    const auto& start = ironman ? start_.ironman : start_.multiplayer;
    const auto& next = ironman ? next_.ironman : next_.multiplayer;
    out.this_start = start.contains(t.key);
    out.next_start = next.contains(t.key);
    // An opt-in plugin.toml does not offer can still be taken out.
    out.can_set = allow == Allow::OptIn || out.next_start;
    if (!out.can_set) out.refusal = kNotOffered;
    return true;
}

bool Control::switch_state(std::string_view key, uint32_t which, AnvilControlSwitch& out) const {
    const auto t = target(key);
    if (!t) return false;
    std::lock_guard lock(mutex_);
    return state_of(*t, which, out);
}

AnvilResult Control::switch_set(std::string_view key, uint32_t which, bool on, std::string_view by, std::string& error) {
    const auto t = target(key);
    if (!t) {
        error = "no plugin or module '" + std::string(key) + "' at this start";
        return ANVIL_ERROR_NOT_FOUND;
    }
    const std::filesystem::path file = sources_.anvil_dir / "anvil.toml";
    std::lock_guard lock(mutex_);
    AnvilControlSwitch now{};
    if (!state_of(*t, which, now)) {
        error = "unknown switch " + std::to_string(which);
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    if ((now.next_start != 0) == on) return ANVIL_OK;
    // ADR 0015, point 11: switching a module under a profile switches to Custom first.
    if (which == ANVIL_CONTROL_SWITCH_ON && t->module != nullptr && profile_modules(*t->plugin, true)) {
        if (const AnvilResult r = to_custom_locked(*t->plugin, by, error); r != ANVIL_OK) return r;
    }
    if (!now.can_set) {
        if (std::string_view(now.refusal) == kNeeded) {
            error = "the overlay needs " + t->key + "; turn it off in Anvil Manager";
            return ANVIL_ERROR_UNSUPPORTED;
        }
        error = t->key + " does not offer that opt-in (plugin.toml)";
        return ANVIL_ERROR_NOT_DECLARED;
    }
    std::vector<ListEdit> edits;
    const char* what = "";
    if (which == ANVIL_CONTROL_SWITCH_ON && t->module == nullptr) {
        edits.push_back({"disabled_plugins", t->key, !on});
        what = on ? "is turned on from the next start" : "is turned off from the next start";
    } else if (which == ANVIL_CONTROL_SWITCH_ON) {
        edits = module_switch_edits(t->key, on, t->module->enabled_by_default);
        what = on ? "is turned on from the next start" : "is turned off from the next start";
    } else {
        const bool ironman = which == ANVIL_CONTROL_SWITCH_IRONMAN;
        edits.push_back({ironman ? "allow_ironman" : "allow_multiplayer", t->key, on});
        what = ironman ? (on ? "is allowed in ironman from the next start" : "is no longer allowed in ironman from the next start")
                       : (on ? "is allowed in multiplayer from the next start"
                             : "is no longer allowed in multiplayer from the next start");
    }
    if (!set_listed(file, edits, error)) {
        Log::instance().write(ANVIL_LOG_WARNING, "anvil", "cannot change " + t->key + " in anvil.toml: " + error);
        return ANVIL_ERROR_INTERNAL;
    }
    for (const ListEdit& e : edits) {
        auto* list = e.key == "disabled_plugins"   ? &disabled_next_
                     : e.key == "allow_ironman"    ? &next_.ironman
                     : e.key == "allow_multiplayer" ? &next_.multiplayer
                     : e.key == "enabled_modules"  ? &next_.enabled_modules
                                                   : &next_.disabled_modules;
        if (e.listed) list->insert(e.id);
        else if (const auto it = list->find(e.id); it != list->end()) list->erase(it);
    }
    next_plan_.reset();
    Log::instance().write(ANVIL_LOG_INFO, "anvil", by_line(t->key + " " + what + " (anvil.toml)", by));
    return ANVIL_OK;
}

std::optional<std::vector<bool>> Control::profile_modules(const PluginRecord& plugin, bool next) const {
    const PluginSettings& settings = plugin.settings();
    if (settings.schema().selector() == nullptr) return std::nullopt;
    std::string id;
    if (next) {
        const auto chosen = settings.next_profile();
        if (!chosen) return std::nullopt;
        id = *chosen;
    } else {
        id = settings.profile() ? settings.profile()->resolved : std::string(kProfileDefault);
        if (id == kProfileCustom) return std::nullopt;
    }
    return profile_modules_on(settings.schema(), plugin.manifest(), id);
}

bool Control::leaves_profile(std::string_view plugin_id, AnvilSetting setting) const {
    const PluginRecord* p = declared(plugin_id);
    if (p == nullptr || p->settings().schema().get(setting) == nullptr) return false;
    const Setting* selector = p->settings().schema().selector();
    if (selector == nullptr || selector->id == setting) return false;
    return p->settings().next_profile().has_value();
}

bool Control::profile(std::string_view plugin_id, AnvilControlProfile& out) const {
    const PluginRecord* p = declared(plugin_id);
    if (p == nullptr) return false;
    const PluginSettings& settings = p->settings();
    const Setting* selector = settings.schema().selector();
    if (selector == nullptr) return false;
    static const std::string kDefault(kProfileDefault);
    const auto& r = settings.profile();
    out = AnvilControlProfile{};
    out.size = sizeof(out);
    out.setting = selector->name.c_str();
    out.resolved = r ? r->resolved.c_str() : kDefault.c_str();
    out.automatic = r ? r->automatic.c_str() : kDefault.c_str();
    out.mod_name = r ? r->mod_name.c_str() : "";
    out.mod_version = r ? r->mod_version.c_str() : "";
    bool custom_set = settings.has_custom_values();
    std::lock_guard lock(mutex_);
    for (const Module& m : p->manifest().modules) {
        const std::string key = p->manifest().id + "." + m.id;
        if (next_.enabled_modules.contains(key) || next_.disabled_modules.contains(key)) custom_set = true;
    }
    out.has_custom_set = custom_set ? 1 : 0;
    return true;
}

AnvilResult Control::profile_to_custom(std::string_view plugin_id, std::string_view by, std::string& error) {
    const PluginRecord* p = declared(plugin_id);
    if (p == nullptr) {
        error = "no such plugin";
        return ANVIL_ERROR_NOT_FOUND;
    }
    std::lock_guard lock(mutex_);
    return to_custom_locked(*p, by, error);
}

AnvilResult Control::to_custom_locked(const PluginRecord& plugin, std::string_view by, std::string& error) {
    const auto on = profile_modules(plugin, true);
    if (!on) return ANVIL_OK;  // Custom already, or no selector
    const Manifest& m = plugin.manifest();
    std::vector<ListEdit> edits;
    for (size_t k = 0; k < m.modules.size() && k < on->size(); ++k) {
        const auto e = module_switch_edits(m.id + "." + m.modules[k].id, (*on)[k], m.modules[k].enabled_by_default);
        edits.insert(edits.end(), e.begin(), e.end());
    }
    const std::filesystem::path file = sources_.anvil_dir / "anvil.toml";
    if (!edits.empty() && !set_listed(file, edits, error)) {
        Log::instance().write(ANVIL_LOG_WARNING, "anvil", "cannot write " + m.id + "'s modules to anvil.toml: " + error);
        return ANVIL_ERROR_INTERNAL;
    }
    for (const ListEdit& e : edits) {
        auto* list = e.key == "enabled_modules" ? &next_.enabled_modules : &next_.disabled_modules;
        if (e.listed) list->insert(e.id);
        else if (const auto it = list->find(e.id); it != list->end()) list->erase(it);
    }
    const PluginSettings::Change change = plugin.settings().to_custom();
    if (!change.error.empty()) {
        error = change.error;
        return ANVIL_ERROR_INTERNAL;
    }
    next_plan_.reset();
    Log::instance().write(ANVIL_LOG_INFO, "anvil",
                          by_line(m.id + " switches to the Custom settings profile from the next start", by));
    return ANVIL_OK;
}

uint32_t Control::mod_plugin_module_count(uint32_t index) const {
    if (index >= mod_plugin_count()) return 0;
    const ModPlugin& p = sources_.mods->plugins[index];
    return p.manifest ? static_cast<uint32_t>(p.manifest->modules.size()) : 0;
}

bool Control::mod_plugin_module(uint32_t index, uint32_t module, AnvilControlModule& out) const {
    if (module >= mod_plugin_module_count(index)) return false;
    fill_declared(sources_.mods->plugins[index].manifest->modules[module],
                  mod_views_[index].module_keys[module].c_str(), out);
    return true;
}

AnvilResult Control::approve_mod_plugin(uint32_t index, std::string_view hash, std::string_view by, std::string& error,
                                        ApprovedBy approver) {
    if (index >= mod_plugin_count()) {
        error = "no such plugin from a mod";
        return ANVIL_ERROR_NOT_FOUND;
    }
    const ModPlugin& p = sources_.mods->plugins[index];
    if (hash != p.hash) {
        error = "the plugin's hash is not the one shown";
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    const bool by_list = approver == ApprovedBy::List;
    if (by_list && !trusted_list()) {
        error = "Approve from the team's list is off";
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    const std::string label = p.id + " from mod '" + p.mod.name + "'";
    std::lock_guard lock(mutex_);
    if (by_list) {
        const auto it = bindings_.find(p.id);
        std::optional<anvil::Binding> binding;
        if (it != bindings_.end()) binding = anvil::Binding{it->second.mod, it->second.hash};
        const ListDeclinedFile& declined = declined_locked();
        const ListSkip skip = declined.error.empty() ? list_eligible(p, binding, declined) : ListSkip::Declined;
        if (skip != ListSkip::None) {
            error = std::string("the team's list may not approve it (") + skip_name(skip) + ")";
            return ANVIL_ERROR_INVALID_ARGUMENT;
        }
    }
    if (!anvil::approve_mod_plugin(sources_.anvil_dir, p, p.hash, running_hash(p.id), error, approver)) {
        Log::instance().write(ANVIL_LOG_WARNING, "anvil",
                              std::string(by_list ? "the team's list cannot approve " : "cannot approve ") + label + ": " + error);
        return ANVIL_ERROR_INTERNAL;
    }
    bindings_[p.id] = {p.mod.descriptor, p.hash, by_list};
    if (!by_list && declined_) std::erase_if(declined_->entries, [&](const ListDeclined& d) {
        return d.id == p.id && d.mod == p.mod.descriptor;
    });
    next_plan_.reset();
    Log::instance().write(ANVIL_LOG_INFO, "anvil",
                          by_line(std::string(by_list ? "the team's list approved " : "") + label + " " +
                                      (p.manifest ? p.manifest->version.to_string() : std::string()) +
                                      (by_list ? "" : " is approved") + " (hash " + short_hash(p.hash) +
                                      "); it loads from the next start",
                                  by));
    return ANVIL_OK;
}

AnvilResult Control::revoke_mod_plugin(uint32_t index, std::string_view by, std::string& error, bool declined) {
    if (index >= mod_plugin_count()) {
        error = "no such plugin from a mod";
        return ANVIL_ERROR_NOT_FOUND;
    }
    const ModPlugin& p = sources_.mods->plugins[index];
    std::lock_guard lock(mutex_);
    const auto it = bindings_.find(p.id);
    if (it == bindings_.end() || it->second.mod != p.mod.descriptor) {
        error = "no approval binds " + p.id + " to mod '" + p.mod.name + "'";
        return ANVIL_ERROR_NOT_FOUND;
    }
    if (!anvil::revoke_mod_plugin(sources_.anvil_dir, p.id, running_hash(p.id), error,
                                  declined ? std::string_view(p.mod.descriptor) : std::string_view())) {
        Log::instance().write(ANVIL_LOG_WARNING, "anvil", "cannot revoke " + p.id + ": " + error);
        return ANVIL_ERROR_INTERNAL;
    }
    bindings_.erase(it);
    if (declined) declined_.reset();  // read again: the file now holds it
    next_plan_.reset();
    Log::instance().write(ANVIL_LOG_INFO, "anvil",
                          by_line("the approval of " + p.id + " from mod '" + p.mod.name +
                                      "' is revoked; it does not load from the next start" +
                                      (declined ? "; the team's list does not approve it from that mod again (list-declined.toml)"
                                                : ""),
                                  by));
    return ANVIL_OK;
}

// ---- the next start (ADR 0014) ---------------------------------------------------

const StartPlan* Control::next_plan() const {
    if (sources_.inventory == nullptr) return nullptr;
    if (!next_plan_) {
        // A normal start with the choices saved now; this start's own
        // conditions (safe mode, a benchmark arm) are not the next one's.
        next_plan_ = std::make_unique<StartPlan>(
            plan_start(*sources_.inventory, read_player_choices(*sources_.inventory), StartConditions{}));
    }
    return next_plan_->enabled ? next_plan_.get() : nullptr;
}

const char* Control::intern(std::string text) const { return strings_.insert(std::move(text)).first->c_str(); }

void Control::fill_next(const PlannedPlugin& p, AnvilControlNextStart& out) const {
    out.loads = p.loads() ? 1 : 0;
    out.why = not_loading_name(p.not_loading);
    out.reason = intern(p.loads() ? std::string() : p.reason);
    out.reason_message = intern(p.loads() ? std::string() : i18n::serialize(p.why.empty() ? i18n::Message(p.reason) : p.why));
    out.needs = intern(p.missing);
    std::string through;
    for (const std::string& id : p.through) through += (through.empty() ? "" : ", ") + id;
    out.through = intern(std::move(through));
}

bool Control::next_start(std::string_view plugin_id, AnvilControlNextStart& out) const {
    std::lock_guard lock(mutex_);
    const StartPlan* plan = next_plan();
    if (plan == nullptr) return false;
    const PlannedPlugin* found = nullptr;
    for (const auto* list : {&plan->load, &plan->skipped}) {
        for (const PlannedPlugin& p : *list) {
            if (p.id != plugin_id) continue;
            if (p.local >= 0) {
                fill_next(p, out);
                return true;
            }
            if (found == nullptr) found = &p;
        }
    }
    if (found == nullptr) return false;
    fill_next(*found, out);
    return true;
}

bool Control::mod_plugin_next_start(uint32_t index, AnvilControlNextStart& out) const {
    std::lock_guard lock(mutex_);
    const StartPlan* plan = next_plan();
    const PlannedPlugin* p = plan != nullptr ? plan->of_mod(index) : nullptr;
    if (p == nullptr) return false;
    fill_next(*p, out);
    return true;
}

// ---- helpers ---------------------------------------------------------------------

std::string setting_text(const Setting& setting, const SettingValue& value) {
    switch (setting.type) {
    case SettingType::Bool: return value.integer != 0 ? "true" : "false";
    case SettingType::Int: return std::to_string(value.integer);
    case SettingType::Float: {
        char text[64];
        const auto [end, ec] = std::to_chars(text, text + sizeof(text), value.real);
        return std::string(text, ec == std::errc() ? end : text);
    }
    case SettingType::Enum:
        return value.integer >= 0 && static_cast<size_t>(value.integer) < setting.options.size()
                   ? setting.options[static_cast<size_t>(value.integer)].name
                   : std::string();
    case SettingType::String: return value.text;
    case SettingType::Key: return key_name(value.integer);
    }
    return {};
}

std::string plugin_set_hash(std::vector<std::string> ids_and_versions) {
    if (ids_and_versions.empty()) return {};
    std::sort(ids_and_versions.begin(), ids_and_versions.end());
    std::string text;
    for (const auto& line : ids_and_versions) text += line + "\n";
    const std::string sha = sha256_bytes(text.data(), text.size());
    if (sha.size() < 16) return {};
    return sha.substr(0, 4) + "-" + sha.substr(4, 4) + "-" + sha.substr(8, 4) + "-" + sha.substr(12, 4);
}

std::string multiplayer_code(std::string_view anvil_version, std::vector<std::string> lines) {
    if (lines.empty()) return {};
    // "anvil" is reserved as a plugin id (design §14.1), so no plugin's line is this one.
    lines.push_back("anvil " + std::string(anvil_version));
    return plugin_set_hash(std::move(lines));
}

}  // namespace anvil
