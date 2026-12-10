#include "mods.hpp"

#include "core/discovery.hpp"
#include "core/list_declined.hpp"
#include "core/log.hpp"
#include "core/manifest.hpp"
#include "core/mod_plugins.hpp"
#include "core/withdrawn_kept.hpp"
#include "i18n/translate.hpp"

#include <set>

namespace anvil::manager {

namespace fs = std::filesystem;

bool can_approve_shown(const cli::GameModPlugin& shown) {
    const bool approved_here = !shown.approved_hash.empty() && shown.approved_hash == shown.hash;
    return shown.state != ModPluginState::Invalid && shown.state != ModPluginState::Shadowed && shown.problem.empty() &&
           !shown.hash.empty() &&
           shown.offered().manifest && !approved_here;
}

DWORD refused_write(const std::vector<fs::path>& files, fs::path& refused) {
    for (const fs::path& file : files) {
        // The nearest folder that exists takes the temporary file (and the folders still missing).
        fs::path folder = file.parent_path();
        std::error_code ec;
        while (!fs::is_directory(folder, ec)) {
            const fs::path up = folder.parent_path();
            if (up.empty() || up == folder) break;
            folder = up;
        }
        const fs::path probe = folder / (L".anvil-probe-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                         std::to_wstring(GetTickCount64()));
        const HANDLE created = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (created == INVALID_HANDLE_VALUE) {
            refused = folder;
            return GetLastError();
        }
        CloseHandle(created);
        // A file that exists is replaced: it must let itself be deleted.
        const HANDLE existing = CreateFileW(file.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (existing != INVALID_HANDLE_VALUE) {
            CloseHandle(existing);
        } else if (const DWORD code = GetLastError(); code != ERROR_FILE_NOT_FOUND && code != ERROR_PATH_NOT_FOUND) {
            refused = file;
            return code;
        }
    }
    return 0;
}

namespace {

// Before a step that writes several files: false with `error` (and
// `access_denied` when Windows refused access) when one of them cannot be
// written, so that nothing is changed.
bool may_write(const std::vector<fs::path>& files, std::string& error, bool* access_denied) {
    fs::path refused;
    const DWORD code = refused_write(files, refused);
    if (code == 0) return true;
    error = i18n::trf("Windows refused access to {0} (error {1}); nothing was changed",
                      {narrow(refused.wstring()), std::to_string(code)});
    if (access_denied != nullptr) *access_denied = code == ERROR_ACCESS_DENIED;
    return false;
}

}  // namespace

std::set<std::string> local_plugin_ids(const fs::path& game_dir) {
    std::set<std::string> ids;
    for (const fs::path& folder : plugin_folders(game_dir / "anvil" / "plugins")) {
        const ManifestResult manifest = load_manifest(folder);
        ids.insert(manifest.manifest ? manifest.manifest->id : narrow(folder.filename().wstring()));
    }
    return ids;
}

std::string why_to_overrule(std::string_view hash, const TrustFile& trust, const trusted::List& holding) {
    if (const Hold* hold = trust.hold(hash)) return hold->why;
    const auto mark = marks_of(holding).harmful(hash);
    return mark ? trusted::why_name(mark->why) : "";
}

bool approve_shown_plugin(const fs::path& game_dir, const fs::path& user_dir, const cli::GameReport& report,
                          const cli::GameModPlugin& shown, std::string& error, bool* access_denied,
                          std::string_view overrule_why) {
    return approve_shown_plugin(game_dir, user_dir, report.inventory.local_ids(), shown, error, access_denied, overrule_why);
}

bool approve_shown_plugin(const fs::path& game_dir, const fs::path& user_dir, const std::set<std::string>& local_ids,
                          const cli::GameModPlugin& shown, std::string& error, bool* access_denied,
                          std::string_view overrule_why) {
    const fs::path anvil_dir = game_dir / "anvil";
    const ModDiscovery now = discover_mod_plugins(anvil_dir, user_dir, local_ids);
    for (const ModPlugin& p : now.plugins) {
        if (p.id != shown.id || p.mod.descriptor != shown.descriptor) continue;
        if (p.hash != shown.hash) {
            error = i18n::tr("the plugin's files changed since they were shown; check again");
            return false;
        }
        // The approved copy, the player's refusal of the list's approval (lifted) and trust.toml.
        std::vector<fs::path> files = {approved_copy(anvil_dir, p.id, shown.hash) / "plugin.toml", anvil_dir / "trust.toml",
                                       list_approved_file(anvil_dir / "trust.toml")};
        if (read_list_declined(anvil_dir).holds(p.id, p.mod.descriptor)) files.push_back(list_declined_path(anvil_dir));
        if (!may_write(files, error, access_denied)) return false;
        if (!approve_mod_plugin(anvil_dir, p, shown.hash, "", error)) return false;
        // Load anyway (ADR 0016 A4): the hold goes in overruled, so the next write of holds keeps it loading.
        if (overrule_why.empty()) return true;
        return set_overruled(anvil_dir / "trust.toml", Overrule{p.id, shown.hash, std::string(overrule_why), true}, error);
    }
    error = i18n::tr("the mod no longer has this plugin, or it is not enabled; check again");
    return false;
}

bool revoke_shown_plugin(const fs::path& game_dir, const cli::GameModPlugin& shown, std::string& error, bool declined,
                         bool* access_denied) {
    const fs::path anvil_dir = game_dir / "anvil";
    const TrustFile trust = read_trust(anvil_dir / "trust.toml");
    const TrustEntry* entry = trust.find(shown.id);
    if (trust.error.empty() && (entry == nullptr || entry->mod != shown.descriptor)) {
        error = i18n::trf("no approval binds {0} to mod '{1}'", {shown.id, shown.mod});
        return false;
    }
    std::vector<fs::path> files = {anvil_dir / "trust.toml", list_approved_file(anvil_dir / "trust.toml")};
    if (declined && !read_list_declined(anvil_dir).holds(shown.id, shown.descriptor)) {
        files.push_back(list_declined_path(anvil_dir));
    }
    if (!may_write(files, error, access_denied)) return false;
    return revoke_mod_plugin(anvil_dir, shown.id, "", error,
                             declined ? std::string_view(shown.descriptor) : std::string_view());
}

std::vector<HoldablePlugin> holdable_plugins(const cli::GameReport& report) {
    std::vector<HoldablePlugin> out;
    for (const cli::GameModPlugin& m : report.mod_plugins) {
        if (!m.approved_hash.empty()) out.push_back({m.id, m.approved_version, m.approved_hash, m.mod});
    }
    for (const cli::GamePlugin& p : report.plugins) {
        const std::optional<Manifest>& manifest = p.report.manifest;
        out.push_back({manifest ? manifest->id : p.folder, manifest ? manifest->version.to_string() : std::string(), p.hash, ""});
    }
    return out;
}

bool overrule_hold(const fs::path& game_dir, const Overrule& overrule, std::string& error, bool* access_denied) {
    const fs::path file = game_dir / "anvil" / "trust.toml";
    if (!may_write({file}, error, access_denied)) return false;
    return set_overruled(file, overrule, error);
}

bool keep_withdrawn_version(const fs::path& game_dir, std::string_view hash, std::string& error, bool* access_denied) {
    const fs::path anvil_dir = game_dir / "anvil";
    if (!may_write({withdrawn_kept_file(anvil_dir)}, error, access_denied)) return false;
    return add_withdrawn_kept(anvil_dir, hash, error);
}

ListApprovalRun approve_listed(const fs::path& game_dir, const fs::path& user_dir, const std::set<std::string>& local_ids,
                               const trusted::List& list) {
    const fs::path anvil_dir = game_dir / "anvil";
    const ModDiscovery now = discover_mod_plugins(anvil_dir, user_dir, local_ids);
    if (!now.trust.error.empty()) {
        ListApprovalRun run;
        run.error = trust_warning(now.trust);
        return run;
    }
    // The game does not run, so no approved copy is in use.
    return approve_from_list(
        anvil_dir, now.plugins, list, [&](const std::string& id) { return binding_in(now.trust, id); },
        [](const std::string&) { return std::string(); });
}

}  // namespace anvil::manager
