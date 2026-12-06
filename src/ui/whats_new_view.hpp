// "What's new" as the overlay's panel draws it (design §15), and as the
// Manager's update card can (ADR 0026): one section per release or plugin, its
// title in semibold with a "New" tag when it changed at this start, and its
// lines as a bulleted list that wraps inside the pane in every language.
// Header-only, like the other shared widgets the overlay draws.
#pragma once

#include "ui/forge_widgets.hpp"
#include "ui/text_wrap.hpp"

#include <imgui.h>

#include <algorithm>
#include <string>
#include <vector>

namespace anvil::ui {

struct WhatsNewSection {
    std::string title;               // "Anvil 1.30.0", "Bellows 2.2.0 → 3.0.0"
    std::vector<std::string> notes;  // the player-facing lines
    std::string empty_note;          // in the weak colour when there are no lines
    bool now = false;                // changed at this start: the tag
};

// The sections from the top of the current window; `nothing` alone when there
// are none. `now_tag` is the tag's word ("New").
inline void draw_whats_new(const std::vector<WhatsNewSection>& sections, const char* now_tag, const char* nothing) {
    if (sections.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        text_wrapped(nothing);
        ImGui::PopStyleColor();
        return;
    }
    const float bullet_indent = ImGui::GetFontSize() * 1.1f;
    for (std::size_t i = 0; i < sections.size(); ++i) {
        const WhatsNewSection& section = sections[i];
        ImGui::PushID(static_cast<int>(i));
        if (i > 0) ImGui::Dummy(ImVec2(0, ImGui::GetStyle().ItemSpacing.y));
        // The tag goes after the title when both fit on the line, under it otherwise.
        const float tag_w = section.now ? tag_width(now_tag) + ImGui::GetStyle().ItemSpacing.x : 0.0f;
        const float title_w = ImGui::CalcTextSize(section.title.c_str()).x * 1.05f;  // semibold is a little wider
        const bool tag_beside = section.now && title_w + tag_w <= ImGui::GetContentRegionAvail().x;
        strong_wrapped(section.title.c_str(), tag_beside ? ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - tag_w : 0.0f);
        if (section.now) {
            if (tag_beside) ImGui::SameLine();
            tag(now_tag);
        }
        if (section.notes.empty() && !section.empty_note.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            text_wrapped(section.empty_note);
            ImGui::PopStyleColor();
        }
        for (const std::string& note : section.notes) {
            // A bullet at the left and the line's wrapped text beside it.
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const float r = std::max(1.5f, ImGui::GetFontSize() * 0.11f);
            ImGui::GetWindowDrawList()->AddCircleFilled(
                ImVec2(at.x + bullet_indent * 0.45f, at.y + ImGui::GetTextLineHeight() * 0.5f), r,
                ImGui::GetColorU32(ImGuiCol_TextDisabled));
            ImGui::Indent(bullet_indent);
            text_wrapped(note);
            ImGui::Unindent(bullet_indent);
        }
        ImGui::PopID();
    }
}

}  // namespace anvil::ui
