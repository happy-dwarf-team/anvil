// The C++ side of anvil.control (src/control/anvil_control.h): copies of what
// the core reports, in std::string and std::vector.
#pragma once

#include "anvil_control.h"
#include "core/trusted_list.hpp"
#include "i18n/translate.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace overlay {

// A module of a plugin (ADR 0011), as anvil.control reports it (Anvil 1.22).
struct ModuleRow {
    std::string key, name, description;  // name and description in the player's language
    std::string state;                    // resolved plugins: "loaded", "disabled", ...; "" in a mod
    std::string group;                    // [[modules]] `group` in the player's language (1.23), "" for none
    bool gameplay = false;
    bool offers_ironman = false;
    bool offers_multiplayer = false;
    bool on_by_default = true;
    bool enabled = false;  // on at this start (resolved plugins)
    bool suspended = false;
};

struct PluginRow {
    std::string id, name, version, state, reason, issues;
    bool early = false;
    bool gameplay = false;
    bool suspended = false;
    bool disabled = false;       // by the player at this start
    bool disabled_next = false;  // listed in anvil.toml now
    uint32_t settings = 0;
    std::string mod;                 // a plugin from a mod: the mod's name
    bool awaiting_approval = false;  // skipped until the player approves it
    anvil::i18n::Message why;        // `reason` by code; empty from a core before 1.7
    std::vector<ModuleRow> modules;  // [[modules]], in plugin.toml order
    bool offers_ironman = false;     // plugin.toml offers the opt-in for the plugin's own handle (1.23)
    bool offers_multiplayer = false;
    std::string repository;          // plugin.toml `repository` (1.29); "" when unknown
    // plugin.toml's description, in the player's language, and its authors, ", " between them; "" when
    // plugin.toml is unknown or the core does not give them (appended later in 1.29).
    std::string description, authors;
    std::string folder;  // UTF-8; "" from a core before 1.29

    // The reason in the player's language.
    std::string reason_text() const { return why.empty() ? reason : anvil::i18n::text(why); }
};

// A plugin in a mod (design §14), as anvil.control reports it.
struct ModRow {
    uint32_t index = 0;  // for approve_mod_plugin / revoke_mod_plugin
    std::string id, name, version, authors, description, repository, issues;
    std::string mod, workshop_id, state, reason, hash, others;
    std::string approved_version, approved_hash, approved_date;
    bool gameplay = false;
    uint32_t symbols = 0;
    bool loaded = false;
    bool can_approve = false;
    bool can_revoke = false;
    bool approved_next = false;  // approved in this game; loads from the next start
    bool revoked_next = false;
    // Anvil 1.29 (ADR 0016): who made the approval at this start ("list",
    // "player" or ""), the list's approval in this game, whether the list may
    // approve its hash now (the caller checks the list), list-declined.toml.
    std::string approved_by;
    bool list_approved_next = false;
    bool list_may_approve = false;
    bool list_declined = false;
    std::vector<ModuleRow> modules;  // as its plugin.toml declares them
    anvil::i18n::Message why;    // `reason` by code; empty from a core before 1.7

    std::string reason_text() const { return why.empty() ? reason : anvil::i18n::text(why); }

    // Waits for the player: not approved yet, an update, or a conflict.
    bool waiting() const {
        return can_approve && !approved_next && (state == "pending" || state == "update-pending" || state == "conflict");
    }
};

// A switch or an opt-in of a plugin or module (ADR 0013, Anvil 1.23).
struct SwitchRow {
    bool this_start = false;
    bool next_start = false;
    bool can_set = false;
    std::string refusal;  // "needed", "not-offered" or ""
    // Anvil 1.29 (ADR 0023), a module's switch: where next_start comes from
    // (ANVIL_CONTROL_FROM_*) and the switch without the player's own; nullopt
    // from an older core.
    std::optional<uint32_t> from;
    bool underneath = false;
};

// A [[dependencies]] entry, then the implied anvil-game (Anvil 1.23).
struct Requirement {
    std::string id;
    std::string version;
    bool optional = false;
    bool implied = false;
};

