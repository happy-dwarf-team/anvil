#include "core/holds.hpp"

#include "core/plugin_id.hpp"

#include <algorithm>
#include <memory>
#include <set>

namespace anvil {

HoldMarks marks_of(const trusted::List& list) {
    return {[&list](std::string_view hash) { return list.harmful(hash); },
            [&list](std::string_view hash) { return list.cleared(hash); }};
}

HoldMarks marks_of(std::vector<trusted::HashMark> marks) {
    const auto shared = std::make_shared<const std::vector<trusted::HashMark>>(std::move(marks));
    const auto find = [shared](std::string_view hash) -> const trusted::HashMark* {
        for (const trusted::HashMark& e : *shared) {
            if (e.hash == hash) return &e;
        }
        return nullptr;
    };
    return {[find](std::string_view hash) {
                const trusted::HashMark* e = find(hash);
                return e != nullptr ? e->harmful : std::nullopt;
            },
            [find](std::string_view hash) {
                const trusted::HashMark* e = find(hash);
                return e != nullptr ? e->cleared : std::nullopt;
            }};
}

namespace {

const HoldablePlugin* plugin_with(const std::vector<HoldablePlugin>& plugins, std::string_view hash) {
    for (const HoldablePlugin& p : plugins) {
        if (!p.hash.empty() && p.hash == hash) return &p;
    }
    return nullptr;
}

// "free-ducats 1.0.2 from mod 'Free Ducats'", "free-ducats" without a version.
std::string named(std::string_view id, std::string_view version, std::string_view mod_name) {
    std::string out(id);
    if (!version.empty()) out += " " + std::string(version);
    if (!mod_name.empty()) out += " from mod '" + std::string(mod_name) + "'";
    return out;
}

}  // namespace

HoldsPlan plan_holds(const std::vector<Hold>& holds, const std::vector<HoldablePlugin>& holding,
                     const std::vector<std::string>& kept, const HoldMarks& marks, std::string_view now) {
    HoldsPlan plan;
    std::set<std::string> unhashed_ids;
    for (const HoldablePlugin& p : holding) {
        if (p.hash.empty()) unhashed_ids.insert(p.id);
    }
    const std::set<std::string> kept_hashes(kept.begin(), kept.end());
    for (const Hold& h : holds) {
        const HoldablePlugin* plugin = plugin_with(holding, h.hash);
        if (const std::optional<trusted::Cleared> cleared = marks.cleared ? marks.cleared(h.hash) : std::nullopt) {
            HoldChange c;
            c.hold = h;
            c.cleared = cleared;
            if (plugin != nullptr) {
                c.version = plugin->version;
                c.mod_name = plugin->mod_name;
            }
            plan.lifted.push_back(std::move(c));
            continue;
        }
        if (plugin == nullptr && !kept_hashes.contains(h.hash) && !unhashed_ids.contains(h.id)) {
            plan.dropped.push_back(h);
            continue;
        }
        plan.holds.push_back(h);
    }
    for (const HoldablePlugin& p : holding) {
        if (p.hash.empty() || !marks.harmful || !is_valid_plugin_id(p.id)) continue;
        const bool named_already = std::any_of(holds.begin(), holds.end(), [&](const Hold& h) { return h.hash == p.hash; }) ||
                                   std::any_of(plan.added.begin(), plan.added.end(),
                                               [&](const HoldChange& c) { return c.hold.hash == p.hash; });
        if (named_already) continue;
        const std::optional<trusted::HarmfulMark> mark = marks.harmful(p.hash);
        if (!mark) continue;
        HoldChange c;
        c.hold.id = p.id;
        c.hold.hash = p.hash;
        c.hold.since = std::string(now);
        c.hold.why = trusted::why_name(mark->why);
        c.version = p.version;
        c.mod_name = p.mod_name;
        c.mark = mark;
        plan.holds.push_back(c.hold);
        plan.added.push_back(std::move(c));
    }
    return plan;
}

bool update_holds(const std::filesystem::path& trust_file, const std::vector<HoldablePlugin>& holding,
                  const HoldMarks& marks, HoldsPlan& plan, std::string& error) {
    const TrustFile trust = read_trust(trust_file);
    plan = {};
    if (!trust.error.empty()) {
        error = "trust.toml does not parse (line " + std::to_string(trust.line) + ": " + trust.error +
                "): Anvil writes no hold into it until it is fixed";
        return false;
    }
    std::vector<std::string> kept;
    for (const TrustEntry& e : trust.entries) kept.push_back(e.hash);
    plan = plan_holds(trust.holds, holding, kept, marks, utc_now());
    if (!plan.changed()) return true;
    return write_holds(trust_file, plan.holds, error);
}

bool set_overruled(const std::filesystem::path& trust_file, const Overrule& o, std::string& error) {
    const TrustFile trust = read_trust(trust_file);
    if (!trust.error.empty()) {
        error = "trust.toml does not parse (line " + std::to_string(trust.line) + "): " + trust.error;
        return false;
    }
    std::vector<Hold> holds = trust.holds;
    const auto it = std::find_if(holds.begin(), holds.end(), [&](const Hold& h) { return h.hash == o.hash; });
    if (it == holds.end()) {
        if (!o.overrule) return true;  // nothing holds it
        Hold h;
        h.id = o.id;
        h.hash = o.hash;
        h.since = utc_now();
        h.why = o.why;
        h.overruled = h.since;
        holds.push_back(std::move(h));
    } else if (o.overrule) {
        if (!it->overruled.empty()) return true;
        it->overruled = utc_now();
    } else {
        if (it->overruled.empty()) return true;
        it->overruled.clear();
    }
    return write_holds(trust_file, holds, error);
}

std::string hold_added_line(const HoldChange& c) {
    std::string line = "team's list: " + named(c.hold.id, c.version, c.mod_name) +
                       " is held from the next start: the Anvil team's list marks this version as harmful";
    if (c.mark) {
        line += " (" + c.hold.why + " on " + c.mark->date;
        if (!c.mark->reason.empty()) line += ": " + c.mark->reason;
        line += ")";
    }
    return line;
}

std::string hold_lifted_line(const HoldChange& c) {
    std::string line = "team's list: the Anvil team took back its mark on " + named(c.hold.id, c.version, c.mod_name);
    if (c.cleared) {
        line += " on " + c.cleared->date;
        if (!c.cleared->reason.empty()) line += " (" + c.cleared->reason + ")";
    }
    line += "; its hold is lifted";
    if (!c.hold.overruled.empty()) line += " (the player had overruled it)";
    line += ", so from the next start it loads as it did before the mark";
    return line;
}

std::string hold_dropped_line(const Hold& h) {
    return "trust.toml: the hold of " + h.id + " (" + h.hash.substr(0, 12) +
           "...) goes: no approval and no plugin in anvil/plugins has that folder hash any more";
}

}  // namespace anvil
