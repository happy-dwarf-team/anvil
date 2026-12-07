#pragma once

// What the update card's two files draw alike (update_card.cpp: the Anvil this
// Manager carries; pin_card.cpp: the pinned release of ADR 0026).
#include "i18n/translate.hpp"
#include "install.hpp"
#include "ui.hpp"
#include "ui/whats_new.hpp"

#include <imgui.h>

#include <cmath>
#include <string>
#include <vector>

namespace anvil::manager::card {

// The package's whats-new.json (the overlay's, which holds Anvil's own notes) in
// the player's language; read once per language.
inline const std::vector<::anvil::ui::ReleaseNotes>& package_releases(const Package& package) {
    static std::string language;
    static std::vector<::anvil::ui::ReleaseNotes> releases;
    static bool read = false;
    const std::string now = i18n::language_code(i18n::language());
    if (read && now == language) return releases;
    read = true;
    language = now;
    releases.clear();
    for (const ZipEntry& entry : package.zip.entries()) {
        if (!entry.path.ends_with("plugins/anvil-overlay/whats-new.json")) continue;
        std::string error;
        if (const auto text = package.zip.read(entry, error)) releases = ::anvil::ui::parse_whats_new(*text, language, error);
        break;
    }
    return releases;
}

// A card with an edge of its own colour (Forge 2 §6.4: ember while an update is offered).
inline void begin_edge_card(const char* id, const ImVec4& edge) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ::anvil::ui::kPanel);
    ImGui::PushStyleColor(ImGuiCol_Border, edge);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(::anvil::ui::px(16)), std::round(::anvil::ui::px(16))));
    ImGui::BeginChild(id, ImVec2(0, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
}

// The card's title with a tag at its right end.
inline void title_with_tag(const std::string& title, const std::string& tag_text, bool warn) {
    const float tag_w = ::anvil::ui::tag_width(tag_text.c_str());
    const float avail = ImGui::GetContentRegionAvail().x;
    const float x = ImGui::GetCursorPosX();
    ::anvil::ui::heading(title.c_str());
    const float title_w = ImGui::GetItemRectSize().x;
    if (title_w + ::anvil::ui::px(12) + tag_w <= avail) {
        ImGui::SameLine(x + avail - tag_w);
    }
    ::anvil::ui::tag(tag_text.c_str(), warn);
}

// One step of a running update: done, the one running now, or still to come.
inline void step_row(const std::string& text, bool done, bool now) {
    ::anvil::ui::state_row(done ? ::anvil::ui::Glyph::On : ::anvil::ui::Glyph::Off, text,
                           done || now ? ::anvil::ui::kText : ::anvil::ui::kTextDim);
}

}  // namespace anvil::manager::card
