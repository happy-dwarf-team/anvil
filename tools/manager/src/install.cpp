#include "install.hpp"

#include "core/game_build.hpp"
#include "core/log.hpp"
#include "core/versions.hpp"
#include "files.hpp"
#include "game.hpp"
#include "i18n/translate.hpp"
#include "mods.hpp"

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>

namespace anvil::manager {
namespace {

namespace fs = std::filesystem;

fs::path below(const fs::path& game_dir, std::string_view relative) {
    return game_dir / fs::path(widen(relative)).make_preferred();
}

// The standard plugin a package path belongs to: the folder below
// <version folder>/plugins/ (ADR 0026), "" for any other path.
std::string plugin_folder_of(std::string_view path) {
    constexpr std::string_view versions = "anvil/versions/";
    if (!path.starts_with(versions)) return {};
    const size_t folder_end = path.find('/', versions.size());
    if (folder_end == std::string_view::npos) return {};
    const std::string prefix = std::string(path.substr(0, folder_end)) + "/plugins/";
    if (!path.starts_with(prefix)) return {};
    const size_t slash = path.find('/', prefix.size());
    return slash == std::string_view::npos ? std::string() : std::string(path.substr(prefix.size(), slash - prefix.size()));
}

bool is_dir(const fs::path& path) {
    std::error_code ec;
    return fs::is_directory(path, ec);
}

bool is_file(const fs::path& path) {
    std::error_code ec;
    return fs::is_regular_file(path, ec);
}

// A file, folder or link at `path`, without following a link.
bool present(const fs::path& path) {
    std::error_code ec;
    return fs::exists(fs::symlink_status(path, ec));
}

std::string relative_text(const fs::path& path, const fs::path& base) {
    const auto relative = path.lexically_relative(base).generic_u8string();
    return std::string(relative.begin(), relative.end());
}

bool same_name(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

// `path` is `item` or below it (Windows' names: any case).
bool within(std::string_view path, std::string_view item) {
    return same_name(path, item) || (path.size() > item.size() && path[item.size()] == '/' &&
                                     same_name(path.substr(0, item.size()), item));
}

// The files of each legacy text patch, as their packages lay them out (lab#104:
// EU4DLL release 93, EU4 Unicode Patch v0.1.16); version.dll is apart.
constexpr const char* kEu4dllFiles[] = {".dist.v1.json",          "README.md",          "plugins/plugin64.dll",
                                        "plugins/plugin.ini",     "plugins/Plugin.dll", "plugins/dllautoupdater.exe",
                                        "plugins/autoupdate64.bat"};
constexpr const char* kUnicodePatchFiles[] = {"plugins/eu4_unicode_patch.dll", "plugins/eu4_unicode_patch",
                                              "plugins/eu4_unicode_patch.log", "gfx/fonts/eu4-unicode"};

const char* legacy_patch_id(LegacyPatch::Kind kind) {
    return kind == LegacyPatch::Kind::Eu4dll ? "eu4dll" : "eu4-unicode-patch";
}

std::vector<LegacyPatch> find_legacy_patches(const fs::path& game_dir) {
    std::vector<LegacyPatch> out;
    // EU4DLL: its plugin, its update list, or its 32-bit d3d9.dll, which the
    // 64-bit game never loads.
    const bool d3d9 = pe_machine(game_dir / "d3d9.dll") == uint16_t(IMAGE_FILE_MACHINE_I386);
    if (present(game_dir / "plugins" / "plugin64.dll") || present(game_dir / ".dist.v1.json") || d3d9) {
        LegacyPatch patch{LegacyPatch::Kind::Eu4dll, {}};
        if (d3d9) patch.files.push_back("d3d9.dll");
        for (const char* file : kEu4dllFiles) {
            if (present(below(game_dir, file))) patch.files.push_back(file);
        }
        out.push_back(std::move(patch));
    }
    if (present(game_dir / "plugins" / "eu4_unicode_patch.dll")) {
        LegacyPatch patch{LegacyPatch::Kind::UnicodePatch, {}};
        for (const char* file : kUnicodePatchFiles) {
            if (present(below(game_dir, file))) patch.files.push_back(file);
        }
        std::vector<std::string> logs;  // EU4UnicodePatch.<something>.txt next to eu4.exe
        std::error_code ec;
        for (fs::directory_iterator it(game_dir, ec), end; !ec && it != end; it.increment(ec)) {
            const std::string name = relative_text(it->path(), game_dir);
            if (name.size() > 20 && same_name(name.substr(0, 16), "EU4UnicodePatch.") &&
                same_name(name.substr(name.size() - 4), ".txt") && it->is_regular_file(ec)) {
                logs.push_back(name);
            }
        }
        std::sort(logs.begin(), logs.end());
        patch.files.insert(patch.files.end(), logs.begin(), logs.end());
        out.push_back(std::move(patch));
    }
    return out;
}

// "eu4dll-2026-11-09-2" as (date, number) for sorting; the number of the
// first folder of a day is 1. Other names sort first.
std::pair<std::string, int> backup_order(std::string_view name) {
    const auto digits = [](std::string_view text) {
        return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
    };
    const auto date_at = [&](size_t at) {
        if (at < 1 || at + 10 > name.size() || name[at - 1] != '-') return false;
        const std::string_view date = name.substr(at, 10);
        return digits(date.substr(0, 4)) && date[4] == '-' && digits(date.substr(5, 2)) && date[7] == '-' &&
               digits(date.substr(8, 2));
    };
    if (name.size() >= 11 && date_at(name.size() - 10)) return {std::string(name.substr(name.size() - 10)), 1};
    const size_t dash = name.rfind('-');
    if (dash != std::string_view::npos && digits(name.substr(dash + 1)) && dash >= 10 && date_at(dash - 10)) {
        return {std::string(name.substr(dash - 10, 10)), std::atoi(std::string(name.substr(dash + 1)).c_str())};
    }
    return {{}, 0};
}

// What a backup folder holds, from its name.
std::string backup_name(std::string_view folder) {
    if (folder.starts_with("eu4dll+eu4-unicode-patch-")) return "EU4DLL + EU4 Unicode Patch";
    if (folder.starts_with("eu4dll-")) return "EU4DLL";
    if (folder.starts_with("eu4-unicode-patch-")) return "EU4 Unicode Patch";
    return "version.dll";
}

std::string today() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    char text[16] = {};
    std::snprintf(text, sizeof(text), "%04u-%02u-%02u", now.wYear, now.wMonth, now.wDay);
    return text;
}

std::string joined(const std::vector<std::string>& items) {
    std::string out;
    for (const std::string& item : items) out += (out.empty() ? "" : ", ") + item;
    return out;
}

// What waiting for the crash helper processes of a folder found.
enum class HelperWait {
    None,     // none ran from the folder
    Ended,    // one or more ran, and all have ended
    Running,  // one still runs after the wait
};

// Whether `path` is below `folder` (any case, either slash).
bool below_folder(const fs::path& path, const fs::path& folder) {
    std::wstring p = path.lexically_normal().wstring(), f = folder.lexically_normal().wstring();
    for (auto& c : p) c = c == L'/' ? L'\\' : static_cast<wchar_t>(towlower(c));
    for (auto& c : f) c = c == L'/' ? L'\\' : static_cast<wchar_t>(towlower(c));
    if (!f.empty() && f.back() != L'\\') f += L'\\';
    return p.size() > f.size() && p.compare(0, f.size(), f) == 0;
}

// Waits up to `wait_ms` for the crash helper processes running from
// <game>/anvil/anvil-crash.exe (ADR 0022). One that cannot be opened is not
// waited for.
HelperWait wait_for_crash_helpers(const fs::path& game_dir, uint32_t wait_ms) {
    const fs::path exe = game_dir / kCrashHelperExe;
    std::vector<HANDLE> helpers;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return HelperWait::None;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        if (_wcsicmp(entry.szExeFile, L"anvil-crash.exe") != 0) continue;  // anywhere below <EU4>/anvil (ADR 0026)
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, entry.th32ProcessID);
        if (process == nullptr) continue;
        wchar_t path[MAX_PATH * 4] = {};
        DWORD size = static_cast<DWORD>(std::size(path));
        if (QueryFullProcessImageNameW(process, 0, path, &size) != 0 &&
            (same_file(path, exe) || below_folder(path, game_dir / "anvil"))) {
            helpers.push_back(process);
        } else {
            CloseHandle(process);
        }
    }
    CloseHandle(snapshot);
    if (helpers.empty()) return HelperWait::None;
    const ULONGLONG until = GetTickCount64() + wait_ms;
    bool running = false;
    for (const HANDLE process : helpers) {
        const ULONGLONG now = GetTickCount64();
        const DWORD left = now < until ? static_cast<DWORD>(until - now) : 0;
        running = running || WaitForSingleObject(process, left) != WAIT_OBJECT_0;
        CloseHandle(process);
    }
    return running ? HelperWait::Running : HelperWait::Ended;
}

