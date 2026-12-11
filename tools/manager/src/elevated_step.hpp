#pragma once

#include "install.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::manager {

// "Retry as administrator" (design §15): when Windows refuses the Manager
// access to the game folder, only the step it refused runs again elevated, in
// a short-lived AnvilManager.exe without a window (`--elevated-step <folder>
// <sha256>`). That copy does the step, writes its result and exits; the
// Manager the player uses never runs as administrator. The step travels in
// <folder>/request.toml, whose SHA-256 is on the command line Windows asks
// the player about, so nothing can change it after the player said yes.
struct ElevatedStep {
    enum class Kind { Plan, PluginZip, WriteFile, Approve, Revoke, KeepWithdrawn, RemovePlugin, Overrule, SwitchVersion };
    Kind kind = Kind::Plan;
    std::filesystem::path game;  // the game folder; it must hold eu4.exe

    // Plan: install, repair or uninstall with the options the player chose.
    // The elevated copy plans again from the folder as it is then, since the
    // steps that ran before the refusal are done.
    bool uninstall = false;
    bool everything = false;           // uninstall: anvil/ too
    bool restore_backup = false;       // uninstall: the newest backup's files go back
    bool replace_foreign_dll = false;  // install: another mod's version.dll may move aside
    bool to_harmony = false;           // neither: the switch to EU4 Harmony (plan_switch_to_harmony)

    // PluginZip: <folder>/plugin.zip, the zip the player confirmed. It must
    // still have this SHA-256 and give this plugin id and folder hash.
    std::string zip_sha256;   // upper-case hex
    std::string plugin_id;
    std::string plugin_hash;  // the folder hash of design §14.1

    // WriteFile: one file the Manager writes below <game>/anvil: anvil.toml
    // or a plugin's anvil/data/<id>/settings.toml. It is written only while it
    // still holds what the Manager read (`expected_sha256`, upper-case hex;
    // "" for a file that must be missing), as the unelevated write would.
    std::string target;  // relative to the game folder, '/'-separated
    std::string expected_sha256;
    std::string content;
    bool remove = false;  // the write removes the file (a settings file back at its defaults)

    // Approve: the plugin `plugin_id` of the mod whose descriptor is `mod`,
    // with the folder hash the player was shown (`plugin_hash`), from the
    // playset of `user_dir` (the player's EU4 user folder; the administrator's
    // may be another). approve_shown_plugin reads the playset again.
    // Revoke: the approval of `plugin_id` for `mod` (`mod_name` names it in an
    // error); `declined` records the player's refusal of the team's list.
    // KeepWithdrawn: the withdrawn version `plugin_hash`.
    // RemovePlugin: the folder anvil/plugins/<plugin_folder>.
    // Approve with `hold_why`: the hash is known to be harmful, and its hold is
    // written overruled with the approval (ADR 0016 A4).
    // Overrule: Load it anyway (`overrule`) or Stop loading it, on the hold of
    // `plugin_hash` (`plugin_id`, `hold_why` for a hold that is added).
    std::filesystem::path user_dir;
    std::string mod;
    std::string mod_name;
    bool declined = false;
    std::string plugin_folder;
    std::string hold_why;  // "", "blocked" or "withdrawn"
    bool overrule = false;

    // SwitchVersion: the Manager's switch of current.toml (ADR 0026 point 7).
    // `retry`: "Try <version> again" after a rollback (update::retry_rolled_back);
    // otherwise "Go back to <version>", which runs only while current.toml
    // still keeps `version` as its previous (update::go_back).
    std::string version;
    bool retry = false;
};

struct ElevatedResult {
    bool ok = false;
    std::string error;            // English or the player's language, as the step's own error
    bool access_denied = false;   // refused again: elevation did not help
    size_t done = 0;              // Plan: the steps that ran
    bool manager_left = false;       // Plan: the running AnvilManager.exe in the folder stays
    bool manager_scheduled = false;  // and Windows removes it at its next restart
    std::string folder;           // PluginZip: anvil/plugins/<folder>
};

// The Manager's switch of current.toml, unelevated or as the SwitchVersion step: only the switch
// the player was shown, so `version` must still be current.toml's `rolled_back_from` (retry,
// update::retry_rolled_back) or its `previous` (update::go_back). "" on success, else why not;
// a write Windows refused says "(error 5)".
std::string switch_shown_version(const std::filesystem::path& game, const std::string& version, bool retry);

// The target of a WriteFile step: "anvil/anvil.toml" or
// "anvil/data/<plugin id>/settings.toml". Empty when `target` is one of them.
std::string write_target_problem(std::string_view target);

// Writes <folder>/request.toml (and <folder>/plugin.zip from `zip` for a
// PluginZip step, its SHA-256 into the request); returns the request's
// SHA-256 (upper-case hex), or "" with `error`.
std::string write_step_request(const std::filesystem::path& folder, ElevatedStep step, const std::vector<uint8_t>* zip,
                               std::string& error);

// Reads <folder>/request.toml when its SHA-256 is `expected_sha256` and it
// describes a step this build can run; nullopt with `error` otherwise.
std::optional<ElevatedStep> read_step_request(const std::filesystem::path& folder, std::string_view expected_sha256,
                                              std::string& error);

// Runs the step against the folder as it is now. `manager_exe` is the
// running AnvilManager.exe (the Plan's copy of itself); `schedule_removal`
// is called after an uninstall left <game>/AnvilManager.exe running, with the
// name that copy was moved to (AnvilManager.removed-<pid>-<n>.exe), and says
// whether Windows removes it later (the elevated copy has the rights the
// removal needs, the Manager that waits for it may not). When it says no, the
// copy gets its name back.
using ScheduleRemoval = bool (*)(const std::filesystem::path& exe);
ElevatedResult run_step(const ElevatedStep& step, const std::filesystem::path& folder, const Package& package,
                        const std::filesystem::path& manager_exe, ScheduleRemoval schedule_removal = nullptr);

// <folder>/result.toml, written once: a file or link already there is not
// replaced, so the elevated copy never writes through one.
bool write_step_result(const std::filesystem::path& folder, const ElevatedResult& result, std::string& error);
std::optional<ElevatedResult> read_step_result(const std::filesystem::path& folder, std::string& error);

}  // namespace anvil::manager
