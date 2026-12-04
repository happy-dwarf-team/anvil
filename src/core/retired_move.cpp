#include "retired_move.hpp"

#include "crash_history.hpp"
#include "manifest.hpp"
#include "settings.hpp"

#include <toml++/toml.hpp>

#include <algorithm>

namespace anvil {

namespace {

constexpr int64_t kMovedRetiredFormat = 1;

}  // namespace

std::filesystem::path moved_retired_file(const std::filesystem::path& anvil_dir) {
    return anvil_dir / "data" / "anvil" / "retired-moved.toml";
}

std::optional<MovedRetiredRecord> parse_moved_retired(std::string_view text) {
    toml::table t;
    try {
        t = toml::parse(text);
    } catch (const toml::parse_error&) {
        return std::nullopt;
    }
    if (t["format"].value<int64_t>() != kMovedRetiredFormat) return std::nullopt;
    MovedRetiredRecord record;
    if (const auto* moved = t["moved"].as_table()) {
        for (const auto& [plugin, node] : *moved) {
            const auto* values = node.as_table();
            if (values == nullptr) continue;
            std::vector<MovedRetired> entries;
            for (const auto& [name, value] : *values) {
                if (auto v = value.value<std::string>()) entries.push_back({std::string(name.str()), *v});
            }
            if (!entries.empty()) record[std::string(plugin.str())] = std::move(entries);
        }
    }
    return record;
}

MovedRetiredRecord read_moved_retired(const std::filesystem::path& file) {
    const std::optional<std::string> text = read_text_file(file, kMaxPluginTomlBytes);
    if (!text) return {};
    return parse_moved_retired(*text).value_or(MovedRetiredRecord{});
}

std::string moved_retired_text(const MovedRetiredRecord& record) {
    std::string body;
    for (const auto& [plugin, entries] : record) {
        if (entries.empty()) continue;
        body += "\n[moved." + toml_string(plugin) + "]\n";
        // By name, as a parse gives them back. The value as the player's file wrote it, kept
        // as text: compared as text.
        std::vector<MovedRetired> sorted = entries;
        std::sort(sorted.begin(), sorted.end(), [](const MovedRetired& x, const MovedRetired& y) { return x.name < y.name; });
        for (const MovedRetired& e : sorted) body += toml_string(e.name) + " = " + toml_string(e.value) + "\n";
    }
    if (body.empty()) return {};
    return "# Retired settings (ADR 0013, point 4) whose move into anvil.toml was written while the player's\n"
           "# data/<id>/settings.toml could not be: the next start only removes these values from it again, and\n"
           "# leaves the module's switch as anvil.toml has it. Anvil writes this file; do not edit it.\n"
           "format = " +
           std::to_string(kMovedRetiredFormat) + "\n" + body;
}

bool write_moved_retired(const std::filesystem::path& file, const MovedRetiredRecord& record, std::string& error) {
    return replace_text_file(file, moved_retired_text(record), error);
}

}  // namespace anvil
