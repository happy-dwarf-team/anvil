#include "plugins_model.hpp"

#include <algorithm>
#include <cstddef>

namespace overlay {
namespace {

namespace mui = anvil::ui;

bool listed(const std::vector<std::string>& list, const std::string& id) {
    return std::find(list.begin(), list.end(), id) != list.end();
}

// "<plugin>.<module>" -> "<module>"
std::string module_id(const ModuleRow& m) {
    const size_t dot = m.key.find('.');
    return dot == std::string::npos ? m.key : m.key.substr(dot + 1);
}

// A switch as this start read it and as the next start will; `fallback`
// from a core before 1.23, which has no switch_state (its opt-ins unknown: off).
struct SwitchPair {
    mui::Switches saved, in_effect;
    std::string refusal;
};

SwitchPair switches_of(const ControlClient& control, const std::string& key, bool this_start_on, bool next_start_on) {
    SwitchPair out;
    out.saved.on = next_start_on;
    out.in_effect.on = this_start_on;
    if (!control.has_switches()) return out;
    if (const auto on = control.switch_state(key, ANVIL_CONTROL_SWITCH_ON)) {
        out.saved.on = on->next_start;
        out.in_effect.on = on->this_start;
        out.refusal = on->refusal;
    }
    if (const auto ironman = control.switch_state(key, ANVIL_CONTROL_SWITCH_IRONMAN)) {
        out.saved.allow_ironman = ironman->next_start;
        out.in_effect.allow_ironman = ironman->this_start;
    }
    if (const auto multiplayer = control.switch_state(key, ANVIL_CONTROL_SWITCH_MULTIPLAYER)) {
        out.saved.allow_multiplayer = multiplayer->next_start;
        out.in_effect.allow_multiplayer = multiplayer->this_start;
    }
    return out;
}

void fill_modules(const ControlClient& control, mui::PluginSnap& p, const std::vector<ModuleRow>& modules) {
    for (const ModuleRow& m : modules) {
        mui::ModuleSnap s;
        s.id = module_id(m);
        s.name = m.name.empty() ? s.id : m.name;
        s.description = m.description;
        s.group = m.group;
        s.changes_game = m.gameplay;
        s.default_on = m.on_by_default;
        s.offers = {m.offers_ironman, m.offers_multiplayer};
        // A module of a plugin that is off at this start is "skipped": switch_state says whether it is on.
        const SwitchPair sw = switches_of(control, m.key, m.enabled, m.enabled);
        s.saved = sw.saved;
        s.in_effect = sw.in_effect;
        p.changes_game = p.changes_game || m.gameplay;
        p.modules.push_back(std::move(s));
    }
}

void fill_settings(const ControlClient& control, mui::PluginSnap& p, OverlaySource& source,
                   const std::vector<ModuleRow>& modules) {
    const uint32_t count = control.setting_count(p.id);
    for (AnvilSetting id = 0; id < count; ++id) {
        const auto info = control.setting_info(p.id, id);
        if (!info) continue;
        OverlaySetting o;
        o.id = id;
        o.info = *info;
        if (info->type == ANVIL_CONTROL_SETTING_ENUM) o.options = control.setting_options(p.id, id);
        mui::SettingSnap s;
        s.name = info->name != nullptr ? info->name : "";
        s.label = info->label != nullptr && *info->label != '\0' ? info->label : s.name;
        s.description = info->description != nullptr ? info->description : "";
        s.group = info->group != nullptr ? info->group : "";
        if (info->size > offsetof(AnvilControlSetting, locked)) {
            if (info->module >= 0 && static_cast<size_t>(info->module) < modules.size()) {
                s.module = module_id(modules[static_cast<size_t>(info->module)]);
            }
            s.advanced = info->advanced != 0;
            s.counts = info->counts != 0;
            s.locked = info->locked != 0;
        }
        s.restart = info->restart != 0;
        s.default_value = control.setting_value(p.id, id, ANVIL_CONTROL_VALUE_DEFAULT);
        s.saved = control.setting_value(p.id, id, ANVIL_CONTROL_VALUE_SAVED);
        s.in_effect = control.setting_value(p.id, id, ANVIL_CONTROL_VALUE_CURRENT);
        // A setting that applies at once differs from the saved one only by an
        // environment override, which waits for nothing: "Undo them" would save it.
        if (!s.restart && s.in_effect != s.saved) {
            s.overridden = std::move(s.in_effect);
            s.in_effect = s.saved;
        }
        p.settings.push_back(std::move(s));
        source.settings.push_back(std::move(o));
    }
}

// ADR 0015: the selector and what Automatic gives; under a profile the
// module switches and values are the profile's (switch_state, setting_value).
void fill_profile(const ControlClient& control, mui::PluginSnap& p, const OverlaySource& source) {
    const auto row = control.profile(p.id);
    if (!row) return;
    p.profile.setting = row->setting;
    p.profile.auto_value = "auto";
    p.profile.custom_value = "custom";
    p.profile.automatic = row->automatic;
    p.profile.automatic_label = row->automatic;
    p.profile.has_custom_set = row->has_custom_set;
    for (size_t s = 0; s < p.settings.size() && s < source.settings.size(); ++s) {
        if (p.settings[s].name != row->setting) continue;
        p.settings[s].selector = true;
        // Profile labels: the selector's options are (id, label).
        for (const auto& [name, label] : source.settings[s].options) {
            if (name == row->automatic) p.profile.automatic_label = label;
        }
    }
    if (!row->mod_name.empty()) {
        const std::string mod = row->mod_version.empty() ? row->mod_name : row->mod_name + " " + row->mod_version;
        p.profile.reason = anvil::i18n::trf("Automatic chose it for the mod {0}.", {mod});
    } else {
        p.profile.reason = anvil::i18n::tr("No profile matches the enabled mods, so Automatic uses the default.");
    }
    const mui::SettingSnap* selector = mui::profile_selector(p);
    const bool by_profile = selector != nullptr && selector->saved != p.profile.custom_value;
    for (mui::SettingSnap& s : p.settings) s.by_profile = by_profile && !s.selector;
    for (mui::ModuleSnap& m : p.modules) m.by_profile = by_profile;
}

std::vector<std::string> required(const ControlClient& control, const std::string& id) {
    std::vector<std::string> ids;
    for (const Requirement& r : control.requirements(id)) {
        if (!r.optional && !listed(ids, r.id)) ids.push_back(r.id);
    }
    return ids;
}

// The next start's plan of the plugin, as the core computes it (ADR 0014).
mui::LoadState next_state(const NextStartRow& n) {
    mui::LoadState s;
    s.loads = n.loads;
    using W = mui::LoadState::Why;
    s.why = n.why == "off"             ? W::Off
            : n.why == "needs"         ? W::NeedsPlugin
            : n.why == "not-installed" ? W::NotInstalled
            : n.why == "approval"      ? W::WaitsForApproval
            : n.loads                  ? W::None
                                       : W::CannotLoad;
    s.missing = n.needs;
    s.through = n.through;
    if (s.why == W::CannotLoad) s.reason = n.reason_text();
    return s;
}

// A core before 1.24 has no plan of the next start: this start's outcome
// stands in for it.
mui::LoadState next_state_of_row(const PluginRow& row, bool known) {
    mui::LoadState s;
    using W = mui::LoadState::Why;
    if (!known) {
        s.why = W::CannotLoad;
    } else if (row.disabled_next) {
        s.why = W::Off;
    } else if (row.awaiting_approval) {
        s.why = W::WaitsForApproval;
    } else if (row.state == "skipped" && !row.disabled) {
        s.why = W::CannotLoad;
        s.reason = row.reason_text();
    } else {
        s.loads = true;
    }
    return s;
}

// How this start ended for the plugin.
void fill_outcome(mui::PluginSnap& p, const PluginRow& row) {
    p.runs = row.state == "loaded";
    if (row.state == "failed") {
        p.failed = true;
        p.failed_reason = row.reason_text();
    }
}

mui::Game game_of(const AnvilControlStatus& status) {
    // Outside a session the menu runs what this start loaded: a normal game's rules.
    if (!status.session) return mui::Game::Normal;
    if (status.multiplayer) return mui::Game::Multiplayer;
    if (status.ironman) return mui::Game::Ironman;
    return mui::Game::Normal;
}

}  // namespace

OverlayPlugins build_overlay_plugins(const ControlClient& control, const AnvilControlStatus& status,
                                     const std::vector<PluginRow>& plugins, const std::vector<ModRow>& mods,
                                     const std::vector<std::string>& standard, const ListFacts& lists) {
    OverlayPlugins out;
    // A folder hash's facts from the freshest copy; without a copy, the declared repository.
    const auto origin = [&](const std::string& hash, const std::string& repository, bool standard_plugin) {
        if (!lists.list || hash.empty()) return mui::declared_origin(repository, standard_plugin);
        return mui::origin_of(anvil::trusted::facts_of(hash, repository, *lists.list, standard_plugin), hash, lists.kept);
    };
    out.model.game = game_of(status);
    for (size_t r = 0; r < plugins.size(); ++r) {
        const PluginRow& row = plugins[r];
        if (!row.mod.empty()) continue;  // with its mod's entry below
        mui::PluginSnap p;
        OverlaySource source;
        source.row = r;
        source.known = !row.name.empty();
        p.id = row.id;
        p.name = row.name.empty() ? row.id : control.plugin_text(row.id, row.name.c_str());
        p.version = row.version;
        p.origin = listed(standard, row.id) ? mui::Origin::WithAnvil : mui::Origin::Own;
        // A local plugin's hash is known only when the list names its id (ListFacts).
        const auto hash = lists.local_hashes.find(row.id);
        p.source = origin(hash != lists.local_hashes.end() ? hash->second : std::string(), row.repository,
                          p.origin == mui::Origin::WithAnvil);
        p.changes_game = row.gameplay;
        p.offers = {row.offers_ironman, row.offers_multiplayer};
        const SwitchPair sw = switches_of(control, row.id, !row.disabled, !row.disabled_next);
        p.saved = sw.saved;
        p.in_effect = sw.in_effect;
        source.refusal = sw.refusal;
        p.needed_here = sw.refusal == "needed";
        p.requires_ids = required(control, row.id);
        fill_modules(control, p, row.modules);
        fill_settings(control, p, source, row.modules);
        fill_profile(control, p, source);
        const auto next = control.next_start(row.id);
        p.next = next ? next_state(*next) : next_state_of_row(row, source.known);
        fill_outcome(p, row);
        out.model.plugins.push_back(std::move(p));
        out.sources.push_back(std::move(source));
    }
    for (size_t k = 0; k < mods.size(); ++k) {
        const ModRow& m = mods[k];
        const auto row = std::find_if(plugins.begin(), plugins.end(),
                                      [&](const PluginRow& p) { return p.id == m.id && p.mod == m.mod; });
        mui::PluginSnap p;
        OverlaySource source;
        source.mod = k;
        if (row != plugins.end()) source.row = static_cast<size_t>(row - plugins.begin());
        p.id = m.id;
        p.name = m.name.empty() ? m.id : m.name;
        p.version = m.state == "update-pending" && !m.approved_version.empty() ? m.approved_version : m.version;
        p.description = m.description;
        p.origin = mui::Origin::FromMod;
        // The card speaks of the files that wait; the warning, of the approved copy while an update waits.
        p.source = origin(m.hash, m.repository, false);
        if (m.state == "update-pending" && !m.approved_hash.empty()) {
            p.approved_source = origin(m.approved_hash, m.repository, false);
            if (p.approved_source->level == mui::SourceLevel::Verified && p.source.level != mui::SourceLevel::Verified) {
                p.source.update_not_listed = m.version;
                p.source.keeps_running = m.approved_version;
            }
        }
        p.changes_game = m.gameplay;
        if (row != plugins.end()) {
            source.known = control.has_switches() && control.switch_state(m.id, ANVIL_CONTROL_SWITCH_ON).has_value();
            p.offers = {row->offers_ironman, row->offers_multiplayer};
            const SwitchPair sw = switches_of(control, m.id, !row->disabled, !row->disabled_next);
            p.saved = sw.saved;
            p.in_effect = sw.in_effect;
            source.refusal = sw.refusal;
            p.requires_ids = required(control, m.id);
            // A loaded plugin's modules carry their state; one waiting for approval has them as declared.
            fill_modules(control, p, row->modules.empty() ? m.modules : row->modules);
            fill_settings(control, p, source, row->modules);
            fill_profile(control, p, source);
        } else {
            fill_modules(control, p, m.modules);
        }
        p.approved_in_effect = !m.approved_hash.empty();
        p.approved = m.approved_next || (p.approved_in_effect && !m.revoked_next);
        // trust.toml's `by = "list"`: the list's approval in this game, or the one in effect.
        p.approved_by_list = p.approved && (m.approved_next ? m.list_approved_next : m.approved_by == "list");
        if (m.state == "update-pending" && !m.approved_next) p.update_waits = m.version;
        // Without the next start's plan (an older core, or none now: Anvil is off,
        // or a plugin the next start does not see), this start's state and the
        // approvals made in this game decide.
        if (const auto next = control.mod_plugin_next_start(m.index)) {
            p.next = next_state(*next);
        } else if (m.state == "pending" && m.approved_next) {
            p.next.loads = true;  // approved in this game: it loads from the next start
        } else if (m.state == "pending") {
            p.next.why = mui::LoadState::Why::WaitsForApproval;
        } else if (m.state != "approved" && m.state != "update-pending") {
            p.next.why = mui::LoadState::Why::CannotLoad;  // conflict, shadowed, invalid
            p.next.reason = m.reason_text();
        } else if (row != plugins.end()) {
            p.next = next_state_of_row(*row, true);
        }
        if (row != plugins.end()) fill_outcome(p, *row);
        out.model.plugins.push_back(std::move(p));
        out.sources.push_back(std::move(source));
    }
    return out;
}

std::vector<ListWarning> list_warnings(const OverlayPlugins& plugins) {
    std::vector<ListWarning> out;
    for (const mui::PluginSnap& p : plugins.model.plugins) {
        const mui::OriginFacts* o = mui::warned_origin(p);
        if (o == nullptr) continue;
        ListWarning w;
        w.id = p.id;
        w.name = p.name;
        w.version = p.version;  // the approved version while an update waits
        w.hash = o->hash;
        if (o->blocked) {
            w.kind = ListWarning::Kind::Harmful;
            w.date = o->blocked->date;
            w.reason = o->blocked->reason;
        } else {
            switch (o->withdrawn->kind) {
            case mui::WithdrawalKind::Security: w.kind = ListWarning::Kind::Security; break;
            case mui::WithdrawalKind::Crash: w.kind = ListWarning::Kind::Crash; break;
            case mui::WithdrawalKind::Gameplay: w.kind = ListWarning::Kind::Gameplay; break;
            case mui::WithdrawalKind::Other: w.kind = ListWarning::Kind::Other; break;
            }
            w.date = o->withdrawn->date;
            w.reason = o->withdrawn->reason;
            w.kept = o->withdrawn->kept;
        }
        out.push_back(std::move(w));
    }
    const auto rank = [](const ListWarning& w) {
        return w.kind == ListWarning::Kind::Harmful ? 0 : w.kind == ListWarning::Kind::Security ? 1 : 2;
    };
    std::stable_sort(out.begin(), out.end(), [&](const ListWarning& a, const ListWarning& b) { return rank(a) < rank(b); });
    return out;
}

std::vector<std::string> standard_plugin_ids() {
#ifdef ANVIL_OVERLAY_STANDARD_PLUGINS
    return split_list(ANVIL_OVERLAY_STANDARD_PLUGINS);
#else
    return {"anvil-game", "anvil-overlay"};
#endif
}

}  // namespace overlay
