#pragma once

#include <anvil/anvil_plugin.h>

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil {

// The record of moved retired settings, anvil/data/anvil/retired-moved.toml,
// which the releases before 1.29 wrote: values whose move into anvil.toml
// (ADR 0013, point 4) was written while the player's file could not be
// (read-only, or held open by another program), so they are still in it.
// Since 1.29 a retired value is read where it is, as the player's own switch
// of its module (ADR 0023, point 11), and no start adds to the record. A value
// it holds with the same text is not applied again: anvil.toml has its move
// already, and the player may have switched the module since. A plugin's
// entries go once its file no longer holds them.
struct MovedRetired {
    std::string name;
    std::string value;  // as the player's file wrote it (RetiredMove::Item::value)

    bool operator==(const MovedRetired&) const = default;
};
using MovedRetiredRecord = std::map<std::string, std::vector<MovedRetired>>;  // by plugin id

std::filesystem::path moved_retired_file(const std::filesystem::path& anvil_dir);
// Empty when the file is missing, does not parse or is another format: the
// values then apply again, as without a record.
MovedRetiredRecord read_moved_retired(const std::filesystem::path& file);
std::optional<MovedRetiredRecord> parse_moved_retired(std::string_view text);
// "" when no plugin has an entry.
std::string moved_retired_text(const MovedRetiredRecord& record);
// Through a temporary file; an empty record removes the file.
bool write_moved_retired(const std::filesystem::path& file, const MovedRetiredRecord& record, std::string& error);

// A line for the log in a plugin's name (StartPlan::notes: what a benchmark
// start read in memory and left in the files).
struct RetiredMoveNote {
    AnvilLogLevel level = ANVIL_LOG_INFO;
    std::string message;
};

}  // namespace anvil
