// The request for the team's list as the Manager and the overlay both make it
// (ADR 0016, design §14.2 and §19): where the list is, the consent a request
// rides on, what an app makes of the answer, the anvil.log line, and the From
// mods line naming the copy in use. An app's own part is the transport (the
// Manager's future, the overlay's thread, which the game's threads never wait
// for) and what it approves with the list. No ImGui, no network, no files.
#pragma once

#include "core/trusted_list.hpp"

#include <anvil/anvil_plugin.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace anvil::ui {

// catalog/trusted.json on main, from the catalog's host. The request is
// trusted::catalog_fetch_path(CatalogFile::Trusted): the signed envelope once
// this build knows a signing key (ADR 0021), the plain file before.
inline constexpr const wchar_t* kTeamListHost = trusted::kCatalogFetchHost;
// The list keeps at most 10 versions per plugin that are not withdrawn and
// every withdrawn one; a few MiB is far beyond any real copy.
inline constexpr std::size_t kMaxTeamListBytes = 4u << 20;

// What one request for the list brought.
struct TeamListFetch {
    std::optional<std::string> body;  // the reply, when GitHub answered 200
    std::string error;                // why there is none, in the player's language
    std::string english_error;        // the same in English, for anvil.log
};

// The consent the request rode on (design §19). The overlay asks only under
// the opt-in; the Manager also reads the list with the catalog.
enum class TeamListConsent {
    ReleaseCheck,    // at the Manager's start, with the release check on
    GetCurrentList,  // the player's click on "Get the current list"
    OptIn,           // at the app's start, with Approve from the team's list on
    TurnOn,          // the player turned Approve from the team's list on
};
// Whether a list read under `consent` approves (the opt-in's) or only shows
// and warns.
bool approves(TeamListConsent consent);

// What an app makes of a request: whether the copy in use changed, the reason
// for the From mods line when it did not, and the anvil.log line.
struct TeamListTaken {
    bool replaced = false;  // a list that validated is now the freshest copy
    std::string error;      // why not: the request's error or the reader's refusal
    bool signature_refused = false;  // the reader's refusal was the signature check's (ADR 0021)
    std::int64_t sequence = 0;       // the accepted envelope's, for catalog-seen.toml; 0 for a plain file
    AnvilLogLevel level = ANVIL_LOG_INFO;
    std::string log;        // the message of the anvil.log line
    // The request rode on the opt-in and this run has no list that approves
    // (ADR 0016 point 18): the app logs kTeamListApprovedNothing and approves nothing.
    bool approved_nothing = false;
};
inline constexpr const char* kTeamListApprovedNothing =
    "team's list: approved nothing, since no list was fetched under the opt-in";

// Offers the reply to `copies` under its consent (the release check's shows
// and warns, the opt-in's also approves), through the signature check with
// `seen`, this game folder's floor from catalog-seen.toml, and words the
// result for anvil.log: the URL, the consent and the result, e.g. "team's
// list: GET <url> (release check) -> 200, 12 versions of 4 plugins, 1
// blocked; ...; read without a signature check: ...".
TeamListTaken take_team_list(const TeamListFetch& fetch, TeamListConsent consent, trusted::Copies& copies,
                             std::int64_t seen = 0);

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
// `anvil_version` is the app's, whose build carries the built-in copy.
struct TeamListLine {
    std::string text;
    bool warning = false;
};
TeamListLine team_list_line(const TeamListState& state, const LocalTime& now, std::string_view anvil_version);

// The requests of one run of an app, one at a time, and what they left. The
// app starts its transport when begin() says so and hands the answer to
// finish() on its own thread; an answer that came with another request (the
// Manager's catalog request carries the list) goes to take(). `seen` is
// take_team_list's; the app records an accepted `sequence` in
// catalog-seen.toml its own way (the Manager writes it, the overlay asks the core).
struct TeamListRequests {
    std::optional<TeamListConsent> out;  // the consent of the request that is out
    TeamListState state;                 // for team_list_line
    // The last request under the opt-in left this run without a list that
    // approves: why, in the player's language ("" when one approves). The page
    // then says the list approved nothing.
    std::string optin_error;

    bool busy() const { return out.has_value(); }
    // False while a request is out: the app starts no second one.
    bool begin(TeamListConsent consent);
    // The answer of the request that is out.
    TeamListTaken finish(const TeamListFetch& fetch, trusted::Copies& copies, const LocalTime& now, std::int64_t seen = 0);
    TeamListTaken take(const TeamListFetch& fetch, TeamListConsent consent, trusted::Copies& copies, const LocalTime& now,
                       std::int64_t seen = 0);
};

}  // namespace anvil::ui
