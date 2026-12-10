// The host logic of the Plugins tab that the Manager and the overlay share
// (ADR 0013 point 9): what the detail of a plugin from a mod says and asks.
// Each app gives the facts it has of the plugin (ModEntry: the overlay from
// anvil.control's rows, the Manager from the folder's report) and carries out
// what the player confirmed; the rules, the questions and the words are here.
// Each app compiles this file beside plugins_view.cpp.
#pragma once

#include "ui/plugin_facts.hpp"
#include "ui/plugins_view.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace anvil::ui {

// A plugin from a mod as either app knows it.
struct ModEntry {
    std::string id, mod, workshop_id, authors;
    std::string version;           // of the files in the mod
    std::string approved_version;  // "" for none
    std::string hash;              // of the files in the mod
    ModState state = ModState::Pending;
    // The approved copy runs (the overlay), or the next start's plan loads it (the Manager).
    bool loads = false;
    // The Manager: why the plan leaves an approved copy out, in the player's words; "" when it loads.
    std::string not_loading;
    // The overlay: the player's decisions in this game, in effect from the next start.
    bool approved_next = false;
    bool revoked_next = false;
    bool approval = false;       // trust.toml approves it for this mod
    std::string approved_date;   // as trust.toml writes it; the line shows its day
    bool copy_missing = false;   // the Manager: the next start makes the approved copy first
    std::string reason;          // why it does not load or cannot be approved; "" for none
    std::string others;          // the other mods with this id, joined; "" for none
    std::vector<std::string> problems;  // the Manager: what `anvil check` finds in the offered files
    bool can_approve = false;
    bool can_revoke = false;
    // The id of the listed plugin it presents itself as from another Workshop
    // item (imitated_listed, list_origin.hpp); "" for none.
    std::string imitates;
    // The approval prompt's chips.
    bool changes_game = false;
    std::size_t modules = 0;
    std::size_t hooks = 0;
};

// The state of a plugin from a mod as the banner under its origin card says it
// when it neither waits nor loads. `in_game`: the overlay's words, which know
// what runs and what the player decided in this game; else the Manager's,
// which say what the next start does.
std::string mod_state_text(const ModEntry& mod, bool in_game);

// Where the approval stands, for draw_mod_approval.
ModApproval mod_approval(const ModEntry& mod, const PluginSnap& plugin, bool read_only, bool in_game);

// The line under the byline: nullopt for none.
struct ApprovalLine {
    std::string date;  // "2026-11-09"; "" for an approval made in this game
    bool next_start = false;
    bool by_list = false;
    bool operator==(const ApprovalLine&) const = default;
};
std::optional<ApprovalLine> mod_approval_line(const ModEntry& mod, const PluginSnap& plugin);

// The approval prompt of a plugin from a mod (design §14): its title, the card,
// the chips and Details, and under the card the banner of a plugin that
// presents itself as a listed one (ModEntry::imitates). The app adds its
// action, and the banners only it can know of (Confirm::lines).
// imitation_text is that banner's sentence; a mod that is not from the
// Workshop (`local_mod`: GOG, a hand copy, an author's own build) gets one
// that does not speak of a Workshop item.
std::string imitation_text(const std::string& listed_id, bool local_mod);
Confirm approve_confirm(const ModEntry& mod, const std::string& name, const OriginFacts& origin);
// After an approval by hand: the plugin's card offers the opt-in when the
// team's list would have approved this version and the opt-in is off.
bool offers_list(bool list_on, const OriginFacts& origin);

// The Revoke question. `declined`: the team does not warn about this version,
// so the revocation is the player's refusal and the list does not approve the
// plugin from this mod again (ADR 0016 point 19); the note says so with the opt-in on.
struct RevokeQuestion {
    Confirm confirm;  // without its action
    bool declined = false;
};
RevokeQuestion revoke_question_of(const Snapshot& model, std::size_t plugin, bool list_on);

// The parts of a host that both apps had written once each. An app's host
// derives from it and gives the facts and the actions.
class ModsHost : public PluginsHost {
public:
    void draw_facts(std::size_t plugin) final;
    void draw_approval(std::size_t plugin) final;
    bool can_revoke(std::size_t plugin) const final;
    void ask_revoke(std::size_t plugin) final;
    void draw_revoked(std::size_t plugin) final;

protected:
    virtual const Snapshot& model() const = 0;
    virtual PluginsTab& tab() = 0;
    // nullopt: a plugin of anvil/plugins.
    virtual std::optional<ModEntry> mod_entry(std::size_t plugin) const = 0;
    // The facts line of a plugin of anvil/plugins: "id {0}" or "id {0}, by {1}".
    struct LocalFacts {
        bool shown = true;
        std::string authors;
    };
    virtual LocalFacts local_facts(std::size_t /*plugin*/) const { return {}; }
    // Approve from the team's list is on; and whether this app can turn it on.
    virtual bool list_on() const = 0;
    virtual bool has_list_switch() const { return true; }
    // [Approve...] was clicked: the app shows `question` (it has no action yet)
    // in its dialog and approves on a yes. `offer`: offers_list.
    virtual void ask_approve(std::size_t plugin, const ModEntry& mod, Confirm question, bool offer) = 0;
    // What a yes to the Revoke question runs.
    virtual std::function<void()> revoke_action(std::size_t plugin, bool declined) = 0;
    // The offer of the opt-in on a plugin's card: its plugin id ("" for none) and version.
    virtual std::string& offer_id() = 0;
    virtual const std::string& offer_version() const = 0;
    // What a revocation just did, where the player clicked: each app's banner.
    virtual void draw_revoked_result(std::size_t /*plugin*/) {}
};

}  // namespace anvil::ui
