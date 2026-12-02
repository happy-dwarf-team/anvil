#pragma once

#include <imgui.h>

#include <filesystem>
#include <string>
#include <vector>

#include "ui/forge_widgets.hpp"
#include "ui/imgui_colors.hpp"

// Small drawing helpers the Manager's tabs share.
namespace anvil::manager::ui {

// The state colours of the shared style (src/ui/imgui_colors.hpp).
inline constexpr ImVec4 kGood = ::anvil::ui::kGood;
inline constexpr ImVec4 kWarn = ::anvil::ui::kWarn;
inline constexpr ImVec4 kBad = ::anvil::ui::kBad;
inline constexpr ImVec4 kInfo = ::anvil::ui::kInfo;
using ::anvil::ui::primary_button;
using ::anvil::ui::strong;
using ::anvil::ui::chip;
using ::anvil::ui::state_note;
using ::anvil::ui::begin_mono;
using ::anvil::ui::end_mono;
using ::anvil::ui::Tone;
using ::anvil::ui::banner;
using ::anvil::ui::begin_banner;
using ::anvil::ui::end_banner;
using ::anvil::ui::begin_card;
using ::anvil::ui::end_card;
using ::anvil::ui::begin_facts;
using ::anvil::ui::fact;
using ::anvil::ui::end_facts;
using ::anvil::ui::text_button;
using ::anvil::ui::tag;
using ::anvil::ui::state_row;
using ::anvil::ui::begin_dialog;
using ::anvil::ui::begin_dialog_captioned;
using ::anvil::ui::ActStyle;
using ::anvil::ui::DialogAnswer;
using ::anvil::ui::danger_button;
using ::anvil::ui::dialog_row;

inline std::string u8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

inline void wrapped(const std::string& text) { ::anvil::ui::text_wrapped(text); }

inline void colored_wrapped(const ImVec4& color, const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    wrapped(text);
    ImGui::PopStyleColor();
}

inline void weak(const std::string& text) { ImGui::TextDisabled("%s", text.c_str()); }

inline void weak_wrapped(const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    wrapped(text);
    ImGui::PopStyleColor();
}

inline void bullet(const std::string& text) {
    ImGui::Bullet();
    ImGui::SameLine();
    wrapped(text);
}

// Modals: centred on every frame, a fixed width and the height of their contents.
inline void next_modal(float width_in_fonts) {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * width_in_fonts, 0), ImGuiCond_Always);
}

inline std::string join(const std::vector<std::string>& items) {
    std::string out;
    for (const std::string& item : items) out += (out.empty() ? "" : ", ") + item;
    return out;
}

}  // namespace anvil::manager::ui
