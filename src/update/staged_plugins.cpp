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

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

// A top-level `key = "..."` of a plugin.toml; nullopt when there is none.
std::optional<std::string> top_level_string(const fs::path& folder, std::string_view key) {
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
        if (value.size() < 2 || value.front() != '"') return std::nullopt;
        const size_t close = value.find('"', 1);
        if (close == std::string_view::npos) return std::nullopt;
        return std::string(value.substr(1, close - 1));
    }
    return std::nullopt;
}

// The plugin.toml's version when it is a valid version name (it names a
// folder); "unknown" otherwise.
std::string plugin_version(const fs::path& folder) {
    const std::optional<std::string> version = top_level_string(folder, "version");
    return version && versions::valid_version_name(*version) ? *version : std::string("unknown");
}

}  // namespace

fs::path staged_plugins_dir(const fs::path& anvil_dir) { return anvil_dir / "plugins" / kStagedFolder; }

fs::path replaced_plugins_dir(const fs::path& anvil_dir) { return anvil_dir / "data" / "anvil" / "replaced"; }

SwapResult swap_staged_plugins(const fs::path& anvil_dir) {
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
        if (const std::optional<std::string> declared = top_level_string(from, "id"); declared != id) {
            refuse("its plugin.toml says id " + (declared ? "\"" + *declared + "\"" : std::string("nothing")));
            continue;
        }
        const fs::path target = anvil_dir / "plugins" / detail::widen(id);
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
        const fs::path replaced = replaced_plugins_dir(anvil_dir) / detail::widen(id + "-" + plugin_version(target));
        fs::create_directories(replaced.parent_path(), ec);
        if (const DWORD code = detail::remove_tree(replaced); code != 0) {
            refuse(detail::with_code("cannot remove the older copy " + utf8(replaced), code));
            continue;
        }
        if (!MoveFileExW(target.c_str(), replaced.c_str(), 0)) {
            refuse(detail::with_code("cannot move " + utf8(target) + " aside", GetLastError()));
            continue;
        }
        out.log.push_back("staged plugin " + id + ": moved " + utf8(target) + " to " + utf8(replaced));
        if (!MoveFileExW(from.c_str(), target.c_str(), 0)) {
            const DWORD code = GetLastError();
            // Put the installed folder back, so both stay as they were.
            if (!MoveFileExW(replaced.c_str(), target.c_str(), 0)) {
                const DWORD back = GetLastError();
                out.lost.push_back({id, replaced});
                out.log.push_back("staged plugin " + id + ": " + detail::with_code("cannot move it in", code) + ", and " +
                                  detail::with_code("cannot move the old folder back from " + utf8(replaced), back));
                continue;
            }
            out.log.push_back("staged plugin " + id + ": moved " + utf8(target) + " back");
            refuse(detail::with_code("cannot move it to " + utf8(target), code));
            continue;
        }
        out.swapped.push_back(id);
        out.log.push_back("staged plugin " + id + ": moved " + utf8(from) + " to " + utf8(target));
    }
    if (!entries.empty() || fs::exists(staged)) RemoveDirectoryW(staged.c_str());  // only when empty
    return out;
}

}  // namespace anvil::update
