#pragma once

#include "benchmark.hpp"
#include "crash_history.hpp"
#include "discovery.hpp"
#include "manifest.hpp"
#include "mod_plugins.hpp"
#include "player_state.hpp"
#include "plugin_inventory.hpp"
#include "profiles.hpp"
#include "resolver.hpp"
#include "retired_move.hpp"
#include "safe_mode.hpp"
#include "trust.hpp"

#include "i18n/message.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace anvil {

// What the player chose for a start, as saved: anvil.toml, the approvals in
// trust.toml, and the player's file of each plugin that declares settings or
// modules (ADR 0023): the player's own values and switches.
struct PlayerChoices {
    AnvilSettings anvil_toml;
    TrustFile trust;
    // anvil/data/<id>/settings.toml by plugin id, as it is on disk.
    std::map<std::string, PlayerFileText> settings_files;
    // anvil/data/anvil/retired-moved.toml of the releases before ADR 0023:
    // retired values anvil.toml has already, still in a player's file that
    // could not be written. Read one last time, for the migration (point 12).
    MovedRetiredRecord moved_retired;
    // ADR 0016 A2: the folder hash of each local plugin whose id a hold in
    // trust.toml names, by folder; a start without holds hashes nothing.
    std::map<std::filesystem::path, std::string> held_local_hashes;
    // The plugins anvil/data/anvil/last-start.toml has in [profiles] when the
    // last start was an Anvil before 1.29: each had its selector at that
    // start, so what 1.28 held for it as a custom set that was not in use is
    // set aside (point 12). The values and list entries of any other plugin
    // with a selector were in effect and stay the player's own (the
    // amendment of ADR 0023). Empty without such a record.
    std::set<std::string> earlier_selectors;
};

// Reads the player's choices for the plugins of `inventory`. The loader,
// which read anvil.toml before anything else, passes it in.
PlayerChoices read_player_choices(const PluginInventory& inventory);
PlayerChoices read_player_choices(const PluginInventory& inventory, AnvilSettings anvil_toml);

// The player's choices for the plugin `id` as `choices` hold them (its file,
// the pins of anvil.toml, what releases before ADR 0023 recorded), read with
// `schema` and `manifest` and with Automatic resolved for `mods`. plan_start
// reads every plugin through it; the Manager's Plugins page calls it for an
// entry it draws with its own copy of the schema (a plugin in a mod whose
// update waits).
PlayerState player_state_of(const SettingsFile& schema, const Manifest& manifest, std::string_view id,
                            const PlayerChoices& choices, const std::vector<PlaysetMod>& mods);

// An Anvil of this version reads a player's file in format 2 (ADR 0023): 1.29
// and later, and this build's own version (a build between two releases
// carries the version of the last one). An earlier one does not apply what
// such a file holds (point 15), so the Manager changes a plugin's choices only
// where this is true (point 17).
bool reads_player_layers(const Version& anvil);
// An Anvil of this version reads approvals by the team's list (`by = "list"`)
// and holds (`[[held]]`) in trust.toml: from 1.29, as above. An earlier one
// refuses the whole file, so no plugin from a mod loads (ADR 0016); the
// Manager approves from the list and writes holds only where this is true.
bool reads_list_approvals(const Version& anvil);

// The conditions of a start that are not the player's choices.
struct StartConditions {
    bool anvil_disabled = false;  // ANVIL_DISABLE=1: nothing loads
    // Safe mode (design §10): only the standard plugins load. With
    // plugins_off instead, only the plugins a crash was in are left out. In
    // both, `crashes` are the reports of the failed starts that led to it
    // (StartRecord::crashes): a plugin one of them was in is left out.
    bool safe_mode = false;
    bool plugins_off = false;
    std::vector<CrashSummary> crashes;
    // A benchmark start (docs/spec/benchmark-v1.md §2): without:<id> leaves
    // the compared plugin out.
    std::optional<BenchmarkArm> benchmark;
    // The host the plugins are checked against: this Anvil.
    unsigned host_api = kManifestApi;
    std::optional<Version> host_version = Version::parse(ANVIL_VERSION);
    // ADR 0015: ANVIL_<ID>_<NAME> of a plugin's profile selector, by plugin
    // id (the loader reads the environment; other readers leave it empty).
    std::map<std::string, std::string> profiles;
};

