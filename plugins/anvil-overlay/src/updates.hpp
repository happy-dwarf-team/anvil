// Anvil's own updates in the game (ADR 0026 points 7, 12 and 15, spec §9):
// which `updates` value counts, the question, and the notices of the update
// that anvil-update's service runs (src/update/updater_service.h). Pure
// functions from its status to notices, tested without a game or the network;
// ui.cpp asks the service and runs the actions.
#pragma once

#include "notices.hpp"
#include "update/setting.hpp"
#include "update/updater_service.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace overlay {

// The options of the `updates` setting, in settings.toml's order.
enum class UpdatesOption { Ask, Off, Notify, Auto };

// The value that counts (spec §9): the overlay's own `updates` when the player
// chose one; else its older `release_check` ("on", "off"); else the Manager's
// `updates` or its older answer in manager.toml (`manager_toml`, its text);
// else ask. `release_check` is the overlay's option name, "ask" when unset.
anvil::update::Updates effective_updates(UpdatesOption updates, std::string_view release_check,
                                         std::string_view manager_toml);

// The top-level `updates = "..."` of a TOML text such as manager.toml, before
// its first table; nullopt when it has none or another value.
std::optional<anvil::update::Updates> toml_updates(std::string_view text);

// "How should Anvil update?": "Only tell me" and "Never check", and first
// "Update automatically" when the build can update by itself (auto_available).
// It stays until answered or closed.
Notice updates_question(bool auto_available);

// The notice of the update, id "update", from the service's status: the newer
// version with Update now, the download and its steps, the version staged for
// the next start, or what failed. `notes` are the pin's "What's new" lines in
// the player's language. nullopt when there is nothing to say (no check, up to
// date, off), and for a newer version the player closed in this start
// (`offer_closed`: the offer comes back with the next start).
std::optional<Notice> update_notice(const AnvilUpdateStatus& status, const std::vector<std::string>& notes,
                                    bool offer_closed);

// "Update cancelled", with Update now: the service goes back to NEWER when
// the player cancels.
Notice update_cancelled_notice(const AnvilUpdateStatus& status);

// The progress of a running update, 0 to 1 over the five steps the player
// sees; nullopt unless it runs.
std::optional<float> update_progress(const AnvilUpdateStatus& status);

// After the loader went back (ADR 0026 point 7), id "rollback": `from`, the
// version that stopped twice (current.toml's rolled_back_from when the notice
// first showed), with "Try <new> again"; `confirming` asks first whether to try
// it at the next start; once tried again (`staged` is `from`; current.toml no
// longer names the rollback then) it says so. A version the team withdrew (status.rolled_back_withdrawn) has no
// "Try again". nullopt when `from` is "".
std::optional<Notice> rollback_notice(const AnvilUpdateStatus& status, std::string_view from, bool confirming);

// A pending version in a folder only an administrator can write (anvil#865,
// status.rollback_off), id "rollback-off": Anvil does not go back on its own
// there, and the Manager's "Go back to" does. nullopt when it is not the case
// or no version is kept to go back to.
std::optional<Notice> rollback_off_notice(const AnvilUpdateStatus& status);

// The notice of a catalog plugin's update (ADR 0026 point 10), id
// "plugin-update:<id>", from anvil-update's plugins(): the newer version with
// "Update at the next start" (and that it changes the game, when it does), the
// download, the update staged for the next start, or what failed. The running
// game keeps the plugin it loaded in every case.
Notice plugin_update_notice(const AnvilUpdatePlugin& plugin);

// The words of the setting in the panel: a sentence under each option.
std::string updates_sentence(UpdatesOption option);

}  // namespace overlay