// Why a step failed; an empty `why` is a step done.
struct StepFailure {
    std::string why;
    DWORD code = 0;       // the Windows error, 0 when `why` says it all
    bool denied = false;  // Windows refused access (a file in use too)
};

}  // namespace

std::optional<uint16_t> pe_machine(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    char header[0x400] = {};
    in.read(header, sizeof(header));
    const size_t got = static_cast<size_t>(in.gcount());
    if (got < 0x40 || header[0] != 'M' || header[1] != 'Z') return std::nullopt;
    uint32_t pe = 0;
    std::memcpy(&pe, header + 0x3C, 4);
    if (pe > got - 6 || std::memcmp(header + pe, "PE\0\0", 4) != 0) return std::nullopt;
    uint16_t machine = 0;
    std::memcpy(&machine, header + pe + 4, 2);
    return machine;
}

const char* legacy_patch_name(LegacyPatch::Kind kind) {
    return kind == LegacyPatch::Kind::Eu4dll ? "EU4DLL" : "EU4 Unicode Patch";
}

std::string Installation::legacy_name() const {
    std::string out;
    for (const LegacyPatch& patch : legacy) out += (out.empty() ? "" : " + ") + std::string(legacy_patch_name(patch.kind));
    return out;
}

std::optional<Package> load_package(ZipArchive zip, std::string version, std::string& error) {
    Package package{std::move(zip), std::move(version), {}, {}, {}};
    package.version_folder = "anvil/versions/" + package.version;
    std::set<std::string> plugins;
    for (const ZipEntry& entry : package.zip.entries()) {
        const auto bytes = package.zip.read(entry, error);
        if (!bytes) return std::nullopt;
        package.files.push_back({entry.path, sha256_bytes(bytes->data(), bytes->size())});
        if (const std::string folder = plugin_folder_of(entry.path); !folder.empty()) plugins.insert(folder);
    }
    if (package.zip.find("version.dll") == nullptr || package.zip.find(kPlayerToml) == nullptr || plugins.empty() ||
        package.zip.find(package.version_folder + "/manifest.txt") == nullptr) {
        error = "the package has no version.dll, anvil/anvil.toml, " + package.version_folder +
                "/manifest.txt or standard plugins";
        return std::nullopt;
    }
    for (const Package::File& file : package.files) {
        if (file.path == "version.dll" || file.path == kPlayerToml || file.path == "anvil/plugins/README.txt") continue;
        if (!file.path.starts_with(package.version_folder + "/")) {
            error = "the package has a file outside its version folder: " + file.path;
            return std::nullopt;
        }
    }
    package.standard_plugins.assign(plugins.begin(), plugins.end());
    return package;
}

