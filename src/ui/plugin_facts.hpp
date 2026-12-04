// The one builder of the Plugins tab's snapshot (ADR 0013, point 9). An app
// gathers what its source knows of a plugin as PluginFacts: the overlay from
// anvil.control (plugins/anvil-overlay/src/plugins_model.cpp), the Manager from
// the folder's files and the start plan (tools/manager/src/plugins_snapshot.cpp).
// plugin_snap() turns the facts into the model's PluginSnap, so every rule that
// is not the source's own is written once: which name stands in for a missing
// one, what "changes the game" covers, which plugins a plugin requires, what a
// settings profile marks, which version of a plugin from a mod is shown and
// whether it is approved, and how the plan's verdict reads.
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
};

// ADR 0015: the plugin's profile selector and what Automatic gives.
struct ProfileFacts {
    std::string setting;  // the selector's name
    // Automatic and Custom as the app writes a setting's value (ProfileSnap).
    std::string auto_value = "\"auto\"";
    std::string custom_value = "\"custom\"";
    std::string automatic;        // the profile's id
    std::string automatic_label;  // "": the id stands in
    std::string mod_name;         // the mod that chose it; "" for none
    std::string mod_version;
    bool has_custom_set = false;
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

}  // namespace anvil::ui
