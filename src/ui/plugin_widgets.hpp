// The controls of the Plugins tab that ImGui does not have, drawn the same way
// in the Manager and the overlay (docs/ui-design-system.md, "Components"): the
// status glyphs, the toggle and the "where it runs" segmented control.
// The glyphs are drawn, not typed, so no font needs them.
#pragma once

#include "ui/imgui_colors.hpp"
#include "ui/plugin_model.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <string>

namespace anvil::ui {

// Where a plugin comes from has six shapes, one per meaning (ui-guidelines §3;
// ui-design-system.md, "Status"), plus two line icons for the origin card and
// the footer line: the anvil (part of Anvil) and a PC. The caller gives the
// colour, since a shape keeps its meaning in every tone.
enum class Icon {
    Listed,     // shield with a tick: on the Anvil team's list
    Withdrawn,  // shield with "!"
    Harmful,    // circle with a slash: known to be harmful
    Link,       // two links of a chain: the author's link, which nobody checked
    Clock,      // waits for you; an update not on the list yet
    NoSource,   // the triangle: no source code, needs a look
    Anvil,      // comes with Anvil
    Pc,         // the footer line: plugins run with full access to your PC
    Folder,     // the plugin's own folder (the opt-in's confirmation)
    Bell,       // notices: the line of those the stack holds back
    Close       // a cross: a notice's close button
};

// Draws `icon` in a square of side `size` with its top-left corner at `at`, on
// a grid of 32 by 32 like the sidebar's icons.
inline void draw_icon(ImDrawList* draw, ImVec2 at, float size, Icon icon, ImU32 color) {
    const float u = size / 32.0f;
    const auto p = [&](float x, float y) { return ImVec2(at.x + x * u, at.y + y * u); };
    const float t = std::max(1.25f, size * 0.09f);
    const auto shield = [&] {
        draw->PathLineTo(p(16, 3));
        draw->PathLineTo(p(27, 7));
        draw->PathLineTo(p(27, 15));
        draw->PathBezierQuadraticCurveTo(p(27, 24), p(16, 29.5f));
        draw->PathBezierQuadraticCurveTo(p(5, 24), p(5, 15));
        draw->PathLineTo(p(5, 7));
        draw->PathStroke(color, t, ImDrawFlags_Closed);
    };
    switch (icon) {
        case Icon::Listed: {
            shield();
            const ImVec2 tick[] = {p(10.5f, 16), p(14.5f, 20), p(21.5f, 11.5f)};
            draw->AddPolyline(tick, 3, color, t, ImDrawFlags_None);
            break;
        }
        case Icon::Withdrawn:
            shield();
            draw->AddLine(p(16, 9.5f), p(16, 18), color, t);
            draw->AddCircleFilled(p(16, 22.5f), std::max(1.0f, t * 0.75f), color);
            break;
        case Icon::Harmful:
            draw->AddCircle(p(16, 16), 12 * u, color, 0, t);
            draw->AddLine(p(7.5f, 7.5f), p(24.5f, 24.5f), color, t);
            break;
        case Icon::Link: {
            // Two links of a chain, rounded slots overlapping on the rising diagonal,
            // as large as the grid: inside a circle, at the text's height, they read
            // as a slash with dots, the "harmful" sign.
            const auto slot = [&](float ax, float ay, float bx, float by) {
                constexpr float r = 4.6f, quarter = 1.5707964f;
                const float angle = std::atan2(by - ay, bx - ax);
                draw->PathArcTo(p(ax, ay), r * u, angle + quarter, angle + 3 * quarter);
                draw->PathArcTo(p(bx, by), r * u, angle - quarter, angle + quarter);
                draw->PathStroke(color, t, ImDrawFlags_Closed);
            };
            slot(6.5f, 25.5f, 14.0f, 18.0f);
            slot(18.0f, 14.0f, 25.5f, 6.5f);
            break;
        }
        case Icon::Clock:
            draw->AddCircle(p(16, 16), 12 * u, color, 0, t);
            draw->AddLine(p(16, 16), p(16, 8.5f), color, t);
            draw->AddLine(p(16, 16), p(21.5f, 19), color, t);
            break;
        case Icon::NoSource:
            draw->AddTriangleFilled(p(16, 4.5f), p(28, 27), p(4, 27), color);
            break;
        case Icon::Anvil: {
            // The anvil mark of the Manager's icon: horn, face, waist and foot.
            const ImVec2 points[] = {p(2, 10.5f), p(9, 8),       p(28, 8),       p(28, 13),      p(22, 15),
                                     p(22, 19),   p(25.5f, 23),  p(25.5f, 26),   p(8.5f, 26),    p(8.5f, 23),
                                     p(12, 19),   p(12, 15),     p(7.5f, 14.3f), p(4.5f, 12.8f)};
            draw->AddConcavePolyFilled(points, static_cast<int>(sizeof(points) / sizeof(points[0])), color);
            break;
        }
        case Icon::Pc:
            draw->AddRect(p(4, 6), p(28, 22), color, 2 * u, t);
            draw->AddLine(p(16, 22), p(16, 26.5f), color, t);
            draw->AddLine(p(10, 27), p(22, 27), color, t);
            break;
        case Icon::Folder: {
            // A folder with its tab, outlined.
            const ImVec2 points[] = {p(4, 8), p(12, 8), p(15, 11), p(28, 11), p(28, 26), p(4, 26)};
            draw->AddPolyline(points, 6, color, t, ImDrawFlags_Closed);
            draw->AddLine(p(4, 14), p(28, 14), color, t);
            break;
        }
        case Icon::Bell:
            // The bell's dome and sides, its rim, and the clapper under it.
            draw->PathLineTo(p(8, 22.5f));
            draw->PathLineTo(p(8, 14.5f));
            draw->PathArcTo(p(16, 14.5f), 8 * u, 3.1415927f, 2 * 3.1415927f);
            draw->PathLineTo(p(24, 22.5f));
            draw->PathLineTo(p(26, 25));
            draw->PathLineTo(p(6, 25));
            draw->PathStroke(color, t, ImDrawFlags_Closed);
            draw->AddLine(p(13.5f, 28.5f), p(18.5f, 28.5f), color, t);
            break;
        case Icon::Close:
            draw->AddLine(p(8, 8), p(24, 24), color, t);
            draw->AddLine(p(24, 8), p(8, 24), color, t);
            break;
    }
}

// The colour of a state (docs/ui-guidelines.md §3).
inline ImVec4 glyph_color(Glyph glyph) {
    switch (glyph) {
        case Glyph::On: return kGood;
        case Glyph::Off: return kTextDim;
        case Glyph::Attention: return kWarn;
        case Glyph::CannotLoad: return kBad;
        case Glyph::Withdrawn: return kWarn;
        case Glyph::WithdrawnSecurity: return kBad;
        case Glyph::Harmful: return kBad;
        case Glyph::Kept: return kTextWeak;
    }
    return kText;
}

// Draws `glyph` in a square of side `size` with its top-left corner at `at`:
// ✓ on, ○ off, ▲ needs attention, ✕ cannot load, and the team's list's shield
// with "!", circle with a slash and the kept version's weak tick. Each has its own shape.
inline void draw_glyph(ImDrawList* draw, ImVec2 at, float size, Glyph glyph) {
    const ImU32 color = ImGui::GetColorU32(glyph_color(glyph));
    const float s = size;
    const float t = std::max(1.5f, s * 0.12f);
    const ImVec2 c(at.x + s * 0.5f, at.y + s * 0.5f);
    switch (glyph) {
        case Glyph::Kept:
        case Glyph::On: {
            const ImVec2 points[] = {ImVec2(at.x + s * 0.18f, at.y + s * 0.52f), ImVec2(at.x + s * 0.42f, at.y + s * 0.76f),
                                     ImVec2(at.x + s * 0.84f, at.y + s * 0.26f)};
            draw->AddPolyline(points, 3, color, t, ImDrawFlags_None);
            break;
        }
        case Glyph::Off: draw->AddCircle(c, s * 0.32f, color, 0, t); break;
        case Glyph::Attention:
            draw->AddTriangleFilled(ImVec2(c.x, at.y + s * 0.14f), ImVec2(at.x + s * 0.88f, at.y + s * 0.84f),
                                    ImVec2(at.x + s * 0.12f, at.y + s * 0.84f), color);
            break;
        case Glyph::CannotLoad:
            draw->AddLine(ImVec2(at.x + s * 0.22f, at.y + s * 0.22f), ImVec2(at.x + s * 0.78f, at.y + s * 0.78f), color, t);
            draw->AddLine(ImVec2(at.x + s * 0.78f, at.y + s * 0.22f), ImVec2(at.x + s * 0.22f, at.y + s * 0.78f), color, t);
            break;
        case Glyph::Withdrawn:
        case Glyph::WithdrawnSecurity: draw_icon(draw, at, s, Icon::Withdrawn, color); break;
        case Glyph::Harmful: draw_icon(draw, at, s, Icon::Harmful, color); break;
    }
}

// A glyph as an item on the current line, the height of the text.
inline void glyph_item(Glyph glyph) {
    const float size = ImGui::GetTextLineHeight();
    draw_glyph(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), size, glyph);
    ImGui::Dummy(ImVec2(size, size));
}

