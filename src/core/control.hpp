#pragma once

#include "control/anvil_control.h"
#include "crash_history.hpp"
#include "gameplay_policy.hpp"
#include "holds.hpp"
#include "list_declined.hpp"
#include "mod_plugins.hpp"
#include "plugin_inventory.hpp"
#include "plugin_settings.hpp"
#include "plugin_translation.hpp"
#include "resolver.hpp"
#include "settings.hpp"
#include "start_plan.hpp"

#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

struct AnvilPlugin;

namespace anvil {

class PluginRecord;
class PluginSet;
class ServiceBus;

// What anvil.control reports on. The runtime fills it once the plugins are
// resolved; the tests build their own.
struct ControlSources {
    std::filesystem::path anvil_dir;  // anvil/: anvil.toml, anvil.log, crashes/, data/anvil/
    const char* anvil_version = "";
    const char* game_build = nullptr;
    // The plugin set of this start; may be null. Its outcomes are reported
    // from loading_done on.
    const PluginSet* plugins = nullptr;
    const GameplayPolicy* policy = nullptr;  // may be null
    std::vector<std::string> disabled;       // disabled_plugins at this start
    // The other lists of anvil.toml as this start read them (StartPlan::lists,
    // ADR 0023): the opt-ins, and the module switches of plugins whose
    // choices were not read.
    std::vector<std::string> allow_ironman;
    std::vector<std::string> allow_multiplayer;
    std::vector<std::string> enabled_modules;
    std::vector<std::string> disabled_modules;
    // anvil/data/anvil/last-start.toml as this start wrote it; "" when none.
    std::string last_start;
    bool safe_mode = false;
    unsigned unfinished_starts = 0;
    // The newest crash report written before this start ("": none). Read at
    // start-up, before this process could write one.
    std::string previous_crash;
    // It was written by one of the failed starts this start counted.
    bool previous_crash_of_failed_starts = false;
    // The plugins in the playset's mods as the start decided them (design
    // §14); may be null. Does not change after start-up.
    const ModDiscovery* mods = nullptr;
    // The player's language for the overlay (i18n::language_code).
    std::string language = "en";
    // The plugins' translations into that language (design §5.4): by plugin
    // id, and for the plugins in mods by their index in mods->plugins. A
    // plugin without one is not listed.
    std::map<std::string, PluginTranslation, std::less<>> translations;
    std::map<uint32_t, PluginTranslation> mod_translations;
    // Where those come from, for another language (plugin_text_in): every
    // plugin of the set whose plugin.toml parses, and the plugins in mods
    // with one by their index. Filled whatever the player's language.
    std::vector<TranslationFolder> translation_folders;
    std::map<uint32_t, TranslationFolder> mod_translation_folders;
    // This start's plugin inventory (ADR 0014), which the next start's plan
    // is made from; may be null (then there is none).
    const PluginInventory* inventory = nullptr;
    // The overlay Anvil ships (shipped_overlay): the one caller writes()
    // gives the writes to. Null: no caller writes.
    const AnvilPlugin* overlay = nullptr;
};

// The overlay Anvil ships, as this start loaded it (design §15, "Who
// writes"): the resolved plugin anvil-overlay whose folder is
// `plugins_dir`/anvil-overlay (anvil/plugins), not a plugin from a mod. Its
// handle; null when there is none. An id alone does not make it.
const AnvilPlugin* shipped_overlay(const PluginSet& plugins, const std::filesystem::path& plugins_dir);

// The core's private service for anvil-overlay (src/control/anvil_control.h,
// design §15). One per process; service() is what the core registers as
// "anvil.control" v2. Every call may come from any thread.
class Control {
public:
    explicit Control(ControlSources sources);
    ~Control();
    Control(const Control&) = delete;
    Control& operator=(const Control&) = delete;

    // The table of function pointers. They reach this object through a
    // process-wide pointer that the constructor sets (and the destructor
    // clears), so only one Control exists at a time.
    const AnvilControlService* service() const;
    // The writes (AnvilControlWrites) for the shipped overlay's handle; null
    // for any other caller.
    const AnvilControlWrites* writes(const AnvilPlugin* caller) const;
    // `caller` is the shipped overlay (ControlSources::overlay). Any other
    // caller is refused, and anvil.log notes it once per handle.
    bool writer(const AnvilPlugin* caller) const;

