#pragma once

#include "anvil_toml_edit.hpp"
#include "player_state.hpp"
#include "profiles.hpp"
#include "settings.hpp"

#include <anvil/anvil_plugin.h>

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil {

// ANVIL_<ID>_<NAME> variables that more than one setting maps to, as '-' and
// '_' read the same (`foo-bar`'s `baz` and `foo`'s `bar_baz`, K5 in #545), each
// with those settings ("foo-bar.baz and foo.bar_baz"). Such a variable sets
// none of them.
using SharedVariables = std::map<std::string, std::string>;
struct PluginSchema {
    std::string_view plugin_id;
    const SettingsFile* schema = nullptr;
};
SharedVariables shared_environment_names(const std::vector<PluginSchema>& plugins);

// What a plugin's settings start from (ADR 0023): the player's choices as the
// start plan read them, and where a change of them is saved.
struct PluginChoices {
    Manifest manifest;                  // the plugin's: its id and [[modules]]
    PlayerState state;                  // the choices as the files hold them
    EffectiveChoices start;             // what they give at this start
    std::filesystem::path player_file;  // anvil/data/<id>/settings.toml; empty: a change is not saved
    std::filesystem::path anvil_toml;   // anvil/anvil.toml: the pins a change drops leave it
};
// The choices of a plugin as its files are now, for a caller that planned no
// start: the player's file, the module lists of `anvil_toml` (a missing file:
// no pins), Automatic for `mods`, and `selector` as the selector's variable.
PluginChoices read_plugin_choices(const SettingsFile& schema, Manifest manifest, std::filesystem::path player_file,
                                  std::filesystem::path anvil_toml, const std::vector<PlaysetMod>& mods = {},
                                  const std::optional<std::string>& selector = std::nullopt);

// The settings of one plugin while the game runs (design §11): the values the
// plugin reads, the player's choices and what they give at the next start, and
// the subscriptions. Reads are lock-free (the host's setting_* calls, from any
// thread); changes take a lock and run the callbacks on the changing thread
// after it is released.
class PluginSettings {
public:
    // One line for the log, in the plugin's name.
    struct Note {
        AnvilLogLevel level = ANVIL_LOG_INFO;
        std::string message;
    };
    // The value of an environment variable (UTF-8), nullopt when unset.
    using Environment = std::function<std::optional<std::string>(const std::string& name)>;

    PluginSettings() = default;
    PluginSettings(const PluginSettings&) = delete;
    PluginSettings& operator=(const PluginSettings&) = delete;

    // Before the plugin loads: the values `choices` give at this start (the
    // player's own over the settings profile and the plugin's defaults, ADR
    // 0023), then the ANVIL_<ID>_<NAME> variables (empty `environment`: the
    // process environment); a variable in `shared` is ignored with a warning.
    // The selector's own variable was read by the plan. Returns what to log:
    // every warning of the player's file and every override. Called once.
    std::vector<Note> init(SettingsFile schema, PluginChoices choices, const Environment& environment = {},
                           const SharedVariables& shared = {});
    // The same for a plugin without modules that no start plan read: its
    // choices are `player_file` as it is, with anvil.toml next to it.
    std::vector<Note> init(SettingsFile schema, const std::filesystem::path& player_file, std::string_view plugin_id,
                           const Environment& environment = {}, const SharedVariables& shared = {});

    // ADR 0015. The resolution of this start (nullopt without a selector).
    const std::optional<ProfileResolution>& profile() const { return start_.profile; }
    // ADR 0023. What the player's choices give at this start, which does not
    // change, and at the next start as the files hold them now.
    const EffectiveChoices& start() const { return start_; }
    EffectiveChoices next() const;
    // The choices themselves: the player's layer, what is set aside, the pins.
    PlayerState choices() const;
    // init ran: the plugin's choices are held here. False for a plugin whose
    // settings.toml does not parse, whose module switches are then the lists'.
    bool has_choices() const { return has_choices_; }
    // Where the next start's value of a setting comes from; Default for an unknown id.
    ChoiceFrom value_from(AnvilSetting id) const;
    // A retired value in the player's file still grants this opt-in of
    // `module` (point 11).
    bool grants(std::string_view module, bool ironman) const;

    // A plugin that is off at this start (ADR 0013): from here on a change
    // only saves the player's file (`applied` false), as for restart = true.
    void save_only() { save_only_ = true; }

    const SettingsFile& schema() const { return schema_; }
    const std::filesystem::path& player_file() const { return player_file_; }
    size_t size() const { return slots_.size(); }
    // Warnings of init (the overlay shows them with the log).
    const std::vector<std::string>& warnings() const { return warnings_; }

    // The host's getters. An unknown setting reads 0, 0.0 or "". setting_int
    // also reads a bool (0/1), an enum (the option's index) and a key (the
    // code); setting_float an int; setting_string an enum (the option's name)
    // and a key ("Ctrl+F12"). Other combinations read 0, 0.0 or "".
    int get_bool(AnvilSetting id) const;
    int64_t get_int(AnvilSetting id) const;
    double get_float(AnvilSetting id) const;
    // Valid for the process: every text a setting held is kept.
    const char* get_string(AnvilSetting id) const;

    // The value the plugin reads now, and the one the next start reads as the
    // files hold the choices now (they differ after a change of a restart =
    // true setting, or while an environment variable overrides it). The
    // selector's are options: now "auto" where Automatic gave this start's
    // profile, else the profile in effect; next the choice the files hold,
    // "custom" while the player has choices of their own. nullopt for an
    // unknown id.
    std::optional<SettingValue> current(AnvilSetting id) const;
    std::optional<SettingValue> saved(AnvilSetting id) const;
    // The next start's value without the player's own entry: the profile's,
    // else the default, which a reset goes back to. The selector's is the
    // profile underneath as saved ("auto" or a profile).
    std::optional<SettingValue> underneath(AnvilSetting id) const;

    // subscribe_setting: NOT_DECLARED for an unknown id, WRONG_KIND for a
    // restart = true setting, INVALID_ARGUMENT without a callback.
    AnvilResult subscribe(AnvilSetting id, AnvilSettingCallback callback, void* context);
    // A plugin whose load failed gets no more callbacks.
    void drop_subscriptions();

    struct Change {
        // NOT_DECLARED, INVALID_ARGUMENT (the value does not fit, or the plugin
        // has no such module or profile), WRONG_PHASE (a locked setting would
        // move), INTERNAL (the choices cannot be changed: the file was not read).
        AnvilResult result = ANVIL_OK;
        std::string error;     // why, when result is not OK, or why the file was not written
        bool applied = false;  // the plugin reads a new value (restart = false)
        bool saved = false;    // the player's file holds the change
        size_t notified = 0;   // callbacks run
        // What anvil.toml got and lost with the save (the pins a change drops).
        std::vector<ListEdit> list_edits;
        std::vector<Note> notes;  // for the log: a file in an earlier shape was written in format 2
    };
    struct EditOptions {
        // By setting id: settings an edit may not move (a multiplayer session,
        // ADR 0013 point 14). The edit is refused with WRONG_PHASE when it
        // names one of them, or when the value one of them has at the next
        // start would change.
        std::vector<bool> locked;
        // The caller's lock over anvil.toml, held while the files are written
        // and released before the callbacks run.
        std::mutex* files = nullptr;
    };
    // One change of the player's choices (ADR 0023, points 9 and 10), for the
    // overlay and other in-game editors: applies `edit` to the choices
    // (apply_player_edit), saves them (save_player_state), and of the values in
    // effect that it moves makes those of restart = false settings the current
    // values at once, running their subscribers' callbacks on this thread; the
    // rest changes at the next start. A change of a setting replaces an
    // environment override of it for the rest of the session. A change that
    // cannot be saved (`saved` false with `error`, `result` still OK) leaves
    // the choices as they were; the plugin still reads the new value of a
    // restart = false setting the edit names, for this session.
    Change edit(const PlayerEdit& edit, const EditOptions& options = {});
    // edit() of one setting: the value as the player's own, or back to what is
    // underneath (the profile's value, else the default).
    Change set(AnvilSetting id, const SettingValue& value);
    Change set_text(AnvilSetting id, std::string_view text);  // as parse_setting_text reads it
    Change reset(AnvilSetting id);
    // The checks of set and set_text alone, which change nothing: `result`
    // NOT_DECLARED or INVALID_ARGUMENT with `error`, or ANVIL_OK when set
    // would take the value.
    Change check(AnvilSetting id, const SettingValue& value) const;
    Change check_text(AnvilSetting id, std::string_view text) const;
    // Before an opt-in of `module` is taken back (point 11): a retired value
    // that still grants it leaves the player's file. INTERNAL with `error`, and
    // nothing changed, when the file cannot be written: the grant would come back.
    Change revoke_grant(std::string_view module, bool ironman);

private:
    struct Slot {
        std::atomic<int64_t> integer{0};
        std::atomic<double> real{0.0};
        std::atomic<const char*> text{""};
        std::vector<std::unique_ptr<std::string>> texts;  // every text it held, for get_string
        struct Subscriber {
            AnvilSettingCallback callback;
            void* context;
        };
        std::vector<Subscriber> subscribers;
    };

    void store(const Setting& setting, Slot& slot, const SettingValue& value);  // under mutex_ or before load

    SettingsFile schema_;
    Manifest manifest_;
    std::filesystem::path player_file_;
    std::filesystem::path anvil_toml_;
    std::vector<std::unique_ptr<Slot>> slots_;  // by id
    std::vector<SettingValue> current_;         // by id, under mutex_
    PlayerState state_;                         // under mutex_: the choices as saved, or as last changed
    EffectiveChoices start_;                    // fixed: what they gave at this start
    EffectiveChoices next_;                     // under mutex_: what state_ gives at the next start
    std::vector<std::string> warnings_;
    bool has_choices_ = false;
    bool save_only_ = false;
    mutable std::mutex mutex_;
};

}  // namespace anvil
