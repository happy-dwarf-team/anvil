// The components of Forge (docs/ui-design-system.md, "Components") that every
// view of the Manager and the overlay shares beyond the Plugins tab's own
// controls (plugin_widgets.hpp): banners, text buttons, tags, chips, cards,
// facts, state rows, list rows, checkboxes, titles, the monospace text, the
// code view and the dialog's frame. A view draws a state, an action or a
// dialog with these, not with its own colours and spacings.
#pragma once

#include "ui/imgui_colors.hpp"
#include "ui/plugin_widgets.hpp"
#include "ui/text_wrap.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::ui {

// The type scale (docs/ui-forge-2.md §4): four sizes, as factors of the body's 19 px.
inline constexpr float kTitleScale = 29.0f / 19.0f;    // a page's title, a card's headline
inline constexpr float kHeadingScale = 21.0f / 19.0f;  // the title of a card or a section
inline constexpr float kMetaScale = 16.0f / 19.0f;     // second lines, descriptions, tags, hints

inline float body_size() { return g_body_size > 0.0f ? g_body_size : ImGui::GetFontSize(); }
inline float title_size() { return std::round(body_size() * kTitleScale); }
inline float heading_size() { return std::round(body_size() * kHeadingScale); }
inline float meta_size() { return std::round(body_size() * kMetaScale); }

// Text in the meta size between these two: a second line, a hint. The colour is the caller's.
inline void begin_meta() { ImGui::PushFont(nullptr, meta_size()); }
inline void end_meta() { ImGui::PopFont(); }

// The four states a banner or a state row says (docs/ui-guidelines.md §3).
enum class Tone { Good, Warn, Bad, Info };

inline ImVec4 tone_color(Tone tone) {
    switch (tone) {
        case Tone::Good: return kGood;
        case Tone::Warn: return kWarn;
        case Tone::Bad: return kBad;
        case Tone::Info: return kInfo;
    }
    return kText;
}

// Each tone's glyph: a shape of its own, so the state reads without its colour.
inline void tone_glyph(ImDrawList* draw, ImVec2 at, float size, Tone tone) {
    switch (tone) {
        case Tone::Good: draw_glyph(draw, at, size, Glyph::On); break;
        case Tone::Warn: draw_glyph(draw, at, size, Glyph::Attention); break;
        case Tone::Bad: draw_glyph(draw, at, size, Glyph::CannotLoad); break;
        case Tone::Info: draw_pending_dot(draw, ImVec2(at.x + size * 0.5f, at.y + size * 0.5f), size * 0.22f); break;
    }
}

inline float button_width(const char* label) {
    return ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2;
}

// A view's or a dialog's title: semibold, the page title's size (29 px).
inline void title(const char* text) {
    ImGui::PushFont(g_title_font, title_size());
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, ImGui::GetStyle().ItemSpacing.y));
}

// The title of a card or a section: semibold, the heading's size (21 px).
inline void heading(const char* text) {
    ImGui::PushFont(g_title_font, heading_size());
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

// A section label: weak semibold text with a hairline to the right edge.
inline void section(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, kTextWeak);
    if (g_title_font != nullptr) ImGui::PushFont(g_title_font, ImGui::GetFontSize());
    ImGui::SeparatorText(text);
    if (g_title_font != nullptr) ImGui::PopFont();
    ImGui::PopStyleColor();
}

// A name in semibold at the text's size: a list entry's or a card's.
inline void strong(const char* text) {
    if (g_title_font != nullptr) ImGui::PushFont(g_title_font, ImGui::GetFontSize());
    ImGui::TextUnformatted(text);
    if (g_title_font != nullptr) ImGui::PopFont();
}

// The same, wrapped at `wrap_x` (text_wrapped_at's meaning: window-local x, 0
// for the end of the content region): a notice's title, short of its close button.
inline void strong_wrapped(const char* text, float wrap_x = 0.0f) {
    if (g_title_font != nullptr) ImGui::PushFont(g_title_font, ImGui::GetFontSize());
    text_wrapped_at(text, wrap_x);
    if (g_title_font != nullptr) ImGui::PopFont();
}