    // Every plugin was processed: the plugins' outcomes are final from now on
    // and the service reports them.
    void loading_done();

    // Moves whenever a read may answer otherwise (anvil_control.h,
    // generation): the changes counted here plus the warnings the log keeps.
    uint64_t generation() const;
    // Something the reads report changed: a write, the end of loading, a
    // session (follow_sessions).
    void changed();
    // A session that starts or ends moves the generation, after the gameplay
    // policy acted on it: call it after the policy's own subscribe().
    void follow_sessions(ServiceBus& bus);

    void status(AnvilControlStatus& out) const;
    bool plugin(uint32_t index, AnvilControlPlugin& out) const;
    // plugin() of the plugin with this handle, with a module's key, flags and
    // state for a module's handle; false for any other pointer.
    bool plugin_of(const AnvilPlugin* plugin, AnvilControlPlugin& out) const;
    std::optional<std::string> warning(uint32_t index) const;
    PluginSettings* settings_of(std::string_view plugin_id) const;
    // The previous crash, loaded on the first call; that call also marks it
    // as shown in anvil/data/anvil/crash-shown.txt.
    const AnvilControlCrash* previous_crash();
    std::string log_tail(uint32_t max_lines) const;
    const char* language() const { return sources_.language.c_str(); }
    // `english` in the player's language from the plugin's translation, or
    // `english` itself. The result lives as long as this object.
    const char* plugin_text(std::string_view plugin_id, const char* english) const;
    const char* mod_plugin_text(uint32_t index, const char* english) const;
    // The same in the language `code` names (null: the player's), whose
    // translations are read on the first call that names it.
    const char* plugin_text_in(std::string_view plugin_id, const char* english, const char* code) const;
    const char* mod_plugin_text_in(uint32_t index, const char* english, const char* code) const;

    // The writes. `by` names the caller in the line each one gives anvil.log
    // ("(by anvil-overlay)"); the service checks the caller first (writer).
    AnvilResult disable_next_start(std::string_view plugin_id, std::string_view by, std::string& error);
    // The team's list (ADR 0016): a local plugin's folder hash, read now ("" for
    // none), and Keep using it (withdrawn-kept.txt).
    std::string plugin_hash(std::string_view plugin_id) const;
    AnvilResult keep_withdrawn(std::string_view hash, std::string_view by, std::string& error);
    // catalog-seen.toml (ADR 0021): the overlay's accepted envelope sequence.
    AnvilResult record_catalog_seen(std::string_view file, int64_t sequence, std::string_view by, std::string& error);
    // trust.toml's holds (ADR 0016 A2, A5) from the marks of a copy of the
    // team's list that may hold, which the overlay hands over: the approvals of
    // the enabled mods, and the local plugins whose id a mark or a hold names,
    // are what holds can name. `changed` says whether the file changed.
    AnvilResult update_holds(std::vector<trusted::HashMark> marks, std::string_view by, std::string& error, bool& changed);
    bool disabled_next_start(std::string_view plugin_id) const;

    // Plugins in mods (design §14). Approving or revoking changes trust.toml
    // for the next start; what this start loaded stays.
    uint32_t mod_plugin_count() const;
    bool mod_plugin(uint32_t index, AnvilControlModPlugin& out) const;
    // `by` List (the team's list, ADR 0016) needs the opt-in on and the
    // plugin's list_may_approve; trust.toml records `by = "list"`. The
    // player's approval removes the id and mod from list-declined.toml.
    AnvilResult approve_mod_plugin(uint32_t index, std::string_view hash, std::string_view by, std::string& error,
                                   ApprovedBy approver = ApprovedBy::Player);
    // `declined`: the player revoked a version that is not withdrawn, so the
    // list does not approve it from that mod again (list-declined.toml).
    AnvilResult revoke_mod_plugin(uint32_t index, std::string_view by, std::string& error, bool declined = false);

    // The opt-in Approve from the team's list (ADR 0016 point 23): anvil.toml's
    // `trusted_list`, read on the first call (never at the start), and set.
    bool trusted_list() const;
    AnvilResult set_trusted_list(bool on, std::string_view by, std::string& error);

