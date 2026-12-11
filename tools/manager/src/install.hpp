#pragma once

#include "core/loader_files.hpp"
#include "core/platform.hpp"
#include "zip.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace anvil::manager {

// The Anvil package the Manager carries (issue #59): version.dll and anvil/
// as `cmake --install --component anvil` lays them out, of the Manager's own
// version. Since ADR 0026 that is the loader and one version folder,
// anvil/versions/<version>/ with the core, the standard plugins and
// manifest.txt. Every file belongs to Anvil except anvil/anvil.toml, which is
// the player's once it exists.
struct Package {
    ZipArchive zip;
    std::string version;
    struct File {
        std::string path;    // as in the zip: "version.dll", "anvil/versions/1.29.0/plugins/anvil-game/plugin.toml"
        std::string sha256;  // upper-case hex
    };
    std::vector<File> files;
    std::vector<std::string> standard_plugins;  // the folders of <version_folder>/plugins/ in the package
    std::string version_folder;                 // "anvil/versions/<version>"
};

inline constexpr const char* kPlayerToml = "anvil/anvil.toml";
inline constexpr const char* kManagerExe = "AnvilManager.exe";
// The crash helper process (ADR 0022): it runs next to each game and can
// outlive it by a moment, while it records how the start ended.
// Before ADR 0026 it was anvil/anvil-crash.exe; since, it is in each version
// folder. Any anvil-crash.exe below <EU4>/anvil counts.
inline constexpr const char* kCrashHelperExe = "anvil/anvil-crash.exe";
// How long a step on a file in use waits for the crash helper processes of
// its folder before it tries once more.
inline constexpr uint32_t kCrashHelperWaitMs = 5000;

// Checks that `zip` is a package (version.dll, anvil/anvil.toml, the version
// folder's manifest.txt, at least one standard plugin in it) and hashes its
// files.
std::optional<Package> load_package(ZipArchive zip, std::string version, std::string& error);

// ProductName and ProductVersion of a DLL's version resource (anvil_core,
// shared with `anvil check --game`).
using anvil::DllProduct;
using anvil::read_dll_product;

// The Machine of a PE file's header (0x014C: 32-bit x86, 0x8664: x64);
// nullopt when it is not a PE file.
std::optional<uint16_t> pe_machine(const std::filesystem::path& file);

// A legacy text patch (lab#104, GLOSSARY.md): EU4DLL or EU4 Unicode Patch, a
// version.dll loader with its files, which Anvil replaces. Recognized by its
// files, not by release hashes.
struct LegacyPatch {
    enum class Kind { Eu4dll, UnicodePatch };
    Kind kind = Kind::Eu4dll;
    // Its files and folders in the game folder other than version.dll,
    // '/'-separated: "plugins/plugin64.dll", "gfx/fonts/eu4-unicode".
    std::vector<std::string> files;
};
const char* legacy_patch_name(LegacyPatch::Kind kind);  // "EU4DLL", "EU4 Unicode Patch"

// Where a replace keeps what it moves out of the game folder: outside anvil/,
// so removing everything of Anvil keeps it.
inline constexpr const char* kLegacyBackup = "anvil-legacy-backup";

// The file a replace writes into its backup folder once everything it moves
// is there (M2, #541). A folder without it is an interrupted replace: the
// next install moves what is left of the patch into it.
inline constexpr const char* kBackupComplete = ".anvil-complete";

// A folder of anvil-legacy-backup/: what one replace moved there, laid out as
// in the game folder.
struct LegacyBackup {
    std::string folder;              // "anvil-legacy-backup/eu4dll-2026-11-09"
    std::string name;                // what it holds: "EU4DLL", "EU4DLL + EU4 Unicode Patch", "version.dll"
    std::vector<std::string> files;  // below the folder: "version.dll", "plugins/plugin64.dll" (not the marker)
    // Of `files`, those whose place in the game folder holds another file
    // (Anvil's version.dll not counted: uninstalling removes it).
    std::vector<std::string> taken;
    bool complete = false;  // it has kBackupComplete
};

