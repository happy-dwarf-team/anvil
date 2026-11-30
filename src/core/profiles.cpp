#include "profiles.hpp"

#include <algorithm>
#include <charconv>

namespace anvil {
namespace {

std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    return text;
}

int compare(const std::vector<uint64_t>& a, const std::vector<uint64_t>& b) {
    const size_t n = std::max(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        const uint64_t x = i < a.size() ? a[i] : 0;
        const uint64_t y = i < b.size() ? b[i] : 0;
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

bool entry_identity(const ProfileMatch& m, const PlaysetMod& mod) {
    if (!m.workshop_id.empty() && m.workshop_id != mod.workshop_id) return false;
    if (!m.name.empty() && m.name != mod.name) return false;
    return !m.workshop_id.empty() || !m.name.empty();
}

std::string in_quotes(std::string_view text) { return "'" + std::string(text) + "'"; }

std::string mod_words(const PlaysetMod& mod) {
    std::string out = "mod " + in_quotes(mod.name);
    if (!mod.version.empty()) out += " " + mod.version;
    if (!mod.workshop_id.empty()) out += ", Workshop " + mod.workshop_id;
    return out;
}

}  // namespace

std::optional<std::vector<uint64_t>> mod_version_parts(std::string_view version) {
    version = trim(version);
    if (!version.empty() && (version.front() == 'v' || version.front() == 'V')) version.remove_prefix(1);
    std::vector<uint64_t> parts;
    while (!version.empty()) {
        uint64_t part = 0;
        const auto [end, ec] = std::from_chars(version.data(), version.data() + version.size(), part);
        if (ec != std::errc()) break;
        parts.push_back(part);
        version.remove_prefix(static_cast<size_t>(end - version.data()));
        if (version.size() < 2 || version.front() != '.' || version[1] < '0' || version[1] > '9') break;
        version.remove_prefix(1);
    }
    if (parts.empty()) return std::nullopt;
    return parts;
}

std::optional<std::vector<VersionComparator>> parse_version_range(std::string_view range, std::string& error) {
    std::vector<VersionComparator> out;
    if (trim(range).empty()) {
        error = "an empty range; leave 'version' out for any version";
        return std::nullopt;
    }
    while (true) {
        const size_t comma = range.find(',');
        std::string_view item = trim(range.substr(0, comma));
        VersionComparator c;
        if (item.starts_with(">=")) c.op = VersionComparator::Op::Ge, item.remove_prefix(2);
        else if (item.starts_with("<=")) c.op = VersionComparator::Op::Le, item.remove_prefix(2);
        else if (item.starts_with(">")) c.op = VersionComparator::Op::Gt, item.remove_prefix(1);
        else if (item.starts_with("<")) c.op = VersionComparator::Op::Lt, item.remove_prefix(1);
        else if (item.starts_with("=")) c.op = VersionComparator::Op::Eq, item.remove_prefix(1);
        else {
            error = "'" + std::string(item) + "' must start with >=, >, <=, < or =";
            return std::nullopt;
        }
        item = trim(item);
        const auto parts = mod_version_parts(item);
        // The whole comparator must be a version: digits and dots, an optional leading v.
        const bool clean = parts && std::all_of(item.begin() + ((item.front() == 'v' || item.front() == 'V') ? 1 : 0),
                                               item.end(), [](char ch) { return (ch >= '0' && ch <= '9') || ch == '.'; });
        if (!clean) {
            error = "'" + std::string(item) + "' is not a version such as 3.0 or v1.2.3";
            return std::nullopt;
        }
        c.version = *parts;
        out.push_back(std::move(c));
        if (comma == std::string_view::npos) break;
        range.remove_prefix(comma + 1);
    }
    return out;
}

bool version_in_range(std::string_view version, std::string_view range) {
    if (trim(range).empty()) return true;
    std::string error;
    const auto comparators = parse_version_range(range, error);
    const auto parts = mod_version_parts(version);
    if (!comparators || !parts) return false;
    for (const VersionComparator& c : *comparators) {
        const int r = compare(*parts, c.version);
        bool ok = false;
        switch (c.op) {
        case VersionComparator::Op::Ge: ok = r >= 0; break;
        case VersionComparator::Op::Gt: ok = r > 0; break;
        case VersionComparator::Op::Le: ok = r <= 0; break;
        case VersionComparator::Op::Lt: ok = r < 0; break;
        case VersionComparator::Op::Eq: ok = r == 0; break;
        }
        if (!ok) return false;
    }
    return true;
}

ProfileResolution resolve_automatic(const SettingsFile& schema, const std::vector<PlaysetMod>& mods) {
    ProfileResolution r;
    r.selected = kProfileAuto;
    r.resolved = kProfileDefault;
    r.automatic = kProfileDefault;
    std::vector<std::string> outside;
    for (const Profile& p : schema.profiles) {
        for (const ProfileMatch& m : p.match) {
            for (const PlaysetMod& mod : mods) {
                if (!entry_identity(m, mod)) continue;
                if (version_in_range(mod.version, m.version)) {
                    r.resolved = p.id;
                    r.automatic = p.id;
                    r.mod_name = mod.name;
                    r.mod_version = mod.version;
                    r.mod_workshop_id = mod.workshop_id;
                    return r;  // an earlier profile wins; the misses before it no longer decide
                }
                std::string line = "mod " + in_quotes(mod.name) + " " + (mod.version.empty() ? "(no version)" : mod.version) +
                                   " is outside the range of profile " + in_quotes(p.id) + " (" + m.version + ")";
                if (std::find(outside.begin(), outside.end(), line) == outside.end()) outside.push_back(std::move(line));
            }
        }
    }
    r.outside = std::move(outside);
    return r;
}

ProfileResolution resolve_profile(const SettingsFile& schema, const std::optional<std::string>& player_text,
                                  const std::optional<std::string>& environment, const std::vector<PlaysetMod>& mods) {
    const Setting* selector = schema.selector();
    std::string selected(kProfileAuto);
    ProfileResolution::Source source = ProfileResolution::Source::Default;
    std::string warning;
    if (selector != nullptr && player_text) {
        // The player's file as the settings read it: an unknown value keeps the default.
        const PlayerSettings player = parse_player_settings(schema, *player_text);
        if (const auto& v = player.values[selector->id]) {
            selected = selector->options[static_cast<size_t>(v->integer)].name;
            source = ProfileResolution::Source::File;
        } else {
            // Why the value is not used, if it is the selector's.
            for (const std::string& w : player.warnings) {
                if (w.find(selector->name) != std::string::npos) warning = w;
            }
        }
    }
    if (selector != nullptr && environment) {
        if (selector_index(*selector, *environment)) {
            selected = *environment;
            source = ProfileResolution::Source::Environment;
        } else {
            warning = "the environment variable's value '" + *environment + "' is not a profile; Automatic applies";
        }
    }
    ProfileResolution r = resolve_automatic(schema, mods);
    if (selected != kProfileAuto) {
        r.selected = selected;
        r.resolved = selected;
    }
    r.source = source;
    r.warning = std::move(warning);
    return r;
}

std::string profile_log_line(const SettingsFile& schema, const ProfileResolution& r) {
    const auto label = [&](const std::string& id) {
        const Profile* p = schema.find_profile(id);
        return in_quotes(id) + (p != nullptr && p->label != id ? " (" + p->label + ")" : "");
    };
    std::string from;
    if (r.source == ProfileResolution::Source::Environment) from = " (environment variable)";
    if (r.selected == kProfileCustom) return "settings profile Custom" + from;
    if (r.selected != kProfileAuto) return "settings profile " + label(r.resolved) + from;
    std::string line = "settings profile Automatic: " + label(r.resolved);
    if (!r.mod_name.empty()) {
        PlaysetMod mod;
        mod.name = r.mod_name;
        mod.version = r.mod_version;
        mod.workshop_id = r.mod_workshop_id;
        line += " (" + mod_words(mod) + ")";
    } else {
        line += " (no profile matches the enabled mods)";
    }
    return line + from;
}

std::vector<SettingValue> profile_values(const SettingsFile& schema, std::string_view profile, std::string_view selector) {
    std::vector<SettingValue> values;
    values.reserve(schema.settings.size());
    for (const Setting& s : schema.settings) values.push_back(s.default_value);
    if (const Profile* p = schema.find_profile(profile)) {
        for (const auto& [id, value] : p->values) {
            if (id < values.size()) values[id] = value;
        }
    }
    if (const Setting* sel = schema.selector()) {
        if (const auto index = selector_index(*sel, selector)) values[sel->id].integer = *index;
    }
    return values;
}

std::vector<bool> profile_modules_on(const SettingsFile& schema, const Manifest& manifest, std::string_view profile) {
    std::vector<bool> on;
    const Profile* p = schema.find_profile(profile);
    for (const Module& m : manifest.modules) {
        bool value = m.enabled_by_default;
        if (p != nullptr) {
            for (const auto& [id, switch_on] : p->modules) {
                if (id == m.id) value = switch_on;
            }
        }
        on.push_back(value);
    }
    return on;
}

std::vector<SettingValue> next_start_values(const SettingsFile& schema, const std::vector<SettingValue>& file_values,
                                            std::string_view automatic) {
    const Setting* selector = schema.selector();
    if (selector == nullptr || selector->id >= file_values.size()) return file_values;
    const auto index = static_cast<size_t>(file_values[selector->id].integer);
    const std::string name = index < selector->options.size() ? selector->options[index].name : std::string(kProfileAuto);
    if (name == kProfileCustom) return file_values;
    return profile_values(schema, name == kProfileAuto ? automatic : std::string_view(name), name);
}

std::vector<SettingValue> custom_from_profile(const SettingsFile& schema, const std::vector<SettingValue>& file_values,
                                              std::string_view automatic) {
    std::vector<SettingValue> values = next_start_values(schema, file_values, automatic);
    if (const Setting* selector = schema.selector()) values[selector->id].integer = static_cast<int64_t>(selector->options.size() - 1);
    return values;
}

std::optional<int64_t> selector_index(const Setting& selector, std::string_view value) {
    for (size_t i = 0; i < selector.options.size(); ++i) {
        if (selector.options[i].name == value) return static_cast<int64_t>(i);
    }
    return std::nullopt;
}

}  // namespace anvil
