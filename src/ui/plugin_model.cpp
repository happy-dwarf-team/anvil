#include "ui/plugin_model.hpp"

#include <algorithm>

#include "ui/settings_order.hpp"

namespace anvil::ui {
namespace {

bool field(const Switches& s, Which which) {
    return which == Which::On ? s.on : which == Which::Ironman ? s.allow_ironman : s.allow_multiplayer;
}
constexpr Which kWhiches[] = {Which::On, Which::Ironman, Which::Multiplayer};

Edit switch_edit(const PluginSnap& plugin, std::string_view module, Which which, bool on) {
    Edit e;
    e.kind = Edit::Kind::Switch;
    e.plugin = plugin.id;
    e.module = std::string(module);
    e.which = which;
    e.on = on;
    return e;
}

Edit setting_edit(const PluginSnap& plugin, const SettingSnap& setting, std::string value) {
    Edit e;
    e.kind = Edit::Kind::Setting;
    e.plugin = plugin.id;
    e.setting = setting.name;
    e.old_value = setting.saved;
    e.value = std::move(value);
    return e;
}

// The edits that move `from` to `to`, field by field.
void switch_edits(const PluginSnap& plugin, std::string_view module, const Switches& from, const Switches& to,
                  std::vector<Edit>& out) {
    for (const Which which : kWhiches) {
        if (field(from, which) != field(to, which)) out.push_back(switch_edit(plugin, module, which, field(to, which)));
    }
}

std::size_t switch_differences(const Switches& a, const Switches& b) {
    std::size_t n = 0;
    for (const Which which : kWhiches) n += field(a, which) != field(b, which) ? 1 : 0;
    return n;
}

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool contains(std::string_view text, std::string_view query) {
    if (query.empty()) return true;
    if (query.size() > text.size()) return false;
    for (std::size_t i = 0; i + query.size() <= text.size(); ++i) {
        std::size_t j = 0;
        while (j < query.size() && lower(text[i + j]) == lower(query[j])) ++j;
        if (j == query.size()) return true;
    }
    return false;
}

// Opt-ins live on the modules when there are any, else on the plugin.
bool kept_out(const Switches& in_effect, bool changes_game, Game game) {
    if (!changes_game) return false;
    if (game == Game::Ironman) return !in_effect.allow_ironman;
    if (game == Game::Multiplayer) return !in_effect.allow_multiplayer;
    return false;
}

}  // namespace

const PluginSnap* find_plugin(const Snapshot& snapshot, std::string_view id) {
    for (const PluginSnap& p : snapshot.plugins) {
        if (p.id == id) return &p;
    }
    return nullptr;
}

const ModuleSnap* find_module(const PluginSnap& plugin, std::string_view id) {
    for (const ModuleSnap& m : plugin.modules) {
        if (m.id == id) return &m;
    }
    return nullptr;
}

bool setting_pending(const SettingSnap& setting) { return setting.saved != setting.in_effect; }
bool setting_changed(const SettingSnap& setting) { return !setting.by_profile && setting.saved != setting.default_value; }

float label_reserve(float avail, float trailing, float min_label) {
    return trailing > 0.0f && avail - trailing >= min_label ? trailing : 0.0f;
}

std::size_t pending_count(const PluginSnap& plugin) {
    std::size_t n = switch_differences(plugin.saved, plugin.in_effect);
    for (const ModuleSnap& m : plugin.modules) n += switch_differences(m.saved, m.in_effect);
    for (const SettingSnap& s : plugin.settings) n += setting_pending(s) ? 1 : 0;
    n += plugin.approved != plugin.approved_in_effect ? 1 : 0;
    return n;
}

std::size_t pending_count(const Snapshot& snapshot) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < snapshot.plugins.size(); ++i) {
        const PluginSnap& p = snapshot.plugins[i];
        // Another entry of an id reads the first one's files; only its approval is its own.
        n += first_of_id(snapshot, i) ? pending_count(p) : p.approved != p.approved_in_effect ? 1 : 0;
    }
    return n;
}

bool first_of_id(const Snapshot& snapshot, std::size_t index) {
    for (std::size_t i = 0; i < index; ++i) {
        if (snapshot.plugins[i].id == snapshot.plugins[index].id) return false;
    }
    return true;
}

