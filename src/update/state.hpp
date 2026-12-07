#pragma once

// The updater's own record, anvil/data/anvil/update-state.toml (spec §8),
// read by the overlay and the Manager.
#include <filesystem>
#include <string>
#include <string_view>

namespace anvil::update {

inline constexpr int kUpdateStateSchema = 1;

struct UpdateState {
    std::string last_check;      // "2026-12-08T18:00:00Z", "" before the first
    std::string latest;          // the pinned version seen at the last check
    std::string staged;          // switched to, effective at the next start; "" when none
    std::string loader_waiting;  // a version whose loader could not be put in place yet
    std::string error;           // the last failure, in the log's words
    // A version the player rolled back from or kept the old one over: only
    // `notify` and `auto` pass it by; a check the player starts offers it, and
    // a newer pin clears it.
    std::string declined;
    // current.toml's `previous` before the last switch, for unswitch().
    std::string previous_before_switch;

    bool operator==(const UpdateState&) const = default;
};

std::filesystem::path update_state_file(const std::filesystem::path& anvil_dir);

// Lenient: a line it cannot read, an unknown key or another schema leaves
// that value empty, so a damaged file costs a check, never a start. A UTF-8
// BOM is passed by.
UpdateState parse_update_state(std::string_view text);
std::string format_update_state(const UpdateState& state);
// Empty values when the file is missing or unreadable.
UpdateState read_update_state(const std::filesystem::path& anvil_dir);
// update-state.toml.tmp written and flushed, then MoveFileExW(REPLACE_EXISTING |
// WRITE_THROUGH); creates the folder. False with `error`.
bool write_update_state(const std::filesystem::path& anvil_dir, const UpdateState& state, std::string& error);

}  // namespace anvil::update
