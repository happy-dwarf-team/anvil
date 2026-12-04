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
                                 !o.hash.empty() && kept.contains(o.hash), facts.withdrawn->harmful};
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

namespace {

// A repository's address for comparison: case, a trailing slash and ".git" do not tell two apart.
std::string folded_repository(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    while (out.ends_with('/')) out.pop_back();
    if (out.ends_with(".git")) out.resize(out.size() - 4);
    return out;
}

}  // namespace

const trusted::ListedPlugin* imitated_listed(const trusted::List& list, std::string_view id, std::string_view repository,
                                             std::string_view workshop_id, std::string_view hash) {
    if (!hash.empty() && list.listed(hash)) return nullptr;  // the listed bytes
    const std::string declared = folded_repository(repository);
    for (const trusted::ListedPlugin& p : list.plugins) {
        if (p.game != trusted::kGame || p.workshop.empty()) continue;
        const bool claims = p.id == id || (!declared.empty() && folded_repository(p.repository) == declared);
        if (claims && p.workshop != workshop_id) return &p;
    }
    return nullptr;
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