bool Installation::intact() const {
    return dll == Dll::Anvil && differing.empty() && extra.empty() && old_layout.empty() && !switch_needed &&
           (unfinished.empty() || legacy.empty()) &&
           std::all_of(missing.begin(), missing.end(), [](const std::string& path) { return path == kPlayerToml; });
}

Installation inspect_installation(const Package& package, const fs::path& game_dir, const fs::path& manager_exe) {
    Installation out;
    const fs::path dll = game_dir / "version.dll";
    if (is_file(dll)) {
        const auto product = read_dll_product(dll);
        if (product && product->name == "Anvil") {
            out.dll = Installation::Dll::Anvil;
            out.loader_version = product->version;
            out.dll_version = product->version;
        } else {
            out.dll = Installation::Dll::Foreign;
            out.harmony = loaders::loader_of(dll) == loaders::Loader::Harmony;
        }
    }
    const auto look = [&](loaders::Loader loader, bool& parked, bool& taken) {
        const fs::path file = game_dir / loaders::parked_name(loader);
        if (!present(file)) return;
        (loaders::loader_of(file) == loader ? parked : taken) = true;
    };
    look(loaders::Loader::Harmony, out.harmony_parked, out.harmony_name_taken);
    look(loaders::Loader::Anvil, out.anvil_parked, out.anvil_name_taken);
    {
        std::error_code ec;
        for (fs::directory_iterator it(game_dir / kLegacyBackup, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_directory(ec) && !it->is_symlink(ec)) out.backup_folders.push_back(relative_text(it->path(), game_dir / kLegacyBackup));
        }
        std::sort(out.backup_folders.begin(), out.backup_folders.end(), [](const std::string& a, const std::string& b) {
            return std::make_pair(backup_order(a), a) < std::make_pair(backup_order(b), b);
        });
    }
    // An interrupted replace (M2, #541): its version.dll moved, the rest of the patch may still be here.
    if (out.dll != Installation::Dll::Foreign && !out.backup_folders.empty() &&
        !present(game_dir / kLegacyBackup / widen(out.backup_folders.back()) / kBackupComplete)) {
        out.unfinished = out.backup_folders.back();
    }
    // A patch's files beside Harmony's version.dll are leftovers: nothing loads them.
    if ((out.dll == Installation::Dll::Foreign && !out.harmony) || !out.unfinished.empty()) {
        out.legacy = find_legacy_patches(game_dir);
    }
    if (!out.legacy.empty() && is_dir(game_dir / "plugins")) {
        std::vector<fs::path> files;
        list_files(game_dir / "plugins", files);
        for (const fs::path& file : files) {
            const std::string path = relative_text(file, game_dir);
            const bool theirs = std::any_of(out.legacy.begin(), out.legacy.end(), [&](const LegacyPatch& patch) {
                return std::any_of(patch.files.begin(), patch.files.end(),
                                   [&](const std::string& item) { return within(path, item); });
            });
            if (!theirs) out.other_plugins.push_back(path);
        }
        std::sort(out.other_plugins.begin(), out.other_plugins.end());
    }
    if (!out.backup_folders.empty()) {
        LegacyBackup backup;
        backup.folder = std::string(kLegacyBackup) + "/" + out.backup_folders.back();
        backup.name = backup_name(out.backup_folders.back());
        const fs::path folder = below(game_dir, backup.folder);
        std::vector<fs::path> files;
        list_files(folder, files);
        for (const fs::path& file : files) {
            const std::string path = relative_text(file, folder);
            if (same_name(path, kBackupComplete)) {
                backup.complete = true;  // Anvil's, not the patch's: it never goes back
                continue;
            }
            backup.files.push_back(path);
            const bool anvil_dll = same_name(path, "version.dll") && out.dll == Installation::Dll::Anvil;
            if (!anvil_dll && present(below(game_dir, path))) backup.taken.push_back(path);
        }
        std::sort(backup.files.begin(), backup.files.end());
        std::sort(backup.taken.begin(), backup.taken.end());
        if (!backup.files.empty()) out.backup = std::move(backup);
    }
    out.anvil_folder = is_dir(game_dir / "anvil");
    if (out.anvil_folder && out.dll == Installation::Dll::Anvil) {
        // What the game writes at each start, and the folder of its crash reports. Only a refusal
        // counts: a running game holds its log open.
        const fs::path anvil = game_dir / "anvil";
        fs::path refused;
        for (const fs::path& file : {anvil / "anvil.log", anvil / "data" / "anvil" / "start-journal.txt",
                                     anvil / "crashes" / "crash.txt"}) {
            if (refused_write({file}, refused) == ERROR_ACCESS_DENIED) out.unwritable = true;
        }
    }
    if (const auto current = versions::read_current(versions::current_file(game_dir / "anvil"))) {
        out.current_version = current->current;
        out.previous_version = current->previous;
        out.rolled_back_from = current->rolled_back_from;
        const versions::Withdrawn withdrawn = versions::read_withdrawn(game_dir / "anvil");
        out.previous_withdrawn = withdrawn.has(out.previous_version);
        out.rolled_back_withdrawn = withdrawn.has(out.rolled_back_from);
        // anvil#865: the loader cannot count a pending version's starts where current.toml cannot be replaced.
        out.rollback_off = current->pending && !versions::current_replaceable(game_dir / "anvil");
        if (out.dll == Installation::Dll::Anvil) out.dll_version = current->current;
    }
    // A version that failed to start here twice is not switched to again by a repair (ADR 0026 point 7).
    out.switch_needed = out.current_version != package.version && out.rolled_back_from != package.version;
    for (const std::string& plugin : package.standard_plugins) {
        if (present(below(game_dir, "anvil/plugins/" + plugin))) out.old_layout.push_back("anvil/plugins/" + plugin);
    }
    if (is_file(game_dir / "anvil" / "anvil-crash.exe")) out.old_layout.push_back("anvil/anvil-crash.exe");
    if (is_dir(game_dir / "anvil" / "docs")) out.old_layout.push_back("anvil/docs");
    out.manager_copy = is_file(game_dir / kManagerExe);
    out.manager_current = out.manager_copy && !manager_exe.empty() &&
                          (same_file(manager_exe, game_dir / kManagerExe) ||
                           sha256_file(manager_exe) == sha256_file(game_dir / kManagerExe));
    // A standard plugin's folder that is a link (a junction to a build folder,
    // say): what it points to is not Anvil's to change. The link itself goes
    // (remove_tree removes only the link) and the folder is written anew.
    std::set<std::string> linked;
    for (const std::string& plugin : package.standard_plugins) {
        const std::string folder = package.version_folder + "/plugins/" + plugin;
        const DWORD a = GetFileAttributesW(below(game_dir, folder).c_str());
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT) != 0) linked.insert(plugin);
    }
    // Windows' names match in any case: a file on disk as Plugin.toml is the
    // package's plugin.toml, not an extra file to remove.
    const auto folded = [](std::string path) {
        for (char& c : path) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return path;
    };
    std::set<std::string> known;
    for (const Package::File& file : package.files) {
        known.insert(folded(file.path));
        const fs::path path = below(game_dir, file.path);
        if (linked.contains(plugin_folder_of(file.path))) {
            out.missing.push_back(file.path);
        } else if (!is_file(path)) {
            out.missing.push_back(file.path);
        } else if (file.path != kPlayerToml && sha256_file(path) != file.sha256) {
            out.differing.push_back(file.path);
        }
    }
    for (const std::string& plugin : package.standard_plugins) {
        if (linked.contains(plugin)) out.extra.push_back(package.version_folder + "/plugins/" + plugin);
    }
    // Every file of the package's version folder that the package does not
    // have (ADR 0026: the folder is the package's alone). The updater's
    // version.dll.next and .retired are its own.
    if (const fs::path folder = below(game_dir, package.version_folder); is_dir(folder)) {
        std::vector<fs::path> files;
        list_files(folder, files);
        for (const fs::path& file : files) {
            const auto relative = file.lexically_relative(game_dir).generic_u8string();
            const std::string path(relative.begin(), relative.end());
            const std::wstring name = file.filename().wstring();
            if (_wcsicmp(name.c_str(), L"version.dll.next") == 0 || _wcsicmp(name.c_str(), L"version.dll.retired") == 0) continue;
            if (linked.contains(plugin_folder_of(path + "/"))) continue;  // the link itself, or below it
            if (!known.contains(folded(path))) out.extra.push_back(path);
        }
    }
    std::sort(out.extra.begin(), out.extra.end());
    return out;
}

