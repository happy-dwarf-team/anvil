#pragma once

// The `updates` setting (ADR 0026 point 15, spec §9) of the overlay and the
// Manager, and how their older settings read as it.
#include <optional>
#include <string_view>

namespace anvil::update {

enum class Updates { Ask, Off, Notify, Auto };

// "ask", "off", "notify", "auto" (or the overlay's "automatic"); nullopt for anything else.
std::optional<Updates> parse_updates(std::string_view text);
std::string_view updates_name(Updates value);

// The value a tool reads (spec §9): its own `updates` when it holds a valid
// one; else the overlay's older `release_check` ("on" reads as notify, "off"
// as off); else the Manager's older `check_releases` once the player answered
// its question (true: notify, false: off; nullopt before the answer, as
// net::manager_release_answer gives it); else ask. Pure: the tool keeps the
// older keys as they are.
Updates read_updates(std::optional<std::string_view> updates, std::optional<std::string_view> release_check,
                     std::optional<bool> check_releases_answer);

// The Manager's value (spec §9), the overlay's effective_updates seen from the
// other side: the Manager's own `updates` when it is not ask; else its older
// `check_releases` answer; else the overlay's choice in the game folder (its
// `updates`, then its older `release_check`); else ask.
Updates manager_updates(std::optional<std::string_view> own, std::optional<bool> own_answer,
                        std::optional<std::string_view> overlay_updates,
                        std::optional<std::string_view> overlay_release_check);

}  // namespace anvil::update
