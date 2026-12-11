#include "elevated_step.hpp"

#include "core/crash_history.hpp"
#include "core/game_build.hpp"
#include "core/list_declined.hpp"
#include "core/log.hpp"
#include "core/plugin_id.hpp"
#include "core/withdrawn_kept.hpp"
#include "files.hpp"
#include "game.hpp"
#include "i18n/message.hpp"
#include "i18n/translate.hpp"
#include "mods.hpp"
#include "plugin_zip.hpp"
#include "core/versions.hpp"
#include "update/update.hpp"

#include <windows.h>

#include <toml++/toml.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace anvil::manager {
namespace {

namespace fs = std::filesystem;
using i18n::tr;

constexpr int kSchema = 1;
constexpr size_t kMaxRequestBytes = 4u << 20;     // anvil.toml and a settings file are far smaller
constexpr size_t kMaxZipBytes = 256u << 20;       // the zip check's own limit (design §15)
constexpr const wchar_t* kRequestFile = L"request.toml";
constexpr const wchar_t* kResultFile = L"result.toml";
constexpr const wchar_t* kZipFile = L"plugin.zip";

std::string utf8(const fs::path& path) {
    const auto u8 = path.u8string();
    return std::string(u8.begin(), u8.end());
}

fs::path from_utf8(std::string_view text) { return fs::path(std::u8string(text.begin(), text.end())); }

bool same_hex(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    }
    return true;
}

bool is_link(const fs::path& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

std::optional<std::vector<uint8_t>> read_bytes(const fs::path& file, size_t limit) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    std::vector<uint8_t> bytes;
    char buffer[1 << 16];
    while (in.read(buffer, sizeof(buffer)) || in.gcount() > 0) {
        bytes.insert(bytes.end(), buffer, buffer + in.gcount());
        if (bytes.size() > limit) return std::nullopt;
    }
    return bytes;
}

const char* kind_name(ElevatedStep::Kind kind) {
    switch (kind) {
    case ElevatedStep::Kind::Plan: return "plan";
    case ElevatedStep::Kind::PluginZip: return "plugin_zip";
    case ElevatedStep::Kind::WriteFile: return "write_file";
    case ElevatedStep::Kind::Approve: return "approve";
    case ElevatedStep::Kind::Revoke: return "revoke";
    case ElevatedStep::Kind::KeepWithdrawn: return "keep_withdrawn";
    case ElevatedStep::Kind::RemovePlugin: return "remove_plugin";
    case ElevatedStep::Kind::Overrule: return "overrule";
    case ElevatedStep::Kind::SwitchVersion: return "switch_version";
    }
    return "";
}

std::optional<ElevatedStep::Kind> kind_named(std::string_view name) {
    using Kind = ElevatedStep::Kind;
    for (const auto kind : {Kind::Plan, Kind::PluginZip, Kind::WriteFile, Kind::Approve, Kind::Revoke, Kind::KeepWithdrawn,
                            Kind::RemovePlugin, Kind::Overrule, Kind::SwitchVersion}) {
        if (name == kind_name(kind)) return kind;
    }
    return std::nullopt;
}

// A hold's `why` (trust.toml), or "" for none.
bool hold_why_known(std::string_view why) { return why.empty() || why == "blocked" || why == "withdrawn"; }

ElevatedResult refused(std::string error) {
    ElevatedResult result;
    result.error = std::move(error);
    return result;
}

