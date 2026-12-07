#include "update/setting.hpp"

namespace anvil::update {

std::optional<Updates> parse_updates(std::string_view text) {
    if (text == "ask") return Updates::Ask;
    if (text == "off") return Updates::Off;
    if (text == "notify") return Updates::Notify;
    // The overlay's settings.toml spells it "automatic" (spec §9: `auto` is a C++ keyword there).
    if (text == "auto" || text == "automatic") return Updates::Auto;
    return std::nullopt;
}

std::string_view updates_name(Updates value) {
    switch (value) {
    case Updates::Ask: return "ask";
    case Updates::Off: return "off";
    case Updates::Notify: return "notify";
    case Updates::Auto: return "auto";
    }
    return "ask";
}

Updates read_updates(std::optional<std::string_view> updates, std::optional<std::string_view> release_check,
                     std::optional<bool> check_releases_answer) {
    if (updates) {
        if (const std::optional<Updates> value = parse_updates(*updates)) return *value;
    }
    if (release_check == "on") return Updates::Notify;
    if (release_check == "off") return Updates::Off;
    if (check_releases_answer) return *check_releases_answer ? Updates::Notify : Updates::Off;
    return Updates::Ask;
}

Updates manager_updates(std::optional<std::string_view> own, std::optional<bool> own_answer,
                        std::optional<std::string_view> overlay_updates,
                        std::optional<std::string_view> overlay_release_check) {
    const auto chosen = [](std::optional<std::string_view> text) {
        const std::optional<Updates> value = text ? parse_updates(*text) : std::nullopt;
        return value && *value != Updates::Ask ? value : std::nullopt;
    };
    if (const auto value = chosen(own)) return *value;
    if (own_answer) return *own_answer ? Updates::Notify : Updates::Off;
    if (const auto value = chosen(overlay_updates)) return *value;
    return read_updates(std::nullopt, overlay_release_check, std::nullopt);
}

}  // namespace anvil::update
