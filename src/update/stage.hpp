#pragma once

// Staging an update package (ADR 0026 points 5, 6 and 9, spec §6): the
// version folder unpacked beside the others and checked against its manifest,
// the loader put in place by renames, and current.toml switched, so the next
// start uses the new version. Nothing of the running version is replaced.
#include "update/outcome.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace anvil::update {

inline constexpr const char* kLoaderNext = "version.dll.next";
inline constexpr const char* kLoaderRetired = "version.dll.retired";
// The string of the loader's version resource that names its ABI (spec §4's
// ANVIL_LOADER_ABI), e.g. "1". A version.dll without it counts as ABI 0: the
// layout before ADR 0026, or no Anvil, which loads no version folder.
inline constexpr const wchar_t* kLoaderAbiString = L"AnvilLoaderAbi";

// The loader ABI of a version.dll from its version resource (kLoaderAbiString);
// 0 when the file is missing or has no such string.
uint32_t installed_loader_abi(const std::filesystem::path& version_dll);

struct StageOptions {
    // The pin's version: the package must hold exactly this version folder.
    // Empty: take the one it holds.
    std::string expected_version;
    // The pin's min_loader_abi, which must equal the manifest's
    // core_min_loader_abi (spec §5); 0: not compared.
    uint32_t expected_min_loader_abi = 0;
    // The version this process runs, or "" (the Manager): its folder is
    // never removed or rewritten, even when it fails the check.
    std::string running_version;
    // The installed loader's ABI; empty: installed_loader_abi(). Tests set it.
    std::function<uint32_t(const std::filesystem::path& version_dll)> loader_abi_of;
    // Unpack (bytes of the version folder), VerifyManifest, Stage, Loader and
    // Switch, each before it starts and when it ends. May be empty.
    ProgressFn progress;
    // Polled before each step up to Switch and while unpacking: true stops
    // with Error::Cancelled, removing the staging folder. Once Switch starts
    // it finishes. May be empty.
    std::function<bool()> cancelled;
};

enum class LoaderStep {
    Same,      // the package's version.dll is the installed one
    Replaced,  // the new loader is in place for the next start
    Waiting,   // a rename failed: the old loader is back, version.dll.next waits (loader_waiting)
};

// error: ZipRefused (the zip checks, or not a package of one version folder
// with version.dll), ManifestMismatch (manifest.txt missing or not matched,
// also by the running version's folder), WriteDenied, DiskFull, FileError,
// Cancelled, and LoaderWaiting when the version needs the loader that could
// not be put in place (it is staged, not switched).
struct StageResult : Outcome {
    std::string version;         // the package's version
    bool kept_existing = false;  // anvil/versions/<v> was there with a valid manifest
    LoaderStep loader = LoaderStep::Same;
    bool switched = false;       // current.toml names the version, pending
    std::string not_switched;    // why not, when it was not switched
    std::string previous_before; // current.toml's `previous` before the switch
    bool wrote_anvil_toml = false;
    std::vector<std::string> log;  // what was done, for anvil.log
};

// Stages the package zip `package` (spec §6, steps 1 to 7) into the game
// folder `game_dir`, and records `staged`, `loader_waiting` and `error` in
// update-state.toml (§8).
StageResult stage_package(const std::filesystem::path& game_dir, const std::filesystem::path& package,
                          const StageOptions& options);

// The next try of a loader that waits (update-state.toml's loader_waiting):
// puts anvil/versions/<v>/version.dll.next in place, then switches to <v>
// when it waited for that loader. ok() with LoaderStep::Same when nothing waits.
StageResult place_waiting_loader(const std::filesystem::path& game_dir, const StageOptions& options);

}  // namespace anvil::update
