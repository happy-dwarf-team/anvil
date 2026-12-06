// anvil-game on the loaded plugin: the campaign's events, peace, the unit panel's
// commands, a session's end, anvil-script's world window and a benchmark start.
// The cases run in this order, after those of the files before this one in
// CMakeLists.txt (anvil_game_plugin_tests).
#include "anvil_game/loaded.hpp"

namespace anvil_game_tests {

anvil_test::Sequence campaign_sequence() {
    // After the cases before it, which load the plugin.
    if (plugin == nullptr || service == nullptr) co_return anvil_test::kStopFailed;

    co_yield "anvil-game: the campaign's events after outer frames";
    anvil_test::guarded([&] {
        constexpr int32_t kDay = 24;
        constexpr int32_t k31Dec = 43'800'000 + 1719 * 365 * kDay + 364 * kDay;
        game.set_date(k31Dec - 2 * kDay);
        frame(game.app, 1);  // far ahead: a day and a month
        campaign.clear();
        game.set_date(k31Dec - kDay);
        frame(game.app, 1);
        CHECK((campaign == std::vector<std::string>{"day 1 1719.12.30"}));
        // A frame inside a game update moves the date; the next outer frame reports it.
        game.set_date(k31Dec);
        frame(game.app, 0);
        CHECK(campaign.size() == 1);
        frame(game.app, 1);
        CHECK((campaign.size() == 2 && campaign[1] == "day 1 1719.12.31"));
        campaign.clear();
        game.set_date(k31Dec + kDay);
        frame(game.app, 1);
        CHECK((campaign == std::vector<std::string>{"day 1 1720.1.1", "month 1 1720.1.1", "year 1 1720.1.1"}));

        // Wars: the Great War ran from the start; a new one is told on the next day, once.
        auto& fake_wars = *reinterpret_cast<int32_t*>(game.root + 0x1E3C);
        campaign.clear();
        fake_wars = 2;
        frame(game.app, 1);
        CHECK(campaign.empty());  // no new day: the wars are not read
        game.set_date(k31Dec + 2 * kDay);
        frame(game.app, 1);
        CHECK((campaign == std::vector<std::string>{"day 1 1720.1.2", "war started Small TUR RUS"}));
        game.set_date(k31Dec + 3 * kDay);
        frame(game.app, 1);
        CHECK(campaign.size() == 3);
        fake_wars = 1;
        game.set_date(k31Dec + 4 * kDay);
        frame(game.app, 1);
        CHECK((campaign.size() == 5 && campaign[4] == "war ended Small TUR RUS"));

        // A new war at the Great War's address (anvil#538): its history now
        // dates it, so the next day ends the old war and starts the new one.
        auto* great = *reinterpret_cast<uint8_t**>(*reinterpret_cast<uintptr_t*>(game.root + 0x1E30));
        alignas(8) static uint8_t entry[0x48] = {};
        alignas(8) static uintptr_t node[3] = {};
        FakeWorld::set(entry, 0x10, int32_t{k31Dec + 4 * kDay});
        node[0] = reinterpret_cast<uintptr_t>(entry);
        FakeWorld::set(great, 0x128, reinterpret_cast<uintptr_t>(node));
        std::memcpy(great + 0x28, "Third War", 9);
        campaign.clear();
        game.set_date(k31Dec + 5 * kDay);
        frame(game.app, 1);
        CHECK((campaign == std::vector<std::string>{"day 1 1720.1.5", "war ended Great War RUS TUR",
                                                    "war started Third War RUS TUR"}));
        game.set_date(k31Dec + 6 * kDay);
        frame(game.app, 1);
        CHECK(campaign.size() == 4);  // the same war the next day
        // An entry of year 1 does not date a war: the game's start-date getter of a war skips it.
        FakeWorld::set(entry, 0x10, int32_t{anvil_game::kUnsetDate});
        std::memcpy(great + 0x28, "Great War", 9);
        game.set_date(k31Dec + 7 * kDay);
        frame(game.app, 1);
        CHECK((campaign.size() == 7 && campaign[5] == "war ended Third War RUS TUR" &&
              campaign[6] == "war started Great War RUS TUR"));
        FakeWorld::set(great, 0x128, uintptr_t{0});
        game.set_date(k31Dec + 8 * kDay);
        frame(game.app, 1);
        CHECK(campaign.size() == 8);  // no history at all: the same start date, nothing told

        // Province owners: compared on each new day, one event per province.
        auto* provinces = *reinterpret_cast<uint8_t**>(game.root + 0x1CA8);
        const auto province = [&](int id) { return provinces + id * FakeWorld::kProvinceSize; };
        const uint64_t moskva_owner = *reinterpret_cast<uint64_t*>(province(1) + 0x468);
        const uint64_t wasteland_owner = *reinterpret_cast<uint64_t*>(province(2) + 0x468);
        CHECK(owners_heard.empty());  // nothing changed so far
        FakeWorld::set(province(1), 0x468, game_tag("TUR", 1));
        FakeWorld::set(province(2), 0x468, game_tag("RUS", 0));
        frame(game.app, 1);
        CHECK(owners_heard.empty());  // no new day: the owners are not read
        game.set_date(k31Dec + 9 * kDay);
        frame(game.app, 1);
        CHECK((owners_heard == std::vector<std::string>{"1 TUR RUS", "2 RUS -"}));
        game.set_date(k31Dec + 10 * kDay);
        frame(game.app, 1);
        CHECK(owners_heard.size() == 2);  // told once
        // A read that fails (province 3 holds another ID) skips the day: nothing looks changed.
        FakeWorld::set(province(1), 0x468, moskva_owner);
        FakeWorld::set(province(3), 0x20, 7);
        game.set_date(k31Dec + 11 * kDay);
        frame(game.app, 1);
        CHECK(owners_heard.size() == 2);
        FakeWorld::set(province(3), 0x20, 3);
        game.set_date(k31Dec + 12 * kDay);
        frame(game.app, 1);
        CHECK((owners_heard.size() == 3 && owners_heard[2] == "1 RUS TUR"));
        FakeWorld::set(province(2), 0x468, wasteland_owner);
        game.set_date(k31Dec + 13 * kDay);
        frame(game.app, 1);
        CHECK((owners_heard.size() == 4 && owners_heard[3] == "2 - RUS"));
        owners_heard.clear();

        // The player's country: formed, observed, then a new session starts a new baseline.
        campaign.clear();
        FakeWorld::set(game.root, 0x1E60, game_tag("TUR", 1));
        frame(game.app, 1);
        CHECK((campaign == std::vector<std::string>{"player RUS TUR"}));
        FakeWorld::set(game.root, 0x1E60, game_tag("O00", 2, 7));
        FakeWorld::set(game.root, 0x1E68, game_tag("RUS", 0));
        frame(game.app, 1);
        CHECK((campaign.size() == 2 && campaign[1] == "player TUR RUS"));
        frame(game.app, 1);
        CHECK(campaign.size() == 2);
        campaign.clear();
        const auto set_session = reinterpret_cast<void (*)(void*, void*)>(image.address(0x756A30));
        FakeWorld::set(game.root, 0x1E60, game_tag("TUR", 1));
        game.set_date(k31Dec - 100 * kDay);
        fake_wars = 2;
        set_session(game.root, game.session);
        frame(game.app, 1);
        CHECK((campaign.empty() && owners_heard.empty()));
        fake_wars = 1;
    });

    co_yield "anvil-game.peace: the game's peace treaty, told after the outer frame before the wars";
    anvil_test::guarded([&] {
        constexpr int32_t kDay = 24;
        const auto execute = reinterpret_cast<void (*)(void*)>(image.address(0x976730));
        auto& fake_wars = *reinterpret_cast<int32_t*>(game.root + 0x1E3C);
        const uint64_t great = *reinterpret_cast<uintptr_t*>(*reinterpret_cast<uintptr_t*>(game.root + 0x1E30));
        // The offer: TUR gives to O00, a separate peace in the Great War (RUS and O00
        // against TUR), which O00 demanded; two of its three valid terms are chosen.
        alignas(8) static uint8_t offer[0x1C0];
        alignas(8) static uint8_t terms[3][0x30];
        static uintptr_t valid[3];
        for (int i = 0; i < 3; ++i) valid[i] = reinterpret_cast<uintptr_t>(terms[i]);
        terms[0][0x20] = 1;
        terms[2][0x20] = 1;
        const auto set_offer = [&](uint64_t giver, uint64_t taker, bool demand, int count) {
            FakeWorld::set(offer, 0x10, giver);
            FakeWorld::set(offer, 0x18, taker);
            offer[0x20] = demand ? 1 : 0;
            FakeWorld::set(offer, 0x88, reinterpret_cast<uintptr_t>(valid));
            FakeWorld::set(offer, 0x90, reinterpret_cast<uintptr_t>(valid + count));
        };
        CHECK(ANVIL_GAME_SUPPORTS(service, ANVIL_GAME_CAN_EVENT_PEACE));
        int32_t date = 0;
        std::memcpy(&date, game.root + 0x1DD0, sizeof date);

        // Signed in a frame without a new day: told after it.
        set_offer(game_tag("TUR", 1), game_tag("O00", 2, 7), true, 3);
        campaign.clear();
        const int runs = g_fake_peaces;
        execute(offer);
        CHECK((g_fake_peaces == runs + 1 && campaign.empty()));
        frame(game.app, 1);
        CHECK((campaign == std::vector<std::string>{"peace TUR O00 flags=1 terms=2 war=" + std::to_string(great)}));
        frame(game.app, 1);
        CHECK(campaign.size() == 1);  // told once

        // A white peace RUS offered to TUR, which ends the Great War on that day: the
        // day, then the peace, then the war's end.
        campaign.clear();
        set_offer(game_tag("TUR", 1), game_tag("RUS", 0), false, 0);
        std::memset(terms[1], 0, sizeof terms[1]);
        execute(offer);
        fake_wars = 0;
        game.set_date(date + kDay);
        frame(game.app, 1);
        // The fake list empties, so its other war ends that day too, after the peace.
        const bool white = campaign.size() == 4 && campaign[0].rfind("day 1 ", 0) == 0 &&
                           campaign[1] == "peace TUR RUS flags=2 terms=0 war=" + std::to_string(great) &&
                           campaign[2] == "war ended Great War RUS TUR" && campaign[3] == "war ended Small TUR RUS";
        CHECK(white);
        if (!white) {
            for (const std::string& e : campaign) std::printf("    heard: %s\n", e.c_str());
        }
        fake_wars = 1;
        game.set_date(date + 2 * kDay);
        frame(game.app, 1);  // the war's start again, as a new war

        // Two on one side (RUS and O00 both attack): no war between them, war 0.
        campaign.clear();
        set_offer(game_tag("O00", 2, 7), game_tag("RUS", 0), false, 1);
        execute(offer);
        frame(game.app, 1);
        CHECK((campaign == std::vector<std::string>{"peace O00 RUS flags=0 terms=1 war=0"}));

        // An offer whose terms cannot be read (their vector in the null page): the game
        // still runs the treaty, nobody is told.
        campaign.clear();
        FakeWorld::set(offer, 0x88, uintptr_t{0x10});
        FakeWorld::set(offer, 0x90, uintptr_t{0x18});
        const int before = g_fake_peaces;
        execute(offer);
        frame(game.app, 1);
        CHECK((g_fake_peaces == before + 1 && campaign.empty()));

        // Signed on another thread: told on the main thread, after the frame.
        set_offer(game_tag("TUR", 1), game_tag("O00", 2, 7), true, 1);
        std::thread([&] { execute(offer); }).join();
        frame(game.app, 1);
        CHECK((campaign == std::vector<std::string>{"peace TUR O00 flags=1 terms=1 war=" + std::to_string(great)}));

        // In a frame that ends the session (a save loaded), the treaty is dropped.
        campaign.clear();
        const auto set_session = reinterpret_cast<void (*)(void*, void*)>(image.address(0x756A30));
        execute(offer);
        set_session(game.root, game.session);
        frame(game.app, 1);
        CHECK(campaign.empty());
        frame(game.app, 1);
        CHECK(campaign.empty());
        game.set_date(date);
    });

    co_yield "anvil-game.commands: the unit panel's commands, posted to the session";
    anvil_test::guarded([&] {
        const auto* commands = static_cast<const AnvilGameCommandsService*>(
            bus.get_service(ANVIL_GAME_COMMANDS_SERVICE, ANVIL_GAME_COMMANDS_SERVICE_VERSION));
        CHECK((commands != nullptr && ANVIL_GAME_COMMANDS_HAS(commands, post)));
        CHECK(contains(log, "anvil-game: service anvil-game.commands v1 to v3: drill yes, merge yes, split yes, "
                            "event option yes, speed yes, explore yes (sea and coast yes, stop yes), move yes, areas yes"));
        CHECK(bus.get_service(ANVIL_GAME_COMMANDS_SERVICE, 1) == commands);
        CHECK(bus.get_service(ANVIL_GAME_COMMANDS_SERVICE, 2) == commands);
        if (commands == nullptr) return;
        // Every type of this build, asked before posting (ADR 0024); no new version for them.
        for (uint32_t type = ANVIL_GAME_COMMANDS_CAN_DRILL; type <= ANVIL_GAME_COMMANDS_CAN_SUPPRESS_AREA; ++type) {
            CHECK(ANVIL_GAME_COMMANDS_SUPPORTS(commands, type));
        }
        CHECK((!ANVIL_GAME_COMMANDS_SUPPORTS(commands, 0) && !ANVIL_GAME_COMMANDS_SUPPORTS(commands, 10)));
        CHECK((ANVIL_GAME_COMMANDS_SUPPORTS(commands, ANVIL_GAME_COMMANDS_CAN_EXPLORE_SEA) &&
              ANVIL_GAME_COMMANDS_SUPPORTS(commands, ANVIL_GAME_COMMANDS_CAN_EXPLORE_COAST)));
        CHECK(bus.get_service(ANVIL_GAME_COMMANDS_SERVICE, ANVIL_GAME_COMMANDS_SERVICE_VERSION + 1) == nullptr);
        // The game's functions, verified at load, now jump to the stand-ins.
        const auto jump = [&](uint32_t rva, const void* target) {
            image.put(rva, {0x48, 0xB8});
            image.put_pointer(rva + 2, reinterpret_cast<uintptr_t>(target));
            image.put(rva + 10, {0xFF, 0xE0});
        };
        jump(0x14CA2D0, reinterpret_cast<const void*>(&fake_command_post));
        jump(0x1A332D4, reinterpret_cast<const void*>(&fake_command_new));
        jump(0xD671A0, reinterpret_cast<const void*>(&fake_drill_command));
        jump(0xD63680, reinterpret_cast<const void*>(&fake_split_command));
        jump(0xD5FF20, reinterpret_cast<const void*>(&fake_merge_command));
        jump(0xD6CD30, reinterpret_cast<const void*>(&fake_stop_command));
        jump(0x10BC2D0, reinterpret_cast<const void*>(&fake_option_selected));
        // The idler's game (+0x330 on Steam) and its session (+0x370), with the hot-join flag at +0x7D7.
        alignas(8) static uint8_t application[0x400] = {};
        alignas(8) static uint8_t session[0x880] = {};
        FakeWorld::set(game.session, 0x330, reinterpret_cast<uintptr_t>(application));
        FakeWorld::set(application, 0x370, reinterpret_cast<uintptr_t>(session));
        // RUS again, with a second army in Moskva that does not drill.
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_units(game.session, image);
        alignas(8) static uint8_t army2[0x260] = {};
        alignas(8) static uint8_t node2[0x20] = {};
        std::memcpy(army2, fake.army, sizeof army2);
        constexpr uint64_t kArmy2 = 0x000003EB00000036;
        FakeWorld::set(army2, 0x20, kArmy2);
        FakeWorld::set(army2, 0x1F8, reinterpret_cast<uintptr_t>(fake.idle));
        FakeWorld::set(node2, 0, reinterpret_cast<uintptr_t>(army2));
        FakeWorld::set(fake.unit_nodes[1], 0x10, reinterpret_cast<uintptr_t>(node2));
        FakeWorld::set(fake.rus, 0xD18 + 0x10, int32_t{3});
        FakeWorld::set(game.root, 0x1E60, game_tag("RUS", 0));
        game.set_session(game.session);
        frame(game.app, 1);

        // anvil.control, as the core registers it, and the gameplay plugin it knows.
        static AnvilControlService control{};
        control.size = sizeof(control);
        control.plugin_of = fake_plugin_of;
        bus.register_service("anvil", ANVIL_CONTROL_SERVICE, ANVIL_CONTROL_VERSION, &control);
        g_command_caller = new AnvilPlugin;
        AnvilPlugin* caller = g_command_caller;

        const AnvilGameUnitRef army = {FakeWorld::kArmyId, {"RUS"}, ANVIL_GAME_UNIT_ARMY};
        const AnvilGameUnitRef idle = {kArmy2, {"rus"}, ANVIL_GAME_UNIT_ARMY};
        const AnvilGameUnitRef navy = {FakeWorld::kNavyId, {"RUS"}, ANVIL_GAME_UNIT_NAVY};
        AnvilGameUnitRef refs[2] = {army, idle};
        AnvilGameCommand c{};
        c.size = sizeof(c);
        c.type = ANVIL_GAME_COMMAND_DRILL;
        c.flags = ANVIL_GAME_COMMAND_START;
        c.count = 2;
        c.units = refs;
        AnvilGameCommandResult out{};
        out.size = sizeof(out);
        CHECK(commands->post(caller, &c, &out) == ANVIL_ERROR_WRONG_PHASE);  // between frames
        CHECK(g_game_commands.calls.empty());

        const std::string session_text = pointer_text(session);
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK(commands->post(plugin, &c, &out) == ANVIL_ERROR_UNSUPPORTED);  // anvil-game is no gameplay plugin
            // Start over both: the drilling one is skipped, the other gets the button's command.
            CHECK((commands->post(caller, &c, &out) == ANVIL_OK && out.posted == 1 && out.skipped == 1 && out.refused == 0));
            CHECK((g_game_commands.calls ==
                   std::vector<std::string>{"new 68", "drill " + pointer_text(army2) + " 36", "post " + session_text}));
            g_game_commands.calls.clear();
            // Stop: the drilling one.
            c.flags = 0;
            CHECK((commands->post(caller, &c, &out) == ANVIL_OK && out.posted == 1 && out.skipped == 1));
            CHECK((g_game_commands.calls.size() == 3 &&
                  g_game_commands.calls[1] == "drill " + pointer_text(fake.army) + " 36"));
            g_game_commands.calls.clear();
            // Split the three regiments: two go.
            c.type = ANVIL_GAME_COMMAND_SPLIT;
            c.count = 1;
            CHECK((commands->post(caller, &c, &out) == ANVIL_OK && out.posted == 1 && out.skipped == 0));
            CHECK((g_game_commands.calls ==
                   std::vector<std::string>{"new 78", "split " + pointer_text(fake.army) + " 2", "post " + session_text}));
            g_game_commands.calls.clear();
            // Merge the two armies in Moskva, into the first.
            c.type = ANVIL_GAME_COMMAND_MERGE;
            c.count = 2;
            CHECK((commands->post(caller, &c, &out) == ANVIL_OK && out.posted == 1));
            CHECK((g_game_commands.calls ==
                   std::vector<std::string>{"new 68", "merge " + pointer_text(fake.army) + " " + pointer_text(army2) + " (2)",
                                            "post " + session_text}));
            g_game_commands.calls.clear();
            // Refused by the session: freed through slot 0.
            g_game_commands.allowed = false;
            CHECK((commands->post(caller, &c, &out) == ANVIL_OK && out.posted == 0 && out.refused == 1));
            CHECK((g_game_commands.calls.size() == 4 && g_game_commands.calls[3] == "free 1"));
            g_game_commands.allowed = true;
            g_game_commands.calls.clear();

            // Stop the navy's sea exploration: the stop-mission command with the navy, its id and the
            // land button's reason 0x36, as the siege panel's Cancel builds it; asked, then posted.
            alignas(8) static uint8_t exploring[0x10] = {};
            static uintptr_t exploring_vtable[11] = {};
            image.put(0x1761F78, {0xB8, 0x05, 0x00, 0x00, 0x00, 0xC3});  // mov eax,5 (EXPLORE); ret
            exploring_vtable[10] = image.address(0x1761F78);
            FakeWorld::set(exploring, 0, reinterpret_cast<uintptr_t>(exploring_vtable));
            FakeWorld::set(fake.navy, 0x1F8, reinterpret_cast<uintptr_t>(exploring));
            AnvilGameUnitRef fleet[1] = {navy};
            AnvilGameCommand stop{};
            stop.size = sizeof(stop);
            stop.type = ANVIL_GAME_COMMAND_EXPLORE;
            stop.explore = ANVIL_GAME_EXPLORE_STOP;
            stop.count = 1;
            stop.units = fleet;
            CHECK((commands->post(caller, &stop, &out) == ANVIL_OK && out.posted == 1 && out.skipped == 0 &&
                  out.refused == 0));
            CHECK((g_game_commands.calls == std::vector<std::string>{"new 70", "stop", "valid", "post " + session_text}));
            if (!g_game_commands.posted.empty()) {
                const void* made = g_game_commands.posted.back();
                CHECK(at_offset<uintptr_t>(made, 0x50) == reinterpret_cast<uintptr_t>(fake.navy));
                CHECK(at_offset<uint64_t>(made, 0x58) == FakeWorld::kNavyId);
                CHECK(at_offset<uint8_t>(made, 0x60) == 0x36);
            }
            g_game_commands.calls.clear();
            // Its IsValid says no: freed through slot 0, not posted.
            g_command_valid = false;
            CHECK((commands->post(caller, &stop, &out) == ANVIL_OK && out.posted == 0 && out.refused == 1));
            CHECK((g_game_commands.calls == std::vector<std::string>{"new 70", "stop", "valid", "free 1"}));
            g_command_valid = true;
            g_game_commands.calls.clear();
            // An idle navy is skipped, nothing built.
            FakeWorld::set(fake.navy, 0x1F8, reinterpret_cast<uintptr_t>(fake.idle));
            CHECK((commands->post(caller, &stop, &out) == ANVIL_OK && out.posted == 0 && out.skipped == 1));
            CHECK(g_game_commands.calls.empty());

            // Nothing reaches the game: a navy with an army, a foreign or gone unit, a hot-join, a suspended caller.
            refs[1] = navy;
            CHECK(commands->post(caller, &c, &out) == ANVIL_ERROR_INVALID_ARGUMENT);
            refs[1] = {FakeWorld::kArmyId, {"TUR"}, ANVIL_GAME_UNIT_ARMY};
            CHECK(commands->post(caller, &c, &out) == ANVIL_ERROR_NOT_FOUND);
            refs[1] = {777, {"RUS"}, ANVIL_GAME_UNIT_ARMY};
            CHECK(commands->post(caller, &c, &out) == ANVIL_ERROR_NOT_FOUND);
            refs[1] = idle;
            session[0x7D7] = 1;
            CHECK(commands->post(caller, &c, &out) == ANVIL_ERROR_WRONG_PHASE);
            session[0x7D7] = 0;
            g_command_caller_suspended = 1;
            CHECK(commands->post(caller, &c, &out) == ANVIL_ERROR_SUSPENDED);
            g_command_caller_suspended = 0;
            // Observe mode: the player has no units of its own.
            FakeWorld::set(game.root, 0x1E60, game_tag("O00", 2, 7));
            FakeWorld::set(game.root, 0x1E68, game_tag("RUS", 0));
            CHECK(commands->post(caller, &c, &out) == ANVIL_ERROR_NOT_FOUND);
            FakeWorld::set(game.root, 0x1E60, game_tag("RUS", 0));
            CHECK(g_game_commands.calls.empty());

            // An event window in the idler's pop-ups (head at +0x78 on Steam), after another pop-up:
            // pending id 7, waiting, the buttons of options 0 (enabled) and 2 (disabled).
            alignas(8) static uint8_t other[0x10] = {};
            alignas(8) static uint8_t window[0x3E8] = {};
            alignas(8) static uint8_t nodes[2][0x20] = {};
            alignas(8) static uint8_t button0[0x130] = {}, button2[0x130] = {};
            alignas(8) static uint8_t button_nodes[2][0x20] = {};
            FakeWorld::set(window, 0, image.address(0x1D590F8));  // the event window's vtable on Steam
            FakeWorld::set(window, 0x120, int32_t{7});
            window[0x124] = 1;
            FakeWorld::set_short_string(button0 + 0x38, "6053_0");
            FakeWorld::set_short_string(button2 + 0x38, "6053_2");
            FakeWorld::set(button2, 0x124, int32_t{3});
            FakeWorld::set(button_nodes[0], 0, reinterpret_cast<uintptr_t>(button0));
            FakeWorld::set(button_nodes[0], 0x10, reinterpret_cast<uintptr_t>(button_nodes[1]));
            FakeWorld::set(button_nodes[1], 0, reinterpret_cast<uintptr_t>(button2));
            FakeWorld::set(window, 0x208, reinterpret_cast<uintptr_t>(button_nodes[0]));
            FakeWorld::set(nodes[0], 0, reinterpret_cast<uintptr_t>(other));
            FakeWorld::set(nodes[0], 0x10, reinterpret_cast<uintptr_t>(nodes[1]));
            FakeWorld::set(nodes[1], 0, reinterpret_cast<uintptr_t>(window));
            FakeWorld::set(game.session, 0x78, reinterpret_cast<uintptr_t>(nodes[0]));
            FakeWorld::set(session, 0x58, uintptr_t{1});  // a server
            session[0x55] = 1;                               // single player
            AnvilGameCommand e{};
            e.size = sizeof(e);
            e.type = ANVIL_GAME_COMMAND_EVENT_OPTION;
            e.pending_event_id = 7;
            CHECK((commands->post(caller, &e, &out) == ANVIL_OK && out.posted == 1));
            CHECK((g_game_commands.calls == std::vector<std::string>{"option " + pointer_text(window) + " 0"}));
            CHECK((commands->post(caller, &e, &out) == ANVIL_OK && out.skipped == 1));  // the keep-alive flag is clear now
            window[0x124] = 1;
            e.option_index = 2;
            CHECK(commands->post(caller, &e, &out) == ANVIL_ERROR_WRONG_PHASE);
            e.option_index = 1;
            CHECK(commands->post(caller, &e, &out) == ANVIL_ERROR_INVALID_ARGUMENT);
            e.option_index = 0;
            e.pending_event_id = 8;
            CHECK(commands->post(caller, &e, &out) == ANVIL_ERROR_NOT_FOUND);
            e.pending_event_id = 7;
            // Neither a dummy session nor posting allowed: refused, the window untouched.
            session[0x55] = 0;
            session[0x80D] = 0;
            CHECK((commands->post(caller, &e, &out) == ANVIL_OK && out.refused == 1 && window[0x124] == 1));
            session[0x80D] = 1;
            CHECK((commands->post(caller, &e, &out) == ANVIL_OK && out.posted == 1));
            CHECK(g_game_commands.calls.size() == 2);
            FakeWorld::set(game.session, 0x78, uintptr_t{0});
        };
        frame(game.app, 1);
        CHECK(ran);
        g_in_frame_handler = nullptr;
        for (void* p : g_game_commands.posted) std::free(p);
        g_game_commands.posted.clear();
        FakeWorld::set(game.root, 0x1E60, game_tag("TUR", 1));
    });

