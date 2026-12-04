// anvil-game.commands with a fake game: the rules, the speed, exploring, sieges,
// event options.
#include "anvil_game/fake_commands.hpp"

namespace anvil_game_tests {

TEST_CASE("anvil-game.commands: the rules, with a fake game", "[anvil_game_plugin_tests]") {
    FakeCommands game;
    anvil_game::CommandPoster poster;
    const auto* self = reinterpret_cast<const AnvilPlugin*>(&game);
    const AnvilGameUnitRef army = {1, {"RUS"}, ANVIL_GAME_UNIT_ARMY};    // drilling
    const AnvilGameUnitRef army2 = {2, {"RUS"}, ANVIL_GAME_UNIT_ARMY};   // idle, with Moskva's 1st Army
    const AnvilGameUnitRef navy = {3, {"RUS"}, ANVIL_GAME_UNIT_NAVY};
    const AnvilGameUnitRef foreign = {9, {"TUR"}, ANVIL_GAME_UNIT_ARMY};
    const AnvilGameUnitRef gone = {7, {"RUS"}, ANVIL_GAME_UNIT_ARMY};
    game.units[1] = {0x1001, 1, ANVIL_GAME_UNIT_ARMY, 1, true, 3};
    game.units[2] = {0x1002, 2, ANVIL_GAME_UNIT_ARMY, 1, false, 1};
    game.units[3] = {0x1003, 3, ANVIL_GAME_UNIT_NAVY, 5, false, 4};
    const auto command = [](uint32_t type, uint32_t flags, std::vector<AnvilGameUnitRef>& refs) {
        AnvilGameCommand c{};
        c.size = sizeof(c);
        c.type = type;
        c.flags = flags;
        c.count = static_cast<uint32_t>(refs.size());
        c.units = refs.data();
        return c;
    };
    AnvilGameCommandResult out{};
    out.size = sizeof(out);

    // Start over a mixed selection: only the idle army; stop: only the drilling one.
    std::vector<AnvilGameUnitRef> both = {army, army2};
    AnvilGameCommand c = command(ANVIL_GAME_COMMAND_DRILL, ANVIL_GAME_COMMAND_START, both);
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1 && out.skipped == 1 && out.refused == 0 &&
          out.size == sizeof(out)));
    CHECK(((game.made == std::vector<std::string>{"drill 1002"}) && (game.submitted == std::vector<int>{0})));
    c.flags = 0;
    CHECK((poster.post(game, self, &c, nullptr) == ANVIL_OK && game.made.back() == "drill 1001"));
    // A caller built against a shorter result gets only that much.
    AnvilGameCommandResult shorter{};
    shorter.size = offsetof(AnvilGameCommandResult, skipped);
    shorter.skipped = 77;
    CHECK((poster.post(game, self, &c, &shorter) == ANVIL_OK && shorter.posted == 1 && shorter.skipped == 77 &&
          shorter.size == offsetof(AnvilGameCommandResult, skipped)));
    // A caller built against a longer one: its size comes back as what was written.
    struct Newer {
        AnvilGameCommandResult known;
        uint32_t later;
    } newer{};
    newer.known.size = sizeof(newer);
    newer.later = 77;
    CHECK((poster.post(game, self, &c, &newer.known) == ANVIL_OK && newer.known.posted == 1 &&
          newer.known.size == sizeof(AnvilGameCommandResult) && newer.later == 77));

    // Split: half, rounded up; merge: the units in one province, into the first.
    std::vector<AnvilGameUnitRef> one = {army};
    c = command(ANVIL_GAME_COMMAND_SPLIT, 0, one);
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1 && game.made.back() == "split 1001 2"));
    CHECK((anvil_game::split_count(2) == 1 && anvil_game::split_count(3) == 2 && anvil_game::split_count(40) == 20));
    c = command(ANVIL_GAME_COMMAND_MERGE, 0, both);
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1 && game.made.back() == "merge 1001 1002"));

    // Nothing posted for a bad call.
    const size_t made = game.made.size();
    const auto refused = [&](AnvilGameCommand call, AnvilResult expected) {
        return poster.post(game, self, &call, &out) == expected;
    };
    std::vector<AnvilGameUnitRef> list = {army, foreign};
    CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, list), ANVIL_ERROR_NOT_FOUND));
    list = {army, gone};
    CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, list), ANVIL_ERROR_NOT_FOUND));
    list = {navy};
    CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, ANVIL_GAME_COMMAND_START, list), ANVIL_ERROR_INVALID_ARGUMENT));
    list = {{1, {"RUS"}, ANVIL_GAME_UNIT_NAVY}};  // the army, called a navy
    CHECK(refused(command(ANVIL_GAME_COMMAND_SPLIT, 0, list), ANVIL_ERROR_INVALID_ARGUMENT));
    list = {army, army};
    CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, list), ANVIL_ERROR_INVALID_ARGUMENT));
    list = {army2};  // one regiment
    CHECK(refused(command(ANVIL_GAME_COMMAND_SPLIT, 0, list), ANVIL_ERROR_INVALID_ARGUMENT));
    CHECK(refused(command(ANVIL_GAME_COMMAND_SPLIT, 0, both), ANVIL_ERROR_INVALID_ARGUMENT));
    CHECK(refused(command(ANVIL_GAME_COMMAND_MERGE, 0, one), ANVIL_ERROR_INVALID_ARGUMENT));
    list = {army, navy};
    CHECK(refused(command(ANVIL_GAME_COMMAND_MERGE, 0, list), ANVIL_ERROR_INVALID_ARGUMENT));
    CHECK(refused(command(ANVIL_GAME_COMMAND_MERGE, ANVIL_GAME_COMMAND_START, both), ANVIL_ERROR_INVALID_ARGUMENT));
    CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0x2, both), ANVIL_ERROR_INVALID_ARGUMENT));
    CHECK(refused(command(4, 0, both), ANVIL_ERROR_INVALID_ARGUMENT));
    list.clear();
    CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, list), ANVIL_ERROR_INVALID_ARGUMENT));
    AnvilGameCommand small = command(ANVIL_GAME_COMMAND_DRILL, 0, both);
    small.size = offsetof(AnvilGameCommand, units);
    CHECK(refused(small, ANVIL_ERROR_INVALID_ARGUMENT));
    CHECK(poster.post(game, self, nullptr, &out) == ANVIL_ERROR_INVALID_ARGUMENT);
    AnvilGameCommandResult no_size{};
    c = command(ANVIL_GAME_COMMAND_DRILL, 0, both);
    CHECK(poster.post(game, self, &c, &no_size) == ANVIL_ERROR_INVALID_ARGUMENT);
    std::vector<AnvilGameUnitRef> many(65, army);
    CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, many), ANVIL_ERROR_LIMIT));
    CHECK(game.made.size() == made);

    // The caller: not a gameplay plugin, no plugin at all, suspended.
    game.affects = false;
    CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, both), ANVIL_ERROR_UNSUPPORTED));
    game.affects = true;
    CHECK(poster.post(game, nullptr, &c, &out) == ANVIL_ERROR_UNSUPPORTED);
    game.suspended = true;
    CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, both), ANVIL_ERROR_SUSPENDED));
    game.suspended = false;
    // The moment: off the main thread or between sessions, in a hot-join.
    game.is_open = false;
    CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, both), ANVIL_ERROR_WRONG_PHASE));
    game.is_open = true;
    game.hot = true;
    CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, both), ANVIL_ERROR_WRONG_PHASE));
    game.hot = false;
    // A type this build lacks; the others still work.
    game.absent = ANVIL_GAME_COMMAND_SPLIT;
    CHECK(refused(command(ANVIL_GAME_COMMAND_SPLIT, 0, one), ANVIL_ERROR_NOT_DECLARED));
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1));
    game.absent = 0;
    CHECK(game.made.size() == made + 1);

    // A refused post is freed, once, and counted.
    game.take = false;
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 0 && out.refused == 1 &&
          game.destroyed.size() == 1 && game.destroyed[0] == static_cast<int>(game.made.size()) - 1));
    game.take = true;
    // No memory: what was posted before stays posted, and is told.
    game.memory = 1;
    list = {army, {4, {"RUS"}, ANVIL_GAME_UNIT_ARMY}};
    game.units[4] = {0x1004, 4, ANVIL_GAME_UNIT_ARMY, 1, true, 2};
    AnvilGameCommand two = command(ANVIL_GAME_COMMAND_DRILL, 0, list);
    CHECK((poster.post(game, self, &two, &out) == ANVIL_ERROR_OUT_OF_MEMORY && out.posted == 1));
    game.memory = -1;

    // 256 commands a frame for every caller together, then the next frame.
    std::vector<AnvilGameUnitRef> drilling;
    for (uint64_t id = 100; id < 164; ++id) {
        game.units[id] = {0x2000 + id, id, ANVIL_GAME_UNIT_ARMY, 1, true, 2};
        drilling.push_back({id, {"RUS"}, ANVIL_GAME_UNIT_ARMY});
    }
    game.frame_number = 50;
    c = command(ANVIL_GAME_COMMAND_DRILL, 0, drilling);
    for (int i = 0; i < 4; ++i) CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 64));
    const size_t full = game.made.size();
    CHECK((refused(command(ANVIL_GAME_COMMAND_SPLIT, 0, one), ANVIL_ERROR_LIMIT) && game.made.size() == full));
    game.frame_number = 51;
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 64));
}