bool settings_read_only(const Snapshot& snapshot, std::size_t index) {
    return index < snapshot.plugins.size() && !first_of_id(snapshot, index);
}

std::string entry_key(const Snapshot& snapshot, std::size_t index) {
    if (index >= snapshot.plugins.size()) return {};
    std::size_t before = 0;
    for (std::size_t i = 0; i < index; ++i) before += snapshot.plugins[i].id == snapshot.plugins[index].id ? 1 : 0;
    // '|' is in no plugin id (manifest ids are lower-case letters, digits, '-' and '_').
    return before == 0 ? snapshot.plugins[index].id : snapshot.plugins[index].id + "|" + std::to_string(before + 1);
}

std::size_t index_of_entry(const Snapshot& snapshot, std::string_view key) {
    for (std::size_t i = 0; i < snapshot.plugins.size(); ++i) {
        if (snapshot.plugins[i].id == key.substr(0, key.find('|')) && entry_key(snapshot, i) == key) return i;
    }
    return SIZE_MAX;
}

bool waits_for_approval(const PluginSnap& p) {
    return p.next.why == LoadState::Why::WaitsForApproval || !p.update_waits.empty();
}

std::size_t to_approve(const Snapshot& snapshot) {
    return static_cast<std::size_t>(std::count_if(snapshot.plugins.begin(), snapshot.plugins.end(), waits_for_approval));
}

std::vector<LookItem> needs_look(const Snapshot& snapshot) {
    using Why = LookItem::Why;
    std::vector<LookItem> items;
    for (std::size_t i = 0; i < snapshot.plugins.size(); ++i) {
        const PluginSnap& p = snapshot.plugins[i];
        LookItem item;
        item.index = i;
        item.version = p.update_waits.empty() ? p.version : p.update_waits;
        const OriginFacts* warned = warned_origin(p);
        if (warned != nullptr) item.version = p.version;  // the copy the warning is about runs or loads
        if (warned != nullptr && known_harmful(*warned)) {
            item.why = Why::Harmful;
        } else if (warned != nullptr && !warned->withdrawn->kept) {
            item.why = warned->withdrawn->kind == WithdrawalKind::Security ? Why::WithdrawnSecurity : Why::Withdrawn;
        } else if (waits_for_approval(p)) {
            item.version = p.update_waits.empty() ? p.version : p.update_waits;
            item.why = Why::Waits;
        } else {
            continue;
        }
        items.push_back(std::move(item));
    }
    std::stable_sort(items.begin(), items.end(), [](const LookItem& a, const LookItem& b) { return a.why < b.why; });
    return items;
}

LookCounts look_counts(const Snapshot& snapshot) {
    LookCounts c;
    for (const LookItem& item : needs_look(snapshot)) {
        if (item.why == LookItem::Why::Waits) {
            ++c.waits;
            continue;
        }
        ++c.warned;
        c.bad = c.bad || item.why != LookItem::Why::Withdrawn;
    }
    return c;
}

bool list_would_approve(const OriginFacts& origin) {
    return origin.level == SourceLevel::Verified && !origin.standard && !origin.withdrawn && !origin.blocked;
}

std::vector<LookItem> listed_waiting(const Snapshot& snapshot) {
    std::vector<LookItem> items = needs_look(snapshot);
    std::erase_if(items, [&](const LookItem& item) {
        const PluginSnap& p = snapshot.plugins[item.index];
        return item.why != LookItem::Why::Waits || p.origin != Origin::FromMod || !list_would_approve(p.source);
    });
    return items;
}

const OriginFacts* warned_origin(const PluginSnap& p) {
    const OriginFacts* o = &p.source;
    if (p.origin == Origin::FromMod) {
        // Not approved: nothing of it loads at the next start. A first approval that
        // waits is named by its warning; a revocation made in this run resolves it.
        if (!p.approved) {
            const bool first = p.update_waits.empty() && !p.approved_in_effect && p.next.why == LoadState::Why::WaitsForApproval;
            return first && advises_against(p.source) ? &p.source : nullptr;
        }
        // An update waits: the approved copy loads, and the card speaks of the update.
        if (!p.update_waits.empty()) o = p.approved_source ? &*p.approved_source : nullptr;
    } else if (!p.saved.on) {
        return nullptr;  // disabled: it does not load at the next start
    }
    return o != nullptr && advises_against(*o) ? o : nullptr;
}

