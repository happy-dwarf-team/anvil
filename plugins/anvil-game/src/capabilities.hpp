// What anvil-game's services answer through `supports` (include/anvil/anvil_game.h,
// docs/adr/0024-how-a-service-grows.md): the values that came later than their
// function, for this game build. The answers follow from what load() found,
// so they do not change once a plugin can ask.
#pragma once

#include <anvil/anvil_game.h>

#include <cstdint>

namespace anvil_game {

// The symbol groups that some events of anvil-game.game need besides the
// session's own, which every build that has the service has.
struct EventSymbols {
    bool oos = false;      // the out-of-sync symbols: OOS
    bool world = false;    // anvil-game.world is registered: PLAYER, WAR, PENDING, PROVINCE_OWNER
    bool wars = false;     // its war list: WAR
    bool pending = false;  // its list of pending events: PENDING
    bool saves = false;    // the game's save function, hooked: SAVE
    bool loads = false;    // the game's load function, hooked: LOAD
    bool peace = false;    // the game's peace, hooked: PEACE (with the world)
    bool in_game_menu = false;  // the in-game menu's window: IN_GAME_MENU
};

constexpr bool event_supported(const EventSymbols& s, std::uint32_t capability) {
    switch (capability) {
    case ANVIL_GAME_CAN_EVENT_READY:
    case ANVIL_GAME_CAN_EVENT_FRAME:
    case ANVIL_GAME_CAN_EVENT_SESSION:
    case ANVIL_GAME_CAN_EVENT_MAIN_MENU:
    case ANVIL_GAME_CAN_EVENT_DAY:
    case ANVIL_GAME_CAN_EVENT_MONTH:
    case ANVIL_GAME_CAN_EVENT_YEAR: return true;
    case ANVIL_GAME_CAN_EVENT_OOS: return s.oos;
    case ANVIL_GAME_CAN_EVENT_PLAYER:
    case ANVIL_GAME_CAN_EVENT_PROVINCE_OWNER: return s.world;
    case ANVIL_GAME_CAN_EVENT_WAR: return s.world && s.wars;
    case ANVIL_GAME_CAN_EVENT_PENDING: return s.world && s.pending;
    case ANVIL_GAME_CAN_EVENT_SAVE: return s.saves;
    case ANVIL_GAME_CAN_EVENT_LOAD: return s.loads;
    case ANVIL_GAME_CAN_EVENT_PEACE: return s.world && s.peace;
    case ANVIL_GAME_CAN_EVENT_IN_GAME_MENU: return s.in_game_menu;
    default: return false;
    }
}

// anvil-game.world is registered only on a build with the symbols of every
// province flag, so its table has them all.
constexpr bool province_flag_supported(std::uint32_t capability) {
    return capability >= ANVIL_GAME_WORLD_CAN_PROVINCE_HRE && capability <= ANVIL_GAME_WORLD_CAN_PROVINCE_STATE;
}

}  // namespace anvil_game
