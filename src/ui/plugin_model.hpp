// The view model of the Plugins tab, shared by the Manager and the overlay
// (ADR 0013, point 9; docs/ui-guidelines.md §5). It takes a snapshot of
// plugins, modules and settings with their saved values, the values in effect
// and their defaults, and the start plan's verdict on each plugin (ADR 0014),
// and answers what the player sees: what loads and why not (as the plan says
// it), what waits for the next start, what a search and the filter chips
// match, what a dependency chain turns on, and what a reset or an undo
// changes, as a list of edits. It draws nothing and writes nothing: the
// Manager applies edits to the files, the overlay through anvil.control.
//
// Text in it is UTF-8. Setting values are canonical text (the apps write them
// the same way for the same value), so equal values compare equal.
#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::ui {

// --- The snapshot -----------------------------------------------------------

// A plugin's or a module's switch and opt-ins (anvil.toml).
struct Switches {
    bool on = true;
    bool allow_ironman = false;
    bool allow_multiplayer = false;
    bool operator==(const Switches&) const = default;
};

// What the author offers (plugin.toml): a choice not offered is disabled.
struct Offers {
    bool ironman = true;
    bool multiplayer = true;
};

struct SettingSnap {
    std::string name;         // the key in settings.toml
    std::string label;        // in the player's language
    std::string description;  // in the player's language
    std::string group;        // "" for none
    std::string module;       // "" when it belongs to the plugin
    bool advanced = false;
    bool restart = false;     // true: takes effect at the next start
    bool counts = false;      // counts for the game (the multiplayer hash)
    bool locked = false;      // locked in a multiplayer game (overlay)
    std::string default_value;
    std::string saved;        // the player's file
    std::string in_effect;    // the running game's value, else the last start's
    std::string overridden;   // in the game: the value in effect when an environment
                              // variable overrides the saved one; "" for none
    // ADR 0023: where the saved value comes from, as the source says it. `own`:
    // the player's own entry ("changed by you", with a Reset); `by_profile`: the
    // profile underneath gives it ("set by <its label>"); neither: the default.
    // `underneath` is the value without the own entry (the profile's, else the
    // default): what a Reset goes back to.
    bool selector = false;  // ADR 0015: the plugin's profile selector
    bool by_profile = false;
    bool own = false;
    std::string underneath;
};

struct ModuleSnap {
    std::string id;
    std::string name;
    std::string description;
    std::string group;  // "" for none
    bool changes_game = false;
    bool default_on = true;  // plugin.toml's `default`
    Offers offers;
    Switches saved;      // `on` as the next start has it: the player's own switch, the profile's, the default
    Switches in_effect;  // as the running game or the last start had it
    // ADR 0023: where `saved.on` comes from. `own`: the player's own switch, or
    // an entry of anvil.toml's module lists; `by_profile`: the profile underneath
    // names the module. `underneath_on` is the switch without the player's own.
    bool by_profile = false;
    bool own = false;
    bool underneath_on = true;
};

// ADR 0015, ADR 0023: a plugin's settings profile. The selector itself is one
// of the plugin's settings (`selector`), whose values are Automatic, a
// profile's id and Custom as the app writes them: "\"auto\"" and "\"custom\"" in
// the Manager (settings.toml's text), "auto" and "custom" in the overlay
// (option names, as anvil.control's setting_value gives them). The profile is a
// layer under the player's own choices: the selector reads Custom while the
// player has any (`own` is not 0), and the core works out every value, so the
// model keeps no rule of its own for it.
struct ProfileSnap {
    std::string setting;          // the selector's name; "" for a plugin without one
    std::string auto_value = "\"auto\"";
    std::string custom_value = "\"custom\"";
    std::string automatic;        // the profile Automatic gives for the mod set (its id)
    std::string automatic_label;  // ... in the player's language
    std::string reason;           // why, in the player's language: the mod that chose it, or none
    // Choosing Custom has something to bring back: the player has choices of
    // their own, or choices that were set aside when a profile was chosen.
    bool has_custom_set = false;
    // The profile under the player's own choices, as a value of the selector
    // (`auto_value` or a profile's): saved, and as the last start or the
    // running game read it ("" when the source does not know).
    std::string base;
    std::string base_in_effect;
    std::string underneath;        // that profile's id (Automatic resolved), and
    std::string underneath_label;  // ... in the player's language
    std::size_t own = 0;      // the player's own choices: values, module switches, entries of anvil.toml's lists
    std::size_t differs = 0;  // those that differ from the profile underneath
    bool active() const { return !setting.empty(); }
};

