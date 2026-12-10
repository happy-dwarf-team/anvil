#pragma once

// The Manager updates itself from the Anvil pin (ADR 0026 point 14): it
// downloads the pinned AnvilManager.exe (size and SHA-256 as the pin says),
// puts it in its own place, renaming the running copy to
// AnvilManager.old.exe, and starts it with `--updated-from <old version>
// --game <folder>`. The new Manager carries the new Anvil package, so it
// shows its usual plan for that folder, with "Retry as administrator" when
// Windows refuses a write (design §15). When the Manager's own folder
// refuses the rename, the downloaded copy starts from where it was
// downloaded instead. No window here: the app words the results.
#include "update/fetch.hpp"
#include "update/outcome.hpp"
#include "update/pin.hpp"

#include <windows.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::manager {

// The running copy's name while the new one starts; the new one removes it.
inline constexpr const wchar_t* kOldManagerName = L"AnvilManager.old.exe";
// The new copy, written whole beside the running one before the renames.
inline constexpr const wchar_t* kNewManagerName = L"AnvilManager.new.exe";

// What the pin offers the Manager. error: as update::fetch_pin's.
struct ManagerUpdateCheck : update::Outcome {
    std::optional<update::Pin> pin;  // none when anvil.json pins nothing
    bool newer = false;              // the pin is newer than the running Manager
    int64_t sequence = 0;            // the envelope's, for catalog-seen.toml; 0 unsigned
    std::string log;                 // the pin fetch's line, for the log
    std::vector<std::string> withdrawn;  // the signed pin's `withdrawn` (ADR 0026 point 17)
};

// Reads the pin as the Manager's "Update Anvil" does (PinTrust::FromMain,
// ADR 0026 point 13) and compares it with `running_version`. The player
// started it, so a version update-state.toml declines is offered too.
ManagerUpdateCheck check_manager_update(const update::Fetch& fetch, int64_t seen, std::string_view running_version);

// The pinned AnvilManager.exe, downloaded into `dir` as
// AnvilManager-<version>.exe with its size and SHA-256 checked.
struct ManagerDownload : update::Outcome {
    std::filesystem::path file;
    std::vector<std::string> log;
};
ManagerDownload download_manager(const update::Fetch& fetch, const update::Pin& pin, const std::filesystem::path& dir,
                                 const update::Progress& progress = {}, const update::Cancelled& cancelled = {});

// Starts `exe` with `arguments` and does not wait: 0, or Windows' error.
using Launch = std::function<DWORD(const std::filesystem::path& exe, const std::wstring& arguments)>;
Launch launch_process();

// `--updated-from <old_version> --game "<game_dir>"` (no --game when it is empty), and
// `--retry-elevated` with `retry_elevated`: the new Manager installs its package into the
// game folder as administrator at once (the player chose Retry as administrator), and
// `--staged <version>` when the old Manager staged that version in the game folder (#857).
std::wstring relaunch_arguments(std::string_view old_version, const std::filesystem::path& game_dir,
                                bool retry_elevated = false, std::string_view staged = {});

struct Relaunch {
    bool ok = false;         // the new Manager started: the caller exits now
    bool in_place = false;   // it replaced the running copy (else it started from where it was downloaded)
    std::filesystem::path started;
    std::string error;       // English, for the log; "" when ok
    DWORD win32 = 0;
    std::vector<std::string> log;
};

// Puts `downloaded` (which must have `sha256`, lower- or upper-case hex)
// where `running_exe` is: it is copied whole to AnvilManager.new.exe beside
// it, the running copy becomes AnvilManager.old.exe (an older one there goes
// first), the new one is renamed in and hashed again, then started with
// relaunch_arguments(); the download is removed once it has started. A step that fails
// puts every file back, and `error` says where they are when it cannot.
// When the folder refuses the renames, the downloaded file is started from
// where it is. The file that starts is opened with FILE_SHARE_READ only from
// its hash to CreateProcessW, so no other program can change it in between;
// nothing starts when a hash differs. The Manager runs unelevated, and so
// does what it starts.
Relaunch replace_and_relaunch(const std::filesystem::path& running_exe, const std::filesystem::path& downloaded,
                              std::string_view sha256, std::string_view old_version,
                              const std::filesystem::path& game_dir, const Launch& launch, bool retry_elevated = false,
                              std::string_view staged = {});

// After --updated-from <old_version>: removes AnvilManager.old.exe beside
// `running_exe` when its version resource says Anvil Manager <old_version>
// (any other file of that name stays), trying again while the old Manager is
// still exiting, for at most `wait`.
enum class OldManager {
    Gone,     // no old copy is left
    NotOurs,  // AnvilManager.old.exe is not the Anvil Manager this update left: it stays
    InUse,    // it is ours and still held (the old Manager has not exited) after `wait`
};
OldManager remove_old_manager(const std::filesystem::path& running_exe, std::string_view old_version,
                        std::chrono::milliseconds wait = std::chrono::milliseconds(5000));

}  // namespace anvil::manager
