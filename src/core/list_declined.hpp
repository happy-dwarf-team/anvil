#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// anvil/data/anvil/list-declined.toml (ADR 0016 point 19, design §14.2): the
// plugins the player revoked, by id and mod, which the team's list does not
// approve from that mod again until the player approves one by hand. Read and
// written only by the Manager and, for anvil-overlay, the core's anvil.control
// under ADR 0013's one-writer rule; the loader and an older Anvil never read it.
//
// Also the half of "what the list acts on" (design §14.1) that needs no list:
// list_eligible. The core answers it for the overlay through anvil.control
// without linking the list's reader, which version.dll never holds (§14.2);
// list_approval.hpp adds the list's half.
namespace anvil {

struct ModPlugin;

struct ListDeclined {
    std::string id;
    std::string mod;  // the descriptor as dlc_load.json lists it, as trust.toml's `mod`
};

struct ListDeclinedFile {
    std::vector<ListDeclined> entries;
    // The file does not parse: the list approves nothing (it cannot know the
    // player's refusals), and Anvil does not overwrite it.
    std::string error;
    bool found = false;

    bool holds(std::string_view id, std::string_view mod) const;
};

// anvil/data/anvil/list-declined.toml below `anvil_dir`.
std::filesystem::path list_declined_path(const std::filesystem::path& anvil_dir);

// [[plugin]] tables with `id` and `mod`; any other key, or a plugin id that is
// not one, is an error. A missing file is an empty one.
ListDeclinedFile parse_list_declined(std::string_view text);
ListDeclinedFile read_list_declined(const std::filesystem::path& anvil_dir);

// The file as Anvil writes it: a comment, then the entries by id and mod.
std::string list_declined_text(std::vector<ListDeclined> entries);

// Records that the player revoked `id` from `mod` (a revocation of a version
// that is not withdrawn). Already recorded is true. False with `error` when
// the file does not parse or cannot be written; it is then unchanged.
bool add_list_declined(const std::filesystem::path& anvil_dir, std::string_view id, std::string_view mod,
                       std::string& error);
// Removes the record of `id` from `mod` (the player approved it by hand). No
// record, or a file that does not parse (which approves nothing anyway, and is
// left alone), is true; false with `error` when it cannot be written.
bool remove_list_declined(const std::filesystem::path& anvil_dir, std::string_view id, std::string_view mod,
                          std::string& error);

// trust.toml's approval of an id as it stands now: the mod it binds the id to
// and the hash. The Manager reads it from the file; the core's anvil.control
// from the approvals of this process.
struct Binding {
    std::string mod;
    std::string hash;
};

// Why the team's list leaves a plugin alone; None when it approves it.
enum class ListSkip {
    None,
    NotEligible,     // shadowed, a conflict, invalid, or cannot be approved now
    BoundElsewhere,  // the player bound the id to another mod
    Approved,        // this hash is already the approved one
    Declined,        // the player revoked it from this mod (list-declined.toml)
    Blocked,         // known to be harmful
    NotListed,       // the hash is not on the list
    Withdrawn,       // listed, but withdrawn
};
const char* skip_name(ListSkip skip);  // "not-eligible", "bound-elsewhere", ...

// The half of design §14.1's "What it acts on" that needs no list: the list
// acts only on a plugin that is pending with no approval of its id, or an
// update in the mod the id is bound to (`binding`: the approval now; nullopt
// for none); never on a shadowed, conflicting or invalid one, nor on one the
// player declined from this mod. None means the list approves it when its hash
// is listed and not withdrawn or blocked (list_skip in list_approval.hpp).
ListSkip list_eligible(const ModPlugin& plugin, const std::optional<Binding>& binding, const ListDeclinedFile& declined);

}  // namespace anvil