OriginFacts declared_origin(std::string_view repository, bool standard) {
    OriginFacts o;
    o.standard = standard;
    o.repository = repository_link(repository);
    o.level = o.repository.empty() ? SourceLevel::None : SourceLevel::Declared;
    return o;
}

OriginCase origin_case(const OriginFacts& o) {
    if (o.blocked) return OriginCase::Blocked;
    if (o.withdrawn) return o.withdrawn->kept ? OriginCase::WithdrawnKept : OriginCase::Withdrawn;
    if (o.standard) return OriginCase::Standard;
    if (!o.update_not_listed.empty()) return OriginCase::UpdateNotListed;
    if (o.level == SourceLevel::Verified) return OriginCase::Listed;
    if (o.level == SourceLevel::Declared && !repository_link(o.repository).empty()) return OriginCase::Declared;
    return OriginCase::NoSource;
}

bool advises_against(const OriginFacts& o) { return o.blocked.has_value() || o.withdrawn.has_value(); }

bool known_harmful(const OriginFacts& o) { return o.blocked.has_value() || (o.withdrawn && o.withdrawn->harmful); }

bool team_backs_claims(const OriginFacts& o) {
    const OriginCase which = origin_case(o);
    return which == OriginCase::Listed || which == OriginCase::Standard;
}

std::string repository_name(std::string_view repository) {
    for (const std::string_view host : {"https://github.com/", "https://www.github.com/"}) {
        if (!repository.starts_with(host)) continue;
        std::string_view rest = repository.substr(host.size());
        while (rest.ends_with('/')) rest.remove_suffix(1);
        if (rest.ends_with(".git")) rest.remove_suffix(4);
        // owner/repo, without a path below it.
        const std::size_t slash = rest.find('/');
        if (slash != std::string_view::npos) {
            const std::size_t second = rest.find('/', slash + 1);
            if (second != std::string_view::npos) rest = rest.substr(0, second);
        }
        if (!rest.empty()) return std::string(rest);
    }
    std::string_view rest = repository;
    if (rest.starts_with("https://")) rest.remove_prefix(8);
    while (rest.ends_with('/')) rest.remove_suffix(1);
    return std::string(rest);
}

std::string short_commit(std::string_view commit) { return std::string(commit.substr(0, std::min<std::size_t>(commit.size(), 7))); }

InGame module_in_game(const Snapshot& snapshot, const PluginSnap& plugin, const ModuleSnap& module) {
    if (!view(snapshot, plugin).in_this_game) return InGame::OffWithPlugin;
    if (!module.in_effect.on) return InGame::Off;
    if (kept_out(module.in_effect, module.changes_game, snapshot.game)) {
        return snapshot.game == Game::Ironman ? InGame::KeptOutOfIronman : InGame::KeptOutOfMultiplayer;
    }
    return InGame::Runs;
}

KeptOptIns kept_opt_ins(const ModuleSnap& module) {
    if (module.saved.on || !module.changes_game) return {};
    return {module.saved.allow_ironman && module.offers.ironman, module.saved.allow_multiplayer && module.offers.multiplayer};
}