enum class Origin { Own, FromMod, WithAnvil };

// Whether a plugin loads at the next start and why not: the start plan's
// verdict (ADR 0014), which the apps copy into the snapshot. The model does
// not work it out.
struct LoadState {
    bool loads = false;  // at the next start, with the saved files
    enum class Why {
        None,
        Off,                // the player's switch
        NeedsPlugin,        // `missing` does not load; `through` is the path to it
        NotInstalled,       // `missing` is required and not here at all
        CannotLoad,         // `reason` says why
        WaitsForApproval,   // from a mod, not approved
        Held                // a hold keeps its hash out (ADR 0016 A2); `reason` says since when
    } why = Why::None;
    std::string missing;               // a plugin id
    std::vector<std::string> through;  // plugin ids from the plugin to `missing`, both excluded
    std::string reason;                // CannotLoad and Held: the app's words; "" for none
};

// Where a plugin's bytes come from and what the team's list says about its
// folder hash (ADR 0016; design §14.2, "Source levels"): what the origin card
// shows (docs/ui-design-system.md, "Origin card"). The list's reader in
// anvil_core fills it; until then an app fills what plugin.toml says
// (declared_origin) and the rest stays empty.
enum class SourceLevel { None, Declared, Verified };
enum class ListBasis { Reviewed, Baseline };
enum class WithdrawalKind { Security, Crash, Gameplay, Other };

struct Withdrawal {
    std::string date;  // UTC, as the list writes it ("2026-12-05")
    WithdrawalKind kind = WithdrawalKind::Other;
    std::string reason;  // the team's English words
    bool kept = false;   // the player chose "Keep using it" (withdrawn-kept.txt)
    // ADR 0016 A1: a security withdrawal for malice, which holds the hash like a block.
    bool harmful = false;
};

struct Blocked {
    std::string date;
    std::string reason;
};

struct OriginFacts {
    bool standard = false;  // comes with Anvil
    SourceLevel level = SourceLevel::None;
    std::string hash;  // the folder hash these facts are of; "" when unknown (Keep using it records it)
    // Verified: the list's repository and commit; Declared: plugin.toml's
    // `repository` (an https:// address), and no commit.
    std::string repository;
    std::string commit;
    ListBasis basis = ListBasis::Reviewed;
    std::optional<Withdrawal> withdrawn;
    std::optional<Blocked> blocked;
    // An update that is not on the list yet: the version that waits and the
    // one that keeps running until the team lists it; "" for none.
    std::string update_not_listed;
    std::string keeps_running;
};

// What plugin.toml alone tells: a declared source when it names an https://
// repository, else none; a standard plugin is part of Anvil.
OriginFacts declared_origin(std::string_view repository, bool standard = false);

// The origin card's cases, from the most serious; one per plugin.
enum class OriginCase { Blocked, Withdrawn, WithdrawnKept, Standard, UpdateNotListed, Listed, Declared, NoSource };
OriginCase origin_case(const OriginFacts& origin);
// The team advises against approving or installing it (withdrawn, or known to
// be harmful): Cancel is the dialog's primary and the action a danger "… anyway".
bool advises_against(const OriginFacts& origin);
// The team marks it harmful (ADR 0016 A1): blocked, or withdrawn for malice. The
// row and the card say "Known to be harmful", and nothing offers Keep using it.
bool known_harmful(const OriginFacts& origin);
// The team stands behind what the plugin declares about itself (plugin.toml's
// `affects_gameplay` and modules): a version on its list that is not withdrawn,
// which the review checked (ADR 0016 point 11, "declared truthfully"), or a
// plugin that comes with Anvil. Anywhere else a declaration is the plugin's own
// claim, and the player reads it as one (ui-forge-2.md §7, "its own claim").
bool team_backs_claims(const OriginFacts& origin);
// "owner/repo" of a GitHub address; the address without its scheme for another host.
std::string repository_name(std::string_view repository);
// The first 7 characters of a commit, as GitHub shows it.
std::string short_commit(std::string_view commit);