    co_yield "anvil-game: the world and the commands are closed while a session ends, also by a save loaded in the game";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        const auto* commands = static_cast<const AnvilGameCommandsService*>(
            bus.get_service(ANVIL_GAME_COMMANDS_SERVICE, ANVIL_GAME_COMMANDS_SERVICE_VERSION));
        CHECK((world != nullptr && commands != nullptr && g_command_caller != nullptr));
        if (world == nullptr || commands == nullptr || g_command_caller == nullptr) return;
        FakeWorld::set(game.root, 0x1E60, game_tag("RUS", 0));
        game.set_session(game.session);
        frame(game.app, 1);
        CHECK(service->session(nullptr) == 1);
        static AnvilGameUnitRef army = {FakeWorld::kArmyId, {"RUS"}, ANVIL_GAME_UNIT_ARMY};
        static AnvilGameCommand stop{};
        stop.size = sizeof(stop);
        stop.type = ANVIL_GAME_COMMAND_DRILL;
        stop.count = 1;
        stop.units = &army;
        // What a SESSION handler gets from the world and the commands: "ended player 5 limit 0 post 5 in 0".
        std::vector<std::string> answers;
        g_game_commands.calls.clear();
        g_in_session_handler = [&](const AnvilGameSession& s) {
            AnvilGameTag tag{};
            AnvilGameCommandResult out{};
            out.size = sizeof(out);
            const AnvilResult player = world->player(&tag);
            const int32_t limit = world->province_limit();
            const AnvilResult posted = commands->post(g_command_caller, &stop, &out);
            answers.push_back(std::string(s.change == ANVIL_GAME_SESSION_STARTED ? "started" : "ended") + " player " +
                              std::to_string(player) + " limit " + std::to_string(limit) + " post " +
                              std::to_string(posted) + " in " + std::to_string(service->session(nullptr)));
        };
        const auto closed = [](const char* change) {
            return std::string(change) + " player " + std::to_string(ANVIL_ERROR_WRONG_PHASE) + " limit 0 post " +
                   std::to_string(ANVIL_ERROR_WRONG_PHASE) + " in 0";
        };
        const std::string open = "started player " + std::to_string(ANVIL_OK) + " limit 4 post " +
                                 std::to_string(ANVIL_OK) + " in 1";

