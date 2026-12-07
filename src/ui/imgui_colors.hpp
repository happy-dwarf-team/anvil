// The look of the overlay and the Manager, "Forge" (docs/ui-design-system.md),
// with the colours and measures of its second round (docs/ui-forge-2.md §3 to §5):
// warm graphite surfaces, one ember accent for what the player acts on (the
// keyboard cursor, the current tab, a checked box, the main action of a view),
// and the state colours, which keep their meanings (docs/ui-guidelines.md §3).
// Both apps call use_anvil_style() once and scale it with ScaleAllSizes; neither
// sets its own colours or sizes.
#pragma once

#include <imgui.h>

namespace anvil::ui {

constexpr ImVec4 rgb(int hex, float alpha = 1.0f) {
    return ImVec4(static_cast<float>((hex >> 16) & 0xff) / 255.0f, static_cast<float>((hex >> 8) & 0xff) / 255.0f,
                  static_cast<float>(hex & 0xff) / 255.0f, alpha);
}

// Surfaces, darkest first.
// Panel on window 1.15 to 1, raised on panel 1.12, line on window 1.63, border 2.85.
inline constexpr ImVec4 kBackground = rgb(0x0b0a09);  // behind the window: the Manager's clear colour, the code view
inline constexpr ImVec4 kWindow = rgb(0x121110);
inline constexpr ImVec4 kPanel = rgb(0x211f1c);  // cards, panes, child windows, dialogs
inline constexpr ImVec4 kRaised = rgb(0x2b2824);  // banners, popups, the current tab, table headers, a hovered row
inline constexpr ImVec4 kFrame = rgb(0x34302b);  // a button's and a field's fill
inline constexpr ImVec4 kFrameHovered = rgb(0x3e3934);
inline constexpr ImVec4 kFrameActive = rgb(0x48423c);
inline constexpr ImVec4 kLine = rgb(0x3d3833);  // hairlines: separators, a card's edge, light table borders
inline constexpr ImVec4 kBorder = rgb(0x625c54);  // outlines of windows, buttons and fields
inline constexpr ImVec4 kBorderHovered = rgb(0x8a8379);
// The outline of a control that can be switched or ticked: 5.0 to 1 on kWindow (a control's outline needs 3).
inline constexpr ImVec4 kControlOutline = rgb(0x8a8379);
// Text: weak 8.8, 7.7, 6.9 and 6.1 to 1 on window, panel, raised and frame; dim 6.8, 6.0, 5.3 and 4.8.
inline constexpr ImVec4 kText = rgb(0xece8e1);
inline constexpr ImVec4 kTextWeak = rgb(0xb6b1a8);
inline constexpr ImVec4 kTextDim = rgb(0xa19b92);  // TextDisabled
// The accent, and the text on it (white on ember would reach only 2.7 to 1).
inline constexpr ImVec4 kEmber = rgb(0xe8853d);
inline constexpr ImVec4 kEmberHovered = rgb(0xf09a57);
inline constexpr ImVec4 kEmberActive = rgb(0xd0702a);
inline constexpr ImVec4 kOnEmber = rgb(0x1a1209);
// The text of a tonal button and of a selected chip, segment or pill: 9.6 to 1 on kPanel.
inline constexpr ImVec4 kTonal = rgb(0xf6b98a);
// Ember at 14 %: the fill of a selected row, chip, segment and nav entry.
inline constexpr ImVec4 kSel = rgb(0xe8853d, 0.14f);
// Ember at 12 %: the fill of a tonal button and of the "changed by you" tag.
inline constexpr ImVec4 kTint = rgb(0xe8853d, 0.12f);
// States: good (loads, allowed), warning (needs a look), bad (failed), info (waits for the next start).
inline constexpr ImVec4 kGood = rgb(0x6cc48a);
inline constexpr ImVec4 kWarn = rgb(0xe5c04b);
inline constexpr ImVec4 kBad = rgb(0xf0776b);
inline constexpr ImVec4 kInfo = rgb(0x8ab4ea);

// The body text's size at a scale of 1 (docs/ui-forge-2.md §4): a length of N px in the
// prototype's forge.css is N / kBodyPx of the body's font size.
inline constexpr float kBodyPx = 19.0f;

inline ImVec4 with_alpha(ImVec4 color, float alpha) {
    color.w = alpha;
    return color;
}

// Sets the whole style, colours and sizes, at a scale of 1.
inline void use_anvil_style() {
    ImGuiStyle& style = ImGui::GetStyle();
    style = ImGuiStyle();
    // A button and a field are 32 px high on a 19 px text, with 12 px at their sides.
    style.WindowPadding = ImVec2(14, 14);
    style.FramePadding = ImVec2(12, 6.5f);
    style.ItemSpacing = ImVec2(8, 7);
    style.ItemInnerSpacing = ImVec2(7, 4);
    // Rounding: 6 for a button and a field, 10 for a pane, a banner and a notice, 12 for a dialog.
    style.WindowRounding = 10;
    style.ChildRounding = 10;
    style.PopupRounding = 12;
    style.FrameRounding = 6;
    style.GrabRounding = 4;
    style.TabRounding = 6;
    style.WindowBorderSize = 1;
    style.ChildBorderSize = 1;
    style.PopupBorderSize = 1;
    style.FrameBorderSize = 1;
    style.ScrollbarSize = 12;
    style.ScrollbarRounding = 12;
    style.TabBarOverlineSize = 2;
    // A section label: its text at the left, a hairline to the right edge.
    style.SeparatorTextBorderSize = 1;
    style.SeparatorTextAlign = ImVec2(0, 0.5f);
    style.SeparatorTextPadding = ImVec2(0, 4);

    ImVec4* c = style.Colors;
    c[ImGuiCol_Text] = kText;
    c[ImGuiCol_TextDisabled] = kTextDim;
    c[ImGuiCol_WindowBg] = with_alpha(kWindow, 0.97f);
    c[ImGuiCol_ChildBg] = kPanel;
    c[ImGuiCol_PopupBg] = with_alpha(kPanel, 0.98f);
    c[ImGuiCol_Border] = kBorder;
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = kFrame;
    c[ImGuiCol_FrameBgHovered] = kFrameHovered;
    c[ImGuiCol_FrameBgActive] = kFrameActive;
    c[ImGuiCol_TitleBg] = kBackground;
    c[ImGuiCol_TitleBgActive] = kRaised;
    c[ImGuiCol_TitleBgCollapsed] = with_alpha(kBackground, 0.85f);
    c[ImGuiCol_MenuBarBg] = kRaised;
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = kBorder;
    c[ImGuiCol_ScrollbarGrabHovered] = kBorderHovered;
    c[ImGuiCol_ScrollbarGrabActive] = kEmber;
    // checkbox() in forge_widgets.hpp draws Forge's box itself; ImGui's own keeps an
    // ember tick on an ember-tinted box, which stays readable while hovered.
    c[ImGuiCol_CheckMark] = kEmber;
    c[ImGuiCol_CheckboxSelectedBg] = rgb(0x67452c);  // kEmber at 28 % over kFrame
    c[ImGuiCol_SliderGrab] = kEmber;
    c[ImGuiCol_SliderGrabActive] = kEmberHovered;
    // Buttons are secondary by default; primary_button() draws the one main action.
    c[ImGuiCol_Button] = kFrame;
    c[ImGuiCol_ButtonHovered] = kFrameHovered;
    c[ImGuiCol_ButtonActive] = kFrameActive;
    // Selectables, tree nodes, collapsing headers: the ember tint of a selection.
    c[ImGuiCol_Header] = kSel;
    c[ImGuiCol_HeaderHovered] = with_alpha(kEmber, 0.20f);
    c[ImGuiCol_HeaderActive] = with_alpha(kEmber, 0.26f);
    c[ImGuiCol_Separator] = kLine;
    c[ImGuiCol_SeparatorHovered] = with_alpha(kEmber, 0.60f);
    c[ImGuiCol_SeparatorActive] = kEmber;
    c[ImGuiCol_ResizeGrip] = with_alpha(kBorder, 0.40f);
    c[ImGuiCol_ResizeGripHovered] = with_alpha(kEmber, 0.60f);
    c[ImGuiCol_ResizeGripActive] = kEmber;
    c[ImGuiCol_InputTextCursor] = kEmber;
    // Tabs: flat text; the current one raised, with an ember overline.
    c[ImGuiCol_Tab] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TabHovered] = kRaised;
    c[ImGuiCol_TabSelected] = kRaised;
    c[ImGuiCol_TabSelectedOverline] = kEmber;
    c[ImGuiCol_TabDimmed] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TabDimmedSelected] = kRaised;
    c[ImGuiCol_TabDimmedSelectedOverline] = kEmber;
    c[ImGuiCol_PlotLines] = kInfo;
    c[ImGuiCol_PlotLinesHovered] = kEmberHovered;
    c[ImGuiCol_PlotHistogram] = kEmber;  // progress bars
    c[ImGuiCol_PlotHistogramHovered] = kEmberHovered;
    c[ImGuiCol_TableHeaderBg] = kRaised;
    c[ImGuiCol_TableBorderStrong] = kBorder;
    c[ImGuiCol_TableBorderLight] = kLine;
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.03f);
    c[ImGuiCol_TextLink] = kInfo;
    c[ImGuiCol_TextSelectedBg] = with_alpha(kEmber, 0.35f);
    c[ImGuiCol_TreeLines] = kBorder;
    c[ImGuiCol_DragDropTarget] = kEmber;
    c[ImGuiCol_DragDropTargetBg] = with_alpha(kEmber, 0.16f);
    c[ImGuiCol_UnsavedMarker] = kText;
    c[ImGuiCol_NavCursor] = kEmber;
    c[ImGuiCol_NavWindowingHighlight] = with_alpha(kEmber, 0.70f);
    c[ImGuiCol_NavWindowingDimBg] = with_alpha(kBackground, 0.60f);
    c[ImGuiCol_ModalWindowDimBg] = with_alpha(kBackground, 0.66f);
}

