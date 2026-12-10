#include "player_save.hpp"

#include "files.hpp"
#include "log.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>

namespace anvil {

namespace fs = std::filesystem;

namespace {

constexpr size_t kTimeLength = 18;  // 2026-12-03T181500Z

bool backup_name(const std::wstring& name) {
    if (name.size() != kTimeLength || name[4] != L'-' || name[7] != L'-' || name[10] != L'T' || name.back() != L'Z') return false;
    for (const size_t i : {0, 1, 2, 3, 5, 6, 8, 9, 11, 12, 13, 14, 15, 16}) {
        if (name[i] < L'0' || name[i] > L'9') return false;
    }
    return true;
}

std::string shown(const fs::path& path) { return narrow(path.generic_wstring()); }

std::string plural(size_t count, const char* one, const char* many) {
    return std::to_string(count) + " " + (count == 1 ? one : many);
}

// "Automatic 'default'" or "the profile 'mt3'": the profile under the layer.
std::string profile_words(const PlayerState& state) {
    if (state.base == kProfileAuto) return "Automatic '" + state.automatic.resolved + "'";
    return "the profile '" + state.base + "'";
}

// What a file in an earlier shape was read as, for the log.
std::string read_as_words(const PlayerState& state) {
    const size_t own = state.own_count();
    if (!state.has_selector) return plural(own, "own choice", "own choices");
    // A plugin whose selector is new had no Custom: its values and switches were simply in effect.
    if (own != 0 && state.selector_is_new) {
        return plural(own, "own choice", "own choices") + " on " + profile_words(state) +
               ", in effect as before (the plugin had no settings profile at the last start)";
    }
    if (own != 0) return "Custom was " + plural(own, "own choice", "own choices") + " on " + profile_words(state);
    if (state.set_aside && !state.set_aside->empty()) {
        return profile_words(state) + ", with " + plural(state.set_aside->count(), "choice", "choices") + " set aside for Custom";
    }
    return profile_words(state);
}

}  // namespace

fs::path PlayerBackup::dir() const { return anvil_dir / "data" / "anvil" / "backup" / widen(time); }

std::string PlayerBackup::shown() const { return "data/anvil/backup/" + time; }

PlayerBackup new_player_backup(const fs::path& anvil_dir) {
    SYSTEMTIME t{};
    GetSystemTime(&t);
    char text[40];
    std::snprintf(text, sizeof(text), "%04u-%02u-%02uT%02u%02u%02uZ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return {anvil_dir, text};
}

bool backup_file(const PlayerBackup& backup, const fs::path& file, const fs::path& relative, std::string& error) {
    std::error_code ec;
    const fs::file_status status = fs::status(file, ec);
    if (status.type() == fs::file_type::not_found) return true;
    const fs::path to = backup.dir() / relative;
    fs::create_directories(to.parent_path(), ec);
    if (ec) {
        error = "cannot create " + shown(to.parent_path()) + ": " + ec.message();
        return false;
    }
    fs::copy_file(file, to, fs::copy_options::skip_existing, ec);
    if (ec) {
        error = "cannot copy " + shown(file.filename()) + " to " + backup.shown() + ": " + ec.message();
        return false;
    }
    return true;
}

void prune_player_backups(const fs::path& anvil_dir, size_t keep) {
    std::error_code ec;
    std::vector<fs::path> folders;
    for (fs::directory_iterator it(anvil_dir / "data" / "anvil" / "backup", ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_directory(ec) && backup_name(it->path().filename().wstring())) folders.push_back(it->path());
    }
    // The names are times, so their order is the folders' age.
    std::sort(folders.begin(), folders.end(), [](const fs::path& a, const fs::path& b) { return a.filename() > b.filename(); });
    for (size_t i = keep; i < folders.size(); ++i) remove_tree(folders[i]);
}

PlayerSave save_player_state(const SettingsFile& schema, const Manifest& manifest, PlayerState& state,
                             const PlayerSaveTarget& target) {
    PlayerSave out;
    const std::string name = shown(target.player_file.filename());
    if (!state.usable) {
        out.error = unread_refusal(state, name, "it is not rewritten and the choices in it are kept");
        return out;
    }

    // 1. The file as it is now.
    const PlayerFileText on_disk = read_player_file_text(target.player_file);
    const std::optional<std::string>& now = on_disk.text;
    const bool had = now.has_value();
    if (on_disk.unreadable) {
        out.error = name + " cannot be read; not rewritten, so the choices in it are kept";
        return out;
    }
    if (target.read_as != nullptr && (had ? !*target.read_as || **target.read_as != *now : target.read_as->has_value())) {
        out.error = std::string(kPlayerFileChanged) + " (the game or another program saved it); not written, so its choices are kept";
        return out;
    }
    const PlayerFile disk = parse_player_file(schema, manifest, now);
    if (!disk.usable()) {
        out.error = name + ": " + (disk.warnings.empty() ? std::string("it cannot be used") : disk.warnings.front()) +
                    "; not rewritten, so the choices in it are kept";
        return out;
    }
    out.text = now;

    std::vector<ListEdit> grants;
    for (const RetiredGrant& g : state.grants) {
        const std::string key = manifest.id + "." + g.module;
        if (g.ironman) grants.push_back({"allow_ironman", key, true});
        if (g.multiplayer) grants.push_back({"allow_multiplayer", key, true});
    }
    std::vector<ListEdit> leaving;
    for (const std::string& id : state.dropped_pins) {
        leaving.push_back({"enabled_modules", manifest.id + "." + id, false});
        leaving.push_back({"disabled_modules", manifest.id + "." + id, false});
    }
    const size_t left = state.dropped_pins.size();

    // 2. A file in an earlier shape is copied before it is replaced.
    const bool earlier = had && (disk.format < kPlayerFileFormat || !disk.retired.empty());
    PlayerBackup own_backup;
    const PlayerBackup* backup = target.backup;
    if (earlier || state.migrates) {
        if (backup == nullptr) {
            own_backup = new_player_backup(target.anvil_toml.parent_path());
            backup = &own_backup;
        }
        std::string error;
        const bool copied = (!earlier || backup_file(*backup, target.player_file, fs::path(widen(manifest.id)) / "settings.toml", error)) &&
                            ((grants.empty() && leaving.empty()) || backup_file(*backup, target.anvil_toml, "anvil.toml", error));
        if (!copied) {
            out.error = "no backup, so " + name + " is left as it is: " + error;
            return out;
        }
    }

    // 3. The opt-ins retired values grant: anvil.toml has them before the file loses the values.
    if (!grants.empty()) {
        std::string error;
        if (!set_listed(target.anvil_toml, grants, error)) {
            out.error = "cannot write anvil.toml: " + error + "; " + name + " is left as it is, with the retired value that allows " +
                        manifest.id + "." + state.grants.front().module;
            return out;
        }
        out.list_edits = grants;
        for (const RetiredGrant& g : state.grants) {
            const std::string modes = g.ironman && g.multiplayer ? "ironman and multiplayer" : g.ironman ? "ironman" : "multiplayer";
            out.notes.push_back({ANVIL_LOG_INFO, "retired setting " + g.name + " = " + g.value + ": " + manifest.id + "." + g.module +
                                                     " is allowed in " + modes + " (anvil.toml)"});
        }
    }

    // 4. The plugin's file. It names in dropped-pins what leaves anvil.toml.
    const std::string text = player_file_text(schema, manifest, state);
    if (text != now.value_or(std::string())) {
        std::string error;
        if (!replace_text_file(target.player_file, text, error)) {
            out.error = "cannot write " + name + ": " + error;
            return out;
        }
    }
    out.saved = true;
    out.text = text.empty() ? std::optional<std::string>() : std::optional<std::string>(text);
    const bool was_earlier = earlier || state.migrates;
    state.grants.clear();
    state.migrates = false;
    state.on_disk = !text.empty();
    if (was_earlier && !text.empty()) {
        const std::string format = "format " + std::to_string(kPlayerFileFormat);
        std::string line = name + (!earlier                           ? " is written in " + format
                                   : disk.format < kPlayerFileFormat ? " is now " + format
                                                                     : " no longer holds retired values") +
                           ": " + read_as_words(state);
        if (left != 0) line += "; " + plural(left, "entry", "entries") + " left anvil.toml";
        if (backup != nullptr && (earlier || left != 0 || !grants.empty())) line += "; backup in " + backup->shown();
        out.notes.push_back({ANVIL_LOG_INFO, std::move(line)});
    }

    // 5. The entries leave anvil.toml, in one write with the caller's edits.
    std::vector<ListEdit> edits = leaving;
    edits.insert(edits.end(), target.also.begin(), target.also.end());
    if (!edits.empty()) {
        std::string error;
        if (!set_listed(target.anvil_toml, edits, error)) {
            out.lists_clean = false;
            out.error = "cannot write anvil.toml: " + error;
            if (left != 0) {
                out.notes.push_back({ANVIL_LOG_WARNING, out.error + "; " + plural(left, "entry", "entries") + " of " + manifest.id +
                                                            "'s modules stay in it and do not count (" + name +
                                                            " names them in dropped-pins); the next start removes them"});
            }
            return out;
        }
        out.list_edits.insert(out.list_edits.end(), edits.begin(), edits.end());
    }

    // 6. Nothing is left to remove.
    if (!state.dropped_pins.empty()) {
        state.dropped_pins.clear();
        const std::string settled = player_file_text(schema, manifest, state);
        std::string error;
        if (replace_text_file(target.player_file, settled, error)) {
            out.text = settled.empty() ? std::optional<std::string>() : std::optional<std::string>(settled);
            state.on_disk = !settled.empty();
        } else {
            out.notes.push_back({ANVIL_LOG_WARNING, "cannot write " + name + ": " + error +
                                                        "; it still names in dropped-pins the entries anvil.toml lost, which the next start clears"});
        }
    }
    return out;
}

}  // namespace anvil
