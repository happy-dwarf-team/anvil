// The Plugins tab as the Manager and the overlay both draw it (ADR 0013,
// point 9; docs/ui-guidelines.md §5): the list with its search and filters,
// the selected plugin's detail with its modules and settings, and the
// confirmations. The rules come from the view model (plugin_model.hpp); what
// differs between the apps (how a value is edited and written, what else a
// plugin's detail says) comes from a PluginsHost. Each app compiles this file
// with its own Dear ImGui.
#pragma once

#include "ui/forge_widgets.hpp"
#include "ui/origin_view.hpp"
#include "ui/plugin_model.hpp"

#include <imgui.h>

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace anvil::ui {

// The list entry's second line in the player's words, and its colour.
std::string entry_line(const EntryLine& line);
ImVec4 entry_color(const EntryLine& line);
// "Where it runs" in a sentence, naming each kept-out mode once.
std::string where_sentence(const Switches& switches, const Offers& offers);
std::string switch_word(bool on);
// A yes/no setting's label after its toggle, in a host's draw_setting_control:
// it wraps under itself where the row needs its first line for the notes.
void setting_label(const std::string& label);
std::string allow_word(bool on);
// ADR 0015: an option of a profile selector as the player reads it:
// "Automatic (<the profile it gives>)", "Custom", or the profile's `label`.
std::string profile_option_label(const PluginSnap& plugin, const std::string& name, const std::string& label);

// What the From mods section page shows of the opt-in.
struct ListOptIn {
    bool on = false;
    std::string refusal;       // why the switch cannot change now; "" when it can
    std::size_t approved = 0;  // plugins the list approved: turning it off asks first
    std::size_t mods = 0;      // the mods the section's plugins come from
    std::string copy_line;     // the copy of the list in use ("The team's list: from GitHub, today 18:02.")
    bool copy_warning = false;
};

// What the team's list did at this start, for the lines under the strip.
struct ListNews {
    std::vector<std::string> approved;  // plugin ids the list approved at this start
    bool failed = false;  // the opt-in's request brought no list: it approved nothing
    bool in_game = false;  // the overlay: "They load after a restart."
};

class PluginsHost {
public:
    virtual ~PluginsHost() = default;

    // Nothing can be changed now (the Manager while the game runs).
    virtual bool read_only() const = 0;
    // Writes the edits; the host refreshes its snapshot as it needs. After a
    // refusal it stops or goes on as `on_refusal` says (apply_in_order).
    virtual void apply(const std::vector<Edit>& edits, OnRefusal on_refusal) = 0;
    // The plugin's plugin.toml was read: its switch, modules and settings can be drawn.
    virtual bool known(std::size_t plugin) const = 0;
    // Why the plugin's own switch cannot change here; "" when it can.
    virtual std::string switch_refusal(std::size_t /*plugin*/) const { return {}; }
    // The setting's control, labelled; it writes through apply() or on its own.
    virtual void draw_setting_control(std::size_t plugin, std::size_t setting, bool disabled) = 0;
    // A value of the setting (as the snapshot holds it) as the player reads it.
    virtual std::string shown_value(std::size_t plugin, std::size_t setting, const std::string& value) const = 0;
    // The overlay: the game runs, so a row says what is in effect in it.
    virtual bool in_game() const { return false; }

    // Parts of the detail only the app knows, in their place: buttons after
    // Reset in the header; facts under the header (authors, the mod, the
    // approval line); under the origin card where a plugin from a mod stands
    // (draw_mod_approval); notes after the description (problems, updates).
    // draw_header_buttons draws them on one line, without a SameLine before the first;
    // header_buttons_width is that line's width, so the switch keeps its place.
    virtual bool has_header_buttons(std::size_t /*plugin*/) const { return false; }
    virtual float header_buttons_width(std::size_t /*plugin*/) const { return 0; }
    virtual void draw_header_buttons(std::size_t /*plugin*/) {}
    virtual void draw_facts(std::size_t /*plugin*/) {}
    virtual void draw_approval(std::size_t /*plugin*/) {}
    virtual void draw_notes(std::size_t /*plugin*/) {}
    // A section without plugins is shown when this says so (the playset's warnings);
    // its note goes under its header.
    virtual bool show_empty_section(Origin /*origin*/) const { return false; }
    virtual void draw_section_note(Origin /*origin*/, const SectionCounts& /*counts*/) {}
    // A link of the origin card was clicked (a repository, a commit, the author's address).
    virtual void open_link(const std::string& /*url*/) {}

    // The team's warnings in the detail (design §15, "The detail"; #644 points
    // 8, 11, 15): Revoke of a plugin from a mod (the host asks and revokes), Keep
    // using it (the host records the hash in withdrawn-kept.txt), and a local
    // plugin's actions besides Disable, which the view writes as a switch edit
    // (the Manager's Update and Remove..., the overlay's line about the Manager).
    virtual bool can_revoke(std::size_t /*plugin*/) const { return false; }
    virtual void ask_revoke(std::size_t /*plugin*/) {}
    virtual void keep_withdrawn(std::size_t /*plugin*/, const std::string& /*hash*/) {}
    virtual std::string disable_label() const;  // "Disable"
    virtual void draw_local_actions(std::size_t /*plugin*/) {}
    // A hold on the copy that loads (ADR 0016 A4): the Manager overrules it
    // (Load it anyway... and Stop loading it, drawn by draw_hold_action); the
    // overlay never does.
    virtual bool overrules_holds() const { return false; }
    virtual void draw_hold_action(std::size_t /*plugin*/) {}
    // What a revocation just did, where the player clicked: drawn under the origin
    // card whether or not a warning stays (the overlay's [Later] [Restart game...]).
    virtual void draw_revoked(std::size_t /*plugin*/) {}

    // Approve from the team's list (ADR 0016 points 17-24; design §15, "The From
    // mods section page"): the switch's state, or nullopt where the app has no
    // section page. set_list_opt_in writes the switch after its confirmation.
    virtual std::optional<ListOptIn> list_opt_in() const;
    virtual void set_list_opt_in(bool /*on*/) {}
};

// "Approved by you · 2026-11-09" or "Approved by the team's list · 2026-11-09", with
// "● loads at the next start" when it waits for it.
void approval_line(const std::string& date, bool next_start, bool by_list = false);

// After the player approved a listed version with the opt-in off (design §14):
// "✓ Bellows 2.4.0 approved. ..." and "Next time, skip this? ..." with
// [Turn it on...] and [Not now], where the player clicked.
enum class OfferAnswer { None, TurnOn, NotNow };
OfferAnswer draw_approved_offer(const std::string& name, const std::string& version, const std::string& plugin_name,
                                bool in_game);

// A plugin from a mod: where its approval stands, as both apps draw it in the
// detail under the origin card (ui-guidelines §5, "Plugins from mods"; design
// §15, "The detail"). Waiting or not loading: a banner in `tone` with
// [Approve...] inside it; an approval: the text button "Revoke approval...".
struct ModApproval {
    bool shown = false;               // false: nothing to say (approved, and it loads)
    Tone tone = Tone::Warn;
    std::string state;                // "Waits for your approval. It doesn't load yet."
    std::vector<std::string> details; // only what the state does not already say
    bool can_approve = false;
    bool can_revoke = false;
    bool disabled = false;
};
enum class ModAction { None, Approve, Revoke };
ModAction draw_mod_approval(const ModApproval& approval);
// What waits, in the player's words: "Waits for your approval. It doesn't load yet." or
// "Update 2.4.0 waits for you. 2.3.0 runs until then."
std::string waits_text(const std::string& update, const std::string& running);
// The Revoke confirmation's question: "It won't load from the next start, and
// neither will Anvil Map, which needs it." (`needed_by`: plugin ids).
std::string revoke_question(const Snapshot& model, const std::vector<std::string>& needed_by);

// A question before edits or another action (ui-guidelines §4). With
// `prompt`, it is the approval prompt (the overlay's confirmation): the card,
// the chips, the footer and Details instead of the lines, and the button that
// the prompt's origin asks for.
struct Confirm {
    std::string title;
    std::string button;
    ActStyle style = ActStyle::Primary;  // Danger for Revoke
    std::vector<std::string> lines;      // with a prompt: banners under its card ("Anvil would still skip it")
    std::vector<std::string> notes;      // weak lines under them
    std::optional<PluginPrompt> prompt;
    std::vector<Edit> edits;
    OnRefusal on_refusal = OnRefusal::Stop;  // GoOn for a reset; a chain stops
    std::function<void()> action;  // instead of the edits (the Manager's Remove)
    std::function<void(PluginsHost&)> host_action;  // instead of both, with the host of that frame
    // Rows with an icon each, above the lines (the opt-in's confirmation), and
    // the "(?)" after the notes; both empty for most questions.
    std::vector<std::pair<Icon, std::string>> rows;
    std::string notes_help;
};

// The confirmations of the opt-in (design §15, "Confirmations"): turning it on
// always asks; turning it off asks when the list approved `approved` plugins.
Confirm list_on_confirm();
Confirm list_off_confirm(std::size_t approved);

// The weak warning line above the list after a `schema` bump this Anvil cannot
// read (design §15): "The team's list needs a newer Anvil. ..."; `newest` is the
// newest date of the copy in hand (list_origin.hpp, newest_date).
void draw_schema_line(const std::string& newest);

// The Keep using it... confirmation of a version withdrawn for a security
// problem (design §15, "Confirmations"): Cancel the primary, "Keep it" a danger button.
Confirm keep_confirm(const PluginSnap& plugin, std::size_t index, const std::string& hash);

class PluginsTab {
public:
    // The selection, the search and the chips stay while the app is open.
    std::string selected;
    std::string find;
    unsigned chips = 0;

    // The "Needs a look" strip: a pill per plugin the player should act on.
    void draw_needs_look(const Snapshot& model);
    // "n change(s) wait for the next start. [Undo them]".
    void draw_pending(const Snapshot& model, PluginsHost& host);
    // Under the strip (design §15): after a failed request of the opt-in, "Couldn't
    // download the team's list, so it approved nothing."; what the list approved at
    // this start (the names select); and, with the opt-in off, the offer of it.
    void draw_list_lines(const Snapshot& model, PluginsHost& host, const ListNews& news);

    // The From mods section page's key in `selected` ('#' is in no plugin id).
    static constexpr const char* kModsPage = "#mods";
    // The list and the detail side by side, filling the rest of the window.
    void draw_panes(const Snapshot& model, PluginsHost& host);
    // Once per frame, where the app draws its modals.
    void draw_confirm(PluginsHost& host);

    void ask(Confirm confirm);
    void ask_edits(const Snapshot& model, const PluginsHost& host, std::string title, std::string button, std::vector<Edit> edits);
    void ask_turn_on(const Snapshot& model, const Chain& chain);

private:
    void draw_list(const Snapshot& model, PluginsHost& host);
    void draw_detail(const Snapshot& model, std::size_t i, PluginsHost& host);
    void draw_mods_page(const Snapshot& model, PluginsHost& host, const ListOptIn& opt_in);
    // The From mods header's "{shield} on >" or "off >", at the right of the row.
    void draw_mods_page_link(const ListOptIn& opt_in, float right);
    // The team's warning's actions under the origin card (warned_origin).
    void draw_warning(const Snapshot& model, std::size_t i, PluginsHost& host);
    void draw_where(const Snapshot& model, std::size_t i, std::string_view module, const Switches& saved, const Offers& offers,
                    bool without_off, bool disabled, PluginsHost& host);
    // `settings_shown_only`: the module's settings are another entry's to change (settings_read_only).
    void draw_module(const Snapshot& model, std::size_t i, std::size_t m, bool disabled, bool settings_shown_only, PluginsHost& host);
    void draw_settings_of(const Snapshot& model, std::size_t i, std::string_view module, bool disabled, PluginsHost& host);
    void draw_setting(const Snapshot& model, std::size_t i, std::size_t s, bool disabled, PluginsHost& host);

    std::optional<Confirm> confirm_;
    bool open_confirm_ = false;
    bool confirm_ack_ = false;  // the prompt's checkbox of a blocked hash
    float toggle_left_ = 0;  // the plugin's toggle, in screen x: the modules' toggles line up under it
};

}  // namespace anvil::ui
