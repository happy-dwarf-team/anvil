#pragma once

#include "list_declined.hpp"
#include "mod_plugins.hpp"
#include "trusted_list.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Approvals by the team's list (ADR 0016 points 17-20, design §14.1, "The team's
// list"): which plugins from mods a list fetched under the opt-in approves, and
// approving them through approve_mod_plugin as the player's click does, with
// `by = "list"`. The Manager runs it at its start and when the player turns the
// opt-in on. anvil-overlay asks the core's anvil.control for list_eligible and
// checks the hash against its own list; the loader never reads the list.
namespace anvil {

// The list's half of "What it acts on": Blocked, NotListed or Withdrawn for a
// hash the list does not approve; None for a listed hash that is neither.
ListSkip list_hash_skip(std::string_view hash, const trusted::List& list);

// Both halves: list_eligible, then list_hash_skip.
ListSkip list_skip(const ModPlugin& plugin, const std::optional<Binding>& binding, const trusted::List& list,
                   const ListDeclinedFile& declined);

// One plugin the list approved, or failed to approve.
struct ListApproved {
    std::size_t index = 0;  // in the plugins handed over
    std::string id;
    std::string version;    // plugin.toml's
    std::string mod_name;
    std::string hash;
    std::string error;      // "" when approved
};

struct ListApprovalRun {
    std::vector<ListApproved> approved;
    std::vector<ListApproved> failed;
    // Why nothing was considered: list-declined.toml does not parse (the list
    // cannot know the player's refusals, so it approves nothing). "" otherwise.
    std::string error;
};

// Approves, with `by = "list"`, every plugin of `plugins` that list_skip
// lets through. `binding(id)` gives trust.toml's approval of an id now;
// `keep_hash(id)` the copy the running game loaded ("" when none), which the
// approval keeps. Each approval re-reads trust.toml and checks the folder's
// hash again (approve_mod_plugin), so a folder that changed since it was
// hashed fails rather than being approved.
using BindingOf = std::function<std::optional<Binding>(const std::string& id)>;
using KeepHashOf = std::function<std::string(const std::string& id)>;
ListApprovalRun approve_from_list(const std::filesystem::path& anvil_dir, const std::vector<ModPlugin>& plugins,
                                  const trusted::List& list, const BindingOf& binding, const KeepHashOf& keep_hash);

// The binding of trust.toml's entry for `id` (nullopt for none): the Manager's
// BindingOf, from the file it read.
std::optional<Binding> binding_in(const TrustFile& trust, const std::string& id);

// The anvil.log line of one list approval or failure (English).
std::string list_approval_line(const ListApproved& a);

}  // namespace anvil
