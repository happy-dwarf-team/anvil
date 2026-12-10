// "What's new" after an update (design §15): the player-facing lines of a
// release, which versions the player has already been told about, and what
// changed since. The overlay shows it once per version as a notice and in its
// panel; the Manager's update card and the updater of ADR 0026 read the same
// notes, so this is the one surface after any update. Pure functions on text:
// the callers read and write the files.
#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::ui {

// The limits of the pin's `notes` (ADR 0026, docs/spec/versioned-install-v1.md
// §5), which these lines feed: at most 20 lines of at most 300 characters.
inline constexpr std::size_t kMaxNotes = 20;
inline constexpr std::size_t kMaxNoteChars = 300;
// The releases a file keeps; older ones are left out.
inline constexpr std::size_t kMaxReleases = 30;

// One release's lines for players, in the player's language when the file has them.
struct ReleaseNotes {
    std::string version;
    std::vector<std::string> notes;
};

// whats-new.json, shipped in a plugin's folder (anvil-overlay's holds Anvil's own;
// any plugin may ship one), newest release first:
//
//   {"schema": 1, "releases": [
//     {"version": "1.30.0", "notes": ["One line for players."],
//      "translations": {"pl": ["Jedna linia dla graczy."]}}]}
//
// `language` (i18n::language_code: "pl", "zh-Hans") picks a release's
// translation when it has one, the English lines otherwise. A release without
// a SemVer version or without lines is left out, a line over the limit is cut
// at a character boundary and ends in "…", lines past the 20th are left out. A
// text that does not parse or is not schema 1 gives none, and `error` says why.
std::vector<ReleaseNotes> parse_whats_new(std::string_view text, std::string_view language, std::string& error);

// The lines of the releases after `from` up to and including `to`, newest
// first, at most kMaxNotes in all. `from` that is "" or not a version gives
// those of `to` alone.
std::vector<std::string> notes_between(const std::vector<ReleaseNotes>& releases, std::string_view from,
                                       std::string_view to);

// What the player has been told about: anvil/data/anvil-overlay/whats-new-seen.json,
//   {"schema": 1, "anvil": "1.30.0", "plugins": {"bellows": "3.0.0"}}
// written when the notice ends (closed, Esc, its time ran out) or at once when
// there is nothing to tell.
struct SeenVersions {
    std::string anvil;
    std::map<std::string, std::string, std::less<>> plugins;  // by id
    bool operator==(const SeenVersions&) const = default;
};
// nullopt when the text does not parse or is not schema 1.
std::optional<SeenVersions> parse_seen(std::string_view text);
std::string seen_text(const SeenVersions& seen);

// A plugin of this start that is not part of Anvil, with its own notes.
struct InstalledPlugin {
    std::string id, name, version;
    std::vector<ReleaseNotes> releases;
};

struct PluginChange {
    std::string id, name, from, to;
    std::vector<std::string> notes;  // notes_between(from, to) of its own file
};

// What changed since the player was last told.
struct WhatsNew {
    std::string anvil_from;  // "" when not known (the first start with this record)
    std::string anvil_to;    // "" when Anvil did not change
    std::vector<std::string> anvil_notes;
    std::vector<PluginChange> plugins;  // in the order of `installed`
    bool empty() const { return anvil_to.empty() && plugins.empty(); }
};

// Anvil changed when its version differs from the record's. Without a record
// (the first start of an overlay with it) Anvil changed from a version not
// known when `earlier_start` says Anvil ran in this folder before, and it is a
// new install, with nothing to tell, when not. A plugin changed when its
// version differs from the one recorded; a plugin the record does not have is
// new, not changed. Going back to an older version (a rollback) is never a
// change; a version that does not parse is.
WhatsNew whats_new(const std::optional<SeenVersions>& seen, bool earlier_start, std::string_view anvil_version,
                   const std::vector<ReleaseNotes>& anvil_releases, const std::vector<InstalledPlugin>& installed);

// The record once the player was told: the running versions, and the plugins
// of `before` that are not installed now, so a plugin put back later still
// shows what changed.
SeenVersions seen_now(const std::optional<SeenVersions>& before, std::string_view anvil_version,
                      const std::vector<InstalledPlugin>& installed);

// Whether anvil/data/anvil/start-journal.txt (design §10) shows a start
// before this one: more than one start in it.
bool journal_has_earlier_start(std::string_view journal_text);

// Whether Anvil ran in this folder before this start: the journal, or
// anvil/data/anvil/last-start.txt of the start before (`last_start_left`).
// An Anvil before 1.29 left only that file; this start writes it again once
// its plugins have loaded, so it counts only as it was when they did.
bool has_earlier_start(std::string_view journal_text, bool last_start_left);

}  // namespace anvil::ui