PluginView view(const Snapshot& snapshot, const PluginSnap& plugin) {
    PluginView v;
    v.load = plugin.next;
    v.pending = pending_count(plugin);
    v.changed = static_cast<std::size_t>(std::count_if(plugin.settings.begin(), plugin.settings.end(), setting_changed));
    for (const PluginSnap& other : snapshot.plugins) {
        if (!other.saved.on) continue;
        if (std::find(other.requires_ids.begin(), other.requires_ids.end(), plugin.id) != other.requires_ids.end()) {
            v.needed_by.push_back(other.id);
        }
    }
    const bool own_opt_ins = plugin.modules.empty() && plugin.changes_game;
    const bool kept = own_opt_ins && kept_out(plugin.in_effect, true, snapshot.game);
    v.in_this_game = snapshot.game == Game::None ? v.load.loads : plugin.runs && !kept;
    // The overlay's game: a plugin that failed at this start says so first.
    const bool failed = snapshot.game != Game::None && plugin.failed;

    using W = LoadState::Why;
    using K = EntryLine::Kind;
    EntryLine& line = v.line;
    switch (v.load.why) {
        case W::CannotLoad: line.kind = K::CannotLoad; break;
        case W::WaitsForApproval: line.kind = K::WaitsForApproval; break;
        case W::Held: line.kind = K::Held; break;
        case W::Off: line.kind = K::Off; break;
        case W::NeedsPlugin: {
            line.kind = K::NeedsPlugin;
            const PluginSnap* missing = find_plugin(snapshot, v.load.missing);
            line.name = missing != nullptr ? missing->name : v.load.missing;
            break;
        }
        case W::NotInstalled:
            line.kind = K::NotInstalled;
            line.name = v.load.missing;
            break;
        case W::None: break;
    }
    if (failed) line.kind = K::Failed;
    if (line.kind == K::Summary && !plugin.update_waits.empty()) {
        line.kind = K::UpdateWaits;
        line.name = plugin.update_waits;
    }
    if (line.kind == K::Summary && kept) {
        line.kind = snapshot.game == Game::Ironman ? K::KeptOutOfIronman : K::KeptOutOfMultiplayer;
    }
    // The team's warning comes first, after a failure at this start (#644 point 13).
    const OriginFacts* warned = warned_origin(plugin);
    if (warned != nullptr && !failed) {
        if (known_harmful(*warned)) {
            line.kind = v.load.why == W::Held ? K::Held : K::Harmful;
        } else {
            line.kind = warned->withdrawn->kept ? K::WithdrawnKept : K::Withdrawn;
            line.withdrawal = warned->withdrawn->kind;
        }
    }
    line.modules = plugin.modules.size();
    line.modules_on = static_cast<std::size_t>(
        std::count_if(plugin.modules.begin(), plugin.modules.end(), [](const ModuleSnap& m) { return m.saved.on; }));
    line.settings = plugin.settings.size();
    line.changed = v.changed;
    line.changes_game = plugin.changes_game;

    switch (v.load.why) {
        case W::CannotLoad: v.glyph = Glyph::CannotLoad; break;
        case W::Held: v.glyph = Glyph::Harmful; break;
        case W::WaitsForApproval:
        case W::NeedsPlugin:
        case W::NotInstalled: v.glyph = Glyph::Attention; break;
        case W::Off: v.glyph = Glyph::Off; break;
        case W::None: v.glyph = !plugin.update_waits.empty() ? Glyph::Attention : kept ? Glyph::Off : Glyph::On; break;
    }
    if (failed) v.glyph = Glyph::CannotLoad;
    if (warned != nullptr && !failed) {
        v.glyph = known_harmful(*warned)                                ? Glyph::Harmful
                  : warned->withdrawn->kept                             ? Glyph::Kept
                  : warned->withdrawn->kind == WithdrawalKind::Security ? Glyph::WithdrawnSecurity
                                                                        : Glyph::Withdrawn;
    }
    v.needs_attention = v.glyph == Glyph::Attention || v.glyph == Glyph::CannotLoad || v.glyph == Glyph::Withdrawn ||
                        v.glyph == Glyph::WithdrawnSecurity || v.glyph == Glyph::Harmful;
    return v;
}

Where where(const Switches& s) {
    if (!s.on) return Where::Off;
    if (s.allow_ironman && s.allow_multiplayer) return Where::Everywhere;
    if (s.allow_ironman) return Where::PlusIronman;
    if (s.allow_multiplayer) return Where::PlusMultiplayer;
    return Where::Normal;
}

Switches with_where(Switches s, Where w) {
    if (w == Where::Off) {
        s.on = false;  // the opt-ins are kept while it is off
        return s;
    }
    s.on = true;
    s.allow_ironman = w == Where::PlusIronman || w == Where::Everywhere;
    s.allow_multiplayer = w == Where::PlusMultiplayer || w == Where::Everywhere;
    return s;
}

bool where_offered(const Offers& offers, Where w) {
    if ((w == Where::PlusIronman || w == Where::Everywhere) && !offers.ironman) return false;
    if ((w == Where::PlusMultiplayer || w == Where::Everywhere) && !offers.multiplayer) return false;
    return true;
}

const SettingSnap* profile_selector(const PluginSnap& plugin) {
    if (!plugin.profile.active()) return nullptr;
    for (const SettingSnap& s : plugin.settings) {
        if (s.name == plugin.profile.setting) return &s;
    }
    return nullptr;
}

bool under_profile(const PluginSnap& plugin) {
    const SettingSnap* s = profile_selector(plugin);
    return s != nullptr && s->saved != plugin.profile.custom_value;
}