Plan plan_install(const Package& package, const Installation& installation, const fs::path& game_dir,
                  const fs::path& manager_exe, bool replace_foreign_dll, std::string date) {
    Plan plan;
    const bool foreign = installation.dll == Installation::Dll::Foreign;
    const bool legacy = foreign && !installation.legacy.empty();
    if (foreign && !legacy && !replace_foreign_dll) {
        plan.refused = i18n::tr("version.dll in the game folder is not Anvil's: another mod may use it. Remove it "
                                "first, or replace it on purpose.");
        return plan;
    }
    const bool finish = !foreign && !installation.unfinished.empty();
    const std::string harmony_file = loaders::parked_name(loaders::Loader::Harmony);
    if (installation.harmony) {
        if (installation.harmony_name_taken) {
            plan.refused = i18n::trf("{0} in the game folder is not {1}'s. Move it elsewhere first.", {harmony_file, "Harmony"});
            return plan;
        }
        if (installation.harmony_parked) plan.steps.push_back({Step::Kind::Remove, harmony_file});
        plan.steps.push_back({Step::Kind::Move, "version.dll", harmony_file});
        plan.notes.push_back(i18n::trf("Harmony is set aside as {0}. You can switch back to it in the Manager, or in "
                                       "Anvil's panel in the game's main menu.",
                                       {harmony_file}));
    } else if (foreign || finish) {
        // Nothing foreign is overwritten (lab#104): it moves to a new backup folder first,
        // or into the one an interrupted replace left (M2, #541).
        std::string folder = installation.unfinished;
        if (!finish) {
            std::string id;
            for (const LegacyPatch& patch : installation.legacy) id += (id.empty() ? "" : "+") + std::string(legacy_patch_id(patch.kind));
            if (id.empty()) id = "version-dll";
            if (date.empty()) date = today();
            folder = id + "-" + date;
            for (int n = 2; std::find(installation.backup_folders.begin(), installation.backup_folders.end(), folder) !=
                            installation.backup_folders.end();
                 ++n) {
                folder = id + "-" + date + "-" + std::to_string(n);
            }
        }
        const std::string backup = std::string(kLegacyBackup) + "/" + folder;
        if (!finish) plan.steps.push_back({Step::Kind::Move, "version.dll", backup + "/version.dll"});
        for (const LegacyPatch& patch : installation.legacy) {
            for (const std::string& file : patch.files) plan.steps.push_back({Step::Kind::Move, file, backup + "/" + file});
        }
        if (!installation.legacy.empty()) plan.steps.push_back({Step::Kind::RemoveIfEmpty, "plugins"});
        // Last of the moves: the backup is whole (an interrupted replace has no marker).
        plan.steps.push_back({Step::Kind::Mark, backup + "/" + kBackupComplete});
        if (!installation.legacy.empty()) {
            plan.notes.push_back(i18n::trf("{0} is replaced: its files move to {1}. Uninstalling Anvil can put them back.",
                                           {installation.legacy_name(), backup}));
            if (!installation.other_plugins.empty()) {
                plan.notes.push_back(i18n::trf("These files in plugins are not {0}'s and stay: {1}",
                                               {installation.legacy_name(), joined(installation.other_plugins)}));
            }
        } else if (!finish) {
            plan.notes.push_back(i18n::trf("version.dll is not Anvil's: it moves to {0}.", {backup}));
        }
    }
    if (installation.dll == Installation::Dll::Anvil && installation.dll_version != package.version) {
        plan.notes.push_back(i18n::trf("Anvil {0} is updated to {1}.", {installation.dll_version, package.version}));
    }
    if (!installation.old_layout.empty()) {
        plan.notes.push_back(i18n::trf("Anvil's own files move into {0}; your plugins and settings stay where they are.",
                                       {package.version_folder}));
    }
    const auto listed = [](const std::vector<std::string>& list, const std::string& path) {
        return std::find(list.begin(), list.end(), path) != list.end();
    };
    const bool held = installation.rolled_back_from == package.version && installation.current_version != package.version;
    if (held && installation.rolled_back_withdrawn) {
        plan.notes.push_back(i18n::trf("The Anvil team withdrew Anvil {0}, so Anvil {1} stays the one that starts.",
                                       {package.version, installation.current_version}));
    } else if (held) {
        plan.notes.push_back(i18n::trf("Anvil {0} failed to start in this game folder and Anvil went back to {1}, "
                                       "which stays the one that starts. Its files are repaired, but it is not "
                                       "switched to.",
                                       {package.version, installation.current_version}));
    }
    for (const std::string& path : installation.extra) plan.steps.push_back({Step::Kind::Remove, path});
    bool dll = false, folder = false;
    for (const Package::File& file : package.files) {
        const bool write = file.path == kPlayerToml ? listed(installation.missing, file.path)
                                                    : listed(installation.missing, file.path) ||
                                                          listed(installation.differing, file.path);
        if (!write) continue;
        if (file.path == "version.dll") {
            dll = true;
        } else {
            plan.steps.push_back({Step::Kind::Write, file.path});
            if (file.path.starts_with(package.version_folder + "/")) folder = true;
        }
    }
    if (installation.dll == Installation::Dll::Foreign) dll = true;
    // Spec §6's order: the version folder checked whole against its manifest, then the loader,
    // then the switch. A folder that does not check out stops the plan before anything starts it.
    const bool switch_to = installation.current_version != package.version && !held;
    if (folder || switch_to) plan.steps.push_back({Step::Kind::Verify, package.version});
    if (!manager_exe.empty() && !installation.manager_current && !same_file(manager_exe, game_dir / kManagerExe)) {
        plan.steps.push_back({Step::Kind::CopyManager, kManagerExe});
    }
    if (dll) plan.steps.push_back({Step::Kind::Write, "version.dll"});
    if (installation.anvil_parked) plan.steps.push_back({Step::Kind::Remove, loaders::parked_name(loaders::Loader::Anvil)});
    if (switch_to) plan.steps.push_back({Step::Kind::Switch, package.version});
    // What the layout before ADR 0026 left, once the loader that ignores it is in place.
    for (const std::string& path : installation.old_layout) {
        plan.steps.push_back({path == "anvil/anvil-crash.exe" ? Step::Kind::Remove : Step::Kind::RemoveTree, path});
    }
    if (!listed(installation.missing, kPlayerToml)) plan.notes.push_back(i18n::tr("anvil/anvil.toml is yours and stays as it is."));
    return plan;
}