// The semibold font, Segoe UI Semibold with the CJK fonts merged into it, loaded
// at the body's size and drawn at the sizes of the type scale (page titles,
// headings, names); null where Windows has none, and the text's font stands in.
inline ImFont* g_title_font = nullptr;
// Logs and reports: Consolas with the CJK fonts merged into it; null where the
// app has none, and the text's font stands in.
inline ImFont* g_mono_font = nullptr;
// The body text's size in pixels, the app's scale included; each app's font
// loader sets it. 0 until then, and the current font's size stands in.
inline float g_body_size = 0.0f;

// A length of `n` px of the prototype at the current text's size.
inline float px(float n) { return n * ImGui::GetFontSize() / kBodyPx; }

// The solid button: the one action a screen wants ("Play EU4", a dialog's confirm,
// "Restart now"), ember with dark text. A screen shows one (docs/ui-forge-2.md §1,
// decision 3); a page's own main action is tonal_button, everything else plain.
inline bool primary_button(const char* label, const ImVec2& size = ImVec2(0, 0)) {
    ImGui::PushStyleColor(ImGuiCol_Button, kEmber);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kEmberHovered);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, kEmberActive);
    ImGui::PushStyleColor(ImGuiCol_Border, kEmber);
    ImGui::PushStyleColor(ImGuiCol_Text, kOnEmber);
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(5);
    return pressed;
}

}  // namespace anvil::ui