// The next start's plan of a plugin (ADR 0014, Anvil 1.24): whether it
// loads with the files and choices saved now, and why not.
struct NextStartRow {
    bool loads = false;
    std::string why;      // "off", "needs", "not-installed", "approval", "cannot-load"; "" when it loads
    std::string reason;   // the English words
    anvil::i18n::Message why_message;  // `reason` by code
    std::string needs;    // "needs", "not-installed": the plugin id
    std::vector<std::string> through;
    // The hold in trust.toml on the copy it loads from (ADR 0016 A2, A4): "blocked" or
    // "withdrawn", UTC since and overruled; hold_why "" without one (or from a core before 1.29).
    std::string hold_why, hold_since, hold_overruled;

    std::string reason_text() const { return why_message.empty() ? reason : anvil::i18n::text(why_message); }
};

// A plugin's settings profile (ADR 0015, Anvil 1.28).
struct ProfileRow {
    std::string setting;    // the selector's name
    std::string resolved;   // this start's profile id, or "custom"
    std::string automatic;  // what Automatic gives for this start's mod set
    std::string mod_name, mod_version;  // the mod that chose it; "" for none
    bool has_custom_set = false;
    // Anvil 1.29 (ADR 0023): the profile is a layer under the player's own
    // choices. `layers` is false from an older core, which copies a profile
    // into the player's file instead, and the rest is then empty.
    bool layers = false;
    std::string base;           // the profile underneath as saved: "auto" or a profile's id
    std::string base_at_start;  // ... as this start read it
    std::string underneath;     // its id, Automatic resolved
    uint32_t own = 0;           // the player's own choices
    uint32_t differs = 0;       // those that differ from the profile underneath
};

struct CrashInfo {
    std::string name, level, summary, issues, report;
    std::vector<std::string> plugins;
    std::wstring path;
    bool before_game_ready = false;
    bool is_new = false;
    bool of_failed_starts = false;  // written by a failed start this start counted
};

class ControlClient {
public:
    // `self` is the overlay's handle, which every write passes (anvil.control
    // v2): the writes come only to the overlay Anvil ships.
    explicit ControlClient(const AnvilControlService* service = nullptr, AnvilPlugin* self = nullptr);
    const AnvilControlService* service() const { return service_; }
    explicit operator bool() const { return service_ != nullptr; }
    // The core gave this overlay its writes; without them every change
    // returns why.
    bool can_write() const { return writes_ != nullptr; }
    // The core's generation (anvil_control.h): while it stays, the reads
    // answer as they did. Empty from a core without it.
    std::optional<uint64_t> generation() const;

    AnvilControlStatus status() const;
    // The player's language ("en" from a core before 1.7).
    anvil::i18n::Language language() const;
    std::vector<PluginRow> plugins() const;
    std::vector<std::string> warnings() const;
    std::optional<CrashInfo> previous_crash() const;
    std::string log_tail(uint32_t max_lines) const;

    uint32_t setting_count(const std::string& plugin) const;
    // The label, description and group come in the player's language when
    // the plugin's translation has them (plugin_text), else as written.
    std::optional<AnvilControlSetting> setting_info(const std::string& plugin, AnvilSetting setting) const;
    // (name, label) of each option of an enum setting, the label translated likewise.
    std::vector<std::pair<std::string, std::string>> setting_options(const std::string& plugin,
                                                                     AnvilSetting setting) const;
    std::string setting_value(const std::string& plugin, AnvilSetting setting, uint32_t which) const;
    std::vector<std::string> setting_warnings(const std::string& plugin) const;

    // "" on success, otherwise why.
    std::string set(const std::string& plugin, AnvilSetting setting, const AnvilControlValue& value) const;
    std::string set_text(const std::string& plugin, AnvilSetting setting, const std::string& text) const;
    std::string reset(const std::string& plugin, AnvilSetting setting) const;
    std::string disable_next_start(const std::string& plugin) const;