Plan plan_uninstall(const Package& package, const Installation& installation, bool everything, bool restore_backup) {
    Plan plan;
    if (installation.dll == Installation::Dll::Anvil) {
        plan.steps.push_back({Step::Kind::Remove, "version.dll"});
    } else if (installation.dll == Installation::Dll::Foreign) {
        plan.notes.push_back(i18n::tr("version.dll is not Anvil's and stays."));
    }
    if (installation.anvil_parked) plan.steps.push_back({Step::Kind::Remove, loaders::parked_name(loaders::Loader::Anvil)});
    const std::string harmony_file = loaders::parked_name(loaders::Loader::Harmony);
    const bool harmony_back = restore_backup && installation.harmony_parked && installation.dll != Installation::Dll::Foreign;
    if (harmony_back) {
        plan.notes.push_back(i18n::tr("The game starts with Harmony again."));
    } else if (installation.harmony_parked) {
        plan.notes.push_back(i18n::trf("Harmony's file stays as {0}.", {harmony_file}));
    }
    if (everything) {
        if (installation.anvil_folder) plan.steps.push_back({Step::Kind::RemoveTree, "anvil"});
        plan.notes.push_back(i18n::tr("Everything in the anvil folder goes: your plugins, their settings and data, "
                                      "crash reports and logs."));
    } else {
        plan.steps.push_back({Step::Kind::RemoveTree, "anvil/versions"});
        for (const std::string& path : installation.old_layout) {
            plan.steps.push_back({path == "anvil/anvil-crash.exe" ? Step::Kind::Remove : Step::Kind::RemoveTree, path});
        }
        for (const Package::File& file : package.files) {
            if (file.path == "version.dll" || file.path == kPlayerToml || file.path.starts_with("anvil/versions/")) {
                continue;
            }
            plan.steps.push_back({Step::Kind::Remove, file.path});
        }
        plan.steps.push_back({Step::Kind::RemoveIfEmpty, "anvil/plugins"});
        // Crash capture creates anvil/crashes at every start (issue #108); only
        // a folder without reports goes.
        plan.steps.push_back({Step::Kind::RemoveIfEmpty, "anvil/crashes"});
        plan.steps.push_back({Step::Kind::RemoveIfEmpty, "anvil"});
        plan.notes.push_back(i18n::tr("Your plugins, anvil/anvil.toml, anvil/data, anvil/crashes and the logs stay."));
    }
    if (installation.manager_copy) plan.steps.push_back({Step::Kind::RemoveManager, kManagerExe});
    if (harmony_back) {
        plan.steps.push_back({Step::Kind::Move, harmony_file, "version.dll"});
    } else if (restore_backup && installation.backup) {
        const LegacyBackup& backup = *installation.backup;
        const auto taken = [&](const std::string& file) {
            return std::find(backup.taken.begin(), backup.taken.end(), file) != backup.taken.end();
        };
        std::string dll;  // last: the loader once its files are back
        std::set<std::string> folders;
        for (const std::string& file : backup.files) {
            for (size_t slash = file.find('/'); slash != std::string::npos; slash = file.find('/', slash + 1)) {
                folders.insert(file.substr(0, slash));
            }
            if (taken(file)) continue;
            if (same_name(file, "version.dll")) {
                dll = file;
                continue;
            }
            plan.steps.push_back({Step::Kind::Move, backup.folder + "/" + file, file});
        }
        if (!dll.empty()) plan.steps.push_back({Step::Kind::Move, backup.folder + "/" + dll, "version.dll"});
        // What the moves empty goes, deepest first; a folder that still holds something stays.
        std::vector<std::string> emptied(folders.begin(), folders.end());
        std::sort(emptied.begin(), emptied.end(), [](const std::string& a, const std::string& b) {
            return std::count(a.begin(), a.end(), '/') > std::count(b.begin(), b.end(), '/') ||
                   (std::count(a.begin(), a.end(), '/') == std::count(b.begin(), b.end(), '/') && a < b);
        });
        for (const std::string& folder : emptied) plan.steps.push_back({Step::Kind::RemoveIfEmpty, backup.folder + "/" + folder});
        // The marker goes only with a backup that is otherwise empty.
        if (backup.complete && backup.taken.empty()) {
            plan.steps.push_back({Step::Kind::Remove, backup.folder + "/" + kBackupComplete});
        }
        plan.steps.push_back({Step::Kind::RemoveIfEmpty, backup.folder});
        plan.steps.push_back({Step::Kind::RemoveIfEmpty, kLegacyBackup});
        plan.notes.push_back(i18n::trf("{0} goes back from {1}.", {backup.name, backup.folder}));
        if (backup.name != "version.dll") {
            plan.notes.push_back(i18n::trf("Saves made with Mei may show garbled text in {0}.", {backup.name}));
        }
        for (const std::string& file : backup.taken) {
            plan.notes.push_back(i18n::trf("{0} stays in the backup: the game folder has another file there.", {file}));
        }
    }
    return plan;
}

