#pragma once

#include "core/trusted_list.hpp"

#include <anvil/anvil_plugin.h>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::manager {

// The team's list (ADR 0016, design §14.2 and §19): catalog/trusted.json on
// main, from the catalog's host. Without the opt-in the Manager reads it
// together with the catalog, under the release check's consent at its start
// and on the player's click on "Get the current list". A list read this way
// becomes the freshest copy (trusted::run_copies()), which shows source levels
// and warns; it approves nothing. With the opt-in Approve from the team's list
// (`trusted_list` in anvil.toml) the Manager also reads it alone, at its start
// and when the player turns the opt-in on, and only that list approves.
// The request is trusted::catalog_fetch_path(CatalogFile::Trusted): the signed
// envelope once this build knows a signing key (ADR 0021), the plain file before.
// The list keeps at most 10 versions per plugin that are not withdrawn and
// every withdrawn one; a few MiB is far beyond any real copy.
inline constexpr size_t kMaxTeamListBytes = 4u << 20;

// What one request for the list brought.
struct TeamListFetch {
    std::optional<std::string> body;  // the reply, when GitHub answered 200
    std::string error;                // why there is none, in the player's language
    std::string english_error;        // the same in English, for anvil.log
};

// The consent the request rode on (design §19).
enum class TeamListConsent {
    ReleaseCheck,    // at the Manager's start, with the release check on
    GetCurrentList,  // the player's click on "Get the current list"
    OptIn,           // at the Manager's start, with Approve from the team's list on
    TurnOn,          // the player turned Approve from the team's list on
};
// Whether a list read under `consent` approves (the opt-in's) or only shows
// and warns.
bool approves(TeamListConsent consent);

// What the Manager makes of a request: whether the copy in use changed, the
// reason for the From mods line when it did not, and the anvil.log line.
struct TeamListTaken {
    bool replaced = false;  // a list that validated is now the freshest copy
    std::string error;      // why not: the request's error or the reader's refusal
    bool signature_refused = false;  // the reader's refusal was the signature check's (ADR 0021)
    int64_t sequence = 0;            // the accepted envelope's, for catalog-seen.toml; 0 for a plain file
    AnvilLogLevel level = ANVIL_LOG_INFO;
    std::string log;        // the message of the anvil.log line
};

// Offers the reply to `copies` under its consent (the release check's shows
// and warns, the opt-in's also approves), through the signature check with
// `seen`, this game folder's floor from catalog-seen.toml, and words the
// result for anvil.log: the URL, the consent and the result, e.g. "team's
// list: GET <url> (release check) -> 200, 12 versions of 4 plugins, 1
// blocked; ...; read without a signature check: ...".
TeamListTaken take_team_list(const TeamListFetch& fetch, TeamListConsent consent, trusted::Copies& copies,
                             int64_t seen = 0);

// The anvil.log line of a Manager start that asks for nothing: the release
// check is off, so only the copy built into this Manager is used.
std::string team_list_not_requested_log(std::string_view manager_version);

// A local wall-clock time, to the minute.
struct LocalTime {
    int year = 0, month = 0, day = 0, hour = 0, minute = 0;
};

// What the From mods line needs to know of this run's requests.
struct TeamListState {
    std::optional<LocalTime> fetched_at;  // when the copy in use was fetched; none: the built-in copy
    std::string error;                    // the last request's failure or refusal; "" when it validated
    bool signature_refused = false;       // the last request's list failed the signature check
};

// The From mods line naming the copy in use (ADR 0016 point 30, #650 point 8,
// #645's words): "The team's list: from GitHub, today 18:02." / "The team's
// list: the copy that came with Anvil 1.29.0." / with `warning`, "The team's
// list: couldn't download it ({reason}). Using the copy from Anvil 1.29.0." /
// with `warning`, after a signature refusal (ADR 0021 point 5), "The team's
// list didn't pass Anvil's signature check, so it approved nothing."
// `anvil_version` is this Manager's, whose build carries the built-in copy.
struct TeamListLine {
    std::string text;
    bool warning = false;
};
TeamListLine team_list_line(const TeamListState& state, const LocalTime& now, std::string_view anvil_version);

// An anvil.log line as the core writes it ("[    12.3 ms] info  [manager]
// message\r\n"), the time since this Manager started in place of the game's.
std::string manager_log_line(AnvilLogLevel level, double ms, std::string_view message);

// The Manager's lines for a game folder's anvil/anvil.log (ADR 0016 point 30,
// design §19). The Manager writes into the folder only while no eu4.exe of it
// runs (ADR 0013 point 6): lines wait in memory meanwhile, and are dropped
// when the Manager closes first. Each line is appended with an open, a write
// and a close; the file is never rotated or truncated (the core rotates it at
// the game's start), and a folder without anvil/ gets nothing.
class FolderLog {
public:
    // At most this many lines wait; older ones go first.
    static constexpr size_t kMaxHeld = 64;

    void add(std::string line);
    // Appends the waiting lines to <game>/anvil/anvil.log unless `hold` (the
    // game of that folder runs, a benchmark series is on, or no folder is
    // chosen). Without anvil/ in `game` they are dropped. A line that cannot
    // be written waits for the next call.
    void flush(const std::filesystem::path& game, bool hold);
    const std::vector<std::string>& held() const { return held_; }

private:
    std::vector<std::string> held_;
};

// The catalog's pin of `id` `version` with the zip `zip_sha256`, as `list`
// knows it: the withdrawal of that version (matched by the zip's SHA-256, or by
// id and version), so the Catalog refuses to download it (design §15, "The
// catalog refuses a withdrawn pin"); nullopt otherwise. The list's CI never lets
// the catalog pin a withdrawn version, so this is an older catalog against a
// newer list (ADR 0016 point 21).
std::optional<trusted::Withdrawal> withdrawn_pin(std::string_view id, std::string_view version, std::string_view zip_sha256,
                                                 const trusted::List& list);

// The refusal's sentence for a withdrawal of `kind`: "The Anvil team withdrew
// this version (security problem). A newer list probably has a fixed one."
std::string withdrawn_pin_text(trusted::WithdrawalKind kind);

// Why a downloaded pin whose plugin folder hashes to `folder_hash` is not
// installed: `list` withdraws or blocks that hash (design §15); empty when it
// does not, or when the folder could not be hashed.
std::string pinned_hash_refusal(std::string_view folder_hash, const trusted::List& list);

}  // namespace anvil::manager
