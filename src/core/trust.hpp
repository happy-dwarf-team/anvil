#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace anvil {

// One approval in anvil/trust.toml (design §14): the plugin id bound to the
// mod that provides it, and the folder hash the player approved.
struct TrustEntry {
    std::string id;
    std::string version;      // plugin.toml's version at the approval, for the player
    std::string mod;          // the mod's descriptor as dlc_load.json lists it ("mod/ugc_123.mod")
    std::string mod_name;
    std::string workshop_id;  // "" for a local mod
    std::string hash;         // hash_plugin_folder, lower-case hex
    std::string approved;     // UTC, "2026-10-20T18:05:11Z"
    std::string by;           // "list" when the team's list approved it (ADR 0016; list_approved_file); "" when the player did
    uint32_t line = 0;       // of its [[plugin]] table
};

// A hold in anvil/trust.toml (ADR 0016 A2): a copy of the team's list that
// may hold (the built-in copy, or a fetched one whose signature verifies)
// marks this folder hash harmful. The loader does not load a plugin whose
// folder hash a hold names unless the player overruled it in the Manager
// (A4). The Manager and anvil-overlay write holds; the loader only reads them.
struct Hold {
    std::string id;         // for display and to find a local plugin; the hash decides
    std::string hash;       // hash_plugin_folder, lower-case hex
    std::string since;      // UTC, when this game folder first held it
    std::string why;        // "blocked", or "withdrawn" (a withdrawal marked harmful)
    std::string overruled;  // UTC, when the player chose to load it anyway; "" while it holds
    uint32_t line = 0;      // of its [[held]] table

    bool holds() const { return overruled.empty(); }
};

struct TrustFile {
    std::vector<TrustEntry> entries;  // at most one per id
    std::vector<Hold> holds;          // at most one per hash
    // The file does not parse (or breaks the schema): no plugin from a mod is
    // approved, and Anvil does not write the file until it is fixed or removed.
    std::string error;
    uint32_t line = 0;
    bool found = false;

    const TrustEntry* find(std::string_view id) const;
    const Hold* hold(std::string_view hash) const;  // nullptr: no hold names this hash
    bool holds_id(std::string_view id) const;      // a hold names this id
};

// The format of trust.toml this Anvil reads and writes. A file may say
// `format = N`; none is format 1, which Anvil writes without the key so that
// an older Anvil still reads it. A later format writes the key, and this
// Anvil then reports "update Anvil" instead of its first unknown key.
inline constexpr int64_t kTrustFormat = 1;

// Which approvals of trust.toml are the team's list's, one per line as "<id> <hash> <approved>":
// anvil/data/anvil/list-approved.txt, beside `trust_file`'s folder. It is not in trust.toml, whose older
// readers (Anvil before 1.29) refuse a key they do not know and then load no plugin from a mod. A missing
// or damaged file only shows an approval as the player's: either way the plugin loads.
std::filesystem::path list_approved_file(const std::filesystem::path& trust_file);

// An optional `format` (above), [[plugin]] tables with every key above but the optional `by`, which may only
// be "list" and which only builds before 1.29.0 wrote (approved: an offset date-time in UTC), and [[held]]
// tables (Hold: since and the optional overruled
// in UTC, why "blocked" or "withdrawn"); an unknown key, a missing one, an id that is not a plugin id, a hash
// that is not 64 hex digits, the same id approved twice or the same hash held twice is an error. A file that
// does not parse approves nothing and holds nothing.
TrustFile parse_trust_text(std::string_view text);
// parse_trust_text of `file`, and `by` from list_approved_file.
TrustFile read_trust(const std::filesystem::path& file);

// The file as Anvil writes it: a comment, then the entries by id (without
// `by`), then the holds by id and hash.
std::string trust_text(std::vector<TrustEntry> entries, std::vector<Hold> holds = {});

// Writes `entries` atomically, with the holds the file has, after
// list_approved_file where that changes. Refuses (false,
// `error`) when the file on disk does not parse, so a hand edit with a
// mistake is never overwritten.
bool write_trust(const std::filesystem::path& file, const std::vector<TrustEntry>& entries, std::string& error);

// Writes `holds` atomically, with the approvals the file has; refuses as
// write_trust does (ADR 0016 A2).
bool write_holds(const std::filesystem::path& file, const std::vector<Hold>& holds, std::string& error);

// The current time in UTC, as `approved` holds it.
std::string utc_now();

}  // namespace anvil