std::vector<Edit> to_custom(const PluginSnap& plugin) {
    std::vector<Edit> out;
    if (!under_profile(plugin)) return out;
    for (const ModuleSnap& m : plugin.modules) out.push_back(switch_edit(plugin, m.id, Which::On, m.saved.on));
    Edit e;
    e.kind = Edit::Kind::ToCustom;
    e.plugin = plugin.id;
    out.push_back(std::move(e));
    return out;
}

namespace {

// A change of a module's switch or of a setting under a profile switches to
// Custom first (ADR 0015, point 11).
std::vector<Edit> custom_first(const PluginSnap& plugin, std::vector<Edit> edits) {
    const bool switches_custom = std::any_of(edits.begin(), edits.end(), [&](const Edit& e) {
        return (e.kind == Edit::Kind::Switch && !e.module.empty() && e.which == Which::On) ||
               (e.kind == Edit::Kind::Setting && e.setting != plugin.profile.setting);
    });
    if (edits.empty() || !switches_custom || !under_profile(plugin)) return edits;
    std::vector<Edit> out = to_custom(plugin);
    out.insert(out.end(), edits.begin(), edits.end());
    return out;
}

// Resets and Undo under a profile (ADR 0015): when the selector is not
// Custom once the edits are made, the profile gives the modules' switches
// and the settings, so the edits of those are left out.
std::vector<Edit> follow_profile(const PluginSnap& plugin, std::vector<Edit> edits) {
    const SettingSnap* selector = profile_selector(plugin);
    if (selector == nullptr) return edits;
    std::string final_value = selector->saved;
    for (const Edit& e : edits) {
        if (e.kind == Edit::Kind::Setting && e.setting == selector->name) final_value = e.value;
    }
    if (final_value == plugin.profile.custom_value) return edits;
    std::vector<Edit> out;
    for (Edit& e : edits) {
        const bool follows = (e.kind == Edit::Kind::Switch && !e.module.empty() && e.which == Which::On) ||
                             (e.kind == Edit::Kind::Setting && e.setting != selector->name);
        if (!follows) out.push_back(std::move(e));
    }
    return out;
}

}  // namespace

std::vector<Edit> set_where(const PluginSnap& plugin, std::string_view module, Where w) {
    std::vector<Edit> out;
    const ModuleSnap* m = module.empty() ? nullptr : find_module(plugin, module);
    if (!module.empty() && m == nullptr) return out;
    const Switches& from = m != nullptr ? m->saved : plugin.saved;
    switch_edits(plugin, module, from, with_where(from, w), out);
    return custom_first(plugin, std::move(out));
}

std::vector<Edit> set_switch(const PluginSnap& plugin, std::string_view module, Which which, bool on) {
    std::vector<Edit> out;
    const ModuleSnap* m = module.empty() ? nullptr : find_module(plugin, module);
    if (!module.empty() && m == nullptr) return out;
    if (field(m != nullptr ? m->saved : plugin.saved, which) != on) out.push_back(switch_edit(plugin, module, which, on));
    return custom_first(plugin, std::move(out));
}

std::vector<Edit> set_setting(const PluginSnap& plugin, std::string_view setting, std::string_view value) {
    std::vector<Edit> out;
    const SettingSnap* selector = profile_selector(plugin);
    if (selector != nullptr && selector->name == setting && value == plugin.profile.custom_value && selector->saved != value &&
        !plugin.profile.has_custom_set) {
        // Custom with no custom set starts from the profile (point 12).
        return to_custom(plugin);
    }
    for (const SettingSnap& s : plugin.settings) {
        if (s.name == setting && s.saved != value) out.push_back(setting_edit(plugin, s, std::string(value)));
    }
    return custom_first(plugin, std::move(out));
}

namespace {
void collect_chain(const Snapshot& snapshot, const PluginSnap& plugin, std::string_view needed_by, Chain& chain,
                   std::vector<std::string_view>& seen) {
    if (std::find(seen.begin(), seen.end(), plugin.id) != seen.end()) return;
    seen.push_back(plugin.id);
    for (const std::string& id : plugin.requires_ids) {
        const PluginSnap* dep = find_plugin(snapshot, id);
        if (dep == nullptr) {
            if (std::find(chain.missing.begin(), chain.missing.end(), id) == chain.missing.end()) chain.missing.push_back(id);
            continue;
        }
        collect_chain(snapshot, *dep, plugin.id, chain, seen);
    }
    if (!plugin.saved.on) chain.steps.push_back({plugin.id, std::string(needed_by)});
}
}  // namespace

