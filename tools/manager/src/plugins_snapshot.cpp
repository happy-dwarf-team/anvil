#include "plugins_snapshot.hpp"

#include "core/profiles.hpp"
#include "core/withdrawn_kept.hpp"

#include "i18n/message.hpp"
#include "i18n/translate.hpp"
#include "ui/list_origin.hpp"

#include <algorithm>

namespace anvil::manager {
namespace fs = std::filesystem;
namespace mui = anvil::ui;

namespace {

bool listed(const std::vector<std::string>& list, const std::string& id) {
    return std::find(list.begin(), list.end(), id) != list.end();
}

fs::path widen(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

// The required plugins, for turn_on_chain and needed_by: the plan's manifest
// has the dependency on anvil-game that affects_gameplay implies.
std::vector<std::string> required(const Manifest& m) {
    std::vector<std::string> ids;
    for (const Dependency& d : m.dependencies) {
        if (!d.optional) ids.push_back(d.id);
    }
    return ids;
}

// A reason for the player: from a mod, the card already names the mod.
i18n::Message own_reason(const i18n::Message& why) {
    return why.code == "from_mod" && why.args.size() == 3 ? why.args[2] : why;
}

// The plan's verdict on a plugin (ADR 0014), as the model takes it.
mui::LoadState verdict(const PlannedPlugin& p) {
    mui::LoadState s;
    s.loads = p.loads();
    switch (p.not_loading) {
    case NotLoading::None: s.why = mui::LoadState::Why::None; break;
    case NotLoading::Off: s.why = mui::LoadState::Why::Off; break;
    case NotLoading::NeedsPlugin: s.why = mui::LoadState::Why::NeedsPlugin; break;
    case NotLoading::NotInstalled: s.why = mui::LoadState::Why::NotInstalled; break;
    case NotLoading::WaitsForApproval: s.why = mui::LoadState::Why::WaitsForApproval; break;
    case NotLoading::CannotLoad: s.why = mui::LoadState::Why::CannotLoad; break;
    }
    s.missing = p.missing;
    s.through = p.through;
    if (s.why == mui::LoadState::Why::CannotLoad) s.reason = i18n::text(own_reason(p.why.empty() ? i18n::Message(p.reason) : p.why));
    return s;
}

void fill_from_manifest(mui::PluginSnap& p, PluginSource& source, const Manifest& m, const AnvilSettings& toml,
                        const PluginText& text) {
    p.id = m.id;
    p.name = m.name.empty() ? m.id : text(m.folder, m.name);
    p.version = m.version.to_string();
    p.description = m.description.empty() ? std::string() : text(m.folder, m.description);
    p.changes_game = affects_gameplay_anywhere(m);
    p.offers = {m.allow_ironman == Allow::OptIn, m.allow_multiplayer == Allow::OptIn};
    p.saved = {!listed(toml.disabled_plugins, m.id), listed(toml.allow_ironman, m.id), listed(toml.allow_multiplayer, m.id)};
    p.requires_ids = required(m);
    // Where its code comes from, as plugin.toml says it; the team's list adds its word later (ADR 0016).
    p.source = mui::declared_origin(m.repository);
    for (const Module& mod : m.modules) {
        const std::string key = module_key(m, mod);
        mui::ModuleSnap s;
        s.id = mod.id;
        s.name = mod.name.empty() ? mod.id : text(m.folder, mod.name);
        s.description = mod.description.empty() ? std::string() : text(m.folder, mod.description);
        s.group = mod.group.empty() ? std::string() : text(m.folder, mod.group);
        s.changes_game = mod.affects_gameplay;
        s.default_on = mod.enabled_by_default;
        s.offers = {mod.allow_ironman == Allow::OptIn, mod.allow_multiplayer == Allow::OptIn};
        s.saved = {module_enabled(toml, key, mod.enabled_by_default), listed(toml.allow_ironman, key),
                   listed(toml.allow_multiplayer, key)};
        s.in_effect = s.saved;
        p.modules.push_back(std::move(s));
    }
    source.manifest = m;
    source.player_file = fs::path("anvil") / "data" / widen(m.id) / "settings.toml";
}

void fill_settings(mui::PluginSnap& p, PluginSource& source, const fs::path& game_dir, const PluginText& text) {
    const Manifest& m = *source.manifest;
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
        const SettingValue value = player.values[setting.id].value_or(setting.default_value);
        source.values.push_back(value);
        mui::SettingSnap s;
        s.name = setting.name;
        s.label = setting.label.empty() ? setting.name : text(m.folder, setting.label);
        s.description = setting.description.empty() ? std::string() : text(m.folder, setting.description);
        s.group = setting.group.empty() ? std::string() : text(m.folder, setting.group);
        s.module = setting.module;
        s.advanced = setting.advanced;
        s.counts = setting_counts(setting, m);
        s.restart = setting.restart;
        s.default_value = value_text(setting, setting.default_value);
        s.saved = value_text(setting, value);
        s.in_effect = s.saved;
        p.settings.push_back(std::move(s));
    }
}

// ADR 0015: the selector, the profile's values and module switches as the
// next start has them, and what Automatic gives for the mod set.
void fill_profile(mui::PluginSnap& p, PluginSource& source, const PlannedPlugin* planned, const AnvilSettings& toml,
                  const PluginText& text) {
    if (!source.schema || !source.manifest) return;
    const Setting* selector = source.schema->selector();
    if (selector == nullptr) return;
    const Manifest& m = *source.manifest;
    const ProfileResolution* resolution = planned != nullptr && planned->profile ? &*planned->profile : nullptr;
    source.automatic = resolution != nullptr ? resolution->automatic : std::string(kProfileDefault);
    p.profile.setting = selector->name;
    p.profile.automatic = source.automatic;
    const Profile* automatic = source.schema->find_profile(source.automatic);
    p.profile.automatic_label = automatic != nullptr ? text(m.folder, automatic->label) : source.automatic;
    if (resolution != nullptr && !resolution->mod_name.empty()) {
        const std::string mod = resolution->mod_version.empty() ? resolution->mod_name
                                                                : resolution->mod_name + " " + resolution->mod_version;
        p.profile.reason = i18n::trf("Automatic chose it for the mod {0}.", {mod});
    } else {
        p.profile.reason = i18n::tr("No profile matches the enabled mods, so Automatic uses the default.");
    }
    bool custom_set = false;
    for (const Setting& s : source.schema->settings) {
        if (!s.profile_selector && source.values[s.id] != s.default_value) custom_set = true;
    }
    for (const Module& mod : m.modules) {
        const std::string key = module_key(m, mod);
        if (listed(toml.enabled_modules, key) || listed(toml.disabled_modules, key)) custom_set = true;
    }
    p.profile.has_custom_set = custom_set;
    const std::vector<SettingValue> next = next_values(source);
    const bool by_profile = next[selector->id].integer != static_cast<int64_t>(selector->options.size() - 1);
    for (const Setting& s : source.schema->settings) {
        mui::SettingSnap& snap = p.settings[s.id];
        snap.saved = value_text(s, next[s.id]);
        snap.in_effect = snap.saved;
        snap.selector = s.profile_selector;
        snap.by_profile = by_profile && !s.profile_selector;
    }
    if (by_profile) {
        const std::string& chosen = selector->options[static_cast<size_t>(source.values[selector->id].integer)].name;
        const std::vector<bool> on = profile_modules_on(*source.schema, m, chosen == kProfileAuto ? source.automatic : chosen);
        for (size_t k = 0; k < p.modules.size() && k < on.size(); ++k) {
            p.modules[k].saved.on = on[k];
            p.modules[k].in_effect.on = on[k];
            p.modules[k].by_profile = true;
        }
    }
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
    for (const cli::GamePlugin& plugin : report.plugins) {
        mui::PluginSnap p;
        PluginSource source;
        source.folder = plugin.folder;
        const PlannedPlugin* planned = cli::planned(report, plugin);
        if (planned != nullptr && planned->manifest) {
            fill_from_manifest(p, source, *planned->manifest, toml, text);
            source.standard = listed(standard_plugins, planned->id);
            p.origin = source.standard ? mui::Origin::WithAnvil : mui::Origin::Own;
            p.source.standard = source.standard;
            fill_settings(p, source, game_dir, text);
            fill_profile(p, source, planned, toml, text);
            p.source = mui::origin_of(plugin.list, plugin.hash, kept);
            p.source.standard = source.standard;
        } else {
            // A folder whose plugin.toml cannot be read: an entry that cannot load.
            p.id = plugin.folder;
            p.name = plugin.folder;
            p.saved.on = !listed(toml.disabled_plugins, plugin.folder);
        }
        if (planned != nullptr) p.next = verdict(*planned);
        p.in_effect = p.saved;
        out.model.plugins.push_back(std::move(p));
        out.sources.push_back(std::move(source));
    }
    for (const cli::GameModPlugin& mod : report.mod_plugins) {
        mui::PluginSnap p;
        PluginSource source;
        source.mod = &mod;
        const PlannedPlugin* planned = cli::planned(report, mod);
        std::optional<Manifest> manifest = planned != nullptr && planned->manifest ? planned->manifest : std::nullopt;
        if (!manifest) manifest = mod.report.manifest ? mod.report.manifest : mod.offered().manifest;
        // Its texts and settings.toml from the folder that is there: the copy
        // the next start makes does not exist yet.
        if (manifest && mod.report.manifest) manifest->folder = mod.report.manifest->folder;
        if (manifest) {
            fill_from_manifest(p, source, *manifest, toml, text);
            fill_settings(p, source, game_dir, text);
            fill_profile(p, source, planned, toml, text);
        } else {
            p.id = mod.id;
            p.name = mod.id;
            p.saved.on = !listed(toml.disabled_plugins, mod.id);
        }
        p.origin = mui::Origin::FromMod;
        const bool update_waits = mod.state == ModPluginState::UpdatePending;
        p.version = update_waits ? mod.approved_version : mod.version;
        p.approved = !mod.approved_hash.empty() && mod.state != ModPluginState::Pending;
        p.approved_in_effect = p.approved;
        p.approved_by_list = p.approved && mod.approved_by == "list";
        if (update_waits) p.update_waits = mod.version;
        // The card of an update speaks of the files that wait, not of the copy that runs;
        // the warning, of the approved copy, which loads until the update is approved.
        p.source = mui::origin_of(mod.list, mod.hash, kept);
        if (update_waits && mod.approved_list) {
            p.approved_source = mui::origin_of(*mod.approved_list, mod.approved_hash, kept);
            // An update the list does not have yet, of a listed version: it waits for the team or the player.
            if (p.approved_source->level == mui::SourceLevel::Verified && p.source.level != mui::SourceLevel::Verified) {
                p.source.update_not_listed = mod.version;
                p.source.keeps_running = mod.approved_version;
            }
        }
        if (planned != nullptr) {
            p.next = verdict(*planned);
        } else {
            // Shadowed: a local plugin with its id loads instead.
            p.next.why = mui::LoadState::Why::CannotLoad;
            p.next.reason = mod.why.empty() ? mod.reason : i18n::text(mod.why);
        }
        p.in_effect = p.saved;
        out.model.plugins.push_back(std::move(p));
        out.sources.push_back(std::move(source));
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