// The dot of a change that waits for the next start (info colour).
inline void draw_pending_dot(ImDrawList* draw, ImVec2 center, float radius) {
    draw->AddCircleFilled(center, radius, ImGui::GetColorU32(kInfo));
}

// A toggle's track (Forge 2 `.tog`): 38 by 22 px for a module's or a yes/no
// setting's switch (compact), 46 by 26 for a plugin's own.
inline ImVec2 toggle_track(bool compact) {
    return compact ? ImVec2(std::round(px(38)), std::round(px(22))) : ImVec2(std::round(px(46)), std::round(px(26)));
}
inline float toggle_track_width(bool compact) { return toggle_track(compact).x; }

// A switch that acts at once, with its state as `word` beside it (may be null).
// It sits in a cell of the frame's height, so it lines up with buttons and text.
// Tab reaches it and Enter or Space flips it. Off, a `window` track with a
// `control_outline` (5:1) and a weak knob; on, ember with a dark knob. `tip`
// (may be null) shows over its track and its word, also while it is disabled:
// why it cannot be switched. True when clicked.
inline bool toggle(const char* id, bool on, const char* word, bool disabled, bool compact = false,
                   const char* tip = nullptr) {
    const float frame = ImGui::GetFrameHeight();
    const ImVec2 track = toggle_track(compact);
    const float w = track.x, h = track.y;
    ImGui::BeginDisabled(disabled);
    const ImVec2 cell = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(w, frame), ImGuiButtonFlags_EnableNav);
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    const ImVec2 at(cell.x, std::round(cell.y + (frame - h) * 0.5f));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    // BeginDisabled already fades every colour by DisabledAlpha.
    const ImVec4 fill = on ? (held ? kEmberActive : hovered ? kEmberHovered : kEmber) : (held ? kFrame : hovered ? kPanel : kWindow);
    draw->AddRectFilled(at, ImVec2(at.x + w, at.y + h), ImGui::GetColorU32(fill), h * 0.5f);
    draw->AddRect(at, ImVec2(at.x + w, at.y + h), ImGui::GetColorU32(on ? kEmber : (hovered ? kText : kControlOutline)), h * 0.5f);
    // The knob: 14 px in a 22 px track, 18 in a 26 one.
    const float radius = std::round(h * 0.5f - px(4));
    const float inset = h * 0.5f;
    const ImVec2 knob(on ? at.x + w - inset : at.x + inset, at.y + h * 0.5f);
    draw->AddCircleFilled(knob, radius, ImGui::GetColorU32(on ? kOnEmber : (hovered ? kText : kTextWeak)));
    if (word != nullptr) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, on ? kText : kTextWeak);
        ImGui::TextUnformatted(word);
        ImGui::PopStyleColor();
    }
    ImGui::EndDisabled();
    // The whole cell, not the last item: that is the word when there is one.
    if (tip != nullptr && ImGui::IsWindowHovered() &&
        ImGui::IsMouseHoveringRect(cell, ImVec2(ImGui::GetItemRectMax().x, cell.y + frame))) {
        ImGui::SetTooltip("%s", tip);
    }
    return clicked && !disabled;
}

