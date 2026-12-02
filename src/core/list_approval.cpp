#include "list_approval.hpp"

namespace anvil {

ListSkip list_hash_skip(std::string_view hash, const trusted::List& list) {
    if (list.blocked_hash(hash) != nullptr) return ListSkip::Blocked;
    if (!list.listed(hash)) return ListSkip::NotListed;
    if (list.withdrawn(hash) != nullptr) return ListSkip::Withdrawn;
    return ListSkip::None;
}

ListSkip list_skip(const ModPlugin& plugin, const std::optional<Binding>& binding, const trusted::List& list,
                   const ListDeclinedFile& declined) {
    const ListSkip skip = list_eligible(plugin, binding, declined);
    return skip != ListSkip::None ? skip : list_hash_skip(plugin.hash, list);
}

ListApprovalRun approve_from_list(const std::filesystem::path& anvil_dir, const std::vector<ModPlugin>& plugins,
                                  const trusted::List& list, const BindingOf& binding, const KeepHashOf& keep_hash) {
    ListApprovalRun run;
    const ListDeclinedFile declined = read_list_declined(anvil_dir);
    if (!declined.error.empty()) {
        run.error = "anvil/data/anvil/list-declined.toml does not parse (" + declined.error +
                    "), so the team's list approves nothing; fix or remove it";
        return run;
    }
    for (std::size_t i = 0; i < plugins.size(); ++i) {
        const ModPlugin& p = plugins[i];
        if (list_skip(p, binding(p.id), list, declined) != ListSkip::None) continue;
        ListApproved a;
        a.index = i;
        a.id = p.id;
        a.version = p.manifest ? p.manifest->version.to_string() : std::string();
        a.mod_name = p.mod.name;
        a.hash = p.hash;
        if (approve_mod_plugin(anvil_dir, p, p.hash, keep_hash(p.id), a.error, ApprovedBy::List)) {
            run.approved.push_back(std::move(a));
        } else {
            run.failed.push_back(std::move(a));
        }
    }
    return run;
}

std::optional<Binding> binding_in(const TrustFile& trust, const std::string& id) {
    const TrustEntry* e = trust.find(id);
    if (e == nullptr) return std::nullopt;
    return Binding{e->mod, e->hash};
}

std::string list_approval_line(const ListApproved& a) {
    const std::string label =
        a.id + " " + a.version + " from mod '" + a.mod_name + "' (hash " + a.hash.substr(0, 12) + ")";
    if (a.error.empty()) return "the team's list approved " + label;
    return "the team's list cannot approve " + label + ": " + a.error;
}

}  // namespace anvil