// A hold in trust.toml on the copy that loads (ADR 0016 A2 and A4): a copy of
// the team's list that may hold marked its hash harmful, so it does not load
// unless the player chose Load it anyway in the Manager.
struct HoldSnap {
    std::string hash;       // the folder hash it names
    std::string why;        // "blocked" or "withdrawn"
    std::string since;      // UTC, "2026-12-07T18:05:11Z"
    std::string overruled;  // UTC, when the player chose Load it anyway; "" while it holds
    bool holds() const { return overruled.empty(); }
};

struct PluginSnap {
    std::string id;
    std::string name;
    std::string version;      // the version that runs
    std::string description;
    Origin origin = Origin::Own;
    bool changes_game = false;  // the plugin or any of its modules
    Offers offers;
    Switches saved;
    Switches in_effect;
    std::vector<std::string> requires_ids;  // plugin ids
    std::vector<ModuleSnap> modules;
    std::vector<SettingSnap> settings;
    ProfileSnap profile;  // ADR 0015
    // The next start's plan of the plugin (ADR 0014).
    LoadState next;
    // The overlay's game: the plugin loaded at this start, or it failed (its
    // reason in the app's words). Not set in the Manager.
    bool runs = false;
    bool failed = false;
    std::string failed_reason;
    // From a mod: an update waits for approval (the approved copy runs) and
    // whether the approval itself waits for the next start.
    std::string update_waits;  // the version that waits, "" for none
    bool approved = false;
    bool approved_in_effect = false;
    // The approval was the team's list's (trust.toml's `by = "list"`, ADR 0016
    // point 17): the row's shield with a tick and "Approved by the team's list".
    bool approved_by_list = false;
    // The overlay refuses to turn it off (it is the overlay or what it needs).
    bool needed_here = false;
    // Where its bytes come from (the origin card of its detail): the files
    // that run, or for an update that waits, the files that wait.
    OriginFacts source;
    // While an update waits: what the list says of the approved copy, which
    // loads at the next start until the player approves the update (#644
    // point 3). Unset otherwise, and when its hash is the update's.
    std::optional<OriginFacts> approved_source;
    // A hold names the copy that loads (ADR 0016 A2); its facts are in `source`
    // (or `approved_source`) even when the copy of the list in hand does not mark it.
    std::optional<HoldSnap> hold;
};

// What the team's list warns about in a plugin (#644 points 3-6): the facts of
// the copy that loads at the next start or runs now, when it is withdrawn or
// known to be harmful; nullptr when nothing is. A plugin from a mod that waits
// for a first approval is named by its warning rather than invited for approval
// (#645: "not invited for approval"); it has nothing to revoke or keep. One
// whose approval was just revoked, a local plugin that is off or a disabled
// one, no longer: Revoke, Disable and Remove resolve a warning. A version the
// player kept is still warned about (its row keeps the mark).
const OriginFacts* warned_origin(const PluginSnap& plugin);

// The kind of game the overlay draws in ("kept out of this game").
enum class Game { None, Normal, Ironman, Multiplayer };

struct Snapshot {
    std::vector<PluginSnap> plugins;
    Game game = Game::None;
};

// --- Edits ------------------------------------------------------------------

enum class Which { On, Ironman, Multiplayer };

// One change for the app to write. A switch edit names `key` as the plugin id
// or "<plugin>.<module>", as anvil.control's switch calls take it. A value or a
// module's switch set to what is underneath (SettingSnap::underneath,
// ModuleSnap::underneath_on) removes the player's own entry (ADR 0023, point 9),
// which is how the resets are written.
struct Edit {
    enum class Kind { Switch, Setting } kind = Kind::Switch;
    std::string plugin;
    std::string module;   // Switch: "" for the plugin's own switch
    Which which = Which::On;
    bool on = false;      // Switch
    std::string setting;  // Setting: its name
    std::string value;    // Setting: the new value
    std::string old_value;  // Setting: the value it replaces (for the confirmation)
    std::string key() const { return module.empty() ? plugin : plugin + "." + module; }
    bool operator==(const Edit&) const = default;
};