    // Modules (ADR 0011): of a plugin of this start by id, with their state at
    // this start, and of a plugin in a mod by its index, as declared.
    uint32_t module_count(std::string_view plugin_id) const;
    bool module(std::string_view plugin_id, uint32_t index, AnvilControlModule& out) const;
    uint32_t mod_plugin_module_count(uint32_t index) const;
    bool mod_plugin_module(uint32_t index, uint32_t module, AnvilControlModule& out) const;

    // setting_info of a plugin whose plugin.toml is known, with the index of
    // its module.
    bool setting_info(std::string_view plugin_id, AnvilSetting setting, AnvilControlSetting& out) const;
    // A dependency of a plugin whose plugin.toml is known, by index.
    bool requirement(std::string_view plugin_id, uint32_t index, AnvilControlRequirement& out) const;
    // ADR 0013, point 14: a multiplayer session runs, and the setting counts
    // for the game, so the overlay may not change it.
    bool multiplayer_session() const;
    bool setting_locked(std::string_view plugin_id, AnvilSetting setting) const;

    // Switches and opt-ins for the next start (ADR 0013, point 7): `key` is a
    // plugin id of this start or "<plugin>.<module>" of a resolved plugin,
    // `which` an ANVIL_CONTROL_SWITCH_*.
    bool switch_state(std::string_view key, uint32_t which, AnvilControlSwitch& out) const;
    AnvilResult switch_set(std::string_view key, uint32_t which, bool on, std::string_view by, std::string& error);
    const std::string& last_start() const { return sources_.last_start; }
    // The next start's plan of a plugin (ADR 0014): from this start's
    // inventory and the choices saved now, made again after each change this
    // object writes.
    bool next_start(std::string_view plugin_id, AnvilControlNextStart& out) const;
    bool mod_plugin_next_start(uint32_t index, AnvilControlNextStart& out) const;
    // anvil-overlay and the plugins it needs, by id: the overlay does not
    // turn them off.
    bool needed_by_overlay(std::string_view plugin_id) const { return needed_.contains(plugin_id); }
    // Settings profiles (ADR 0015) and the player's own choices over them
    // (ADR 0023). profile_to_custom does nothing since 1.29: Custom is the
    // player's layer not being empty, not a copy of a profile.
    bool profile(std::string_view plugin_id, AnvilControlProfile& out) const;
    AnvilResult profile_to_custom(std::string_view plugin_id, std::string_view by, std::string& error);
    // One change of a plugin's choices (ADR 0023, points 9 and 10), which its
    // settings carry out and save: refused with WRONG_PHASE when a multiplayer
    // session runs and it would move a setting that counts. NOT_FOUND for an
    // unknown plugin. Must not be called with a lock of this object held: it
    // runs the plugin's callbacks.
    PluginSettings::Change edit_choices(std::string_view plugin_id, const PlayerEdit& edit);

private:
    struct CrashCache {
        CrashSummary summary;
        std::string plugins;
        std::string report;
        std::wstring path;
        AnvilControlCrash view{};
    };

    // A plugin of this start that Anvil loads, by id.
    const PluginRecord* loadable(std::string_view plugin_id) const;
    // A plugin of this start whose plugin.toml is known (PluginRecord::
    // declared), loaded or off (ADR 0013).
    const PluginRecord* declared(std::string_view plugin_id) const;

    // What a switch key names: a plugin of this start, and for a module key
    // the module of a plugin whose plugin.toml is known.
    struct Target {
        const PluginRecord* plugin = nullptr;
        const Module* module = nullptr;  // null: the plugin's own switch
        std::string key;
    };
    std::optional<Target> target(std::string_view key) const;
    // A module's switch of a plugin whose choices are held by its settings.
    AnvilResult module_switch_set(const Target& t, bool on, std::string_view by, std::string& error);
    // The lists of anvil.toml: as this start read them, and now.
    struct Lists {
        std::set<std::string, std::less<>> ironman, multiplayer, enabled_modules, disabled_modules;
    };
    bool state_of(const Target& t, uint32_t which, AnvilControlSwitch& out) const;  // mutex_ held
    // What a save did to anvil.toml, in next_ and disabled_next_; mutex_ held.
    void lists_changed(const std::vector<ListEdit>& edits);
    // The hash line of a handle (ADR 0013, design §13): "<key> <version>
    // <folder hash>" ('?' for a folder that could not be hashed) and the values
    // in effect of the owner's settings that count, names sorted.
    std::string hash_line(const PluginRecord& p, const std::string& key, const Module* module) const;

