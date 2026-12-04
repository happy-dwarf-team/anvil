#include "plugins_snapshot.hpp"

#include "core/profiles.hpp"
#include "core/start_plan.hpp"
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
    return mui::load_state(p.loads(), not_loading_name(p.not_loading), p.missing, p.through, p.reason.why());
}

// A hold in trust.toml on the copy the plan loads (ADR 0016 A2), as the model takes it.
std::optional<mui::HoldSnap> hold_of(const PlannedPlugin* p) {
    if (p == nullptr || !p->hold) return std::nullopt;
    return mui::HoldSnap{p->hold->hash, p->hold->why, p->hold->since, p->hold->overruled};
}

// What plugin.toml and anvil.toml say of a plugin. Each module's switch is
// anvil.toml's here: fill_choices puts the player's layer and the settings
// profile over it for a plugin whose choices are read (ADR 0023).
void fill_from_manifest(mui::PluginFacts& p, PluginSource& source, const Manifest& m, const AnvilSettings& toml,
                        const PluginText& text) {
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
    for (const Module& mod : m.modules) {
        const std::string key = module_key(m, mod);
        const bool on = module_enabled(toml, key, mod.enabled_by_default);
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
        f.own = on != mod.enabled_by_default;  // an entry of the lists is the player's
        p.modules.push_back(std::move(f));
    }
    source.manifest = m;
    source.player_file = fs::path("anvil") / "data" / widen(m.id) / "settings.toml";
}

// The plugin's choices as the next start reads them (ADR 0023): each value and
// each module's switch in effect, where it comes from and what is underneath,
// and for a plugin with a selector its profile and the player's layer over it.
// All of it is the core's answer for the files as the report read them.
void fill_choices(mui::PluginFacts& p, PluginSource& source, const fs::path& game_dir, const cli::GameReport& report,
                  const PluginText& text) {
    const Manifest& m = *source.manifest;
    const auto told = [&](const std::string& english) { return english.empty() ? std::string() : text(m.folder, english); };
    source.player_file = game_dir / source.player_file;
    if (m.settings.empty()) {
        source.schema.emplace();
    } else {
        SettingsFileResult schema = load_settings(m.folder / widen(m.settings));
        if (!schema.file) {
            source.settings_error = schema.error;
            return;
        }
        uint32_t line = 0;
        if (std::string error = settings_module_error(*schema.file, m, line); !error.empty()) {
            source.settings_error = std::move(error);
            return;
        }
        source.schema = std::move(*schema.file);
    }
    const SettingsFile& schema = *source.schema;
    source.state = player_state_of(schema, m, m.id, report.choices, report.inventory.playset.mods);
    source.effective = effective_choices(schema, m, *source.state);
    const EffectiveChoices& e = *source.effective;
    source.settings_warnings = source.state->warnings;
    if (const auto file = report.choices.settings_files.find(m.id); file != report.choices.settings_files.end()) {
        source.player_text = file->second.text;
    }
    for (size_t k = 0; k < p.modules.size() && k < e.modules_on.size(); ++k) {
        mui::ModuleFacts& f = p.modules[k];
        f.saved.on = e.modules_on[k];
        f.in_effect.on = f.saved.on;
        f.own = e.module_from[k] == ChoiceFrom::Own || e.module_from[k] == ChoiceFrom::Pin;
        f.by_profile = e.module_from[k] == ChoiceFrom::Profile;
        f.underneath_on = e.under_modules[k];
    }
    const Setting* selector = schema.selector();
    for (const Setting& setting : schema.settings) {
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
        if (&setting == selector && e.profile) {
            // The player's choice ("custom" while they have choices of their own), not the profile in effect.
            s.saved = selector_text(setting, e.profile->selected);
        } else {
            s.saved = value_text(setting, e.values[setting.id]);
            s.own = e.value_from[setting.id] == ChoiceFrom::Own;
            s.by_profile = e.value_from[setting.id] == ChoiceFrom::Profile;
            s.underneath = value_text(setting, e.under_values[setting.id]);
        }
        s.in_effect = s.saved;
        p.settings.push_back(std::move(s));
    }
    if (selector == nullptr || !e.profile) return;
    mui::ProfileFacts f;
    f.setting = selector->name;
    f.automatic = e.profile->automatic;
    if (const Profile* automatic = schema.find_profile(f.automatic)) f.automatic_label = told(automatic->label);
    f.mod_name = e.profile->mod_name;
    f.mod_version = e.profile->mod_version;
    f.has_custom_set = e.own != 0 || e.has_set_aside;
    f.base = selector_text(*selector, e.base);
    f.base_in_effect = f.base;  // until the record of the last start is read
    f.underneath = e.underneath;
    if (const Profile* under = schema.find_profile(e.underneath)) f.underneath_label = told(under->label);
    f.own = e.own;
    f.differs = e.differs;
    p.profile = std::move(f);
}

}  // namespace

