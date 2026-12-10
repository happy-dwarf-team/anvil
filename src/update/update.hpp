#pragma once

// The updater's face for its callers (ADR 0026 point 12): the in-game
// anvil-update plugin and the Manager. check() reads the pin, run() downloads
// and stages it, read_state() says where the install stands, and
// retry_rolled_back() is the notice's "Try <new> again". No UI here: the
// callers word the Error values and the steps.
#include "core/catalog_signature.hpp"
#include "update/fetch.hpp"
#include "update/outcome.hpp"
#include "update/pin.hpp"
#include "update/stage.hpp"
#include "update/state.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::update {

// The package's name in anvil/data/anvil/update/ while it is staged.
inline constexpr const char* kPackageFileName = "anvil-windows-x64.zip";

struct Options {
    std::filesystem::path game_dir;  // <EU4>
    Fetch fetch;                     // https_fetch(agent), or a test's
    PinTrust trust = PinTrust::FromMain;  // Signed for `auto`
    // The installed version to compare with; "" reads current.toml's `current`.
    std::string installed;
    // The version this process runs ("" in the Manager): never replaced.
    std::string running;
    // Tests: the keys and the answer of trusted::signatures_required() in
    // place of the build's; unset uses the build's.
    std::optional<std::vector<trusted::PublicKey>> keys;
    bool signatures_required = false;
    // Tests: the installed loader's ABI in place of its version resource.
    std::function<uint32_t(const std::filesystem::path& version_dll)> loader_abi_of;
    // A check the player started (the Manager's card, the overlay's "Check
    // now"): the version in update-state.toml's `declined` is offered too.
    bool by_player = false;
};

// error: Offline, PinInvalid, PinUnsigned (from the pin's fetch). ok() with
// `latest` empty when catalog/anvil.json pins nothing.
struct CheckResult : Outcome {
    std::string current;  // the installed version compared with
    std::string latest;   // the pinned version
    // The pin's "What's new" by language; notes_for() picks one with "en" as fallback.
    std::map<std::string, std::vector<std::string>> notes;
    uint64_t package_size = 0;
    bool pin_signed = false;         // its envelope's signature verified
    int64_t sequence = 0;            // the envelope's, for catalog-seen.toml; 0 unsigned
    uint32_t min_loader_abi = 0;
    bool newer = false;              // latest is newer than current (and not `declined` unless by_player)
    std::string log;                 // the signature check's line, for anvil.log
    // The signed pin's `withdrawn` (ADR 0026 point 17); empty for a plain file. A pinned version it lists is
    // not newer.
    std::vector<std::string> withdrawn;
};

// Reads the pin (no download) and records last_check, latest and error in
// update-state.toml; a pin newer than `declined` clears it. The caller records an accepted `sequence` in
// catalog-seen.toml (the one-writer rule of ADR 0013 decides who writes it).
CheckResult check(const Options& options);

// error: any of Error. LoaderWaiting: staged, not switched, the loader waits.
struct RunResult : Outcome {
    std::string version;         // the pinned version
    std::string staged_version;  // switched to, effective at the next start; "" when not
    std::string loader_waiting;  // the version whose loader waits for the next try; ""
    bool up_to_date = false;     // the pin is not newer: nothing was downloaded
    int64_t sequence = 0;        // as in CheckResult
    std::vector<std::string> log;  // what was done, for anvil.log
};

// check(), then, when the pin is newer: download the package (url, then
// fallback_url) to anvil/data/anvil/update/, check its size and SHA-256, and
// stage it (stage_package). `progress` gets every Step; `cancel` is honoured
// until the Loader step starts, after which Loader and Switch finish. The downloaded zip is
// removed at the end. Blocks: call it on a worker thread.
RunResult run(const Options& options, const ProgressFn& progress, const std::atomic<bool>& cancel);

struct InstallState {
    // current.toml (spec §3); all empty when it is missing or unreadable.
    std::string current;
    std::string previous;
    std::string rolled_back_from;
    bool rolled_back_withdrawn = false;  // the team withdrew rolled_back_from (anvil-withdrawn.txt)
    bool pending = false;
    int pending_starts = 0;
    // update-state.toml (spec §8).
    UpdateState update;
};

InstallState read_state(const std::filesystem::path& game_dir);

// "Try <new> again" after a rollback: `version`'s folder passes the start's
// check, current.toml names it again (pending, pending_starts 0, the version
// it replaces as previous, rolled_back_from cleared), and update-state.toml's
// `declined` is cleared. Not a version the team withdrew. "" on success, else why not.
std::string retry_rolled_back(const std::filesystem::path& game_dir, std::string_view version);

// "Keep <old>" in `auto` before the switched version has started: when
// current.toml names update-state.toml's `staged` with pending = true and
// pending_starts = 0, current goes back to its `previous` (pending false,
// its own previous as before the switch:
// `previous_before_switch`), `staged` is
// cleared and the version is recorded in `declined`. "" on success, else
// why not (it started already, nothing is staged, the previous folder is
// missing or fails the start's check).
std::string unswitch(const std::filesystem::path& game_dir);

// ADR 0026 point 17: keeps the `withdrawn` list of a verified pin with `sequence` in anvil-withdrawn.txt, where the
// loader reads it at the next start (versions::record_withdrawn). "" on success, else why not.
std::string note_withdrawn(const std::filesystem::path& game_dir, int64_t sequence,
                           const std::vector<std::string>& withdrawn);

// ADR 0026 point 17: when update-state.toml's `staged` is in `withdrawn` and has not started (current.toml names
// it, pending, pending_starts 0), current goes back to its `previous` as unswitch() does, and the version is
// recorded in `declined`. `dropped` is the version dropped, "" when nothing was. "" on success or when there
// is nothing to drop, else why not. A version that started already is the loader's, at the next start.
std::string drop_withdrawn(const std::filesystem::path& game_dir, const std::vector<std::string>& withdrawn,
                           std::string& dropped);

// The Manager's "Go back to <previous>" (ADR 0026 point 7, by the player): the
// version current.toml keeps as `previous` passes the start's check and
// becomes `current` (not pending: it started here before), the version it
// replaces becomes `previous`, so the player can return to it, and
// `rolled_back_from` is cleared. update-state.toml records the version left in
// `declined` (it is not offered again until a newer one is pinned) and clears
// `staged` and a loader waiting for it. "" on success, else why not (no
// previous version, the team withdrew it, its folder is missing or fails the
// check, the folder is busy).
std::string go_back(const std::filesystem::path& game_dir);

}  // namespace anvil::update