TEST_CASE("anvil-game.commands: the game speed, with a fake game (version 3)", "[anvil_game_plugin_tests]") {
    FakeCommands game;
    anvil_game::CommandPoster poster;
    const auto* self = reinterpret_cast<const AnvilPlugin*>(&game);
    AnvilGameCommand c{};
    c.size = sizeof(c);
    c.type = ANVIL_GAME_COMMAND_SPEED;
    c.speed = 5;
    AnvilGameCommandResult out{};
    out.size = sizeof(out);
    // From 3 to 5: two steps up, each its own command, as two clicks on +.
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 2 && out.skipped == 0 && out.refused == 0));
    CHECK(((game.made == std::vector<std::string>{"speed up", "speed up"}) && game.submitted.size() == 2));
    // Down to 1: two steps down from 3 (the fake keeps its speed: the game changes it when it runs them).
    c.speed = 1;
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 2));
    CHECK((game.made.size() == 4 && game.made[2] == "speed down" && game.made[3] == "speed down"));
    // At the speed already: skipped, nothing made.
    c.speed = 3;
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 0 && out.skipped == 1 && game.made.size() == 4));
    // The buttons would do nothing (the in-game menu, or a multiplayer client): refused, nothing made.
    game.buttons_act = false;
    c.speed = 4;
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 0 && out.refused == 1 && game.made.size() == 4));
    game.buttons_act = true;
    // The session refuses a step: freed, counted.
    game.take = false;
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 0 && out.refused == 1));
    CHECK(game.destroyed == std::vector<int>{4});
    game.take = true;
    // Arguments: a speed outside 1 .. 5, flags, units, a caller of version 2 (size without `speed`).
    const auto refused = [&](AnvilGameCommand bad, AnvilResult expected) {
        const size_t before = game.made.size();
        return poster.post(game, self, &bad, &out) == expected && game.made.size() == before;
    };
    AnvilGameCommand bad = c;
    bad.speed = 0;
    CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
    bad.speed = 6;
    CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
    bad = c;
    bad.flags = ANVIL_GAME_COMMAND_START;
    CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
    const AnvilGameUnitRef army = {1, {"RUS"}, ANVIL_GAME_UNIT_ARMY};
    bad = c;
    bad.count = 1;
    bad.units = &army;
    CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
    bad = c;
    bad.size = offsetof(AnvilGameCommand, speed);
    CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
    // The usual gates: a suspended caller, a build without the symbols, a hot-join, an unreadable speed.
    game.suspended = true;
    CHECK(refused(c, ANVIL_ERROR_SUSPENDED));
    game.suspended = false;
    game.absent = ANVIL_GAME_COMMAND_SPEED;
    CHECK(refused(c, ANVIL_ERROR_NOT_DECLARED));
    game.absent = 0;
    game.hot = true;
    CHECK(refused(c, ANVIL_ERROR_WRONG_PHASE));
    game.hot = false;
    game.readable = false;
    CHECK(refused(c, ANVIL_ERROR_INTERNAL));
    game.readable = true;
    // Bounded per frame like the other types.
    game.frame_number = 70;
    game.speed = 1;
    c.speed = 5;
    int posted = 0;
    while (poster.post(game, self, &c, &out) == ANVIL_OK) posted += static_cast<int>(out.posted);
    CHECK(posted == 256);
}