    ControlSources sources_;
    std::vector<std::string> versions_;  // by plugin index; "" for one whose plugin.toml is not known
    std::vector<std::string> authors_;   // likewise: plugin.toml's authors, ", " between them
    std::vector<std::string> folders_;   // by plugin index: its folder, UTF-8
    std::atomic<bool> loading_done_{false};
    std::atomic<uint64_t> changes_{0};  // generation(): what changed() counted
    mutable std::mutex mutex_;
    std::set<std::string, std::less<>> disabled_next_;  // under mutex_
    Lists start_;                                       // fixed
    Lists next_;                                        // under mutex_
    std::set<std::string, std::less<>> needed_;         // fixed
    bool crash_loaded_ = false;                         // under mutex_
    std::unique_ptr<CrashCache> crash_;                 // under mutex_, then fixed

    // The strings of each mod plugin's view, made once.
    struct ModView {
        std::string name, version, authors, description, repository, issues, others;
        std::string approved_version, approved_hash, approved_date;
        std::string approved_by;  // "list", "player"; "" without an approval at this start
        std::string reason_message;
        uint32_t symbols = 0;
        std::vector<std::string> module_keys;  // "<plugin>.<module>", in plugin.toml order
    };
    // Which mod and hash trust.toml binds an id to now ("" mod: none).
    struct Binding {
        std::string mod;
        std::string hash;
        bool by_list = false;  // trust.toml's `by = "list"`
    };
    std::vector<ModView> mod_views_;
    std::map<std::string, Binding, std::less<>> bindings_;  // under mutex_
    std::string running_hash(const std::string& id) const;  // the approved copy this start loaded for the id
    // list-declined.toml, read on first use (never at the start); mutex_ held.
    const ListDeclinedFile& declined_locked() const;
    mutable std::optional<ListDeclinedFile> declined_;  // under mutex_
    mutable std::optional<bool> trusted_list_;          // under mutex_: anvil.toml's, read on first use
    mutable std::set<const AnvilPlugin*> refused_;      // under mutex_: callers writer() refused and logged

    // The next start's plan, made on first use; mutex_ held. Each write
    // (a switch, disable_next_start, an approval) drops it.
    const StartPlan* next_plan() const;
    void fill_next(const PlannedPlugin& p, AnvilControlNextStart& out) const;  // mutex_ held
    const char* intern(std::string text) const;                                 // mutex_ held
    mutable std::unique_ptr<StartPlan> next_plan_;                              // under mutex_
    mutable std::set<std::string, std::less<>> strings_;                        // under mutex_, never shrinks

    // The plugins' translations into a language other than the player's, read
    // on the first plugin_text_in that names it and kept for the process: an
    // entry never changes once made, so its words outlive the lock.
    struct OtherLanguage {
        std::map<std::string, PluginTranslation, std::less<>> translations;
        std::map<uint32_t, PluginTranslation> mod_translations;
    };
    // null for "en" and a code no translation file may have.
    const OtherLanguage* other_language(std::string_view code) const;
    mutable std::mutex other_mutex_;  // not mutex_: the first read of a language reads files
    mutable std::map<std::string, OtherLanguage, std::less<>> other_languages_;  // under other_mutex_
};

// One plugin's translation into `code` as the core reads it (design §5.4):
// a file that does not parse is left out with a warning in anvil.log.
std::optional<PluginTranslation> read_plugin_translation(const TranslationFolder& plugin, std::string_view code);

// The value as text, as parse_setting_text reads it back: true/false, a
// decimal int, a number, an option's name, the string, a key name.
std::string setting_text(const Setting& setting, const SettingValue& value);

// The hash of design §13 over lines ("id version ..." lines in byte order),
// shown as "XXXX-XXXX-XXXX-XXXX" (the start of a SHA-256); "" for none.
std::string plugin_set_hash(std::vector<std::string> ids_and_versions);

// The multiplayer code (design §13): plugin_set_hash of the lines of what
// changes the game and acts ("<plugin>[.<module>] <version> <folder hash>"
// with the values of its settings that count) and the line "anvil <version>";
// "" when nothing acts.
std::string multiplayer_code(std::string_view anvil_version, std::vector<std::string> lines);

}  // namespace anvil