// Text drawn at `at` without an item, in `font` at the text's size, cut with
// "…" where it would pass `max_x` (a list row's second line); its width, and
// in `cut` whether it was cut.
inline float draw_text_fit(ImDrawList* draw, ImFont* font, ImVec2 at, float max_x, ImU32 color, std::string_view text,
                           bool* cut = nullptr) {
    const float size = ImGui::GetFontSize();
    const auto measure = [&](std::string_view t) { return font->CalcTextSizeA(size, FLT_MAX, 0.0f, t.data(), t.data() + t.size()).x; };
    const float room = max_x - at.x;
    const float full = measure(text);
    if (cut != nullptr) *cut = full > room;
    if (full <= room) {
        draw->AddText(font, size, at, color, text.data(), text.data() + text.size());
        return full;
    }
    constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
    const float ellipsis = measure(kEllipsis);
    size_t end = 0;
    float width = 0;
    for (size_t k = 0; k < text.size();) {
        size_t next = k + 1;
        while (next < text.size() && (static_cast<unsigned char>(text[next]) & 0xC0) == 0x80) ++next;
        width += measure(text.substr(k, next - k));
        if (width + ellipsis > room) break;
        end = next;
        k = next;
    }
    while (end > 0 && text[end - 1] == ' ') --end;
    const std::string shown = std::string(text.substr(0, end)) + std::string(kEllipsis);
    draw->AddText(font, size, at, color, shown.c_str());
    return measure(shown);
}

// A name in semibold drawn at `at` without an item, in a list row, cut at `max_x`; its width.
inline float draw_strong(ImDrawList* draw, ImVec2 at, ImU32 color, const char* text, float max_x = FLT_MAX, bool* cut = nullptr) {
    return draw_text_fit(draw, g_title_font != nullptr ? g_title_font : ImGui::GetFont(), at, max_x, color, text, cut);
}

// The game build a player recognises: "eu4-1.37.5-steam-win64" gives "Steam 1.37.5",
// "eu4-1.37.5-gog-win64" "GOG 1.37.5"; another id stays as it is.
inline std::string build_label(std::string_view build) {
    constexpr std::string_view prefix = "eu4-";
    if (!build.starts_with(prefix)) return std::string(build);
    const size_t dash = build.find('-', prefix.size());
    if (dash == std::string_view::npos) return std::string(build);
    const std::string_view version = build.substr(prefix.size(), dash - prefix.size());
    const std::string_view rest = build.substr(dash + 1);
    const std::string_view store = rest.starts_with("steam") ? "Steam" : rest.starts_with("gog") ? "GOG" : std::string_view();
    return store.empty() ? std::string(build) : std::string(store) + " " + std::string(version);
}

// Text in the monospace font between these two: a log or a report.
inline void begin_mono() {
    ImGui::PushFont(g_mono_font, g_mono_font != nullptr ? g_mono_font->LegacySize : ImGui::GetFontSize());
}
inline void end_mono() { ImGui::PopFont(); }

// The code view: a log or a report in the monospace font on `bg0` with a
// `line` hairline. Read-only, but its text can be selected and copied.
inline void code_text(const char* id, const std::string& text, ImVec2 size) {
    ImGui::PushStyleColor(ImGuiCol_FrameBg, kBackground);
    ImGui::PushStyleColor(ImGuiCol_Border, kLine);
    begin_mono();
    ImGui::InputTextMultiline(id, const_cast<char*>(text.c_str()), text.size() + 1, size, ImGuiInputTextFlags_ReadOnly);
    end_mono();
    ImGui::PopStyleColor(2);
}

