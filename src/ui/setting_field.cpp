#include "ui/setting_field.hpp"

#include "i18n/translate.hpp"
#include "ui/plugin_widgets.hpp"
#include "ui/plugins_view.hpp"

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include <algorithm>
#include <utility>

namespace anvil::ui {

using i18n::tr;

bool flag_field(const std::string& label, bool& on) {
    const bool switched = toggle("##bool", on, nullptr, false, true);
    if (switched) on = !on;
    setting_label(label);
    return switched;
}

bool number_field(const std::string& label, const NumberField& field, Number& value, FieldEdits& edits, const std::string& key) {
    const auto held = edits.numbers.find(key);
    Number shown = held != edits.numbers.end() ? held->second : value;
    const bool slider = field.slider && field.has_min && field.has_max;
    bool changed = false;
    if (field.integer) {
        const ImS64 step = field.step.integer;
        changed = slider ? ImGui::SliderScalar(label.c_str(), ImGuiDataType_S64, &shown.integer, &field.min.integer,
                                               &field.max.integer, "%lld")
                         : ImGui::InputScalar(label.c_str(), ImGuiDataType_S64, &shown.integer, step != 0 ? &step : nullptr,
                                              nullptr, "%lld");
        if (field.has_min) shown.integer = std::max(shown.integer, field.min.integer);
        if (field.has_max) shown.integer = std::min(shown.integer, field.max.integer);
    } else {
        const double step = field.step.real;
        const double fast = step * 10;
        changed = slider ? ImGui::SliderScalar(label.c_str(), ImGuiDataType_Double, &shown.real, &field.min.real,
                                               &field.max.real, "%.4g")
                         : ImGui::InputScalar(label.c_str(), ImGuiDataType_Double, &shown.real, step != 0 ? &step : nullptr,
                                              step != 0 ? &fast : nullptr, "%.4g");
        if (field.has_min) shown.real = std::max(shown.real, field.min.real);
        if (field.has_max) shown.real = std::min(shown.real, field.max.real);
    }
    // A step button changes the value while nothing is being typed; a typed or
    // dragged value is the player's once the field or the slider is let go.
    const bool active = ImGui::IsItemActive();
    if ((changed && !active) || ImGui::IsItemDeactivatedAfterEdit()) {
        edits.numbers.erase(key);
        const bool same = field.integer ? shown.integer == value.integer : shown.real == value.real;
        if (same) return false;
        value = shown;
        return true;
    }
    if (changed) {
        edits.numbers[key] = shown;
    } else if (!active) {
        edits.numbers.erase(key);
    }
    return false;
}

bool choice_field(const std::string& label, const std::vector<std::string>& options, int& index, const std::string& unknown) {
    const bool known = index >= 0 && index < static_cast<int>(options.size());
    bool picked = false;
    if (ImGui::BeginCombo(label.c_str(), known ? options[static_cast<size_t>(index)].c_str() : unknown.c_str())) {
        for (int k = 0; k < static_cast<int>(options.size()); ++k) {
            ImGui::PushID(k);
            if (ImGui::Selectable(options[static_cast<size_t>(k)].c_str(), k == index) && k != index) {
                index = k;
                picked = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return picked;
}

bool text_field(const std::string& label, std::string& value, FieldEdits& edits, const std::string& key, float width) {
    auto held = edits.texts.find(key);
    if (held == edits.texts.end()) held = edits.texts.emplace(key, value).first;
    std::string& text = held->second;
    if (width > 0.0f) ImGui::SetNextItemWidth(width);
    const bool enter = ImGui::InputText(label.c_str(), &text, ImGuiInputTextFlags_EnterReturnsTrue);
    if (enter || ImGui::IsItemDeactivatedAfterEdit()) {
        std::string typed = std::move(text);
        edits.texts.erase(held);
        if (typed == value) return false;
        value = std::move(typed);
        return true;
    }
    if (!ImGui::IsItemActive()) text = value;
    return false;
}

std::string shown_flag(bool on) { return on ? tr("on") : tr("off"); }

std::string shown_option(const std::string& label, const std::string& name) { return label.empty() ? name : label; }

std::string shown_key(const std::string& name) { return name.empty() ? std::string(tr("no key")) : name; }

}  // namespace anvil::ui
