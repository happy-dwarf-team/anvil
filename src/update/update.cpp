#include "update/update.hpp"

#include "core/versions.hpp"
#include "update/files.hpp"

#include <windows.h>

#include <cstdio>

namespace anvil::update {
namespace {

namespace fs = std::filesystem;

std::string utc_now() {
    SYSTEMTIME t{};
    GetSystemTime(&t);
    char text[32];
    std::snprintf(text, sizeof(text), "%04u-%02u-%02uT%02u:%02u:%02uZ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                  t.wSecond);
    return text;
}

std::string installed_of(const Options& options) {
    if (!options.installed.empty()) return options.installed;
    const auto current = versions::read_current(versions::current_file(options.game_dir / L"anvil"));
    return current ? current->current : std::string();
}

PinFetch pin_of(const Options& options) {
    const fs::path anvil_dir = options.game_dir / L"anvil";
    const int64_t seen = trusted::read_catalog_seen(anvil_dir).anvil;
    return options.keys ? fetch_pin(options.fetch, options.trust, seen, *options.keys, options.signatures_required)
                        : fetch_pin(options.fetch, options.trust, seen);
}

StageOptions stage_options(const Options& options, const std::string& version, uint32_t min_loader_abi,
                           const ProgressFn& progress, const std::atomic<bool>& cancel) {
    StageOptions out;
    out.expected_version = version;
    out.expected_min_loader_abi = min_loader_abi;
    out.running_version = options.running;
    out.by_player = options.by_player;
    out.loader_abi_of = options.loader_abi_of;
    out.progress = progress;
    out.cancelled = [&cancel] { return cancel.load(); };
    return out;
}

void take_stage(RunResult& out, const StageResult& staged) {
    static_cast<Outcome&>(out) = static_cast<const Outcome&>(staged);
    out.log.insert(out.log.end(), staged.log.begin(), staged.log.end());
    if (staged.switched) out.staged_version = staged.version;
    if (staged.loader == LoaderStep::Waiting && (staged.ok() || staged.error == Error::LoaderWaiting)) {
        out.loader_waiting = staged.version;
    }
}

// check(), keeping the pin for run().
CheckResult check_pin(const Options& options, std::optional<Pin>& kept) {
    CheckResult out;
    const fs::path anvil_dir = options.game_dir / L"anvil";
    const PinFetch pin = pin_of(options);
    kept = pin.pin;
    static_cast<Outcome&>(out) = static_cast<const Outcome&>(pin);
    out.log = pin.log;
    out.current = installed_of(options);
    UpdateState state = read_update_state(anvil_dir);
    state.last_check = utc_now();
    // Also without a pin: a withdrawal may leave nothing to pin.
    out.sequence = pin.sequence;
    out.withdrawn = pin.withdrawn;
    if (pin.pin) {
        out.latest = pin.pin->version;
        out.notes = pin.pin->notes;
        out.package_size = pin.pin->package.size;
        out.pin_signed = pin.verified;
        out.min_loader_abi = pin.pin->min_loader_abi;
        if (!state.declined.empty() && versions::compare_versions(out.latest, state.declined) > 0) {
            state.declined.clear();
        }
        out.newer = pin_is_newer(*pin.pin, out.current, options.by_player ? std::string() : state.declined);
        // A version the loader rolled back from is not offered or staged again until a newer one is pinned
        // (ADR 0026 point 7, spec §8), unless the player asks for it. One it left because the team withdrew it
        // holds nothing else back.
        const auto current = versions::read_current(versions::current_file(anvil_dir));
        if (out.newer && !options.by_player && current && !current->rolled_back_from.empty() &&
            !is_withdrawn(out.withdrawn, current->rolled_back_from) &&
            versions::compare_versions(out.latest, current->rolled_back_from) <= 0) {
            out.newer = false;
            out.log += std::string(out.log.empty() ? "" : "; ") + "Anvil rolled back from " +
                       current->rolled_back_from + ", so " + out.latest + " is not offered again";
        }
        // A withdrawn version is never offered or staged, not even when the player asks (ADR 0026 point 17).
        if (out.newer && is_withdrawn(out.withdrawn, out.latest)) {
            out.newer = false;
            out.log += std::string(out.log.empty() ? "" : "; ") + "the Anvil team withdrew " + out.latest +
                       ", so it is not offered";
        }
        state.latest = out.latest;
    }
    state.error = out.message;
    std::string error;
    if (!write_update_state(anvil_dir, state, error)) out.log += (out.log.empty() ? "" : "; ") + error;
    return out;
}

}  // namespace

CheckResult check(const Options& options) {
    std::optional<Pin> pin;
    return check_pin(options, pin);
}

RunResult run(const Options& options, const ProgressFn& progress, const std::atomic<bool>& cancel) {
    RunResult out;
    const fs::path anvil_dir = options.game_dir / L"anvil";
    // Held from the check to the switch, so two updaters never stage into one folder (the staging takes it again).
    const detail::FolderLock lock(options.game_dir, detail::kFolderLockWaitMs);
    if (!lock.held()) {
        set_failure(out, Error::FileError, detail::kFolderBusy, ERROR_BUSY);
        return out;
    }
    std::optional<Pin> pin;
    const CheckResult checked = check_pin(options, pin);
    if (!checked.log.empty()) out.log.push_back("pin: " + checked.log);
    if (!checked.ok()) {
        static_cast<Outcome&>(out) = static_cast<const Outcome&>(checked);
        return out;
    }
    out.version = checked.latest;
    out.sequence = checked.sequence;
    if (checked.sequence > 0) trusted::note_accepted(trusted::CatalogFile::Anvil, checked.sequence);
    const UpdateState state = read_update_state(anvil_dir);
    // A version staged before whose loader waits: try the loader again, no download.
    if (!checked.latest.empty() && state.loader_waiting == checked.latest &&
        GetFileAttributesW((versions::version_dir(anvil_dir, checked.latest) / kLoaderNext).c_str()) !=
            INVALID_FILE_ATTRIBUTES) {
        out.log.push_back("pin: " + checked.latest + " is staged, its loader waits; trying the loader again");
        take_stage(out, place_waiting_loader(options.game_dir, stage_options(options, checked.latest, 0, progress, cancel)));
        return out;
    }
    if (!checked.newer) {
        out.up_to_date = true;
        out.log.push_back(checked.latest.empty() ? std::string("pin: anvil.json pins no release")
                                                 : "pin: " + checked.latest + " is not newer than " +
                          (checked.current.empty() ? std::string("the installed version") : checked.current));
        return out;
    }
    if (cancel.load()) {
        set_failure(out, Error::Cancelled, "cancelled");
        return out;
    }
    const fs::path dir = update_dir(anvil_dir);
    const uint64_t size = pin->package.size;
    bool verifying = false;
    if (progress) progress(Step::Download, 0, size);
    const DownloadResult got = download(
        options.fetch, pin->package, dir, kPackageFileName,
        [&](uint64_t received, uint64_t total) {
            if (!progress) return;
            progress(Step::Download, received, total);
            // The last byte is in: the size and SHA-256 check starts.
            if (received == total && !verifying) {
                verifying = true;
                progress(Step::Verify, 0, 1);
            }
        },
        [&cancel] { return cancel.load(); });
    out.log.insert(out.log.end(), got.log.begin(), got.log.end());
    if (!got.ok()) {
        static_cast<Outcome&>(out) = static_cast<const Outcome&>(got);
        if (got.error != Error::Cancelled) {
            UpdateState failed = read_update_state(anvil_dir);
            failed.error = got.message;
            std::string error;
            write_update_state(anvil_dir, failed, error);
        }
        return out;
    }
    if (progress) {
        if (!verifying) progress(Step::Verify, 0, 1);
        progress(Step::Verify, 1, 1);
    }
    take_stage(out, stage_package(options.game_dir, got.file,
                                    stage_options(options, checked.latest, pin->min_loader_abi, progress, cancel)));
    DeleteFileW(got.file.c_str());
    return out;
}

InstallState read_state(const fs::path& game_dir) {
    InstallState out;
    const fs::path anvil_dir = game_dir / L"anvil";
    if (const auto current = versions::read_current(versions::current_file(anvil_dir))) {
        out.current = current->current;
        out.previous = current->previous;
        out.rolled_back_from = current->rolled_back_from;
        out.rolled_back_withdrawn = versions::read_withdrawn(anvil_dir).has(out.rolled_back_from);
        out.pending = current->pending;
        out.pending_starts = current->pending_starts;
    }
    out.update = read_update_state(anvil_dir);
    // A version rolled back from is neither staged nor has a loader waiting any
    // more (ADR 0026 point 7): the loader undid the switch.
    if (!out.rolled_back_from.empty()) {
        bool changed = false;
        for (std::string* field : {&out.update.loader_waiting, &out.update.staged}) {
            if (*field != out.rolled_back_from) continue;
            field->clear();
            changed = true;
        }
        std::string error;
        if (changed) write_update_state(anvil_dir, out.update, error);
    }
    return out;
}

std::string retry_rolled_back(const fs::path& game_dir, std::string_view version) {
    const fs::path anvil_dir = game_dir / L"anvil";
    if (!versions::valid_version_name(version)) return "'" + std::string(version) + "' is not a version";
    const detail::FolderLock lock(game_dir, detail::kFolderLockWaitMs);
    if (!lock.held()) return detail::kFolderBusy;
    if (versions::read_withdrawn(anvil_dir).has(version)) return "the Anvil team withdrew " + std::string(version);
    const fs::path folder = versions::version_dir(anvil_dir, version);
    if (const std::string why = versions::check_at_start(folder, version); !why.empty()) {
        return "the folder of " + std::string(version) + " cannot start: " + why;
    }
    const fs::path file = versions::current_file(anvil_dir);
    const std::optional<versions::CurrentFile> old = versions::read_current(file);
    versions::CurrentFile next;
    next.current = std::string(version);
    if (old) next.previous = old->current != version ? old->current : old->previous;
    if (next.previous == version) next.previous.clear();
    next.pending = true;
    next.pending_starts = 0;
    std::string error;
    if (!versions::write_current(file, next, error)) return "cannot switch current.toml: " + error;
    UpdateState state = read_update_state(anvil_dir);
    state.declined.clear();
    state.staged = std::string(version);
    // A loader that waits for `version` still has to go in; one for another version not.
    if (state.loader_waiting != version) state.loader_waiting.clear();
    if (!write_update_state(anvil_dir, state, error)) return error;
    return {};
}

namespace {

// unswitch() and drop_withdrawn() under the folder lock: `staged` back to current.toml's previous.
std::string switch_back(const fs::path& game_dir) {
    const fs::path anvil_dir = game_dir / L"anvil";
    const fs::path file = versions::current_file(anvil_dir);
    const std::optional<versions::CurrentFile> now = versions::read_current(file);
    UpdateState state = read_update_state(anvil_dir);
    if (state.staged.empty() || !now || now->current != state.staged) {
        return "nothing is staged: current.toml does not name the switched version";
    }
    if (!now->pending || now->pending_starts > 0) return state.staged + " has started already";
    if (now->previous.empty()) return "current.toml names no previous version to keep";
    const fs::path folder = versions::version_dir(anvil_dir, now->previous);
    if (const std::string why = versions::check_at_start(folder, now->previous); !why.empty()) {
        return "the folder of " + now->previous + " cannot start: " + why;
    }
    versions::CurrentFile back;
    back.current = now->previous;
    back.previous = state.previous_before_switch != back.current ? state.previous_before_switch : std::string();
    back.pending = false;
    back.pending_starts = 0;
    std::string error;
    if (!versions::write_current(file, back, error)) return "cannot switch current.toml back: " + error;
    state.declined = state.staged;
    state.staged.clear();
    state.loader_waiting.clear();
    state.previous_before_switch.clear();
    if (!write_update_state(anvil_dir, state, error)) return error;
    return {};
}

}  // namespace

std::string unswitch(const fs::path& game_dir) {
    const detail::FolderLock lock(game_dir, detail::kFolderLockWaitMs);
    if (!lock.held()) return detail::kFolderBusy;
    return switch_back(game_dir);
}

std::string note_withdrawn(const fs::path& game_dir, int64_t sequence, const std::vector<std::string>& withdrawn) {
    const detail::FolderLock lock(game_dir, detail::kFolderLockWaitMs);
    if (!lock.held()) return detail::kFolderBusy;
    std::string error;
    versions::record_withdrawn(game_dir / L"anvil", {sequence, withdrawn}, error);
    return error;
}

std::string drop_withdrawn(const fs::path& game_dir, const std::vector<std::string>& withdrawn, std::string& dropped) {
    dropped.clear();
    const fs::path anvil_dir = game_dir / L"anvil";
    if (withdrawn.empty()) return {};
    const UpdateState state = read_update_state(anvil_dir);
    if (state.staged.empty() || !is_withdrawn(withdrawn, state.staged)) return {};
    const std::optional<versions::CurrentFile> now = versions::read_current(versions::current_file(anvil_dir));
    // Started already (or not switched to): the loader's to leave at the next start (point 17).
    if (!now || now->current != state.staged || !now->pending || now->pending_starts > 0) return {};
    const detail::FolderLock lock(game_dir, detail::kFolderLockWaitMs);
    if (!lock.held()) return detail::kFolderBusy;
    const std::string version = state.staged;
    // Another updater may have staged since the read above.
    if (read_update_state(anvil_dir).staged != version) return {};
    if (std::string why = switch_back(game_dir); !why.empty()) return why;
    dropped = version;
    return {};
}

std::string go_back(const fs::path& game_dir) {
    const fs::path anvil_dir = game_dir / L"anvil";
    const detail::FolderLock lock(game_dir, detail::kFolderLockWaitMs);
    if (!lock.held()) return detail::kFolderBusy;
    const fs::path file = versions::current_file(anvil_dir);
    const std::optional<versions::CurrentFile> now = versions::read_current(file);
    if (!now) return "current.toml cannot be read";
    if (now->previous.empty() || now->previous == now->current) return "current.toml names no previous version to go back to";
    if (versions::read_withdrawn(anvil_dir).has(now->previous)) return "the Anvil team withdrew " + now->previous;
    const fs::path folder = versions::version_dir(anvil_dir, now->previous);
    if (const std::string why = versions::check_at_start(folder, now->previous); !why.empty()) {
        return "the folder of " + now->previous + " cannot start: " + why;
    }
    versions::CurrentFile back;
    back.current = now->previous;
    back.previous = now->current;
    back.pending = false;
    back.pending_starts = 0;
    std::string error;
    if (!versions::write_current(file, back, error)) return "cannot switch current.toml: " + error;
    UpdateState state = read_update_state(anvil_dir);
    state.declined = now->current;
    state.staged.clear();
    state.loader_waiting.clear();
    state.previous_before_switch.clear();
    if (!write_update_state(anvil_dir, state, error)) return error;
    return {};
}

}  // namespace anvil::update
