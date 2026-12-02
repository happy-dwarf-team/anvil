#include "ui/list_origin.hpp"

#include "core/semver.hpp"

namespace anvil::ui {

namespace {

WithdrawalKind kind_of(trusted::WithdrawalKind kind) {
    switch (kind) {
        case trusted::WithdrawalKind::Security: return WithdrawalKind::Security;
        case trusted::WithdrawalKind::Crash: return WithdrawalKind::Crash;
        case trusted::WithdrawalKind::Gameplay: return WithdrawalKind::Gameplay;
        case trusted::WithdrawalKind::Other: break;
    }
    return WithdrawalKind::Other;
}

}  // namespace

OriginFacts origin_of(const trusted::HashFacts& facts, std::string_view hash, const KeptHashes& kept) {
    OriginFacts o;
    o.hash = std::string(hash);
    o.standard = facts.source.standard;
    o.repository = facts.source.repository;
    o.commit = facts.source.commit;
    switch (facts.source.level) {
        case trusted::Level::Verified: o.level = SourceLevel::Verified; break;
        case trusted::Level::Declared: o.level = SourceLevel::Declared; break;
        case trusted::Level::None: o.level = SourceLevel::None; break;
    }
    if (facts.source.basis) o.basis = *facts.source.basis == trusted::Basis::Baseline ? ListBasis::Baseline : ListBasis::Reviewed;
    if (facts.withdrawn) {
        o.withdrawn = Withdrawal{facts.withdrawn->date, kind_of(facts.withdrawn->kind), facts.withdrawn->reason,
                                 !o.hash.empty() && kept.contains(o.hash)};
    }
    if (facts.blocked) o.blocked = Blocked{facts.blocked->date, facts.blocked->reason};
    return o;
}

bool list_warns_about_id(const trusted::List& list, std::string_view id) {
    for (const trusted::BlockedHash& b : list.blocked) {
        if (b.game == trusted::kGame && b.id == id) return true;
    }
    for (const trusted::ListedPlugin& p : list.plugins) {
        if (p.game != trusted::kGame || p.id != id) continue;
        for (const trusted::ListedVersion& v : p.versions) {
            if (v.withdrawn) return true;
        }
    }
    return false;
}

std::string newer_listed(const trusted::List& list, std::string_view id, std::string_view version) {
    const std::optional<Version> current = Version::parse(version);
    if (!current) return {};
    std::optional<Version> best;
    std::string best_text;
    for (const trusted::ListedPlugin& p : list.plugins) {
        if (p.game != trusted::kGame || p.id != id) continue;
        for (const trusted::ListedVersion& v : p.versions) {
            const std::optional<Version> listed = Version::parse(v.version);
            if (v.withdrawn || !listed || !(*current < *listed)) continue;
            if (!best || *best < *listed) {
                best = listed;
                best_text = v.version;
            }
        }
    }
    return best_text;
}

std::string newest_date(const trusted::List& list) {
    std::string newest;
    const auto see = [&](const std::string& date) {
        if (date > newest) newest = date;
    };
    for (const trusted::ListedPlugin& p : list.plugins) {
        for (const trusted::ListedVersion& v : p.versions) {
            see(v.listed);
            if (v.withdrawn) see(v.withdrawn->date);
        }
    }
    for (const trusted::BlockedHash& b : list.blocked) see(b.date);
    return newest.substr(0, 10);
}

}  // namespace anvil::ui
