#pragma once

#include "benchmark_send.hpp"
#include "catalog.hpp"
#include "install.hpp"
#include "net/release_check.hpp"
#include "team_list.hpp"
#include "update/fetch.hpp"

#include <windows.h>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::manager {

std::filesystem::path own_exe_path();

// The Anvil package linked into AnvilManager.exe (resource ANVIL_PACKAGE).
std::optional<Package> load_embedded_package(std::string& error);

// The Manager's own settings, per Windows user: %LOCALAPPDATA%\Anvil\manager.toml.
struct ManagerSettings {
    std::filesystem::path game_folder;  // the folder the player chose last
    // `updates` (ADR 0026 point 15, spec §9): "ask", "off", "notify" or "auto";
    // "" before the player chose here. The Manager writes the older keys
    // with it, as their meaning allows, for the Managers and overlays before 1.29.
    std::string updates;
    bool check_releases = false;        // the older opt-in (design §15)
    bool asked_releases = false;        // the player answered the older question once
    // The arm the last start-up benchmark series began with ("with" or
    // "without"; "" before the first): the next one begins with the other.
    std::string benchmark_first_arm;
    // The Anvil version whose update card the player put aside with "Not now"
    // (Forge 2 §6.4): Overview offers it as a row of "Needs a look" until another
    // Manager carries another version. "" for none.
    std::string update_not_now;
};
ManagerSettings load_manager_settings();
bool save_manager_settings(const ManagerSettings& settings, std::string& error);
// The error of the last save_manager_settings, "" when it worked (the Manager
// shows it on every page: an unsaved answer would be asked again).
const std::string& manager_settings_error();

// Windows' own pickers; nullopt when the player cancels.
std::optional<std::filesystem::path> pick_folder(HWND owner, const std::filesystem::path& start);
std::optional<std::filesystem::path> pick_zip(HWND owner);

// Opens an https:// link in the browser; anything else is ignored.
void open_url(std::string_view url);
void open_folder(const std::filesystem::path& folder);
bool copy_to_clipboard(HWND owner, std::string_view utf8);

// steam://rungameid/236850, or `gog_program` from its folder when it is not
// empty (design §15).
bool launch_game(const std::filesystem::path& gog_program);

// After an uninstall that ran from <EU4>\AnvilManager.exe: a copy of the
// Manager in the temporary folder waits for this process to end (without a
// time limit), then removes `exe`. The copy is removed at the next start of a Manager.
bool remove_after_exit(const std::filesystem::path& exe);
// That copy's work: `--remove-after-exit <exe> <pid>`. Only a file named
// AnvilManager.exe next to an eu4.exe is removed.
int run_remove_after_exit(const std::filesystem::path& exe, DWORD pid);
void remove_stale_copies();

// The Anvil pin and its files (anvil_update, ADR 0026), fetched as
// AnvilManager/<version>. With ANVIL_UPDATE_TEST_SOURCE set (a test on a copy
// of the game, as the anvil-update plugin reads it) that folder answers
// instead, and update_test_source() names it; never the network then.
update::Fetch update_fetch();
std::wstring update_test_source();

// The catalog of this build (resource ANVIL_CATALOG, ADR 0002).
std::optional<Catalog> load_embedded_catalog(std::string& error);

// "Get the current list", and the release check's read at start: GET
// catalog/plugins.json of main from raw.githubusercontent.com, then
// catalog/trusted.json from the same host (ADR 0016 point 27: the same host at
// the same moment). Runs on a worker thread.
struct CatalogFetch {
    std::optional<Catalog> catalog;  // set when the reply validated
    std::string error;
    bool signature_refused = false;  // the signature check refused the reply (ADR 0021)
    int64_t sequence = 0;            // the accepted envelope's; 0 for a plain file
    std::string signature_log;       // the check's words for anvil.log
    TeamListFetch list;  // the team's list, still to be offered to the run's copies
};
// `seen`: this game folder's floor for plugins.json, from catalog-seen.toml.
CatalogFetch fetch_catalog(int64_t seen);

// The opt-in's request (ADR 0016 point 27): GET catalog/trusted.json of main
// alone, at the Manager's start with Approve from the team's list on and when
// the player turns it on. Runs on a worker thread.
TeamListFetch fetch_team_list();

// "Install": GET the pinned zip, on the player's confirmation. `bytes` is
// set only when the size and SHA-256 equal the pin. Runs on a worker thread.
struct ZipDownload {
    std::vector<uint8_t> bytes;
    std::string error;
};
ZipDownload download_pinned_zip(const CatalogPlugin& plugin);

// Send: POST the report to https://bench.happydwarf.dev/reports as
// application/json, once. Runs on a worker thread.
SendOutcome post_report(std::string body);

}  // namespace anvil::manager