// A segmented control (Forge 2 `.seg`): segments 26 px high in a 2 px inset on
// `window` with a `border`; the current one has the selection's tint, an ember
// inner line and `tonal` semibold text, the others weak text. `enabled[i]` false
// greys a choice; `tips[i]` (may be null) is its tooltip, shown also while it is
// disabled. Returns the choice clicked, or -1.
inline int segmented(const char* id, const char* const* labels, const bool* enabled, const char* const* tips, int count,
                     int current, bool disabled) {
    int chosen = -1;
    ImGui::PushID(id);
    const float seg_h = std::round(px(26));
    const float pad_x = std::round(px(11));
    const float inset = std::round(px(2)) + 1.0f;  // the inset and the container's border
    const float frame = ImGui::GetFrameHeight();
    ImFont* strong_font = g_title_font;
    float width = inset * 2;
    for (int i = 0; i < count; ++i) {
        const char* end = ImGui::FindRenderedTextEnd(labels[i]);
        ImFont* font = i == current && strong_font != nullptr ? strong_font : ImGui::GetFont();
        width += font->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0.0f, labels[i], end).x + pad_x * 2;
    }
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float box_h = seg_h + inset * 2;
    const ImVec2 box(at.x, std::round(at.y + (frame - box_h) * 0.5f));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImGui::BeginDisabled(disabled);
    draw->AddRectFilled(box, ImVec2(box.x + width, box.y + box_h), ImGui::GetColorU32(kWindow), px(7));
    draw->AddRect(box, ImVec2(box.x + width, box.y + box_h), ImGui::GetColorU32(kBorder), px(7));
    float x = box.x + inset;
    for (int i = 0; i < count; ++i) {
        ImGui::PushID(i);
        const bool selected = i == current;
        const char* end = ImGui::FindRenderedTextEnd(labels[i]);
        ImFont* font = selected && strong_font != nullptr ? strong_font : ImGui::GetFont();
        const float text_w = font->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0.0f, labels[i], end).x;
        const ImVec2 min(x, box.y + inset);
        const ImVec2 max(x + text_w + pad_x * 2, min.y + seg_h);
        ImGui::BeginDisabled(!enabled[i]);
        ImGui::SetCursorScreenPos(min);
        if (ImGui::InvisibleButton("##seg", ImVec2(max.x - min.x, seg_h), ImGuiButtonFlags_EnableNav) && !selected) chosen = i;
        const bool hovered = ImGui::IsItemHovered();
        if (selected) {
            draw->AddRectFilled(min, max, ImGui::GetColorU32(kSel), px(5));
            draw->AddRect(min, max, ImGui::GetColorU32(kEmber), px(5));
        } else if (hovered) {
            draw->AddRectFilled(min, max, ImGui::GetColorU32(kRaised), px(5));
        }
        const ImVec4 color = selected ? kTonal : hovered ? kText : kTextWeak;
        draw->AddText(font, ImGui::GetFontSize(), ImVec2(min.x + pad_x, std::round(min.y + (seg_h - ImGui::GetFontSize()) * 0.5f)),
                      ImGui::GetColorU32(color), labels[i], end);
        ImGui::EndDisabled();
        if (tips != nullptr && tips[i] != nullptr && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", tips[i]);
        }
        x = max.x;
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    // The whole control as one item of the frame's height, so the line goes on after it.
    ImGui::SetCursorScreenPos(at);
    ImGui::Dummy(ImVec2(width, frame));
    ImGui::PopID();
    return chosen;
}

}  // namespace anvil::ui