TEST_CASE("anvil-game.commands: exploring and moving, with a fake game (version 3)", "[anvil_game_plugin_tests]") {
    FakeCommands game;
    anvil_game::CommandPoster poster;
    const auto* self = reinterpret_cast<const AnvilPlugin*>(&game);
    game.units[1] = {0x1001, 1, ANVIL_GAME_UNIT_ARMY, 33, false, 3, ANVIL_GAME_MISSION_NONE};
    game.units[2] = {0x1002, 2, ANVIL_GAME_UNIT_ARMY, 34, false, 3, ANVIL_GAME_MISSION_EXPLORE_LAND};
    game.units[3] = {0x1003, 3, ANVIL_GAME_UNIT_NAVY, 1300, false, 4, ANVIL_GAME_MISSION_NONE};
    game.units[4] = {0x1004, 4, ANVIL_GAME_UNIT_NAVY, 1301, false, 4, ANVIL_GAME_MISSION_CIRCUMNAVIGATE};
    std::vector<AnvilGameUnitRef> armies = {{1, {"RUS"}, ANVIL_GAME_UNIT_ARMY}, {2, {"RUS"}, ANVIL_GAME_UNIT_ARMY}};
    std::vector<AnvilGameUnitRef> navies = {{3, {"RUS"}, ANVIL_GAME_UNIT_NAVY}, {4, {"RUS"}, ANVIL_GAME_UNIT_NAVY}};
    const auto command = [](uint32_t type, std::vector<AnvilGameUnitRef>& refs) {
        AnvilGameCommand c{};
        c.size = sizeof(c);
        c.type = type;
        c.count = static_cast<uint32_t>(refs.size());
        c.units = refs.data();
        return c;
    };
    AnvilGameCommandResult out{};
    out.size = sizeof(out);
    // Land: the army that does not explore gets the button's command, aimed at its province.
    AnvilGameCommand c = command(ANVIL_GAME_COMMAND_EXPLORE, armies);
    c.explore = ANVIL_GAME_EXPLORE_LAND;
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1 && out.skipped == 1));
    CHECK(game.made == std::vector<std::string>{"explore 1001 1 33"});
    // Circumnavigation: the fleet not on one.
    c = command(ANVIL_GAME_COMMAND_EXPLORE, navies);
    c.explore = ANVIL_GAME_EXPLORE_CIRCUMNAVIGATE;
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1 && out.skipped == 1));
    CHECK(game.made.back() == "explore 1003 4 0");
    // Stop: only the units that explore, each with the game's stop-mission command (the
    // explore command's own check refuses mission 0, anvil#787), asked first as a move is.
    std::vector<AnvilGameUnitRef> all = {armies[0], armies[1], navies[0], navies[1]};
    c = command(ANVIL_GAME_COMMAND_EXPLORE, all);
    c.explore = ANVIL_GAME_EXPLORE_STOP;
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 2 && out.skipped == 2 && out.refused == 0));
    CHECK((game.made.size() == 4 && game.made[2] == "stop 1002" && game.made[3] == "stop 1004"));
    CHECK((game.submitted.size() == 4 && game.submitted[3] == 3));
    // One the game's check refuses (a fleet whose exploration cannot be cancelled): freed, not posted.
    game.invalid = {"stop 1004"};
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1 && out.refused == 1 && out.skipped == 2));
    CHECK((game.made.size() == 6 && game.destroyed == std::vector<int>{5} && game.submitted.back() == 4));
    game.invalid.clear();
    // Wrong kinds and values: nothing made.
    const auto refused = [&](AnvilGameCommand bad, AnvilResult expected) {
        const size_t before = game.made.size();
        return poster.post(game, self, &bad, &out) == expected && game.made.size() == before;
    };
    // A build without the stop-mission command: STOP is not declared, the rest still goes.
    game.stop_present = false;
    CHECK(refused(c, ANVIL_ERROR_NOT_DECLARED));
    game.stop_present = true;
    // Running out of memory while building one: nothing more is built.
    game.memory = 0;
    CHECK((poster.post(game, self, &c, &out) == ANVIL_ERROR_OUT_OF_MEMORY && out.posted == 0));
    game.memory = -1;
    c = command(ANVIL_GAME_COMMAND_EXPLORE, navies);
    c.explore = ANVIL_GAME_EXPLORE_LAND;
    CHECK(refused(c, ANVIL_ERROR_INVALID_ARGUMENT));
    c = command(ANVIL_GAME_COMMAND_EXPLORE, armies);
    c.explore = ANVIL_GAME_EXPLORE_CIRCUMNAVIGATE;
    CHECK(refused(c, ANVIL_ERROR_INVALID_ARGUMENT));
    for (const int32_t value : {2, 3, 5, -1}) {  // an army explores no sea or coast; 5 and -1 are no value
        c.explore = value;
        CHECK(refused(c, ANVIL_ERROR_INVALID_ARGUMENT));
    }
    c.explore = ANVIL_GAME_EXPLORE_STOP;
    c.flags = ANVIL_GAME_COMMAND_START;
    CHECK(refused(c, ANVIL_ERROR_INVALID_ARGUMENT));
    c = command(ANVIL_GAME_COMMAND_EXPLORE, armies);
    c.size = offsetof(AnvilGameCommand, explore);
    CHECK(refused(c, ANVIL_ERROR_INVALID_ARGUMENT));

    // Move: one command a unit, its path replaced, or added to with QUEUE.
    const size_t before = game.made.size();
    c = command(ANVIL_GAME_COMMAND_MOVE, all);
    c.province = 50;
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 4 && out.skipped == 0 && out.refused == 0));
    CHECK((game.made.size() == before + 4 && game.made[before] == "move 1001 50" && game.made[before + 3] == "move 1004 50"));
    c = command(ANVIL_GAME_COMMAND_MOVE, armies);
    c.province = 51;
    c.flags = ANVIL_GAME_COMMAND_QUEUE;
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 2));
    CHECK(game.made.back() == "move 1002 51 queue");
    // A move the command's IsValid refuses is freed and counted, not posted.
    game.illegal = {52};
    c.province = 52;
    const size_t submitted = game.submitted.size();
    const size_t destroyed = game.destroyed.size();
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 0 && out.refused == 2));
    CHECK((game.submitted.size() == submitted && game.destroyed.size() == destroyed + 2));
    c.province = 0;
    CHECK(refused(c, ANVIL_ERROR_INVALID_ARGUMENT));
    // A province the map does not have (a mod's 5075 on a 4942-province map): the game
    // would index its province array with it unchecked, so nothing is made.
    for (const int32_t value : {4942, 5075, INT32_MAX}) {
        c.province = value;
        CHECK(refused(c, ANVIL_ERROR_NOT_FOUND));
    }
    c.province = 4941;
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 2));
    c.province = 53;
    c.flags = ANVIL_GAME_COMMAND_START;
    CHECK(refused(c, ANVIL_ERROR_INVALID_ARGUMENT));
    c.flags = 0;
    c.size = offsetof(AnvilGameCommand, province);
    CHECK(refused(c, ANVIL_ERROR_INVALID_ARGUMENT));
    c.size = sizeof(c);
    game.absent = ANVIL_GAME_COMMAND_MOVE;
    CHECK(refused(c, ANVIL_ERROR_NOT_DECLARED));
    game.absent = 0;
    std::vector<AnvilGameUnitRef> foreign = {{9, {"TUR"}, ANVIL_GAME_UNIT_ARMY}};
    c = command(ANVIL_GAME_COMMAND_MOVE, foreign);
    c.province = 53;
    CHECK(refused(c, ANVIL_ERROR_NOT_FOUND));
}