// A checkbox (Forge 2 `.box`): an 18 px box of radius 4 on `window` with a
// 1.5 px `control_outline`, 5:1, so it shows it can be ticked; ticked, ember
// with a dark tick. The box and its label are one item the height of a frame,
// so it lines up with buttons; Tab reaches it and Space ticks it.
inline bool checkbox(const char* label, bool* value) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const char* label_end = ImGui::FindRenderedTextEnd(label);
    const float frame = ImGui::GetFrameHeight();
    const float box = std::round(px(18));
    const float text_w = label_end > label ? ImGui::CalcTextSize(label, label_end).x : 0.0f;
    const float width = box + (text_w > 0 ? style.ItemInnerSpacing.x + text_w : 0.0f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(label, ImVec2(width, frame), ImGuiButtonFlags_EnableNav);
    if (clicked) {
        *value = !*value;
        ImGui::MarkItemEdited(ImGui::GetItemID());
    }
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 min(at.x, std::round(at.y + (frame - box) * 0.5f));
    const ImVec2 max(min.x + box, min.y + box);
    const float rounding = px(4);
    if (*value) {
        draw->AddRectFilled(min, max, ImGui::GetColorU32(held ? kEmberActive : hovered ? kEmberHovered : kEmber), rounding);
        const float s = box;
        const ImVec2 tick[] = {ImVec2(min.x + s * 0.24f, min.y + s * 0.52f), ImVec2(min.x + s * 0.43f, min.y + s * 0.70f),
                               ImVec2(min.x + s * 0.77f, min.y + s * 0.32f)};
        draw->AddPolyline(tick, 3, ImGui::GetColorU32(kOnEmber), std::max(1.5f, px(2)), ImDrawFlags_None);
    } else {
        draw->AddRectFilled(min, max, ImGui::GetColorU32(held ? kFrameHovered : hovered ? kFrame : kWindow), rounding);
        draw->AddRect(min, max, ImGui::GetColorU32(hovered ? kText : kControlOutline), rounding, ImDrawFlags_None, std::max(1.0f, px(1.5f)));
    }
    if (text_w > 0) {
        draw->AddText(ImVec2(max.x + style.ItemInnerSpacing.x, at.y + style.FramePadding.y), ImGui::GetColorU32(ImGuiCol_Text),
                      label, label_end);
    }
    return clicked;
}

// A weak line under a checkbox, aligned with its label: what the choice covers.
inline void checkbox_note(const std::string& text) {
    const float indent = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::Indent(indent);
    ImGui::PushStyleColor(ImGuiCol_Text, kTextWeak);
    text_wrapped(text);
    ImGui::PopStyleColor();
    ImGui::Unindent(indent);
}

// A filter chip (Forge 2 `.chip`): a pill 30 px high with a `control_outline`
// border; on, the selection's tint, an ember border and `tonal` text. A control,
// so it has an outline, where a tag (a fact) has none. True when clicked.
inline bool chip(const char* label, bool on) {
    const float h = px(30);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(11), std::max(0.0f, (h - ImGui::GetFontSize()) * 0.5f)));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, h * 0.5f);
    ImGui::PushStyleColor(ImGuiCol_Button, on ? kSel : kFrame);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, on ? with_alpha(kEmber, 0.20f) : kFrameHovered);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, on ? with_alpha(kEmber, 0.26f) : kFrameActive);
    ImGui::PushStyleColor(ImGuiCol_Border, on ? kEmber : kControlOutline);
    ImGui::PushStyleColor(ImGuiCol_Text, on ? kTonal : kText);
    const bool clicked = ImGui::Button(label);
    ImGui::PopStyleColor(5);
    ImGui::PopStyleVar(2);
    return clicked;
}

// A page's own main action (Forge 2 `.btn.tonal`): the tint, an ember border and
// `tonal` semibold text. Quieter than the one solid button of the screen.
inline bool tonal_button(const char* label, const ImVec2& size = ImVec2(0, 0)) {
    ImGui::PushStyleColor(ImGuiCol_Button, kTint);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, with_alpha(kEmber, 0.22f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, with_alpha(kEmber, 0.30f));
    ImGui::PushStyleColor(ImGuiCol_Border, kEmber);
    ImGui::PushStyleColor(ImGuiCol_Text, kTonal);
    if (g_title_font != nullptr) ImGui::PushFont(g_title_font, ImGui::GetFontSize());
    const bool pressed = ImGui::Button(label, size);
    if (g_title_font != nullptr) ImGui::PopFont();
    ImGui::PopStyleColor(5);
    return pressed;
}

