#pragma once

#include "i18n/message.hpp"

#include <string>

namespace anvil {

// What kind of reason skips a plugin; the start-up benchmark's record names it
// (skip_kind_name: "other", "safe_mode", ...).
enum class SkipKind { other, safe_mode, conflict, dependency, verification, approval };

const char* skip_kind_name(SkipKind kind);  // "other", "safe_mode", ...

// Why a plugin does not load at a start, or why its load failed. It is made
// once, where that is decided (the plugin's check, the resolver, the start
// plan, the plugin set's load), and every layer after it carries it as it is:
// the resolver's Skipped, the plan's PlannedPlugin, the plugin set's Outcome,
// and anvil.control, which hands out its words. Those words come from its
// message here and nowhere else: the English words for anvil.log, `anvil
// check` and anvil.control's `reason`, and the message by code (i18n::serialize)
// that anvil.control's `reason_message` carries and the apps show in the
// player's language.
class LoadReason {
public:
    LoadReason() = default;  // none: the plugin loads
    // NOLINTNEXTLINE: a message is a reason
    LoadReason(i18n::Message why, SkipKind kind = SkipKind::other, bool disabled = false);

    const i18n::Message& why() const { return why_; }
    const std::string& english() const { return english_; }
    const std::string& message() const { return message_; }
    bool empty() const { return why_.empty(); }

    SkipKind kind = SkipKind::other;  // a skip's kind; not used while `disabled`
    // The player's switch, all plugins off, or the benchmark arm: not a fault.
    bool disabled = false;
    bool benchmark_arm = false;      // disabled by the arm of a benchmark start
    bool awaiting_approval = false;  // a plugin from a mod that waits for the player's approval

    bool operator==(const LoadReason&) const = default;

private:
    i18n::Message why_;
    std::string english_;  // i18n::english(why_)
    std::string message_;  // i18n::serialize(why_)
};

}  // namespace anvil
