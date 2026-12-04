#include "plugins_model.hpp"

#include "ui/plugin_facts.hpp"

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
// `from` and `underneath` are a module's, from a core with layers (1.29).
struct SwitchPair {
    mui::Switches saved, in_effect;
    std::string refusal;
    std::optional<uint32_t> from;
    bool underneath = false;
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
        out.from = on->from;
        out.underneath = on->underneath;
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

std::vector<mui::ModuleFacts> modules_of(const ControlClient& control, const std::vector<ModuleRow>& modules) {
    std::vector<mui::ModuleFacts> out;
    for (const ModuleRow& m : modules) {
        mui::ModuleFacts f;
        f.id = module_id(m);
        f.name = m.name;
        f.description = m.description;
        f.group = m.group;
        f.changes_game = m.gameplay;
        f.default_on = m.on_by_default;
        f.offers = {m.offers_ironman, m.offers_multiplayer};
        // A module of a plugin that is off at this start is "skipped": switch_state says whether it is on.
        const SwitchPair sw = switches_of(control, m.key, m.enabled, m.enabled);
        f.saved = sw.saved;
        f.in_effect = sw.in_effect;
        if (sw.from) {
            f.own = *sw.from == ANVIL_CONTROL_FROM_OWN || *sw.from == ANVIL_CONTROL_FROM_PIN;
            f.by_profile = *sw.from == ANVIL_CONTROL_FROM_PROFILE;
            f.underneath_on = sw.underneath;
        } else {
            f.own = f.saved.on != f.default_on;  // a core before 1.29: the lists of anvil.toml
        }
        out.push_back(std::move(f));
    }
    return out;
}

void fill_settings(const ControlClient& control, mui::PluginFacts& p, OverlaySource& source,
                   const std::vector<ModuleRow>& modules) {
    const uint32_t count = control.setting_count(p.id);
    for (AnvilSetting id = 0; id < count; ++id) {
        const auto info = control.setting_info(p.id, id);
        if (!info) continue;
        OverlaySetting o;
        o.id = id;
        o.info = *info;
        if (info->type == ANVIL_CONTROL_SETTING_ENUM) o.options = control.setting_options(p.id, id);
        mui::SettingFacts s;
        s.name = info->name != nullptr ? info->name : "";
        s.label = info->label != nullptr ? info->label : "";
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
        if (info->size > offsetof(AnvilControlSetting, from)) {
            s.own = info->from == ANVIL_CONTROL_FROM_OWN;
            s.by_profile = info->from == ANVIL_CONTROL_FROM_PROFILE;
            s.underneath = control.setting_value(p.id, id, ANVIL_CONTROL_VALUE_UNDERNEATH);
        } else {
            s.own = s.saved != s.default_value;  // a core before 1.29: the player's file holds what differs
        }
        p.settings.push_back(std::move(s));
        source.settings.push_back(std::move(o));
    }
}

// ADR 0015, ADR 0023: the selector, what Automatic gives, and the player's
// layer over the profile as the core counts it.
void fill_profile(const ControlClient& control, mui::PluginFacts& p, const OverlaySource& source) {
    const auto row = control.profile(p.id);
    if (!row) return;
    mui::ProfileFacts f;
    f.setting = row->setting;
    // Values as anvil.control's setting_value gives them: option names.
    f.auto_value = "auto";
    f.custom_value = "custom";
    f.automatic = row->automatic;
    f.mod_name = row->mod_name;
    f.mod_version = row->mod_version;
    f.has_custom_set = row->has_custom_set;
    f.base = row->base;
    f.base_in_effect = row->base_at_start;
    f.underneath = row->underneath;
    f.own = row->own;
    f.differs = row->differs;
    bool copied = false;  // a core before 1.29 under a profile: every value and switch is the profile's copy
    for (size_t s = 0; s < p.settings.size() && s < source.settings.size(); ++s) {
        if (p.settings[s].name != row->setting) continue;
        // Profile labels: the selector's options are (id, label).
        for (const auto& [name, label] : source.settings[s].options) {
            if (name == row->automatic) f.automatic_label = label;
            if (name == row->underneath) f.underneath_label = label;
        }
        copied = !row->layers && p.settings[s].saved != f.custom_value;
    }
    if (copied) {
        for (mui::SettingFacts& s : p.settings) {
            s.own = false;
            s.by_profile = s.name != row->setting;
        }
        for (mui::ModuleFacts& m : p.modules) {
            m.own = false;
            m.by_profile = true;
        }
    }
    p.profile = std::move(f);
}

std::vector<mui::RequiredFacts> required(const ControlClient& control, const std::string& id) {
    std::vector<mui::RequiredFacts> out;
    for (const Requirement& r : control.requirements(id)) out.push_back({r.id, r.optional});
    return out;
}

// The next start's plan of the plugin, as the core computes it (ADR 0014).
mui::LoadState next_state(const NextStartRow& n) {
    return mui::load_state(n.loads, n.why, n.needs, n.through,
                           n.why_message.empty() ? anvil::i18n::Message(n.reason) : n.why_message);
}

// The hold on the copy the next start loads from (ADR 0016 A2, A4). A copy of the
// list in hand that does not mark it leaves the card to the hold's own facts
// (plugin_snap). The overlay never overrules, so it needs no hash.
std::optional<mui::HoldSnap> hold_of(const NextStartRow& n) {
    if (n.hold_why.empty()) return std::nullopt;
    return mui::HoldSnap{std::string(), n.hold_why, n.hold_since, n.hold_overruled};
}

// Without a plan of the next start (Anvil is off now, or a core before 1.24),
// this start's outcome stands in for it.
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
        s = mui::cannot_load(mui::reason_text(row.why.empty() ? anvil::i18n::Message(row.reason) : row.why));
    } else {
        s.loads = true;
    }
    return s;
}

