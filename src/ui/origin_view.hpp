// Where a plugin comes from, drawn the same way in the Manager and the overlay
// (ADR 0016; docs/ui-guidelines.md §2-§5; docs/ui-design-system.md, "Origin
// card"): the origin card, and the pieces of the approval prompt and the zip
// install dialog around it (the name and version, the fact chips, the footer
// line, the Details fold and the buttons). The data comes from OriginFacts
// (plugin_model.hpp). Each app compiles this file with its own Dear ImGui.
#pragma once

#include "ui/forge_widgets.hpp"
#include "ui/plugin_model.hpp"
#include "ui/plugin_widgets.hpp"

#include <imgui.h>

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace anvil::ui {

// Where the card is drawn: its line and its checkbox depend on it. Overrule:
// the Manager's Load it anyway question of a plugin known to be harmful
// (ADR 0016 A4).
enum class OriginPlace { Prompt, Install, Detail, Overrule };

// A piece of a line: text, or a link when `url` is set.
struct Run {
    std::string text;
    std::string url;
};

// The card's words and look for one case, in the player's language.
struct OriginCard {
    OriginCase which = OriginCase::NoSource;
    Icon icon = Icon::NoSource;
    ImVec4 tone = kTextWeak;  // the icon's colour; the title stays `text`, the line `text_weak`
    std::string title;
    std::vector<Run> line;
    std::string reason;    // the list's reason, as the team wrote it; "" for none
    std::string checkbox;  // a blocked hash at a decision: what the player ticks first; "" for none
};
OriginCard origin_card(const OriginFacts& origin, OriginPlace place);

// A translated sentence with {0}, {1} ... as runs: the placeholders become the
// given links, the rest stays text.
std::vector<Run> runs_of(const std::string& sentence, const std::vector<Run>& links);
// An address as the card shows it: without "https://" and a trailing "/".
std::string shown_url(std::string_view url);

// Runs on lines as wide as the content region: text breaks at spaces and
// between CJK characters, a link never. Returns the link clicked, or "".
std::string draw_runs(const std::vector<Run>& runs, const ImVec4& text_color);

// The origin card. `ack` is the blocked hash's checkbox (may be null where the
// card has none). Returns the link clicked, or "".
std::string draw_origin_card(const char* id, const OriginFacts& origin, OriginPlace place, bool* ack = nullptr);

// The approval prompt and the zip install dialog decide on a few facts
// (ui-guidelines §5, "Plugins from mods"; design §14 and §15).
struct PluginPrompt {
    OriginPlace place = OriginPlace::Prompt;  // Prompt, Install or Overrule
    std::string above;        // the zip's file name, weak above the name; "" for none
    std::string name;
    std::string version;
    std::string old_version;  // an update: "2.3.0 → 2.4.0"; "" for none
    std::string byline;       // "by {authors} · from the mod {mod}" (prompt_byline)
    std::string note;         // a weak line under it ("Its settings and data stay."); "" for none
    OriginFacts origin;
    bool changes_game = false;
    std::size_t modules = 0;
    std::size_t hooks = 0;    // game hooks (symbols)
    std::vector<std::pair<std::string, std::string>> details;  // the Details fold: name, value
    // The footer line's sentence; "" for "Plugins run inside the game with full access to your PC."
    std::string footer;
};

// "by Fixture · from the mod Hello" or "by Fixture · from a zip" (`mod` ""), without
// "by" when there are no authors.
std::string prompt_byline(const std::string& authors, const std::string& mod);
// The Details fold's mod: "Hello (Workshop 3290499798)" or "Hello (local mod)".
std::string mod_detail(const std::string& mod, const std::string& workshop_id);
// The chips of a prompt: whether it changes the game, as a fact where the team
// stands behind it (team_backs_claims) and as "its own claim" elsewhere, its
// modules and game hooks.
std::vector<FactChip> prompt_chips(const PluginPrompt& prompt);

// Its top: the name and version, the byline and the origin card. A banner that
// stays under the card (impersonation, "Anvil would still skip it") comes after
// it, then draw_prompt_bottom. Returns the link clicked, or "".
std::string draw_prompt_top(const PluginPrompt& prompt, bool* ack);
// The chips, the footer line and the Details fold.
void draw_prompt_bottom(const PluginPrompt& prompt);
// The footer line: a PC and "Plugins run inside the game with full access to your PC.",
// or `text` in its place.
void footer_line(const std::string& text = {});
// [Cancel] [Approve], or [Cancel] [Approve anyway] (danger, Cancel the primary)
// when the team advises against it, [Cancel] [Load anyway] for Overrule; for a
// hash known to be harmful the action waits for `ack`. `enabled` false
// disables the action (nothing can change now).
DialogAnswer prompt_buttons(const PluginPrompt& prompt, bool ack, bool enabled);

// The "Needs a look" strip's icon of an item (ui-design-system.md, "Pill strip").
Icon look_icon(LookItem::Why why);
ImVec4 look_color(LookItem::Why why);

}  // namespace anvil::ui
