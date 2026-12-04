// Where a plugin comes from (origin_view.hpp): the origin card and the pieces
// of the approval prompt and the zip install dialog, for both apps.
#include "ui/origin_view.hpp"

#include "i18n/translate.hpp"
#include "ui/line_breaks.hpp"
#include "ui/text_wrap.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace anvil::ui {

namespace {

using i18n::N_;
using i18n::tr;
using i18n::trf;
using i18n::trn;

void weak_wrapped(const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, kTextWeak);
    text_wrapped(text);
    ImGui::PopStyleColor();
}

// The pieces a line may break between: text up to and with a space, or a CJK
// character on its own (with the marks that may not start a line after it).
std::vector<std::string> break_units(const std::string& text) {
    std::vector<std::string> units;
    std::string current;
    uint32_t previous = 0;
    for (size_t i = 0; i < text.size();) {
        size_t length = 1;
        const uint32_t c = utf8_at(text, i, length);
        const bool cjk_break = (breaks_anywhere(c) || breaks_anywhere(previous)) && !no_line_start(c) && !no_line_end(previous);
        if (cjk_break && !current.empty()) {
            units.push_back(std::move(current));
            current.clear();
        }
        current.append(text, i, length);
        if (c == ' ') {
            units.push_back(std::move(current));
            current.clear();
        }
        previous = c;
        i += length;
    }
    if (!current.empty()) units.push_back(std::move(current));
    return units;
}

float trimmed_width(const std::string& unit) {
    size_t end = unit.size();
    while (end > 0 && unit[end - 1] == ' ') --end;
    return ImGui::CalcTextSize(unit.data(), unit.data() + end).x;
}

const char* withdrawn_title(WithdrawalKind kind) {
    switch (kind) {
        case WithdrawalKind::Security: return tr("Withdrawn from the team's list · security problem");
        case WithdrawalKind::Crash: return tr("Withdrawn from the team's list · crashes the game");
        case WithdrawalKind::Gameplay: return tr("Withdrawn from the team's list · breaks the game");
        case WithdrawalKind::Other: break;
    }
    return tr("Withdrawn from the team's list");
}

const char* kept_title(WithdrawalKind kind) {
    switch (kind) {
        case WithdrawalKind::Security: return tr("Withdrawn · security problem · you kept it");
        case WithdrawalKind::Crash: return tr("Withdrawn · crashes the game · you kept it");
        case WithdrawalKind::Gameplay: return tr("Withdrawn · breaks the game · you kept it");
        case WithdrawalKind::Other: break;
    }
    return tr("Withdrawn · you kept it");
}

}  // namespace

std::string shown_url(std::string_view url) {
    if (url.starts_with("https://")) url.remove_prefix(8);
    while (url.ends_with('/')) url.remove_suffix(1);
    return std::string(url);
}

std::vector<Run> runs_of(const std::string& sentence, const std::vector<Run>& links) {
    std::vector<Run> out;
    std::string text;
    for (size_t i = 0; i < sentence.size(); ++i) {
        if (sentence[i] == '{' && i + 2 < sentence.size() && sentence[i + 1] >= '0' && sentence[i + 1] <= '9' && sentence[i + 2] == '}') {
            const size_t n = static_cast<size_t>(sentence[i + 1] - '0');
            if (n < links.size()) {
                // A link without text (no commit) leaves nothing, and the text around it stays one run.
                if (!links[n].text.empty()) {
                    if (!text.empty()) out.push_back(Run{std::move(text), {}});
                    text.clear();
                    out.push_back(links[n]);
                }
                i += 2;
                continue;
            }
        }
        text += sentence[i];
    }
    if (!text.empty()) out.push_back(Run{std::move(text), {}});
    return out;
}

