// How Anvil updates, in the Manager (ADR 0026 point 15, spec §9, U3): the
// `updates` setting it shares with the overlay, the question while neither
// tool has an answer, the list of Overview's Installation card (the update
// prototype's list B: a row per choice with its sentence), and the check of
// the Anvil pin (catalog/anvil.json from main), which the update card offers.
#include "core/catalog_signature.hpp"
#include "core/log.hpp"
#include "core/settings.hpp"
#include "core/versions.hpp"
#include "i18n/translate.hpp"
#include "manager_app.hpp"
#include "platform.hpp"
#include "ui.hpp"

#include <imgui.h>

#include <cmath>
#include <cstdio>

namespace anvil::manager {

namespace fs = std::filesystem;
namespace mui = anvil::ui;
using namespace ui;
using i18n::tr;
using i18n::trf;
using ::anvil::ui::kText;
using ::anvil::ui::kTextWeak;
using update::Updates;

namespace {

// A choice as a row (the prototype's `.optrow`): a radio at the left, the
// label in bold and its sentence under it; the chosen row has the ember's edge
// and tint. `radio` false draws no circle (the question's rows).
bool option_row(const char* id, const std::string& label, const std::string& sentence, bool on, bool disabled, bool radio) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float pad_x = std::round(mui::px(12)), pad_y = std::round(mui::px(10));
    const float dot = std::round(mui::px(18));
    const float gap = std::round(mui::px(12));
    const float width = ImGui::GetContentRegionAvail().x;
    const float text_x = pad_x + (radio ? dot + gap : 0.0f);
    const float wrap = std::max(mui::px(80), width - text_x - pad_x);
    const float line = ImGui::GetTextLineHeight();
    const ImVec2 sentence_size = ImGui::CalcTextSize(sentence.c_str(), nullptr, false, wrap);
    const float height = pad_y * 2 + line + style.ItemSpacing.y * 0.25f + sentence_size.y;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(disabled);
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    ImGui::EndDisabled();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 end(at.x + width, at.y + height);
    const float round = std::round(mui::px(8));
    const float alpha = disabled ? 0.55f : 1.0f;
    const ImVec4 fill = on ? mui::with_alpha(mui::kEmber, 0.12f) : hovered ? mui::kFrame : mui::kRaised;
    draw->AddRectFilled(at, end, ImGui::GetColorU32(fill), round);
    draw->AddRect(at, end, ImGui::GetColorU32(on ? mui::kEmber : mui::kLine), round, std::max(1.0f, std::round(mui::px(1))));
    if (radio) {
        const ImVec2 centre(at.x + pad_x + dot * 0.5f, at.y + pad_y + line * 0.5f);
        draw->AddCircle(centre, dot * 0.5f - 1.0f, ImGui::GetColorU32(mui::with_alpha(on ? mui::kEmber : kTextWeak, alpha)), 0,
                        std::max(1.0f, std::round(mui::px(1.5f))));
        if (on) draw->AddCircleFilled(centre, std::round(mui::px(4)), ImGui::GetColorU32(mui::kEmber));
    }
    mui::draw_strong(draw, ImVec2(at.x + text_x, at.y + pad_y), ImGui::GetColorU32(mui::with_alpha(kText, alpha)), label.c_str(),
                     end.x - pad_x);
    draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(at.x + text_x, at.y + pad_y + line + style.ItemSpacing.y * 0.25f),
                  ImGui::GetColorU32(mui::with_alpha(kTextWeak, alpha)), sentence.c_str(), nullptr, wrap);
    if (disabled && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetMouseCursor(ImGuiMouseCursor_NotAllowed);
    return clicked && !disabled;
}

std::string sentence_of(Updates value) {
    switch (value) {
    case Updates::Off: return tr("Anvil never checks. Nothing goes online for updates.");
    case Updates::Notify: return tr("Anvil checks once per start and tells you. It downloads only when you click.");
    case Updates::Auto: return tr("Anvil downloads and installs updates by itself and tells you. They start at the next game start.");
    case Updates::Ask: break;
    }
    return tr("Not chosen yet. Anvil asks at the next start.");
}

// "Today, 18:02", or the date for another day.
std::string when_text(const LocalTime& at, const LocalTime& now) {
    char clock[8];
    std::snprintf(clock, sizeof clock, "%02d:%02d", at.hour, at.minute);
    if (at.year == now.year && at.month == now.month && at.day == now.day) return trf("Today, {0}", {clock});
    char day[16];
    std::snprintf(day, sizeof day, "%04d-%02d-%02d", at.year, at.month, at.day);
    return std::string(day) + " " + clock;
}

}  // namespace

