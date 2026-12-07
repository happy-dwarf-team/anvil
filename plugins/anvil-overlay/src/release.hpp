// The overlay's older release check (design §15, ADR 0005): the notice of a
// newer Anvil on GitHub, used without the anvil-update plugin (updates.hpp).
// Pure functions, tested without a game or the network; ui.cpp runs the check
// on a worker thread.
#pragma once

#include "net/release_check.hpp"
#include "notices.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace overlay {

// The options of the `release_check` setting, in settings.toml's order.
enum class ReleaseConsent { Ask, On, Off };

// The notice of `latest` when it is newer than `running` (the core's Anvil
// version) and the player did not close the notice of that tag before
// (`dismissed`): its version, how to update, a link to its page.
std::optional<Notice> release_notice(const anvil::net::Release& latest, std::string_view running,
                                     std::string_view dismissed);

// The first line of the file that remembers the closed notice, trimmed; ""
// when there is none.
std::string dismissed_tag(std::string_view file_text);

}  // namespace overlay
