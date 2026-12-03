// Carrying a player's choices for one plugin out to the files (ADR 0023,
// points 8, 11 and 13): the plugin's file in format 2, the entries that
// leave anvil.toml, the opt-in a retired value grants, and the copy of a
// file in an earlier shape before it is replaced.
#pragma once

#include "anvil_toml_edit.hpp"
#include "player_state.hpp"

#include <anvil/anvil_plugin.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace anvil {

// One folder of anvil/data/anvil/backup: the files a migration replaced, as
// they were (<id>/settings.toml, anvil.toml, retired-moved.toml). A start
// uses one folder for all its plugins.
struct PlayerBackup {
    std::filesystem::path anvil_dir;
    std::string time;  // UTC, "2026-12-03T181500Z": the folder's name

    std::filesystem::path dir() const;  // anvil/data/anvil/backup/<time>
    std::string shown() const;          // "data/anvil/backup/<time>", as the log names it
};
// A folder named after now. Nothing is created until a file is copied.
PlayerBackup new_player_backup(const std::filesystem::path& anvil_dir);
// Copies `file` to dir()/`relative`. A missing file is no copy and no error,
// and a copy that is already there stays: the first of a start is the older
// file. False with `error` when the copy cannot be made.
bool backup_file(const PlayerBackup& backup, const std::filesystem::path& file, const std::filesystem::path& relative,
                 std::string& error);
// Keeps the `keep` newest folders of anvil/data/anvil/backup and removes the
// rest; only folders named as new_player_backup names them.
void prune_player_backups(const std::filesystem::path& anvil_dir, size_t keep = 5);

struct PlayerSaveTarget {
    std::filesystem::path player_file;  // anvil/data/<id>/settings.toml
    std::filesystem::path anvil_toml;   // anvil/anvil.toml
    // Where a file in an earlier shape is copied before it is replaced;
    // nullptr: a folder of its own, named after the time of the save.
    const PlayerBackup* backup = nullptr;
    // The file's text when the state was read (nullopt: there was none). A
    // file that is no longer that one is left as it is, with an error that
    // starts with kPlayerFileChanged. nullptr: not checked (the running
    // game, which holds the state).
    const std::optional<std::string>* read_as = nullptr;
    // Other changes of anvil.toml to make in the write that removes the
    // dropped pins: the opt-ins "Reset to defaults..." takes back.
    std::vector<ListEdit> also;
};

struct PlayerSave {
    // The plugin's file holds the state. False with `error`: nothing was
    // written, and the state is as it was.
    bool saved = false;
    // anvil.toml lost the entries that no longer count and got the edits of
    // `also`. False with `error` after a saved file: the file names the
    // entries in dropped-pins, so they do not count, and the next save or
    // start removes them.
    bool lists_clean = true;
    std::string error;
    // The file as it is now; nullopt: there is none. The next save's `read_as`.
    std::optional<std::string> text;
    // What anvil.toml got and lost.
    std::vector<ListEdit> list_edits;
    // Lines for the log, in the plugin's name: what a migration did, and a
    // step that is left for the next start.
    struct Note {
        AnvilLogLevel level = ANVIL_LOG_INFO;
        std::string message;
    };
    std::vector<Note> notes;
};

// Writes `state` out, in the order that leaves no state in between:
// 1. A file that exists and cannot be read, does not parse, is of a newer
//    format or changed since `read_as` is left as it is.
// 2. A file in an earlier shape (format 1, or with retired values) is copied
//    to the backup first, and anvil.toml with it when entries leave it.
//    Without the copy nothing is replaced.
// 3. The opt-ins retired values grant go into anvil.toml; without that write
//    nothing else is written, so the grant stays in the file.
// 4. The plugin's file is written, with dropped-pins naming what leaves
//    anvil.toml: this write commits the change.
// 5. Those entries leave anvil.toml, in one write with `also`.
// 6. dropped-pins is cleared in the plugin's file.
// Each file is written through a temporary file and one replace. On success
// `state` says what the files hold now: nothing to migrate, no grants, and
// no dropped pins once anvil.toml lost them.
PlayerSave save_player_state(const SettingsFile& schema, const Manifest& manifest, PlayerState& state,
                             const PlayerSaveTarget& target);

}  // namespace anvil