// What an app does with the rest of a list when it refuses one edit. A chain
// of dependencies stops there, so no plugin is turned on without the one it
// needs; a reset or an Undo goes on, so one refusal does not leave the rest
// of what the player confirmed undone.
enum class OnRefusal { Stop, GoOn };

// Writes the edits in order through `write`, which answers "" or why it
// refused the edit, and returns the first refusal ("" when none).
std::string apply_in_order(const std::vector<Edit>& edits, OnRefusal on_refusal,
                           const std::function<std::string(const Edit&)>& write);

// --- What the player sees ---------------------------------------------------

// The list entry's glyph: ✓ on, ○ off, ▲ needs attention, ✕ cannot load; for
// the team's list (ui-design-system.md, "Status"): a shield with "!" for a
// withdrawn version (in the bad colour for a security problem), a circle with a
// slash for one known to be harmful, and a weak tick for a withdrawn version
// the player kept (it loads).
enum class Glyph { On, Off, Attention, CannotLoad, Withdrawn, WithdrawnSecurity, Harmful, Kept };

// The list entry's second line: the exception if there is one, else a summary.
struct EntryLine {
    enum class Kind {
        Summary,
        Off,
        NeedsPlugin,      // `name`: the missing plugin's name
        NotInstalled,     // `name`: the missing id
        CannotLoad,
        Failed,           // it failed at this start (the overlay's game)
        WaitsForApproval,
        UpdateWaits,      // `name`: the version that waits
        KeptOutOfIronman,
        KeptOutOfMultiplayer,
        Withdrawn,        // `withdrawal`: its kind
        WithdrawnKept,    // the player kept it
        Harmful,          // known to be harmful
        Held              // known to be harmful, and a hold keeps it out (ADR 0016 A2)
    } kind = Kind::Summary;
    std::string name;
    WithdrawalKind withdrawal = WithdrawalKind::Other;
    // Summary: "20 of 25 modules on · 2 changed", "4 settings", "changes the game".
    std::size_t modules_on = 0;
    std::size_t modules = 0;
    std::size_t settings = 0;
    std::size_t changed = 0;
    bool changes_game = false;
};

struct PluginView {
    LoadState load;  // PluginSnap::next
    Glyph glyph = Glyph::On;
    EntryLine line;
    std::size_t pending = 0;  // changes that wait for the next start
    std::size_t changed = 0;  // settings away from their default
    std::vector<std::string> needed_by;  // plugins that are on and require it, by id
    bool needs_attention = false;
    bool in_this_game = false;  // runs in the overlay's game (Game::None: loads)
};

// Where a plugin or module that changes the game runs: the segmented control.
enum class Where { Off, Normal, PlusIronman, PlusMultiplayer, Everywhere };

const PluginSnap* find_plugin(const Snapshot& snapshot, std::string_view id);

// Two entries can share an id: a local plugin and the copy in a mod it shadows,
// or two mods in conflict. An entry's key tells them apart in the list (the
// selection, the widgets' ids): the id for the first of them, then the id and
// its place. Both read the same player's files, so what waits counts once,
// except an approval, which each entry has of its own.
std::string entry_key(const Snapshot& snapshot, std::size_t index);
std::size_t index_of_entry(const Snapshot& snapshot, std::string_view key);  // SIZE_MAX for none
bool first_of_id(const Snapshot& snapshot, std::size_t index);
// The settings of an id are changed in its first entry: the others read the
// same player's file, maybe with another schema, so they show theirs read-only.
bool settings_read_only(const Snapshot& snapshot, std::size_t index);
const ModuleSnap* find_module(const PluginSnap& plugin, std::string_view id);

PluginView view(const Snapshot& snapshot, const PluginSnap& plugin);

