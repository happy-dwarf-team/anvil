// anvil-game.world on the loaded plugin: reads in a session, units, lookups by id,
// rulers, flags and variables.
// The cases run in this order, after those of the files before this one in
// CMakeLists.txt (anvil_game_plugin_tests).
#include "anvil_game/loaded.hpp"

namespace anvil_game_tests {

anvil_test::Sequence world_sequence() {
    // After the cases before it, which load the plugin.
    if (plugin == nullptr || service == nullptr) co_return anvil_test::kStopFailed;

    co_yield "anvil-game.world: reads on the main thread after an outer frame, in a session";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && world->size == sizeof(AnvilGameWorldService) &&
              ANVIL_GAME_WORLD_HAS(world, country_provinces) && ANVIL_GAME_WORLD_HAS(world, war_side) &&
              ANVIL_GAME_WORLD_HAS(world, province_modifier)));
        if (world == nullptr) return;
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        const uintptr_t root = reinterpret_cast<uintptr_t>(game.root);
        std::memcpy(image.base + 0x233FE78, &root, sizeof(root));
        game.set_session(game.session);
        FakeWorld::set(game.root, 0x1E60, game_tag("RUS", 0));
        FakeWorld::set(game.root, 0x1E68, game_tag("---", 0, 0, 0));
        game.set_date(58'860'240);
        frame(game.app, 1);
        CHECK(service->session(nullptr) == 1);

        // Off the moment: from here between frames, from a frame inside a game update, from another thread.
        AnvilGameTag tag{};
        AnvilGameProvince p{};
        p.size = sizeof(p);
        AnvilGameCountry c{};
        c.size = sizeof(c);
        CHECK((world->player(&tag) == ANVIL_ERROR_WRONG_PHASE && world->province_limit() == 0));
        AnvilGamePlayer tags_outside{};
        tags_outside.size = sizeof(tags_outside);
        CHECK(world->player_tags(&tags_outside) == ANVIL_ERROR_WRONG_PHASE);
        std::int32_t outside = 0;
        CHECK((world->modifier_id("land_morale", &outside) == ANVIL_ERROR_WRONG_PHASE &&
              world->country_modifier("RUS", 0, &outside) == ANVIL_ERROR_WRONG_PHASE &&
              world->province_modifier(1, 0, &outside) == ANVIL_ERROR_WRONG_PHASE));
        CHECK((world->province(1, &p) == ANVIL_ERROR_WRONG_PHASE && world->country("RUS", &c) == ANVIL_ERROR_WRONG_PHASE));
        static AnvilResult inside = ANVIL_OK;
        static const AnvilGameWorldService* world_inside = nullptr;
        world_inside = world;
        g_inside_frame = [] {
            AnvilGameTag t{};
            inside = world_inside->player(&t);
        };
        frame(game.app, 0);
        CHECK(inside == ANVIL_ERROR_WRONG_PHASE);
        inside = ANVIL_OK;
        frame(game.app, 1);
        CHECK(inside == ANVIL_ERROR_WRONG_PHASE);
        g_inside_frame = nullptr;

        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK(world->province_limit() == 4);
            std::thread([&] {
                AnvilGameTag t{};
                CHECK((world->player(&t) == ANVIL_ERROR_WRONG_PHASE && world->province_limit() == 0));
            }).join();

            AnvilGameTag me{};
            CHECK((world->player(&me) == ANVIL_OK && std::strcmp(me.text, "RUS") == 0));
            CHECK(world->player(nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);

            // The player's tags: a normal game, observe mode, an observer without a country, a short struct.
            CHECK(ANVIL_GAME_WORLD_HAS(world, player_tags));
            AnvilGamePlayer tags{};
            tags.size = sizeof(tags);
            CHECK((world->player_tags(&tags) == ANVIL_OK && tags.size == sizeof(tags) && tags.flags == 0));
            CHECK((std::strcmp(tags.tag.text, "RUS") == 0 && std::strcmp(tags.own.text, "RUS") == 0 &&
                  tags.observed.text[0] == 0));
            FakeWorld::set(game.root, 0x1E60, game_tag("O00", 2, 7));
            FakeWorld::set(game.root, 0x1E68, game_tag("TUR", 1));
            CHECK((world->player_tags(&tags) == ANVIL_OK && tags.flags == ANVIL_GAME_PLAYER_OBSERVER));
            CHECK((std::strcmp(tags.tag.text, "TUR") == 0 && std::strcmp(tags.own.text, "O00") == 0 &&
                  std::strcmp(tags.observed.text, "TUR") == 0));
            CHECK((world->player(&me) == ANVIL_OK && std::strcmp(me.text, "TUR") == 0));
            FakeWorld::set(game.root, 0x1E68, game_tag("---", 0, 0, 0));
            CHECK((world->player_tags(&tags) == ANVIL_OK && tags.flags == ANVIL_GAME_PLAYER_OBSERVER));
            CHECK((std::strcmp(tags.tag.text, "O00") == 0 && tags.observed.text[0] == 0));
            // Another country of the player's own (the console's `tag`) with an observed tag left over: as stored.
            FakeWorld::set(game.root, 0x1E60, game_tag("TUR", 1));
            FakeWorld::set(game.root, 0x1E68, game_tag("RUS", 0));
            CHECK((world->player_tags(&tags) == ANVIL_OK && tags.flags == 0 && std::strcmp(tags.tag.text, "TUR") == 0 &&
                  std::strcmp(tags.observed.text, "RUS") == 0));
            FakeWorld::set(game.root, 0x1E60, game_tag("RUS", 0));
            FakeWorld::set(game.root, 0x1E68, game_tag("---", 0, 0, 0));
            AnvilGamePlayer short_tags{};
            short_tags.size = offsetof(AnvilGamePlayer, own);
            std::memset(&short_tags.own, 0x5A, sizeof(short_tags.own));
            CHECK((world->player_tags(&short_tags) == ANVIL_OK && short_tags.size == offsetof(AnvilGamePlayer, own) &&
                  std::strcmp(short_tags.tag.text, "RUS") == 0 && short_tags.own.text[0] == 0x5A));
            short_tags.size = 2;
            CHECK(world->player_tags(&short_tags) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->player_tags(nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);

            AnvilGameProvince moskva{};
            moskva.size = sizeof(moskva);
            CHECK((world->province(1, &moskva) == ANVIL_OK && moskva.id == 1 && moskva.size == sizeof(moskva)));
            CHECK((std::strcmp(moskva.owner.text, "RUS") == 0 && std::strcmp(moskva.controller.text, "TUR") == 0));
            CHECK((moskva.base_tax == 15000 && moskva.base_production == 8000 && moskva.base_manpower == 9500));
            CHECK(moskva.flags == (ANVIL_GAME_PROVINCE_LAND | ANVIL_GAME_PROVINCE_CITY | ANVIL_GAME_PROVINCE_STATE));
            CHECK(moskva.values == (ANVIL_GAME_PROVINCE_VALUE_LOCAL_AUTONOMY | ANVIL_GAME_PROVINCE_VALUE_DEVASTATION |
                                    ANVIL_GAME_PROVINCE_VALUE_TRADE_POWER));
            CHECK((moskva.local_autonomy == 25000 && moskva.devastation == 12500 && moskva.trade_power == 34567));
            // Every province row of values.toml (values.inc): its symbol mapped and its offset read, with its
            // bit, which follows the row's place. Each gets a value of its own (within Moskva's autonomy
            // bounds), then the old one back.
            {
                std::uint32_t all = 0, n = 0;
#define ANVIL_GAME_PROVINCE_VALUE(field, bit, symbol, offset)                                         \
    {                                                                                                 \
        const std::int32_t mine = 40000 + 1000 * static_cast<std::int32_t>(n);                        \
        std::int32_t was = 0;                                                                         \
        std::memcpy(&was, fake.province(1) + (offset), sizeof was);                                   \
        FakeWorld::set(fake.province(1), (offset), mine);                                             \
        AnvilGameProvince row{};                                                                      \
        row.size = sizeof(row);                                                                       \
        CHECK((world->province(1, &row) == ANVIL_OK && (row.values & (bit)) != 0 && row.field == mine)); \
        FakeWorld::set(fake.province(1), (offset), was);                                              \
        CHECK(((bit) == (1u << n) && (all & (bit)) == 0));                                              \
        all |= (bit), ++n;                                                                            \
    }
#include "../plugins/anvil-game/src/values.inc"
#undef ANVIL_GAME_PROVINCE_VALUE
                CHECK(moskva.values == all);
            }
            AnvilGameProvince waste{};
            waste.size = sizeof(waste);
            CHECK((world->province(2, &waste) == ANVIL_OK && waste.owner.text[0] == 0 &&
                  waste.flags == (ANVIL_GAME_PROVINCE_LAND | ANVIL_GAME_PROVINCE_WASTELAND | ANVIL_GAME_PROVINCE_HRE |
                                  ANVIL_GAME_PROVINCE_COASTAL)));
            CHECK((waste.local_autonomy == 75000 && waste.devastation == 0 && waste.trade_power == 0));
            CHECK((world->province(3, &waste) == ANVIL_OK && waste.flags == 0));
            CHECK((world->province(0, &waste) == ANVIL_ERROR_NOT_FOUND && world->province(4, &waste) == ANVIL_ERROR_NOT_FOUND));
            CHECK(world->province(1, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
            // A struct as an older header knows it: nothing behind its size is written.
            struct Older {
                AnvilGameProvince known;
            } older{};
            std::memset(&older, 0xCC, sizeof(older));
            older.known.size = offsetof(AnvilGameProvince, owner);
            CHECK((world->province(1, &older.known) == ANVIL_OK && older.known.id == 1 &&
                  static_cast<uint8_t>(older.known.owner.text[0]) == 0xCC &&
                  older.known.size == offsetof(AnvilGameProvince, owner)));
            // A struct as a newer header knows it: its size comes back as what was written, so the caller
            // can tell its newer fields were not filled.
            struct Newer {
                AnvilGameProvince known;
                int32_t later;
            } newer{};
            newer.known.size = sizeof(newer);
            newer.later = 77;
            CHECK((world->province(1, &newer.known) == ANVIL_OK && newer.known.id == 1 &&
                  newer.known.size == sizeof(AnvilGameProvince) && newer.later == 77));
            AnvilGameCountry newer_country[2] = {};
            newer_country[0].size = sizeof(newer_country);
            CHECK((world->country("RUS", &newer_country[0]) == ANVIL_OK &&
                  newer_country[0].size == sizeof(AnvilGameCountry) && newer_country[1].size == 0));

            char name[64] = {};
            uint32_t length = 0;
            CHECK((world->province_name(1, name, sizeof(name), &length) == ANVIL_OK && std::strcmp(name, "Moskva") == 0 &&
                  length == 6));
            CHECK((world->province_name(2, name, sizeof(name), &length) == ANVIL_OK &&
                  std::string(name) == "S\xC3\xA3o Tom\xC3\xA9 and a name long enough for the heap"));
            CHECK((world->province_name(3, name, 5, &length) == ANVIL_OK && length == 6 &&
                  std::strcmp(name, "\xE5\x8C\x97") == 0));
            CHECK((world->province_name(3, nullptr, 0, &length) == ANVIL_OK && length == 6));
            CHECK(world->province_name(3, nullptr, 8, &length) == ANVIL_ERROR_INVALID_ARGUMENT);

            AnvilGameTag cores[4] = {};
            uint32_t count = 0;
            CHECK((world->province_cores(1, cores, 4, &count) == ANVIL_OK && count == 2 &&
                  std::strcmp(cores[1].text, "TUR") == 0));
            CHECK((world->province_cores(1, cores, 1, &count) == ANVIL_OK && count == 2));
            CHECK((world->province_cores(2, nullptr, 0, &count) == ANVIL_OK && count == 0));

            AnvilGameCountry rus{};
            rus.size = sizeof(rus);
            CHECK((world->country("rus", &rus) == ANVIL_OK && std::strcmp(rus.tag.text, "RUS") == 0 && rus.capital == 1 &&
                  rus.province_count == 2 && rus.flags == 0));
            CHECK(rus.values == (ANVIL_GAME_VALUE_TREASURY | ANVIL_GAME_VALUE_STABILITY | ANVIL_GAME_VALUE_PRESTIGE |
                                 ANVIL_GAME_VALUE_MANPOWER | ANVIL_GAME_VALUE_MONTHLY_INCOME));
            CHECK((rus.treasury == 123456 && rus.stability == 2000 && rus.prestige == -5500 && rus.manpower == 25000 &&
                  rus.monthly_income == 9750));
            // Every country row of values.toml, as the provinces' above.
            {
                std::uint32_t all = 0, n = 0;
#define ANVIL_GAME_COUNTRY_VALUE(field, bit, symbol, offset)                                       \
    {                                                                                              \
        const std::int32_t mine = -1000 - 1000 * static_cast<std::int32_t>(n);                     \
        std::int32_t was = 0;                                                                      \
        std::memcpy(&was, fake.rus + (offset), sizeof was);                                        \
        FakeWorld::set(fake.rus, (offset), mine);                                                  \
        AnvilGameCountry row{};                                                                    \
        row.size = sizeof(row);                                                                    \
        CHECK((world->country("RUS", &row) == ANVIL_OK && (row.values & (bit)) != 0 && row.field == mine)); \
        FakeWorld::set(fake.rus, (offset), was);                                                   \
        CHECK(((bit) == (1u << n) && (all & (bit)) == 0));                                           \
        all |= (bit), ++n;                                                                         \
    }
#include "../plugins/anvil-game/src/values.inc"
#undef ANVIL_GAME_COUNTRY_VALUE
                CHECK(rus.values == all);
            }
            AnvilGameCountry other{};
            other.size = sizeof(other);
            CHECK((world->country("TUR", &other) == ANVIL_OK && other.capital == 0 && other.province_count == 0));
            CHECK((world->country("O00", &other) == ANVIL_OK && other.flags == ANVIL_GAME_COUNTRY_OBSERVER));
            CHECK(world->country("XXX", &other) == ANVIL_ERROR_NOT_FOUND);
            CHECK((world->country("RU", &other) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country("R-S", &other) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country(nullptr, &other) == ANVIL_ERROR_INVALID_ARGUMENT));
            int32_t ids[4] = {};
            CHECK((world->country_provinces("RUS", ids, 4, &count) == ANVIL_OK && count == 2 && ids[0] == 1 && ids[1] == 3));
            CHECK((world->country_provinces("TUR", nullptr, 0, &count) == ANVIL_OK && count == 0));
            // The game's list: RUS, TUR and the observer, which is never listed.
            AnvilGameTag listed[4] = {};
            CHECK((world->countries(ANVIL_GAME_COUNTRIES_ALL, listed, 4, &count) == ANVIL_OK && count == 2 &&
                  std::strcmp(listed[0].text, "RUS") == 0 && std::strcmp(listed[1].text, "TUR") == 0));
            CHECK((world->countries(ANVIL_GAME_COUNTRIES_ON_MAP, listed, 4, &count) == ANVIL_OK && count == 1 &&
                  std::strcmp(listed[0].text, "RUS") == 0));
            listed[1] = AnvilGameTag{};
            CHECK((world->countries(ANVIL_GAME_COUNTRIES_ALL, listed, 1, &count) == ANVIL_OK && count == 2 &&
                  std::strcmp(listed[0].text, "RUS") == 0 && listed[1].text[0] == '\0'));
            CHECK((world->countries(ANVIL_GAME_COUNTRIES_ALL, nullptr, 0, &count) == ANVIL_OK && count == 2));
            CHECK(world->countries(2, listed, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->countries(ANVIL_GAME_COUNTRIES_ALL, nullptr, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT);
            // An entry whose own tag carries another index, or none, is not what it should be.
            FakeWorld::set(fake.tur, 0x20, game_tag("TUR", 2));
            CHECK(world->countries(ANVIL_GAME_COUNTRIES_ALL, listed, 4, &count) == ANVIL_ERROR_INTERNAL);
            // An entry whose tag says no country (the game's first one) is not listed.
            FakeWorld::set(fake.tur, 0x20, game_tag("", 1, 0, 0));
            CHECK((world->countries(ANVIL_GAME_COUNTRIES_ALL, listed, 4, &count) == ANVIL_OK && count == 1 &&
                  std::strcmp(listed[0].text, "RUS") == 0));
            FakeWorld::set(fake.tur, 0x20, game_tag("TUR", 1));
            fake.countries[1] = 0;
            CHECK(world->countries(ANVIL_GAME_COUNTRIES_ON_MAP, listed, 4, &count) == ANVIL_ERROR_INTERNAL);
            fake.countries[1] = reinterpret_cast<uintptr_t>(fake.tur);
            CHECK((world->countries(ANVIL_GAME_COUNTRIES_ALL, listed, 4, &count) == ANVIL_OK && count == 2));
            // Names and localised text, from the game's getters, in UTF-8 without the colour codes.
            char game_text[64] = {};
            uint32_t text_length = 0;
            g_name_flags = 0xFFFFFFFF;
            CHECK((world->country_name("rus", game_text, sizeof(game_text), &text_length) == ANVIL_OK &&
                  std::string(game_text) == "Russia" && text_length == 6 && g_name_flags == 0));
            CHECK((world->country_name("TUR", game_text, sizeof(game_text), &text_length) == ANVIL_OK &&
                  std::string(game_text) == "Devlet-i \xC3\x82liyye-i Osm\xC3\xA2niyye" && text_length == 29));
            CHECK((world->country_name("TUR", game_text, 11, &text_length) == ANVIL_OK && text_length == 29 &&
                  std::string(game_text) == "Devlet-i "));  // cut before the two bytes of the tenth character
            CHECK((world->country_adjective("RUS", game_text, sizeof(game_text), &text_length) == ANVIL_OK &&
                  std::string(game_text) == "Russian"));
            CHECK((world->country_adjective("TUR", nullptr, 0, &text_length) == ANVIL_OK && text_length == 7));
            CHECK(world->country_name("XXX", game_text, sizeof(game_text), &text_length) == ANVIL_ERROR_NOT_FOUND);
            CHECK((world->country_name("RU", game_text, sizeof(game_text), &text_length) ==
                      ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country_name(nullptr, game_text, sizeof(game_text), &text_length) ==
                      ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country_adjective("RUS", nullptr, 8, &text_length) == ANVIL_ERROR_INVALID_ARGUMENT));
            CHECK((world->localised("prestige", game_text, sizeof(game_text), &text_length) == ANVIL_OK &&
                  std::string(game_text) == "Prestige"));
            CHECK((world->localised("SUMMER_WAR", game_text, sizeof(game_text), &text_length) == ANVIL_OK &&
                  std::string(game_text) == "Guerre d'\xC3\xA9t\xC3\xA9 $NAME$"));
            CHECK(world->localised("NO_SUCH_KEY", game_text, sizeof(game_text), &text_length) ==
                  ANVIL_ERROR_NOT_FOUND);
            const std::string long_text_key(1025, 'K');
            CHECK((world->localised("", game_text, sizeof(game_text), &text_length) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->localised(nullptr, game_text, sizeof(game_text), &text_length) ==
                      ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->localised(long_text_key.c_str(), game_text, sizeof(game_text), &text_length) ==
                      ANVIL_ERROR_INVALID_ARGUMENT));
            // A getter that faults costs that answer, not the game.
            g_game_text_faults = true;
            CHECK((world->country_name("RUS", game_text, sizeof(game_text), &text_length) == ANVIL_ERROR_INTERNAL &&
                  world->country_adjective("RUS", game_text, sizeof(game_text), &text_length) ==
                      ANVIL_ERROR_INTERNAL &&
                  world->localised("prestige", game_text, sizeof(game_text), &text_length) == ANVIL_ERROR_INTERNAL));
            g_game_text_faults = false;
            CHECK(world->localised("prestige", game_text, sizeof(game_text), &text_length) == ANVIL_OK);

            uint64_t war_ids[4] = {};
            CHECK((world->war_ids(war_ids, 4, &count) == ANVIL_OK && count == 1 &&
                  war_ids[0] == reinterpret_cast<uintptr_t>(fake.war_a)));
            AnvilGameWar war{};
            war.size = sizeof(war);
            CHECK((world->war(war_ids[0], &war) == ANVIL_OK && war.id == war_ids[0] &&
                  std::strcmp(war.attacker.text, "RUS") == 0 && std::strcmp(war.defender.text, "TUR") == 0));
            CHECK((world->war(0x1000, &war) == ANVIL_ERROR_NOT_FOUND && world->war(war_ids[0], nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));
            CHECK((world->war_name(war_ids[0], name, sizeof(name), &length) == ANVIL_OK && std::strcmp(name, "Great War") == 0));
            CHECK(world->war_name(0x1000, name, sizeof(name), &length) == ANVIL_ERROR_NOT_FOUND);
            CHECK((world->war_side(war_ids[0], ANVIL_GAME_WAR_ATTACKERS, cores, 4, &count) == ANVIL_OK && count == 2 &&
                  std::strcmp(cores[1].text, "O00") == 0));
            CHECK((world->war_side(war_ids[0], ANVIL_GAME_WAR_DEFENDERS, cores, 4, &count) == ANVIL_OK && count == 1 &&
                  std::strcmp(cores[0].text, "TUR") == 0));
            CHECK(world->war_side(war_ids[0], 2, cores, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT);

            std::int32_t morale = -1, local = -1, key_id = -1, value = 0;
            CHECK((world->modifier_id("land_morale", &morale) == ANVIL_OK && morale == 0));
            CHECK((world->modifier_id("local_tax_modifier", &local) == ANVIL_OK && local == 1));
            CHECK((world->modifier_id(fake.long_key.c_str(), &key_id) == ANVIL_OK && key_id == 2));
            CHECK(world->modifier_id("Land_Morale", &key_id) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->modifier_id("", &key_id) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->modifier_id(nullptr, &key_id) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->modifier_id("land_morale", nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK((world->country_modifier("rus", morale, &value) == ANVIL_OK && value == 750));
            CHECK((world->country_modifier("RUS", local, &value) == ANVIL_OK && value == -250));
            CHECK((world->province_modifier(1, local, &value) == ANVIL_OK && value == 100));
            CHECK((world->province_modifier(1, morale, &value) == ANVIL_OK && value == 0));
            CHECK(world->country_modifier("ZZZ", morale, &value) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->country_modifier("RUS", 3, &value) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->country_modifier("RUS", -1, &value) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->country_modifier(nullptr, morale, &value) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->country_modifier("RUS", morale, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->province_modifier(4, morale, &value) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->province_modifier(1, 3, &value) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->province_modifier(1, morale, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
            // A fault in the game's function costs that answer, and so do
            // modifiers that are being worked out.
            CHECK(world->country_modifier("RUS", 2, &value) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.rus, 0x28C8, int32_t{1});
            CHECK(world->country_modifier("RUS", morale, &value) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.rus, 0x28C8, int32_t{2});
            CHECK((world->country_modifier("RUS", morale, &value) == ANVIL_OK && value == 750));
        };
        frame(game.app, 1);
        CHECK(ran);

        // Memory that is not what it should be costs that answer only.
        ran = false;
        FakeWorld::set(fake.province(1), 0x20, 7);  // the entry holds another ID
        FakeWorld::set(fake.tur, 0x20, game_tag("SWE", 1));
        FakeWorld::set(fake.province(2), 0x490, uintptr_t{0x1000});
        FakeWorld::set(fake.province(2), 0x498, uintptr_t{0x1004});
        FakeWorld::set(fake.province(3), 0x28, uintptr_t{0x10});
        g_in_frame_handler = [&] {
            ran = true;
            AnvilGameProvince q{};
            q.size = sizeof(q);
            AnvilGameCountry r{};
            r.size = sizeof(r);
            uint32_t count = 0;
            char name[8] = {};
            CHECK((world->province(1, &q) == ANVIL_ERROR_INTERNAL && world->country("TUR", &r) == ANVIL_ERROR_INTERNAL));
            CHECK(world->province_cores(2, nullptr, 0, &count) == ANVIL_ERROR_INTERNAL);
            CHECK((world->province(3, &q) == ANVIL_ERROR_INTERNAL && world->province_name(3, name, 8, &count) == ANVIL_ERROR_INTERNAL));
            CHECK((world->province(2, &q) == ANVIL_OK && world->country("RUS", &r) == ANVIL_OK));
        };
        frame(game.app, 1);
        CHECK(ran);
        FakeWorld::set(fake.province(1), 0x20, 1);
        FakeWorld::set(fake.tur, 0x20, game_tag("TUR", 1));

        // A country value absent on a build: its bit is clear and the field 0.
        anvil_game::WorldLayout l;
        l.root = image.address(0x233FE78);
        l.countries_db = image.address(kCountriesDb);
        l.provinces = 0x1C90, l.provinces_end = 0x1C98, l.pointer_shift = 3;
        l.bucket_mask = 0x3F, l.bucket_stride = 0x18, l.buckets = 0x148, l.bucket_count = 0x154, l.compared = 3;
        l.countries = 0x118, l.country_index_shift = 32, l.country_tag = 0x20, l.tag_kind = 6, l.tag_valid = 7;
        l.observer_kind = 7, l.capital = 0x14B8, l.owned_count = 0x1344;
        l.treasury = 0xBB0;
        std::vector<uint64_t> no_wars;
        CHECK(anvil_game::read_war_ids(l, no_wars) == ANVIL_ERROR_NOT_DECLARED);
        std::int32_t no_modifier = 0;
        CHECK(anvil_game::read_modifier_id(l, "land_morale", no_modifier) == ANVIL_ERROR_NOT_DECLARED);
        CHECK(anvil_game::read_country_modifier(l, "RUS", 0, no_modifier) == ANVIL_ERROR_NOT_DECLARED);
        CHECK(anvil_game::read_province_modifier(l, 1, 0, no_modifier) == ANVIL_ERROR_NOT_DECLARED);
        AnvilGameCountry partial{};
        CHECK((anvil_game::read_country(l, "RUS", partial) == ANVIL_OK && partial.values == ANVIL_GAME_VALUE_TREASURY &&
              partial.treasury == 123456 && partial.stability == 0));
        // The country list is absent on a build: the list alone answers so.
        std::vector<AnvilGameTag> list;
        CHECK(anvil_game::read_countries(l, ANVIL_GAME_COUNTRIES_ALL, list) == ANVIL_ERROR_NOT_DECLARED);
        CHECK(anvil_game::read_countries(l, 2, list) == ANVIL_ERROR_INVALID_ARGUMENT);
        l.country_count = 0x100;
        CHECK((anvil_game::read_countries(l, ANVIL_GAME_COUNTRIES_ALL, list) == ANVIL_OK && list.size() == 2));
        // So are the text getters: their reads answer so, after the arguments.
        std::string absent_text;
        CHECK((anvil_game::read_country_text(l, "RUS", false, absent_text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_country_text(l, "RUS", true, absent_text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_localised(l, "prestige", absent_text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_localised(l, "", absent_text) == ANVIL_ERROR_INVALID_ARGUMENT));
        l.localise = &fake_localise;
        CHECK((anvil_game::read_localised(l, "prestige", absent_text) == ANVIL_OK && absent_text == "Prestige"));
        CHECK(anvil_game::read_localised(l, std::string_view("PRE\0STIGE", 9), absent_text) ==
              ANVIL_ERROR_INVALID_ARGUMENT);
    });

    co_yield "anvil-game.world: units and the selection";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && ANVIL_GAME_WORLD_HAS(world, selected_units)));
        if (world == nullptr) return;
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_units(game.session, image);
        game.set_session(game.session);
        frame(game.app, 1);

        uint64_t ids[4] = {};
        uint32_t count = 0;
        CHECK(world->country_units("RUS", ids, 4, &count) == ANVIL_ERROR_WRONG_PHASE);  // between frames
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK((world->country_units("RUS", ids, 4, &count) == ANVIL_OK && count == 2 && ids[0] == FakeWorld::kArmyId &&
                  ids[1] == FakeWorld::kNavyId));
            CHECK((world->country_units("rus", nullptr, 0, &count) == ANVIL_OK && count == 2));
            CHECK((world->country_units("TUR", ids, 4, &count) == ANVIL_OK && count == 0));
            CHECK(world->country_units("XXX", ids, 4, &count) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->country_units(nullptr, ids, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT);

            AnvilGameUnit army{};
            army.size = sizeof(army);
            CHECK((world->unit("RUS", FakeWorld::kArmyId, &army) == ANVIL_OK && army.size == sizeof(army) &&
                  army.kind == ANVIL_GAME_UNIT_ARMY && army.id == FakeWorld::kArmyId &&
                  std::strcmp(army.country.text, "RUS") == 0 && army.location == 1 &&
                  army.mission == ANVIL_GAME_MISSION_DRILL && army.subunits == 3 && army.strength == 2500 &&
                  army.leader == FakeWorld::kLeaderId));
            // A struct whose size does not cover its own size field is refused,
            // as the other reads refuse it, instead of an ANVIL_OK with nothing in it.
            AnvilGameUnit unsized{};
            CHECK((world->unit("RUS", FakeWorld::kArmyId, &unsized) == ANVIL_ERROR_INVALID_ARGUMENT && unsized.id == 0));
            AnvilGameUnit navy{};
            navy.size = sizeof(navy);
            CHECK((world->unit("RUS", FakeWorld::kNavyId, &navy) == ANVIL_OK && navy.kind == ANVIL_GAME_UNIT_NAVY &&
                  navy.location == 3 && navy.mission == ANVIL_GAME_MISSION_NONE && navy.subunits == 0 &&
                  navy.strength == 0 && navy.leader == 0));
            // A caller built against a shorter struct gets only that much.
            AnvilGameUnit shorter{};
            shorter.size = offsetof(AnvilGameUnit, location);
            shorter.location = 77;
            CHECK((world->unit("RUS", FakeWorld::kArmyId, &shorter) == ANVIL_OK && shorter.kind == ANVIL_GAME_UNIT_ARMY &&
                  shorter.location == 77));
            CHECK((world->unit("TUR", FakeWorld::kArmyId, &army) == ANVIL_ERROR_NOT_FOUND &&
                  world->unit("RUS", 777, &army) == ANVIL_ERROR_NOT_FOUND &&
                  world->unit("RUS", FakeWorld::kArmyId, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));

            char name[32] = {};
            uint32_t length = 0;
            CHECK((world->unit_name("RUS", FakeWorld::kArmyId, name, sizeof(name), &length) == ANVIL_OK &&
                  std::strcmp(name, "1st Army") == 0 && length == 8));
            CHECK((world->unit_name("RUS", FakeWorld::kNavyId, name, 4, &length) == ANVIL_OK &&
                  std::strcmp(name, "1st") == 0 && length == 9));
            CHECK((world->unit_leader_name("RUS", FakeWorld::kArmyId, name, sizeof(name), &length) == ANVIL_OK &&
                  std::strcmp(name, "Sheremetev") == 0));
            CHECK(world->unit_leader_name("RUS", FakeWorld::kNavyId, name, sizeof(name), &length) == ANVIL_ERROR_NOT_FOUND);

            AnvilGameUnitRef selected[4] = {};
            CHECK((world->selected_units(selected, 4, &count) == ANVIL_OK && count == 2 &&
                  selected[0].id == FakeWorld::kNavyId && selected[0].kind == ANVIL_GAME_UNIT_NAVY &&
                  selected[1].id == FakeWorld::kArmyId && std::strcmp(selected[1].country.text, "RUS") == 0));
            CHECK((world->selected_units(nullptr, 0, &count) == ANVIL_OK && count == 2));
        };
        frame(game.app, 1);
        CHECK(ran);

        // A mission whose getter computes, a kind getter outside the game, a
        // session without a map input.
        ran = false;
        fake.drill_vtable[10] = image.address(FakeWorld::kComputed);
        fake.navy_vtable[1] = reinterpret_cast<uintptr_t>(&fake_frame_body);
        FakeWorld::set(game.session, 0x1B80, uintptr_t{0});
        g_in_frame_handler = [&] {
            ran = true;
            AnvilGameUnit u{};
            u.size = sizeof(u);
            CHECK((world->unit("RUS", FakeWorld::kArmyId, &u) == ANVIL_OK && u.mission == ANVIL_GAME_MISSION_UNKNOWN));
            CHECK(world->unit("RUS", FakeWorld::kNavyId, &u) == ANVIL_ERROR_INTERNAL);
            AnvilGameUnitRef selected[4] = {};
            CHECK((world->selected_units(selected, 4, &count) == ANVIL_OK && count == 0));
        };
        frame(game.app, 1);
        CHECK(ran);
        g_in_frame_handler = nullptr;

        // Absent on a build: NOT_DECLARED.
        anvil_game::WorldLayout l;
        std::vector<uint64_t> none;
        std::vector<AnvilGameUnitRef> no_selection;
        CHECK((anvil_game::read_country_units(l, "RUS", none) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_selected_units(l, no_selection) == ANVIL_ERROR_NOT_DECLARED));

        const uint8_t zero[] = {0x33, 0xC0, 0xC3}, five[] = {0xB8, 0x05, 0x00, 0x00, 0x00, 0xC3},
                      other[] = {0x8B, 0x41, 0x08, 0xC3, 0x00, 0x00}, no_ret[] = {0xB8, 0x05, 0x00, 0x00, 0x00, 0x90};
        int64_t value = -1;
        CHECK((anvil_game::decode_constant_getter(zero, sizeof zero, value) && value == 0));
        CHECK((anvil_game::decode_constant_getter(five, sizeof five, value) && value == 5));
        CHECK((!anvil_game::decode_constant_getter(other, sizeof other, value) &&
              !anvil_game::decode_constant_getter(no_ret, sizeof no_ret, value) &&
              !anvil_game::decode_constant_getter(five, 3, value)));
    });

    co_yield "anvil-game.world: a lookup by id reads up to its unit or war, not the whole list";
    anvil_test::guarded([&] {
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_units(game.session, image);
        const uintptr_t root = reinterpret_cast<uintptr_t>(game.root);
        std::memcpy(image.base + 0x233FE78, &root, sizeof(root));
        anvil_game::WorldLayout l;
        l.root = image.address(0x233FE78);
        l.countries_db = image.address(kCountriesDb);
        l.bucket_mask = 0x3F, l.bucket_stride = 0x18, l.buckets = 0x148, l.bucket_count = 0x154, l.compared = 3;
        l.countries = 0x118, l.country_index_shift = 32, l.country_tag = 0x20, l.tag_kind = 6, l.tag_valid = 7;
        l.list_head = 0, l.list_count = 0x10, l.node_object = 0, l.node_next = 0x10, l.units = 0xD18, l.unit_id = 0x20;
        l.wars = 0x1E30, l.war_count = 0x1E3C, l.war_attacker = 0x150, l.war_defender = 0x158, l.war_name = 0x28;

        // RUS with 100 armies: the fake's army, each with an id of its own.
        constexpr uint32_t kUnits = 100;
        struct alignas(8) Army {
            uint8_t bytes[0x260];
        };
        struct alignas(8) Node {
            uint8_t bytes[0x20];
        };
        auto& armies = *new std::vector<Army>(kUnits);
        auto& nodes = *new std::vector<Node>(kUnits);
        for (uint32_t i = 0; i < kUnits; ++i) {
            std::memcpy(armies[i].bytes, fake.army, sizeof fake.army);
            FakeWorld::set(armies[i].bytes, 0x20, 0x0000100000000036ull + (uint64_t{i} << 32));
            FakeWorld::set(nodes[i].bytes, 0, reinterpret_cast<uintptr_t>(armies[i].bytes));
            FakeWorld::set(nodes[i].bytes, 0x10,
                           i + 1 < kUnits ? reinterpret_cast<uintptr_t>(nodes[i + 1].bytes) : uintptr_t{0});
        }
        FakeWorld::set(fake.rus, 0xD18, reinterpret_cast<uintptr_t>(nodes[0].bytes));
        FakeWorld::set(fake.rus, 0xD18 + 0x10, int32_t{kUnits});

        std::vector<uint64_t> ids;
        const auto reads = [] { return anvil_game::guarded_reads().reads; };
        uint64_t at = reads();
        CHECK((anvil_game::read_country_units(l, "RUS", ids) == ANVIL_OK && ids.size() == kUnits));
        const uint64_t listing = reads() - at;
        // One read per node (its object and next node together) and one per unit's id.
        CHECK(listing <= 2 * kUnits + 16);

        // A unit's name by its id: the walk stops at it, so the first unit costs the same in any list,
        // and the cost grows with the unit's place in the list, by a node and an id each.
        std::string name;
        std::vector<uint64_t> cost;
        for (const uint64_t id : ids) {
            at = reads();
            CHECK(anvil_game::read_unit_name(l, "RUS", id, name) == ANVIL_OK);
            cost.push_back(reads() - at);
        }
        CHECK((cost.size() == kUnits && cost.front() <= 16 && cost.back() - cost.front() == 2 * (kUnits - 1)));
        // Every unit of the country, one by one: n * n reads, where reading the whole list each time made it
        // 2.5 * n * n (the list, then the ids up to the unit).
        uint64_t all = 0;
        for (const uint64_t c : cost) all += c;
        CHECK(all <= uint64_t{kUnits} * kUnits + 16 * kUnits);
        // A unit that is not there reads the whole list once, and a broken list after the unit does not matter.
        at = reads();
        CHECK(anvil_game::read_unit_name(l, "RUS", 777, name) == ANVIL_ERROR_NOT_FOUND);
        CHECK((reads() - at >= 2 * kUnits && reads() - at <= cost.back()));
        FakeWorld::set(nodes[kUnits - 1].bytes, 0x10, uintptr_t{0x10});  // an unreadable next node
        CHECK((anvil_game::read_unit_name(l, "RUS", ids.front(), name) == ANVIL_OK &&
              anvil_game::read_unit_name(l, "RUS", 777, name) == ANVIL_ERROR_INTERNAL &&
              anvil_game::read_country_units(l, "RUS", ids) == ANVIL_ERROR_INTERNAL));
        FakeWorld::set(nodes[kUnits - 1].bytes, 0x10, uintptr_t{0});
        // A loop ends at the list's limit as garbage.
        FakeWorld::set(nodes[kUnits - 1].bytes, 0x10, reinterpret_cast<uintptr_t>(nodes[0].bytes));
        CHECK(anvil_game::read_unit_name(l, "RUS", 777, name) == ANVIL_ERROR_INTERNAL);
        FakeWorld::set(nodes[kUnits - 1].bytes, 0x10, uintptr_t{0});

        // 200 running wars, the fake's two first: a war is compared a block of 64 at a time up to it, so the
        // first copies one block of the list and the last all of it, and none allocates.
        constexpr int32_t kWars = 200;
        auto& wars = *new std::vector<uintptr_t>(kWars);
        for (int32_t i = 0; i < kWars; ++i) wars[i] = 0x10000 + 0x1000 * static_cast<uintptr_t>(i);
        wars[0] = reinterpret_cast<uintptr_t>(fake.war_a);
        wars[kWars - 1] = reinterpret_cast<uintptr_t>(fake.war_b);
        FakeWorld::set(game.root, 0x1E30, reinterpret_cast<uintptr_t>(wars.data()));
        FakeWorld::set(game.root, 0x1E3C, kWars);
        const auto bytes = [] { return anvil_game::guarded_reads().bytes; };
        AnvilGameWar war{};
        uint64_t from = bytes();
        CHECK((anvil_game::read_war(l, wars[0], war) == ANVIL_OK && std::strcmp(war.attacker.text, "RUS") == 0));
        const uint64_t first = bytes() - from;
        from = bytes();
        CHECK((anvil_game::read_war(l, wars[kWars - 1], war) == ANVIL_OK && std::strcmp(war.attacker.text, "TUR") == 0));
        const uint64_t last = bytes() - from;
        CHECK(last - first == (kWars - 64) * 8);
        CHECK(anvil_game::read_war(l, 0x1000, war) == ANVIL_ERROR_NOT_FOUND);
        // What anvil-game's daily pass reads of a war it has just listed: the war alone, no lookup.
        from = bytes();
        CHECK((anvil_game::read_listed_war(l, wars[kWars - 1], war) == ANVIL_OK && bytes() - from == 16));
        FakeWorld::set(game.root, 0x1E3C, int32_t{1});
        FakeWorld::set(game.root, 0x1E30, reinterpret_cast<uintptr_t>(fake.wars));
    });

    co_yield "anvil-game.world: rulers, flags and variables";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && ANVIL_GAME_WORLD_HAS(world, province_variable_names)));
        if (world == nullptr) return;
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_rulers(game.root, image);
        game.set_session(game.session);
        frame(game.app, 1);
        AnvilGameSession session{};
        CHECK(service->session(&session) == 1);

        AnvilGameMonarch m{};
        m.size = sizeof(m);
        CHECK(world->monarch("RUS", ANVIL_GAME_MONARCH_RULER, &m) == ANVIL_ERROR_WRONG_PHASE);  // between frames
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK((world->monarch("rus", ANVIL_GAME_MONARCH_RULER, &m) == ANVIL_OK && m.size == sizeof(m) &&
                  m.kind == ANVIL_GAME_MONARCH_RULER && m.id == FakeWorld::kRulerId &&
                  std::strcmp(m.country.text, "RUS") == 0 && m.flags == 0 && m.adm == 6 && m.dip == 4 && m.mil == 5 &&
                  m.claim == 0 && m.leader == FakeWorld::kLeaderId));
            CHECK((m.birth.year == 1672 && m.birth.month == 6 && m.birth.day == 9 && m.birth.session == session.number &&
                  m.birth.size == sizeof(AnvilGameDate)));
            AnvilGameMonarch c{};
            c.size = sizeof(c);
            CHECK((world->monarch("RUS", ANVIL_GAME_MONARCH_CONSORT, &c) == ANVIL_OK &&
                  c.flags == ANVIL_GAME_MONARCH_FEMALE && c.leader == 0));
            // The game's placeholder heir is "none", and so is a null pointer.
            CHECK(world->monarch("RUS", ANVIL_GAME_MONARCH_HEIR, &c) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->monarch("TUR", ANVIL_GAME_MONARCH_CONSORT, &c) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->monarch("XXX", ANVIL_GAME_MONARCH_RULER, &c) == ANVIL_ERROR_NOT_FOUND);
            CHECK((world->monarch("RUS", 3, &c) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->monarch(nullptr, 0, &c) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->monarch("RUS", 0, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));
            CHECK((world->monarch("TUR", ANVIL_GAME_MONARCH_RULER, &c) == ANVIL_OK && c.flags == ANVIL_GAME_MONARCH_REGENCY));
            CHECK((world->monarch("TUR", ANVIL_GAME_MONARCH_HEIR, &c) == ANVIL_OK && c.claim == 75000));
            // A caller built against a shorter struct gets only that much.
            AnvilGameMonarch shorter{};
            shorter.size = offsetof(AnvilGameMonarch, birth);
            shorter.leader = 77;
            CHECK((world->monarch("RUS", 0, &shorter) == ANVIL_OK && shorter.mil == 5 && shorter.leader == 77));

            char text[32] = {};
            uint32_t length = 0;
            CHECK((world->monarch_name("RUS", ANVIL_GAME_MONARCH_RULER, text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "Pyotr I") == 0 && length == 7));
            CHECK(world->monarch_name("RUS", ANVIL_GAME_MONARCH_HEIR, text, sizeof text, &length) == ANVIL_ERROR_NOT_FOUND);
            CHECK((world->monarch_dynasty("RUS", ANVIL_GAME_MONARCH_CONSORT, text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "Romanov") == 0));
            // A regency council shows its heir's dynasty, a queen regent her own.
            CHECK((world->monarch_dynasty("TUR", ANVIL_GAME_MONARCH_RULER, text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "Osmanoglu") == 0));
            fake.monarch_vtable[0x60 / 8] = image.address(FakeWorld::kQueenRegent);
            CHECK((world->monarch_dynasty("TUR", ANVIL_GAME_MONARCH_RULER, text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "Romanov") == 0));
            fake.monarch_vtable[0x60 / 8] = reinterpret_cast<uintptr_t>(&fake_frame_body);  // not a getter of the game
            CHECK((world->monarch_dynasty("TUR", ANVIL_GAME_MONARCH_RULER, text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "Romanov") == 0));
            fake.monarch_vtable[0x60 / 8] = image.address(FakeWorld::kNotQueenRegent);

            std::int32_t id = -1;
            CHECK((world->flag_id("great_northern_war", &id) == ANVIL_OK && id == 2));
            CHECK((world->flag_id("Great_Northern_War", &id) == ANVIL_ERROR_NOT_FOUND &&
                  world->flag_id("", &id) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->flag_id("x", nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));
            CHECK((world->flag_name(3, text, sizeof text, &length) == ANVIL_OK && std::strcmp(text, "met_the_tsar") == 0));
            CHECK((world->flag_name(4, text, sizeof text, &length) == ANVIL_ERROR_NOT_FOUND &&
                  world->flag_name(-1, text, sizeof text, &length) == ANVIL_ERROR_NOT_FOUND));
            AnvilGameFlag flags[4] = {};
            uint32_t count = 0;
            CHECK((world->country_flags("RUS", flags, 4, &count) == ANVIL_OK && count == 2 && flags[0].id == 0 &&
                  flags[1].id == 2 && flags[1].date.year == 1700 && flags[1].date.month == 8 && flags[1].date.day == 19 &&
                  flags[1].date.session == session.number));
            CHECK((world->country_flags("RUS", flags, 1, &count) == ANVIL_OK && count == 2));
            CHECK((world->country_flags("TUR", nullptr, 0, &count) == ANVIL_OK && count == 0));
            CHECK(world->country_flags("XXX", flags, 4, &count) == ANVIL_ERROR_NOT_FOUND);
            // A province's own flags and its permanent ones, each once.
            CHECK((world->province_flags(1, flags, 4, &count) == ANVIL_OK && count == 2 && flags[0].id == 1 &&
                  flags[0].date.year == 1701 && flags[1].id == 3 && flags[1].date.year == 1651));
            CHECK(world->province_flags(4, flags, 4, &count) == ANVIL_ERROR_NOT_FOUND);
            CHECK((world->monarch_flags("RUS", ANVIL_GAME_MONARCH_RULER, flags, 4, &count) == ANVIL_OK && count == 1 &&
                  flags[0].id == 3 && flags[0].date.year == 1697));
            CHECK(world->monarch_flags("RUS", ANVIL_GAME_MONARCH_HEIR, flags, 4, &count) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->monarch_flags("RUS", 7, flags, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK((world->global_flags(flags, 4, &count) == ANVIL_OK && count == 1 && flags[0].id == 2));

            std::int32_t value = 0;
            CHECK((world->country_variable("RUS", "treasury_plan", &value) == ANVIL_OK && value == 2500));
            CHECK((world->country_variable("RUS", fake.long_variable.c_str(), &value) == ANVIL_OK && value == -1000));
            CHECK((world->country_variable("RUS", "Treasury_Plan", &value) == ANVIL_ERROR_NOT_FOUND &&
                  world->country_variable("RUS", "", &value) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country_variable("RUS", "x", nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));
            CHECK(world->province_variable(1, "treasury_plan", &value) == ANVIL_ERROR_NOT_FOUND);
            char names[64] = {};
            const std::string all = std::string("treasury_plan") + '\0' + fake.long_variable + '\0';
            CHECK((world->country_variable_names("RUS", names, sizeof names, &length) == ANVIL_OK &&
                  length == all.size() && std::memcmp(names, all.data(), all.size()) == 0));
            std::memset(names, 0x7F, sizeof names);
            CHECK((world->country_variable_names("RUS", names, 20, &length) == ANVIL_OK && length == all.size() &&
                  std::strcmp(names, "treasury_plan") == 0 && names[14] == 0x7F));  // whole names only
            CHECK((world->country_variable_names("RUS", nullptr, 0, &length) == ANVIL_OK && length == all.size()));
            CHECK((world->province_variable_names(1, names, sizeof names, &length) == ANVIL_OK && length == 0));
            CHECK(world->country_variable_names("RUS", nullptr, 4, &length) == ANVIL_ERROR_INVALID_ARGUMENT);
            // Names in Windows-1252, as the game's files write them: the UTF-8 the names' calls
            // give finds them again, and so do the game's own bytes.
            FakeWorld::set_key(fake.flag_names[3], "\xE9tat_\x80");
            CHECK((world->flag_name(3, text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "\xC3\xA9tat_\xE2\x82\xAC") == 0));
            id = -1;
            CHECK((world->flag_id(text, &id) == ANVIL_OK && id == 3));
            id = -1;
            CHECK((world->flag_id("\xE9tat_\x80", &id) == ANVIL_OK && id == 3));
            CHECK(world->flag_id("\xC3\xA9tat", &id) == ANVIL_ERROR_NOT_FOUND);
            FakeWorld::set_key(fake.flag_names[3], fake.flag_texts[3]);
            FakeWorld::set_key(fake.variable_nodes[0] + 0x10, "pr\xEAt_plan");
            CHECK((world->country_variable_names("RUS", names, sizeof names, &length) == ANVIL_OK &&
                  std::strcmp(names, "pr\xC3\xAAt_plan") == 0));
            value = 0;
            CHECK((world->country_variable("RUS", names, &value) == ANVIL_OK && value == 2500));
            value = 0;
            CHECK((world->country_variable("RUS", "pr\xEAt_plan", &value) == ANVIL_OK && value == 2500));
            FakeWorld::set_key(fake.variable_nodes[0] + 0x10, "treasury_plan");
            // A variable list cut short costs that answer.
            FakeWorld::set(fake.rus, 0x330 + 0x20, uint64_t{3});
            CHECK(world->country_variable("RUS", "treasury_plan", &value) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.rus, 0x330 + 0x20, uint64_t{2});
        };
        frame(game.app, 1);
        CHECK(ran);
        g_in_frame_handler = nullptr;

        // Absent on a build: NOT_DECLARED.
        anvil_game::WorldLayout l;
        AnvilGameMonarch none{};
        std::vector<anvil_game::FlagEntry> no_flags;
        std::vector<anvil_game::VariableEntry> no_variables;
        std::int32_t no_id = 0;
        CHECK((anvil_game::read_monarch(l, "RUS", 0, none) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_flag_id(l, "x", no_id) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_global_flags(l, no_flags) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_country_variables(l, "RUS", no_variables) == ANVIL_ERROR_NOT_DECLARED));

        const uint8_t no[] = {0x32, 0xC0, 0xC3}, yes[] = {0xB0, 0x01, 0xC3}, other[] = {0x8A, 0x41, 0x08};
        bool flag = true;
        CHECK((anvil_game::decode_bool_getter(no, sizeof no, flag) && !flag));
        CHECK((anvil_game::decode_bool_getter(yes, sizeof yes, flag) && flag));
        CHECK((!anvil_game::decode_bool_getter(other, sizeof other, flag) && !anvil_game::decode_bool_getter(no, 2, flag)));
    });

    co_yield "anvil-game.world: a variable by its name, from its bucket";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && ANVIL_GAME_WORLD_HAS(world, province_variable_names)));
        if (world == nullptr) return;
        // The game's hash: 32-bit FNV-1, the bytes sign-extended (values from an independent computation).
        CHECK((anvil_game::variable_name_hash("") == 0x811C9DC5u &&
              anvil_game::variable_name_hash("treasury_plan") == 0x802BEA24u &&
              anvil_game::variable_name_hash("pr\xEAt_plan") == 0xC3A55CCDu &&
              anvil_game::variable_name_hash(std::string_view("treasury_plan\0x", 15)) == 0x802BEA24u));
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_rulers(game.root, image);
        game.set_session(game.session);
        frame(game.app, 1);

        // Kazan (province 2): 300 variables over 64 buckets, names on the heap, one in Windows-1252.
        FakeVariableMap& map = *new FakeVariableMap;
        for (int i = 0; i < 300; ++i) {
            char name[32];
            std::snprintf(name, sizeof name, "variable_number_%03d", i);
            map.names.emplace_back(name);
            map.values.push_back((i - 150) * 1000 + i);
        }
        map.names[7] = "pr\xEAt_variable_number_007";
        map.install(fake.province(2) + 0x238);
        CHECK(map.order.size() == 300);
        size_t largest = 0;
        for (size_t b = 0; b < FakeVariableMap::kBuckets; ++b) {
            largest = std::max<size_t>(largest, std::count_if(map.names.begin(), map.names.end(), [&](const std::string& n) {
                                                    return FakeVariableMap::bucket_of(n) == b;
                                                }));
        }
        CHECK(largest >= 3);  // buckets of several names: the search walks a bucket

        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            // Every variable gives the value the names' call and the game hold.
            std::vector<char> names(16384);
            uint32_t length = 0;
            CHECK((world->province_variable_names(2, names.data(), static_cast<uint32_t>(names.size()), &length) ==
                      ANVIL_OK &&
                  length < names.size()));
            size_t listed = 0;
            for (size_t at = 0; at < length; ++listed) {
                const std::string name(names.data() + at);
                at += name.size() + 1;
                const size_t i = map.order[listed];
                int32_t value = 0;
                CHECK((world->province_variable(2, name.c_str(), &value) == ANVIL_OK && value == map.values[i]));
            }
            CHECK(listed == 300);
            for (size_t i = 0; i < map.names.size(); ++i) {
                int32_t value = 0;
                CHECK((world->province_variable(2, map.names[i].c_str(), &value) == ANVIL_OK && value == map.values[i]));
            }
            int32_t value = 0;
            CHECK((world->province_variable(2, "variable_number_300", &value) == ANVIL_ERROR_NOT_FOUND &&
                  world->province_variable(2, "variable_number_00", &value) == ANVIL_ERROR_NOT_FOUND));
            // The UTF-8 of the Windows-1252 name, which no bucket holds, from the list.
            value = 0;
            CHECK((world->province_variable(2, "pr\xC3\xAAt_variable_number_007", &value) == ANVIL_OK &&
                  value == map.values[7]));

            // The lookup reads its bucket, not the map: with every other name unreadable it still
            // answers, while a read of the whole list (the names' call) fails.
            for (const size_t target : {size_t{0}, size_t{150}, size_t{299}}) {
                const size_t bucket = FakeVariableMap::bucket_of(map.names[target]);
                for (size_t i = 0; i < map.names.size(); ++i) {
                    if (FakeVariableMap::bucket_of(map.names[i]) != bucket) map.poison(i);
                }
                value = 0;
                CHECK((world->province_variable(2, map.names[target].c_str(), &value) == ANVIL_OK &&
                      value == map.values[target]));
                CHECK(world->province_variable_names(2, names.data(), static_cast<uint32_t>(names.size()), &length) ==
                      ANVIL_ERROR_INTERNAL);
                for (size_t i = 0; i < map.names.size(); ++i) map.heal(i);
            }

            // A value changed in place is the one read, as the game's getter reads it.
            FakeWorld::set(map.nodes[42].bytes, 0x30, int32_t{123456});
            CHECK((world->province_variable(2, map.names[42].c_str(), &value) == ANVIL_OK && value == 123456));
            FakeWorld::set(map.nodes[42].bytes, 0x30, map.values[42]);

            // A bucket array that does not read as one: the list answers alone.
            FakeWorld::set(fake.province(2), 0x238 + 0x40, uint64_t{62});  // not a power of two less one
            const size_t last = map.order.back(), first = map.order.front();
            value = 0;
            CHECK((world->province_variable(2, map.names[last].c_str(), &value) == ANVIL_OK && value == map.values[last]));
            map.poison(first);  // and the list is read then
            CHECK(world->province_variable(2, map.names[last].c_str(), &value) == ANVIL_ERROR_INTERNAL);
            map.heal(first);
            FakeWorld::set(fake.province(2), 0x238 + 0x40, uint64_t{FakeVariableMap::kBuckets - 1});
            FakeWorld::set(fake.province(2), 0x238 + 0x28, uintptr_t{0x10});  // an unreadable array
            FakeWorld::set(fake.province(2), 0x238 + 0x30, uintptr_t{0x10 + FakeVariableMap::kBuckets * 16});
            CHECK((world->province_variable(2, map.names[150].c_str(), &value) == ANVIL_OK && value == map.values[150]));
            FakeWorld::set(fake.province(2), 0x238 + 0x28, reinterpret_cast<uintptr_t>(map.buckets.data()));
            FakeWorld::set(fake.province(2), 0x238 + 0x30,
                           reinterpret_cast<uintptr_t>(map.buckets.data()) + FakeVariableMap::kBuckets * 16);
        };
        frame(game.app, 1);
        CHECK(ran);
        g_in_frame_handler = nullptr;
        FakeWorld::set(fake.province(2), 0x238 + 0x18, uintptr_t{0});
    });
    co_return 0;
}
ANVIL_SEQUENCE(world_steps, world_sequence(),
    "anvil-game.world: reads on the main thread after an outer frame, in a session",
    "anvil-game.world: units and the selection",
    "anvil-game.world: a lookup by id reads up to its unit or war, not the whole list",
    "anvil-game.world: rulers, flags and variables",
    "anvil-game.world: a variable by its name, from its bucket");
TEST_CASE("anvil-game.world: reads on the main thread after an outer frame, in a session", "[anvil_game_plugin_tests]") { world_steps.step("anvil-game.world: reads on the main thread after an outer frame, in a session"); }
TEST_CASE("anvil-game.world: units and the selection", "[anvil_game_plugin_tests]") { world_steps.step("anvil-game.world: units and the selection"); }
TEST_CASE("anvil-game.world: a lookup by id reads up to its unit or war, not the whole list", "[anvil_game_plugin_tests]") { world_steps.step("anvil-game.world: a lookup by id reads up to its unit or war, not the whole list"); }
TEST_CASE("anvil-game.world: rulers, flags and variables", "[anvil_game_plugin_tests]") { world_steps.step("anvil-game.world: rulers, flags and variables"); }
TEST_CASE("anvil-game.world: a variable by its name, from its bucket", "[anvil_game_plugin_tests]") { world_steps.step("anvil-game.world: a variable by its name, from its bucket"); }

}  // namespace anvil_game_tests
