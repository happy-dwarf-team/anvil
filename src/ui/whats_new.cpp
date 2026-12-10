#include "ui/whats_new.hpp"

#include "core/json.hpp"
#include "core/semver.hpp"

#include <algorithm>

namespace anvil::ui {
namespace {

// `line` cut to kMaxNoteChars characters (code points) at most, ending in "…" when cut.
std::string limited(const std::string& line) {
    std::size_t chars = 0;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if ((static_cast<unsigned char>(line[i]) & 0xC0) == 0x80) continue;  // a continuation byte
        if (chars == kMaxNoteChars - 1) {
            // Room for the ellipsis only if more than one character is left.
            std::size_t rest = 0;
            for (std::size_t j = i; j < line.size(); ++j) rest += (static_cast<unsigned char>(line[j]) & 0xC0) != 0x80;
            if (rest <= 1) return line;
            return line.substr(0, i) + "\xE2\x80\xA6";
        }
        ++chars;
    }
    return line;
}

std::vector<std::string> lines_of(const Json* array) {
    std::vector<std::string> out;
    if (array == nullptr || !array->is_array()) return out;
    for (const Json& item : array->items()) {
        if (out.size() == kMaxNotes) break;
        if (!item.is_string()) continue;
        std::string line = item.as_string();
        // One line each: a line break would make one note look like two. Control
        // characters (tab, CR, LF) and U+2028/U+2029 become spaces.
        for (char& c : line) {
            if (static_cast<unsigned char>(c) < 0x20 || c == '\x7F') c = ' ';
        }
        for (const char* separator : {"\xE2\x80\xA8", "\xE2\x80\xA9"}) {
            for (std::size_t at = line.find(separator); at != std::string::npos; at = line.find(separator, at)) {
                line.replace(at, 3, " ");
            }
        }
        if (line.find_first_not_of(' ') == std::string::npos) continue;
        out.push_back(limited(line));
    }
    return out;
}

std::optional<Version> version_of(std::string_view text) { return text.empty() ? std::nullopt : Version::parse(text); }

// A change worth telling: another version, and not an older one than the one told. A
// rollback (ADR 0026, or a player putting an older build back) is no news; a version that
// does not parse counts as changed.
bool moved_on(std::string_view told, std::string_view running) {
    if (told == running) return false;
    const std::optional<Version> was = version_of(told), now = version_of(running);
    return !(was && now && *now < *was);
}

}  // namespace

std::vector<ReleaseNotes> parse_whats_new(std::string_view text, std::string_view language, std::string& error) {
    std::vector<ReleaseNotes> out;
    const std::optional<Json> json = parse_json(text, error);
    if (!json) return out;
    const Json* schema = json->find("schema");
    if (!json->is_object() || schema == nullptr || !schema->is_integer() || schema->as_integer() != 1) {
        error = "not a whats-new.json of schema 1";
        return out;
    }
    const Json* releases = json->find("releases");
    if (releases == nullptr || !releases->is_array()) {
        error = "no \"releases\" array";
        return out;
    }
    for (const Json& release : releases->items()) {
        if (out.size() == kMaxReleases) break;
        if (!release.is_object()) continue;
        const Json* version = release.find("version");
        if (version == nullptr || !version->is_string() || !Version::parse(version->as_string())) continue;
        std::vector<std::string> notes;
        if (const Json* translations = release.find("translations"); translations != nullptr && !language.empty()) {
            notes = lines_of(translations->find(language));
        }
        if (notes.empty()) notes = lines_of(release.find("notes"));
        if (notes.empty()) continue;
        out.push_back({version->as_string(), std::move(notes)});
    }
    error.clear();
    return out;
}