// A quiet action (Forge 2 `.btn.ghost`, "Not now", "Later"): no frame until
// hovered, weak text.
inline bool ghost_button(const char* label, const ImVec2& size = ImVec2(0, 0)) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kFrame);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, kFrameHovered);
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, kTextWeak);
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(5);
    return pressed;
}

// A secondary action that is a link rather than a step: "Page", "Copy",
// "Open the folder". Info text, no frame until hovered. At the start of a line
// its text lines up with the text above it; its hover frame reaches into the margin.
inline bool text_button(const char* label) {
    const ImGuiWindow* window = ImGui::GetCurrentWindowRead();
    if (window->DC.CursorPos.x <= window->Pos.x + window->DC.Indent.x + window->DC.ColumnsOffset.x + 0.5f) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() - ImGui::GetStyle().FramePadding.x);
    }
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kFrameHovered);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, kFrameActive);
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, kInfo);
    const bool pressed = ImGui::Button(label);
    ImGui::PopStyleColor(5);
    return pressed;
}

// A tag (Forge 2 `.tag`): a fact about an item ("changes the game"), a small
// filled rectangle of radius 4 without an outline, in the meta size: weak on a
// 7 % white fill, or in the warning's colour on its tint when it warns. A fact,
// not a control, so it has no outline (a chip has one).
inline float tag_width(const char* text) {
    begin_meta();
    const float w = ImGui::CalcTextSize(text).x;
    end_meta();
    return w + std::round(px(7)) * 2;
}

inline void tag(const char* text, bool warn = false) {
    const float h = std::round(px(22));
    const float w = tag_width(text);
    // On a line of text or frames, the tag sits in its middle.
    const float line = std::max(ImGui::GetTextLineHeight(), h);
    ImVec2 at = ImGui::GetCursorScreenPos();
    at.y = std::round(at.y + (line - h) * 0.5f);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at, ImVec2(at.x + w, at.y + h), ImGui::GetColorU32(warn ? with_alpha(kWarn, 0.12f) : ImVec4(1, 1, 1, 0.07f)), px(4));
    begin_meta();
    draw->AddText(ImVec2(at.x + std::round(px(7)), std::round(at.y + (h - ImGui::GetFontSize()) * 0.5f)),
                  ImGui::GetColorU32(warn ? kWarn : kTextWeak), text);
    end_meta();
    ImGui::Dummy(ImVec2(w, line));
}

// A fact chip under the origin card of the approval prompt and the install
// dialog: a tag, never a button; its tooltip may explain it where the page says
// its rule visibly (ui-guidelines §4).
struct FactChip {
    std::string text;
    bool warn = false;
    std::string tip;  // "" for none
};

// Fact chips in a row, wrapping onto the next line rather than being clipped.
inline void fact_chips(const std::vector<FactChip>& chips) {
    for (size_t k = 0; k < chips.size(); ++k) {
        const FactChip& chip = chips[k];
        if (k > 0) {
            ImGui::SameLine();
            if (ImGui::GetContentRegionAvail().x < tag_width(chip.text.c_str())) ImGui::NewLine();
        }
        tag(chip.text.c_str(), chip.warn);
        if (!chip.tip.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", chip.tip.c_str());
    }
}

// An action that takes something away or goes against the team's advice
// (Revoke, "Approve anyway", "Install anyway", "Keep it"): transparent, a 1 px
// `bad` outline and `bad` semibold text, `bad` at 12 % under the mouse and
// while pressed. Never the primary; disabled, it fades like any control.
inline float danger_button_width(const char* label) {
    if (g_title_font == nullptr) return button_width(label);
    const char* end = ImGui::FindRenderedTextEnd(label);
    return g_title_font->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0.0f, label, end).x + ImGui::GetStyle().FramePadding.x * 2;
}

inline bool danger_button(const char* label, const ImVec2& size = ImVec2(0, 0)) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, with_alpha(kBad, 0.12f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, with_alpha(kBad, 0.12f));
    ImGui::PushStyleColor(ImGuiCol_Border, kBad);
    ImGui::PushStyleColor(ImGuiCol_Text, kBad);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    if (g_title_font != nullptr) ImGui::PushFont(g_title_font, ImGui::GetFontSize());
    const bool pressed = ImGui::Button(label, size);
    if (g_title_font != nullptr) ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(5);
    return pressed;
}