// Renames the running <game>/AnvilManager.exe to a name nothing else uses;
// empty when that fails. Windows lets a running program be renamed.
fs::path set_manager_aside(const fs::path& exe) {
    for (int n = 0; n < 100; ++n) {
        const fs::path aside = exe.parent_path() / (L"AnvilManager.removed-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                                    std::to_wstring(n) + L".exe");
        if (MoveFileExW(exe.c_str(), aside.c_str(), 0)) return aside;
        if (GetLastError() != ERROR_ALREADY_EXISTS && GetLastError() != ERROR_FILE_EXISTS) break;
    }
    return {};
}

ElevatedResult run_plan(const ElevatedStep& step, const Package& package, const fs::path& manager_exe,
                        ScheduleRemoval schedule_removal) {
    const Installation installation = inspect_installation(package, step.game, manager_exe);
    const Plan plan = step.to_harmony  ? plan_switch_to_harmony(installation)
                      : step.uninstall ? plan_uninstall(package, installation, step.everything, step.restore_backup)
                                       : plan_install(package, installation, step.game, manager_exe, step.replace_foreign_dll);
    if (!plan.refused.empty()) return refused(plan.refused);
    const ApplyResult applied = apply_plan(package, plan, step.game, manager_exe);
    ElevatedResult result;
    result.ok = applied.ok;
    result.error = applied.error;
    result.access_denied = applied.access_denied;
    result.done = applied.done;
    result.manager_left = applied.manager_left;
    if (applied.manager_left && schedule_removal != nullptr) {
        // Under a name of its own: Windows removes that name at its next restart,
        // and a Manager installed here before then must not go with it.
        const fs::path exe = step.game / kManagerExe;
        const fs::path aside = set_manager_aside(exe);
        result.manager_scheduled = !aside.empty() && schedule_removal(aside);
        if (!aside.empty() && !result.manager_scheduled) MoveFileExW(aside.c_str(), exe.c_str(), 0);
    }
    return result;
}

// The first part of `path` below `game` that is a link, relative to `game`;
// "" when none is. No step follows a link out of the game folder.
std::string link_below(const fs::path& game, const fs::path& path) {
    fs::path at = game;
    for (const auto& part : path.lexically_relative(game)) {
        at /= part;
        if (is_link(at)) return utf8(at.lexically_relative(game).generic_wstring());
    }
    return {};
}

// Holds the folders the step writes into, so that none of them, nor one above
// it, becomes a link before the step is done with it. False with the refusal
// in `result`: a link is there now, or Windows refused access.
bool hold_folders(const fs::path& game, const std::vector<fs::path>& folders, std::vector<FolderPin>& pins,
                  ElevatedResult& result) {
    for (const fs::path& folder : folders) {
        std::string link = link_below(game, folder);
        DWORD code = 0;
        if (link.empty()) {
            code = pins.emplace_back().hold(game, folder);
            if (code == 0) continue;
            if (code == ERROR_STOPPED_ON_SYMLINK) link = utf8(folder.lexically_relative(game).generic_wstring());
        }
        result.ok = false;
        if (!link.empty()) {
            result.error = link + " is a link; nothing was changed";
        } else {
            result.error = i18n::trf("Windows refused access to {0} (error {1}); nothing was changed",
                                     {narrow(folder.wstring()), std::to_string(code)});
            result.access_denied = code == ERROR_ACCESS_DENIED;
        }
        return false;
    }
    return true;
}

ElevatedResult run_plugin_zip(const ElevatedStep& step, const fs::path& folder, const Package& package) {
    // The bytes are read once and checked: what is installed is what the player confirmed.
    auto bytes = read_bytes(folder / kZipFile, kMaxZipBytes);
    if (!bytes) return refused("the zip to install cannot be read");
    if (!same_hex(sha256_bytes(bytes->data(), bytes->size()), step.zip_sha256)) {
        return refused("the zip changed after you confirmed it");
    }
    std::string error;
    auto zip = ZipArchive::open(std::move(*bytes), error);
    if (!zip) return refused(error);
    // Unpacked for the check in the game folder, which this step may write,
    // rather than in the temporary folder, which any program of the player may.
    const fs::path temp = step.game / "anvil" / "data" / "anvil" / "manager";
    ElevatedResult result;
    std::vector<FolderPin> pins;
    if (!hold_folders(step.game, {temp, step.game / "anvil" / "plugins"}, pins, result)) return result;
    const PluginZipCheck check = check_plugin_zip(*zip, step.game, temp, package.standard_plugins);
    if (!check.error.empty()) return refused(check.error);
    if (check.id != step.plugin_id || !same_hex(check.hash, step.plugin_hash)) {
        return refused("the zip changed after you confirmed it");
    }
    const PluginInstallResult installed = install_plugin_zip(*zip, check, step.game);
    result.ok = installed.ok;
    result.error = installed.error;
    result.access_denied = installed.access_denied;
    result.folder = utf8(installed.folder.filename());
    return result;
}

ElevatedResult run_write_file(const ElevatedStep& step) {
    const fs::path file = step.game / fs::path(widen(step.target)).make_preferred();
    if (const std::string link = link_below(step.game, file); !link.empty()) {
        return refused(link + " is a link; nothing was written");
    }
    std::error_code ec;
    ElevatedResult result;
    std::vector<FolderPin> pins;
    // A removal creates no folder: without one there is nothing to remove.
    if ((!step.remove || fs::exists(file.parent_path(), ec)) && !hold_folders(step.game, {file.parent_path()}, pins, result)) {
        return result;
    }
    const bool exists = fs::exists(file, ec);
    const std::string now = exists ? sha256_file(file) : std::string();
    if ((exists && now.empty()) || !same_hex(now, step.expected_sha256)) {
        return refused(step.target + " changed since the Manager read it; nothing was written");
    }
    if (step.remove) {
        result.ok = !exists || DeleteFileW(file.c_str()) != FALSE;
        if (!result.ok) {
            const DWORD code = GetLastError();
            result.error = "cannot remove " + step.target + " (error " + std::to_string(code) + ")";
            result.access_denied = code == ERROR_ACCESS_DENIED || code == ERROR_SHARING_VIOLATION;
        }
        return result;
    }
    result.ok = write_file_atomic(file, step.content, result.error, &result.access_denied);
    return result;
}

// Approve, Revoke, KeepWithdrawn and RemovePlugin: the Manager's own call,
// which checks the folder as it is now and changes nothing when Windows
// refuses one of its files.
ElevatedResult run_plugin_step(const ElevatedStep& step, const Package& package) {
    const fs::path anvil_dir = step.game / "anvil";
    const fs::path data = anvil_dir / "data" / "anvil";
    const fs::path approved = data / "approved" / widen(step.plugin_id);
    std::vector<fs::path> written;  // what the step writes or removes: none may be a link
    std::vector<fs::path> folders;  // where it does: held until it is done
    switch (step.kind) {
    case ElevatedStep::Kind::Approve:
    case ElevatedStep::Kind::Revoke:
        // trust.toml, list-approved.txt, list-declined.toml and the plugin's approved copies.
        written = {anvil_dir / "trust.toml", list_approved_file(anvil_dir / "trust.toml"), list_declined_path(anvil_dir), approved};
        folders = {anvil_dir, data, approved};
        break;
    case ElevatedStep::Kind::KeepWithdrawn:
        written = {withdrawn_kept_file(anvil_dir)};
        folders = {data};
        break;
    case ElevatedStep::Kind::Overrule:
        written = {anvil_dir / "trust.toml"};
        folders = {anvil_dir};
        break;
    case ElevatedStep::Kind::RemovePlugin:
        written = {anvil_dir / "plugins" / widen(step.plugin_folder), data / "manager"};
        folders = {anvil_dir / "plugins", data / "manager"};
        break;
    default: return refused("unknown step");
    }
    for (const fs::path& path : written) {
        if (const std::string link = link_below(step.game, path); !link.empty()) {
            return refused(link + " is a link; nothing was changed");
        }
    }
    ElevatedResult result;
    std::vector<FolderPin> pins;
    if (!hold_folders(step.game, folders, pins, result)) return result;
    cli::GameModPlugin shown;
    shown.id = step.plugin_id;
    shown.descriptor = step.mod;
    shown.mod = step.mod_name;
    shown.hash = step.plugin_hash;
    switch (step.kind) {
    case ElevatedStep::Kind::Approve:
        result.ok = approve_shown_plugin(step.game, step.user_dir, local_plugin_ids(step.game), shown, result.error,
                                         &result.access_denied, step.hold_why);
        break;
    case ElevatedStep::Kind::Overrule:
        result.ok = overrule_hold(step.game, Overrule{step.plugin_id, step.plugin_hash, step.hold_why, step.overrule},
                                  result.error, &result.access_denied);
        break;
    case ElevatedStep::Kind::Revoke:
        result.ok = revoke_shown_plugin(step.game, shown, result.error, step.declined, &result.access_denied);
        break;
    case ElevatedStep::Kind::KeepWithdrawn:
        result.ok = keep_withdrawn_version(step.game, step.plugin_hash, result.error, &result.access_denied);
        break;
    default:
        result.ok = remove_plugin_folder(step.game, step.plugin_folder, package.standard_plugins, result.error,
                                         &result.access_denied);
        break;
    }
    pins.clear();
    // The plugin's folder of approved copies goes when it is empty: the revocation's own removal met the held file.
    if (std::find(folders.begin(), folders.end(), approved) != folders.end()) RemoveDirectoryW(approved.c_str());
    return result;
}

// SwitchVersion: the update library's own call, under its folder lock.
ElevatedResult run_switch_version(const ElevatedStep& step) {
    ElevatedResult result;
    std::vector<FolderPin> pins;
    const fs::path anvil_dir = step.game / "anvil";
    if (!hold_folders(step.game, {versions::versions_dir(anvil_dir), anvil_dir / "data" / "anvil"}, pins, result)) return result;
    result.error = switch_shown_version(step.game, step.version, step.retry);
    result.ok = result.error.empty();
    // The library's write errors carry the Windows code: elevation helps with 5 only.
    result.access_denied = !result.ok && result.error.find("(error 5)") != std::string::npos;
    return result;
}

template <typename T>
T value_or(const toml::table& table, std::string_view key, T fallback) {
    return table[key].value_or(fallback);
}

}  // namespace

