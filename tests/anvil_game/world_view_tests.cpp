// anvil-game.world on the loaded plugin: pending events, statistics, modifiers,
// the province view, the selection, regions and diplomacy.
// The cases run in this order, after those of the files before this one in
// CMakeLists.txt (anvil_game_plugin_tests).
#include "anvil_game/loaded.hpp"

namespace anvil_game_tests {

anvil_test::Sequence world_view_sequence() {
    // After the cases before it, which load the plugin.
    if (plugin == nullptr || service == nullptr) co_return anvil_test::kStopFailed;

    co_yield "anvil-game.world: pending events and statistics";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && ANVIL_GAME_WORLD_HAS(world, country_statistics)));
        if (world == nullptr) return;
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        FakeWorld::set(game.root, 0x1E60, game_tag("RUS", 0));
        frame(game.app, 1);
        AnvilGameSession session{};
        CHECK(service->session(&session) == 1);
        pending_heard.clear();
        fake.install_events(game.root);

        // The frame the entries appear in: none counts yet.
        int32_t ids[8] = {};
        uint32_t count = 99;
        g_in_frame_handler = [&] {
            CHECK((world->pending_events(nullptr, ids, 8, &count) == ANVIL_OK && count == 0));
        };
        frame(game.app, 1);
        CHECK((pending_heard.empty() && g_in_frame_handler == nullptr));
        CHECK(world->pending_events(nullptr, ids, 8, &count) == ANVIL_ERROR_WRONG_PHASE);  // between frames

        // The next frame: the player's three are told, TUR's is not.
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK((world->pending_events(nullptr, ids, 8, &count) == ANVIL_OK && count == 3 && ids[0] == 5 &&
                  ids[1] == 6 && ids[2] == 8));
            CHECK((world->pending_events("rus", ids, 1, &count) == ANVIL_OK && count == 3 && ids[0] == 5));
            CHECK((world->pending_events("TUR", ids, 8, &count) == ANVIL_OK && count == 1 && ids[0] == 7));
            CHECK((world->pending_events("O00", nullptr, 0, &count) == ANVIL_OK && count == 0));
            CHECK((world->pending_events("SWE", ids, 8, &count) == ANVIL_ERROR_NOT_FOUND &&
                  world->pending_events("RU", ids, 8, &count) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->pending_events(nullptr, nullptr, 8, &count) == ANVIL_ERROR_INVALID_ARGUMENT));

            AnvilGamePendingEvent e{};
            e.size = sizeof(e);
            CHECK((world->pending_event(5, &e) == ANVIL_OK && e.size == sizeof(e) && e.pending_id == 5 &&
                  std::strcmp(e.country.text, "RUS") == 0 && e.province == 0 && e.options == 3 && e.flags == 0 &&
                  e.auto_select.year == 1719 && e.auto_select.month == 7 && e.auto_select.day == 17 &&
                  e.auto_select.session == session.number));
            CHECK((world->pending_event(6, &e) == ANVIL_OK && std::strcmp(e.country.text, "RUS") == 0 && e.province == 1));
            CHECK((world->pending_event(7, &e) == ANVIL_OK && std::strcmp(e.country.text, "TUR") == 0 &&
                  e.flags == ANVIL_GAME_PENDING_HIDDEN && e.options == 1));
            CHECK((world->pending_event(8, &e) == ANVIL_OK && std::strcmp(e.country.text, "RUS") == 0));
            CHECK((world->pending_event(9, &e) == ANVIL_ERROR_NOT_FOUND &&
                  world->pending_event(5, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));
            // A struct as an older header knows it: nothing behind its size is written.
            struct Older {
                uint32_t size;
                int32_t pending_id;
                uint32_t guard;
            } older{offsetof(AnvilGamePendingEvent, country), 0, 0xA5A5A5A5u};
            CHECK((world->pending_event(5, reinterpret_cast<AnvilGamePendingEvent*>(&older)) == ANVIL_OK &&
                  older.pending_id == 5 && older.guard == 0xA5A5A5A5u));

            char text[64] = {};
            uint32_t length = 0;
            CHECK((world->pending_event_key(5, text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "flavor_rus.1") == 0 && length == 12));
            CHECK((world->pending_event_title(5, text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "flavor_rus.1.t") == 0));
            CHECK((world->pending_event_key(7, text, 8, &length) == ANVIL_OK && std::strcmp(text, "an_even") == 0 &&
                  length == fake.long_event_key.size()));
            CHECK(world->pending_event_title(9, text, sizeof text, &length) == ANVIL_ERROR_NOT_FOUND);

            AnvilGameStatisticPoint points[4] = {};
            CHECK((world->country_statistics("rus", ANVIL_GAME_STATISTIC_INCOME, points, 4, &count) == ANVIL_OK &&
                  count == 2 && points[0].year == 1717 && points[0].value == 0 && points[1].year == 1718 &&
                  points[1].value == 1584));
            CHECK((world->country_statistics("TUR", ANVIL_GAME_STATISTIC_INCOME, points, 1, &count) == ANVIL_OK &&
                  count == 1 && points[0].value == 2210));
            CHECK((world->country_statistics("RUS", ANVIL_GAME_STATISTIC_INCOME, nullptr, 0, &count) == ANVIL_OK &&
                  count == 2));
            CHECK((world->country_statistics("RUS", ANVIL_GAME_STATISTIC_SCORE, points, 4, &count) == ANVIL_ERROR_NOT_FOUND &&
                  world->country_statistics("SWE", ANVIL_GAME_STATISTIC_INCOME, points, 4, &count) == ANVIL_ERROR_NOT_FOUND &&
                  world->country_statistics("RUS", 4, points, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country_statistics("RU", 0, points, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT));
            // Years and values that disagree cost that answer.
            FakeWorld::set(fake.series_nodes[1], 0x80, reinterpret_cast<uintptr_t>(fake.rus_years + 1));
            CHECK(world->country_statistics("RUS", ANVIL_GAME_STATISTIC_INCOME, points, 4, &count) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.series_nodes[1], 0x80, reinterpret_cast<uintptr_t>(fake.rus_years + 2));
        };
        frame(game.app, 1);
        CHECK(ran);
        CHECK((pending_heard == std::vector<std::string>{"added 5 RUS", "added 6 RUS", "added 8 RUS"}));
        frame(game.app, 1);
        CHECK(pending_heard.size() == 3);

        // The last one is chosen: told once. An AI's event for one frame and one
        // of the player's that leaves at once (hidden, or a duplicate) are never told.
        pending_heard.clear();
        FakeWorld::set(game.root, 0x1EAC, int32_t{3});
        frame(game.app, 1);
        CHECK((pending_heard == std::vector<std::string>{"removed 8 RUS"}));
        fake.set_entry(3, 9, fake.event_b, fake.scopes[4], 0);
        fake.set_entry(4, 10, fake.event_a, fake.scopes[0], 0);
        FakeWorld::set(game.root, 0x1EAC, int32_t{5});
        g_in_frame_handler = [&] {
            CHECK((world->pending_events("TUR", ids, 8, &count) == ANVIL_OK && count == 1 && ids[0] == 7));
            CHECK(world->pending_event_key(9, nullptr, 0, nullptr) == ANVIL_ERROR_NOT_FOUND);
        };
        frame(game.app, 1);
        FakeWorld::set(game.root, 0x1EAC, int32_t{3});
        frame(game.app, 1);
        CHECK((pending_heard.size() == 1 && g_in_frame_handler == nullptr));

        // Observe mode: no own country, so NULL is NOT_FOUND, and a new baseline.
        FakeWorld::set(game.root, 0x1E60, game_tag("O00", 2, 7));
        FakeWorld::set(game.root, 0x1E68, game_tag("RUS", 0));
        g_in_frame_handler = [&] {
            CHECK(world->pending_events(nullptr, ids, 8, &count) == ANVIL_ERROR_NOT_FOUND);
            CHECK((world->pending_events("RUS", ids, 8, &count) == ANVIL_OK && count == 2));
        };
        frame(game.app, 1);
        FakeWorld::set(game.root, 0x1E60, game_tag("RUS", 0));
        FakeWorld::set(game.root, 0x1E68, game_tag("---", 0, 0, 0));
        frame(game.app, 1);
        CHECK(pending_heard.size() == 1);

        // A save loaded from the game: the new list counts at once, and nothing is told.
        const auto set_session = reinterpret_cast<void (*)(void*, void*)>(image.address(0x756A30));
        fake.set_entry(2, 11, fake.event_a, fake.scopes[0], 0);
        set_session(game.root, game.session);
        g_in_frame_handler = [&] {
            CHECK((world->pending_events(nullptr, ids, 8, &count) == ANVIL_OK && count == 3 && ids[2] == 11));
        };
        frame(game.app, 1);
        CHECK((pending_heard.size() == 1 && g_in_frame_handler == nullptr));
        frame(game.app, 1);
        CHECK(pending_heard.size() == 1);

        FakeWorld::set(game.root, 0x1EAC, int32_t{0});
        frame(game.app, 1);
        pending_heard.clear();

        // Absent on a build: NOT_DECLARED.
        anvil_game::WorldLayout l;
        std::vector<anvil_game::PendingKey> keys;
        std::vector<AnvilGameStatisticPoint> points;
        AnvilGamePendingEvent none{};
        std::string text;
        CHECK((anvil_game::read_pending_keys(l, keys) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_pending(l, {}, none) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_pending_text(l, {}, true, text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_statistics(l, "RUS", 0, points) == ANVIL_ERROR_NOT_DECLARED));
    });

    co_yield "anvil-game.world: timed modifiers and the province view";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && ANVIL_GAME_WORLD_HAS(world, province_view)));
        if (world == nullptr) return;
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_timed(game.session, image);
        game.set_session(game.session);
        frame(game.app, 1);
        AnvilGameSession session{};
        CHECK(service->session(&session) == 1);

        AnvilGameTimedModifier list[4] = {};
        uint32_t count = 0;
        std::int32_t province = 0;
        CHECK((world->country_timed_modifiers("RUS", list, 4, &count) == ANVIL_ERROR_WRONG_PHASE &&
              world->province_view(&province) == ANVIL_ERROR_WRONG_PHASE));  // between frames
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK((world->country_timed_modifiers("rus", list, 4, &count) == ANVIL_OK && count == 3));
            CHECK((list[0].flags == ANVIL_GAME_TIMED_HIDDEN && list[0].start.year == 1715 && list[0].start.month == 1 &&
                  list[0].start.day == 1 && list[0].end.year == 1725 && list[0].end.session == session.number &&
                  list[0].end.size == sizeof(AnvilGameDate)));
            CHECK((list[1].flags == (ANVIL_GAME_TIMED_RULER | ANVIL_GAME_TIMED_NO_END | ANVIL_GAME_TIMED_NO_START) &&
                  list[1].start.year == 0 && list[1].end.year == 0 && list[1].end.size == 0));
            CHECK((list[2].flags == ANVIL_GAME_TIMED_NO_END && list[2].start.year == 1719 && list[2].end.year == 0));
            CHECK((world->country_timed_modifiers("RUS", list, 1, &count) == ANVIL_OK && count == 3));
            CHECK((world->country_timed_modifiers("TUR", nullptr, 0, &count) == ANVIL_OK && count == 0));
            CHECK((world->country_timed_modifiers("XXX", list, 4, &count) == ANVIL_ERROR_NOT_FOUND &&
                  world->country_timed_modifiers(nullptr, list, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country_timed_modifiers("RUS", nullptr, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT));
            char keys[96] = {};
            uint32_t length = 0;
            const std::string all = fake.timed_texts[0] + '\0' + fake.timed_texts[1] + '\0' + fake.timed_texts[0] + '\0';
            CHECK((world->country_timed_modifier_keys("RUS", keys, sizeof keys, &length) == ANVIL_OK &&
                  length == all.size() && std::memcmp(keys, all.data(), all.size()) == 0));
            std::memset(keys, 0x7F, sizeof keys);
            CHECK((world->country_timed_modifier_keys("RUS", keys, 35, &length) == ANVIL_OK && length == all.size() &&
                  std::strcmp(keys, fake.timed_texts[0].c_str()) == 0 && keys[31] == 0x7F));  // whole keys only
            CHECK((world->country_timed_modifier_keys("RUS", nullptr, 0, &length) == ANVIL_OK && length == all.size()));
            CHECK((world->province_timed_modifiers(1, list, 4, &count) == ANVIL_OK && count == 1 &&
                  list[0].flags == ANVIL_GAME_TIMED_HIDDEN && list[0].end.year == 1725));
            CHECK((world->province_timed_modifier_keys(1, keys, sizeof keys, &length) == ANVIL_OK &&
                  length == fake.timed_texts[0].size() + 1 && keys == fake.timed_texts[0]));
            CHECK((world->province_timed_modifiers(2, list, 4, &count) == ANVIL_OK && count == 0));
            CHECK(world->province_timed_modifiers(4, list, 4, &count) == ANVIL_ERROR_NOT_FOUND);
            // The province's triggered modifiers: their keys, in the array's order.
            CHECK(ANVIL_GAME_WORLD_HAS(world, province_triggered_modifier_keys));
            const std::string triggered = fake.triggered_texts[0] + '\0' + fake.triggered_texts[1] + '\0';
            CHECK((world->province_triggered_modifier_keys(1, keys, sizeof keys, &length) == ANVIL_OK &&
                  length == triggered.size() && std::memcmp(keys, triggered.data(), triggered.size()) == 0));
            std::memset(keys, 0x7F, sizeof keys);
            CHECK((world->province_triggered_modifier_keys(1, keys, 20, &length) == ANVIL_OK &&
                  length == triggered.size() && keys == fake.triggered_texts[0] && keys[15] == 0x7F));
            CHECK((world->province_triggered_modifier_keys(1, nullptr, 0, &length) == ANVIL_OK &&
                  length == triggered.size()));
            CHECK((world->province_triggered_modifier_keys(2, keys, sizeof keys, &length) == ANVIL_OK && length == 0));
            CHECK(world->province_triggered_modifier_keys(4, keys, sizeof keys, &length) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->province_triggered_modifier_keys(1, nullptr, 4, &length) == ANVIL_ERROR_INVALID_ARGUMENT);
            FakeWorld::set(fake.province(1), 0x31C, int32_t{-1});
            CHECK(world->province_triggered_modifier_keys(1, keys, sizeof keys, &length) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.province(1), 0x31C, int32_t{2});
            fake.moskva_triggered[1] = 0;
            CHECK(world->province_triggered_modifier_keys(1, keys, sizeof keys, &length) == ANVIL_ERROR_INTERNAL);
            fake.moskva_triggered[1] = reinterpret_cast<uintptr_t>(fake.triggered_modifiers[1]);
            // Religion, culture and trade goods: the script keys.
            CHECK((ANVIL_GAME_WORLD_HAS(world, province_key) && ANVIL_GAME_WORLD_HAS(world, country_key)));
            char key_text[16] = {};
            CHECK((world->province_key(1, ANVIL_GAME_KEY_RELIGION, key_text, sizeof key_text, &length) == ANVIL_OK &&
                  length == 8 && std::string(key_text) == "orthodox"));
            CHECK((world->province_key(1, ANVIL_GAME_KEY_CULTURE, key_text, sizeof key_text, &length) == ANVIL_OK &&
                  length == 7 && std::string(key_text) == "russian"));
            CHECK((world->province_key(1, ANVIL_GAME_KEY_TRADE_GOODS, key_text, sizeof key_text, &length) ==
                      ANVIL_OK &&
                  length == 5 && std::string(key_text) == "grain"));
            CHECK((world->province_key(1, ANVIL_GAME_KEY_RELIGION, nullptr, 0, &length) == ANVIL_OK && length == 8));
            std::memset(key_text, 0x7F, sizeof key_text);
            CHECK((world->province_key(1, ANVIL_GAME_KEY_RELIGION, key_text, 5, &length) == ANVIL_OK && length == 8 &&
                  std::string(key_text) == "orth" && key_text[5] == 0x7F));
            CHECK(world->province_key(2, ANVIL_GAME_KEY_RELIGION, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            CHECK(world->province_key(2, ANVIL_GAME_KEY_TRADE_GOODS, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            CHECK(world->province_key(4, ANVIL_GAME_KEY_RELIGION, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            CHECK((world->province_key(1, ANVIL_GAME_KEY_RELIGION_GROUP, key_text, sizeof key_text, &length) ==
                      ANVIL_OK &&
                  length == 9 && std::string(key_text) == "christian"));
            CHECK((world->province_key(1, ANVIL_GAME_KEY_CULTURE_GROUP, key_text, sizeof key_text, &length) ==
                      ANVIL_OK &&
                  length == 11 && std::string(key_text) == "east_slavic"));
            CHECK(world->province_key(2, ANVIL_GAME_KEY_CULTURE_GROUP, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            CHECK((world->country_key("RUS", ANVIL_GAME_KEY_RELIGION_GROUP, key_text, sizeof key_text, &length) ==
                      ANVIL_OK &&
                  std::string(key_text) == "christian"));
            CHECK((world->country_key("RUS", ANVIL_GAME_KEY_CULTURE_GROUP, key_text, sizeof key_text, &length) ==
                      ANVIL_OK &&
                  std::string(key_text) == "east_slavic"));
            // A religion without a group: NOT_FOUND.
            FakeWorld::set(fake.orthodox, 0xD8, uintptr_t{0});
            CHECK(world->country_key("RUS", ANVIL_GAME_KEY_RELIGION_GROUP, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            FakeWorld::set(fake.orthodox, 0xD8, reinterpret_cast<uintptr_t>(fake.christian));
            // Places: area, region, superregion and continent, the province's only.
            char place[32] = {};
            CHECK((world->province_key(1, ANVIL_GAME_KEY_AREA, place, sizeof place, &length) == ANVIL_OK &&
                  length == 11 && std::string(place) == "moskva_area"));
            CHECK((world->province_key(1, ANVIL_GAME_KEY_REGION, place, sizeof place, &length) == ANVIL_OK &&
                  std::string(place) == "russia_region"));
            CHECK((world->province_key(1, ANVIL_GAME_KEY_SUPERREGION, place, sizeof place, &length) == ANVIL_OK &&
                  std::string(place) == "eu_superregion"));
            CHECK((world->province_key(1, ANVIL_GAME_KEY_CONTINENT, place, sizeof place, &length) == ANVIL_OK &&
                  length == 6 && std::string(place) == "europe"));
            CHECK((world->province_key(2, ANVIL_GAME_KEY_AREA, place, sizeof place, &length) == ANVIL_ERROR_NOT_FOUND &&
                  world->province_key(2, ANVIL_GAME_KEY_REGION, place, sizeof place, &length) ==
                      ANVIL_ERROR_NOT_FOUND &&
                  world->province_key(2, ANVIL_GAME_KEY_CONTINENT, place, sizeof place, &length) ==
                      ANVIL_ERROR_NOT_FOUND));
            // An area without a region: NOT_FOUND for the region, the area still answers.
            FakeWorld::set(fake.moskva_area, 0x18, uintptr_t{0});
            CHECK((world->province_key(1, ANVIL_GAME_KEY_REGION, place, sizeof place, &length) ==
                      ANVIL_ERROR_NOT_FOUND &&
                  world->province_key(1, ANVIL_GAME_KEY_AREA, place, sizeof place, &length) == ANVIL_OK));
            FakeWorld::set(fake.moskva_area, 0x18, reinterpret_cast<uintptr_t>(fake.russia_region));
            CHECK(world->country_key("RUS", ANVIL_GAME_KEY_CONTINENT, place, sizeof place, &length) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            // The trade node, the province's only.
            CHECK((world->province_key(1, ANVIL_GAME_KEY_TRADE_NODE, place, sizeof place, &length) == ANVIL_OK &&
                  length == 8 && std::string(place) == "novgorod"));
            CHECK(world->province_key(2, ANVIL_GAME_KEY_TRADE_NODE, place, sizeof place, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            FakeWorld::set(fake.novgorod_node, 0xA8, uintptr_t{0});
            CHECK(world->province_key(1, ANVIL_GAME_KEY_TRADE_NODE, place, sizeof place, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            FakeWorld::set(fake.novgorod_node, 0xA8, reinterpret_cast<uintptr_t>(fake.novgorod_definition));
            CHECK(world->country_key("RUS", ANVIL_GAME_KEY_TRADE_NODE, place, sizeof place, &length) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->province_key(1, 10, key_text, sizeof key_text, &length) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->province_key(1, ANVIL_GAME_KEY_RELIGION, nullptr, 4, &length) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK((world->country_key("RUS", ANVIL_GAME_KEY_RELIGION, key_text, sizeof key_text, &length) ==
                      ANVIL_OK &&
                  std::string(key_text) == "orthodox"));
            CHECK((world->country_key("rus", ANVIL_GAME_KEY_CULTURE, key_text, sizeof key_text, &length) == ANVIL_OK &&
                  std::string(key_text) == "russian"));
            CHECK(world->country_key("TUR", ANVIL_GAME_KEY_RELIGION, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            CHECK(world->country_key("RUS", ANVIL_GAME_KEY_TRADE_GOODS, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->country_key("XXX", ANVIL_GAME_KEY_RELIGION, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            CHECK(world->country_key(nullptr, ANVIL_GAME_KEY_RELIGION, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            FakeWorld::set_key(fake.russian + 0x48, "russian_\x80");
            CHECK((world->country_key("RUS", ANVIL_GAME_KEY_CULTURE, key_text, sizeof key_text, &length) == ANVIL_OK &&
                  std::string(key_text) == "russian_\xE2\x82\xAC"));
            FakeWorld::set_key(fake.russian + 0x48, "russian");
            // A broken key string costs that answer.
            FakeWorld::set(fake.grain, 0x18 + 0x10, uint64_t{0x10});
            FakeWorld::set(fake.grain, 0x18 + 0x18, uint64_t{0x8});
            CHECK(world->province_key(1, ANVIL_GAME_KEY_TRADE_GOODS, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_INTERNAL);
            FakeWorld::set_key(fake.grain + 0x18, "grain");
            // A broken list costs that answer.
            FakeWorld::set(fake.timed[1], 0x30, uintptr_t{0});
            CHECK(world->country_timed_modifiers("RUS", list, 4, &count) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.timed[1], 0x30, reinterpret_cast<uintptr_t>(fake.static_modifiers[1]));

            CHECK((world->province_view(&province) == ANVIL_OK && province == 1));
            CHECK(world->province_view(nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
            fake.view_window[0x30 + 0xC5] = 0;  // the player closed it
            CHECK(world->province_view(&province) == ANVIL_ERROR_NOT_FOUND);
            fake.view_window[0x30 + 0xC5] = 1;
            FakeWorld::set(fake.province_view, 0x958, reinterpret_cast<uintptr_t>(fake.province(1) + 8));
            CHECK(world->province_view(&province) == ANVIL_ERROR_INTERNAL);  // not a province of the array
            FakeWorld::set(fake.province_view, 0x958, reinterpret_cast<uintptr_t>(fake.province(3)));
            CHECK((world->province_view(&province) == ANVIL_OK && province == 3));
            FakeWorld::set(fake.selection_object, 0x10, uintptr_t{0});
            CHECK(world->province_view(&province) == ANVIL_ERROR_NOT_FOUND);
            FakeWorld::set(game.session, 0x1220, uintptr_t{0});
            CHECK(world->province_view(&province) == ANVIL_ERROR_NOT_FOUND);
        };
        frame(game.app, 1);
        CHECK(ran);
        g_in_frame_handler = nullptr;

        anvil_game::WorldLayout l;
        std::vector<anvil_game::TimedEntry> none;
        std::int32_t id = 0;
        std::string text;
        CHECK((anvil_game::read_country_timed(l, "RUS", none) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_province_timed(l, 1, none) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_province_triggered(l, 1, none) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_province_key(l, 1, ANVIL_GAME_KEY_RELIGION, text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_country_key(l, "RUS", ANVIL_GAME_KEY_CULTURE, text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_province_view(l, id) == ANVIL_ERROR_NOT_DECLARED));
        CHECK((anvil_game::read_province_key(l, 1, ANVIL_GAME_KEY_AREA, text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_province_key(l, 1, ANVIL_GAME_KEY_TRADE_NODE, text) == ANVIL_ERROR_NOT_DECLARED));
        // A port with the keys but not their groups: only the groups are NOT_DECLARED.
        l.religion_key = 0x90;
        CHECK((anvil_game::read_province_key(l, 1, ANVIL_GAME_KEY_RELIGION_GROUP, text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_country_key(l, "RUS", ANVIL_GAME_KEY_CULTURE_GROUP, text) ==
                  ANVIL_ERROR_NOT_DECLARED));
    });

    co_yield "anvil-game.world: the selected province, the province and the unit under a point";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && ANVIL_GAME_WORLD_HAS(world, province_at)));
        if (world == nullptr || !ANVIL_GAME_WORLD_HAS(world, province_at)) return;
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_timed(game.session, image);  // the selection object at session+0x1220
        // The map: session+0x330 holds the map input, whose +0x360 is the graphical map.
        alignas(8) static uint8_t map_input[0x400] = {};
        alignas(8) static uintptr_t graphical_map[4] = {};
        graphical_map[0] = image.address(0x1D57E38);
        FakeWorld::set(game.session, 0x330, reinterpret_cast<uintptr_t>(map_input));
        FakeWorld::set(map_input, 0x360, reinterpret_cast<uintptr_t>(graphical_map));
        // province_from_point and selectable_at_point: after their declared bytes
        // (26 and 23, NOPs), jumps to the stand-ins.
        constexpr uint32_t kPick = 0x10A3DD0;
        image.jump(kPick + 26, &fake_pick);
        constexpr uint32_t kSelectable = 0x10A46C0;
        image.jump(kSelectable + 23, &fake_selectable);
        fake.install_units(game.session, image);
        const uintptr_t root = reinterpret_cast<uintptr_t>(game.root);
        std::memcpy(image.base + 0x233FE78, &root, sizeof(root));
        game.set_session(game.session);
        frame(game.app, 1);

        std::int32_t province = -1;
        CHECK((world->selected_province(&province) == ANVIL_ERROR_WRONG_PHASE &&
              world->province_at(3, 700, &province) == ANVIL_ERROR_WRONG_PHASE && province == -1));  // between frames
        AnvilGameUnitRef between{};
        CHECK(world->unit_at(3, 700, &between) == ANVIL_ERROR_WRONG_PHASE);
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK((world->selected_province(&province) == ANVIL_OK && province == 0));  // none selected yet
            FakeWorld::set(fake.selection_object, 0, reinterpret_cast<uintptr_t>(fake.province(3)));
            CHECK((world->selected_province(&province) == ANVIL_OK && province == 3));
            FakeWorld::set(fake.selection_object, 0, reinterpret_cast<uintptr_t>(fake.province(3) + 8));
            CHECK(world->selected_province(&province) == ANVIL_ERROR_INTERNAL);  // not a province of the array
            FakeWorld::set(fake.selection_object, 0, uintptr_t{0});
            CHECK(world->selected_province(nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);

            CHECK((world->province_at(3, 700, &province) == ANVIL_OK && province == 3));
            CHECK((world->province_at(-4, 700, &province) == ANVIL_OK && province == 0));  // off the map
            CHECK(world->province_at(900000, 0, &province) == ANVIL_ERROR_INTERNAL);    // no such province
            graphical_map[0] = 0;
            CHECK(world->province_at(3, 700, &province) == ANVIL_ERROR_INTERNAL);  // not the game's map
            graphical_map[0] = image.address(0x1D57E38);
            FakeWorld::set(game.session, 0x330, uintptr_t{0});
            CHECK(world->province_at(3, 700, &province) == ANVIL_ERROR_INTERNAL);  // no map input
            FakeWorld::set(game.session, 0x330, reinterpret_cast<uintptr_t>(map_input));
            CHECK(world->province_at(3, 700, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);

            AnvilGameUnitRef unit{};
            g_picked = nullptr;
            CHECK(world->unit_at(3, 700, &unit) == ANVIL_ERROR_NOT_FOUND);  // nothing there
            g_picked = fake.navy;
            CHECK((world->unit_at(3, 700, &unit) == ANVIL_OK && unit.id == FakeWorld::kNavyId &&
                  std::string(unit.country.text) == "RUS" && unit.kind == ANVIL_GAME_UNIT_NAVY));
            g_picked = fake.army;
            CHECK((world->unit_at(3, 700, &unit) == ANVIL_OK && unit.id == FakeWorld::kArmyId &&
                  unit.kind == ANVIL_GAME_UNIT_ARMY));
            alignas(8) static uintptr_t place[2] = {};
            place[0] = reinterpret_cast<uintptr_t>(fake.place_vtable);
            g_picked = place;
            CHECK(world->unit_at(3, 700, &unit) == ANVIL_ERROR_NOT_FOUND);  // a province, not a unit
            // A kind of selectable whose kind getter is no constant getter: not a unit either.
            alignas(8) static uintptr_t odd_vtable[2] = {};
            alignas(8) static uintptr_t odd[2] = {};
            odd[0] = reinterpret_cast<uintptr_t>(odd_vtable);
            g_picked = odd;
            CHECK(world->unit_at(3, 700, &unit) == ANVIL_ERROR_NOT_FOUND);
            g_picked = nullptr;
            CHECK(world->unit_at(3, 700, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
        };
        frame(game.app, 1);
        CHECK(ran);

        // A pick that faults costs that answer, not the game: each stand-in starts with
        // mov rax, imm64; jmp rax to a function that reads address 0.
        std::uint8_t pick_bytes[12], selectable_bytes[12];
        std::memcpy(pick_bytes, image.base + kPick, sizeof(pick_bytes));
        std::memcpy(selectable_bytes, image.base + kSelectable, sizeof(selectable_bytes));
        const auto jump_to = [&](std::uint32_t rva, std::uintptr_t target) {
            image.put(rva, {0x48, 0xB8});
            image.put_pointer(rva + 2, target);
            image.put(rva + 10, {0xFF, 0xE0});
        };
        jump_to(kPick, reinterpret_cast<std::uintptr_t>(&faulting_pick));
        jump_to(kSelectable, reinterpret_cast<std::uintptr_t>(&faulting_pick_object));
        ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            province = -1;
            CHECK((world->province_at(3, 700, &province) == ANVIL_ERROR_INTERNAL && province == -1));
            AnvilGameUnitRef unit{};
            g_picked = fake.army;
            CHECK((world->unit_at(3, 700, &unit) == ANVIL_ERROR_INTERNAL && unit.id == 0));
            g_picked = nullptr;
        };
        frame(game.app, 1);
        CHECK(ran);
        // Any other exception in the pick is not the plugin's to swallow.
        jump_to(kPick, reinterpret_cast<std::uintptr_t>(&raising_pick));
        ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK(passes_on(
                [](void* w) {
                    std::int32_t p = -1;
                    (void)static_cast<const AnvilGameWorldService*>(w)->province_at(3, 700, &p);
                },
                const_cast<AnvilGameWorldService*>(world)));
        };
        frame(game.app, 1);
        CHECK(ran);
        std::memcpy(image.base + kPick, pick_bytes, sizeof(pick_bytes));
        std::memcpy(image.base + kSelectable, selectable_bytes, sizeof(selectable_bytes));
        g_in_frame_handler = [&] {  // the restored picks answer again
            CHECK((world->province_at(3, 700, &province) == ANVIL_OK && province == 3));
        };
        frame(game.app, 1);
        g_in_frame_handler = nullptr;
        FakeWorld::set(game.session, 0x330, uintptr_t{0});

        anvil_game::WorldLayout l;
        std::int32_t id = 0;
        CHECK((anvil_game::read_selected_province(l, id) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::pick_province(l, 1, 1, id) == ANVIL_ERROR_NOT_DECLARED));
        AnvilGameUnitRef none{};
        CHECK(anvil_game::pick_unit(l, 1, 1, none) == ANVIL_ERROR_NOT_DECLARED);
    });

    co_yield "anvil-game.world: regions and the regions a fleet may explore";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && ANVIL_GAME_WORLD_HAS(world, region_key)));
        if (world == nullptr || !ANVIL_GAME_WORLD_HAS(world, region_key)) return;
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_units(game.session, image);
        // The map (CMap::_pMap, Steam 0x233FED8) with three regions at +0x4F0,
        // each holding its index (+0x7C), key (+0x10) and translation (+0x30).
        alignas(8) static uint8_t map[0x500] = {};
        alignas(8) static uint8_t regions[3][0x108] = {};
        alignas(8) static uintptr_t region_list[3] = {};
        const char* keys[3] = {"baltic_region", "north_sea", "kattegat_area"};
        const char* names[3] = {"\xD6stersj\xF6n", "North Sea", "Kattegat"};  // Windows-1252, as the game keeps them
        for (int i = 0; i < 3; ++i) {
            FakeWorld::set(regions[i], 0x7C, int32_t{i});
            FakeWorld::set_short_string(regions[i] + 0x10, keys[i]);
            FakeWorld::set_short_string(regions[i] + 0x30, names[i]);
            region_list[i] = reinterpret_cast<uintptr_t>(regions[i]);
        }
        FakeWorld::set(map, 0x4F0, reinterpret_cast<uintptr_t>(region_list));
        FakeWorld::set(map, 0x4F8, reinterpret_cast<uintptr_t>(region_list + 3));
        image.put_pointer(0x233FED8, reinterpret_cast<uintptr_t>(map));
        // exploration_regions and the game's operator delete (the call target of
        // the dialog's free, Steam 0x17394F0) jump to the stand-ins.
        constexpr uint32_t kExplore = 0x927C60;
        constexpr uint32_t kDelete = 0x17394F0;
        std::uint8_t explore_bytes[12];
        std::memcpy(explore_bytes, image.base + kExplore, sizeof(explore_bytes));
        const auto jump_to = [&](std::uint32_t rva, std::uintptr_t target) {
            image.put(rva, {0x48, 0xB8});
            image.put_pointer(rva + 2, target);
            image.put(rva + 10, {0xFF, 0xE0});
        };
        image.commit(kDelete & ~0xFFFu, PAGE_EXECUTE_READWRITE);  // no symbol's page: the call's target only
        jump_to(kExplore, reinterpret_cast<std::uintptr_t>(&fake_explore_regions));
        jump_to(kDelete, reinterpret_cast<std::uintptr_t>(&fake_game_delete));
        const uintptr_t root = reinterpret_cast<uintptr_t>(game.root);
        std::memcpy(image.base + 0x233FE78, &root, sizeof(root));
        game.set_session(game.session);
        frame(game.app, 1);

        AnvilGameUnitRef fleet{};
        fleet.id = FakeWorld::kNavyId;
        std::memcpy(fleet.country.text, "RUS", 4);
        fleet.kind = ANVIL_GAME_UNIT_NAVY;
        std::int32_t list[8] = {};
        std::uint32_t count = 99;
        char text[32] = {};
        std::uint32_t length = 0;
        CHECK((world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) == ANVIL_ERROR_WRONG_PHASE &&
              count == 99));  // between frames
        CHECK(world->region_name(0, text, sizeof(text), &length) == ANVIL_ERROR_WRONG_PHASE);
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            g_coast_list = {2, 0};
            g_sea_list = {1};
            g_sea_capacity = 0;
            g_freed = 0;
            CHECK((world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_COAST, list, 8, &count) == ANVIL_OK &&
                  count == 2 && list[0] == 2 && list[1] == 0));
            CHECK((g_explore_country == fake.rus && g_explore_navy == fake.navy));  // the owner and the fleet
            CHECK((g_freed == 2 && g_blocks.empty()));                               // both lists freed
            CHECK((world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) == ANVIL_OK &&
                  count == 1 && list[0] == 1));
            // A short buffer gets what fits and the whole count; none, the count alone.
            list[1] = -7;
            CHECK((world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_COAST, list, 1, &count) == ANVIL_OK &&
                  count == 2 && list[0] == 2 && list[1] == -7));
            CHECK((world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_COAST, nullptr, 0, &count) == ANVIL_OK &&
                  count == 2));
            // A large block (4 KiB or more) is freed from the start the game stored before it.
            g_sea_capacity = 1100;
            g_freed = 0;
            CHECK((world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) == ANVIL_OK &&
                  count == 1 && g_freed == 2 && g_blocks.empty()));
            g_sea_capacity = 0;
            // An index past the map's regions is garbage, and the lists are freed all the same.
            g_coast_list = {1, 3};
            g_freed = 0;
            count = 99;
            CHECK((world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_COAST, list, 8, &count) ==
                      ANVIL_ERROR_INTERNAL &&
                  count == 99 && g_freed == 2));
            g_coast_list = {};
            CHECK((world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_COAST, list, 8, &count) == ANVIL_OK &&
                  count == 0));
            // The arguments.
            CHECK(world->exploration_regions(nullptr, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_LAND, list, 8, &count) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_SEA, nullptr, 8, &count) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            AnvilGameUnitRef army = fleet;
            army.id = FakeWorld::kArmyId;
            army.kind = ANVIL_GAME_UNIT_ARMY;
            CHECK(world->exploration_regions(&army, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            army.kind = ANVIL_GAME_UNIT_NAVY;  // an army named a navy: the game's kind decides
            CHECK(world->exploration_regions(&army, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            AnvilGameUnitRef gone = fleet;
            gone.id = 0x77;
            CHECK(world->exploration_regions(&gone, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) == ANVIL_ERROR_NOT_FOUND);
            std::memcpy(gone.country.text, "RUSS", 4);  // no NUL: not a tag
            gone.id = fleet.id;
            CHECK(world->exploration_regions(&gone, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);

            // Names and keys.
            CHECK((world->region_name(0, text, sizeof(text), &length) == ANVIL_OK &&
                  std::string(text) == "\xC3\x96stersj\xC3\xB6n" && length == 11));
            CHECK((world->region_key(0, text, sizeof(text), &length) == ANVIL_OK &&
                  std::string(text) == "baltic_region" && length == 13));
            CHECK((world->region_name(2, text, 5, &length) == ANVIL_OK && std::string(text) == "Katt" &&
                  length == 8));
            CHECK((world->region_key(1, nullptr, 0, &length) == ANVIL_OK && length == 9));
            CHECK((world->region_name(3, text, sizeof(text), &length) == ANVIL_ERROR_NOT_FOUND &&
                  world->region_name(-1, text, sizeof(text), &length) == ANVIL_ERROR_NOT_FOUND));
            CHECK(world->region_key(0, nullptr, 4, &length) == ANVIL_ERROR_INVALID_ARGUMENT);
            FakeWorld::set(regions[1], 0x7C, int32_t{5});  // listed at 1, holding another index
            CHECK(world->region_name(1, text, sizeof(text), &length) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(regions[1], 0x7C, int32_t{1});
            image.put_pointer(0x233FED8, 0);  // no map
            CHECK(world->region_name(0, text, sizeof(text), &length) == ANVIL_ERROR_INTERNAL);
            CHECK(world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) == ANVIL_ERROR_INTERNAL);
            image.put_pointer(0x233FED8, reinterpret_cast<uintptr_t>(map));
        };
        frame(game.app, 1);
        CHECK(ran);

        // The call allocates with the game's heap: a fault in it goes on to the crash handler
        // (docs/design.md §13.1, "Faults"), as any other exception does.
        jump_to(kExplore, reinterpret_cast<std::uintptr_t>(&faulting_explore_regions));
        struct Explore {
            const AnvilGameWorldService* world;
            const AnvilGameUnitRef* fleet;
            std::int32_t* list;
        } explore{world, &fleet, list};
        ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK(faults_through(
                [](void* c) {
                    const auto* e = static_cast<const Explore*>(c);
                    std::uint32_t n = 0;
                    (void)e->world->exploration_regions(e->fleet, ANVIL_GAME_EXPLORE_SEA, e->list, 8, &n);
                },
                &explore));
        };
        frame(game.app, 1);
        CHECK(ran);
        jump_to(kExplore, reinterpret_cast<std::uintptr_t>(&raising_explore_regions));
        ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK(passes_on(
                [](void* c) {
                    const auto* e = static_cast<const Explore*>(c);
                    std::uint32_t n = 0;
                    (void)e->world->exploration_regions(e->fleet, ANVIL_GAME_EXPLORE_SEA, e->list, 8, &n);
                },
                &explore));
        };
        frame(game.app, 1);
        CHECK(ran);
        g_in_frame_handler = nullptr;
        std::memcpy(image.base + kExplore, explore_bytes, sizeof(explore_bytes));

        anvil_game::WorldLayout l;
        std::vector<std::int32_t> none;
        std::string name;
        CHECK((anvil_game::read_exploration_regions(l, "RUS", 1, ANVIL_GAME_EXPLORE_SEA, none) ==
                  ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_region_text(l, 0, false, name) == ANVIL_ERROR_NOT_DECLARED));
    });

    co_yield "anvil-game.world: diplomacy";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && ANVIL_GAME_WORLD_HAS(world, country_subjects) &&
              world->size == sizeof(AnvilGameWorldService)));
        if (world == nullptr) return;
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_diplomacy();
        game.set_session(game.session);
        frame(game.app, 1);
        AnvilGameSession session{};
        CHECK(service->session(&session) == 1);

        AnvilGameRelation relations[4] = {};
        uint32_t count = 99;
        AnvilGameDiplomacyStatus status{};
        status.size = sizeof(status);
        CHECK((world->country_relations("RUS", ANVIL_GAME_RELATION_ALLIANCE, relations, 4, &count) ==
                  ANVIL_ERROR_WRONG_PHASE &&
              world->diplomacy_status("RUS", "TUR", &status) == ANVIL_ERROR_WRONG_PHASE));  // between frames
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            // One alliance, the same object from either side.
            CHECK((world->country_relations("rus", ANVIL_GAME_RELATION_ALLIANCE, relations, 4, &count) == ANVIL_OK &&
                  count == 1 && std::strcmp(relations[0].first.text, "RUS") == 0 &&
                  std::strcmp(relations[0].second.text, "TUR") == 0 && relations[0].start.year == 1700 &&
                  relations[0].start.month == 1 && relations[0].start.day == 1 &&
                  relations[0].start.session == session.number && relations[0].start.size == sizeof(AnvilGameDate) &&
                  relations[0].end.size == 0 && relations[0].end.year == 0));
            CHECK((world->country_relations("TUR", ANVIL_GAME_RELATION_ALLIANCE, relations, 4, &count) == ANVIL_OK &&
                  count == 1 && std::strcmp(relations[0].first.text, "RUS") == 0));
            // Military access has a list per side.
            CHECK((world->country_relations("RUS", ANVIL_GAME_RELATION_MILITARY_ACCESS, relations, 4, &count) ==
                      ANVIL_OK &&
                  count == 1 && std::strcmp(relations[0].first.text, "RUS") == 0));
            CHECK((world->country_relations("RUS", ANVIL_GAME_RELATION_GIVING_MILITARY_ACCESS, relations, 4, &count) ==
                      ANVIL_OK &&
                  count == 0));
            CHECK((world->country_relations("TUR", ANVIL_GAME_RELATION_GIVING_MILITARY_ACCESS, relations, 4, &count) ==
                      ANVIL_OK &&
                  count == 1 && std::strcmp(relations[0].second.text, "TUR") == 0));
            CHECK((world->country_relations("RUS", ANVIL_GAME_RELATION_WARNING, relations, 4, &count) == ANVIL_OK &&
                  count == 1 && std::strcmp(relations[0].first.text, "TUR") == 0 && relations[0].start.size == 0 &&
                  relations[0].end.year == 1720 && relations[0].end.session == session.number));
            CHECK((world->country_relations("RUS", ANVIL_GAME_RELATION_ROYAL_MARRIAGE, relations, 4, &count) ==
                      ANVIL_OK &&
                  count == 0));
            CHECK((world->country_relations("RUS", ANVIL_GAME_RELATION_GUARANTEE, nullptr, 0, &count) == ANVIL_OK &&
                  count == 1));
            CHECK((world->country_relations("RUS", 8, relations, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country_relations(nullptr, 0, relations, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country_relations("RUS", 0, nullptr, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country_relations("XXX", 0, relations, 4, &count) == ANVIL_ERROR_NOT_FOUND));
            // A relation that names neither country is not one of its own.
            FakeWorld::set(fake.relation[0], 0x18, game_tag("O00", 2, 7));
            CHECK(world->country_relations("TUR", ANVIL_GAME_RELATION_ALLIANCE, relations, 4, &count) ==
                  ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.relation[0], 0x18, game_tag("TUR", 1));

            char text[16] = {};
            uint32_t length = 0;
            CHECK((world->subject_type("RUS", "tur", text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "vassal") == 0 && length == 6));
            CHECK((world->subject_type("RUS", "TUR", text, 4, &length) == ANVIL_OK && std::strcmp(text, "vas") == 0 &&
                  length == 6));
            CHECK((world->subject_type("TUR", "RUS", text, sizeof text, &length) == ANVIL_ERROR_NOT_FOUND &&
                  world->subject_type("RUS", "XXX", text, sizeof text, &length) == ANVIL_ERROR_NOT_FOUND &&
                  world->subject_type("RUS", nullptr, text, sizeof text, &length) == ANVIL_ERROR_INVALID_ARGUMENT));

            CHECK((world->diplomacy_status("RUS", "tur", &status) == ANVIL_OK && status.size == sizeof(status) &&
                  status.opinion == -108 && status.timed_sum == -399 && status.trust == 99 && status.favors == 37590 &&
                  status.flags == ANVIL_GAME_DIPLOMACY_TRUCE));
            CHECK((world->diplomacy_status("TUR", "RUS", &status) == ANVIL_OK && status.opinion == -200 &&
                  status.timed_sum == 0 && status.trust == 50 && status.favors == 0 && status.flags == 0));
            CHECK((world->diplomacy_status("RUS", "RUS", &status) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->diplomacy_status("RUS", "O00", &status) == ANVIL_ERROR_NOT_FOUND &&  // owns no province
                  world->diplomacy_status("O00", "RUS", &status) == ANVIL_ERROR_NOT_FOUND &&
                  world->diplomacy_status("RUS", "XXX", &status) == ANVIL_ERROR_NOT_FOUND &&
                  world->diplomacy_status("RUS", "TUR", nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));
            // A struct as an older header knows it: nothing behind its size is written.
            struct Older {
                uint32_t size;
                int32_t opinion;
                uint32_t guard;
            } older{offsetof(AnvilGameDiplomacyStatus, timed_sum), 0, 0xA5A5A5A5u};
            CHECK((world->diplomacy_status("RUS", "TUR", reinterpret_cast<AnvilGameDiplomacyStatus*>(&older)) ==
                      ANVIL_OK &&
                  older.opinion == -108 && older.guard == 0xA5A5A5A5u));
            // The cache does not reach TUR yet: no fallback, no read past its end.
            FakeWorld::set(fake.rus, 0x2388, reinterpret_cast<uintptr_t>(fake.rus_opinions + 1));
            CHECK(world->diplomacy_status("RUS", "TUR", &status) == ANVIL_ERROR_NOT_FOUND);
            FakeWorld::set(fake.rus, 0x2388, reinterpret_cast<uintptr_t>(fake.rus_opinions + 3));
            // A status that is not this country's.
            FakeWorld::set(fake.rus_statuses[1], 0, reinterpret_cast<uintptr_t>(fake.tur + 0x14F8));
            CHECK(world->diplomacy_status("RUS", "TUR", &status) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.rus_statuses[1], 0, reinterpret_cast<uintptr_t>(fake.rus + 0x14F8));
            FakeWorld::set(fake.rus_statuses[1], 0x10, game_tag("O00", 2, 7));
            CHECK(world->diplomacy_status("RUS", "TUR", &status) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.rus_statuses[1], 0x10, game_tag("TUR", 1));

            AnvilGameTag tags[4] = {};
            CHECK((world->country_rivals("RUS", tags, 4, &count) == ANVIL_OK && count == 1 &&
                  std::strcmp(tags[0].text, "TUR") == 0));
            CHECK((world->country_rivals("TUR", nullptr, 0, &count) == ANVIL_OK && count == 0));
            FakeWorld::set(fake.rival_node, 0x28, reinterpret_cast<uintptr_t>(fake.rival_node));  // a loop
            CHECK(world->country_rivals("RUS", tags, 4, &count) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.rival_node, 0x28, uintptr_t{0});
            AnvilGameTag overlord{};
            CHECK((world->country_overlord("TUR", &overlord) == ANVIL_OK && std::strcmp(overlord.text, "RUS") == 0));
            CHECK((world->country_overlord("RUS", &overlord) == ANVIL_ERROR_NOT_FOUND &&
                  world->country_overlord("RUS", nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));
            CHECK((world->country_subjects("RUS", tags, 4, &count) == ANVIL_OK && count == 1 &&
                  std::strcmp(tags[0].text, "TUR") == 0));
            CHECK((world->country_subjects("TUR", tags, 4, &count) == ANVIL_OK && count == 0));
        };
        frame(game.app, 1);
        CHECK(ran);
        g_in_frame_handler = nullptr;

        anvil_game::WorldLayout l;
        std::vector<anvil_game::RelationEntry> none;
        std::vector<AnvilGameTag> no_tags;
        AnvilGameTag tag{};
        std::string text;
        AnvilGameDiplomacyStatus nothing{};
        CHECK((anvil_game::read_relations(l, "RUS", 0, none) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_subject_type(l, "RUS", "TUR", text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_diplomacy_status(l, "RUS", "TUR", nothing) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_rivals(l, "RUS", no_tags) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_overlord(l, "RUS", tag) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_subjects(l, "RUS", no_tags) == ANVIL_ERROR_NOT_DECLARED));
    });
    co_return 0;
}
ANVIL_SEQUENCE(world_view_steps, world_view_sequence(),
    "anvil-game.world: pending events and statistics",
    "anvil-game.world: timed modifiers and the province view",
    "anvil-game.world: the selected province, the province and the unit under a point",
    "anvil-game.world: regions and the regions a fleet may explore",
    "anvil-game.world: diplomacy");
TEST_CASE("anvil-game.world: pending events and statistics", "[anvil_game_plugin_tests]") { world_view_steps.step("anvil-game.world: pending events and statistics"); }
TEST_CASE("anvil-game.world: timed modifiers and the province view", "[anvil_game_plugin_tests]") { world_view_steps.step("anvil-game.world: timed modifiers and the province view"); }
TEST_CASE("anvil-game.world: the selected province, the province and the unit under a point", "[anvil_game_plugin_tests]") { world_view_steps.step("anvil-game.world: the selected province, the province and the unit under a point"); }
TEST_CASE("anvil-game.world: regions and the regions a fleet may explore", "[anvil_game_plugin_tests]") { world_view_steps.step("anvil-game.world: regions and the regions a fleet may explore"); }
TEST_CASE("anvil-game.world: diplomacy", "[anvil_game_plugin_tests]") { world_view_steps.step("anvil-game.world: diplomacy"); }

}  // namespace anvil_game_tests