ManagerApp::OverlayChoice ManagerApp::read_overlay_choice() const {
    OverlayChoice out;
    if (game_.empty()) return out;
    const SettingsFileResult schema =
        load_settings(versions::installed_standard_plugins(game_ / "anvil") / "anvil-overlay" / "settings.toml");
    if (!schema.file) return out;
    const PlayerSettings player = load_player_settings(*schema.file, game_ / "anvil" / "data" / "anvil-overlay" / "settings.toml");
    for (const Setting& setting : schema.file->settings) {
        if (setting.type != SettingType::Enum || (setting.name != "updates" && setting.name != "release_check")) continue;
        const SettingValue value = player.values[setting.id].value_or(setting.default_value);
        if (value.integer < 0 || static_cast<size_t>(value.integer) >= setting.options.size()) continue;
        const std::string& name = setting.options[static_cast<size_t>(value.integer)].name;
        (setting.name == "updates" ? out.updates : out.release_check) = name;
    }
    return out;
}

Updates ManagerApp::updates_now() const {
    if (screenshot_) {
        if (screenshot_->ask_releases) return Updates::Ask;
        return update::parse_updates(screenshot_->updates).value_or(Updates::Notify);
    }
    const std::optional<std::string_view> own =
        settings_.updates.empty() ? std::nullopt : std::optional<std::string_view>(settings_.updates);
    const std::optional<bool> answer = settings_.asked_releases ? std::optional<bool>(settings_.check_releases) : std::nullopt;
    const auto view = [](const std::optional<std::string>& text) {
        return text ? std::optional<std::string_view>(*text) : std::nullopt;
    };
    return update::manager_updates(own, answer, view(overlay_choice_.updates), view(overlay_choice_.release_check));
}

bool ManagerApp::checks_updates() const {
    const Updates value = updates_now();
    return value == Updates::Notify || value == Updates::Auto;
}

bool ManagerApp::auto_available() const {
    if (screenshot_) return false;
    return !trusted::built_in_keys().empty();
}

void ManagerApp::choose_updates(Updates value) {
    if (screenshot_) return;  // the screenshot mode writes nothing
    settings_.updates = std::string(update::updates_name(value));
    // The older keys say the same, for the Managers and overlays before 1.29 (spec §9).
    if (value != Updates::Ask) {
        settings_.asked_releases = true;
        settings_.check_releases = value == Updates::Notify || value == Updates::Auto;
    }
    std::string error;
    save_manager_settings(settings_, error);
    log_to_folder(ANVIL_LOG_INFO, "Manager: updates = " + settings_.updates);
    if (checks_updates()) check_for_updates();
}

void ManagerApp::draw_updates_question() {
    begin_banner("ask-updates", Tone::Info);
    ::anvil::ui::strong(tr("How should Anvil update?"));
    ImGui::Dummy(ImVec2(0, std::round(mui::px(4))));
    // Automatic only while it can work (ADR 0026 point 13); the overlay asks the same.
    if (auto_available() && option_row("ask-auto", tr("Update automatically"), sentence_of(Updates::Auto), false, false, false)) {
        choose_updates(Updates::Auto);
    }
    if (option_row("ask-notify", tr("Only tell me"), sentence_of(Updates::Notify), false, false, false)) choose_updates(Updates::Notify);
    if (option_row("ask-off", tr("Never check"), sentence_of(Updates::Off), false, false, false)) choose_updates(Updates::Off);
    // ADR 0016: the check also reads the catalog and the team's list here.
    weak_wrapped(tr("With either check, the Manager and the game also read plugin updates, and the Manager reads withdrawn versions when it starts."));
    weak_wrapped(std::string(tr("One choice counts for the game and Anvil Manager.")) + " " + tr("You can change it later in the settings."));
    end_banner(Tone::Info);
    ImGui::Spacing();
}