std::string switch_shown_version(const fs::path& game, const std::string& version, bool retry) {
    const update::InstallState state = update::read_state(game);
    if (retry && state.rolled_back_from != version) return "Anvil did not go back from " + version + "; nothing was changed";
    if (!retry && state.previous != version) {
        return "current.toml no longer keeps " + version + " to go back to; nothing was changed";
    }
    return retry ? update::retry_rolled_back(game, version) : update::go_back(game);
}

std::string write_target_problem(std::string_view target) {
    if (target == kPlayerToml) return {};
    // anvil/data/<id>/settings.toml
    constexpr std::string_view prefix = "anvil/data/";
    constexpr std::string_view suffix = "/settings.toml";
    if (target.starts_with(prefix) && target.ends_with(suffix) && target.size() > prefix.size() + suffix.size()) {
        const std::string_view id = target.substr(prefix.size(), target.size() - prefix.size() - suffix.size());
        if (is_valid_plugin_id(id)) return {};
    }
    return "not a file the Manager writes: " + std::string(target);
}

std::string write_step_request(const fs::path& folder, ElevatedStep step, const std::vector<uint8_t>* zip,
                               std::string& error) {
    if (step.kind == ElevatedStep::Kind::PluginZip) {
        if (zip == nullptr) {
            error = "no zip for the step";
            return {};
        }
        step.zip_sha256 = sha256_bytes(zip->data(), zip->size());
        const std::string_view bytes(reinterpret_cast<const char*>(zip->data()), zip->size());
        if (step.zip_sha256.empty() || !write_file_atomic(folder / kZipFile, bytes, error)) {
            if (error.empty()) error = "cannot hash the zip";
            return {};
        }
    }
    toml::table table;
    table.insert("schema", kSchema);
    table.insert("kind", kind_name(step.kind));
    table.insert("game", utf8(step.game));
    table.insert("language", i18n::language_code(i18n::language()));
    switch (step.kind) {
    case ElevatedStep::Kind::Plan:
        table.insert("uninstall", step.uninstall);
        table.insert("everything", step.everything);
        table.insert("restore_backup", step.restore_backup);
        table.insert("replace_foreign_dll", step.replace_foreign_dll);
        table.insert("to_harmony", step.to_harmony);
        break;
    case ElevatedStep::Kind::PluginZip:
        table.insert("zip_sha256", step.zip_sha256);
        table.insert("plugin_id", step.plugin_id);
        table.insert("plugin_hash", step.plugin_hash);
        break;
    case ElevatedStep::Kind::WriteFile:
        table.insert("target", step.target);
        table.insert("expected_sha256", step.expected_sha256);
        table.insert("content", step.content);
        table.insert("remove", step.remove);
        break;
    case ElevatedStep::Kind::Approve:
        table.insert("user_dir", utf8(step.user_dir));
        table.insert("plugin_id", step.plugin_id);
        table.insert("mod", step.mod);
        table.insert("plugin_hash", step.plugin_hash);
        table.insert("hold_why", step.hold_why);
        break;
    case ElevatedStep::Kind::Overrule:
        table.insert("plugin_id", step.plugin_id);
        table.insert("plugin_hash", step.plugin_hash);
        table.insert("hold_why", step.hold_why);
        table.insert("overrule", step.overrule);
        break;
    case ElevatedStep::Kind::Revoke:
        table.insert("plugin_id", step.plugin_id);
        table.insert("mod", step.mod);
        table.insert("mod_name", step.mod_name);
        table.insert("declined", step.declined);
        break;
    case ElevatedStep::Kind::KeepWithdrawn: table.insert("plugin_hash", step.plugin_hash); break;
    case ElevatedStep::Kind::RemovePlugin: table.insert("plugin_folder", step.plugin_folder); break;
    case ElevatedStep::Kind::SwitchVersion:
        table.insert("version", step.version);
        table.insert("retry", step.retry);
        break;
    }
    std::ostringstream text;
    text << table << "\n";
    const std::string bytes = text.str();
    if (!write_file_atomic(folder / kRequestFile, bytes, error)) return {};
    return sha256_bytes(bytes.data(), bytes.size());
}

