#include "update/staged_plugins.hpp"

#include "core/plugin_id.hpp"
#include "core/versions.hpp"
#include "update/files.hpp"

#include <windows.h>

#include <optional>
#include <system_error>

namespace anvil::update {
namespace {

namespace fs = std::filesystem;
using detail::utf8;

// `.staged/<id>.installed`: the installed copy of <id> was lost in a swap, so
// a missing anvil/plugins/<id> is not a removal by the player.
constexpr const char* kInstalledMark = ".installed";

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

}  // namespace

std::optional<std::string> plugin_toml_string(const fs::path& folder, std::string_view key) {
    const std::optional<std::string> text = detail::read_file(folder / "plugin.toml", 1u << 20);
    if (!text) return std::nullopt;
    std::string_view rest = *text;
    if (rest.starts_with("\xEF\xBB\xBF")) rest.remove_prefix(3);
    while (!rest.empty()) {
        const size_t end = rest.find('\n');
        const std::string_view line = trim(rest.substr(0, end));
        rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
        if (line.starts_with("[")) break;  // a table: the top level is over
        if (!line.starts_with(key)) continue;
        const std::string_view after = trim(line.substr(key.size()));
        if (after.empty() || after.front() != '=') continue;
        const std::string_view value = trim(after.substr(1));
        // A basic or a literal string: both are valid TOML for the manifest's parser.
        if (value.size() < 2 || (value.front() != '"' && value.front() != '\'')) return std::nullopt;
        const size_t close = value.find(value.front(), 1);
        if (close == std::string_view::npos) return std::nullopt;
        return std::string(value.substr(1, close - 1));
    }
    return std::nullopt;
}

namespace {

// The plugin.toml's version when it is a valid version name (it names a
// folder); "unknown" otherwise.
std::string plugin_version(const fs::path& folder) {
    const std::optional<std::string> version = plugin_toml_string(folder, "version");
    return version && versions::valid_version_name(*version) ? *version : std::string("unknown");
}

// Removes replaced/<id>-<version> for every version but `keep`, and says what it did. A plugin id has no
// dot and a version starts with major.minor, so another plugin's copy (map-tools-extra-1.0.0 beside
// map-tools) never reads as one of these.
std::vector<std::string> remove_other_copies(const fs::path& replaced_dir, const std::string& id,
                                             const fs::path& keep) {
    std::vector<std::string> log;
    const std::string prefix = id + "-";
    std::error_code ec;
    std::vector<fs::path> copies;
    for (fs::directory_iterator it(replaced_dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path p = it->path();
        const std::string name = utf8(p.filename());
        if (p.filename() == keep || !name.starts_with(prefix)) continue;
        const std::string version = name.substr(prefix.size());
        if (version == "unknown" || versions::valid_version_name(version)) copies.push_back(p);
    }
    for (const fs::path& p : copies) {
        const DWORD code = detail::remove_tree(p);
        log.push_back(code == 0 ? "removed the older copy " + utf8(p)
                                : detail::with_code("cannot remove the older copy " + utf8(p), code));
    }
    return log;
}

}  // namespace

fs::path staged_plugins_dir(const fs::path& anvil_dir) { return anvil_dir / "plugins" / kStagedFolder; }

fs::path replaced_plugins_dir(const fs::path& anvil_dir) { return anvil_dir / "data" / "anvil" / "replaced"; }

SwapResult swap_staged_plugins(const fs::path& anvil_dir, const HeldFn& held) {
    SwapResult out;
    const fs::path staged = staged_plugins_dir(anvil_dir);
    std::error_code ec;
    std::vector<fs::path> entries;
    for (fs::directory_iterator it(staged, ec), end; !ec && it != end; it.increment(ec)) entries.push_back(it->path());
    for (const fs::path& from : entries) {
        const std::string id = utf8(from.filename());
        const auto refuse = [&](const std::string& why) {
            out.failed.push_back(id);
            out.log.push_back("staged plugin " + id + ": " + why + "; left as it was");
        };
        const DWORD attributes = GetFileAttributesW(from.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
        if (!is_valid_plugin_id(id) || is_reserved_plugin_id(id)) {
            refuse("not a plugin id");
            continue;
        }
        if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            refuse("a link, not a folder");
            continue;
        }
        if (GetFileAttributesW((from / "plugin.toml").c_str()) == INVALID_FILE_ATTRIBUTES) {
            refuse("it has no plugin.toml");
            continue;
        }
        // The inventory takes the id from plugin.toml: a folder must hold the plugin it is named after.
        if (const std::optional<std::string> declared = plugin_toml_string(from, "id"); declared != id) {
            refuse("its plugin.toml says id " + (declared ? "\"" + *declared + "\"" : std::string("nothing")));
            continue;
        }
        const fs::path target = anvil_dir / "plugins" / detail::widen(id);
        // Left by a start whose swap lost the installed copy: the plugin is installed, only not in place.
        const fs::path mark = staged / detail::widen(id + kInstalledMark);
        const bool was_installed = GetFileAttributesW(mark.c_str()) != INVALID_FILE_ATTRIBUTES;
        if (GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES) {
            if (const DWORD code = GetLastError(); code != ERROR_FILE_NOT_FOUND && code != ERROR_PATH_NOT_FOUND) {
                refuse(detail::with_code("cannot read " + utf8(target), code));
                continue;
            }
        }
        if (was_installed && GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES) {
            if (!MoveFileExW(from.c_str(), target.c_str(), 0)) {
                refuse(detail::with_code("cannot move it to " + utf8(target) + " (a start before lost the installed "
                                         "copy)",
                                         GetLastError()));
                continue;
            }
            DeleteFileW(mark.c_str());
            out.swapped.push_back(id);
            out.log.push_back("staged plugin " + id + ": moved " + utf8(from) + " to " + utf8(target) +
                              ", where a start before could not put it");
            continue;
        }
        if (GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES) {
            // Removed by the player after the update was staged: an update never installs a plugin.
            if (const DWORD code = detail::remove_tree(from); code != 0) {
                refuse(detail::with_code("the plugin is no longer installed, and its staged update cannot be removed",
                                         code));
                continue;
            }
            out.dropped.push_back(id);
            out.log.push_back("staged plugin " + id + ": the plugin is no longer installed; its staged update was removed");
            continue;
        }
        // Not newer than the installed copy (installed since, by the Manager or by hand), or held since it
        // was staged (the start plan would skip it): the staged update goes and the installed copy stays.
        const std::string staged_version = plugin_version(from), installed_version = plugin_version(target);
        std::string why;
        if (staged_version != "unknown" && installed_version != "unknown" &&
            versions::compare_versions(staged_version, installed_version) <= 0) {
            why = "its version " + staged_version + " is not newer than the installed " + installed_version;
        } else if (held) {
            why = held(from, id);
        }
        if (!why.empty()) {
            if (const DWORD code = detail::remove_tree(from); code != 0) {
                refuse(detail::with_code(why + ", and its staged update cannot be removed", code));
                continue;
            }
            out.dropped.push_back(id);
            out.log.push_back("staged plugin " + id + ": " + why + "; its staged update was removed and the installed "
                              "copy stays");
            continue;
        }
        const fs::path replaced = replaced_plugins_dir(anvil_dir) / detail::widen(id + "-" + plugin_version(target));
        fs::create_directories(replaced.parent_path(), ec);
        if (const DWORD code = detail::remove_tree(replaced); code != 0) {
            refuse(detail::with_code("cannot remove the older copy " + utf8(replaced), code));
            continue;
        }
        // replaced/ keeps one copy of a plugin: the copies of its other versions go (spec §7).
        for (const std::string& line : remove_other_copies(replaced.parent_path(), id, replaced.filename())) {
            out.log.push_back("staged plugin " + id + ": " + line);
        }
        // The mark goes first: a start that ends between the two moves below leaves no anvil/plugins/<id>,
        // and without the mark the next start would take that for a plugin the player removed.
        if (const DWORD code = detail::write_file(mark, "installed\n"); code != 0) {
            refuse(detail::with_code("cannot write " + utf8(mark), code));
            continue;
        }
        if (!MoveFileExW(target.c_str(), replaced.c_str(), 0)) {
            const DWORD code = GetLastError();
            DeleteFileW(mark.c_str());
            refuse(detail::with_code("cannot move " + utf8(target) + " aside", code));
            continue;
        }
        out.log.push_back("staged plugin " + id + ": moved " + utf8(target) + " to " + utf8(replaced));
        if (!MoveFileExW(from.c_str(), target.c_str(), 0)) {
            const DWORD code = GetLastError();
            // Put the installed folder back, so both stay as they were.
            if (!MoveFileExW(replaced.c_str(), target.c_str(), 0)) {
                const DWORD back = GetLastError();
                out.lost.push_back({id, replaced});
                // The mark stays: the next start moves the staged copy in rather than taking the plugin for removed.
                out.log.push_back("staged plugin " + id + ": " + detail::with_code("cannot move it in", code) + ", and " +
                                  detail::with_code("cannot move the old folder back from " + utf8(replaced), back));
                continue;
            }
            DeleteFileW(mark.c_str());
            out.log.push_back("staged plugin " + id + ": moved " + utf8(target) + " back");
            refuse(detail::with_code("cannot move it to " + utf8(target), code));
            continue;
        }
        DeleteFileW(mark.c_str());
        out.swapped.push_back(id);
        out.log.push_back("staged plugin " + id + ": moved " + utf8(from) + " to " + utf8(target));
    }
    // A mark without its staged folder is left by a start that ended after both moves: the swap is done.
    for (const fs::path& p : entries) {
        const std::wstring name = p.filename().wstring();
        const std::wstring suffix = detail::widen(kInstalledMark);
        if (name.size() > suffix.size() && name.ends_with(suffix) &&
            GetFileAttributesW((staged / name.substr(0, name.size() - suffix.size())).c_str()) == INVALID_FILE_ATTRIBUTES) {
            DeleteFileW(p.c_str());
        }
    }
    if (!entries.empty() || fs::exists(staged)) RemoveDirectoryW(staged.c_str());  // only when empty
    return out;
}

}  // namespace anvil::update