// A fold, closed until opened: a weak arrow and its label ("Details"). Its
// contents follow while it returns true, with no TreePop.
inline bool begin_fold(const char* label) {
    ImGui::PushStyleColor(ImGuiCol_Text, kTextWeak);
    ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));
    const bool open = ImGui::TreeNodeEx(label, ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_NoTreePushOnOpen);
    ImGui::PopStyleColor(2);
    return open;
}

// A glyph and a line of text beside it, wrapped under the text and not under the glyph.
inline void state_row(Glyph glyph, const std::string& text, const ImVec4& color = kText) {
    const float line = ImGui::GetTextLineHeight();
    const float indent = line + ImGui::GetStyle().ItemInnerSpacing.x * 2;
    draw_glyph(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), line, glyph);
    ImGui::Indent(indent);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    text_wrapped(text);
    ImGui::PopStyleColor();
    ImGui::Unindent(indent);
}

// A weak line under a state row, aligned with its text: what to do about it.
inline void state_note(const std::string& text) {
    const float indent = ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemInnerSpacing.x * 2;
    ImGui::Indent(indent);
    ImGui::PushStyleColor(ImGuiCol_Text, kTextWeak);
    text_wrapped(text);
    ImGui::PopStyleColor();
    ImGui::Unindent(indent);
}

// An icon in a tinted square (Forge 2 `.bi`): 32 px, radius 8, its tone at 14 %,
// the tone's glyph inside. Banners, notices and action rows start with one.
inline float icon_square_size() { return std::round(px(32)); }

inline void draw_icon_square(ImDrawList* draw, ImVec2 at, Tone tone) {
    const float s = icon_square_size();
    draw->AddRectFilled(at, ImVec2(at.x + s, at.y + s), ImGui::GetColorU32(with_alpha(tone_color(tone), 0.14f)), px(8));
    const float g = std::round(px(18));
    const float inset = std::round((s - g) * 0.5f);
    tone_glyph(draw, ImVec2(at.x + inset, at.y + inset), g, tone);
}

// A banner (Forge 2 `.ban`): `raised`, radius 10, a 1 px border of its tone and
// the tone's icon in a square at its left; the text stays `text`, so a long
// explanation reads at length. Its contents (text, a list, its actions) go
// between begin_banner and end_banner, indented past the square.
inline float banner_indent() { return icon_square_size() + std::round(px(12)); }

inline void begin_banner(const char* id, Tone tone) {
    const float alpha = tone == Tone::Bad ? 0.45f : tone == Tone::Warn ? 0.40f : 0.35f;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kRaised);
    ImGui::PushStyleColor(ImGuiCol_Border, with_alpha(tone_color(tone), alpha));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, px(10));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(px(14)), std::round(px(12))));
    ImGui::BeginChild(id, ImVec2(0, 0),
                      ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    ImGui::PushID(static_cast<int>(tone));
    draw_icon_square(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), tone);
    ImGui::Indent(banner_indent());
    ImGui::AlignTextToFramePadding();
}

inline void end_banner(Tone) {
    // A banner of one short line is still as high as its icon's square.
    const float content = ImGui::GetCursorPosY() - ImGui::GetCursorStartPos().y - ImGui::GetStyle().ItemSpacing.y;
    if (content < icon_square_size()) ImGui::Dummy(ImVec2(0, icon_square_size() - content - ImGui::GetStyle().ItemSpacing.y));
    ImGui::Unindent(banner_indent());
    ImGui::PopID();
    ImGui::EndChild();
}

// A banner of one wrapped text.
inline void banner(const char* id, Tone tone, const std::string& text) {
    begin_banner(id, tone);
    text_wrapped(text);
    end_banner(tone);
}

// A card (Forge 2 `.card`): a `panel` box with a `line` hairline, radius 10 and
// 16 px of padding, as high as its contents.
inline void begin_card(const char* id) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kPanel);
    ImGui::PushStyleColor(ImGuiCol_Border, kLine);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(px(16)), std::round(px(16))));
    ImGui::BeginChild(id, ImVec2(0, 0),
                      ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
}