    // A text of the plugin from its translations/ (design §5.4) in the
    // overlay's language (its `language` setting, else the player's), so
    // that it matches the overlay's own words (§15); from a core before 1.29
    // in the core's language, and `english` from one before 1.20 or without
    // a translation.
    const char* plugin_text(const std::string& plugin, const char* english) const;
    // The same for the plugin in a mod by its mod_plugin index.
    const char* mod_plugin_text(uint32_t index, const char* english) const;
    // Has the core read the plugins' texts in `language` now, on this thread,
    // rather than when a frame first asks for one.
    void read_texts(anvil::i18n::Language language) const;
    // Some text from anvil.control (a translation, a mod's or plugin's name, a
    // warning, a crash summary, a log line) holds Chinese, Japanese or Korean,
    // which Anvil's own font subsets do not cover: the overlay merges the
    // fonts of Windows. forget_cjk_text is for the tests.
    static bool cjk_text();
    static void forget_cjk_text();

    // Plugins in mods; none from a core without them. The description is
    // translated as plugin_text does.
    std::vector<ModRow> mod_plugins() const;
    std::string approve_mod_plugin(const ModRow& plugin) const;  // with the hash it shows
    std::string revoke_mod_plugin(const ModRow& plugin) const;

    // Anvil 1.23 (ADR 0013): switches and opt-ins, dependencies, the
    // modules, settings and dependencies of plugins that are off.
    bool has_switches() const;
    // `key` is a plugin id or "<plugin>.<module>"; `which` ANVIL_CONTROL_SWITCH_*.
    std::optional<SwitchRow> switch_state(const std::string& key, uint32_t which) const;
    std::string switch_set(const std::string& key, uint32_t which, bool on) const;  // "" on success, otherwise why
    std::vector<Requirement> requirements(const std::string& plugin) const;

    // Anvil 1.24 (ADR 0014): the next start's plan of a plugin, by id or by
    // its index among mod_plugins(); nullopt from an older core, without a
    // plan (Anvil is off), or for a plugin the next start does not see.
    bool has_next_start() const;
    std::optional<NextStartRow> next_start(const std::string& plugin) const;
    std::optional<NextStartRow> mod_plugin_next_start(uint32_t index) const;
    // Anvil 1.28 (ADR 0015): a plugin's settings profile; nullopt from an
    // older core or for a plugin without a selector.
    bool has_profiles() const;
    std::optional<ProfileRow> profile(const std::string& plugin) const;
    // Anvil 1.29 (ADR 0016): a local plugin's folder hash, read now (call it
    // off the game's threads; "" for none), and Keep using it, which records a
    // withdrawn version's hash in withdrawn-kept.txt ("" on success, otherwise why).
    bool has_list_calls() const;
    std::string plugin_hash(const std::string& plugin) const;
    std::string keep_withdrawn(const std::string& hash) const;
    // Anvil 1.29 (ADR 0016 points 17-23): the opt-in Approve from the team's
    // list. trusted_list() is false from an older core.
    bool has_opt_in_calls() const;
    bool trusted_list() const;
    std::string set_trusted_list(bool on) const;  // "" on success, otherwise why
    std::string approve_mod_plugin_by_list(const ModRow& plugin) const;
    // A revocation the player chose, not from a withdrawal warning: it records
    // list-declined.toml (revoke_mod_plugin from an older core).
    std::string revoke_mod_plugin_declined(const ModRow& plugin) const;
    // Anvil 1.29 (ADR 0021): records an accepted envelope's sequence of `file`
    // ("trusted.json") in catalog-seen.toml ("" on success, otherwise why).
    std::string record_catalog_seen(const std::string& file, int64_t sequence) const;
    // Anvil 1.29 (ADR 0016 A2, A5): trust.toml's holds from the marks of a copy
    // of the team's list that may hold ("" on success, otherwise why);
    // `changed` says whether the file changed.
    std::string update_holds(const std::vector<anvil::trusted::HashMark>& marks, bool& changed) const;

private:
    const AnvilControlService* service_;
    AnvilPlugin* self_;
    const AnvilControlWrites* writes_;
};

// "a, b" -> {"a", "b"}
std::vector<std::string> split_list(const std::string& text);

}  // namespace overlay