// What a game folder holds, compared with the package.
struct Installation {
    enum class Dll { Missing, Anvil, Foreign };
    Dll dll = Dll::Missing;
    // EU4 Harmony beside Anvil (design §2): the foreign version.dll is Harmony's;
    // either loader's file waits parked as version.dll.harmony or .anvil; and
    // another mod's file has one of those names, which no plan touches.
    bool harmony = false;
    bool harmony_parked = false, anvil_parked = false;
    bool harmony_name_taken = false, anvil_name_taken = false;
    // The installed Anvil: anvil/versions/current.toml's version (ADR 0026),
    // else, in the layout before it, Anvil's version.dll's ProductVersion.
    std::string dll_version;
    std::string loader_version;    // Anvil's version.dll (the loader since ADR 0026): its ProductVersion
    std::string current_version;   // anvil/versions/current.toml's `current`; "" without one
    std::string previous_version;  // ... and its `previous`
    std::string rolled_back_from;  // ... and its `rolled_back_from`: a version that failed to start here
    bool previous_withdrawn = false;     // the Anvil team withdrew previous_version (ADR 0026 point 17) ...
    bool rolled_back_withdrawn = false;  // ... or rolled_back_from: not offered to go back to or to try again
    // `current` is pending and this process may not replace current.toml (a folder only an
    // administrator can write): Anvil does not go back on its own there (anvil#865).
    bool rollback_off = false;
    // Anvil's folder is there and this process, with the player's rights as the game has them, may
    // not write in it: no anvil.log, no crash reports, and no safe start (anvil#817).
    bool unwritable = false;
    bool switch_needed = false;    // current.toml does not name the package's version
    // What the layout before ADR 0026 left that the version folder replaces:
    // anvil/plugins/<standard plugin>, anvil/anvil-crash.exe, anvil/docs.
    std::vector<std::string> old_layout;
    // With a foreign version.dll, or an `unfinished` backup: the legacy text
    // patches its folder has (EU4DLL first); empty for a proxy Anvil does not know.
    std::vector<LegacyPatch> legacy;
    // The newest backup folder ("eu4dll-2026-11-09") when it has no
    // kBackupComplete and version.dll is not foreign: a replace was
    // interrupted, and the next install finishes it there. Empty: none.
    std::string unfinished;
    // Files below <EU4>/plugins that no recognized patch has; they stay.
    std::vector<std::string> other_plugins;
    std::vector<std::string> backup_folders;  // the folders of anvil-legacy-backup/, by name
    std::optional<LegacyBackup> backup;       // the newest of them
    bool anvil_folder = false;    // <EU4>/anvil exists
    bool manager_copy = false;    // <EU4>/AnvilManager.exe exists
    bool manager_current = false;  // ... and has the bytes of the running Manager
    std::vector<std::string> missing;    // package files that are not there (anvil.toml included)
    std::vector<std::string> differing;  // package files with other bytes (not anvil.toml)
    std::vector<std::string> extra;      // files in a standard plugin's folder the package does not have

    bool installed() const { return dll == Dll::Anvil; }
    // A legacy text patch replaced Anvil's version.dll (its instructions may say
    // to reinstall it): the anvil folder with the player's plugins is still there.
    bool legacy_over_anvil() const { return dll == Dll::Foreign && !legacy.empty() && anvil_folder; }
    // "EU4DLL", "EU4 Unicode Patch" or both joined by " + "; empty without one.
    std::string legacy_name() const;
    // Anvil of the package's version with every file as the package has it.
    bool intact() const;
};

// `manager_exe` is the running AnvilManager.exe (empty: not compared).
Installation inspect_installation(const Package& package, const std::filesystem::path& game_dir,
                                  const std::filesystem::path& manager_exe = {});

struct Step {
    enum class Kind {
        Write,          // a package file
        CopyManager,    // the running AnvilManager.exe to <EU4>/AnvilManager.exe
        Remove,         // a file
        RemoveTree,     // a folder with everything in it
        RemoveIfEmpty,  // a folder, when nothing is left in it
        RemoveManager,  // <EU4>/AnvilManager.exe, possibly the running exe
        Move,           // a file or folder to `to`, creating its folder; never over something
        Mark,           // an empty file (kBackupComplete), creating its folder
        Switch,         // anvil/versions/current.toml names `path` (a version) as the one that starts
        Verify,         // the version folder of `path` (a version) against its manifest.txt, in full; the plan
                        // stops here when it fails, before the loader and the switch
    };
    Kind kind = Kind::Write;
    std::string path;  // relative to the game folder, '/'-separated
    std::string to;    // Move: where it goes, relative to the game folder
};

