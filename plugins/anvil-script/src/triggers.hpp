// anvil-script: game triggers on a scope (docs/adr/0020-game-triggers.md). No
// game knowledge: the checks of compile and evaluate that need no game, in the
// header's order, and the table of compiled triggers with their owners. The
// plugin parses and evaluates with the game's functions and passes the
// answers in.
#pragma once

#include <anvil/anvil_script.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace anvil_script {

constexpr std::size_t kMaxTriggerText = 16384;
constexpr std::size_t kMaxTriggerSource = 255;
constexpr std::size_t kMaxTriggersPerPlugin = 1024;

// A trigger's text: tab, line breaks and 0x20-0x7E, at most 16384 bytes, its
// braces balanced and its quotes closed outside comments (`#` to the line's
// end). The game's reader stops at a closing brace of its own level, so one
// too many would end the trigger there and leave the rest unread. `why` names
// what is wrong.
bool valid_trigger_text(std::string_view text, std::string& why);
// A source name: printable ASCII (0x20-0x7E), 1-255 bytes.
bool valid_trigger_source(std::string_view source);

// A scope, once checked: exactly one of province and country, and ROOT.
struct TriggerScope {
    std::int32_t province = 0;  // above 0: the scope is this province
    char country[4] = {};       // else this country
    char root[4] = {};          // ROOT; "" for the scope itself
};

// The scope checks that need no game (after the phase): exactly one of a
// province above 0 and a country, each tag three of [A-Z0-9]. The caller has
// checked that `scope` is not null and that its size covers root.
AnvilResult check_trigger_scope(const AnvilScriptTriggerScope& scope, TriggerScope& out, std::string& why);

// The compiled triggers, by the game object the plugin made for each, with
// their owners. An evaluation holds its trigger: one released meanwhile goes
// when the evaluation ends. Thread-safe.
class TriggerTable {
public:
    explicit TriggerTable(std::size_t per_owner = kMaxTriggersPerPlugin) : per_owner_(per_owner) {}

    // Whether `owner` may keep one more.
    bool room_for(const void* owner) const;
    // Keeps a new trigger of `owner`; false (nothing kept) when it has no room.
    bool add(const void* owner, void* trigger);
    // The trigger, held until finish, when it is `owner`'s; nullptr otherwise.
    void* acquire(const void* owner, const void* trigger);
    // The end of an evaluation: the trigger to destroy when it was released
    // meanwhile and this was the last evaluation holding it; nullptr otherwise.
    void* finish(const void* trigger);
    // Removes `owner`'s trigger: the trigger to destroy now, or nullptr when
    // an evaluation holds it (finish destroys it then) or it is not `owner`'s.
    void* release(const void* owner, const void* trigger);

    std::size_t size() const;
    std::size_t count(const void* owner) const;

private:
    struct Compiled {
        const void* owner = nullptr;
        int in_use = 0;
        bool released = false;
    };
    std::size_t per_owner_;
    mutable std::mutex mutex_;
    std::unordered_map<const void*, Compiled> entries_;
    std::unordered_map<const void*, std::size_t> owned_;
};

}  // namespace anvil_script
