// The one builder of the Plugins tab's snapshot (ADR 0013, point 9). An app
// gathers what its source knows of a plugin as PluginFacts: the overlay from
// anvil.control (plugins/anvil-overlay/src/plugins_model.cpp), the Manager from
// the folder's files and the start plan (tools/manager/src/plugins_snapshot.cpp).
// plugin_snap() turns the facts into the model's PluginSnap, so every rule that
// is not the source's own is written once: which name stands in for a missing
// one, what "changes the game" covers, which plugins a plugin requires, which
// version of a plugin from a mod is shown and whether it is approved, and how
// the plan's verdict reads. Which value a settings profile gives and which is
// the player's own is not such a rule: the core works it out (ADR 0023), and
// the facts carry its answer.
//
// What differs between the apps is a field of the facts, never a second copy of
// a rule: `in_game` (the overlay's running game), the choices made in this game
// (ModFacts::approved_next and its neighbours), and the text form of setting
// values (ProfileFacts::auto_value and custom_value).
#pragma once

#include "i18n/message.hpp"
#include "ui/plugin_model.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::ui {

// Texts are in the player's language, or "" where the plugin gives none.
struct SettingFacts {
    std::string name;
    std::string label;  // "": the name stands in
    std::string description;
    std::string group;
    std::string module;  // "" when it belongs to the plugin
    bool advanced = false;
    bool restart = false;
    bool counts = false;
    bool locked = false;
    std::string default_value;
    std::string saved;
    std::string in_effect;
    // ADR 0023, as the core says it of the saved value: the player's own entry,
    // or the profile's; and the value without the own entry ("": the default).
    bool own = false;
    bool by_profile = false;
    std::string underneath;
};

struct ModuleFacts {
    std::string id;
    std::string name;  // "": the id stands in
    std::string description;
    std::string group;
    bool changes_game = false;
    bool default_on = true;
    Offers offers;
    Switches saved;
    Switches in_effect;
    // ADR 0023, of `saved.on`: the player's own switch or an entry of
    // anvil.toml's module lists, or the profile's; and the switch without the
    // player's own (nullopt: `default_on`).
    bool own = false;
    bool by_profile = false;
    std::optional<bool> underneath_on;
};

// ADR 0015, ADR 0023: the plugin's profile selector, what Automatic gives, and
// the player's layer over the profile as the core counts it.
struct ProfileFacts {
    std::string setting;  // the selector's name
    // Automatic and Custom as the app writes a setting's value (ProfileSnap).
    std::string auto_value = "\"auto\"";
    std::string custom_value = "\"custom\"";
    std::string automatic;        // the profile's id
    std::string automatic_label;  // "": the id stands in
    std::string mod_name;         // the mod that chose it; "" for none
    std::string mod_version;
    // The player has choices of their own, or choices set aside for Custom.
    bool has_custom_set = false;
    // The profile under the player's own choices as a value of the selector,
    // saved and as the last start or the running game read it ("": not known).
    std::string base;
    std::string base_in_effect;
    std::string underneath;        // its id, Automatic resolved
    std::string underneath_label;  // "": the id stands in
    std::size_t own = 0;
    std::size_t differs = 0;
};

// A plugin a mod ships (design §14), as the core's ModPluginState says it.
enum class ModState { Approved, UpdatePending, Pending, Conflict, Shadowed, Invalid };
// "approved", "update-pending", "pending", "conflict", "shadowed"; anything else is Invalid.
ModState mod_state_named(std::string_view name);

struct ModFacts {
    ModState state = ModState::Pending;
    std::string version;           // of the files in the mod
    std::string approved_version;  // trust.toml's, "" for none
    // trust.toml approves it for this mod, as the source read it: at this start
    // in the overlay, in the files now in the Manager.
    bool approval = false;
    bool approval_by_list = false;
    // The player's decisions in the running game, which take effect at the next
    // start (the overlay; the Manager reads the files again instead).
    bool approved_next = false;
    bool approved_next_by_list = false;
    bool revoked_next = false;
    // While an update waits: what the team's list says of the approved copy.
    std::optional<OriginFacts> approved_source;
};

struct RequiredFacts {
    std::string id;
    bool optional = false;
};

struct PluginFacts {
    std::string id;
    std::string name;  // "": the id stands in
    std::string version;  // plugin.toml's; of a plugin from a mod, ModFacts has the versions
    std::string description;
    Origin origin = Origin::Own;
    bool changes_game = false;  // the plugin's own handle; its modules are counted in
    Offers offers;
    Switches saved;
    Switches in_effect;
    std::vector<RequiredFacts> required;  // [[dependencies]] and the implied one, as the source lists them
    std::vector<ModuleFacts> modules;
    std::vector<SettingFacts> settings;
    std::optional<ProfileFacts> profile;
    LoadState next;  // load_state() of the plan's verdict, or the source's stand-in for it
    // The overlay's game: `in_effect` is what the running game has, and the outcome of this start.
    bool in_game = false;
    bool runs = false;
    bool failed = false;
    std::string failed_reason;
    bool needed_here = false;
    // Where its bytes come from: the folder that runs, or of a plugin from a mod the files in the mod.
    OriginFacts source;
    std::optional<ModFacts> mod;  // origin FromMod
    // A hold on the copy that loads (ADR 0016 A2). A copy of the list in hand
    // that does not mark it leaves the card to the hold's own facts.
    std::optional<HoldSnap> hold;
};

PluginSnap plugin_snap(PluginFacts facts);

// The start plan's verdict on a plugin (ADR 0014) as the model takes it. `why`
// is the core's code (not_loading_name: "", "off", "needs", "not-installed",
// "approval", "held", "cannot-load"); a plugin that does not load for a reason
// this Anvil has no code for cannot load. `reason` is shown for a plugin that
// cannot load or is held, in the player's language (reason_text).
LoadState load_state(bool loads, std::string_view why, std::string missing, std::vector<std::string> through,
                     const i18n::Message& reason);
// It cannot load, with the app's own words.
LoadState cannot_load(std::string reason);
// A reason as the player reads it in a plugin's detail: of a plugin from a mod,
// without the mod's name, which the detail already says.
std::string reason_text(const i18n::Message& reason);

// ADR 0023 in the words of docs/ui-forge-2.md (§6.6, §7): what both apps say of
// the player's own choices over a settings profile, in the player's language.
//
// The profile under the player's own choices as the selector names it:
// "Automatic (Default)", or a profile's label.
std::string profile_base_label(const PluginSnap& plugin);
// The line under the selector. Without choices of the player's own: why
// Automatic chose its profile, and that a change of their own makes it Custom
// while the rest keeps following the profile. With them: "Custom: your own
// choices. They differ from Automatic (Default) in 3 places."
std::string profile_line(const PluginSnap& plugin);
// After a setting's control. The player's own value: "changed by you · default:
// 16", or over a value the profile gives, which a Reset goes back to, "changed
// by you · Fixture mod 2: 20". A value the profile gives over the default: "set
// by Fixture mod 2 · default: 16". "" for a value that is the default.
// `shown_default` and `shown_underneath` are the two values as the app shows them.
std::string setting_source_note(const PluginSnap& plugin, const SettingSnap& setting, const std::string& shown_default,
                                const std::string& shown_underneath);
// On a module's row: "changed by you" for a switch of the player's own, "on by
// Fixture mod 2" or "off by ..." where the profile set it against plugin.toml's
// `default`, "" otherwise.
std::string module_source_fact(const PluginSnap& plugin, const ModuleSnap& module);

}  // namespace anvil::ui