TEST_CASE("anvil-game.commands: a fleet's sea and coast exploration of a listed region (1.29.0)", "[anvil_game_plugin_tests]") {
    FakeCommands game;
    anvil_game::CommandPoster poster;
    const auto* self = reinterpret_cast<const AnvilPlugin*>(&game);
    game.units[1] = {0x1001, 1, ANVIL_GAME_UNIT_ARMY, 33, false, 3, ANVIL_GAME_MISSION_NONE};
    game.units[3] = {0x1003, 3, ANVIL_GAME_UNIT_NAVY, 1300, false, 4, ANVIL_GAME_MISSION_NONE};
    game.units[4] = {0x1004, 4, ANVIL_GAME_UNIT_NAVY, 1301, false, 4, ANVIL_GAME_MISSION_EXPLORE};
    // Fleet 3's coast list has 84 and 85, its sea list 82; fleet 4's coast list only 85.
    game.regions[{3, ANVIL_GAME_EXPLORE_COAST}] = {84, 85};
    game.regions[{3, ANVIL_GAME_EXPLORE_SEA}] = {82};
    game.regions[{4, ANVIL_GAME_EXPLORE_COAST}] = {85};
    std::vector<AnvilGameUnitRef> navies = {{3, {"RUS"}, ANVIL_GAME_UNIT_NAVY}, {4, {"RUS"}, ANVIL_GAME_UNIT_NAVY}};
    std::vector<AnvilGameUnitRef> one = {navies[0]};
    std::vector<AnvilGameUnitRef> army = {{1, {"RUS"}, ANVIL_GAME_UNIT_ARMY}};
    const auto command = [](std::vector<AnvilGameUnitRef>& refs, int32_t explore, int32_t region) {
        AnvilGameCommand c{};
        c.size = sizeof(c);
        c.type = ANVIL_GAME_COMMAND_EXPLORE;
        c.count = static_cast<uint32_t>(refs.size());
        c.units = refs.data();
        c.explore = explore;
        c.region = region;
        return c;
    };
    AnvilGameCommandResult out{};
    out.size = sizeof(out);
    // A region both fleets list: one command each, the region as the target; the
    // fleet that explores already gets it too (the game replaces its mission).
    AnvilGameCommand c = command(navies, ANVIL_GAME_EXPLORE_COAST, 85);
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 2 && out.skipped == 0 && out.refused == 0));
    CHECK((game.made == std::vector<std::string>{"explore 1003 3 85", "explore 1004 3 85"}));
    CHECK((game.region_reads == std::vector<uint64_t>{3, 4}));
    // The sea list is its own.
    c = command(one, ANVIL_GAME_EXPLORE_SEA, 82);
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1));
    CHECK(game.made.back() == "explore 1003 2 82");
    // Refused by the session: freed, as for the other types.
    game.take = false;
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 0 && out.refused == 1));
    CHECK(game.destroyed.size() == 1);
    game.take = true;

    const auto refused = [&](AnvilGameCommand bad, AnvilResult expected) {
        const size_t before = game.made.size();
        return poster.post(game, self, &bad, &out) == expected && game.made.size() == before;
    };
    // A region one fleet does not list: nothing for either fleet.
    CHECK(refused(command(navies, ANVIL_GAME_EXPLORE_COAST, 84), ANVIL_ERROR_NOT_FOUND));
    // A region of the other list, one of no list, a negative index.
    CHECK(refused(command(one, ANVIL_GAME_EXPLORE_SEA, 84), ANVIL_ERROR_NOT_FOUND));
    CHECK(refused(command(one, ANVIL_GAME_EXPLORE_COAST, 82), ANVIL_ERROR_NOT_FOUND));
    CHECK(refused(command(one, ANVIL_GAME_EXPLORE_COAST, 4000), ANVIL_ERROR_NOT_FOUND));
    CHECK(refused(command(one, ANVIL_GAME_EXPLORE_COAST, -1), ANVIL_ERROR_NOT_FOUND));
    // An empty list (a country the dialog offers nothing).
    game.regions[{3, ANVIL_GAME_EXPLORE_COAST}] = {};
    CHECK(refused(command(one, ANVIL_GAME_EXPLORE_COAST, 84), ANVIL_ERROR_NOT_FOUND));
    game.regions[{3, ANVIL_GAME_EXPLORE_COAST}] = {84, 85};
    // The read's own answer, unchanged.
    game.region_answer = ANVIL_ERROR_INTERNAL;
    CHECK(refused(command(one, ANVIL_GAME_EXPLORE_COAST, 84), ANVIL_ERROR_INTERNAL));
    game.region_answer = ANVIL_OK;
    // An army, a struct without `region`, flags.
    CHECK(refused(command(army, ANVIL_GAME_EXPLORE_SEA, 82), ANVIL_ERROR_INVALID_ARGUMENT));
    AnvilGameCommand bad = command(one, ANVIL_GAME_EXPLORE_COAST, 84);
    bad.size = offsetof(AnvilGameCommand, region);
    CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
    bad = command(one, ANVIL_GAME_EXPLORE_COAST, 84);
    bad.flags = ANVIL_GAME_COMMAND_START;
    CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
    // A caller built before `region` still explores land, circumnavigates and stops.
    std::vector<AnvilGameUnitRef> other = {navies[1]};
    bad = command(other, ANVIL_GAME_EXPLORE_STOP, 0);
    bad.size = offsetof(AnvilGameCommand, region);
    CHECK((poster.post(game, self, &bad, &out) == ANVIL_OK && out.posted == 1));
    // A build without the region read, or without EXPLORE: not declared, nothing read.
    const size_t reads = game.region_reads.size();
    game.regions_present = false;
    CHECK(refused(command(one, ANVIL_GAME_EXPLORE_COAST, 84), ANVIL_ERROR_NOT_DECLARED));
    game.regions_present = true;
    game.absent = ANVIL_GAME_COMMAND_EXPLORE;
    CHECK(refused(command(one, ANVIL_GAME_EXPLORE_COAST, 84), ANVIL_ERROR_NOT_DECLARED));
    CHECK(game.region_reads.size() == reads);
}