// Why a plugin does not load at a start, as the player reads it (the
// Manager's and the overlay's list): the player's switch, a plugin it needs,
// an approval, or something else it cannot get past.
enum class NotLoading {
    None,              // it loads
    Off,               // the player's switch, all plugins off, or the benchmark arm
    NeedsPlugin,       // `missing` does not load; `through` is the path to it
    NotInstalled,      // `missing` is required and not here at all
    WaitsForApproval,  // from a mod, not approved
    CannotLoad,        // anything else; `why` says what
    Held,              // a hold in trust.toml names its folder hash (ADR 0016 A2); `hold` is it
};

// "off", "needs", "not-installed", "approval", "cannot-load", "held"; "" for None.
const char* not_loading_name(NotLoading why);

// One plugin of a start plan.
struct PlannedPlugin {
    std::string id;  // the folder's name when plugin.toml does not parse
    // The folder it loads from: anvil/plugins/<folder>, or for a mod's
    // plugin its approved copy (the mod's folder while it does not load).
    std::filesystem::path folder;
    int local = -1;  // its index in PluginInventory::local, or -1
    int mod = -1;    // its index in PluginInventory::mods and StartPlan::mods, or -1
    std::string mod_name;
    // plugin.toml with the dependency on anvil-game that affects_gameplay
    // implies (add_implied_dependencies) and `folder` as above; empty when
    // it does not parse.
    std::optional<Manifest> manifest;
    // The player's choices for it as the files hold them (ADR 0023), and what
    // they give at this start; nullopt without a plugin.toml that parses, and
    // while its settings.toml does not parse or fit (the choices wait).
    std::optional<PlayerState> choices;
    std::optional<EffectiveChoices> effective;
    // By [[modules]] entry: on or off at this start (`effective`'s).
    std::vector<bool> modules_on;
    // A plugin with a profile selector (ADR 0015): the profile chosen and
    // the one in effect, resolved against the mod set (`effective`'s).
    std::optional<ProfileResolution> profile;
    std::string approved_hash;  // a mod's plugin: the approved copy's hash
    bool makes_copy = false;    // the start makes its approved copy first (StartWrites::copies)

    // Why it does not load; None in the load order. `reason` is what the
    // plugin set's outcome carries on (disabled: the player's switch, all
    // plugins off or the arm); `not_loading`, `missing` and `through` are
    // how the player reads it in the list.
    NotLoading not_loading = NotLoading::None;
    LoadReason reason;
    std::string missing;               // NeedsPlugin, NotInstalled: a plugin id
    std::vector<std::string> through;  // plugin ids from this one to `missing`, both excluded
    // The hold that names the hash it loads from (ADR 0016 A2): it does not
    // load (Held), or it loads because the player overruled the hold (A4).
    std::optional<Hold> hold;

    bool loads() const { return not_loading == NotLoading::None; }
};

// An approved copy to make from the mod's folder before any plugin loads.
struct PlannedCopy {
    std::string id;
    int mod = -1;  // index in StartPlan::mods
    std::filesystem::path from;  // the folder in the mod
    std::filesystem::path to;    // anvil/data/anvil/approved/<id>/<hash>
    std::string hash;
};

// A plugin whose files do not hold its player's choices as the plan read them
// (ADR 0023, point 13): its file is in an earlier shape, entries of the module
// lists no longer count, or a retired value's opt-in is to reach anvil.toml.
struct PlannedPlayerFile {
    std::string plugin;
    std::filesystem::path player_file;  // anvil/data/<id>/settings.toml
    PlayerFileText read_as;             // the file as the plan read it
    Manifest manifest;
    SettingsFile schema;
    PlayerState state;  // what save_player_state writes
};