// A module in the overlay's game, from what is in effect (the overlay's
// "two states", ui-guidelines §5): it runs, it is off, it is off with its
// plugin, or it is kept out of this ironman or multiplayer game.
enum class InGame { Runs, Off, OffWithPlugin, KeptOutOfIronman, KeptOutOfMultiplayer };
InGame module_in_game(const Snapshot& snapshot, const PluginSnap& plugin, const ModuleSnap& module);

// The opt-ins a module that is off keeps (ui-guidelines §5, "Off means kept"):
// its toggle turns them back on with it, so its row names them while its choice
// of games is hidden. None while it is on, nor for a module that does not change
// the game, nor for one its author does not offer.
struct KeptOptIns {
    bool ironman = false;
    bool multiplayer = false;
    bool any() const { return ironman || multiplayer; }
};
KeptOptIns kept_opt_ins(const ModuleSnap& module);

// Changes that wait for the next start: switches, opt-ins and approvals, and
// settings whose saved value is not in effect. A change is counted where it
// was made: a plugin turned off is one change, not one per module.
std::size_t pending_count(const PluginSnap& plugin);
std::size_t pending_count(const Snapshot& snapshot);
bool setting_pending(const SettingSnap& setting);
bool setting_changed(const SettingSnap& setting);
// The width a setting row keeps free after a yes/no label on its first line, so
// that "(?)" and the notes that follow ("changed by you · default: off" and Reset)
// stay beside the label, which wraps under itself instead: all of `trailing`
// when the row is `avail` wide and that leaves the control and its label at
// least `min_label`; else 0, the label takes the line and the notes wrap under it.
float label_reserve(float avail, float trailing, float min_label);
// Plugins from mods waiting for a first approval or an update's (the tab's label).
bool waits_for_approval(const PluginSnap& plugin);
std::size_t to_approve(const Snapshot& snapshot);

// The "Needs a look" strip above the list (ui-guidelines §2): a pill per plugin
// the player should act on, from the most serious: known to be harmful,
// withdrawn for a security problem, other withdrawn versions not kept, then
// plugins that wait for approval. A withdrawn version the player kept is not
// in it. Each plugin once, at its most serious; within a kind, the list's order.
struct LookItem {
    enum class Why { Harmful, WithdrawnSecurity, Withdrawn, Waits } why = Why::Waits;
    std::size_t index = 0;  // into Snapshot::plugins
    std::string version;    // the one the pill names: the version that waits, else the one that runs
};
std::vector<LookItem> needs_look(const Snapshot& snapshot);
// The strip's counts: the Manager's sidebar number and the overlay's tab label
// (design §15, "Counts"). `bad` when one is harmful or withdrawn for a security
// problem (the number's bad colour), else the warning colour.
struct LookCounts {
    std::size_t waits = 0;   // need approval
    std::size_t warned = 0;  // withdrawn or harmful, not kept
    bool bad = false;
    std::size_t total() const { return waits + warned; }
};
LookCounts look_counts(const Snapshot& snapshot);
// The waiting versions the list would approve (design §15, "The offer"): the
// strip's plugins that wait, whose files are listed, not withdrawn and not
// known to be harmful. The offer to turn the opt-in on names them.
std::vector<LookItem> listed_waiting(const Snapshot& snapshot);
// A version the list would approve: listed, not withdrawn, not known to be harmful.
bool list_would_approve(const OriginFacts& origin);

Where where(const Switches& switches);
Switches with_where(Switches switches, Where where);
bool where_offered(const Offers& offers, Where where);
// The edits that move a plugin (module "") or a module to `where`.
std::vector<Edit> set_where(const PluginSnap& plugin, std::string_view module, Where where);
// The switch edit, or nothing when it is already so.
std::vector<Edit> set_switch(const PluginSnap& plugin, std::string_view module, Which which, bool on);
std::vector<Edit> set_setting(const PluginSnap& plugin, std::string_view setting, std::string_view value);

// ADR 0015: the plugin's profile selector, nullptr without one.
const SettingSnap* profile_selector(const PluginSnap& plugin);

