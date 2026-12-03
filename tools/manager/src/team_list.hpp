#pragma once

#include "core/trusted_list.hpp"
#include "ui/team_list.hpp"

#include <anvil/anvil_plugin.h>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::manager {

// The team's list (ADR 0016, design §14.2 and §19). Where it is, the consent a
// request rides on, what a reply becomes and the From mods line are the same
// in the overlay: src/ui/team_list.hpp. Without the opt-in the Manager reads
// the list together with the catalog, under the release check's consent at its
// start and on the player's click on "Get the current list"; such a list shows
// source levels and warns, and approves nothing. With the opt-in Approve from
// the team's list (`trusted_list` in anvil.toml) the Manager also reads it
// alone, at its start and when the player turns the opt-in on, and only that
// list approves.
using ui::approves;
using ui::kMaxTeamListBytes;
using ui::kTeamListPath;
using ui::kTeamListUrl;
using ui::LocalTime;
using ui::take_team_list;
using ui::team_list_line;
using ui::TeamListConsent;
using ui::TeamListFetch;
using ui::TeamListLine;
using ui::TeamListRequests;
using ui::TeamListState;
using ui::TeamListTaken;

// The anvil.log line of a Manager start that asks for nothing: the release
// check is off, so only the copy built into this Manager is used.
std::string team_list_not_requested_log(std::string_view manager_version);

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