std::vector<std::string> notes_between(const std::vector<ReleaseNotes>& releases, std::string_view from,
                                       std::string_view to) {
    std::vector<std::string> out;
    const std::optional<Version> low = version_of(from), high = version_of(to);
    if (!high) return out;
    // Newest first, whatever the file's order.
    std::vector<std::pair<Version, const ReleaseNotes*>> picked;
    for (const ReleaseNotes& release : releases) {
        const std::optional<Version> v = Version::parse(release.version);
        if (!v || *high < *v) continue;
        if (low ? !(*low < *v) : !(*v == *high)) continue;
        picked.emplace_back(*v, &release);
    }
    std::stable_sort(picked.begin(), picked.end(), [](const auto& a, const auto& b) { return b.first < a.first; });
    for (const auto& [v, release] : picked) {
        for (const std::string& line : release->notes) {
            if (out.size() == kMaxNotes) return out;
            out.push_back(line);
        }
    }
    return out;
}

std::optional<SeenVersions> parse_seen(std::string_view text) {
    std::string error;
    const std::optional<Json> json = parse_json(text, error);
    if (!json || !json->is_object()) return std::nullopt;
    const Json* schema = json->find("schema");
    if (schema == nullptr || !schema->is_integer() || schema->as_integer() != 1) return std::nullopt;
    SeenVersions seen;
    if (const Json* anvil = json->find("anvil"); anvil != nullptr && anvil->is_string()) seen.anvil = anvil->as_string();
    if (const Json* plugins = json->find("plugins"); plugins != nullptr && plugins->is_object()) {
        for (const auto& [id, version] : plugins->members()) {
            if (version.is_string()) seen.plugins[id] = version.as_string();
        }
    }
    return seen;
}

std::string seen_text(const SeenVersions& seen) {
    Json json = Json::object();
    json.set("schema", 1);
    json.set("anvil", seen.anvil);
    Json plugins = Json::object();
    for (const auto& [id, version] : seen.plugins) plugins.set(id, version);
    json.set("plugins", std::move(plugins));
    return write_json(json, true);
}

WhatsNew whats_new(const std::optional<SeenVersions>& seen, bool earlier_start, std::string_view anvil_version,
                   const std::vector<ReleaseNotes>& anvil_releases, const std::vector<InstalledPlugin>& installed) {
    WhatsNew change;
    if (seen ? moved_on(seen->anvil, anvil_version) : earlier_start) {
        change.anvil_from = seen ? seen->anvil : "";
        change.anvil_to = anvil_version;
        change.anvil_notes = notes_between(anvil_releases, change.anvil_from, anvil_version);
    }
    if (!seen) return change;
    for (const InstalledPlugin& plugin : installed) {
        const auto was = seen->plugins.find(plugin.id);
        if (was == seen->plugins.end() || plugin.version.empty() || !moved_on(was->second, plugin.version)) continue;
        change.plugins.push_back(
            {plugin.id, plugin.name, was->second, plugin.version, notes_between(plugin.releases, was->second, plugin.version)});
    }
    return change;
}

SeenVersions seen_now(const std::optional<SeenVersions>& before, std::string_view anvil_version,
                      const std::vector<InstalledPlugin>& installed) {
    SeenVersions seen;
    if (before) seen.plugins = before->plugins;
    seen.anvil = anvil_version;
    for (const InstalledPlugin& plugin : installed) {
        if (!plugin.version.empty()) seen.plugins[plugin.id] = plugin.version;
    }
    return seen;
}

bool journal_has_earlier_start(std::string_view journal_text) {
    int starts = 0;
    while (!journal_text.empty()) {
        const std::size_t end = journal_text.find('\n');
        const std::string_view line = journal_text.substr(0, end);
        journal_text = end == std::string_view::npos ? std::string_view() : journal_text.substr(end + 1);
        if (line.starts_with("start ") && ++starts > 1) return true;
    }
    return false;
}

bool has_earlier_start(std::string_view journal_text, bool last_start_left) {
    return last_start_left || journal_has_earlier_start(journal_text);
}

}  // namespace anvil::ui
