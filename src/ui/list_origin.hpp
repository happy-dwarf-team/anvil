// What the team's list says of a folder hash (core/trusted_list.hpp), as the
// view model's OriginFacts (plugin_model.hpp), for both apps (ADR 0016; design
// §14.2): the source level, a withdrawal (with whether the player kept it, from
// withdrawn-kept.txt) and a block.
#pragma once

#include "core/trusted_list.hpp"
#include "ui/plugin_model.hpp"

#include <set>
#include <string>
#include <string_view>

namespace anvil::ui {

using KeptHashes = std::set<std::string, std::less<>>;

OriginFacts origin_of(const trusted::HashFacts& facts, std::string_view hash, const KeptHashes& kept);

// The overlay's lazy hashing (design §14.2, "Source levels"): a local plugin is
// hashed only when the list names its id, in a version (listed or withdrawn) or
// in a block. Without its hash the card has only the declared source, which
// would call a listed plugin "Not on the team's list".
bool list_names_id(const trusted::List& list, std::string_view id);

// A version of `id` on the list that is newer than `version` and not
// withdrawn; "" for none (the overlay's "Update it in Anvil Manager").
std::string newer_listed(const trusted::List& list, std::string_view id, std::string_view version);

// The listed plugin that a plugin from a mod presents itself as, by its id or
// by plugin.toml's `repository`, when the mod is not the Workshop item the list
// names for that plugin and its files are no version on the list; nullptr
// otherwise. A plugin.toml says what it likes, so this is what an approval
// prompt can check it against, also where there is no catalog (the overlay).
// `workshop_id` is "" for a local mod. An entry that names no Workshop item
// says nothing of where the plugin comes from, and a listed hash is the
// listed bytes whatever mod holds them (ADR 0016 point 19): neither is a claim.
const trusted::ListedPlugin* imitated_listed(const trusted::List& list, std::string_view id, std::string_view repository,
                                             std::string_view workshop_id, std::string_view hash);

// The newest date a copy holds (a listing, a withdrawal or a block): the
// "Withdrawals after {date} aren't checked" of a `schema` bump; "" for none.
std::string newest_date(const trusted::List& list);

}  // namespace anvil::ui
