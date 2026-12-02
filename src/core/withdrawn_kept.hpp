#pragma once

#include <filesystem>
#include <set>
#include <string>
#include <string_view>

// anvil/data/anvil/withdrawn-kept.txt (design §14.2): the folder hashes of
// withdrawn versions the player chose to keep using (**Keep using it**), one
// per line in lower-case hex. A hash in it silences that version's notice at
// start; the Plugins page still marks it. A blocked hash is never added. Read
// and written only by the overlay and the Manager under ADR 0013's one-writer
// rule (the overlay, through anvil.control, while the game runs; the Manager
// otherwise); the loader and an older Anvil never read it.
namespace anvil {

std::filesystem::path withdrawn_kept_file(const std::filesystem::path& anvil_dir);  // anvil_dir: <game>/anvil

// The hashes of the file's text. A line that is not 64 hex digits is passed
// by: the file only silences notices, so a damaged line costs a reminder.
std::set<std::string, std::less<>> parse_withdrawn_kept(std::string_view text);
std::string format_withdrawn_kept(const std::set<std::string, std::less<>>& hashes);
// The file's hashes; none when it does not exist or cannot be read.
std::set<std::string, std::less<>> read_withdrawn_kept(const std::filesystem::path& anvil_dir);

// Adds `hash` (64 hex digits, any case) to the file, atomically. Only the
// writer of the moment calls it (anvil.control in the game, the Manager
// otherwise). False with `error`.
bool add_withdrawn_kept(const std::filesystem::path& anvil_dir, std::string_view hash, std::string& error);

}  // namespace anvil
