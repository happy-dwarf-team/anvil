#include "trust.hpp"

#include "files.hpp"
#include "log.hpp"
#include "manifest.hpp"
#include "settings.hpp"

#include <toml++/toml.hpp>
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>

namespace anvil {

namespace {

const std::set<std::string, std::less<>> kKeys = {"id", "version", "mod", "mod_name", "workshop_id", "hash", "approved", "by"};
const std::set<std::string, std::less<>> kHeldKeys = {"id", "hash", "since", "why", "overruled"};

struct Fail {
    std::string message;
    uint32_t line = 0;
};

uint32_t line_of(const toml::source_region& source) { return static_cast<uint32_t>(source.begin.line); }

std::string text_of(const toml::table& t, const char* key, uint32_t line) {
    const toml::node* node = t.get(key);
    if (node == nullptr) throw Fail{std::string("missing key '") + key + "'", line};
    const auto value = node->value<std::string>();
    if (!value || !node->is_string()) throw Fail{std::string(key) + " must be a string", line_of(node->source())};
    return *value;
}

bool is_hash(std::string_view text) {
    return text.size() == 64 && text.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

std::string date_text(const toml::date_time& dt) {
    char text[40];
    std::snprintf(text, sizeof(text), "%04u-%02u-%02uT%02u:%02u:%02uZ", dt.date.year, dt.date.month, dt.date.day,
                  dt.time.hour, dt.time.minute, dt.time.second);
    return text;
}

// An offset date-time in UTC, as `since` and `overruled` hold it.
std::string utc_of(const toml::table& t, const char* key, uint32_t line) {
    const toml::node* node = t.get(key);
    if (node == nullptr) throw Fail{std::string("missing key '") + key + "'", line};
    const auto dt = node->value<toml::date_time>();
    if (!dt) throw Fail{std::string(key) + " must be a date-time", line_of(node->source())};
    if (!dt->offset || dt->offset->minutes != 0) {
        throw Fail{std::string(key) + " must be in UTC (ending in Z)", line_of(node->source())};
    }
    return date_text(*dt);
}

bool is_utc(const std::string& text) { return text.size() == 20 && text[10] == 'T' && text.back() == 'Z'; }

// [[held]] tables (ADR 0016 A2).
std::vector<Hold> read_holds(const toml::node& node) {
    const toml::array* list = node.as_array();
    if (list == nullptr || !list->is_array_of_tables()) {
        throw Fail{"held must be an array of [[held]] tables", line_of(node.source())};
    }
    std::vector<Hold> holds;
    std::set<std::string> seen;
    for (const toml::node& item : *list) {
        const toml::table& t = *item.as_table();
        const uint32_t line = line_of(t.source());
        for (const auto& [key, value] : t) {
            if (!kHeldKeys.contains(key.str())) {
                throw Fail{"unknown key '" + std::string(key.str()) + "'", line_of(value.source())};
            }
        }
        Hold h;
        h.line = line;
        h.id = text_of(t, "id", line);
        if (!is_valid_plugin_id(h.id)) throw Fail{"held id '" + h.id + "' is not a plugin id", line};
        h.hash = text_of(t, "hash", line);
        if (!is_hash(h.hash)) throw Fail{"held hash of '" + h.id + "' is not 64 lower-case hex digits", line};
        if (!seen.insert(h.hash).second) throw Fail{"the hash of '" + h.id + "' is held twice", line};
        h.since = utc_of(t, "since", line);
        h.why = text_of(t, "why", line);
        if (h.why != "blocked" && h.why != "withdrawn") throw Fail{"why must be \"blocked\" or \"withdrawn\"", line};
        if (t.get("overruled") != nullptr) h.overruled = utc_of(t, "overruled", line);
        holds.push_back(std::move(h));
    }
    return holds;
}

bool refuse_unparsed(const std::filesystem::path& file, const TrustFile& current, std::string& error) {
    if (current.error.empty()) return false;
    error = narrow(file.wstring()) + " does not parse (" + current.error +
            (current.line ? ", line " + std::to_string(current.line) : std::string()) + "); fix or remove it first";
    return true;
}

std::string list_approved_line(const TrustEntry& e) { return e.id + " " + e.hash + " " + e.approved + "\n"; }

std::string read_list_approved(const std::filesystem::path& trust_file) {
    std::ifstream in(list_approved_file(trust_file), std::ios::binary);
    std::stringstream buffer;
    if (in) buffer << in.rdbuf();
    return buffer.str();
}

bool write_whole(const std::filesystem::path& file, const std::vector<TrustEntry>& entries, const std::vector<Hold>& holds,
                 std::string& error) {
    for (const TrustEntry& e : entries) {
        if (!is_utc(e.approved)) {
            error = "approved of '" + e.id + "' is not a UTC date-time";
            return false;
        }
    }
    for (const Hold& h : holds) {
        if (!is_utc(h.since) || !(h.overruled.empty() || is_utc(h.overruled))) {
            error = "the hold of '" + h.id + "' has a date that is not a UTC date-time";
            return false;
        }
    }
    const std::string text = trust_text(entries, holds);
    // What is written must read back as the same entries and holds.
    const TrustFile back = parse_trust_text(text);
    if (!back.error.empty() || back.entries.size() != entries.size() || back.holds.size() != holds.size()) {
        error = "the new trust.toml would not read back (" + back.error + ")";
        return false;
    }
    // First the list's approvals: without them an approval only shows as the player's.
    std::string by_list;
    for (const TrustEntry& e : entries) {
        if (e.by == "list") by_list += list_approved_line(e);
    }
    if (by_list != read_list_approved(file) && !write_file_atomic(list_approved_file(file), by_list, error)) return false;
    return write_file_atomic(file, text, error);
}

}  // namespace

std::filesystem::path list_approved_file(const std::filesystem::path& trust_file) {
    return trust_file.parent_path() / "data" / "anvil" / "list-approved.txt";
}

const TrustEntry* TrustFile::find(std::string_view id) const {
    for (const TrustEntry& e : entries) {
        if (e.id == id) return &e;
    }
    return nullptr;
}

const Hold* TrustFile::hold(std::string_view hash) const {
    if (hash.empty()) return nullptr;
    for (const Hold& h : holds) {
        if (h.hash == hash) return &h;
    }
    return nullptr;
}

bool TrustFile::holds_id(std::string_view id) const {
    return std::any_of(holds.begin(), holds.end(), [&](const Hold& h) { return h.id == id; });
}

TrustFile parse_trust_text(std::string_view text) {
    TrustFile file;
    file.found = true;
    toml::table table;
    try {
        table = toml::parse(text);
    } catch (const toml::parse_error& e) {
        file.error = std::string(e.description());
        file.line = line_of(e.source());
        return file;
    }
    try {
        // `format` first: a file of a later format is not damage, and its
        // other keys may be ones this Anvil does not know.
        if (const toml::node* format = table.get("format")) {
            const auto value = format->value_exact<int64_t>();
            if (!value || *value < 1) throw Fail{"format must be a positive whole number", line_of(format->source())};
            if (*value > kTrustFormat) {
                throw Fail{"format " + std::to_string(*value) + " is newer than this Anvil reads (" +
                               std::to_string(kTrustFormat) + "): update Anvil",
                           line_of(format->source())};
            }
        }
        for (const auto& [key, node] : table) {
            if (key.str() != "plugin" && key.str() != "held" && key.str() != "format") {
                throw Fail{"unknown key '" + std::string(key.str()) + "'", line_of(node.source())};
            }
        }
        if (const toml::node* node = table.get("plugin")) {
            const toml::array* list = node->as_array();
            if (list == nullptr || !list->is_array_of_tables()) {
                throw Fail{"plugin must be an array of [[plugin]] tables", line_of(node->source())};
            }
            std::set<std::string> seen;
            for (const toml::node& item : *list) {
                const toml::table& t = *item.as_table();
                const uint32_t line = line_of(t.source());
                for (const auto& [key, value] : t) {
                    if (!kKeys.contains(key.str())) {
                        throw Fail{"unknown key '" + std::string(key.str()) + "'", line_of(value.source())};
                    }
                }
                TrustEntry e;
                e.line = line;
                e.id = text_of(t, "id", line);
                if (!is_valid_plugin_id(e.id)) throw Fail{"id '" + e.id + "' is not a plugin id", line};
                if (!seen.insert(e.id).second) throw Fail{"plugin '" + e.id + "' is approved twice", line};
                e.version = text_of(t, "version", line);
                e.mod = text_of(t, "mod", line);
                e.mod_name = text_of(t, "mod_name", line);
                e.workshop_id = text_of(t, "workshop_id", line);
                e.hash = text_of(t, "hash", line);
                if (!is_hash(e.hash)) throw Fail{"hash of '" + e.id + "' is not 64 lower-case hex digits", line};
                const toml::node* approved = t.get("approved");
                if (approved == nullptr) throw Fail{"missing key 'approved'", line};
                if (const auto dt = approved->value<toml::date_time>()) {
                    if (!dt->offset || dt->offset->minutes != 0) {
                        throw Fail{"approved must be in UTC (ending in Z)", line_of(approved->source())};
                    }
                    e.approved = date_text(*dt);
                } else {
                    throw Fail{"approved must be a date-time", line_of(approved->source())};
                }
                // by: as a build before 1.29.0 wrote it; only "list" (ADR 0016 point 20).
                if (const toml::node* by = t.get("by")) {
                    if (!by->is_string() || by->value<std::string>() != "list") {
                        throw Fail{"by must be \"list\" (or left out when the player approved)", line_of(by->source())};
                    }
                    e.by = "list";
                }
                file.entries.push_back(std::move(e));
            }
        }
        if (const toml::node* node = table.get("held")) file.holds = read_holds(*node);
    } catch (const Fail& f) {
        file.entries.clear();
        file.holds.clear();
        file.error = f.message;
        file.line = f.line;
    }
    return file;
}

TrustFile read_trust(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return {};
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        TrustFile result;
        result.found = true;
        result.error = "cannot read " + narrow(file.wstring());
        return result;
    }
    std::stringstream buffer;
    buffer << in.rdbuf();
    std::string text = buffer.str();
    if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
    TrustFile result = parse_trust_text(text);
    if (result.entries.empty()) return result;
    const std::string by_list = "\n" + read_list_approved(file);
    for (TrustEntry& e : result.entries) {
        if (by_list.find("\n" + list_approved_line(e)) != std::string::npos) e.by = "list";
    }
    return result;
}

std::string trust_text(std::vector<TrustEntry> entries, std::vector<Hold> holds) {
    std::sort(entries.begin(), entries.end(), [](const TrustEntry& a, const TrustEntry& b) { return a.id < b.id; });
    std::sort(holds.begin(), holds.end(),
              [](const Hold& a, const Hold& b) { return a.id != b.id ? a.id < b.id : a.hash < b.hash; });
    std::string out =
        "# Plugins from mods that the player or the team's list approved (design §14).\n"
        "# Anvil writes this file when a plugin is approved or revoked in\n"
        "# the overlay or AnvilManager.exe.\n"
        "# A plugin loads only while its folder hash matches, and only from its\n"
        "# approved copy in anvil/data/anvil/approved/<id>/<hash>/.\n";
    for (const TrustEntry& e : entries) {
        out += "\n[[plugin]]\n";
        out += "id = " + toml_string(e.id) + "\n";
        out += "version = " + toml_string(e.version) + "\n";
        out += "mod = " + toml_string(e.mod) + "\n";
        out += "mod_name = " + toml_string(e.mod_name) + "\n";
        out += "workshop_id = " + toml_string(e.workshop_id) + "\n";
        out += "hash = " + toml_string(e.hash) + "\n";
        out += "approved = " + (e.approved.empty() ? toml_string("") : e.approved) + "\n";
    }
    if (!holds.empty()) {
        out += "\n# [[held]]: a plugin version the team's list marks as harmful (ADR 0016 A2).\n"
               "# It does not load unless the player chose Load it anyway in AnvilManager.exe (overruled).\n";
    }
    for (const Hold& h : holds) {
        out += "\n[[held]]\n";
        out += "id = " + toml_string(h.id) + "\n";
        out += "hash = " + toml_string(h.hash) + "\n";
        out += "since = " + h.since + "\n";
        out += "why = " + toml_string(h.why) + "\n";
        if (!h.overruled.empty()) out += "overruled = " + h.overruled + "\n";
    }
    return out;
}

bool write_trust(const std::filesystem::path& file, const std::vector<TrustEntry>& entries, std::string& error) {
    const TrustFile current = read_trust(file);
    if (refuse_unparsed(file, current, error)) return false;
    return write_whole(file, entries, current.holds, error);
}

bool write_holds(const std::filesystem::path& file, const std::vector<Hold>& holds, std::string& error) {
    const TrustFile current = read_trust(file);
    if (refuse_unparsed(file, current, error)) return false;
    return write_whole(file, current.entries, holds, error);
}

std::string utc_now() {
    SYSTEMTIME t{};
    GetSystemTime(&t);
    char text[40];
    std::snprintf(text, sizeof(text), "%04u-%02u-%02uT%02u:%02u:%02uZ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                  t.wSecond);
    return text;
}

}  // namespace anvil
