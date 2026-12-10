#pragma once

// The versioned install (ADR 0026, docs/spec/versioned-install-v1.md): each
// Anvil version in anvil/versions/<v>/ with its manifest.txt, and
// anvil/versions/current.toml naming the one that starts.
//
// This is the part the loader (version.dll) links as well as the core, the
// CLI and the Manager, so it depends on Windows and the C++ library only: no
// TOML or JSON library, no log. Its readers are strict and small; anything
// they do not understand counts as missing.
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::versions {

// The ABI between the loader and anvil_core.dll (spec §4).
inline constexpr uint32_t kLoaderAbi = 1;
// The oldest loader ABI this core works with.
inline constexpr uint32_t kCoreMinLoaderAbi = 1;

inline constexpr const wchar_t* kCoreDll = L"anvil_core.dll";
inline constexpr const char* kCoreDllName = "anvil_core.dll";
inline constexpr const char* kManifestName = "manifest.txt";
inline constexpr const char* kCurrentName = "current.toml";
inline constexpr const char* kStagingSuffix = ".staging";

// anvil/versions below the anvil folder.
std::filesystem::path versions_dir(const std::filesystem::path& anvil_dir);
// anvil/versions/<version>.
std::filesystem::path version_dir(const std::filesystem::path& anvil_dir, std::string_view version);
std::filesystem::path current_file(const std::filesystem::path& anvil_dir);

// A version folder's name (spec §1): SemVer characters only, no separator, no
// "..", not empty, at most 64 characters.
bool valid_version_name(std::string_view name);

// SemVer order of two version names (numeric core first, a pre-release below
// its release, pre-release identifiers numeric before alphanumeric).
// Names that do not parse order bytewise after those that do.
int compare_versions(std::string_view a, std::string_view b);

// ---- current.toml (spec §3) ------------------------------------------------

struct CurrentFile {
    std::string current;
    std::string previous;          // "" when there is none
    bool pending = false;          // `current` has not reached the main menu yet
    int pending_starts = 0;        // starts of `current` begun while pending
    std::string rolled_back_from;  // "" unless a rollback set it
};

// nullopt for a file that is missing, has another schema, lacks `current`,
// names an invalid version, or has a line this reader does not understand.
std::optional<CurrentFile> parse_current(std::string_view text);
std::optional<CurrentFile> read_current(const std::filesystem::path& file);
std::string format_current(const CurrentFile& file);
// current.toml.tmp, then MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH).
// Creates anvil/versions when missing. False with `error` on failure.
bool write_current(const std::filesystem::path& file, const CurrentFile& value, std::string& error);

// ---- anvil-withdrawn.txt (spec §8) ------------------------------------------

// The Anvil versions the team withdrew, as the last verified pin said (ADR 0026
// point 17): the updater and the Manager write it, the loader reads it at the
// next start.
struct Withdrawn {
    int64_t sequence = 0;               // the signed envelope's
    std::vector<std::string> versions;

    bool has(std::string_view version) const;
};

// <anvil>/data/anvil/anvil-withdrawn.txt.
std::filesystem::path withdrawn_file(const std::filesystem::path& anvil_dir);
// nullopt for anything that is not exactly the format.
std::optional<Withdrawn> parse_withdrawn_file(std::string_view text);
std::string format_withdrawn_file(const Withdrawn& withdrawn);
// No version when the file is missing or does not parse.
Withdrawn read_withdrawn(const std::filesystem::path& anvil_dir);
// Replaces the file, except by a list of a lower sequence than the file's, and
// writes nothing for a file that says the same or an empty list without a file.
// False with `error` on a failed write.
bool record_withdrawn(const std::filesystem::path& anvil_dir, const Withdrawn& withdrawn, std::string& error);

// ---- manifest.txt (spec §2) ------------------------------------------------

struct ManifestFile {
    std::string sha256;  // 64 lower-case hex
    uint64_t size = 0;
    std::string path;    // relative, '/'-separated
};

struct Manifest {
    std::string version;
    uint32_t loader_abi = 0;
    uint32_t core_min_loader_abi = 0;
    std::vector<ManifestFile> files;  // sorted bytewise by path

    const ManifestFile* find(std::string_view path) const;
};

// nullopt with `error` for anything that is not exactly the format.
std::optional<Manifest> parse_manifest(std::string_view text, std::string& error);
std::string format_manifest(const Manifest& manifest);
// The manifest of a folder as it is: every file below it but manifest.txt,
// hashed. The release build and the tests make manifests with it.
std::optional<Manifest> manifest_of_folder(const std::filesystem::path& folder, std::string version,
                                           std::string& error);

// SHA-256 of a file, 64 lower-case hex; "" when it cannot be read.
std::string sha256_file(const std::filesystem::path& file);

// The check a start makes (spec §2): the manifest parses and names the
// folder's version, every listed file has its size, and anvil_core.dll its
// hash. "" when it passes, else the reason.
std::string check_at_start(const std::filesystem::path& folder, std::string_view version);
// The check staging makes: every listed file's size and hash, no file that
// is not listed, and a core_min_loader_abi this build's loader ABI meets. "" when it passes.
std::string check_full(const std::filesystem::path& folder, std::string_view version);

// ---- the loader's choice (spec §3) -----------------------------------------

struct Choice {
    std::string version;             // "" when no version is usable: start without Anvil
    bool write = false;              // current.toml changes: write `updated`
    CurrentFile updated;
    bool pending = false;            // this start is a pending version's
    bool rolled_back = false;        // this start went back from `rolled_back_from`
    std::string rolled_back_from;
    std::vector<std::string> log;    // what the loader decided, for anvil.log
};

// What the loader starts: `current` (counting a pending start), `previous`
// after two failed starts of a pending `current` or when the team withdrew
// `current`, or with no usable current.toml the highest usable folder.
// `previous` starts only when it passes the start's check; a withdrawn
// `current` without such a `previous`, or whose `previous` is withdrawn too,
// stays. `usable(version)` is the start's
// check of that folder ("" when it passes); `folders` lists the names of
// anvil/versions' sub-folders. Pure, so the tests drive it.
Choice choose_version(const std::optional<CurrentFile>& current, const std::vector<std::string>& folders,
                      const std::function<std::string(const std::string&)>& usable, const Withdrawn& withdrawn = {});

// The names of anvil/versions' sub-folders that are valid version names (no
// staging folders).
std::vector<std::string> version_folders(const std::filesystem::path& anvil_dir);

// The core, once a start reaches the main menu: clears `pending` of
// current.toml when it names `version`. "" or the reason it could not:
// kFolderBusyReason when another writer holds FolderLock.
// The version current.toml names, when its folder is there: what the next
// start loads (tools read it; the loader's own choice is choose_version).
// nullopt in the layout before ADR 0026.
std::optional<std::string> installed_version(const std::filesystem::path& anvil_dir);
// The standard plugins of that version, <version folder>/plugins; without
// one, anvil/plugins (the layout before ADR 0026).
std::filesystem::path installed_standard_plugins(const std::filesystem::path& anvil_dir);

// Retention (spec §6): removes the version folders of anvil/versions other
// than current.toml's `current`, `previous` and `rolled_back_from` and the
// names in `keep` (update-state.toml's `staged` and `loader_waiting`), and
// `.staging` folders last written more than `staging_age` ago. It holds
// FolderLock and removes nothing when another writer holds it. It follows no
// junction, and it removes a folder's anvil_core.dll first, leaving the
// folder whole when that fails (another game has it mapped). Returns one line per folder removed or left, for anvil.log. Without a
// readable current.toml it removes nothing.
std::vector<std::string> remove_old_versions(const std::filesystem::path& anvil_dir,
                                             std::chrono::seconds staging_age = std::chrono::hours(24),
                                             const std::vector<std::string>& keep = {});

std::string mark_reached_menu(const std::filesystem::path& anvil_dir, std::string_view version);

// Whether this process may replace current.toml (anvil#865): false when Windows
// refuses it (access denied, or the file is read-only), as in a game folder only
// an administrator can write after the Manager's elevated install. There the
// loader cannot count a pending version's starts, so it never goes back on its
// own, and the core cannot clear `pending`. True when the file is missing or
// any other error comes up. Writes nothing lasting: a probe file next to it
// that is deleted on close.
bool current_replaceable(const std::filesystem::path& anvil_dir);

// One writer at a time per game folder: the Manager and the in-game updater
// take this named mutex (Local\, keyed by the folder's full path in lower
// case) around everything that writes anvil/versions, version.dll,
// current.toml or update-state.toml; the loader's write of current.toml, the
// mark of a version that reached the menu and the retention take it without
// waiting and leave their write for a later start when it is held. The owning
// thread may take it again.
class FolderLock {
public:
    FolderLock(const std::filesystem::path& game_dir, unsigned long wait_ms);
    ~FolderLock();
    FolderLock(const FolderLock&) = delete;
    FolderLock& operator=(const FolderLock&) = delete;
    bool held() const { return held_; }

private:
    void* mutex_ = nullptr;
    bool held_ = false;
};

// The game folder of `anvil_dir` (<game>/anvil), for FolderLock.
std::filesystem::path game_dir_of(const std::filesystem::path& anvil_dir);

// What remove_old_versions and mark_reached_menu answer when another writer
// holds the folder.
inline constexpr std::string_view kFolderBusyReason = "another Anvil update works on this game folder";

}  // namespace anvil::versions
