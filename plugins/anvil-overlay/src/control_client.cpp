#include "control_client.hpp"

#include "panels.hpp"

#include "i18n/message.hpp"

#include <atomic>
#include <cstddef>

namespace overlay {
namespace {

// Some text from the core or a plugin holds Chinese, Japanese or Korean: a
// plugin's translation, and as well a mod's or plugin's name, a warning of
// the start, a crash summary or a log line. Every text the overlay takes from
// anvil.control passes here, so a notice or a warning that names such a mod
// draws it whole, not only a panel or a translation.
std::atomic<bool> g_cjk_text{false};

void note_cjk(std::string_view text) {
    if (!g_cjk_text.load(std::memory_order_relaxed) && has_cjk(text)) g_cjk_text.store(true, std::memory_order_release);
}

void to_string(void* context, const char* text, size_t size) {
    static_cast<std::string*>(context)->assign(text, size);
    if (text != nullptr) note_cjk(std::string_view(text, size));
}

std::string text_or_empty(const char* text) {
    if (text == nullptr) return {};
    note_cjk(text);
    return std::string(text);
}

// The core has the functions of 1.22 (modules, appended to the table).
bool has_modules(const AnvilControlService* service) {
    return service != nullptr && service->size >= offsetof(AnvilControlService, mod_plugin_module) + sizeof(void*);
}

// The core has the functions of 1.20 (appended to the table).
bool has_plugin_text(const AnvilControlService* service) {
    return service != nullptr && service->size >= offsetof(AnvilControlService, mod_plugin_text) + sizeof(void*);
}

// The core gives a plugin's texts in a language the caller names (1.29).
bool has_plugin_text_in(const AnvilControlService* service) {
    return service != nullptr && service->size >= offsetof(AnvilControlService, mod_plugin_text_in) + sizeof(void*);
}

// The language the overlay draws its own words in (its `language` setting,
// else the core's choice, apply_language), which the plugins' texts follow.
const char* overlay_code() { return anvil::i18n::language_code(anvil::i18n::language()); }

const char* noted(const char* english, const char* text) {
    if (text == nullptr) return english;
    note_cjk(text);
    return text;
}

// A module's entry; `text` gives a plugin text in the player's language.
template <typename Text> ModuleRow module_row(const AnvilControlModule& m, Text&& text) {
    ModuleRow row;
    row.key = text_or_empty(m.key);
    row.name = text_or_empty(text(m.name));
    row.description = text_or_empty(text(m.description));
    row.state = text_or_empty(m.state);
    if (m.size > offsetof(AnvilControlModule, group)) row.group = text_or_empty(text(m.group));
    row.gameplay = m.affects_gameplay != 0;
    row.offers_ironman = m.offers_ironman != 0;
    row.offers_multiplayer = m.offers_multiplayer != 0;
    row.on_by_default = m.on_by_default != 0;
    row.enabled = m.enabled != 0;
    row.suspended = m.suspended != 0;
    return row;
}

std::string result_text(AnvilResult result, const AnvilControlResult& out) {
    // A change that took (applied at once, or nothing to apply) but that the
    // player's file does not hold says why: a settings.toml that does not parse
    // is kept as it is (anvil#514), so the change is gone at the next start.
    if (result == ANVIL_OK && out.saved == 0 && out.error[0] != '\0') {
        return std::string(anvil::i18n::tr("The settings were not saved")) + ": " + out.error;
    }
    if (result == ANVIL_OK) return {};
    if (out.error[0] != '\0') return out.error;
    return anvil::i18n::trf("refused ({0})", {std::to_string(static_cast<int>(result))});
}

// The core gives its writes only to the overlay Anvil ships (anvil.control v2).
const char* const kNoWrites = "this overlay is not the one Anvil ships: anvil.control gives it no writes";

}  // namespace

ControlClient::ControlClient(const AnvilControlService* service, AnvilPlugin* self)
    : service_(service), self_(self),
      writes_(service != nullptr && self != nullptr ? service->writes(self) : nullptr) {}

anvil::i18n::Language ControlClient::language() const {
    if (service_ == nullptr || service_->size < offsetof(AnvilControlService, language) + sizeof(void*)) {
        return anvil::i18n::Language::English;
    }
    return anvil::i18n::language_named(service_->language()).value_or(anvil::i18n::Language::English);
}

AnvilControlStatus ControlClient::status() const {
    AnvilControlStatus s{};
    s.size = sizeof(s);
    if (service_ != nullptr) service_->status(&s);
    return s;
}

std::vector<PluginRow> ControlClient::plugins() const {
    std::vector<PluginRow> rows;
    if (service_ == nullptr) return rows;
    for (uint32_t i = 0;; ++i) {
        AnvilControlPlugin p{};
        p.size = sizeof(p);
        if (service_->plugin(i, &p) == 0) break;
        PluginRow row;
        row.id = text_or_empty(p.id);
        row.name = text_or_empty(p.name);
        row.version = text_or_empty(p.version);
        row.state = text_or_empty(p.state);
        row.reason = text_or_empty(p.reason);
        row.issues = text_or_empty(p.issues);
        row.early = p.early != 0;
        row.gameplay = p.affects_gameplay != 0;
        row.suspended = p.suspended != 0;
        row.disabled = p.disabled != 0;
        row.disabled_next = p.disabled_next_start != 0;
        row.settings = p.settings;
        if (p.size > offsetof(AnvilControlPlugin, awaiting_approval)) {
            row.mod = text_or_empty(p.mod);
            row.awaiting_approval = p.awaiting_approval != 0;
        }
        if (p.size > offsetof(AnvilControlPlugin, reason_message)) row.why = anvil::i18n::parse(text_or_empty(p.reason_message));
        if (p.size > offsetof(AnvilControlPlugin, offers_multiplayer)) {
            row.offers_ironman = p.offers_ironman != 0;
            row.offers_multiplayer = p.offers_multiplayer != 0;
        }
        if (p.size > offsetof(AnvilControlPlugin, repository)) row.repository = text_or_empty(p.repository);
        if (p.size > offsetof(AnvilControlPlugin, authors)) {
            row.description = text_or_empty(plugin_text(row.id, p.description));
            row.authors = text_or_empty(p.authors);
        }
        if (p.size > offsetof(AnvilControlPlugin, folder)) row.folder = text_or_empty(p.folder);
        if (has_modules(service_)) {
            const uint32_t count = service_->module_count(row.id.c_str());
            for (uint32_t k = 0; k < count; ++k) {
                AnvilControlModule m{};
                m.size = sizeof(m);
                if (service_->module(row.id.c_str(), k, &m) == 0) break;
                row.modules.push_back(module_row(m, [&](const char* english) { return plugin_text(row.id, english); }));
            }
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

std::vector<std::string> ControlClient::warnings() const {
    std::vector<std::string> lines;
    if (service_ == nullptr) return lines;
    for (uint32_t i = 0;; ++i) {
        std::string line;
        if (service_->warning(i, to_string, &line) == 0) break;
        lines.push_back(std::move(line));
    }
    return lines;
}

std::optional<CrashInfo> ControlClient::previous_crash() const {
    if (service_ == nullptr) return std::nullopt;
    AnvilControlCrash c{};
    c.size = sizeof(c);
    if (service_->previous_crash(&c) == 0) return std::nullopt;
    CrashInfo info;
    info.name = text_or_empty(c.name);
    info.level = text_or_empty(c.level);
    info.summary = text_or_empty(c.summary);
    info.issues = text_or_empty(c.issues);
    info.report = text_or_empty(c.report);
    info.plugins = split_list(text_or_empty(c.plugins));
    if (c.path != nullptr) info.path = c.path;
    info.before_game_ready = c.before_game_ready != 0;
    info.is_new = c.is_new != 0;
    info.of_failed_starts = c.size >= offsetof(AnvilControlCrash, of_failed_starts) + sizeof(c.of_failed_starts) &&
                            c.of_failed_starts != 0;
    return info;
}

std::string ControlClient::log_tail(uint32_t max_lines) const {
    std::string text;
    if (service_ != nullptr) service_->log_tail(max_lines, to_string, &text);
    return text;
}

uint32_t ControlClient::setting_count(const std::string& plugin) const {
    return service_ != nullptr ? service_->setting_count(plugin.c_str()) : 0;
}

std::optional<AnvilControlSetting> ControlClient::setting_info(const std::string& plugin, AnvilSetting setting) const {
    AnvilControlSetting info{};
    info.size = sizeof(info);
    if (service_ == nullptr || service_->setting_info(plugin.c_str(), setting, &info) == 0) return std::nullopt;
    info.label = plugin_text(plugin, info.label);
    info.description = plugin_text(plugin, info.description);
    info.group = plugin_text(plugin, info.group);
    return info;
}

const char* ControlClient::plugin_text(const std::string& plugin, const char* english) const {
    if (english == nullptr || english[0] == '\0' || !has_plugin_text(service_)) return english;
    if (has_plugin_text_in(service_)) return noted(english, service_->plugin_text_in(plugin.c_str(), english, overlay_code()));
    return noted(english, service_->plugin_text(plugin.c_str(), english));
}

const char* ControlClient::mod_plugin_text(uint32_t index, const char* english) const {
    if (english == nullptr || english[0] == '\0' || !has_plugin_text(service_)) return english;
    if (has_plugin_text_in(service_)) return noted(english, service_->mod_plugin_text_in(index, english, overlay_code()));
    return noted(english, service_->mod_plugin_text(index, english));
}

void ControlClient::read_texts(anvil::i18n::Language language) const {
    // Any text of any plugin: the core reads every file of a language at the first one.
    if (has_plugin_text_in(service_)) service_->plugin_text_in("anvil-overlay", "", anvil::i18n::language_code(language));
}

bool ControlClient::cjk_text() { return g_cjk_text.load(std::memory_order_acquire); }

void ControlClient::forget_cjk_text() { g_cjk_text.store(false, std::memory_order_release); }

std::vector<std::pair<std::string, std::string>> ControlClient::setting_options(const std::string& plugin,
                                                                                AnvilSetting setting) const {
    std::vector<std::pair<std::string, std::string>> options;
    if (service_ == nullptr) return options;
    for (uint32_t i = 0;; ++i) {
        const char* name = nullptr;
        const char* label = nullptr;
        if (service_->setting_option(plugin.c_str(), setting, i, &name, &label) == 0) break;
        options.emplace_back(text_or_empty(name), text_or_empty(plugin_text(plugin, label)));
    }
    return options;
}

std::string ControlClient::setting_value(const std::string& plugin, AnvilSetting setting, uint32_t which) const {
    std::string text;
    if (service_ != nullptr) service_->setting_value(plugin.c_str(), setting, which, to_string, &text);
    return text;
}

std::vector<std::string> ControlClient::setting_warnings(const std::string& plugin) const {
    std::vector<std::string> lines;
    if (service_ == nullptr) return lines;
    for (uint32_t i = 0;; ++i) {
        std::string line;
        if (service_->setting_warning(plugin.c_str(), i, to_string, &line) == 0) break;
        lines.push_back(std::move(line));
    }
    return lines;
}

std::string ControlClient::set(const std::string& plugin, AnvilSetting setting, const AnvilControlValue& value) const {
    if (service_ == nullptr) return "no anvil.control";
    if (writes_ == nullptr) return kNoWrites;
    AnvilControlResult out{};
    out.size = sizeof(out);
    return result_text(writes_->setting_set(self_, plugin.c_str(), setting, &value, &out), out);
}

std::string ControlClient::set_text(const std::string& plugin, AnvilSetting setting, const std::string& text) const {
    if (service_ == nullptr) return "no anvil.control";
    if (writes_ == nullptr) return kNoWrites;
    AnvilControlResult out{};
    out.size = sizeof(out);
    return result_text(writes_->setting_set_text(self_, plugin.c_str(), setting, text.c_str(), &out), out);
}

std::string ControlClient::reset(const std::string& plugin, AnvilSetting setting) const {
    if (service_ == nullptr) return "no anvil.control";
    if (writes_ == nullptr) return kNoWrites;
    AnvilControlResult out{};
    out.size = sizeof(out);
    return result_text(writes_->setting_reset(self_, plugin.c_str(), setting, &out), out);
}

std::string ControlClient::disable_next_start(const std::string& plugin) const {
    if (service_ == nullptr) return "no anvil.control";
    if (writes_ == nullptr) return kNoWrites;
    AnvilControlResult out{};
    out.size = sizeof(out);
    return result_text(writes_->disable_next_start(self_, plugin.c_str(), &out), out);
}

namespace {
// The core has the functions of 1.3 (appended to the table).
bool has_mod_plugins(const AnvilControlService* service) {
    return service != nullptr && service->size >= offsetof(AnvilControlService, mod_plugin) + sizeof(void*);
}
}  // namespace

std::vector<ModRow> ControlClient::mod_plugins() const {
    std::vector<ModRow> rows;
    if (!has_mod_plugins(service_)) return rows;
    const uint32_t count = service_->mod_plugin_count();
    for (uint32_t i = 0; i < count; ++i) {
        AnvilControlModPlugin m{};
        m.size = sizeof(m);
        if (service_->mod_plugin(i, &m) == 0) break;
        ModRow row;
        row.index = i;
        row.id = text_or_empty(m.id);
        row.name = text_or_empty(m.name);
        row.version = text_or_empty(m.version);
        row.authors = text_or_empty(m.authors);
        row.description = text_or_empty(mod_plugin_text(i, m.description));
        row.repository = text_or_empty(m.repository);
        row.issues = text_or_empty(m.issues);
        row.mod = text_or_empty(m.mod);
        row.workshop_id = text_or_empty(m.workshop_id);
        row.state = text_or_empty(m.state);
        row.reason = text_or_empty(m.reason);
        row.hash = text_or_empty(m.hash);
        row.others = text_or_empty(m.others);
        row.approved_version = text_or_empty(m.approved_version);
        row.approved_hash = text_or_empty(m.approved_hash);
        row.approved_date = text_or_empty(m.approved_date);
        row.gameplay = m.affects_gameplay != 0;
        row.symbols = m.symbols;
        row.loaded = m.loaded != 0;
        row.can_approve = m.can_approve != 0;
        row.can_revoke = m.can_revoke != 0;
        row.approved_next = m.approved_next_start != 0;
        row.revoked_next = m.revoked_next_start != 0;
        if (m.size > offsetof(AnvilControlModPlugin, reason_message)) row.why = anvil::i18n::parse(text_or_empty(m.reason_message));
        if (m.size > offsetof(AnvilControlModPlugin, approved_by)) {
            row.approved_by = text_or_empty(m.approved_by);
            row.list_approved_next = m.list_approved_next_start != 0;
            row.list_may_approve = m.list_may_approve != 0;
            row.list_declined = m.list_declined != 0;
        }
        if (has_modules(service_)) {
            const uint32_t modules = service_->mod_plugin_module_count(i);
            for (uint32_t k = 0; k < modules; ++k) {
                AnvilControlModule mod{};
                mod.size = sizeof(mod);
                if (service_->mod_plugin_module(i, k, &mod) == 0) break;
                row.modules.push_back(module_row(mod, [&](const char* english) { return mod_plugin_text(i, english); }));
            }
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

std::string ControlClient::approve_mod_plugin(const ModRow& plugin) const {
    if (!has_mod_plugins(service_)) return anvil::i18n::tr("this Anvil has no plugins from mods");
    if (writes_ == nullptr) return kNoWrites;
    AnvilControlResult out{};
    out.size = sizeof(out);
    return result_text(writes_->approve_mod_plugin(self_, plugin.index, plugin.hash.c_str(), &out), out);
}

std::string ControlClient::revoke_mod_plugin(const ModRow& plugin) const {
    if (!has_mod_plugins(service_)) return anvil::i18n::tr("this Anvil has no plugins from mods");
    if (writes_ == nullptr) return kNoWrites;
    AnvilControlResult out{};
    out.size = sizeof(out);
    return result_text(writes_->revoke_mod_plugin(self_, plugin.index, &out), out);
}

std::optional<uint64_t> ControlClient::generation() const {
    if (service_ == nullptr || service_->size < offsetof(AnvilControlService, generation) + sizeof(void*)) return std::nullopt;
    return service_->generation();
}

bool ControlClient::has_switches() const {
    return service_ != nullptr && service_->size >= offsetof(AnvilControlService, requirement) + sizeof(void*);
}

std::optional<SwitchRow> ControlClient::switch_state(const std::string& key, uint32_t which) const {
    if (!has_switches()) return std::nullopt;
    AnvilControlSwitch s{};
    s.size = sizeof(s);
    if (service_->switch_state(key.c_str(), which, &s) == 0) return std::nullopt;
    SwitchRow row{s.this_start != 0, s.next_start != 0, s.can_set != 0, text_or_empty(s.refusal), std::nullopt, false};
    if (s.size > offsetof(AnvilControlSwitch, underneath)) {
        row.from = s.from;
        row.underneath = s.underneath != 0;
    }
    return row;
}

std::string ControlClient::switch_set(const std::string& key, uint32_t which, bool on) const {
    if (!has_switches()) return anvil::i18n::tr("this Anvil cannot change switches in the game");
    if (writes_ == nullptr) return kNoWrites;
    AnvilControlResult out{};
    out.size = sizeof(out);
    return result_text(writes_->switch_set(self_, key.c_str(), which, on ? 1 : 0, nullptr, &out), out);
}

std::vector<Requirement> ControlClient::requirements(const std::string& plugin) const {
    std::vector<Requirement> rows;
    if (!has_switches()) return rows;
    for (uint32_t i = 0;; ++i) {
        AnvilControlRequirement r{};
        r.size = sizeof(r);
        if (service_->requirement(plugin.c_str(), i, &r) == 0) break;
        rows.push_back({text_or_empty(r.id), text_or_empty(r.version), r.optional != 0, r.implied != 0});
    }
    return rows;
}

namespace {
NextStartRow next_start_row(const AnvilControlNextStart& n) {
    NextStartRow row;
    row.loads = n.loads != 0;
    row.why = text_or_empty(n.why);
    row.reason = text_or_empty(n.reason);
    row.why_message = anvil::i18n::parse(text_or_empty(n.reason_message));
    row.needs = text_or_empty(n.needs);
    row.through = split_list(text_or_empty(n.through));
    row.hold_why = text_or_empty(n.hold_why);
    row.hold_since = text_or_empty(n.hold_since);
    row.hold_overruled = text_or_empty(n.hold_overruled);
    return row;
}
}  // namespace

bool ControlClient::has_next_start() const {
    return service_ != nullptr && service_->size >= offsetof(AnvilControlService, mod_plugin_next_start) + sizeof(void*);
}

std::optional<NextStartRow> ControlClient::next_start(const std::string& plugin) const {
    if (!has_next_start()) return std::nullopt;
    AnvilControlNextStart n{};
    n.size = sizeof(n);
    if (service_->next_start(plugin.c_str(), &n) == 0) return std::nullopt;
    return next_start_row(n);
}

std::optional<NextStartRow> ControlClient::mod_plugin_next_start(uint32_t index) const {
    if (!has_next_start()) return std::nullopt;
    AnvilControlNextStart n{};
    n.size = sizeof(n);
    if (service_->mod_plugin_next_start(index, &n) == 0) return std::nullopt;
    return next_start_row(n);
}

bool ControlClient::has_profiles() const {
    return service_ != nullptr && service_->size >= offsetof(AnvilControlService, profile) + sizeof(void*);
}

std::optional<ProfileRow> ControlClient::profile(const std::string& plugin) const {
    if (!has_profiles()) return std::nullopt;
    AnvilControlProfile p{};
    p.size = sizeof(p);
    if (service_->profile(plugin.c_str(), &p) == 0) return std::nullopt;
    ProfileRow row;
    row.setting = p.setting != nullptr ? p.setting : "";
    row.resolved = p.resolved != nullptr ? p.resolved : "";
    row.automatic = p.automatic != nullptr ? p.automatic : "";
    row.mod_name = p.mod_name != nullptr ? p.mod_name : "";
    row.mod_version = p.mod_version != nullptr ? p.mod_version : "";
    row.has_custom_set = p.has_custom_set != 0;
    if (p.size > offsetof(AnvilControlProfile, base_at_start)) {
        row.layers = true;
        row.base = text_or_empty(p.base);
        row.base_at_start = text_or_empty(p.base_at_start);
        row.underneath = text_or_empty(p.underneath);
        row.own = p.own;
        row.differs = p.differs;
    }
    return row;
}

bool ControlClient::has_list_calls() const {
    return service_ != nullptr && service_->size >= offsetof(AnvilControlService, plugin_hash) + sizeof(void*);
}

std::string ControlClient::plugin_hash(const std::string& plugin) const {
    std::string hash;
    if (has_list_calls()) service_->plugin_hash(plugin.c_str(), to_string, &hash);
    return hash;
}

std::string ControlClient::keep_withdrawn(const std::string& hash) const {
    if (!has_list_calls()) return "this Anvil cannot record a kept version";
    if (writes_ == nullptr) return kNoWrites;
    AnvilControlResult out{};
    out.size = sizeof(out);
    return result_text(writes_->keep_withdrawn(self_, hash.c_str(), &out), out);
}

bool ControlClient::has_opt_in_calls() const {
    return service_ != nullptr && service_->size >= offsetof(AnvilControlService, trusted_list) + sizeof(void*);
}

bool ControlClient::trusted_list() const { return has_opt_in_calls() && service_->trusted_list() != 0; }

std::string ControlClient::set_trusted_list(bool on) const {
    if (!has_opt_in_calls()) return "this Anvil cannot approve from the team's list";
    if (writes_ == nullptr) return kNoWrites;
    AnvilControlResult out{};
    out.size = sizeof(out);
    return result_text(writes_->set_trusted_list(self_, on ? 1 : 0, &out), out);
}

std::string ControlClient::approve_mod_plugin_by_list(const ModRow& plugin) const {
    if (!has_opt_in_calls()) return "this Anvil cannot approve from the team's list";
    if (writes_ == nullptr) return kNoWrites;
    AnvilControlResult out{};
    out.size = sizeof(out);
    return result_text(writes_->approve_mod_plugin_by_list(self_, plugin.index, plugin.hash.c_str(), &out), out);
}

std::string ControlClient::record_catalog_seen(const std::string& file, int64_t sequence) const {
    if (writes_ == nullptr) return kNoWrites;
    if (writes_->size < offsetof(AnvilControlWrites, record_catalog_seen) + sizeof(void*)) {
        return "this Anvil cannot record a catalog sequence";
    }
    AnvilControlResult out{};
    out.size = sizeof(out);
    return result_text(writes_->record_catalog_seen(self_, file.c_str(), sequence, &out), out);
}

std::string ControlClient::update_holds(const std::vector<anvil::trusted::HashMark>& marks, bool& changed) const {
    changed = false;
    if (writes_ == nullptr) return kNoWrites;
    if (writes_->size < offsetof(AnvilControlWrites, update_holds) + sizeof(void*)) return "this Anvil cannot write holds";
    std::vector<AnvilControlHoldMark> entries;
    entries.reserve(marks.size());
    for (const anvil::trusted::HashMark& m : marks) {
        AnvilControlHoldMark e{};
        e.size = sizeof(e);
        e.hash = m.hash.c_str();
        e.why = m.harmful ? anvil::trusted::why_name(m.harmful->why) : "";
        e.id = m.harmful ? m.harmful->id.c_str() : "";
        e.version = m.harmful ? m.harmful->version.c_str() : "";
        e.date = m.harmful ? m.harmful->date.c_str() : "";
        e.reason = m.harmful ? m.harmful->reason.c_str() : "";
        e.cleared_date = m.cleared ? m.cleared->date.c_str() : "";
        e.cleared_reason = m.cleared ? m.cleared->reason.c_str() : "";
        entries.push_back(e);
    }
    AnvilControlResult out{};
    out.size = sizeof(out);
    const std::string error =
        result_text(writes_->update_holds(self_, entries.data(), static_cast<uint32_t>(entries.size()), &out), out);
    changed = error.empty() && out.saved != 0;
    return error;
}

std::string ControlClient::revoke_mod_plugin_declined(const ModRow& plugin) const {
    if (!has_opt_in_calls()) return revoke_mod_plugin(plugin);
    if (writes_ == nullptr) return kNoWrites;
    AnvilControlResult out{};
    out.size = sizeof(out);
    return result_text(writes_->revoke_mod_plugin_declined(self_, plugin.index, &out), out);
}

std::vector<std::string> split_list(const std::string& text) {
    std::vector<std::string> items;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find(',', at);
        if (end == std::string::npos) end = text.size();
        std::string item = text.substr(at, end - at);
        while (!item.empty() && item.front() == ' ') item.erase(item.begin());
        while (!item.empty() && item.back() == ' ') item.pop_back();
        if (!item.empty()) items.push_back(std::move(item));
        at = end + 1;
    }
    return items;
}

}  // namespace overlay