Plan plan_switch_to_harmony(const Installation& installation) {
    Plan plan;
    const std::string anvil_file = loaders::parked_name(loaders::Loader::Anvil);
    const std::string harmony_file = loaders::parked_name(loaders::Loader::Harmony);
    if (!installation.harmony_parked || installation.dll == Installation::Dll::Foreign) {
        plan.refused = i18n::tr("Harmony is not set aside in this game folder.");
        return plan;
    }
    if (installation.dll == Installation::Dll::Anvil) {
        if (installation.anvil_name_taken) {
            plan.refused = i18n::trf("{0} in the game folder is not {1}'s. Move it elsewhere first.", {anvil_file, "Anvil"});
            return plan;
        }
        if (installation.anvil_parked) plan.steps.push_back({Step::Kind::Remove, anvil_file});
        plan.steps.push_back({Step::Kind::Move, "version.dll", anvil_file});
    }
    plan.steps.push_back({Step::Kind::Move, harmony_file, "version.dll"});
    plan.notes.push_back(i18n::tr("The game starts with Harmony. Anvil and its plugins stay off until you switch back; "
                                  "your plugins and settings stay."));
    return plan;
}

ApplyResult apply_plan(const Package& package, const Plan& plan, const fs::path& game_dir, const fs::path& manager_exe,
                       uint32_t crash_helper_wait_ms) {
    ApplyResult result;
    if (!plan.refused.empty()) {
        result.ok = false;
        result.error = plan.refused;
        return result;
    }
    const auto run = [&](const Step& step) -> StepFailure {
        const fs::path target = below(game_dir, step.path);
        std::error_code ec;
        switch (step.kind) {
        case Step::Kind::Write: {
            const ZipEntry* entry = package.zip.find(step.path);
            if (entry == nullptr) return {i18n::tr("not in the package")};
            std::string error;
            const auto bytes = package.zip.read(*entry, error);
            if (!bytes) return {error};
            bool denied = false;
            if (!write_file_atomic(target, *bytes, error, &denied)) return {error, 0, denied};
            break;
        }
        case Step::Kind::CopyManager:
            if (!CopyFileW(manager_exe.c_str(), target.c_str(), FALSE)) {
                return {i18n::tr("cannot copy the Manager"), GetLastError()};
            }
            break;
        case Step::Kind::Remove:
        case Step::Kind::RemoveTree:
            if (const DWORD code = remove_tree(target); code != 0) return {i18n::tr("cannot remove"), code};
            break;
        case Step::Kind::RemoveIfEmpty:
            if (is_dir(target) && fs::is_empty(target, ec)) {
                if (!RemoveDirectoryW(target.c_str())) return {i18n::tr("cannot remove"), GetLastError()};
            }
            break;
        case Step::Kind::Move: {
            // Never over something: a file that appeared there stops the plan.
            const fs::path to = below(game_dir, step.to);
            if (present(to)) return {i18n::trf("{0} is already there", {step.to})};
            fs::create_directories(to.parent_path(), ec);
            if (!MoveFileExW(target.c_str(), to.c_str(), MOVEFILE_COPY_ALLOWED)) {
                return {i18n::trf("cannot move it to {0}", {step.to}), GetLastError()};
            }
            break;
        }
        case Step::Kind::Mark: {
            fs::create_directories(target.parent_path(), ec);
            std::string error;
            bool denied = false;
            if (!write_file_atomic(target, std::string_view(), error, &denied)) return {error, 0, denied};
            break;
        }
        case Step::Kind::Verify: {
            const fs::path folder = versions::version_dir(game_dir / "anvil", step.path);
            const std::string why = versions::check_full(folder, step.path);  // files, hashes and loader ABI
            if (!why.empty()) return {"anvil/versions/" + step.path + " does not match its manifest: " + why, 0};
            break;
        }
        case Step::Kind::Switch: {
            // current.toml names the package's version (ADR 0026): pending until a start reaches the
            // main menu, with the version it named until now as the one a failed start goes back to.
            const fs::path anvil_dir = game_dir / "anvil";
            const fs::path file = versions::current_file(anvil_dir);
            const auto before = versions::read_current(file);
            versions::CurrentFile next{step.path, "", true, 0, ""};
            if (before) {
                // As anvil_update's switch (spec §3): a pending `current` has not reached the menu, so the
                // version before it stays the one a failed start goes back to.
                const std::string& kept =
                    before->pending && !before->previous.empty() ? before->previous : before->current;
                if (kept != step.path && is_dir(versions::version_dir(anvil_dir, kept))) {
                    next.previous = kept;
                } else if (before->previous != step.path) {
                    next.previous = before->previous;
                }
                // The version Anvil went back from stays recorded until a newer one is installed (ADR 0026
                // point 7): retention keeps its folder and the updater does not offer it again.
                if (!before->rolled_back_from.empty() &&
                    versions::compare_versions(step.path, before->rolled_back_from) < 0) {
                    next.rolled_back_from = before->rolled_back_from;
                }
            }
            std::string error;
            if (!versions::write_current(file, next, error)) return {error, GetLastError()};
            break;
        }
        case Step::Kind::RemoveManager:
            if (!manager_exe.empty() && same_file(manager_exe, target)) {
                result.manager_left = true;
            } else if (!DeleteFileW(target.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) {
                return {i18n::tr("cannot remove"), GetLastError()};
            }
            break;
        }
        return {};
    };
    for (const Step& step : plan.steps) {
        StepFailure failure;
        if (!unsafe_path_reason(step.path).empty() || (step.kind == Step::Kind::Move && !unsafe_path_reason(step.to).empty())) {
            failure.why = i18n::tr("not a path below the game folder");
        } else {
            failure = run(step);
        }
        failure.denied = failure.denied || failure.code == ERROR_ACCESS_DENIED || failure.code == ERROR_SHARING_VIOLATION;
        // A file in use: the crash helper process of a game that has just ended may still hold
        // anvil-crash.exe (or a file it writes); once it has ended, the step runs again.
        const bool repeatable = step.kind == Step::Kind::Write || step.kind == Step::Kind::Remove ||
                                step.kind == Step::Kind::RemoveTree || step.kind == Step::Kind::RemoveIfEmpty;
        if (!failure.why.empty() && failure.denied && repeatable) {
            switch (wait_for_crash_helpers(game_dir, crash_helper_wait_ms)) {
            case HelperWait::None:
                break;
            case HelperWait::Ended:
                failure = run(step);
                failure.denied = failure.denied || failure.code == ERROR_ACCESS_DENIED || failure.code == ERROR_SHARING_VIOLATION;
                break;
            case HelperWait::Running:
                // Running as administrator would not help: the file is in use.
                failure = {i18n::tr("in use by anvil-crash.exe, which records how the last game ended; try again in a moment")};
                result.helper_running = true;
                break;
            }
        }
        if (!failure.why.empty()) {
            result.ok = false;
            result.error = step.path + ": " +
                           (failure.code != 0 ? i18n::trf("{0} (error {1})", {failure.why, std::to_string(failure.code)})
                                              : failure.why);
            result.access_denied = failure.denied;
            return result;
        }
        ++result.done;
    }
    return result;
}

}  // namespace anvil::manager