OriginCard origin_card(const OriginFacts& o, OriginPlace place) {
    OriginCard c;
    c.which = origin_case(o);
    const bool prompt = place == OriginPlace::Prompt, install = place == OriginPlace::Install;
    const bool overrule = place == OriginPlace::Overrule;
    const auto code_links = [&] {
        std::vector<Run> links{Run{repository_name(o.repository), o.repository}};
        if (!o.commit.empty()) {
            std::string at = o.repository;
            while (at.ends_with('/')) at.pop_back();
            links.push_back(Run{"@" + short_commit(o.commit), at + "/tree/" + o.commit});
        } else {
            links.push_back(Run{});
        }
        return links;
    };
    switch (c.which) {
        case OriginCase::Listed:
            c.icon = Icon::Listed;
            c.tone = kGood;
            c.title = tr("On the Anvil team's list");
            c.line = runs_of(o.basis == ListBasis::Baseline ? tr("One of the team's own plugins. Code: {0} {1}")
                                                            : tr("The team read the code of this exact version. Code: {0} {1}"),
                             code_links());
            break;
        case OriginCase::Declared:
            c.icon = Icon::Link;
            c.title = tr("Not on the team's list");
            c.line = runs_of(tr("The author links to {0}, but nobody has checked it."), {Run{shown_url(o.repository), o.repository}});
            break;
        case OriginCase::NoSource:
            c.icon = Icon::NoSource;
            c.tone = kWarn;
            c.title = tr("No source code");
            c.line = {Run{prompt    ? tr("Nobody can check what this plugin does. Only approve it if you trust where you got it.")
                          : install ? tr("Nobody can check what this plugin does. Only install it if you trust where you got it.")
                                    : tr("Nobody can check what this plugin does."),
                          {}}};
            break;
        case OriginCase::Withdrawn:
            c.icon = o.withdrawn->harmful ? Icon::Harmful : Icon::Withdrawn;
            c.tone = o.withdrawn->kind == WithdrawalKind::Security ? kBad : kWarn;
            // Withdrawn for malice (ADR 0016 A1): harmful, as a block is.
            c.title = o.withdrawn->harmful ? tr("Known to be harmful") : withdrawn_title(o.withdrawn->kind);
            c.line = {Run{trf(prompt    ? N_("The Anvil team pulled this version on {0}. We don't recommend approving it.")
                              : install ? N_("The Anvil team pulled this version on {0}. We don't recommend installing it.")
                                        : N_("The Anvil team pulled this version on {0}."),
                              {o.withdrawn->date}),
                          {}}};
            c.reason = o.withdrawn->reason;
            if (o.withdrawn->harmful && prompt) c.checkbox = tr("I know it's harmful and want to approve it anyway");
            if (o.withdrawn->harmful && install) c.checkbox = tr("I know it's harmful and want to install it anyway");
            if (o.withdrawn->harmful && overrule) c.checkbox = tr("I know it's harmful and want to load it anyway");
            break;
        case OriginCase::WithdrawnKept:
            c.icon = Icon::Withdrawn;
            c.title = kept_title(o.withdrawn->kind);
            c.line = {Run{tr("No more reminders at start."), {}}};
            c.reason = o.withdrawn->reason;
            break;
        case OriginCase::Blocked:
            c.icon = Icon::Harmful;
            c.tone = kBad;
            c.title = tr("Known to be harmful");
            c.line = {Run{trf("Never on the Anvil team's list. Flagged on {0}.", {o.blocked->date}), {}}};
            c.reason = o.blocked->reason;
            if (prompt) c.checkbox = tr("I know it's harmful and want to approve it anyway");
            if (install) c.checkbox = tr("I know it's harmful and want to install it anyway");
            if (overrule) c.checkbox = tr("I know it's harmful and want to load it anyway");
            break;
        case OriginCase::UpdateNotListed:
            c.icon = Icon::Clock;
            c.tone = kInfo;
            c.title = tr("Not on the team's list yet");
            c.line = {Run{trf("{0} keeps running until the team lists {1}, or until you approve it yourself.",
                              {o.keeps_running, o.update_not_listed}),
                          {}}};
            break;
        case OriginCase::Standard:
            c.icon = Icon::Anvil;
            c.title = tr("Part of Anvil");
            c.line = {Run{tr("Comes with Anvil itself."), {}}};
            break;
    }
    return c;
}

std::string draw_runs(const std::vector<Run>& runs, const ImVec4& text_color) {
    std::string clicked;
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    bool first = true;
    const auto place = [&](float width) {
        if (first) {
            first = false;
            return;
        }
        const float end = ImGui::GetItemRectMax().x;
        if (end + width <= right) ImGui::SameLine(0.0f, 0.0f);
    };
    int link = 0;
    for (const Run& run : runs) {
        if (!run.url.empty()) {
            place(ImGui::CalcTextSize(run.text.c_str()).x);
            ImGui::PushID(link++);
            if (ImGui::TextLink(run.text.c_str())) clicked = run.url;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", run.url.c_str());
            ImGui::PopID();
            continue;
        }
        ImGui::PushStyleColor(ImGuiCol_Text, text_color);
        for (const std::string& unit : break_units(run.text)) {
            place(trimmed_width(unit));
            ImGui::TextUnformatted(unit.data(), unit.data() + unit.size());
        }
        ImGui::PopStyleColor();
    }
    return clicked;
}

std::string draw_origin_card(const char* id, const OriginFacts& origin, OriginPlace place, bool* ack) {
    const OriginCard c = origin_card(origin, place);
    begin_card(id);
    const float line = ImGui::GetTextLineHeight();
    draw_icon(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), line, c.icon, ImGui::GetColorU32(c.tone));
    const float indent = line + ImGui::GetStyle().ItemInnerSpacing.x * 2;
    ImGui::Indent(indent);
    strong_wrapped(c.title.c_str());
    const std::string clicked = draw_runs(c.line, kTextWeak);
    if (!c.reason.empty()) {
        // The team's reason as a short quote: a `line` bar at its left.
        const float bar = std::max(2.0f, std::round(3.0f * ImGui::GetFontSize() / 17.0f));
        const float gap = std::round(ImGui::GetFontSize() * 0.5f);
        ImGui::Dummy(ImVec2(0, ImGui::GetStyle().ItemSpacing.y * 0.5f));
        const ImVec2 top = ImGui::GetCursorScreenPos();
        ImGui::Indent(bar + gap);
        text_wrapped(c.reason);
        ImGui::Unindent(bar + gap);
        ImGui::GetWindowDrawList()->AddRectFilled(top, ImVec2(top.x + bar, ImGui::GetItemRectMax().y), ImGui::GetColorU32(kLine));
    }
    if (!c.checkbox.empty() && ack != nullptr) {
        ImGui::Spacing();
        checkbox(c.checkbox.c_str(), ack);
    }
    ImGui::Unindent(indent);
    end_card();
    return clicked;
}

