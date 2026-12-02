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
// hashed only when the list names its id in a withdrawn version or a block.
bool list_warns_about_id(const trusted::List& list, std::string_view id);

// A version of `id` on the list that is newer than `version` and not
// withdrawn; "" for none (the overlay's "Update it in Anvil Manager").
std::string newer_listed(const trusted::List& list, std::string_view id, std::string_view version);

// The newest date a copy holds (a listing, a withdrawal or a block): the
// "Withdrawals after {date} aren't checked" of a `schema` bump; "" for none.
std::string newest_date(const trusted::List& list);

}  // namespace anvil::ui
