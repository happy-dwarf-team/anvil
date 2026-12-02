#include "list_declined.hpp"

#include "files.hpp"
#include "log.hpp"
#include "manifest.hpp"
#include "mod_plugins.hpp"
#include "settings.hpp"

#include <toml++/toml.hpp>

#include <algorithm>
#include <fstream>
#include <set>
#include <sstream>

namespace anvil {

namespace {

struct Fail {
    std::string message;
};

std::string text_of(const toml::table& t, const char* key) {
    const toml::node* node = t.get(key);
    if (node == nullptr) throw Fail{std::string("missing key '") + key + "'"};
    if (!node->is_string()) throw Fail{std::string(key) + " must be a string"};
    return *node->value<std::string>();
}

bool write_entries(const std::filesystem::path& anvil_dir, const std::vector<ListDeclined>& entries,
                   std::string& error) {
    const std::string text = list_declined_text(entries);
    const ListDeclinedFile back = parse_list_declined(text);
    if (!back.error.empty() || back.entries.size() != entries.size()) {
        error = "the new list-declined.toml would not read back (" + back.error + ")";
        return false;
    }
    return write_file_atomic(list_declined_path(anvil_dir), text, error);
}

}  // namespace

bool ListDeclinedFile::holds(std::string_view id, std::string_view mod) const {
    return std::any_of(entries.begin(), entries.end(), [&](const ListDeclined& e) { return e.id == id && e.mod == mod; });
}

std::filesystem::path list_declined_path(const std::filesystem::path& anvil_dir) {
    return anvil_dir / "data" / "anvil" / "list-declined.toml";
}

ListDeclinedFile parse_list_declined(std::string_view text) {
    ListDeclinedFile file;
    file.found = true;
    toml::table table;
    try {
        table = toml::parse(text);
    } catch (const toml::parse_error& e) {
        file.error = std::string(e.description()) + " (line " + std::to_string(e.source().begin.line) + ")";
        return file;
    }
    try {
        for (const auto& [key, node] : table) {
            if (key.str() != "plugin") throw Fail{"unknown key '" + std::string(key.str()) + "'"};
        }
        if (const toml::node* node = table.get("plugin")) {
            const toml::array* list = node->as_array();
            if (list == nullptr || !list->is_array_of_tables()) throw Fail{"plugin must be an array of [[plugin]] tables"};
            for (const toml::node& item : *list) {
                const toml::table& t = *item.as_table();
                for (const auto& [key, value] : t) {
                    if (key.str() != "id" && key.str() != "mod") throw Fail{"unknown key '" + std::string(key.str()) + "'"};
                }
                ListDeclined e;
                e.id = text_of(t, "id");
                if (!is_valid_plugin_id(e.id)) throw Fail{"id '" + e.id + "' is not a plugin id"};
                e.mod = text_of(t, "mod");
                if (!file.holds(e.id, e.mod)) file.entries.push_back(std::move(e));
            }
        }
    } catch (const Fail& f) {
        file.entries.clear();
        file.error = f.message;
    }
    return file;
}

ListDeclinedFile read_list_declined(const std::filesystem::path& anvil_dir) {
    const std::filesystem::path file = list_declined_path(anvil_dir);
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return {};
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        ListDeclinedFile result;
        result.found = true;
        result.error = "cannot read " + narrow(file.wstring());
        return result;
    }
    std::stringstream buffer;
    buffer << in.rdbuf();
    std::string text = buffer.str();
    if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
    return parse_list_declined(text);
}

std::string list_declined_text(std::vector<ListDeclined> entries) {
    std::sort(entries.begin(), entries.end(), [](const ListDeclined& a, const ListDeclined& b) {
        return a.id != b.id ? a.id < b.id : a.mod < b.mod;
    });
    std::string out =
        "# Plugins from mods the player revoked (design §14.2): the team's list does not\n"
        "# approve one from that mod again until the player approves it by hand.\n"
        "# Anvil writes this file in the overlay or AnvilManager.exe.\n";
    for (const ListDeclined& e : entries) {
        out += "\n[[plugin]]\n";
        out += "id = " + toml_string(e.id) + "\n";
        out += "mod = " + toml_string(e.mod) + "\n";
    }
    return out;
}

bool add_list_declined(const std::filesystem::path& anvil_dir, std::string_view id, std::string_view mod,
                       std::string& error) {
    if (!is_valid_plugin_id(id)) {
        error = "'" + std::string(id) + "' is not a plugin id";
        return false;
    }
    ListDeclinedFile file = read_list_declined(anvil_dir);
    if (!file.error.empty()) {
        error = "anvil/data/anvil/list-declined.toml does not parse (" + file.error + "); fix or remove it first";
        return false;
    }
    if (file.holds(id, mod)) return true;
    file.entries.push_back({std::string(id), std::string(mod)});
    return write_entries(anvil_dir, file.entries, error);
}

bool remove_list_declined(const std::filesystem::path& anvil_dir, std::string_view id, std::string_view mod,
                          std::string& error) {
    ListDeclinedFile file = read_list_declined(anvil_dir);
    if (!file.error.empty() || !file.holds(id, mod)) return true;
    std::erase_if(file.entries, [&](const ListDeclined& e) { return e.id == id && e.mod == mod; });
    return write_entries(anvil_dir, file.entries, error);
}

const char* skip_name(ListSkip skip) {
    switch (skip) {
    case ListSkip::None: return "none";
    case ListSkip::NotEligible: return "not-eligible";
    case ListSkip::BoundElsewhere: return "bound-elsewhere";
    case ListSkip::Approved: return "approved";
    case ListSkip::Declined: return "declined";
    case ListSkip::Blocked: return "blocked";
    case ListSkip::NotListed: return "not-listed";
    case ListSkip::Withdrawn: return "withdrawn";
    }
    return "?";
}

ListSkip list_eligible(const ModPlugin& plugin, const std::optional<Binding>& binding, const ListDeclinedFile& declined) {
    // The player decides shadowed plugins and conflicts; an invalid one
    // cannot be approved at all.
    if (plugin.state == ModPluginState::Shadowed || plugin.state == ModPluginState::Conflict ||
        plugin.state == ModPluginState::Invalid || !plugin.problem.empty() || !plugin.manifest || plugin.hash.empty()) {
        return ListSkip::NotEligible;
    }
    if (binding) {
        if (binding->mod != plugin.mod.descriptor) return ListSkip::BoundElsewhere;  // never rebinds
        if (binding->hash == plugin.hash) return ListSkip::Approved;
    }
    if (declined.holds(plugin.id, plugin.mod.descriptor)) return ListSkip::Declined;
    return ListSkip::None;
}

}  // namespace anvil