Chain turn_on_chain(const Snapshot& snapshot, std::string_view id) {
    Chain chain;
    const PluginSnap* plugin = find_plugin(snapshot, id);
    if (plugin == nullptr) return chain;
    std::vector<std::string_view> seen;
    collect_chain(snapshot, *plugin, "", chain, seen);
    return chain;
}

std::vector<Edit> edits_of(const Snapshot& snapshot, const Chain& chain) {
    std::vector<Edit> out;
    for (const Chain::Step& step : chain.steps) {
        if (const PluginSnap* p = find_plugin(snapshot, step.id)) out.push_back(switch_edit(*p, "", Which::On, true));
    }
    return out;
}

std::string apply_in_order(const std::vector<Edit>& edits, OnRefusal on_refusal,
                           const std::function<std::string(const Edit&)>& write) {
    std::string first;
    for (const Edit& e : edits) {
        std::string error = write(e);
        if (error.empty()) continue;
        if (first.empty()) first = std::move(error);
        if (on_refusal == OnRefusal::Stop) break;
    }
    return first;
}

std::vector<Edit> reset_setting(const PluginSnap& plugin, std::string_view setting) {
    std::vector<Edit> out;
    for (const SettingSnap& s : plugin.settings) {
        if (s.name == setting && setting_changed(s)) out.push_back(setting_edit(plugin, s, s.default_value));
    }
    return follow_profile(plugin, std::move(out));
}

std::size_t changed_module_settings(const PluginSnap& plugin, std::string_view module) {
    return static_cast<std::size_t>(std::count_if(plugin.settings.begin(), plugin.settings.end(), [&](const SettingSnap& s) {
        return s.module == module && setting_changed(s);
    }));
}

std::string repository_link(std::string_view repository) {
    return repository.starts_with("https://") ? std::string(repository) : std::string();
}

std::vector<Edit> reset_module_settings(const PluginSnap& plugin, std::string_view module) {
    std::vector<Edit> out;
    for (const SettingSnap& s : plugin.settings) {
        if (s.module == module && !s.locked && setting_changed(s)) out.push_back(setting_edit(plugin, s, s.default_value));
    }
    return follow_profile(plugin, std::move(out));
}

std::vector<Edit> reset_plugin(const PluginSnap& plugin) {
    std::vector<Edit> out;
    for (const SettingSnap& s : plugin.settings) {
        if (!s.locked && setting_changed(s)) out.push_back(setting_edit(plugin, s, s.default_value));
    }
    for (const ModuleSnap& m : plugin.modules) {
        switch_edits(plugin, m.id, m.saved, Switches{m.default_on, false, false}, out);
    }
    Switches plugin_default = plugin.saved;  // never the plugin's own switch
    plugin_default.allow_ironman = false;
    plugin_default.allow_multiplayer = false;
    switch_edits(plugin, "", plugin.saved, plugin_default, out);
    return follow_profile(plugin, std::move(out));
}

std::vector<Edit> undo_pending(const PluginSnap& plugin) {
    std::vector<Edit> out;
    switch_edits(plugin, "", plugin.saved, plugin.in_effect, out);
    for (const ModuleSnap& m : plugin.modules) switch_edits(plugin, m.id, m.saved, m.in_effect, out);
    for (const SettingSnap& s : plugin.settings) {
        if (!s.locked && setting_pending(s)) out.push_back(setting_edit(plugin, s, s.in_effect));
    }
    return follow_profile(plugin, std::move(out));
}

std::vector<Edit> undo_pending(const Snapshot& snapshot) {
    std::vector<Edit> out;
    for (std::size_t i = 0; i < snapshot.plugins.size(); ++i) {
        if (!first_of_id(snapshot, i)) continue;  // the same files as the first entry of its id
        std::vector<Edit> mine = undo_pending(snapshot.plugins[i]);
        out.insert(out.end(), mine.begin(), mine.end());
    }
    return out;
}