void ManagerApp::draw_updates_list() {
    const Updates now = updates_now();
    const bool can_auto = auto_available();
    if (option_row("updates-auto", tr("Automatic"),
                   can_auto ? sentence_of(Updates::Auto)
                            : std::string(tr("Automatic needs releases signed by the Anvil team. It comes with a later update.")),
                   now == Updates::Auto, !can_auto, true)) {
        choose_updates(Updates::Auto);
    }
    if (option_row("updates-notify", tr("Tell me"), sentence_of(Updates::Notify), now == Updates::Notify, false, true)) {
        choose_updates(Updates::Notify);
    }
    if (option_row("updates-off", tr("Off"), sentence_of(Updates::Off), now == Updates::Off, false, true)) choose_updates(Updates::Off);
    if (now == Updates::Ask) state_row(mui::Glyph::Attention, sentence_of(Updates::Ask), ::anvil::ui::kInfo);
}

void ManagerApp::draw_updates_block() {
    ImGui::Dummy(ImVec2(0, std::round(mui::px(6))));
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(at, ImVec2(at.x + ImGui::GetContentRegionAvail().x, at.y), ImGui::GetColorU32(mui::kLine));
        ImGui::Dummy(ImVec2(0, std::round(mui::px(10))));
    }
    const bool two = ImGui::GetContentRegionAvail().x > ImGui::GetFontSize() * 30.0f;
    const auto left = [&] {
        ::anvil::ui::strong(tr("Updates"));
        ::anvil::ui::begin_meta();
        ImGui::PushStyleColor(ImGuiCol_Text, kTextWeak);
        if (pin_pending_.valid()) {
            ImGui::TextUnformatted(tr("Checking..."));
        } else if (pin_checked_at_) {
            ::anvil::ui::text_wrapped(trf("Last check: {0}", {when_text(*pin_checked_at_, shown_now())}));
        } else {
            ::anvil::ui::text_wrapped(tr("Not checked since the Manager started."));
        }
        ImGui::PopStyleColor();
        ::anvil::ui::end_meta();
        ImGui::BeginDisabled(pin_pending_.valid() || screenshot_.has_value());
        if (ImGui::SmallButton(tr("Check now"))) check_pin();
        ImGui::EndDisabled();
        // What the last check found when it offers nothing on the card.
        if (pin_ && !pin_pending_.valid()) {
            if (!pin_->ok()) {
                const bool list = pin_->error == update::Error::PinInvalid || pin_->error == update::Error::PinUnsigned;
                state_row(mui::Glyph::Attention,
                          list ? std::string(tr("The Anvil team's release list can't be read"))
                               : std::string(tr("Check your connection, then try again.")),
                          kWarn);
            } else if (const update::Pin* pin = pin_offer();
                       pin != nullptr && snapshot_ && snapshot_->installation && !update::pin_is_newer(*pin, snapshot_->installation->dll_version)) {
                state_row(mui::Glyph::On, trf("You have the latest release ({0}).", {pin->version}));
            }
        }
    };
    const auto right = [&] {
        draw_updates_list();
        ::anvil::ui::begin_meta();
        weak_wrapped(tr("One choice counts for the game and Anvil Manager."));
        ::anvil::ui::end_meta();
    };
    if (two && ImGui::BeginTable("updates-block", 2, ImGuiTableFlags_NoSavedSettings)) {
        ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthFixed, std::round(mui::px(190)));
        ImGui::TableSetupColumn("list", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        left();
        ImGui::TableNextColumn();
        right();
        ImGui::EndTable();
    } else {
        left();
        ImGui::Spacing();
        right();
    }
}

void ManagerApp::check_pin() {
    if (screenshot_ || pin_pending_.valid()) return;
    const std::wstring source = update_test_source();
    if (!source.empty()) {
        log_to_folder(ANVIL_LOG_WARNING, "Manager: ANVIL_UPDATE_TEST_SOURCE is set: the pin and its files come from " +
                                             u8(fs::path(source)) + ", not from the network");
    }
    pin_pending_ = std::async(std::launch::async, [fetch = update_fetch(), seen = seen_floor(trusted::CatalogFile::Anvil)] {
        return check_manager_update(fetch, seen, ANVIL_VERSION);
    });
}

const update::Pin* ManagerApp::pin_offer() const {
    if (!pin_ || !pin_->ok() || !pin_->pin) return nullptr;
    return &*pin_->pin;
}

}  // namespace anvil::manager
