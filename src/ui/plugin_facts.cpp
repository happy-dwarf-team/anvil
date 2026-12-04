#include "ui/plugin_facts.hpp"

#include "i18n/translate.hpp"

#include <algorithm>
#include <utility>

namespace anvil::ui {

namespace {

SettingSnap setting_snap(SettingFacts f, bool in_game) {
    SettingSnap s;
    s.label = f.label.empty() ? f.name : std::move(f.label);
    s.name = std::move(f.name);
    s.description = std::move(f.description);
    s.group = std::move(f.group);
    s.module = std::move(f.module);
    s.advanced = f.advanced;
    s.restart = f.restart;
    s.counts = f.counts;
    s.locked = f.locked;
    s.default_value = std::move(f.default_value);
    s.saved = std::move(f.saved);
    s.in_effect = std::move(f.in_effect);
    s.own = f.own;
    s.by_profile = f.by_profile;
    s.underneath = f.underneath.empty() ? s.default_value : std::move(f.underneath);
    // In the running game a setting that applies at once differs from the saved
    // one only by an environment override, which waits for nothing: "Undo them"
    // would save it. With the game closed it waits for the next start like any other.
    if (in_game && !s.restart && s.in_effect != s.saved) {
        s.overridden = std::move(s.in_effect);
        s.in_effect = s.saved;
    }
    return s;
}

ModuleSnap module_snap(ModuleFacts f) {
    ModuleSnap m;
    m.name = f.name.empty() ? f.id : std::move(f.name);
    m.id = std::move(f.id);
    m.description = std::move(f.description);
    m.group = std::move(f.group);
    m.changes_game = f.changes_game;
    m.default_on = f.default_on;
    m.offers = f.offers;
    m.saved = f.saved;
    m.in_effect = f.in_effect;
    m.own = f.own;
    m.by_profile = f.by_profile;
    m.underneath_on = f.underneath_on.value_or(f.default_on);
    return m;
}

// ADR 0015, ADR 0023: the selector, what Automatic gives and why, and the
// player's layer over the profile. The selector is "changed" while it is not
// Automatic, and its Reset chooses Automatic.
void apply_profile(PluginSnap& p, ProfileFacts f) {
    p.profile.setting = std::move(f.setting);
    p.profile.auto_value = std::move(f.auto_value);
    p.profile.custom_value = std::move(f.custom_value);
    p.profile.automatic_label = f.automatic_label.empty() ? f.automatic : std::move(f.automatic_label);
    p.profile.automatic = std::move(f.automatic);
    p.profile.has_custom_set = f.has_custom_set;
    p.profile.base = std::move(f.base);
    p.profile.base_in_effect = std::move(f.base_in_effect);
    p.profile.underneath_label = f.underneath_label.empty() ? f.underneath : std::move(f.underneath_label);
    p.profile.underneath = std::move(f.underneath);
    p.profile.own = f.own;
    p.profile.differs = f.differs;
    if (!f.mod_name.empty()) {
        const std::string mod = f.mod_version.empty() ? f.mod_name : f.mod_name + " " + f.mod_version;
        p.profile.reason = i18n::trf("Automatic chose it for the mod {0}.", {mod});
    } else {
        p.profile.reason = i18n::tr("No profile matches the enabled mods, so Automatic uses the default.");
    }
    for (SettingSnap& s : p.settings) {
        s.selector = s.name == p.profile.setting;
        if (!s.selector) continue;
        s.by_profile = false;
        s.own = s.saved != p.profile.auto_value;
        s.underneath = p.profile.auto_value;
    }
}

// A plugin from a mod (design §14): the version that runs, its approval now and
// at the next start, and the update that waits.
void apply_mod(PluginSnap& p, ModFacts m) {
    const bool update = m.state == ModState::UpdatePending;
    // The approved copy runs until the update is approved.
    p.version = update && !m.approved_version.empty() ? m.approved_version : m.version;
    // An approval for another mod leaves this one pending.
    p.approved_in_effect = m.approval && m.state != ModState::Pending;
    p.approved = m.approved_next || (p.approved_in_effect && !m.revoked_next);
    // trust.toml's `by = "list"`: of the approval made in this game, else of the one in effect.
    p.approved_by_list = p.approved && (m.approved_next ? m.approved_next_by_list : m.approval_by_list);
    if (update && !m.approved_next) p.update_waits = m.version;
    // The card of an update speaks of the files that wait, not of the copy that
    // runs; the warning, of the approved copy, which loads until the update is approved.
    if (update && m.approved_source) {
        p.approved_source = std::move(m.approved_source);
        // An update the list does not have yet, of a listed version: it waits for the team or the player.
        if (p.approved_source->level == SourceLevel::Verified && p.source.level != SourceLevel::Verified) {
            p.source.update_not_listed = m.version;
            p.source.keeps_running = m.approved_version;
        }
    }
}

}  // namespace

ModState mod_state_named(std::string_view name) {
    if (name == "approved") return ModState::Approved;
    if (name == "update-pending") return ModState::UpdatePending;
    if (name == "pending") return ModState::Pending;
    if (name == "conflict") return ModState::Conflict;
    if (name == "shadowed") return ModState::Shadowed;
    return ModState::Invalid;
}

PluginSnap plugin_snap(PluginFacts facts) {
    PluginSnap p;
    p.name = facts.name.empty() ? facts.id : std::move(facts.name);
    p.id = std::move(facts.id);
    p.version = std::move(facts.version);
    p.description = std::move(facts.description);
    p.origin = facts.origin;
    p.changes_game = facts.changes_game;
    p.offers = facts.offers;
    p.saved = facts.saved;
    p.in_effect = facts.in_effect;
    // The plugins it does not load without, each once (turn_on_chain, needed_by).
    for (RequiredFacts& r : facts.required) {
        if (!r.optional && std::find(p.requires_ids.begin(), p.requires_ids.end(), r.id) == p.requires_ids.end()) {
            p.requires_ids.push_back(std::move(r.id));
        }
    }
    for (ModuleFacts& m : facts.modules) {
        p.changes_game = p.changes_game || m.changes_game;
        p.modules.push_back(module_snap(std::move(m)));
    }
    for (SettingFacts& s : facts.settings) p.settings.push_back(setting_snap(std::move(s), facts.in_game));
    if (facts.profile) apply_profile(p, std::move(*facts.profile));
    p.next = std::move(facts.next);
    p.runs = facts.runs;
    p.failed = facts.failed;
    p.failed_reason = std::move(facts.failed_reason);
    p.needed_here = facts.needed_here;
    p.source = std::move(facts.source);
    if (facts.mod) apply_mod(p, std::move(*facts.mod));
    if (facts.hold) {
        // The hold names the copy that loads: while an update waits, the approved one.
        OriginFacts& held = p.origin == Origin::FromMod && !p.update_waits.empty() && p.approved_source ? *p.approved_source : p.source;
        if (!known_harmful(held)) {
            // The copy of the list in hand does not mark it (an older one): the hold's own facts.
            const std::string date = facts.hold->since.substr(0, 10);
            if (facts.hold->why == "withdrawn") {
                held.withdrawn = Withdrawal{date, WithdrawalKind::Security, "", false, true};
            } else {
                held.blocked = Blocked{date, ""};
            }
        }
        p.hold = std::move(facts.hold);
    }
    return p;
}

LoadState load_state(bool loads, std::string_view why, std::string missing, std::vector<std::string> through,
                     const i18n::Message& reason) {
    LoadState s;
    s.loads = loads;
    using W = LoadState::Why;
    s.why = why == "off"             ? W::Off
            : why == "needs"         ? W::NeedsPlugin
            : why == "not-installed" ? W::NotInstalled
            : why == "approval"      ? W::WaitsForApproval
            : why == "held" && !loads ? W::Held
            : loads                  ? W::None
                                     : W::CannotLoad;
    s.missing = std::move(missing);
    s.through = std::move(through);
    if (s.why == W::CannotLoad || s.why == W::Held) s.reason = reason_text(reason);
    return s;
}

LoadState cannot_load(std::string reason) {
    LoadState s;
    s.why = LoadState::Why::CannotLoad;
    s.reason = std::move(reason);
    return s;
}

std::string reason_text(const i18n::Message& reason) {
    return i18n::text(reason.code == "from_mod" && reason.args.size() == 3 ? reason.args[2] : reason);
}

}  // namespace anvil::ui