struct Plan {
    std::vector<Step> steps;
    std::vector<std::string> notes;  // what the player should know before it runs
    std::string refused;             // why the plan cannot run; steps are then empty
};

// Install, update and repair are one plan: every package file that is
// missing or differs is written (anvil.toml only when missing: the player's
// settings stay), files in the package's version folder that the package does
// not have are removed, current.toml is switched to the package's version
// (ADR 0026: the version it names until then is kept as `previous`), and the
// Manager copies itself into the folder when `manager_exe` is given, is not
// that file and the copy there differs. Spec §6's order: the version
// folder's files, a Verify of the folder against its manifest (the plan
// stops there if it fails), the loader (version.dll), then the switch, so
// nothing starts a folder that is not whole; after them go the files the
// layout before ADR 0026 left (`old_layout`). A version that failed to start
// here (current.toml's `rolled_back_from`) is repaired but not switched to. A version.dll that is
// not Anvil's (another mod's proxy) is refused unless `replace_foreign_dll`.
// A legacy text patch is replaced without it, the plan being the one
// confirmation (lab#104). Either way a foreign version.dll is not
// overwritten: it moves first, with the patch's files, to a new folder
// anvil-legacy-backup/<patch>-<date>, so the game is vanilla from the first
// step; a <EU4>/plugins left empty goes. `date` ("2026-11-09") names the
// folder; empty: today. The moves end with the folder's kBackupComplete. An
// `unfinished` backup is finished instead of starting a new one: what is
// left of the patch moves into it, then its marker (M2, #541). EU4 Harmony's
// version.dll, also only with `replace_foreign_dll`, is parked as
// version.dll.harmony instead (design §2); a parked Anvil goes.
Plan plan_install(const Package& package, const Installation& installation, const std::filesystem::path& game_dir,
                  const std::filesystem::path& manager_exe, bool replace_foreign_dll, std::string date = {});

// Uninstall (issue #59): version.dll first (only Anvil's), so the game is
// vanilla at once, then anvil/versions (every version folder) and what the
// layout before ADR 0026 left, the package's other files except anvil.toml,
// and AnvilManager.exe; the player's plugins, anvil/data,
// the crash reports, the logs and anvil.toml stay; an empty anvil/crashes
// goes. With `everything` the whole anvil/ folder goes too. With
// `restore_backup` and a backup, its files go back last (version.dll the
// very last), except those whose place is taken, and the emptied backup
// folder goes. A parked Anvil goes too; a parked Harmony stays, or with
// `restore_backup` becomes version.dll again, and then no backup goes back.
Plan plan_uninstall(const Package& package, const Installation& installation, bool everything,
                    bool restore_backup = false);

// The switch to EU4 Harmony (design §2): Anvil's version.dll is parked as
// version.dll.anvil and Harmony's parked file takes its place. Refused when
// Harmony is not parked or version.dll is another mod's. A switch that stopped
// between the two renames (no version.dll) is finished.
Plan plan_switch_to_harmony(const Installation& installation);

struct ApplyResult {
    bool ok = true;
    std::string error;           // the step that failed and why; the steps before it are done
    bool access_denied = false;  // Windows refused access: elevation may help
    // RemoveManager found the running exe: the caller removes it after exiting.
    bool manager_left = false;
    // A crash helper process of the folder still held a file after the wait
    // (`access_denied` is then false: elevation would not help).
    bool helper_running = false;
    size_t done = 0;
};

// Runs the steps in order and stops at the first that fails. Files are
// written through a temporary file each; a folder is removed only below the
// game folder. A write or removal refused access while a crash helper process
// runs from the folder (anvil/anvil-crash.exe, which can outlive its game by a
// moment) waits up to `crash_helper_wait_ms` for it to end and runs once more.
ApplyResult apply_plan(const Package& package, const Plan& plan, const std::filesystem::path& game_dir,
                       const std::filesystem::path& manager_exe, uint32_t crash_helper_wait_ms = kCrashHelperWaitMs);

}  // namespace anvil::manager
