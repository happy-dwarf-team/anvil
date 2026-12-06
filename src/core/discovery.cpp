#include "discovery.hpp"

#include "nearest_name.hpp"

#include <toml++/toml.hpp>

#include <algorithm>

namespace anvil {

namespace {

// A key of the wrong type: as a file that does not parse (K3, #537), so a
// list the loader cannot read never turns a plugin back on.
struct WrongType {
    std::string what;
    uint32_t line;
};

uint32_t line_of(const toml::node& node) { return static_cast<uint32_t>(node.source().begin.line); }

void read_ids(const toml::table& t, const char* key, std::vector<std::string>& out) {
    const toml::node* node = t.get(key);
    if (node == nullptr) return;
    const auto* list = node->as_array();
    if (list == nullptr) throw WrongType{std::string(key) + " is not a list of strings", line_of(*node)};
    for (const auto& item : *list) {
        const auto v = item.value<std::string>();
        if (!v) throw WrongType{std::string(key) + " has a value that is not a string", line_of(item)};
        out.push_back(*v);
    }
}

// Every key anvil.toml has (design §11; the Manager's and the overlay's
// trusted_list included).
constexpr std::string_view kKnownKeys[] = {"enabled",         "disabled_plugins", "log_level",
                                           "profile",         "allow_ironman",    "allow_multiplayer",
                                           "enabled_modules", "disabled_modules", "trusted_list"};

// An optional true/false key: anything else is false, with a warning.
bool read_flag(const toml::table& t, const char* key, std::vector<AnvilSettings::Warning>& warnings) {
    const toml::node* node = t.get(key);
    if (node == nullptr) return false;
    if (const auto value = node->value_exact<bool>()) return *value;
    warnings.push_back({line_of(*node), std::string(key) + " is not true or false; false is used"});
    return false;
}

}  // namespace

bool module_enabled(const AnvilSettings& settings, const std::string& key, bool enabled_by_default) {
    const auto listed = [&](const std::vector<std::string>& ids) {
        return std::find(ids.begin(), ids.end(), key) != ids.end();
    };
    if (listed(settings.disabled_modules)) return false;
    if (listed(settings.enabled_modules)) return true;
    return enabled_by_default;
}

AnvilSettings read_anvil_settings(const std::filesystem::path& file) {
    AnvilSettings s;
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return s;
    try {
        const toml::table t = toml::parse_file(file.wstring());
        if (const toml::node* enabled = t.get("enabled")) {
            if (!enabled->is_boolean()) throw WrongType{"enabled is not true or false", line_of(*enabled)};
            s.enabled = *enabled->value<bool>();
        }
        read_ids(t, "disabled_plugins", s.disabled_plugins);
        read_ids(t, "allow_ironman", s.allow_ironman);
        read_ids(t, "allow_multiplayer", s.allow_multiplayer);
        read_ids(t, "enabled_modules", s.enabled_modules);
        read_ids(t, "disabled_modules", s.disabled_modules);
        // The rest only warn: none of them turns a plugin on.
        if (const toml::node* level = t.get("log_level")) {
            static constexpr std::string_view kLevels[] = {"debug", "info", "warning", "error"};
            const std::string text = level->value_or<std::string>("");
            if (text == "debug") s.log_level = ANVIL_LOG_DEBUG;
            else if (text == "warning") s.log_level = ANVIL_LOG_WARNING;
            else if (text == "error") s.log_level = ANVIL_LOG_ERROR;
            else if (text != "info") {
                std::string near = nearest_name(text, kLevels);
                for (const std::string_view known : kLevels) {  // "warn", "err": a shortened name
                    if (near.empty() && text.size() >= 3 && known.starts_with(text)) near = known;
                }
                s.warnings.push_back({line_of(*level), "log_level is not \"debug\", \"info\", \"warning\" or \"error\"" +
                                                           (near.empty() ? std::string() : " (did you mean \"" + near + "\"?)") +
                                                           "; \"info\" is used"});
            }
        }
        s.profile = read_flag(t, "profile", s.warnings);
        // Only the Manager and the overlay act on it; anything but true is off.
        s.trusted_list = read_flag(t, "trusted_list", s.warnings);
        for (const auto& [key, value] : t) {
            const std::string name(key.str());
            if (std::find(std::begin(kKnownKeys), std::end(kKnownKeys), name) != std::end(kKnownKeys)) continue;
            const std::string near = nearest_name(name, kKnownKeys);
            s.warnings.push_back({static_cast<uint32_t>(key.source().begin.line),
                                  "unknown key '" + name + "'" + (near.empty() ? std::string() : " (did you mean '" + near + "'?)") +
                                      "; ignored"});
        }
        std::stable_sort(s.warnings.begin(), s.warnings.end(),
                         [](const AnvilSettings::Warning& a, const AnvilSettings::Warning& b) { return a.line < b.line; });
    } catch (const toml::parse_error& e) {
        s = AnvilSettings{};
        s.error = std::string(e.description());
        s.line = static_cast<uint32_t>(e.source().begin.line);
    } catch (const WrongType& e) {
        s = AnvilSettings{};
        s.error = e.what;
        s.line = e.line;
    }
    return s;
}

std::vector<std::filesystem::path> plugin_folders(const std::filesystem::path& plugins_dir) {
    std::error_code ec;
    std::vector<std::filesystem::path> folders;
    // increment(ec): a range-for's operator++ throws when the listing fails
    // midway (a drive that goes away), which would end the whole start-up.
    for (auto it = std::filesystem::directory_iterator(plugins_dir, ec);
         !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        std::error_code type_ec;
        if (!it->is_directory(type_ec)) continue;
        // .staged (ADR 0026 spec §7) and any other dot folder hold no plugin of this start.
        if (it->path().filename().wstring().starts_with(L'.')) continue;
        folders.push_back(it->path());
    }
    std::sort(folders.begin(), folders.end());
    return folders;
}

i18n::Message missing_entry_reason(const Manifest& manifest) {
    std::error_code ec;
    // plugin.toml is UTF-8; `/ std::string` would read the name in the ANSI code page.
    const std::u8string entry(manifest.entry.begin(), manifest.entry.end());
    if (std::filesystem::exists(manifest.folder / entry, ec)) return {};
    return i18n::Message("entry_missing", {manifest.entry});
}

}  // namespace anvil
