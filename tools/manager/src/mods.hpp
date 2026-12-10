#pragma once

#include "cli/game.hpp"
#include "core/holds.hpp"
#include "core/list_approval.hpp"

#include <windows.h>

#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::manager {

// Whether the Manager offers to approve the shown plugin: only what
// approve_shown_plugin would take, and not what this mod already has approved.
bool can_approve_shown(const cli::GameModPlugin& shown);

// Whether Windows lets this process replace each of `files` the way
// write_file_atomic does (a new file beside it, then the file replaced; a
// folder still missing is made below the nearest one that exists), tried
// before a step changes anything. 0, or the Windows error of the first it
// refuses, with the file or folder in `refused`.
DWORD refused_write(const std::vector<std::filesystem::path>& files, std::filesystem::path& refused);

// The `overrule_why` of approve_shown_plugin for a hash shown as harmful: the
// `why` of the hold `trust` has for it, or of the mark of `holding`, the copy
// of the team's list that may hold (trusted::Copies::holding). "" when neither
// does: a copy whose signature did not verify warns and sets no hold (ADR 0016 A2).
std::string why_to_overrule(std::string_view hash, const TrustFile& trust, const trusted::List& holding);

// Approves the plugin from a mod that the Manager showed (an entry of
// `report`, which check_game made for `game_dir` and `user_dir`): the
// playset is read again, and the approval goes through only when the same
// mod still has that plugin with the hash that was shown (design §14). The
// game is not running, so no approved copy is in use. False with `error`.
// When Windows refuses a file the approval writes, nothing is changed and
// `access_denied` is set: running it as administrator may help.
// `overrule_why` ("blocked" or "withdrawn"): the hash is known to be harmful and
// the player chose Load anyway, so its hold is written overruled with the
// approval (ADR 0016 A4); "" for an approval of any other hash.
bool approve_shown_plugin(const std::filesystem::path& game_dir, const std::filesystem::path& user_dir,
                          const cli::GameReport& report, const cli::GameModPlugin& shown, std::string& error,
                          bool* access_denied = nullptr, std::string_view overrule_why = {});
// The same with `local_ids`, the ids of anvil/plugins (local_plugin_ids), in
// place of the report's; only the id, mod descriptor and hash of `shown` count.
bool approve_shown_plugin(const std::filesystem::path& game_dir, const std::filesystem::path& user_dir,
                          const std::set<std::string>& local_ids, const cli::GameModPlugin& shown, std::string& error,
                          bool* access_denied = nullptr, std::string_view overrule_why = {});

// The ids of anvil/plugins as the plugin inventory has them: plugin.toml's,
// or the folder's name where it does not parse.
std::set<std::string> local_plugin_ids(const std::filesystem::path& game_dir);

// Removes the approval of the shown plugin's id, when it binds the id to
// that plugin's mod, and its approved copies. `declined`: the player revoked a
// version that is not withdrawn, so the team's list does not approve it from
// that mod again (list-declined.toml, ADR 0016 point 19). `access_denied` as
// for an approval.
bool revoke_shown_plugin(const std::filesystem::path& game_dir, const cli::GameModPlugin& shown, std::string& error,
                         bool declined = false, bool* access_denied = nullptr);

// Keeps a withdrawn version the player chose to keep (withdrawn-kept.txt,
// add_withdrawn_kept). `access_denied` as for an approval.
bool keep_withdrawn_version(const std::filesystem::path& game_dir, std::string_view hash, std::string& error,
                            bool* access_denied = nullptr);

// The plugins a hold may name (ADR 0016 A2): the copy trust.toml approves for
// each enabled mod of `report`, and each plugin of anvil/plugins.
std::vector<HoldablePlugin> holdable_plugins(const cli::GameReport& report);

// Load it anyway... (`overrule.overrule`) or Stop loading it (ADR 0016 A4):
// set_overruled while the game does not run. `access_denied` as for an approval.
bool overrule_hold(const std::filesystem::path& game_dir, const Overrule& overrule, std::string& error,
                   bool* access_denied = nullptr);

// The team's list's approvals (ADR 0016 point 17), at the Manager's start and
// when the player turns the opt-in on, while the game does not run: the
// playset is read again (with `local_ids`, the ids of anvil/plugins) and every
// plugin the list approves is approved with `by = "list"`. `list` is a list
// fetched in this run under the opt-in (trusted::Copies::approving).
ListApprovalRun approve_listed(const std::filesystem::path& game_dir, const std::filesystem::path& user_dir,
                               const std::set<std::string>& local_ids, const trusted::List& list);

}  // namespace anvil::manager