TEST_CASE("anvil-game.commands: siege and rebel suppression by area, with a fake game (version 3)", "[anvil_game_plugin_tests]") {
    FakeCommands game;
    anvil_game::CommandPoster poster;
    const auto* self = reinterpret_cast<const AnvilPlugin*>(&game);
    game.units[1] = {0x1001, 1, ANVIL_GAME_UNIT_ARMY, 33, false, 3};
    game.units[2] = {0x1002, 2, ANVIL_GAME_UNIT_ARMY, 34, false, 3};
    game.units[3] = {0x1003, 3, ANVIL_GAME_UNIT_NAVY, 1300, false, 4};
    game.areas = {{33, 0xA33}, {34, 0xA34}, {1300, 0}};
    std::vector<AnvilGameUnitRef> armies = {{1, {"RUS"}, ANVIL_GAME_UNIT_ARMY}, {2, {"RUS"}, ANVIL_GAME_UNIT_ARMY}};
    AnvilGameCommand c{};
    c.size = sizeof(c);
    c.type = ANVIL_GAME_COMMAND_SIEGE_AREA;
    c.count = 2;
    c.units = armies.data();
    c.province = 34;
    AnvilGameCommandResult out{};
    out.size = sizeof(out);
    // Each army's click on the area of province 34; the game posts.
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 2 && out.refused == 0));
    CHECK((game.toggled == std::vector<std::string>{"siege 1001 a34", "siege 1002 a34"}));
    CHECK((game.made.empty() && game.submitted.empty()));  // the game's function builds and posts them
    // The game says no for an area: refused.
    game.refused_areas = {0xA33};
    c.type = ANVIL_GAME_COMMAND_SUPPRESS_AREA;
    c.province = 33;
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 0 && out.refused == 2));
    CHECK(game.toggled.back() == "suppress 1002 a33");
    // No area, a navy, flags, a short struct, an absent type: nothing toggled.
    const auto refused = [&](AnvilGameCommand bad, AnvilResult expected) {
        const size_t before = game.toggled.size();
        return poster.post(game, self, &bad, &out) == expected && game.toggled.size() == before;
    };
    AnvilGameCommand bad = c;
    bad.province = 1300;
    CHECK(refused(bad, ANVIL_ERROR_NOT_FOUND));
    bad.province = 0;
    CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
    std::vector<AnvilGameUnitRef> navy = {{3, {"RUS"}, ANVIL_GAME_UNIT_NAVY}};
    bad = c;
    bad.count = 1;
    bad.units = navy.data();
    CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
    bad = c;
    bad.flags = ANVIL_GAME_COMMAND_QUEUE;
    CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
    bad = c;
    bad.size = offsetof(AnvilGameCommand, province);
    CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
    game.absent = ANVIL_GAME_COMMAND_SIEGE_AREA;
    bad = c;
    bad.type = ANVIL_GAME_COMMAND_SIEGE_AREA;
    CHECK(refused(bad, ANVIL_ERROR_NOT_DECLARED));
}