        // An exit to the menu, then the save again: closed on ENDED, open on STARTED.
        game.set_session(nullptr);
        frame(game.app, 1);
        CHECK(((answers == std::vector<std::string>{closed("ended")}) && g_game_commands.calls.empty()));
        game.set_session(game.session);
        frame(game.app, 1);
        CHECK((answers == std::vector<std::string>{closed("ended"), open}));
        CHECK(g_game_commands.calls.size() == 3);  // STARTED's post reached the new session
        answers.clear();
        g_game_commands.calls.clear();

        // A save loaded from the game menu: ENDED and STARTED in one frame. ENDED gets the same
        // answers as after the exit, not the new save's world, and nothing is posted into it.
        const auto set_session = reinterpret_cast<void (*)(void*, void*)>(image.address(0x756A30));
        game.set_session(nullptr);
        for (int i = 0; i < 5; ++i) set_session(game.root, game.session);
        frame(game.app, 1);
        CHECK((answers == std::vector<std::string>{closed("ended"), open}));
        CHECK((g_game_commands.calls.size() == 3 && g_game_commands.calls[0] == "new 68"));  // STARTED's post only

        g_in_session_handler = nullptr;
        g_game_commands.calls.clear();
        for (void* p : g_game_commands.posted) std::free(p);
        g_game_commands.posted.clear();
        FakeWorld::set(game.root, 0x1E60, game_tag("TUR", 1));
    });

    co_yield "anvil-game: anvil-script's world window opens the simulation's reads inside the game's update";
    anvil_test::guarded([&] {
        static const AnvilGameWorldService* world = nullptr;
        static const AnvilGameCommandsService* commands = nullptr;
        static const AnvilGameCameraService* camera = nullptr;
        world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        commands = static_cast<const AnvilGameCommandsService*>(
            bus.get_service(ANVIL_GAME_COMMANDS_SERVICE, ANVIL_GAME_COMMANDS_SERVICE_VERSION));
        camera = static_cast<const AnvilGameCameraService*>(
            bus.get_service(ANVIL_GAME_CAMERA_SERVICE, ANVIL_GAME_CAMERA_SERVICE_VERSION));
        const auto* windows = static_cast<const AnvilGameWorldWindowService*>(
            bus.get_service(ANVIL_GAME_WORLD_WINDOW_SERVICE, ANVIL_GAME_WORLD_WINDOW_SERVICE_VERSION));
        CHECK((world != nullptr && commands != nullptr && camera != nullptr && g_command_caller != nullptr &&
              windows != nullptr && windows->size == sizeof(AnvilGameWorldWindowService)));
        // Version 2, which a plugin asks for to read here, is the same table.
        CHECK(bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION_2) == world);
        // Its later province flags (ADR 0024).
        if (world != nullptr) {
            CHECK((ANVIL_GAME_WORLD_SUPPORTS(world, ANVIL_GAME_WORLD_CAN_PROVINCE_HRE) &&
                  ANVIL_GAME_WORLD_SUPPORTS(world, ANVIL_GAME_WORLD_CAN_PROVINCE_CITY) &&
                  ANVIL_GAME_WORLD_SUPPORTS(world, ANVIL_GAME_WORLD_CAN_PROVINCE_COASTAL) &&
                  ANVIL_GAME_WORLD_SUPPORTS(world, ANVIL_GAME_WORLD_CAN_PROVINCE_STATE) &&
                  !ANVIL_GAME_WORLD_SUPPORTS(world, 0) && !ANVIL_GAME_WORLD_SUPPORTS(world, 5)));
        }
        if (world == nullptr || commands == nullptr || camera == nullptr || g_command_caller == nullptr ||
            windows == nullptr) {
            return;
        }

        // The window is anvil-script's alone.
        static const AnvilGameWorldWindow* window = nullptr;
        g_script_plugin = new AnvilPlugin;
        CHECK(windows->claim(nullptr, &window) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(windows->claim(g_script_plugin, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK((windows->claim(g_command_caller, &window) == ANVIL_ERROR_WRONG_KIND && window == nullptr));
        CHECK((windows->claim(g_script_plugin, &window) == ANVIL_OK && window != nullptr &&
              window->size == sizeof(AnvilGameWorldWindow)));
        if (window == nullptr) return;

        FakeWorld::set(game.root, 0x1E60, game_tag("RUS", 0));
        game.set_session(game.session);
        frame(game.app, 1);
        CHECK(service->session(nullptr) != 0);

        // What a callback sees from inside the game's update: "player limit / selection view at camera post".
        static AnvilGameUnitRef army = {FakeWorld::kArmyId, {"RUS"}, ANVIL_GAME_UNIT_ARMY};
        static AnvilGameCommand stop{};
        stop.size = sizeof(stop);
        stop.type = ANVIL_GAME_COMMAND_DRILL;
        stop.count = 1;
        stop.units = &army;
        static const auto look = []() -> std::string {
            AnvilGameTag tag{};
            AnvilGameUnitRef unit{};
            std::uint32_t count = 0;
            std::int32_t province = 0;
            AnvilGameCameraView view{};
            view.size = sizeof(view);
            AnvilGameCommandResult out{};
            out.size = sizeof(out);
            std::string seen = std::to_string(world->player(&tag)) + " " + std::to_string(world->province_limit()) + " /";
            for (const AnvilResult r :
                 {world->selected_units(&unit, 1, &count), world->province_view(&province),
                  world->selected_province(&province), world->province_at(0, 0, &province), world->unit_at(0, 0, &unit),
                  camera->view(&view), camera->pan(1, 0), commands->post(g_command_caller, &stop, &out)}) {
                seen += " " + std::to_string(r);
            }
            return seen;
        };
        const std::string phase = std::to_string(ANVIL_ERROR_WRONG_PHASE);
        std::string frame_only = " /";
        for (int i = 0; i < 8; ++i) frame_only += " " + phase;
        const std::string closed = phase + " 0" + frame_only;
        const std::string open = std::to_string(ANVIL_OK) + " 4" + frame_only;

        static std::vector<std::string> seen;
        static std::uint32_t entered = 0, nested = 0;
        seen.clear();
        g_game_commands.calls.clear();
        g_inside_frame = [] {
            seen.push_back(look());  // no window: as before
            entered = window->enter();
            seen.push_back(look());  // the simulation's reads answer; this client's view and the commands do not
            nested = window->enter();
            window->leave();
            seen.push_back(look());  // an inner window closed, the outer one still open
            window->leave();
            seen.push_back(look());
        };
        frame(game.app, 1);
        CHECK((entered == 1 && nested == 1));
        CHECK((seen == std::vector<std::string>{closed, open, open, closed}));
        CHECK(g_game_commands.calls.empty());  // nothing was posted from inside the update

        // Off the main thread nothing opens, and a leave there closes nothing.
        seen.clear();
        g_inside_frame = [] {
            entered = window->enter();
            std::thread([] {
                nested = window->enter();
                seen.push_back(look());
                window->leave();
            }).join();
            seen.push_back(look());
            window->leave();
        };
        frame(game.app, 1);
        CHECK((entered == 1 && nested == 0 && (seen == std::vector<std::string>{closed, open})));

        // A save that loads inside the update (the game puts a session into its root) keeps the
        // world closed in the window too, until the next frame reports the new session.
        seen.clear();
        g_inside_frame = [] {
            const auto set_session = reinterpret_cast<void (*)(void*, void*)>(g_set_session_address);
            set_session(g_window_root, g_window_session);
            window->enter();
            seen.push_back(look());
            window->leave();
        };
        g_set_session_address = reinterpret_cast<void*>(image.address(0x756A30));
        g_window_root = game.root;
        g_window_session = game.session;
        frame(game.app, 1);
        CHECK((seen == std::vector<std::string>{closed}));

        // The new session's first frame has run: open again. Outside a session: closed.
        seen.clear();
        g_inside_frame = [] {
            window->enter();
            seen.push_back(look());
            window->leave();
        };
        frame(game.app, 1);
        game.set_session(nullptr);
        frame(game.app, 1);  // the update of this frame still belongs to the session; its end closes it
        frame(game.app, 1);
        CHECK((seen == std::vector<std::string>{open, open, closed}));
        g_inside_frame = nullptr;

        // After a frame nothing changed: the whole world answers without a window.
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            AnvilGameTag tag{};
            std::int32_t province = 0;
            CHECK((world->player(&tag) == ANVIL_OK && world->selected_province(&province) != ANVIL_ERROR_WRONG_PHASE));
        };
        game.set_session(game.session);
        frame(game.app, 1);
        frame(game.app, 1);
        CHECK(ran);
        for (void* posted : g_game_commands.posted) std::free(posted);
        g_game_commands.posted.clear();
        g_game_commands.calls.clear();
        FakeWorld::set(game.root, 0x1E60, game_tag("TUR", 1));
    });

    co_yield "anvil-game.primitives: console_as runs a line for a gameplay plugin that is not suspended, and names it";
    anvil_test::guarded([&] {
        const auto* prim = static_cast<const AnvilGamePrimitivesService*>(
            bus.get_service(ANVIL_GAME_PRIMITIVES_SERVICE, ANVIL_GAME_PRIMITIVES_SERVICE_VERSION));
        CHECK((prim != nullptr && ANVIL_GAME_PRIMITIVES_HAS(prim, console_as)));
        if (prim == nullptr || !ANVIL_GAME_PRIMITIVES_HAS(prim, console_as) || g_command_caller == nullptr) return;
        constexpr uint32_t kManagerGlobal = 0x2357B58;  // the console's manager, as the primitives' case made it
        image.put_pointer(kManagerGlobal, reinterpret_cast<uintptr_t>(FakePrimitives::manager));
        const char* help[] = {"help"};
        char answer[64] = {};
        uint32_t length = 0;
        int32_t success = -1;
        AnvilPlugin stranger{};
        // Between frames, for a caller that may: the moment, as console answers it.
        CHECK(prim->console_as(g_command_caller, help, 1, answer, sizeof answer, &length, &success) ==
              ANVIL_ERROR_WRONG_PHASE);
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            FakePrimitives::line.clear();
            // No plugin, one anvil.control does not know, one with affects_gameplay = false
            // (anvil-script, as the fake anvil.control answers it) and a suspended one:
            // refused, and nothing reaches the game.
            CHECK(prim->console_as(nullptr, help, 1, answer, sizeof answer, &length, &success) == ANVIL_ERROR_UNSUPPORTED);
            CHECK(prim->console_as(&stranger, help, 1, answer, sizeof answer, &length, &success) ==
                  ANVIL_ERROR_UNSUPPORTED);
            CHECK(g_script_plugin != nullptr);
            CHECK(prim->console_as(g_script_plugin, help, 1, answer, sizeof answer, &length, &success) ==
                  ANVIL_ERROR_UNSUPPORTED);
            g_command_caller_suspended = 1;
            CHECK(prim->console_as(g_command_caller, help, 1, answer, sizeof answer, &length, &success) ==
                  ANVIL_ERROR_SUSPENDED);
            g_command_caller_suspended = 0;
            CHECK((FakePrimitives::line.empty() && success == -1));
            CHECK(prim->console_as(g_command_caller, help, 0, answer, sizeof answer, &length, &success) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            // The gameplay plugin: the line runs as console runs it.
            CHECK(prim->console_as(g_command_caller, help, 1, answer, sizeof answer, &length, &success) == ANVIL_OK);
            CHECK((success == 1 && std::string(answer) == "Commands: help, echo" && FakePrimitives::line == "help"));
            CHECK(prim->console_as(g_command_caller, help, 1, answer, sizeof answer, &length, &success) == ANVIL_OK);
            // The first console still runs a line without a caller.
            const char* echo[] = {"echo", "still", "here"};
            CHECK((prim->console(echo, 3, answer, sizeof answer, &length, &success) == ANVIL_OK &&
                   std::string(answer) == "still here"));
        };
        frame(game.app, 1);
        g_in_frame_handler = nullptr;
        CHECK(ran);
        // The first line of a command is an info line; the later ones are debug lines.
        CHECK(std::count(log.begin(), log.end(),
                         "anvil-game: console: 'help' running for gp (its later lines are debug lines)") == 1);
        CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
                  return l.starts_with("anvil-game: console: '") && !l.starts_with("anvil-game: console: 'help' running for gp");
              }) == 0);
        image.put_pointer(kManagerGlobal, 0);
    });

    co_yield "anvil-game: a benchmark start quits on the core's event, on the main thread";
    anvil_test::guarded([&] {
        CHECK(contains(log, "anvil-game: benchmark start: the game quits after ready once every participant is done"));
        g_pushed.clear();
        // From another thread, as the core publishes it.
        std::thread([&] { bus.publish(ANVIL_BENCHMARK_EVENT_QUIT, nullptr); }).join();
        CHECK(g_pushed.empty());  // only after the next frame of the main loop
        frame(game.app, 1);
        CHECK((g_pushed == std::vector<uint32_t>{0x100}));
        CHECK(std::any_of(log.begin(), log.end(), [](const std::string& l) {
            return l.starts_with("anvil-game: benchmark start: SDL_QUIT pushed (frame ") && l.ends_with(", result 1)");
        }));

        // Someone took over SDL's table: no quit.
        image.put_pointer(0x1FB02C0, image.address(0x1761F20));
        bus.publish(ANVIL_BENCHMARK_EVENT_QUIT, nullptr);
        frame(game.app, 1);
        CHECK((g_pushed == std::vector<uint32_t>{0x100}));
        CHECK(contains(log, "anvil-game: benchmark start: SDL's SDL_PushEvent slot points elsewhere; not quitting"));
        image.put_pointer(0x1FB02C0, image.address(0x1746B90));
    });

    if (g_failures != 0) {
        for (const auto& l : log) std::printf("    log: %s\n", l.c_str());
    }
    co_return 0;
}
ANVIL_SEQUENCE(campaign_steps, campaign_sequence(),
    "anvil-game: the campaign's events after outer frames",
    "anvil-game.peace: the game's peace treaty, told after the outer frame before the wars",
    "anvil-game.commands: the unit panel's commands, posted to the session",
    "anvil-game: the world and the commands are closed while a session ends, also by a save loaded in the game",
    "anvil-game: anvil-script's world window opens the simulation's reads inside the game's update",
    "anvil-game.primitives: console_as runs a line for a gameplay plugin that is not suspended, and names it",
    "anvil-game: a benchmark start quits on the core's event, on the main thread");