std::string value_text(const Setting& setting, const SettingValue& value) { return setting_toml(setting, value); }

std::string selector_text(const Setting& selector, std::string_view option) {
    const std::optional<int64_t> index = selector_index(selector, option);
    if (!index) return {};
    SettingValue value;
    value.integer = *index;
    return value_text(selector, value);
}

PluginsSnapshot build_plugins_snapshot(const fs::path& game_dir, const cli::GameReport& report,
                                       const std::vector<std::string>& standard_plugins, const PluginText& text) {
    PluginsSnapshot out;
    // anvil.toml as the next start applies it (ADR 0023, points 8 and 11):
    // with the opt-in a retired value grants, so it shows before that start
    // as it will be.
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
            fill_from_manifest(p, source, *planned->manifest, toml, text);
            source.standard = listed(standard_plugins, planned->id);
            p.origin = source.standard ? mui::Origin::WithAnvil : mui::Origin::Own;
            fill_choices(p, source, game_dir, report, text);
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
            fill_from_manifest(p, source, *manifest, toml, text);
            fill_choices(p, source, game_dir, report, text);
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
        // The record of 1.29 has each module's switch as that start had it; an
        // earlier one has only the lists, and under a profile the profile's modules.
        const auto modules = last.modules.find(p.id);
        for (mui::ModuleSnap& m : p.modules) {
            const std::string key = p.id + "." + m.id;
            bool on = module_enabled(lists, key, m.default_on);
            if (modules != last.modules.end()) {
                if (const auto recorded = modules->second.find(m.id); recorded != modules->second.end()) on = recorded->second;
            }
            m.in_effect = {on, listed(lists.allow_ironman, key), listed(lists.allow_multiplayer, key)};
        }
        const auto profile = last.profiles.find(p.id);
        const PluginSource* source = i < snapshot.sources.size() ? &snapshot.sources[i] : nullptr;
        if (modules == last.modules.end() && profile != last.profiles.end() && profile->second.resolved != kProfileCustom &&
            source != nullptr && source->schema && source->manifest) {
            const std::vector<bool> on = profile_modules_on(*source->schema, *source->manifest, profile->second.resolved);
            for (size_t k = 0; k < p.modules.size() && k < on.size(); ++k) p.modules[k].in_effect.on = on[k];
        }
        // The profile under the player's choices as that start read it: what Undo
        // goes back to. A record before 1.29 has it only when it was not Custom.
        if (profile != last.profiles.end() && p.profile.active() && source != nullptr && source->schema) {
            const std::string& base = !profile->second.base.empty()                  ? profile->second.base
                                      : profile->second.selected != kProfileCustom ? profile->second.selected
                                                                                   : profile->second.base;
            const Setting* selector = source->schema->selector();
            p.profile.base_in_effect = selector != nullptr && !base.empty() ? selector_text(*selector, base) : std::string();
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

std::optional<PlayerEdit> player_edit_of(const PluginSource& source, const mui::Edit& edit, std::string& error) {
    if (!source.schema || !source.manifest || !source.state) {
        error = i18n::tr("the plugin has no settings");
        return std::nullopt;
    }
    if (edit.kind == mui::Edit::Kind::Switch) {
        // A module the plugin does not have is the core's to refuse (apply_player_edit).
        const std::vector<Module>& modules = source.manifest->modules;
        size_t k = 0;
        while (k < modules.size() && modules[k].id != edit.module) ++k;
        return PlayerEdit::switch_module(k, edit.on);
    }
    for (const Setting& setting : source.schema->settings) {
        if (setting.name != edit.setting) continue;
        // The selector's value is one of its options, which the core takes as the choice of that profile.
        const PlayerSettings parsed = parse_player_settings(*source.schema, toml_string(setting.name) + " = " + edit.value + "\n");
        if (parsed.values[setting.id]) return PlayerEdit::set_value(setting.id, *parsed.values[setting.id]);
        error = i18n::trf("unknown value {0} for {1}", {edit.value, setting.name});
        return std::nullopt;
    }
    error = i18n::trf("no setting {0}", {edit.setting});
    return std::nullopt;
}

void show_saved_values(PluginSource& source, mui::PluginSnap& plugin) {
    if (!source.schema || !source.manifest || !source.state) return;
    source.effective = effective_choices(*source.schema, *source.manifest, *source.state);
    const EffectiveChoices& e = *source.effective;
    for (const Setting& setting : source.schema->settings) {
        if (setting.profile_selector || setting.id >= plugin.settings.size()) continue;
        mui::SettingSnap& s = plugin.settings[setting.id];
        s.saved = value_text(setting, e.values[setting.id]);
        s.own = e.value_from[setting.id] == ChoiceFrom::Own;
        s.by_profile = e.value_from[setting.id] == ChoiceFrom::Profile;
        s.underneath = value_text(setting, e.under_values[setting.id]);
    }
}

}  // namespace anvil::manager