TEST_CASE("anvil-game.commands: choosing an event option, with a fake game", "[anvil_game_plugin_tests]") {
    FakeCommands game;
    anvil_game::CommandPoster poster;
    const auto* self = reinterpret_cast<const AnvilPlugin*>(&game);
    game.windows[41] = true;
    game.buttons[41] = {{0, true}, {2, false}};  // option 1 has no button: its trigger is false
    AnvilGameCommand c{};
    c.size = sizeof(c);
    c.type = ANVIL_GAME_COMMAND_EVENT_OPTION;
    c.pending_event_id = 41;
    AnvilGameCommandResult out{};
    out.size = sizeof(out);
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1 && out.skipped == 0 && out.refused == 0));
    CHECK((game.chosen == std::vector<std::string>{"41 0"}));
    // The same frame again: the window is there, already chosen.
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 0 && out.skipped == 1 && game.chosen.size() == 1));
    game.windows[41] = true;
    c.option_index = 1;
    CHECK(poster.post(game, self, &c, &out) == ANVIL_ERROR_INVALID_ARGUMENT);  // no button
    c.option_index = 2;
    CHECK(poster.post(game, self, &c, &out) == ANVIL_ERROR_WRONG_PHASE);  // disabled
    c.option_index = -1;
    CHECK(poster.post(game, self, &c, &out) == ANVIL_ERROR_INVALID_ARGUMENT);
    c.option_index = 0;
    c.pending_event_id = 42;
    CHECK(poster.post(game, self, &c, &out) == ANVIL_ERROR_NOT_FOUND);
    c.pending_event_id = 41;
    // The post's conditions fail: refused, the window left alone.
    game.post_ok = false;
    CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.refused == 1 && out.posted == 0 && game.chosen.size() == 1 &&
          game.windows[41]));
    game.post_ok = true;
    // Bad calls: units, flags, a version 1 size; the moment and the build.
    AnvilGameUnitRef unit = {1, {"RUS"}, ANVIL_GAME_UNIT_ARMY};
    AnvilGameCommand bad = c;
    bad.count = 1;
    bad.units = &unit;
    CHECK(poster.post(game, self, &bad, &out) == ANVIL_ERROR_INVALID_ARGUMENT);
    bad = c;
    bad.flags = ANVIL_GAME_COMMAND_START;
    CHECK(poster.post(game, self, &bad, &out) == ANVIL_ERROR_INVALID_ARGUMENT);
    bad = c;
    bad.size = offsetof(AnvilGameCommand, pending_event_id);
    CHECK(poster.post(game, self, &bad, &out) == ANVIL_ERROR_INVALID_ARGUMENT);
    game.hot = true;
    CHECK(poster.post(game, self, &c, &out) == ANVIL_ERROR_WRONG_PHASE);
    game.hot = false;
    game.suspended = true;
    CHECK(poster.post(game, self, &c, &out) == ANVIL_ERROR_SUSPENDED);
    game.suspended = false;
    game.absent = ANVIL_GAME_COMMAND_EVENT_OPTION;
    CHECK(poster.post(game, self, &c, &out) == ANVIL_ERROR_NOT_DECLARED);
    game.absent = 0;
    CHECK(game.chosen.size() == 1);
    // A caller built against version 1 still posts its types.
    game.units[1] = {0x1001, 1, ANVIL_GAME_UNIT_ARMY, 1, true, 3};
    AnvilGameCommand v1{};
    v1.size = offsetof(AnvilGameCommand, pending_event_id);
    v1.type = ANVIL_GAME_COMMAND_DRILL;
    v1.count = 1;
    v1.units = &unit;
    CHECK((poster.post(game, self, &v1, &out) == ANVIL_OK && out.posted == 1));
}

}  // namespace anvil_game_tests