TEST_CASE("anvil-game: the campaign's events after outer frames", "[anvil_game_plugin_tests]") { campaign_steps.step("anvil-game: the campaign's events after outer frames"); }
TEST_CASE("anvil-game.peace: the game's peace treaty, told after the outer frame before the wars", "[anvil_game_plugin_tests]") { campaign_steps.step("anvil-game.peace: the game's peace treaty, told after the outer frame before the wars"); }
TEST_CASE("anvil-game.commands: the unit panel's commands, posted to the session", "[anvil_game_plugin_tests]") { campaign_steps.step("anvil-game.commands: the unit panel's commands, posted to the session"); }
TEST_CASE("anvil-game: the world and the commands are closed while a session ends, also by a save loaded in the game", "[anvil_game_plugin_tests]") { campaign_steps.step("anvil-game: the world and the commands are closed while a session ends, also by a save loaded in the game"); }
TEST_CASE("anvil-game: anvil-script's world window opens the simulation's reads inside the game's update", "[anvil_game_plugin_tests]") { campaign_steps.step("anvil-game: anvil-script's world window opens the simulation's reads inside the game's update"); }
TEST_CASE("anvil-game.primitives: console_as runs a line for a gameplay plugin that is not suspended, and names it", "[anvil_game_plugin_tests]") { campaign_steps.step("anvil-game.primitives: console_as runs a line for a gameplay plugin that is not suspended, and names it"); }
TEST_CASE("anvil-game: a benchmark start quits on the core's event, on the main thread", "[anvil_game_plugin_tests]") { campaign_steps.step("anvil-game: a benchmark start quits on the core's event, on the main thread"); }

}  // namespace anvil_game_tests