inline void end_card() { ImGui::EndChild(); }

// A list row (Forge 2 `.lrow`): a selectable `lines` lines high, hover
// `raised`, the selection's ember tint with a 3 px ember bar at its left edge,
// as the sidebar draws its page. The caller draws the glyph, the name
// (draw_strong) and the lines under it from row_text_x.
inline bool list_row(const char* id, bool selected, int lines) {
    const float pad = ImGui::GetStyle().FramePadding.y;
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, selected ? ImGui::GetStyleColorVec4(ImGuiCol_HeaderHovered) : kRaised);
    const bool clicked = ImGui::Selectable(id, selected, ImGuiSelectableFlags_None,
                                           ImVec2(0, ImGui::GetTextLineHeight() * static_cast<float>(lines) + pad * 2));
    ImGui::PopStyleColor();
    if (selected) {
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        const float bar = std::round(px(3));
        ImGui::GetWindowDrawList()->AddRectFilled(min, ImVec2(min.x + bar, max.y), ImGui::GetColorU32(kEmber));
    }
    return clicked;
}

// Where a row's glyph and text start: the glyph past the bar, the text past the glyph.
inline float row_glyph_x(ImVec2 row) { return row.x + std::round(px(6)); }
inline float row_text_x(ImVec2 row) {
    return row_glyph_x(row) + ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemInnerSpacing.x * 2;
}

// Facts as names and values: the name weak in its own column.
inline bool begin_facts(const char* id) {
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_NoSavedSettings)) return false;
    ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
    return true;
}

inline void fact(const char* name, const std::string& value) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextColored(kTextWeak, "%s", name);
    ImGui::TableNextColumn();
    text_wrapped(value);
}

inline void end_facts() { ImGui::EndTable(); }

// Dialogs (docs/ui-design-system.md, "Dialog"): no title bar, the title in
// semibold at the heading's size inside, and the buttons in a row at the right, Cancel first and the
// action last (dialog_row).
inline bool begin_dialog(const char* id, const std::string& heading) {
    if (!ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar)) return false;
    ::anvil::ui::heading(heading.c_str());
    ImGui::Dummy(ImVec2(0, ImGui::GetStyle().ItemSpacing.y));
    return true;
}

// A dialog whose heading is a caption in weak text, as a title bar would say
// it ("New plugin from a mod"), above a title the dialog draws itself (the
// plugin's name and version).
inline bool begin_dialog_captioned(const char* id, const std::string& caption) {
    if (!ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar)) return false;
    ImGui::PushStyleColor(ImGuiCol_Text, kTextWeak);
    text_wrapped(caption);
    ImGui::PopStyleColor();
    return true;
}

// What a dialog's buttons answered this frame.
enum class DialogAnswer { None, Cancel, Act };

// How the action's button looks: the ember primary for the safe main action;
// a danger button where the team advises against it, with Cancel as the primary.
enum class ActStyle { Primary, Danger };

// The buttons of a dialog or a confirmation in a row at the right, [Cancel]
// [Action] (ui-guidelines §4). `cancel` may be null for a dialog with one
// button. `act_enabled` false disables only the action (a blocked hash's
// checkbox not ticked, nothing to do).
inline DialogAnswer dialog_row(const char* cancel, const char* action, ActStyle style = ActStyle::Primary,
                               bool act_enabled = true) {
    ImGui::Spacing();
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float act_width = style == ActStyle::Danger ? danger_button_width(action) : button_width(action);
    const float width = act_width + (cancel != nullptr ? button_width(cancel) + spacing : 0.0f);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - width));
    DialogAnswer answer = DialogAnswer::None;
    ImGui::PushID("dialog-row");
    if (cancel != nullptr) {
        if (style == ActStyle::Danger ? primary_button(cancel) : ImGui::Button(cancel)) answer = DialogAnswer::Cancel;
        ImGui::SameLine();
    }
    ImGui::BeginDisabled(!act_enabled);
    if (style == ActStyle::Danger ? danger_button(action) : primary_button(action)) answer = DialogAnswer::Act;
    ImGui::EndDisabled();
    ImGui::PopID();
    return answer;
}

}  // namespace anvil::ui
