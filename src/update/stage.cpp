#include "update/stage.hpp"

#include "core/versions.hpp"
#include "update/files.hpp"
#include "update/state.hpp"
#include "zip/zip.hpp"

#include <windows.h>

#include <cstring>
#include <optional>
#include <set>
#include <system_error>

namespace anvil::update {
namespace {

namespace fs = std::filesystem;
using detail::utf8;
using detail::widen;

constexpr std::string_view kVersionsPrefix = "anvil/versions/";
constexpr std::string_view kLoaderEntry = "version.dll";
constexpr std::string_view kPlayerTomlEntry = "anvil/anvil.toml";
// version.dll is a few MB; anything past 64 MB is not one.
constexpr uint64_t kMaxLoaderBytes = 64ull << 20;

bool on_disk(const fs::path& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

// Fails `r` with `error` and `message`, logged.
void fail(StageResult& r, Error error, const std::string& message, DWORD code = 0, const fs::path& path = {}) {
    set_failure(r, error, code != 0 ? detail::with_code(message, code) : message, code, path);
    r.log.push_back("staging failed: " + r.message);
}

// Fails `r` for a file operation Windows refused with `code`.
void fail_file(StageResult& r, const std::string& message, DWORD code, const fs::path& path) {
    fail(r, file_error(code), message, code, path);
}

// An existing version folder is kept when its manifest is the version's and
// every listed file has its size and hash. Files it does not list (the
// loader's .next and .retired) do not count against it.
std::string verify_listed(const fs::path& folder, std::string_view version) {
    const std::optional<std::string> text = detail::read_file(folder / versions::kManifestName, 4u << 20);
    if (!text) return "no readable manifest.txt";
    std::string error;
    const std::optional<versions::Manifest> manifest = versions::parse_manifest(*text, error);
    if (!manifest) return "manifest.txt: " + error;
    if (manifest->version != version) return "manifest.txt names " + manifest->version;
    for (const versions::ManifestFile& file : manifest->files) {
        const fs::path path = folder / fs::path(widen(file.path)).make_preferred();
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return file.path + " is missing";
        const uint64_t size = (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
        if (size != file.size) return file.path + " has another size";
        if (versions::sha256_file(path) != file.sha256) return file.path + " has another hash";
    }
    return {};
}

// The unpacked folder against its manifest: every listed file with its size
// and hash, anvil_core.dll listed, and no file it does not list. This is
// versions::check_full without its comparison with this build's loader ABI:
// a package brings its own loader, whose ABI the staging compares instead.
std::string check_unpacked(const fs::path& folder, std::string_view version) {
    const std::optional<std::string> text = detail::read_file(folder / versions::kManifestName, 4u << 20);
    if (!text) return "no readable manifest.txt";
    std::string error;
    const std::optional<versions::Manifest> listed = versions::parse_manifest(*text, error);
    if (!listed) return "manifest.txt: " + error;
    if (listed->version != version) return "manifest.txt names " + listed->version;
    if (listed->find(versions::kCoreDllName) == nullptr) return "manifest.txt does not list anvil_core.dll";
    const std::optional<versions::Manifest> actual = versions::manifest_of_folder(folder, std::string(version), error);
    if (!actual) return error;
    for (const versions::ManifestFile& file : actual->files) {
        const versions::ManifestFile* entry = listed->find(file.path);
        if (entry == nullptr) return file.path + " is not in manifest.txt";
        if (entry->size != file.size || entry->sha256 != file.sha256) return file.path + " differs from manifest.txt";
    }
    for (const versions::ManifestFile& file : listed->files) {
        if (actual->find(file.path) == nullptr) return file.path + " is missing";
    }
    return {};
}

uint32_t loader_abi(const StageOptions& options, const fs::path& version_dll) {
    return options.loader_abi_of ? options.loader_abi_of(version_dll) : installed_loader_abi(version_dll);
}

void report(const StageOptions& options, Step step, uint64_t done, uint64_t total) {
    if (options.progress) options.progress(step, done, total);
}

bool cancelled(const StageOptions& options) { return options.cancelled && options.cancelled(); }

// Puts anvil/versions/<version>/version.dll.next in place of <EU4>/version.dll
// (spec §6 step 5); the installed one goes to `retired_dir`/version.dll.retired.
// A rename that fails puts the old loader back and keeps .next: Waiting.
LoaderStep place_loader(const fs::path& game_dir, const fs::path& next, const fs::path& retired_dir,
                        StageResult& r) {
    const fs::path installed = game_dir / L"version.dll";
    const fs::path retired = retired_dir / widen(kLoaderRetired);
    bool moved_old = false;
    const auto waiting = [&](const std::string& what, DWORD code) {
        r.win32 = code;
        r.log.push_back(detail::with_code("loader: " + what, code) + "; the new loader waits for the next try");
        return LoaderStep::Waiting;
    };
    if (on_disk(installed)) {
        // An older retired loader goes first: renaming over it is not allowed.
        if (on_disk(retired) && !DeleteFileW(retired.c_str())) {
            return waiting("cannot remove the older " + utf8(retired), GetLastError());
        }
        if (!MoveFileExW(installed.c_str(), retired.c_str(), MOVEFILE_WRITE_THROUGH)) {
            return waiting("cannot rename version.dll to " + utf8(retired), GetLastError());
        }
        moved_old = true;
    }
    if (!MoveFileExW(next.c_str(), installed.c_str(), MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        std::string what = "cannot move " + utf8(next) + " to version.dll";
        if (moved_old) {
            if (MoveFileExW(retired.c_str(), installed.c_str(), MOVEFILE_WRITE_THROUGH)) {
                r.log.push_back("loader: the old loader is back");
            } else {
                r.log.push_back(detail::with_code(
                    "loader: the old loader could not be put back, the game starts without Anvil", GetLastError()));
            }
        }
        return waiting(what, code);
    }
    r.log.push_back(moved_old ? "loader: version.dll replaced, the old one is " + utf8(retired)
                              : std::string("loader: version.dll put in place"));
    return LoaderStep::Replaced;
}

// Spec §6 step 6: current.toml names `version`, unless the loader cannot start
// its core (LoaderWaiting) or it is the current version already.
void switch_to(const fs::path& anvil_dir, const std::string& version, const versions::Manifest& manifest,
               uint32_t abi, StageResult& r) {
    if (manifest.core_min_loader_abi > abi) {
        r.not_switched = "the version needs loader ABI " + std::to_string(manifest.core_min_loader_abi) +
                         ", the installed loader has " + std::to_string(abi);
        r.log.push_back("not switched: " + r.not_switched);
        set_failure(r, Error::LoaderWaiting, "staged " + version + ", not switched: " + r.not_switched, r.win32);
        return;
    }
    const fs::path file = versions::current_file(anvil_dir);
    const std::optional<versions::CurrentFile> old = versions::read_current(file);
    if (old && old->current == version) {
        r.not_switched = "it is the current version already";
        r.log.push_back("not switched: " + r.not_switched);
        return;
    }
    versions::CurrentFile next;
    next.current = version;
    if (old) {
        r.previous_before = old->previous;
        // `previous` is what a rollback returns to: a pending version has not
        // reached the menu yet, so the one before it stays the fallback.
        next.previous = old->pending && !old->previous.empty() ? old->previous : old->current;
        if (next.previous == version) next.previous.clear();
    }
    next.pending = true;
    next.pending_starts = 0;
    std::string error;
    if (!versions::write_current(file, next, error)) {
        // write_current names the code of a failed replace only.
        DWORD code = GetLastError();
        if (error.find("(error 5)") != std::string::npos) code = ERROR_ACCESS_DENIED;
        fail(r, code == ERROR_ACCESS_DENIED ? Error::WriteDenied : file_error(code),
             "cannot switch current.toml: " + error, 0, file);
        r.win32 = code;
        return;
    }
    r.switched = true;
    r.log.push_back("switched current.toml to " + version +
                    (next.previous.empty() ? std::string() : ", previous " + next.previous) + ", pending");
}

// The version folder the installed loader is retired into: the version that
// is current (it came with or after that loader), else `fallback`.
fs::path retired_dir(const fs::path& anvil_dir, const std::string& fallback) {
    const std::optional<versions::CurrentFile> current = versions::read_current(versions::current_file(anvil_dir));
    for (const std::string* name : {current ? &current->current : nullptr, current ? &current->previous : nullptr}) {
        if (name == nullptr || name->empty() || *name == fallback) continue;
        if (on_disk(versions::version_dir(anvil_dir, *name))) return versions::version_dir(anvil_dir, *name);
    }
    return versions::version_dir(anvil_dir, fallback);
}

// update-state.toml after a staging: staged, loader_waiting, error (spec §8).
void record(const fs::path& anvil_dir, StageResult& r) {
    UpdateState state = read_update_state(anvil_dir);
    if (r.ok() || r.error == Error::LoaderWaiting) {
        state.error = r.message;
        if (r.switched) {
            state.staged = r.version;
            state.previous_before_switch = r.previous_before;
            // Installing the declined version (a check the player started) takes it back.
            if (state.declined == r.version) state.declined.clear();
        }
        state.loader_waiting = r.loader == LoaderStep::Waiting ? r.version : std::string();
    } else if (r.error != Error::Cancelled) {
        state.error = r.message;
    }
    std::string error;
    if (!write_update_state(anvil_dir, state, error)) r.log.push_back("update state: " + error);
}

}  // namespace

uint32_t installed_loader_abi(const fs::path& version_dll) {
    const HMODULE module =
        LoadLibraryExW(version_dll.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (module == nullptr) return 0;
    uint32_t abi = 0;
    // VS_VERSION_INFO (1) of RT_VERSION (16).
    const HRSRC info = FindResourceW(module, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(16));
    const HGLOBAL loaded = info != nullptr ? LoadResource(module, info) : nullptr;
    const auto* data = static_cast<const unsigned char*>(loaded != nullptr ? LockResource(loaded) : nullptr);
    const size_t size = info != nullptr ? SizeofResource(module, info) : 0;
    if (data != nullptr) {
        // A String of StringFileInfo: its key, NUL, padding to 32 bits from the
        // resource's start, then its value, NUL-terminated (all UTF-16).
        const size_t key_bytes = (std::wcslen(kLoaderAbiString) + 1) * sizeof(wchar_t);
        for (size_t at = 0; at + key_bytes <= size; at += sizeof(wchar_t)) {
            if (std::memcmp(data + at, kLoaderAbiString, key_bytes) != 0) continue;
            size_t value = (at + key_bytes + 3) & ~size_t(3);
            uint32_t number = 0;
            size_t digits = 0;
            for (; value + 1 < size && digits <= 5; value += 2, ++digits) {
                const auto c = static_cast<wchar_t>(data[value] | (data[value + 1] << 8));
                if (c == L'\0') break;
                if (c < L'0' || c > L'9') {
                    digits = 99;
                    break;
                }
                number = number * 10 + static_cast<uint32_t>(c - L'0');
            }
            if (digits >= 1 && digits <= 5) abi = number;
            break;
        }
    }
    FreeLibrary(module);
    return abi;
}

StageResult stage_package(const fs::path& game_dir, const fs::path& package, const StageOptions& options) {
    StageResult r;
    const fs::path anvil_dir = game_dir / L"anvil";
    const auto done = [&]() -> StageResult {
        record(anvil_dir, r);
        return r;
    };
    const auto stop = [&](const fs::path& remove = {}) -> StageResult {
        if (!remove.empty()) detail::remove_tree(remove);
        set_failure(r, Error::Cancelled, "cancelled");
        r.log.push_back("staging cancelled");
        return done();
    };

    // 1. The zip, with the checks every archive gets.
    std::string error;
    const std::optional<zip::ZipArchive> archive = zip::ZipArchive::open_file(package, error);
    if (!archive) {
        fail(r, Error::ZipRefused, "the package: " + error, 0, package);
        return done();
    }
    const zip::ZipEntry* loader = nullptr;
    const zip::ZipEntry* player_toml = nullptr;
    std::set<std::string> folders;
    for (const zip::ZipEntry& entry : archive->entries()) {
        if (entry.path == kLoaderEntry) {
            loader = &entry;
        } else if (entry.path == kPlayerTomlEntry) {
            player_toml = &entry;
        } else if (entry.path.starts_with(kVersionsPrefix)) {
            const std::string rest = entry.path.substr(kVersionsPrefix.size());
            const size_t slash = rest.find('/');
            if (slash == std::string::npos) {
                fail(r, Error::ZipRefused, "the package has " + entry.path + " outside a version folder");
                return done();
            }
            folders.insert(rest.substr(0, slash));
        }
    }
    if (folders.size() != 1) {
        fail(r, Error::ZipRefused,
             "the package holds " + std::to_string(folders.size()) + " version folders, not one");
        return done();
    }
    const std::string version = *folders.begin();
    r.version = version;
    if (!versions::valid_version_name(version)) {
        fail(r, Error::ZipRefused, "the package's version folder '" + version + "' is not a version");
        return done();
    }
    if (!options.expected_version.empty() && version != options.expected_version) {
        fail(r, Error::ZipRefused, "the package holds " + version + ", the pin says " + options.expected_version);
        return done();
    }
    if (loader == nullptr || loader->size > kMaxLoaderBytes) {
        fail(r, Error::ZipRefused, "the package has no version.dll");
        return done();
    }
    const std::string folder_prefix = std::string(kVersionsPrefix) + version + "/";
    const zip::ZipEntry* manifest_entry = archive->find(folder_prefix + versions::kManifestName);
    const std::optional<std::string> manifest_text =
        manifest_entry != nullptr ? archive->read(*manifest_entry, error) : std::nullopt;
    std::optional<versions::Manifest> manifest;
    if (manifest_text) manifest = versions::parse_manifest(*manifest_text, error);
    if (!manifest) {
        fail(r, Error::ManifestMismatch,
             manifest_entry == nullptr ? "the package's version folder has no manifest.txt"
                                       : "the package's manifest.txt: " + error);
        return done();
    }
    if (manifest->version != version) {
        fail(r, Error::ManifestMismatch, "the package's manifest.txt names " + manifest->version + ", its folder " +
                                             version);
        return done();
    }
    if (options.expected_min_loader_abi != 0 && manifest->core_min_loader_abi != options.expected_min_loader_abi) {
        fail(r, Error::ManifestMismatch, "the package's manifest.txt needs loader ABI " +
                                             std::to_string(manifest->core_min_loader_abi) + ", the pin says " +
                                             std::to_string(options.expected_min_loader_abi));
        return done();
    }
    if (manifest->core_min_loader_abi > manifest->loader_abi) {
        fail(r, Error::ZipRefused, "the package's loader (ABI " + std::to_string(manifest->loader_abi) +
                                       ") cannot start its own core (ABI " +
                                       std::to_string(manifest->core_min_loader_abi) + ")");
        return done();
    }

    // 2 to 4. The version folder, unpacked beside the others and checked.
    if (cancelled(options)) return stop();
    const fs::path final_dir = versions::version_dir(anvil_dir, version);
    const fs::path staging = versions::versions_dir(anvil_dir) / widen(version + versions::kStagingSuffix);
    if (on_disk(final_dir)) {
        const std::string why = verify_listed(final_dir, version);
        if (why.empty()) {
            r.kept_existing = true;
            r.log.push_back("version folder " + version + " is there with a valid manifest; kept");
        } else if (version == options.running_version) {
            fail(r, Error::ManifestMismatch,
                 "the running version's folder " + version + " fails its check (" + why + "); it is not replaced", 0,
                 final_dir);
            return done();
        } else if (detail::is_link(final_dir)) {
            fail(r, Error::FileError, "anvil/versions/" + version + " is a link; it is not replaced", 0, final_dir);
            return done();
        } else if (const DWORD code = detail::remove_tree(final_dir); code != 0) {
            fail_file(r, "cannot remove the damaged version folder " + version + " (" + why + ")", code, final_dir);
            return done();
        } else {
            r.log.push_back("version folder " + version + " was damaged (" + why + "); removed");
        }
    }
    uint64_t total = 0;
    for (const zip::ZipEntry& entry : archive->entries()) {
        if (entry.path.starts_with(folder_prefix)) total += entry.size;
    }
    report(options, Step::Unpack, 0, total);
    if (!r.kept_existing) {
        if (const DWORD code = detail::remove_tree(staging); code != 0) {
            fail_file(r, "cannot remove the leftover " + utf8(staging), code, staging);
            return done();
        }
        uint64_t unpacked = 0;
        for (const zip::ZipEntry& entry : archive->entries()) {
            if (!entry.path.starts_with(folder_prefix)) continue;
            if (cancelled(options)) return stop(staging);
            const std::optional<std::string> bytes = archive->read(entry, error);
            if (!bytes) {
                detail::remove_tree(staging);
                fail(r, Error::ZipRefused, "the package: " + error);
                return done();
            }
            const fs::path to = staging / fs::path(widen(entry.path.substr(folder_prefix.size()))).make_preferred();
            if (const DWORD code = detail::write_file(to, *bytes); code != 0) {
                detail::remove_tree(staging);
                fail_file(r, "cannot write " + utf8(to), code, to);
                return done();
            }
            unpacked += entry.size;
            report(options, Step::Unpack, unpacked, total);
        }
    }
    report(options, Step::Unpack, total, total);
    if (cancelled(options)) return stop(r.kept_existing ? fs::path() : staging);
    report(options, Step::VerifyManifest, 0, 1);
    if (!r.kept_existing) {
        if (const std::string why = check_unpacked(staging, version); !why.empty()) {
            detail::remove_tree(staging);
            fail(r, Error::ManifestMismatch, "the unpacked version " + version + " fails its manifest: " + why, 0,
                 staging);
            return done();
        }
    }
    report(options, Step::VerifyManifest, 1, 1);
    if (cancelled(options)) return stop(r.kept_existing ? fs::path() : staging);
    report(options, Step::Stage, 0, 1);
    if (!r.kept_existing) {
        if (!MoveFileExW(staging.c_str(), final_dir.c_str(), MOVEFILE_WRITE_THROUGH)) {
            const DWORD code = GetLastError();
            detail::remove_tree(staging);
            fail_file(r, "cannot rename " + utf8(staging) + " to " + version, code, final_dir);
            return done();
        }
        r.log.push_back("version folder " + version + " unpacked and checked (" +
                        std::to_string(manifest->files.size()) + " files)");
    }
    report(options, Step::Stage, 1, 1);

    // 5. The loader, when the package's differs from the installed one.
    if (cancelled(options)) return stop();
    report(options, Step::Loader, 0, 1);
    const std::optional<std::string> loader_bytes = archive->read(*loader, error);
    if (!loader_bytes) {
        fail(r, Error::ZipRefused, "the package: " + error);
        return done();
    }
    const fs::path installed = game_dir / L"version.dll";
    const std::optional<std::string> installed_bytes = detail::read_file(installed, kMaxLoaderBytes);
    if (installed_bytes && *installed_bytes == *loader_bytes) {
        r.loader = LoaderStep::Same;
        r.log.push_back("loader: version.dll is the package's already");
    } else {
        const fs::path next = final_dir / widen(kLoaderNext);
        if (const DWORD code = detail::write_file(next, *loader_bytes); code != 0) {
            fail_file(r, "cannot write " + utf8(next), code, next);
            return done();
        }
        r.loader = place_loader(game_dir, next, retired_dir(anvil_dir, version), r);
        if (r.loader == LoaderStep::Waiting) r.path = utf8(next);
    }
    report(options, Step::Loader, 1, 1);

    // 6. The switch; once it starts, it finishes.
    if (cancelled(options)) return stop();
    report(options, Step::Switch, 0, 1);
    const uint32_t abi = r.loader == LoaderStep::Waiting ? loader_abi(options, installed) : manifest->loader_abi;
    switch_to(anvil_dir, version, *manifest, abi, r);
    if (!r.ok()) return done();

    // 7. anvil.toml, only when missing: once it exists it is the player's.
    const fs::path toml = anvil_dir / L"anvil.toml";
    if (player_toml != nullptr && !on_disk(toml)) {
        const std::optional<std::string> bytes = archive->read(*player_toml, error);
        if (bytes && detail::write_file(toml, *bytes) == 0) {
            r.wrote_anvil_toml = true;
            r.log.push_back("wrote anvil/anvil.toml, which was missing");
        } else {
            r.log.push_back("could not write the missing anvil/anvil.toml");
        }
    }
    report(options, Step::Switch, 1, 1);
    return done();
}

StageResult place_waiting_loader(const fs::path& game_dir, const StageOptions& options) {
    StageResult r;
    const fs::path anvil_dir = game_dir / L"anvil";
    const UpdateState state = read_update_state(anvil_dir);
    r.version = state.loader_waiting;
    if (r.version.empty()) {
        r.log.push_back("loader: nothing waits");
        return r;
    }
    if (!versions::valid_version_name(r.version)) {
        fail(r, Error::FileError, "update-state.toml's loader_waiting '" + r.version + "' is not a version");
        record(anvil_dir, r);
        return r;
    }
    const fs::path folder = versions::version_dir(anvil_dir, r.version);
    const fs::path next = folder / widen(kLoaderNext);
    std::string error;
    const std::optional<std::string> manifest_text = detail::read_file(folder / versions::kManifestName, 4u << 20);
    const std::optional<versions::Manifest> manifest =
        manifest_text ? versions::parse_manifest(*manifest_text, error) : std::nullopt;
    if (!on_disk(next) || !manifest) {
        fail(r, Error::FileError, "the waiting loader of " + r.version + " is gone; stage the version again", 0, next);
        record(anvil_dir, r);
        return r;
    }
    report(options, Step::Loader, 0, 1);
    r.loader = place_loader(game_dir, next, retired_dir(anvil_dir, r.version), r);
    if (r.loader == LoaderStep::Waiting) r.path = utf8(next);
    report(options, Step::Loader, 1, 1);
    report(options, Step::Switch, 0, 1);
    const uint32_t abi =
        r.loader == LoaderStep::Waiting ? loader_abi(options, game_dir / L"version.dll") : manifest->loader_abi;
    switch_to(anvil_dir, r.version, *manifest, abi, r);
    report(options, Step::Switch, 1, 1);
    record(anvil_dir, r);
    return r;
}

}  // namespace anvil::update