// How this start ended for the plugin.
void fill_outcome(mui::PluginFacts& p, const PluginRow& row) {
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
        mui::PluginFacts p;
        OverlaySource source;
        source.row = r;
        source.known = !row.name.empty();
        p.in_game = true;
        p.id = row.id;
        p.name = row.name;
        p.description = row.description;
        source.authors = row.authors;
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
        p.required = required(control, row.id);
        p.modules = modules_of(control, row.modules);
        fill_settings(control, p, source, row.modules);
        fill_profile(control, p, source);
        const auto next = control.next_start(row.id);
        p.next = next ? next_state(*next) : next_state_of_row(row, source.known);
        if (next) p.hold = hold_of(*next);
        fill_outcome(p, row);
        out.model.plugins.push_back(mui::plugin_snap(std::move(p)));
        out.sources.push_back(std::move(source));
    }
    for (size_t k = 0; k < mods.size(); ++k) {
        const ModRow& m = mods[k];
        const auto row = std::find_if(plugins.begin(), plugins.end(),
                                      [&](const PluginRow& p) { return p.id == m.id && p.mod == m.mod; });
        mui::PluginFacts p;
        OverlaySource source;
        source.mod = k;
        if (row != plugins.end()) source.row = static_cast<size_t>(row - plugins.begin());
        p.in_game = true;
        p.id = m.id;
        p.name = m.name;
        p.description = m.description;
        p.origin = mui::Origin::FromMod;
        mui::ModFacts mod;
        mod.state = mui::mod_state_named(m.state);
        mod.version = m.version;
        mod.approved_version = m.approved_version;
        mod.approval = !m.approved_hash.empty();
        mod.approval_by_list = m.approved_by == "list";
        mod.approved_next = m.approved_next;
        mod.approved_next_by_list = m.list_approved_next;
        mod.revoked_next = m.revoked_next;
        // The card speaks of the files that wait; the warning, of the approved copy while an update waits.
        p.source = origin(m.hash, m.repository, false);
        if (mod.state == mui::ModState::UpdatePending && !m.approved_hash.empty()) {
            mod.approved_source = origin(m.approved_hash, m.repository, false);
        }
        p.changes_game = m.gameplay;
        if (row != plugins.end()) {
            source.known = control.has_switches() && control.switch_state(m.id, ANVIL_CONTROL_SWITCH_ON).has_value();
            p.offers = {row->offers_ironman, row->offers_multiplayer};
            const SwitchPair sw = switches_of(control, m.id, !row->disabled, !row->disabled_next);
            p.saved = sw.saved;
            p.in_effect = sw.in_effect;
            source.refusal = sw.refusal;
            p.required = required(control, m.id);
            // A loaded plugin's modules carry their state; one waiting for approval has them as declared.
            p.modules = modules_of(control, row->modules.empty() ? m.modules : row->modules);
            fill_settings(control, p, source, row->modules);
            fill_profile(control, p, source);
        } else {
            p.modules = modules_of(control, m.modules);
        }
        // Without the next start's plan (Anvil is off now, a core before 1.24, or
        // a plugin the next start does not see), this start's state and the
        // approvals made in this game decide.
        if (const auto next = control.mod_plugin_next_start(m.index)) {
            p.next = next_state(*next);
            p.hold = hold_of(*next);
        } else if (mod.state == mui::ModState::Pending && m.approved_next) {
            p.next.loads = true;  // approved in this game: it loads from the next start
        } else if (mod.state == mui::ModState::Pending) {
            p.next.why = mui::LoadState::Why::WaitsForApproval;
        } else if (mod.state != mui::ModState::Approved && mod.state != mui::ModState::UpdatePending) {
            // conflict, shadowed, invalid
            p.next = mui::cannot_load(mui::reason_text(m.why.empty() ? anvil::i18n::Message(m.reason) : m.why));
        } else if (row != plugins.end()) {
            p.next = next_state_of_row(*row, true);
        }
        if (row != plugins.end()) fill_outcome(p, *row);
        p.mod = std::move(mod);
        out.model.plugins.push_back(mui::plugin_snap(std::move(p)));
        out.sources.push_back(std::move(source));
    }
    return out;
}

std::vector<ListWarning> list_warnings(const OverlayPlugins& plugins) {
    std::vector<ListWarning> out;
    for (const mui::PluginSnap& p : plugins.model.plugins) {
        // A held plugin has its own notice (ADR 0016 A3) and the loader's "skipped" line in
        // anvil.log, and this line's "nothing is revoked or disabled" would not be true of it.
        if (p.next.why == mui::LoadState::Why::Held) continue;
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