// What a start writes before any plugin loads, in this order.
struct StartWrites {
    // Approved copies trust.toml no longer names (revoked ids, older hashes,
    // unfinished copies); none while trust.toml does not parse.
    std::vector<std::filesystem::path> remove;
    std::vector<PlannedCopy> copies;
    // The players' files to write in format 2, with what leaves or reaches
    // anvil.toml (carry_out_player_files). None in a benchmark start, which
    // reads the earlier shape in memory.
    std::vector<PlannedPlayerFile> player_files;
    // Plugins whose entries leave retired-moved.toml (releases before ADR
    // 0023), as their files hold no retired value (not a write the player
    // sees); the plugins of `player_files` leave it once their file is written.
    std::vector<std::string> forget_moved;
    bool empty() const { return remove.empty() && copies.empty() && player_files.empty(); }
};

// Start plan (GLOSSARY, ADR 0014): what one start would do with the plugins
// of a game folder: which load, in what order and with which modules on, and
// which do not load and why. The loader carries it out; anvil check --game
// and the Manager show it for the next start.
struct StartPlan {
    bool enabled = true;     // false: anvil.toml's enabled = false or ANVIL_DISABLE=1; nothing loads
    bool safe_mode = false;
    std::vector<PlannedPlugin> load;     // the load order: early plugins first, then main
    std::vector<PlannedPlugin> skipped;  // as the log lists them: at discovery, then the resolver's
    // anvil.toml as it applies at this start: without the entries of the
    // module lists that no longer count (PlayerState::dropped_pins) and with
    // the opt-ins retired values grant (ADR 0023, points 8 and 11).
    AnvilSettings lists;
    // The playset's plugins, decided against trust.toml (design §14), by
    // PluginInventory::mods. A Shadowed one has no PlannedPlugin.
    std::vector<ModPlugin> mods;
    std::vector<std::string> warnings;  // trust.toml that does not parse
    // By plugin id, for the log in the plugin's name: what a benchmark start
    // read in memory and left in the files.
    std::vector<std::pair<std::string, RetiredMoveNote>> notes;
    StartWrites writes;

    // The plugin's entry, in the load order or skipped; nullptr for none.
    const PlannedPlugin* of_local(size_t index) const;
    const PlannedPlugin* of_mod(size_t index) const;
    // The first with this id: a loading one wins.
    const PlannedPlugin* find(std::string_view id) const;
};

// The plan of one start. A pure function: it reads nothing and writes
// nothing. The order of the checks is the loader's (design §10, §14): at
// discovery a plugin.toml that does not parse, a missing entry DLL and safe
// mode, for a mod's plugin its approval; then the resolver (anvil.toml's
// switch, the benchmark arm, the API and Anvil range, the plugin's check
// against the game, conflicts, dependencies, cycles).
StartPlan plan_start(const PluginInventory& inventory, const PlayerChoices& choices, const StartConditions& conditions);

// What carrying the plan's player files out left (ADR 0023, point 13).
struct PlayerFilesOutcome {
    // By plugin id: the state the files hold now, of every planned write that
    // was saved; one that was not keeps the plan's state, which still says
    // needs_write().
    std::map<std::string, PlayerState> states;
    // Lines for the log, in the plugin's name ("anvil" for the record of
    // moved retired settings and the backups): what each write did, and each
    // file that was left alone with the reason.
    struct Note {
        std::string plugin;
        AnvilLogLevel level = ANVIL_LOG_INFO;
        std::string message;
    };
    std::vector<Note> notes;
};
// Writes the plan's player files, one backup folder for all of them, then
// drops from retired-moved.toml the plugins whose files no longer hold the
// values it records (the file goes with its last entry, after a copy to the
// backup), and keeps the five newest backups.
PlayerFilesOutcome carry_out_player_files(const StartPlan& plan, const PlayerChoices& choices,
                                          const std::filesystem::path& anvil_dir);

// The check of the folder a planned plugin loads from (for a mod's plugin
// whose update waits, its approved copy's); nullptr when there is none.
const PluginCheck* check_of(const PluginInventory& inventory, const StartPlan& plan, const PlannedPlugin& plugin);

// The conditions of the next start as the start journal and anvil/crashes
// say them, without adding a start: what the Manager and anvil check --game
// say about the next start.
struct NextStart {
    StartRecord record;
    StartConditions conditions;  // safe_mode, plugins_off and crashes from `record`
};
NextStart read_next_start(const std::filesystem::path& anvil_dir);

}  // namespace anvil