Match find(const PluginSnap& plugin, std::string_view query) {
    Match m;
    if (query.empty() || contains(plugin.name, query) || contains(plugin.id, query)) {
        m.where = Match::Where::Name;
        return m;
    }
    for (const ModuleSnap& mod : plugin.modules) {
        if (contains(mod.name, query)) {
            m.modules.push_back(mod.id);
            if (m.where == Match::Where::None) {
                m.where = Match::Where::Module;
                m.what = mod.name;
            }
        }
    }
    for (const SettingSnap& s : plugin.settings) {
        if (contains(s.label, query) || contains(s.description, query)) {
            m.settings.push_back(s.name);
            if (m.where == Match::Where::None) {
                m.where = Match::Where::Setting;
                m.what = s.label;
            }
        }
    }
    return m;
}

bool has_chip(const Snapshot& snapshot, const PluginSnap& plugin, Chip chip) {
    switch (chip) {
        case ChipNone: return true;
        case ChipChangesGame: return plugin.changes_game;
        case ChipPending: return pending_count(plugin) > 0;
        case ChipChanged:
            return std::any_of(plugin.settings.begin(), plugin.settings.end(), setting_changed);
        case ChipAttention: return view(snapshot, plugin).needs_attention;
        case ChipOff: return plugin.next.why == LoadState::Why::Off;
    }
    return false;
}

bool passes(const Snapshot& snapshot, const PluginSnap& plugin, std::string_view query, unsigned chips) {
    if (find(plugin, query).where == Match::Where::None) return false;
    for (const Chip chip : {ChipAttention, ChipChangesGame, ChipChanged, ChipPending, ChipOff}) {
        if ((chips & chip) != 0 && !has_chip(snapshot, plugin, chip)) return false;
    }
    return true;
}

std::size_t chip_count(const Snapshot& snapshot, Chip chip) {
    return static_cast<std::size_t>(std::count_if(snapshot.plugins.begin(), snapshot.plugins.end(),
                                                  [&](const PluginSnap& p) { return has_chip(snapshot, p, chip); }));
}

SectionCounts section_counts(const Snapshot& snapshot, Origin origin) {
    SectionCounts c;
    for (const PluginSnap& p : snapshot.plugins) {
        if (p.origin != origin) continue;
        ++c.plugins;
        const PluginView v = view(snapshot, p);
        c.attention += v.glyph == Glyph::Attention ? 1 : 0;
        c.cannot_load += v.glyph == Glyph::CannotLoad ? 1 : 0;
        c.withdrawn += v.glyph == Glyph::Withdrawn || v.glyph == Glyph::WithdrawnSecurity ? 1 : 0;
        c.harmful += v.glyph == Glyph::Harmful ? 1 : 0;
        c.waits_for_approval += waits_for_approval(p) ? 1 : 0;
    }
    return c;
}

SettingsLayout settings_layout(const PluginSnap& plugin, std::string_view module) {
    std::vector<std::size_t> shown;
    std::vector<std::size_t> advanced;
    for (std::size_t i = 0; i < plugin.settings.size(); ++i) {
        if (plugin.settings[i].module != module || plugin.settings[i].selector) continue;  // the selector heads the plugin
        (plugin.settings[i].advanced ? advanced : shown).push_back(i);
    }
    const auto ordered = [&](const std::vector<std::size_t>& indices) {
        std::vector<std::string_view> groups;
        for (const std::size_t i : indices) groups.push_back(plugin.settings[i].group);
        std::vector<std::size_t> out;
        for (const std::size_t position : settings_display_order(groups)) out.push_back(indices[position]);
        return out;
    };
    return {ordered(shown), ordered(advanced)};
}

std::vector<ModuleGroup> module_groups(const PluginSnap& plugin) {
    std::vector<ModuleGroup> out;
    for (std::size_t i = 0; i < plugin.modules.size(); ++i) {
        const ModuleSnap& m = plugin.modules[i];
        auto it = std::find_if(out.begin(), out.end(), [&](const ModuleGroup& g) { return g.name == m.group; });
        if (it == out.end()) {
            out.push_back({m.group, {}, 0});
            it = out.end() - 1;
        }
        it->modules.push_back(i);
        it->on += m.saved.on ? 1 : 0;
    }
    // Modules without a group come first, as settings without one do.
    std::stable_partition(out.begin(), out.end(), [](const ModuleGroup& g) { return g.name.empty(); });
    return out;
}

}  // namespace anvil::ui
