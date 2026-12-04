#include "plugins_snapshot.hpp"

#include "core/profiles.hpp"
#include "core/withdrawn_kept.hpp"

#include "i18n/message.hpp"
#include "i18n/translate.hpp"
#include "ui/list_origin.hpp"
#include "ui/plugin_facts.hpp"

#include <algorithm>

namespace anvil::manager {
namespace fs = std::filesystem;
namespace mui = anvil::ui;

namespace {

bool listed(const std::vector<std::string>& list, const std::string& id) {
    return std::find(list.begin(), list.end(), id) != list.end();
}

fs::path widen(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

// The plugins [[dependencies]] names: the plan's manifest has the dependency
// on anvil-game that affects_gameplay implies.
std::vector<mui::RequiredFacts> required(const Manifest& m) {
    std::vector<mui::RequiredFacts> out;
    for (const Dependency& d : m.dependencies) out.push_back({d.id, d.optional});
    return out;
}

// The plan's verdict on a plugin (ADR 0014), as the model takes it.
mui::LoadState verdict(const PlannedPlugin& p) {
    return mui::load_state(p.loads(), not_loading_name(p.not_loading), p.missing, p.through,
                           p.why.empty() ? i18n::Message(p.reason) : p.why);
}

// A hold in trust.toml on the copy the plan loads (ADR 0016 A2), as the model takes it.
std::optional<mui::HoldSnap> hold_of(const PlannedPlugin* p) {
    if (p == nullptr || !p->hold) return std::nullopt;
    return mui::HoldSnap{p->hold->hash, p->hold->why, p->hold->since, p->hold->overruled};
}

// What plugin.toml and anvil.toml say of a plugin. Each module's switch is the
// plan's, which is anvil.toml's or the settings profile's (ADR 0015); an entry
// the plan does not have (a shadowed one) shows anvil.toml's.
void fill_from_manifest(mui::PluginFacts& p, PluginSource& source, const Manifest& m, const PlannedPlugin* planned,
                        const AnvilSettings& toml, const PluginText& text) {
    const auto told = [&](const std::string& english) { return english.empty() ? std::string() : text(m.folder, english); };
    p.id = m.id;
    p.name = m.name;  // a plugin's name is not translated (design §5.4)
    p.version = m.version.to_string();
    p.description = told(m.description);
    p.changes_game = m.affects_gameplay;
    p.offers = {m.allow_ironman == Allow::OptIn, m.allow_multiplayer == Allow::OptIn};
    p.saved = {!listed(toml.disabled_plugins, m.id), listed(toml.allow_ironman, m.id), listed(toml.allow_multiplayer, m.id)};
    p.in_effect = p.saved;
    p.required = required(m);
    const bool planned_modules = planned != nullptr && planned->modules_on.size() == m.modules.size();
    for (size_t k = 0; k < m.modules.size(); ++k) {
        const Module& mod = m.modules[k];
        const std::string key = module_key(m, mod);
        const bool on = planned_modules ? planned->modules_on[k] : module_enabled(toml, key, mod.enabled_by_default);
        mui::ModuleFacts f;
        f.id = mod.id;
        f.name = told(mod.name);
        f.description = told(mod.description);
        f.group = told(mod.group);
        f.changes_game = mod.affects_gameplay;
        f.default_on = mod.enabled_by_default;
        f.offers = {mod.allow_ironman == Allow::OptIn, mod.allow_multiplayer == Allow::OptIn};
        f.saved = {on, listed(toml.allow_ironman, key), listed(toml.allow_multiplayer, key)};
        f.in_effect = f.saved;
        p.modules.push_back(std::move(f));
    }
    source.manifest = m;
    source.player_file = fs::path("anvil") / "data" / widen(m.id) / "settings.toml";
}

// The plugin's settings as the next start reads them (ADR 0015: the profile's
// values unless the selector is Custom), and its profile selector.
void fill_settings(mui::PluginFacts& p, PluginSource& source, const fs::path& game_dir, const PlannedPlugin* planned,
                   const AnvilSettings& toml, const PluginText& text) {
    const Manifest& m = *source.manifest;
    const auto told = [&](const std::string& english) { return english.empty() ? std::string() : text(m.folder, english); };
    source.player_file = game_dir / source.player_file;
    if (m.settings.empty()) return;
    const SettingsFileResult schema = load_settings(m.folder / widen(m.settings));
    if (!schema.file) {
        source.settings_error = schema.error;
        return;
    }
    source.schema = *schema.file;
    PlayerSettings player = load_player_settings(*source.schema, source.player_file);
    source.settings_warnings = std::move(player.warnings);
    source.player_text = std::move(player.file_text);
    for (const Setting& setting : source.schema->settings) {
        source.values.push_back(player.values[setting.id].value_or(setting.default_value));
    }
    // What Automatic gives for the mod set is the plan's answer.
    const Setting* selector = source.schema->selector();
    const ProfileResolution* resolution = planned != nullptr && planned->profile ? &*planned->profile : nullptr;
    if (selector != nullptr) source.automatic = resolution != nullptr ? resolution->automatic : std::string(kProfileDefault);
    const std::vector<SettingValue> next = next_values(source);
    for (const Setting& setting : source.schema->settings) {
        mui::SettingFacts s;
        s.name = setting.name;
        s.label = told(setting.label);
        s.description = told(setting.description);
        s.group = told(setting.group);
        s.module = setting.module;
        s.advanced = setting.advanced;
        s.counts = setting_counts(setting, m);
        s.restart = setting.restart;
        s.default_value = value_text(setting, setting.default_value);
        s.saved = value_text(setting, next[setting.id]);
        s.in_effect = s.saved;
        p.settings.push_back(std::move(s));
    }
    if (selector == nullptr) return;
    mui::ProfileFacts f;
    f.setting = selector->name;
    f.automatic = source.automatic;
    if (const Profile* automatic = source.schema->find_profile(source.automatic)) f.automatic_label = told(automatic->label);
    if (resolution != nullptr) {
        f.mod_name = resolution->mod_name;
        f.mod_version = resolution->mod_version;
    }
    // The custom set: a value of the player's file or a module switch of anvil.toml, as the core counts it.
    for (const Setting& s : source.schema->settings) {
        if (!s.profile_selector && source.values[s.id] != s.default_value) f.has_custom_set = true;
    }
    for (const Module& mod : m.modules) {
        const std::string key = module_key(m, mod);
        if (listed(toml.enabled_modules, key) || listed(toml.disabled_modules, key)) f.has_custom_set = true;
    }
    p.profile = std::move(f);
}

}  // namespace

std::vector<SettingValue> next_values(const PluginSource& source) {
    if (!source.schema) return source.values;
    return next_start_values(*source.schema, source.values, source.automatic);
}

void to_custom(PluginSource& source) {
    if (!source.schema || source.schema->selector() == nullptr) return;
    source.values = custom_from_profile(*source.schema, source.values, source.automatic);
}

std::string value_text(const Setting& setting, const SettingValue& value) { return setting_toml(setting, value); }

PluginsSnapshot build_plugins_snapshot(const fs::path& game_dir, const cli::GameReport& report,
                                       const std::vector<std::string>& standard_plugins, const PluginText& text) {
    PluginsSnapshot out;
    // anvil.toml as the next start applies it: after the retired settings
    // move (ADR 0013, point 4), so a module a retired value turns off shows
    // off before that start, as it will be.
    const AnvilSettings& toml = report.plan.lists;
    // What the team's list says of each folder hash (ADR 0016): the report read
    // it from the freshest copy of this run; the versions kept are the player's.
    const mui::KeptHashes kept = read_withdrawn_kept(game_dir / "anvil");
    // The facts become the model's entry by the builder the overlay uses too (ui/plugin_facts.hpp).
    const auto add = [&out](mui::PluginFacts facts, PluginSource source) {
        out.model.plugins.push_back(mui::plugin_snap(std::move(facts)));
        out.sources.push_back(std::move(source));
    };
    for (const cli::GamePlugin& plugin : report.plugins) {
        mui::PluginFacts p;
        PluginSource source;
        source.folder = plugin.folder;
        const PlannedPlugin* planned = cli::planned(report, plugin);
        if (planned != nullptr && planned->manifest) {
            fill_from_manifest(p, source, *planned->manifest, planned, toml, text);
            source.standard = listed(standard_plugins, planned->id);
            p.origin = source.standard ? mui::Origin::WithAnvil : mui::Origin::Own;
            fill_settings(p, source, game_dir, planned, toml, text);
            p.source = mui::origin_of(plugin.list, plugin.hash, kept);
            p.source.standard = source.standard;
        } else {
            // A folder whose plugin.toml cannot be read: an entry that cannot load.
            p.id = plugin.folder;
            p.saved.on = !listed(toml.disabled_plugins, plugin.folder);
            p.in_effect = p.saved;
        }
        if (planned != nullptr) p.next = verdict(*planned);
        p.hold = hold_of(planned);
        add(std::move(p), std::move(source));
    }
    for (const cli::GameModPlugin& mod : report.mod_plugins) {
        mui::PluginFacts p;
        PluginSource source;
        source.mod = &mod;
        const PlannedPlugin* planned = cli::planned(report, mod);
        std::optional<Manifest> manifest = planned != nullptr && planned->manifest ? planned->manifest : std::nullopt;
        if (!manifest) manifest = mod.report.manifest ? mod.report.manifest : mod.offered().manifest;
        // Its texts and settings.toml from the folder that is there: the copy
        // the next start makes does not exist yet.
        if (manifest && mod.report.manifest) manifest->folder = mod.report.manifest->folder;
        if (manifest) {
            fill_from_manifest(p, source, *manifest, planned, toml, text);
            fill_settings(p, source, game_dir, planned, toml, text);
        } else {
            p.id = mod.id;
            p.saved.on = !listed(toml.disabled_plugins, mod.id);
            p.in_effect = p.saved;
        }
        p.origin = mui::Origin::FromMod;
        // The files in the mod, and what trust.toml approves for it now.
        mui::ModFacts approval;
        approval.state = mui::mod_state_named(state_name(mod.state));
        approval.version = mod.version;
        approval.approved_version = mod.approved_version;
        approval.approval = !mod.approved_hash.empty();
        approval.approval_by_list = mod.approved_by == "list";
        p.source = mui::origin_of(mod.list, mod.hash, kept);
        if (mod.state == ModPluginState::UpdatePending && mod.approved_list) {
            approval.approved_source = mui::origin_of(*mod.approved_list, mod.approved_hash, kept);
        }
        p.mod = std::move(approval);
        // Without a verdict it is shadowed: a local plugin with its id loads instead.
        p.next = planned != nullptr ? verdict(*planned)
                                    : mui::cannot_load(mui::reason_text(mod.why.empty() ? i18n::Message(mod.reason) : mod.why));
        p.hold = hold_of(planned);
        add(std::move(p), std::move(source));
    }
    return out;
}

void apply_last_start(PluginsSnapshot& snapshot, const LastStart& last) {
    AnvilSettings lists;
    lists.disabled_plugins = last.disabled_plugins;
    lists.allow_ironman = last.allow_ironman;
    lists.allow_multiplayer = last.allow_multiplayer;
    lists.enabled_modules = last.enabled_modules;
    lists.disabled_modules = last.disabled_modules;
    for (size_t i = 0; i < snapshot.model.plugins.size(); ++i) {
        mui::PluginSnap& p = snapshot.model.plugins[i];
        p.in_effect = {!listed(lists.disabled_plugins, p.id), listed(lists.allow_ironman, p.id), listed(lists.allow_multiplayer, p.id)};
        if (p.origin == mui::Origin::FromMod) {
            // An approval is the entry's own: two mods with one id are told apart by their descriptor.
            const cli::GameModPlugin* mod = i < snapshot.sources.size() ? snapshot.sources[i].mod : nullptr;
            p.approved_in_effect = std::any_of(last.approvals.begin(), last.approvals.end(), [&](const LastStart::Approval& a) {
                return a.id == p.id && (mod == nullptr || a.mod == mod->descriptor);
            });
        }
        for (mui::ModuleSnap& m : p.modules) {
            const std::string key = p.id + "." + m.id;
            m.in_effect = {module_enabled(lists, key, m.default_on), listed(lists.allow_ironman, key), listed(lists.allow_multiplayer, key)};
        }
        // ADR 0015: under a profile the last start's modules were the profile's.
        const auto profile = last.profiles.find(p.id);
        const PluginSource* source = i < snapshot.sources.size() ? &snapshot.sources[i] : nullptr;
        if (profile != last.profiles.end() && profile->second.resolved != kProfileCustom && source != nullptr &&
            source->schema && source->manifest) {
            const std::vector<bool> on = profile_modules_on(*source->schema, *source->manifest, profile->second.resolved);
            for (size_t k = 0; k < p.modules.size() && k < on.size(); ++k) p.modules[k].in_effect.on = on[k];
        }
        // The record has the values of each plugin that resolved; one that did not keeps its own.
        const auto values = last.settings.find(p.id);
        for (mui::SettingSnap& s : p.settings) {
            if (values == last.settings.end()) {
                s.in_effect = s.saved;
                continue;
            }
            const auto value = values->second.find(s.name);
            s.in_effect = value != values->second.end() ? value->second : s.saved;
        }
    }
}

bool apply_setting_edit(PluginSource& source, const mui::Edit& edit, std::string& error) {
    if (!source.schema) {
        error = i18n::tr("the plugin has no settings");
        return false;
    }
    if (edit.kind == mui::Edit::Kind::ToCustom) {
        to_custom(source);
        return true;
    }
    for (const Setting& setting : source.schema->settings) {
        if (setting.name != edit.setting) continue;
        // ADR 0015, point 11: an option changed under a profile switches to
        // Custom from the profile's values first, as the core does.
        if (const Setting* selector = source.schema->selector(); selector != nullptr && !setting.profile_selector) to_custom(source);
        SettingValue& value = source.values[setting.id];
        if (value_text(setting, setting.default_value) == edit.value) {
            value = setting.default_value;
            return true;
        }
        if (value_text(setting, value) == edit.value) return true;
        // Any other value (Undo sends the last start's) is read as the player's file would hold it.
        PlayerSettings parsed = parse_player_settings(*source.schema, toml_string(setting.name) + " = " + edit.value + "\n");
        if (parsed.values[setting.id]) {
            value = *parsed.values[setting.id];
            return true;
        }
        error = i18n::trf("unknown value {0} for {1}", {edit.value, setting.name});
        return false;
    }
    error = i18n::trf("no setting {0}", {edit.setting});
    return false;
}

void reread_player_settings(PluginSource& source, mui::PluginSnap& plugin) {
    if (!source.schema) return;
    PlayerSettings player = load_player_settings(*source.schema, source.player_file);
    source.settings_warnings = std::move(player.warnings);
    source.player_text = std::move(player.file_text);
    for (const Setting& setting : source.schema->settings) {
        source.values[setting.id] = player.values[setting.id].value_or(setting.default_value);
        plugin.settings[setting.id].saved = value_text(setting, source.values[setting.id]);
    }
}

}  // namespace anvil::manager
