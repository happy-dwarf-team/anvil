#include "commands.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <new>

namespace anvil_game {
namespace {

// The caller's struct takes only what its `size` covers, and its `size` then
// says how much was written: less than the caller's own when its header is newer.
void give(AnvilGameCommandResult* out, const AnvilGameCommandResult& value) {
    if (out == nullptr) return;
    AnvilGameCommandResult copy = value;
    const auto written = static_cast<std::uint32_t>(std::min<std::size_t>(out->size, sizeof copy));
    copy.size = written;
    std::memcpy(out, &copy, written);
}

bool same_ref(const AnvilGameUnitRef& a, const AnvilGameUnitRef& b) {
    return a.id == b.id && a.kind == b.kind && std::memcmp(a.country.text, b.country.text, 3) == 0;
}

// What a caller built against version 1 sets, and what EVENT_OPTION reads.
constexpr std::uint32_t kVersion1Size = offsetof(AnvilGameCommand, pending_event_id);
constexpr std::uint32_t kEventOptionSize = offsetof(AnvilGameCommand, option_index) + sizeof(std::int32_t);
constexpr std::uint32_t kSpeedSize = offsetof(AnvilGameCommand, speed) + sizeof(std::int32_t);
constexpr std::uint32_t kExploreSize = offsetof(AnvilGameCommand, explore) + sizeof(std::int32_t);
constexpr std::uint32_t kMoveSize = offsetof(AnvilGameCommand, province) + sizeof(std::int32_t);
constexpr std::uint32_t kRegionSize = offsetof(AnvilGameCommand, region) + sizeof(std::int32_t);

// A fleet's sea or coast exploration of a region (1.29.0).
bool naval_region(std::int32_t explore) {
    return explore == ANVIL_GAME_EXPLORE_SEA || explore == ANVIL_GAME_EXPLORE_COAST;
}

bool exploring(std::int32_t mission) {
    return mission == ANVIL_GAME_MISSION_EXPLORE || mission == ANVIL_GAME_MISSION_CIRCUMNAVIGATE ||
           mission == ANVIL_GAME_MISSION_EXPLORE_LAND;
}

// The checks that need no unit: the arguments, the caller, the type, the moment.
AnvilResult check_call(CommandBackend& b, const AnvilPlugin* self, const AnvilGameCommand* c,
                       const AnvilGameCommandResult* out) {
    if (c == nullptr || c->size < kVersion1Size) return ANVIL_ERROR_INVALID_ARGUMENT;
    if (out != nullptr && out->size < sizeof(out->size)) return ANVIL_ERROR_INVALID_ARGUMENT;
    bool affects = false, suspended = false;
    if (!b.caller(self, affects, suspended) || !affects) return ANVIL_ERROR_UNSUPPORTED;
    if (suspended) return ANVIL_ERROR_SUSPENDED;
    switch (c->type) {
    case ANVIL_GAME_COMMAND_DRILL:
        if ((c->flags & ~ANVIL_GAME_COMMAND_START) != 0) return ANVIL_ERROR_INVALID_ARGUMENT;
        break;
    case ANVIL_GAME_COMMAND_MERGE:
    case ANVIL_GAME_COMMAND_SPLIT:
        if (c->flags != 0) return ANVIL_ERROR_INVALID_ARGUMENT;
        break;
    case ANVIL_GAME_COMMAND_EVENT_OPTION:
        if (c->flags != 0 || c->size < kEventOptionSize || c->count != 0 || c->units != nullptr) {
            return ANVIL_ERROR_INVALID_ARGUMENT;
        }
        break;
    case ANVIL_GAME_COMMAND_EXPLORE:
        if (c->flags != 0 || c->size < kExploreSize) return ANVIL_ERROR_INVALID_ARGUMENT;
        if (naval_region(c->explore)) {
            if (c->size < kRegionSize) return ANVIL_ERROR_INVALID_ARGUMENT;
            if (!b.regions_declared()) return ANVIL_ERROR_NOT_DECLARED;
        } else if (c->explore == ANVIL_GAME_EXPLORE_STOP) {
            if (!b.stop_declared()) return ANVIL_ERROR_NOT_DECLARED;
        } else if (c->explore != ANVIL_GAME_EXPLORE_STOP && c->explore != ANVIL_GAME_EXPLORE_LAND &&
                   c->explore != ANVIL_GAME_EXPLORE_CIRCUMNAVIGATE) {
            return ANVIL_ERROR_INVALID_ARGUMENT;
        }
        break;
    case ANVIL_GAME_COMMAND_SIEGE_AREA:
    case ANVIL_GAME_COMMAND_SUPPRESS_AREA:
        if (c->flags != 0 || c->size < kMoveSize || c->province <= 0) return ANVIL_ERROR_INVALID_ARGUMENT;
        break;
    case ANVIL_GAME_COMMAND_MOVE:
        if ((c->flags & ~ANVIL_GAME_COMMAND_QUEUE) != 0 || c->size < kMoveSize || c->province <= 0) {
            return ANVIL_ERROR_INVALID_ARGUMENT;
        }
        break;
    case ANVIL_GAME_COMMAND_SPEED:
        if (c->flags != 0 || c->size < kSpeedSize || c->count != 0 || c->units != nullptr || c->speed < 1 ||
            c->speed > 5) {
            return ANVIL_ERROR_INVALID_ARGUMENT;
        }
        break;
    default: return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    if (!b.declared(c->type)) return ANVIL_ERROR_NOT_DECLARED;
    if (!b.open() || b.hot_join()) return ANVIL_ERROR_WRONG_PHASE;
    if (c->type == ANVIL_GAME_COMMAND_EVENT_OPTION || c->type == ANVIL_GAME_COMMAND_SPEED) return ANVIL_OK;
    if (c->count == 0 || c->units == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
    if (c->count > ANVIL_GAME_COMMAND_MAX_UNITS) return ANVIL_ERROR_LIMIT;
    return ANVIL_OK;
}

// The units, each the player's own, of the kind the ref says and the type takes.
AnvilResult find_units(CommandBackend& b, const AnvilGameCommand& c, std::vector<CommandUnit>& units) {
    for (std::uint32_t i = 0; i < c.count; ++i) {
        for (std::uint32_t j = 0; j < i; ++j) {
            if (same_ref(c.units[i], c.units[j])) return ANVIL_ERROR_INVALID_ARGUMENT;
        }
        CommandUnit unit;
        if (const AnvilResult r = b.find(c.units[i], unit); r != ANVIL_OK) return r;
        if (unit.kind != c.units[i].kind) return ANVIL_ERROR_INVALID_ARGUMENT;
        if ((c.type == ANVIL_GAME_COMMAND_DRILL || c.type == ANVIL_GAME_COMMAND_SIEGE_AREA ||
             c.type == ANVIL_GAME_COMMAND_SUPPRESS_AREA) &&
            unit.kind != ANVIL_GAME_UNIT_ARMY) {
            return ANVIL_ERROR_INVALID_ARGUMENT;
        }
        if (c.type == ANVIL_GAME_COMMAND_EXPLORE &&
            ((c.explore == ANVIL_GAME_EXPLORE_LAND && unit.kind != ANVIL_GAME_UNIT_ARMY) ||
             ((c.explore == ANVIL_GAME_EXPLORE_CIRCUMNAVIGATE || naval_region(c.explore)) &&
              unit.kind != ANVIL_GAME_UNIT_NAVY))) {
            return ANVIL_ERROR_INVALID_ARGUMENT;
        }
        units.push_back(unit);
    }
    if (c.type == ANVIL_GAME_COMMAND_SPLIT && (units.size() != 1 || units[0].subunits < 2)) {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    if (c.type == ANVIL_GAME_COMMAND_MERGE) {
        if (units.size() < 2 || units[0].location == 0) return ANVIL_ERROR_INVALID_ARGUMENT;
        for (const CommandUnit& u : units) {
            if (u.kind != units[0].kind || u.location != units[0].location) return ANVIL_ERROR_INVALID_ARGUMENT;
        }
    }
    return ANVIL_OK;
}

}  // namespace

AnvilResult CommandPoster::choose(CommandBackend& b, const AnvilGameCommand& c, AnvilGameCommandResult* out) {
    AnvilGameCommandResult result{};
    result.size = sizeof(result);
    if (c.option_index < 0) return ANVIL_ERROR_INVALID_ARGUMENT;
    EventWindow window;
    if (const AnvilResult r = b.find_event_window(c.pending_event_id, c.option_index, window); r != ANVIL_OK) return r;
    if (!window.keep_alive) {
        // Chosen in this frame already: the window goes at the game's next update.
        result.skipped = 1;
        give(out, result);
        return ANVIL_OK;
    }
    if (!window.has_button) return ANVIL_ERROR_INVALID_ARGUMENT;
    if (!window.enabled) return ANVIL_ERROR_WRONG_PHASE;
    if (!b.post_allowed()) {
        // The game would close the window and drop the command: leave both alone.
        result.refused = 1;
        give(out, result);
        return ANVIL_OK;
    }
    const std::uint64_t frame = b.frame();
    if (frame != frame_) {
        frame_ = frame;
        used_ = 0;
    }
    if (used_ + 1 > ANVIL_GAME_COMMAND_MAX_PER_FRAME) return ANVIL_ERROR_LIMIT;
    ++used_;
    b.choose_option(window, c.option_index);
    result.posted = 1;
    give(out, result);
    return ANVIL_OK;
}

AnvilResult CommandPoster::set_speed(CommandBackend& b, const AnvilGameCommand& c, AnvilGameCommandResult* out) {
    AnvilGameCommandResult result{};
    result.size = sizeof(result);
    std::int32_t speed = 0;
    bool buttons_act = false;
    if (!b.game_speed(speed, buttons_act) || speed < 1 || speed > 5) return ANVIL_ERROR_INTERNAL;
    if (speed == c.speed) {
        result.skipped = 1;
        give(out, result);
        return ANVIL_OK;
    }
    if (!buttons_act) {
        // The game's buttons would do nothing: neither does the service.
        result.refused = 1;
        give(out, result);
        return ANVIL_OK;
    }
    const bool up = c.speed > speed;
    const auto steps = static_cast<std::uint32_t>(up ? c.speed - speed : speed - c.speed);
    const std::uint64_t frame = b.frame();
    if (frame != frame_) {
        frame_ = frame;
        used_ = 0;
    }
    if (used_ + steps > ANVIL_GAME_COMMAND_MAX_PER_FRAME) return ANVIL_ERROR_LIMIT;
    bool memory = true;
    for (std::uint32_t i = 0; i < steps; ++i) {
        void* made = b.make_speed_step(up);
        if (made == nullptr) {
            memory = false;
            break;
        }
        ++used_;
        if (b.submit(made)) {
            ++result.posted;
        } else {
            b.destroy(made);
            ++result.refused;
        }
    }
    give(out, result);
    return memory ? ANVIL_OK : ANVIL_ERROR_OUT_OF_MEMORY;
}

std::int32_t split_count(std::uint32_t subunits) { return static_cast<std::int32_t>((subunits + 1) / 2); }

AnvilResult CommandPoster::post(CommandBackend& b, const AnvilPlugin* self, const AnvilGameCommand* command,
                                AnvilGameCommandResult* out) {
    if (const AnvilResult r = check_call(b, self, command, out); r != ANVIL_OK) return r;
    const AnvilGameCommand& c = *command;
    if (c.type == ANVIL_GAME_COMMAND_EVENT_OPTION) return choose(b, c, out);
    if (c.type == ANVIL_GAME_COMMAND_SPEED) return set_speed(b, c, out);
    std::vector<CommandUnit> units;
    std::vector<const CommandUnit*> drills;  // DRILL and EXPLORE: the units the intent posts for
    try {
        units.reserve(c.count);
        if (const AnvilResult r = find_units(b, c, units); r != ANVIL_OK) return r;
        if (c.type == ANVIL_GAME_COMMAND_DRILL) {
            const bool start = (c.flags & ANVIL_GAME_COMMAND_START) != 0;
            for (const CommandUnit& u : units) {
                if (u.drilling != start) drills.push_back(&u);
            }
        }
        if (c.type == ANVIL_GAME_COMMAND_EXPLORE && naval_region(c.explore)) {
            // The game's command takes any region of the map: only one the
            // dialog would offer this fleet goes, for every fleet or none.
            std::vector<std::int32_t> listed;
            for (const CommandUnit& u : units) {
                listed.clear();
                if (const AnvilResult r = b.exploration_regions(u, c.explore, listed); r != ANVIL_OK) return r;
                if (std::find(listed.begin(), listed.end(), c.region) == listed.end()) return ANVIL_ERROR_NOT_FOUND;
                drills.push_back(&u);
            }
        } else if (c.type == ANVIL_GAME_COMMAND_EXPLORE) {
            for (const CommandUnit& u : units) {
                const bool post = c.explore == ANVIL_GAME_EXPLORE_STOP ? exploring(u.mission)
                                  : c.explore == ANVIL_GAME_EXPLORE_LAND
                                      ? u.mission != ANVIL_GAME_MISSION_EXPLORE_LAND
                                      : u.mission != ANVIL_GAME_MISSION_CIRCUMNAVIGATE;
                if (post) drills.push_back(&u);
            }
        }
    } catch (const std::bad_alloc&) {
        return ANVIL_ERROR_OUT_OF_MEMORY;
    }

    std::uintptr_t area = 0;
    if (c.type == ANVIL_GAME_COMMAND_SIEGE_AREA || c.type == ANVIL_GAME_COMMAND_SUPPRESS_AREA) {
        if (const AnvilResult r = b.area_of(c.province, area); r != ANVIL_OK) return r;
    }
    // The game's move command and its IsValid index the province array with
    // the id and never check it: one past the map reads after the array.
    if (c.type == ANVIL_GAME_COMMAND_MOVE && !b.province_exists(c.province)) return ANVIL_ERROR_NOT_FOUND;

    AnvilGameCommandResult result{};
    result.size = sizeof(result);
    const bool intent = c.type == ANVIL_GAME_COMMAND_DRILL || c.type == ANVIL_GAME_COMMAND_EXPLORE;
    const std::uint32_t planned = intent                              ? static_cast<std::uint32_t>(drills.size())
                                  : c.type == ANVIL_GAME_COMMAND_MOVE || c.type == ANVIL_GAME_COMMAND_SIEGE_AREA ||
                                          c.type == ANVIL_GAME_COMMAND_SUPPRESS_AREA
                                      ? c.count
                                                                      : 1;
    result.skipped = intent ? c.count - planned : 0;

    const std::uint64_t frame = b.frame();
    if (frame != frame_) {
        frame_ = frame;
        used_ = 0;
    }
    if (used_ + planned > ANVIL_GAME_COMMAND_MAX_PER_FRAME) return ANVIL_ERROR_LIMIT;

    // Every command the session refuses is freed here: the game's post
    // function leaves it to the caller, and the buttons leak it.
    const auto send = [&](void* made) {
        if (made == nullptr) return false;
        ++used_;
        if (b.submit(made)) {
            ++result.posted;
        } else {
            b.destroy(made);
            ++result.refused;
        }
        return true;
    };
    bool memory = true;
    switch (c.type) {
    case ANVIL_GAME_COMMAND_DRILL:
        for (const CommandUnit* u : drills) {
            if (!(memory = send(b.make_drill(*u)))) break;
        }
        break;
    case ANVIL_GAME_COMMAND_EXPLORE:
        for (const CommandUnit* u : drills) {
            if (c.explore == ANVIL_GAME_EXPLORE_STOP) {
                // The stop-mission command, asked first as a move is: the game
                // refuses it for a fleet whose exploration cannot be cancelled.
                void* made = b.make_stop(*u);
                if (made == nullptr) {
                    memory = false;
                    break;
                }
                if (!b.valid(made)) {
                    ++used_;
                    b.destroy(made);
                    ++result.refused;
                    continue;
                }
                send(made);
                continue;
            }
            // The land button's target is the army's province, the dialog's
            // sea and coast entries' the region; the others take none.
            const std::int32_t target = c.explore == ANVIL_GAME_EXPLORE_LAND ? u->location
                                        : naval_region(c.explore)         ? c.region
                                                                          : 0;
            if (!(memory = send(b.make_explore(*u, c.explore, target)))) break;
        }
        break;
    case ANVIL_GAME_COMMAND_MOVE: {
        const bool clear_previous = (c.flags & ANVIL_GAME_COMMAND_QUEUE) == 0;
        for (const CommandUnit& u : units) {
            void* made = b.make_move(u, c.province, clear_previous);
            if (made == nullptr) {
                memory = false;
                break;
            }
            if (!b.valid(made)) {
                // As the right-click: a move the game says no to is not posted.
                ++used_;
                b.destroy(made);
                ++result.refused;
                continue;
            }
            send(made);
        }
        break;
    }
    case ANVIL_GAME_COMMAND_SIEGE_AREA:
    case ANVIL_GAME_COMMAND_SUPPRESS_AREA: {
        // The game builds and posts the command itself, from the click's function.
        for (const CommandUnit& u : units) {
            ++used_;
            if (b.toggle_area(c.type, u, area)) {
                ++result.posted;
            } else {
                ++result.refused;
            }
        }
        break;
    }
    case ANVIL_GAME_COMMAND_SPLIT: memory = send(b.make_split(units[0], split_count(units[0].subunits))); break;
    case ANVIL_GAME_COMMAND_MERGE:
        try {
            memory = send(b.make_merge(units));
        } catch (const std::bad_alloc&) {
            memory = false;
        }
        break;
    }
    give(out, result);
    return memory ? ANVIL_OK : ANVIL_ERROR_OUT_OF_MEMORY;
}

bool command_supported(CommandBackend& b, std::uint32_t capability) {
    static_assert(ANVIL_GAME_COMMANDS_CAN_DRILL == ANVIL_GAME_COMMAND_DRILL &&
                      ANVIL_GAME_COMMANDS_CAN_SUPPRESS_AREA == ANVIL_GAME_COMMAND_SUPPRESS_AREA,
                  "a command type's capability is its type's number");
    if (capability == ANVIL_GAME_COMMANDS_CAN_EXPLORE_SEA || capability == ANVIL_GAME_COMMANDS_CAN_EXPLORE_COAST) {
        return b.declared(ANVIL_GAME_COMMAND_EXPLORE) && b.regions_declared();
    }
    return capability >= ANVIL_GAME_COMMANDS_CAN_DRILL && capability <= ANVIL_GAME_COMMANDS_CAN_SUPPRESS_AREA &&
           b.declared(capability);
}

}  // namespace anvil_game