std::optional<ElevatedStep> read_step_request(const fs::path& folder, std::string_view expected_sha256, std::string& error) {
    const auto bytes = read_bytes(folder / kRequestFile, kMaxRequestBytes);
    if (!bytes) {
        error = "cannot read the request";
        return std::nullopt;
    }
    if (expected_sha256.empty() || !same_hex(sha256_bytes(bytes->data(), bytes->size()), expected_sha256)) {
        error = "the request is not the one Windows asked about";
        return std::nullopt;
    }
    toml::table table;
    try {
        table = toml::parse(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
    } catch (const toml::parse_error& e) {
        error = "the request does not parse: " + std::string(e.description());
        return std::nullopt;
    }
    if (value_or<int64_t>(table, "schema", 0) != kSchema) {
        error = "the request is of another schema";
        return std::nullopt;
    }
    const auto kind = kind_named(value_or<std::string>(table, "kind", ""));
    if (!kind) {
        error = "the request names no known step";
        return std::nullopt;
    }
    ElevatedStep step;
    step.kind = *kind;
    step.game = from_utf8(value_or<std::string>(table, "game", ""));
    std::error_code ec;
    if (!step.game.is_absolute() || !fs::is_regular_file(step.game / "eu4.exe", ec)) {
        error = "the request's game folder has no eu4.exe";
        return std::nullopt;
    }
    if (const auto language = i18n::language_named(value_or<std::string>(table, "language", "en"))) i18n::set_language(*language);
    switch (step.kind) {
    case ElevatedStep::Kind::Plan:
        step.uninstall = value_or(table, "uninstall", false);
        step.everything = value_or(table, "everything", false);
        step.restore_backup = value_or(table, "restore_backup", false);
        step.replace_foreign_dll = value_or(table, "replace_foreign_dll", false);
        step.to_harmony = value_or(table, "to_harmony", false);
        break;
    case ElevatedStep::Kind::PluginZip:
        step.zip_sha256 = value_or<std::string>(table, "zip_sha256", "");
        step.plugin_id = value_or<std::string>(table, "plugin_id", "");
        step.plugin_hash = value_or<std::string>(table, "plugin_hash", "");
        if (step.zip_sha256.size() != 64 || !is_valid_plugin_id(step.plugin_id) || step.plugin_hash.empty()) {
            error = "the request's zip is not described";
            return std::nullopt;
        }
        break;
    case ElevatedStep::Kind::WriteFile:
        step.target = value_or<std::string>(table, "target", "");
        step.expected_sha256 = value_or<std::string>(table, "expected_sha256", "");
        step.content = value_or<std::string>(table, "content", "");
        step.remove = value_or(table, "remove", false);
        if (const std::string problem = write_target_problem(step.target); !problem.empty()) {
            error = problem;
            return std::nullopt;
        }
        if (!step.expected_sha256.empty() && step.expected_sha256.size() != 64) {
            error = "the request's expected SHA-256 is not one";
            return std::nullopt;
        }
        break;
    case ElevatedStep::Kind::Approve:
    case ElevatedStep::Kind::Revoke:
        step.user_dir = from_utf8(value_or<std::string>(table, "user_dir", ""));
        step.plugin_id = value_or<std::string>(table, "plugin_id", "");
        step.mod = value_or<std::string>(table, "mod", "");
        step.mod_name = value_or<std::string>(table, "mod_name", "");
        step.plugin_hash = value_or<std::string>(table, "plugin_hash", "");
        step.declined = value_or(table, "declined", false);
        step.hold_why = value_or<std::string>(table, "hold_why", "");
        if (!is_valid_plugin_id(step.plugin_id) || step.mod.empty() || !hold_why_known(step.hold_why) ||
            (step.kind == ElevatedStep::Kind::Approve &&
             (step.plugin_hash.size() != 64 || !step.user_dir.is_absolute() || !fs::is_directory(step.user_dir, ec)))) {
            error = "the request's plugin is not described";
            return std::nullopt;
        }
        break;
    case ElevatedStep::Kind::Overrule:
        step.plugin_id = value_or<std::string>(table, "plugin_id", "");
        step.plugin_hash = value_or<std::string>(table, "plugin_hash", "");
        step.hold_why = value_or<std::string>(table, "hold_why", "");
        step.overrule = value_or(table, "overrule", false);
        if (!is_valid_plugin_id(step.plugin_id) || step.plugin_hash.size() != 64 || !hold_why_known(step.hold_why)) {
            error = "the request's hold is not described";
            return std::nullopt;
        }
        break;
    case ElevatedStep::Kind::KeepWithdrawn:
        step.plugin_hash = value_or<std::string>(table, "plugin_hash", "");
        if (step.plugin_hash.size() != 64) {
            error = "the request's version is not described";
            return std::nullopt;
        }
        break;
    case ElevatedStep::Kind::RemovePlugin:
        step.plugin_folder = value_or<std::string>(table, "plugin_folder", "");
        if (step.plugin_folder.empty() || step.plugin_folder.find_first_of("/\\") != std::string::npos ||
            !unsafe_path_reason(step.plugin_folder).empty()) {
            error = "the request's plugin folder is not one";
            return std::nullopt;
        }
        break;
    case ElevatedStep::Kind::SwitchVersion:
        step.version = value_or<std::string>(table, "version", "");
        step.retry = value_or(table, "retry", false);
        if (!versions::valid_version_name(step.version)) {
            error = "the request's version is not one";
            return std::nullopt;
        }
        break;
    }
    return step;
}

ElevatedResult run_step(const ElevatedStep& step, const fs::path& folder, const Package& package, const fs::path& manager_exe,
                        ScheduleRemoval schedule_removal) {
    if (step.kind != ElevatedStep::Kind::WriteFile && game_running(step.game)) {
        return refused(tr("EU4 is running from this folder. Close it first."));
    }
    switch (step.kind) {
    case ElevatedStep::Kind::Plan: return run_plan(step, package, manager_exe, schedule_removal);
    case ElevatedStep::Kind::PluginZip: return run_plugin_zip(step, folder, package);
    case ElevatedStep::Kind::WriteFile: return run_write_file(step);
    case ElevatedStep::Kind::Approve:
    case ElevatedStep::Kind::Revoke:
    case ElevatedStep::Kind::KeepWithdrawn:
    case ElevatedStep::Kind::RemovePlugin:
    case ElevatedStep::Kind::Overrule: return run_plugin_step(step, package);
    case ElevatedStep::Kind::SwitchVersion: return run_switch_version(step);
    }
    return refused("unknown step");
}

bool write_step_result(const fs::path& folder, const ElevatedResult& result, std::string& error) {
    if (is_link(folder)) {
        error = "the step's folder is a link";
        return false;
    }
    toml::table table;
    table.insert("ok", result.ok);
    table.insert("error", result.error);
    table.insert("access_denied", result.access_denied);
    table.insert("done", static_cast<int64_t>(result.done));
    table.insert("manager_left", result.manager_left);
    table.insert("manager_scheduled", result.manager_scheduled);
    table.insert("folder", result.folder);
    std::ostringstream text;
    text << table << "\n";
    const std::string bytes = text.str();
    // CREATE_NEW: a file or link already at that name is never written through.
    const HANDLE file = CreateFileW((folder / kResultFile).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = "cannot create the result (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    DWORD written = 0;
    const bool ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) && written == bytes.size();
    CloseHandle(file);
    if (!ok) error = "cannot write the result";
    return ok;
}

std::optional<ElevatedResult> read_step_result(const fs::path& folder, std::string& error) {
    const auto text = read_text_file(folder / kResultFile, 1u << 20);
    if (!text) {
        error = "the step left no result";
        return std::nullopt;
    }
    try {
        const toml::table table = toml::parse(*text);
        ElevatedResult result;
        result.ok = value_or(table, "ok", false);
        result.error = value_or<std::string>(table, "error", "");
        result.access_denied = value_or(table, "access_denied", false);
        result.done = static_cast<size_t>(std::max<int64_t>(0, value_or<int64_t>(table, "done", 0)));
        result.manager_left = value_or(table, "manager_left", false);
        result.manager_scheduled = value_or(table, "manager_scheduled", false);
        result.folder = value_or<std::string>(table, "folder", "");
        return result;
    } catch (const toml::parse_error& e) {
        error = "the step's result does not parse: " + std::string(e.description());
        return std::nullopt;
    }
}

}  // namespace anvil::manager