std::string prompt_byline(const std::string& authors, const std::string& mod) {
    if (authors.empty()) return mod.empty() ? std::string(tr("from a zip")) : trf("from the mod {0}", {mod});
    return mod.empty() ? trf("by {0} · from a zip", {authors}) : trf("by {0} · from the mod {1}", {authors, mod});
}

std::string mod_detail(const std::string& mod, const std::string& workshop_id) {
    return workshop_id.empty() ? trf("{0} (local mod)", {mod}) : trf("{0} (Workshop {1})", {mod, workshop_id});
}

std::vector<FactChip> prompt_chips(const PluginPrompt& p) {
    std::vector<FactChip> chips;
    // Whose statement it is: the team's for a listed version or a plugin of
    // Anvil's, else the plugin's own claim, which nobody checked.
    const bool backed = team_backs_claims(p.origin);
    if (p.changes_game) {
        chips.push_back(FactChip{backed ? tr("Changes the game") : tr("Its own claim: changes the game"), true,
                                 tr("Kept out of ironman and multiplayer unless you allow it there.")});
    } else if (backed) {
        chips.push_back(FactChip{tr("Doesn't change the game"), false, {}});
    } else {
        chips.push_back(FactChip{tr("Its own claim: doesn't change the game"), false,
                                 tr("Nobody has checked this. Anvil doesn't keep it out of ironman and multiplayer.")});
    }
    if (p.modules > 0) chips.push_back(FactChip{trn("{0} module|{0} modules", static_cast<long long>(p.modules)), false, {}});
    if (p.hooks > 0) {
        chips.push_back(FactChip{trn("{0} game hook|{0} game hooks", static_cast<long long>(p.hooks)), false,
                                 tr("Places in the game's code it hooks (symbols.toml)")});
    }
    return chips;
}

std::string draw_prompt_top(const PluginPrompt& p, bool* ack) {
    if (!p.above.empty()) weak_wrapped(p.above);
    const std::string version = p.old_version.empty() ? p.version : p.old_version + " \xE2\x86\x92 " + p.version;
    ImFont* font = g_title_font;
    ImGui::PushFont(font, font != nullptr ? font->LegacySize : ImGui::GetFontSize() * 1.18f);
    text_wrapped(p.name + " " + version);
    ImGui::PopFont();
    if (!p.byline.empty()) weak_wrapped(p.byline);
    if (!p.note.empty()) weak_wrapped(p.note);
    ImGui::Spacing();
    return draw_origin_card("origin", p.origin, p.place, ack);
}

void footer_line(const std::string& text) {
    const float line = ImGui::GetTextLineHeight();
    draw_icon(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), line, Icon::Pc, ImGui::GetColorU32(kTextWeak));
    const float indent = line + ImGui::GetStyle().ItemInnerSpacing.x * 2;
    ImGui::Indent(indent);
    weak_wrapped(text.empty() ? std::string(tr("Plugins run inside the game with full access to your PC.")) : text);
    ImGui::Unindent(indent);
}

void draw_prompt_bottom(const PluginPrompt& p) {
    ImGui::Spacing();
    fact_chips(prompt_chips(p));
    ImGui::Spacing();
    footer_line(p.footer);
    if (!p.details.empty() && begin_fold((std::string(tr("Details")) + "###details").c_str())) {
        if (begin_facts("details-facts")) {
            for (const auto& [name, value] : p.details) fact(name.c_str(), value);
            end_facts();
        }
    }
}

DialogAnswer prompt_buttons(const PluginPrompt& p, bool ack, bool enabled) {
    const bool against = advises_against(p.origin) || p.place == OriginPlace::Overrule;
    const bool install = p.place == OriginPlace::Install;
    const char* action = p.place == OriginPlace::Overrule ? tr("Load anyway")
                         : against ? (install ? tr("Install anyway") : tr("Approve anyway"))
                                   : (install ? tr("Install") : tr("Approve"));
    return dialog_row(tr("Cancel"), action, against ? ActStyle::Danger : ActStyle::Primary,
                      enabled && (!known_harmful(p.origin) || ack));
}

Icon look_icon(LookItem::Why why) {
    switch (why) {
        case LookItem::Why::Harmful: return Icon::Harmful;
        case LookItem::Why::WithdrawnSecurity:
        case LookItem::Why::Withdrawn: return Icon::Withdrawn;
        case LookItem::Why::Waits: break;
    }
    return Icon::Clock;
}

ImVec4 look_color(LookItem::Why why) {
    return why == LookItem::Why::Harmful || why == LookItem::Why::WithdrawnSecurity ? kBad : kWarn;
}

}  // namespace anvil::ui