// Turning on a plugin whose dependencies are off: the plugins it turns on,
// dependencies first, each with the plugin that needs it. `missing` lists
// required plugins that are not installed, which no switch brings back.
struct Chain {
    struct Step {
        std::string id;
        std::string needed_by;  // "" for the plugin turned on itself
    };
    std::vector<Step> steps;
    std::vector<std::string> missing;
};
Chain turn_on_chain(const Snapshot& snapshot, std::string_view id);
std::vector<Edit> edits_of(const Snapshot& snapshot, const Chain& chain);

// Resets. One setting acts at once; the others are confirmed with their list.
// None of them, nor Undo, touches a setting `locked` in a multiplayer game.
std::vector<Edit> reset_setting(const PluginSnap& plugin, std::string_view setting);
std::vector<Edit> reset_module_settings(const PluginSnap& plugin, std::string_view module);
// The module's settings the player changed (their own entries), locked ones
// included: the count its row shows, as its setting rows mark them "changed".
std::size_t changed_module_settings(const PluginSnap& plugin, std::string_view module);

// The repository a plugin names, for "Open its repository": an https://
// address only, the one kind the Manager and the overlay open; empty
// otherwise, so no button is shown that would do nothing.
std::string repository_link(std::string_view repository);
// Settings, modules' switches and opt-ins, and the plugin's opt-ins; never the
// plugin's own switch and never an approval. The player's own values and
// module switches go back to what is underneath (the profile's, else the
// default), opt-ins to not allowed, and a chosen profile back to Automatic.
std::vector<Edit> reset_plugin(const PluginSnap& plugin);
// Back to what is in effect: switches, opt-ins and settings that wait (not
// approvals), and the profile underneath when the player chose another since.
std::vector<Edit> undo_pending(const PluginSnap& plugin);
std::vector<Edit> undo_pending(const Snapshot& snapshot);

// --- Find and filter (ui-guidelines §5) -------------------------------------

struct Match {
    enum class Where { None, Name, Module, Setting } where = Where::None;
    std::string what;                   // the module's name or the setting's label, for the third line
    std::vector<std::string> modules;   // matching modules (to mark, and open their groups)
    std::vector<std::string> settings;  // matching settings, by name
};
// Case is ignored for ASCII letters; an empty query matches as Name.
Match find(const PluginSnap& plugin, std::string_view query);

enum Chip : unsigned {
    ChipNone = 0,
    ChipAttention = 1u << 0,
    ChipChangesGame = 1u << 1,
    ChipChanged = 1u << 2,
    ChipPending = 1u << 3,
    ChipOff = 1u << 4
};
bool has_chip(const Snapshot& snapshot, const PluginSnap& plugin, Chip chip);
// A plugin shows when it matches the query and holds every chip that is on.
bool passes(const Snapshot& snapshot, const PluginSnap& plugin, std::string_view query, unsigned chips);
// How many plugins hold each chip (shown only while it holds one or is on).
std::size_t chip_count(const Snapshot& snapshot, Chip chip);

// --- Sections and layout ----------------------------------------------------

struct SectionCounts {
    std::size_t plugins = 0;
    std::size_t attention = 0;   // ▲
    std::size_t cannot_load = 0; // ✕
    std::size_t withdrawn = 0;   // shield "!" (not kept)
    std::size_t harmful = 0;     // circle with a slash
    std::size_t waits_for_approval = 0;
};
SectionCounts section_counts(const Snapshot& snapshot, Origin origin);

// Settings of a plugin (module "") or a module, in the order to draw them:
// groups as in settings_order.hpp, the advanced ones apart.
struct SettingsLayout {
    std::vector<std::size_t> shown;     // indices into PluginSnap::settings
    std::vector<std::size_t> advanced;  // folded into "Advanced (n)"
};
SettingsLayout settings_layout(const PluginSnap& plugin, std::string_view module);

// Modules by group, in the order of each group's first module.
struct ModuleGroup {
    std::string name;  // "" for modules without a group
    std::vector<std::size_t> modules;  // indices into PluginSnap::modules
    std::size_t on = 0;                // saved
};
std::vector<ModuleGroup> module_groups(const PluginSnap& plugin);
// A plugin with more than 12 modules starts with its groups folded.
inline constexpr std::size_t kFoldGroupsAbove = 12;

}  // namespace anvil::ui
