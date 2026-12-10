// anvil-game on the synthetic image: the plugin loads, frames, readiness, work,
// sessions, saves and loads, the main menu, restart, out of sync, the write
// folder, speed, keyboard, camera and primitives.
// The cases run in this order, after those of the files before this one in
// CMakeLists.txt (anvil_game_plugin_tests).
#include "anvil_game/loaded.hpp"

namespace anvil_game_tests {

anvil_test::Sequence core_sequence(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: anvil_game_tests <plugins folder>\n");
        co_return 2;
    }
    plugins_dir = std::filesystem::absolute(argv[1]);
    setup_loaded();

    co_yield "anvil-game: symbols verify and the plugin loads";
    anvil_test::guarded([&] {
        const auto dir = plugins_dir / ANVIL_GAME_ID;
        const auto parsed = load_manifest(dir);
        CHECK((parsed.manifest && parsed.manifest->phase == Phase::Early && !parsed.manifest->affects_gameplay));
        if (!parsed.manifest) return;
        // The map camera's constants, read at load: where camera_key_speed and
        // camera_frame_time_cap point on Steam, with the game's values.
        image.commit(0x1DC1000, PAGE_READWRITE);
        for (const auto& [rva, value] : {std::pair{0x1DC18DCu, 150.0f}, std::pair{0x1DC1604u, 1.0f},
                                         std::pair{0x1DC181Cu, 10.0f}, std::pair{0x1DC1764u, 2.5f},
                                         std::pair{0x1DC15A8u, 0.7f}}) {
            std::memcpy(image.base + rva, &value, sizeof(value));
        }
        // Its symbols verify as the start checks them; after it in load order,
        // a plugin that affects gameplay (one byte patch, below, as the policy
        // sees it) and one that tries to publish anvil-game's events. The
        // symbols are laid out in the image first, with the values that differ
        // between builds (no `is`) as they are on Steam.
        const std::filesystem::path laid_out = synthetic::synthetic_plugin(dir, image.base, FakeEu4::kSize, kBuild, kSteamValues);
        CHECK(!laid_out.empty());
        if (laid_out.empty()) return;
        CHECK(start.add(laid_out) != nullptr);
        std::string gp_toml = plugin_toml("gp");
        gp_toml.replace(gp_toml.find("affects_gameplay = false"), 24, "affects_gameplay = true");
        start.add(gp_toml);
        start.add(plugin_toml("other"));
        start.make();
        CHECK(start.plugin(ANVIL_GAME_ID).symbols().size() == 227);
        AnvilPlugin* p = start.load(ANVIL_GAME_ID);
        CHECK(p != nullptr);
        if (p == nullptr) return;
        CHECK(changes.count(p->owner) == 5);
        CHECK(changes.chain_at(image.address(0x14C25A0)) == std::vector<OwnerId>{p->owner});
        CHECK(changes.chain_at(image.address(0x756A30)) == std::vector<OwnerId>{p->owner});
        CHECK(changes.chain_at(image.address(0x5CBDE0)) == std::vector<OwnerId>{p->owner});
        CHECK(changes.chain_at(image.address(0x74B8A0)) == std::vector<OwnerId>{p->owner});
        CHECK(changes.chain_at(image.address(0x976730)) == std::vector<OwnerId>{p->owner});
        plugin = p;
        service = static_cast<const AnvilGameService*>(bus.get_service(ANVIL_GAME_SERVICE, ANVIL_GAME_SERVICE_VERSION));
        CHECK((service != nullptr && service->size == sizeof(AnvilGameService) && ANVIL_GAME_HAS(service, date) &&
              ANVIL_GAME_HAS(service, main_menu)));
        // This build has the symbols of every event (ADR 0024); numbers past the list are no.
        if (service != nullptr) {
            for (uint32_t e = ANVIL_GAME_CAN_EVENT_READY; e <= ANVIL_GAME_CAN_EVENT_IN_GAME_MENU; ++e) {
                CHECK(ANVIL_GAME_SUPPORTS(service, e));
            }
            CHECK((!ANVIL_GAME_SUPPORTS(service, 0) && !ANVIL_GAME_SUPPORTS(service, ANVIL_GAME_CAN_EVENT_IN_GAME_MENU + 1)));
            // A caller built before the rule sees a table without it.
            AnvilGameService older = *service;
            older.size = static_cast<uint32_t>(offsetof(AnvilGameService, supports));
            CHECK(!ANVIL_GAME_SUPPORTS(&older, ANVIL_GAME_CAN_EVENT_READY));
        }
        CHECK(contains(log, "anvil-game: frame hook staged; events anvil-game.ready, anvil-game.frame, "
                            "anvil-game.session, anvil-game.main_menu; service anvil-game.game v1"));
        CHECK(contains(log, "anvil-game: save and load hooks staged; events anvil-game.save, anvil-game.load"));
        CHECK(contains(log, "anvil-game: peace hook staged; event anvil-game.peace"));
        CHECK(contains(log, "anvil-game: service anvil-game.world v1 to v2; events anvil-game.day, anvil-game.month, "
                            "anvil-game.year, anvil-game.player, anvil-game.war, anvil-game.province_owner, "
                            "anvil-game.pending_event"));
        g_service = service;
    });

    if (plugin == nullptr || service == nullptr) {
        for (const auto& l : log) std::printf("    log: %s\n", l.c_str());
        co_return 1;
    }

    co_yield "anvil-game: frames before readiness, nested frames, other threads";
    anvil_test::guarded([&] {
        CHECK((service->ready() == 0 && service->main_thread_id() == 0 && service->frame_number() == 0));
        // A nested frame (outer = 0) runs the game's frame and nothing else.
        CHECK((frame(game.app, 0) == 0 && game.frame_counter() == 1 && heard.events.empty() &&
              service->main_thread_id() == 0));
        // The first outer frame names the main thread.
        frame(game.app, 1);
        CHECK((game.frame_counter() == 2 && service->main_thread_id() == GetCurrentThreadId()));
        CHECK((heard.events == std::vector<std::string>{"frame 2"} && service->frame_number() == 2 && service->ready() == 0));
        // An outer frame on another thread is passed on, unreported.
        std::thread([&] { frame(game.app, 1); }).join();
        CHECK((game.frame_counter() == 3 && heard.events.size() == 1));
    });

    co_yield "anvil-game: readiness once, from the game's ready flag";
    anvil_test::guarded([&] {
        *ready_flag = 1;
        frame(game.app, 1);
        frame(game.app, 1);
        CHECK((heard.events == std::vector<std::string>{"frame 2", "ready", "frame 4", "frame 5"}));
        CHECK((service->ready() == 1 && contains(log, "anvil-game: game ready (frame 4)")));
        CHECK(std::all_of(heard.threads.begin(), heard.threads.end(),
                          [](uint32_t t) { return t == GetCurrentThreadId(); }));
    });

    co_yield "anvil-game: work runs on the main thread after the next frame, before its event";
    anvil_test::guarded([&] {
        static std::vector<std::string>* events = &heard.events;
        static std::atomic<uint32_t> ran_on{0};
        heard.events.clear();
        std::thread([&] {
            CHECK(service->run_on_main_thread([](void* c) {
                ran_on = GetCurrentThreadId();
                events->push_back(std::string("work ") + static_cast<const char*>(c));
            }, const_cast<char*>("a")) == ANVIL_OK);
        }).join();
        CHECK(service->run_on_main_thread(nullptr, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(heard.events.empty());
        frame(game.app, 1);
        CHECK(((heard.events == std::vector<std::string>{"work a", "frame 6"}) && ran_on == GetCurrentThreadId()));
        // Quitting: no work, no events.
        service->run_on_main_thread([](void*) { events->push_back("late work"); }, nullptr);
        game.app[0x2F8] = 1;
        frame(game.app, 1);
        game.app[0x2F8] = 0;
        game.app[0x83] = 1;
        frame(game.app, 1);
        CHECK((heard.events.size() == 2 && game.frame_counter() == 8));
        game.app[0x83] = 0;
        frame(game.app, 1);
        CHECK((heard.events == std::vector<std::string>{"work a", "frame 6", "late work", "frame 9"}));
    });

    // A plugin that affects gameplay, with one byte patch, as the policy sees it.
    gp = start.handle("gp")->owner;

    {
        const uint8_t patch[1] = {0x90};
        const ChangeTarget target{image.address(0x205000), true, nullptr, nullptr, 0};
        CHECK(changes.patch_bytes(gp, target, patch, 1) == ChangeStatus::Ok);
    }

    co_yield "anvil-game: sessions from the game root; the policy suspends in ironman and multiplayer";
    anvil_test::guarded([&] {
        heard.events.clear();
        // No root yet, then a root with a menu session (another class).
        frame(game.app, 1);
        const uintptr_t root = reinterpret_cast<uintptr_t>(game.root);
        std::memcpy(image.base + 0x233FE78, &root, sizeof(root));
        game.set_date(43'800'000 + 365 * 24);
        alignas(16) static uint8_t menu_session[0x420] = {};
        game.set_session(menu_session);
        frame(game.app, 1);
        AnvilGameDate d{};
        CHECK((service->session(nullptr) == 0 && heard.events.size() == 2));
        CHECK((service->date(&d) == 0 && d.size == 0 && service->date(nullptr) == 0));  // the main menu

        // A game session: the class's vtable, a speed object, a date.
        const uintptr_t vtable = image.address(0x1CB8460);
        std::memcpy(game.session, &vtable, sizeof(vtable));
        const uintptr_t speed = reinterpret_cast<uintptr_t>(game.speed);
        std::memcpy(game.session + 0x418, &speed, sizeof(speed));
        game.set_session(game.session);
        frame(game.app, 1);
        CHECK(service->session(nullptr) == 0);  // the date is still unset: loading
        CHECK(service->date(&d) == 0);
        game.set_date(58'860'240);  // 17 March 1719
        frame(game.app, 1);
        AnvilGameSession s{};
        CHECK((service->session(&s) == 1 && s.number == 1 && s.ironman == 0 && s.multiplayer == 0));
        CHECK((service->date(&d) == 1 && d.size == sizeof(AnvilGameDate) && d.year == 1719 && d.month == 3 &&
              d.day == 17 && d.session == 1 && service->date(nullptr) == 1));
        CHECK((heard.events[3] == "session started 1 im=0 mp=0" && heard.events[4] == "frame 13"));
        CHECK((image.base[0x205000] == 0x90 && !changes.suspended(gp)));

        // The player loads an ironman save: the old session ends, the new one starts, gp goes.
        alignas(16) static uint8_t second[0x420] = {};
        std::memcpy(second, game.session, sizeof(second));
        game.set_session(second);
        game.root[0x24D0] = 1;
        heard.events.clear();
        frame(game.app, 1);
        CHECK((heard.events == std::vector<std::string>{"session ended 1 im=0 mp=0", "session started 2 im=1 mp=0",
                                                        "frame 14"}));
        CHECK((changes.suspended(gp) && image.base[0x205000] != 0x90 && policy.suspended(gp)));
        CHECK(contains(log, "anvil: game session started (ironman): 1 gameplay plugin(s) or module(s) suspended, "
                            "0 allowed by the player"));
        CHECK((service->date(&d) == 1 && d.year == 1719 && d.day == 17 && d.session == 2));

        // Multiplayer as well, by the session's own mode (vtable slot 0x318): a host whose player
        // left, or has not come yet, is in a multiplayer game too.
        g_multiplayer = true;
        g_other_player = false;
        heard.events.clear();
        frame(game.app, 1);
        CHECK((heard.events[1] == "session started 3 im=1 mp=1" && changes.suspended(gp)));
        g_other_player = true;

        // Back to the menu: the session ends and gp comes back.
        game.set_session(menu_session);
        heard.events.clear();
        frame(game.app, 1);
        CHECK((heard.events == std::vector<std::string>{"session ended 3 im=1 mp=1", "frame 16"}));
        CHECK((!changes.suspended(gp) && image.base[0x205000] == 0x90 && service->session(&s) == 0));
        CHECK(service->date(&d) == 0);
        CHECK(contains(log, "anvil-game: session 3 ended (ironman, multiplayer)"));
    });

    co_yield "anvil-game: a fault while reading the session changes nothing";
    anvil_test::guarded([&] {
        game.set_session(game.session);
        g_multiplayer = false;
        game.root[0x24D0] = 0;
        frame(game.app, 1);
        CHECK(service->session(nullptr) == 1);
        heard.events.clear();
        // A session pointer into reserved, uncommitted memory of the image.
        game.set_session(image.base + 0x10000);
        frame(game.app, 1);
        CHECK((service->session(nullptr) == 1 && (heard.events == std::vector<std::string>{"frame 18"})));
        AnvilGameDate d{};
        CHECK((service->date(&d) == 1 && d.day == 17 && d.session == 4));  // the last date read
        game.set_session(game.session);
    });

    co_yield "anvil-game: a save loaded from the game menu ends the session and starts the next";
    anvil_test::guarded([&] {
        const auto set_session = reinterpret_cast<void (*)(void*, void*)>(image.address(0x756A30));
        // As in the game: inside one frame of the main loop the root's session is
        // taken out, the save is read and the same session object is put back
        // through the setter, five times.
        const auto load_in_game = [&] {
            game.set_session(nullptr);
            for (int i = 0; i < 5; ++i) set_session(game.root, game.session);
        };
        const auto session_events = [&](uint64_t ended, int ironman_before, int ironman_after) {
            return std::vector<std::string>{
                "session ended " + std::to_string(ended) + " im=" + std::to_string(ironman_before) + " mp=0",
                "session started " + std::to_string(ended + 1) + " im=" + std::to_string(ironman_after) + " mp=0"};
        };
        AnvilGameSession s{};
        CHECK((service->session(&s) == 1 && s.ironman == 0 && !changes.suspended(gp)));

        // A save of the same mode: the session events come, nothing to suspend.
        heard.events.clear();
        load_in_game();
        frame(game.app, 1);
        CHECK((heard.events.size() == 3 && std::equal(heard.events.begin(), heard.events.begin() + 2,
                                                     session_events(s.number, 0, 0).begin())));
        CHECK((service->session(&s) == 1 && !changes.suspended(gp) && image.base[0x205000] == 0x90));
        heard.events.clear();
        frame(game.app, 1);
        CHECK(heard.events.size() == 1);  // the next frame: no session event

        // Days pass inside game updates; the date shows each after the next frame.
        AnvilGameDate d{};
        CHECK((service->date(&d) == 1 && d.session == s.number && d.day == 17));
        for (int day = 1; day <= 3; ++day) {
            game.set_date(58'860'240 + day * 24);
            frame(game.app, 1);
        }
        CHECK((service->date(&d) == 1 && d.year == 1719 && d.month == 3 && d.day == 20 && d.session == s.number));
        game.set_date(58'860'240 + 15 * 24);  // 1 April, before the next frame: still 20 March
        CHECK((service->date(&d) == 1 && d.month == 3 && d.day == 20));
        frame(game.app, 1);
        CHECK((service->date(&d) == 1 && d.month == 4 && d.day == 1));

        // An ironman save: gp is suspended.
        heard.events.clear();
        load_in_game();
        game.root[0x24D0] = 1;
        frame(game.app, 1);
        CHECK((heard.events.size() == 3 && std::equal(heard.events.begin(), heard.events.begin() + 2,
                                                     session_events(s.number, 0, 1).begin())));
        CHECK((service->session(&s) == 1 && changes.suspended(gp) && image.base[0x205000] != 0x90));

        // Another ironman save: gp stays suspended once both events are out.
        heard.events.clear();
        load_in_game();
        frame(game.app, 1);
        CHECK((heard.events.size() == 3 && std::equal(heard.events.begin(), heard.events.begin() + 2,
                                                     session_events(s.number, 1, 1).begin())));
        CHECK((service->session(&s) == 1 && changes.suspended(gp) && policy.suspended(gp) &&
              image.base[0x205000] != 0x90));

        // Back to a normal save: gp comes back.
        heard.events.clear();
        load_in_game();
        game.root[0x24D0] = 0;
        frame(game.app, 1);
        CHECK((heard.events.size() == 3 && std::equal(heard.events.begin(), heard.events.begin() + 2,
                                                     session_events(s.number, 1, 0).begin())));
        CHECK((service->session(&s) == 1 && !changes.suspended(gp) && image.base[0x205000] == 0x90));
    });

    co_yield "anvil-game.save and .load: the game's own save and load, told after the outer frame";
    anvil_test::guarded([&] {
        const auto save = reinterpret_cast<int32_t (*)(const void*)>(image.address(0x5CBDE0));
        const auto load = reinterpret_cast<bool (*)(void*, void*)>(image.address(0x74B8A0));
        const auto set_session = reinterpret_cast<void (*)(void*, void*)>(image.address(0x756A30));
        // The game's save parameters: the name (an MSVC std::string), then a byte per flag:
        // ironman +0x20, cloud +0x21, compress +0x22, binary +0x23, backup +0x24, autosave +0x25.
        alignas(8) static uint8_t params[0x48];
        static std::string long_name;
        const auto put_name = [](uint8_t* at, const std::string& text) {
            AnvilGameString g{};
            g.length = text.size();
            if (text.size() < 16) {
                g.capacity = 15;
                std::memcpy(g.text.buffer, text.data(), text.size());
            } else {
                long_name = text;
                g.capacity = long_name.size();
                g.text.pointer = long_name.data();
            }
            std::memcpy(at, &g, sizeof g);
        };
        const auto flags = [](std::initializer_list<int> on) {
            std::memset(params + 0x20, 0, 6);
            for (const int at : on) params[0x20 + at] = 1;
        };
        AnvilGameSession s{};
        CHECK((service->session(&s) == 1 && ANVIL_GAME_SUPPORTS(service, ANVIL_GAME_CAN_EVENT_SAVE) &&
              ANVIL_GAME_SUPPORTS(service, ANVIL_GAME_CAN_EVENT_LOAD)));
        const DWORD main_thread = GetCurrentThreadId();

        // An autosave: the game's function runs at once; the event comes after the outer
        // frame, before the frame's own event, with the session's date.
        heard.events.clear();
        put_name(params, "autosave");
        flags({2, 5});  // compress, autosave
        g_fake_save_status = 0;
        const int saves = g_fake_saves;
        CHECK((save(params) == 0 && g_fake_saves == saves + 1 && heard.events.empty()));
        frame(game.app, 1);
        CHECK((heard.events.size() == 2 && heard.events[0] == "save 0 autosave flags=12 1719.4.1" &&
              heard.events[1].rfind("frame ", 0) == 0));
        heard.events.clear();
        frame(game.app, 1);
        CHECK(heard.events.size() == 1);  // told once

        // A long name with a Windows-1252 byte, an ironman cloud save the game could not
        // write (2: no space on the drive), and the game's answer goes back to its caller.
        heard.events.clear();
        put_name(params, "Moskovskoe tsarstvo \xE9 1720");
        flags({0, 1, 3});  // ironman, cloud, binary
        g_fake_save_status = 2;
        CHECK(save(params) == 2);
        // Two saves in one frame: two events, in order.
        put_name(params, "second");
        flags({});
        g_fake_save_status = 0;
        CHECK(save(params) == 0);
        frame(game.app, 1);
        CHECK((heard.events.size() == 3 && heard.events[0] == "save 2 Moskovskoe tsarstvo \xC3\xA9 1720 flags=19 1719.4.1" &&
              heard.events[1] == "save 0 second flags=0 1719.4.1"));

        // A name the hook cannot read (its pointer in the null page): the game still saves,
        // nobody is told.
        heard.events.clear();
        AnvilGameString bad{};
        bad.length = 20;
        bad.capacity = 31;
        bad.text.pointer = reinterpret_cast<char*>(uintptr_t{0x10});
        std::memcpy(params, &bad, sizeof bad);
        const int before = g_fake_saves;
        CHECK((save(params) == 0 && g_fake_saves == before + 1));
        frame(game.app, 1);
        CHECK(heard.events.size() == 1);

        // A save on another thread is told on the main thread.
        heard.events.clear();
        heard.threads.clear();
        put_name(params, "elsewhere");
        std::thread([&] { CHECK(save(params) == 0); }).join();
        frame(game.app, 1);
        CHECK((heard.events.size() == 2 && heard.events[0] == "save 0 elsewhere flags=0 1719.4.1" &&
              heard.threads[0] == main_thread));

        // A load, as the game loads from the menu: inside it the session is taken out and
        // put back five times; after the frame the load comes first, then the session's end
        // and start.
        alignas(8) static uint8_t file[0x38];
        alignas(8) static uint8_t loader[0x30];
        put_name(file + 0x18, "save games/mp_Russia1719_03_17.eu4");
        const uint8_t* file_at = file;
        std::memcpy(loader, &file_at, sizeof file_at);
        g_fake_load_body = [&] {
            game.set_session(nullptr);
            for (int i = 0; i < 5; ++i) set_session(game.root, game.session);
        };
        g_fake_load_answer = true;
        heard.events.clear();
        CHECK(load(game.root, loader));
        frame(game.app, 1);
        CHECK((heard.events.size() == 4 && heard.events[0] == "load 1 save games/mp_Russia1719_03_17.eu4" &&
              heard.events[1] == "session ended " + std::to_string(s.number) + " im=0 mp=0" &&
              heard.events[2] == "session started " + std::to_string(s.number + 1) + " im=0 mp=0"));

        // A load the game refuses: told, and no session event.
        g_fake_load_body = nullptr;
        g_fake_load_answer = false;
        heard.events.clear();
        CHECK(!load(game.root, loader));
        frame(game.app, 1);
        CHECK((heard.events.size() == 2 && heard.events[0] == "load 0 save games/mp_Russia1719_03_17.eu4"));

        // A loader without a file: the game's answer still goes back, nobody is told.
        alignas(8) static uint8_t empty_loader[0x30] = {};
        g_fake_load_answer = true;
        heard.events.clear();
        CHECK(load(game.root, empty_loader));
        frame(game.app, 1);
        CHECK(heard.events.size() == 1);

        // A load in work queued with run_on_main_thread runs after the frame's session
        // events: it is told in the next frame, before the session it began.
        g_fake_load_body = [&] {
            game.set_session(nullptr);
            for (int i = 0; i < 5; ++i) set_session(game.root, game.session);
        };
        static const auto load_in_work = load;
        static uint8_t* work_loader = loader;
        static uint8_t* work_root = game.root;
        CHECK(service->run_on_main_thread([](void*) { load_in_work(work_root, work_loader); }, nullptr) == ANVIL_OK);
        heard.events.clear();
        frame(game.app, 1);
        CHECK(heard.events.size() == 1);  // the work ran after the frame's events
        heard.events.clear();
        frame(game.app, 1);
        CHECK((heard.events.size() == 4 && heard.events[0] == "load 1 save games/mp_Russia1719_03_17.eu4" &&
              heard.events[1].rfind("session ended ", 0) == 0 && heard.events[2].rfind("session started ", 0) == 0));
        g_fake_load_body = nullptr;
    });

    co_yield "anvil-game: the main menu from the front end's state, not over a loading screen";
    anvil_test::guarded([&] {
        static const AnvilGameService* svc = service;
        static std::vector<int>* inside = new std::vector<int>;
        const uintptr_t vtable = image.address(0x1D5A8C8);
        std::memcpy(game.frontend, &vtable, sizeof(vtable));
        game.set_front_end_state(0);
        // Leaving the game for the menu: the session ends, the front end is the root's session.
        game.set_session(game.frontend);
        heard.events.clear();
        frame(game.app, 1);
        CHECK((heard.events.size() == 3 && heard.events[0].starts_with("session ended") && heard.events[1] == "main menu 1"));
        CHECK((service->main_menu() == 1 && contains(log, "anvil-game: main menu shown")));
        heard.events.clear();
        frame(game.app, 1);
        CHECK(heard.events.size() == 1);  // no change, no event

        // What is drawn inside an outer frame is the menu; inside a nested one (a save
        // loading, a game update) it is not, and afterwards it is again.
        g_inside_frame = [] { inside->push_back(svc->main_menu()); };
        frame(game.app, 1);
        frame(game.app, 0);
        g_inside_frame = nullptr;
        CHECK(((*inside == std::vector<int>{1, 0}) && service->main_menu() == 1));

        // The nation selection (state 3), and back.
        heard.events.clear();
        game.set_front_end_state(3);
        frame(game.app, 1);
        CHECK((heard.events.size() == 2 && heard.events[0] == "main menu 0" && service->main_menu() == 0));
        CHECK(contains(log, "anvil-game: main menu left (front end state 3)"));
        game.set_front_end_state(0);
        frame(game.app, 1);
        CHECK(service->main_menu() == 1);

        // A front end that cannot be read is not the menu.
        game.set_session(image.base + 0x10000);
        frame(game.app, 1);
        CHECK((service->main_menu() == 0 && contains(log, "anvil-game: main menu left (no front end)")));

        // A game: the front end is not read at all.
        game.set_session(game.frontend);
        frame(game.app, 1);
        CHECK(service->main_menu() == 1);
        heard.events.clear();
        game.set_session(game.session);
        frame(game.app, 1);
        CHECK((heard.events.size() == 3 && heard.events[0].starts_with("session started") && heard.events[1] == "main menu 0"));
        CHECK(service->main_menu() == 0);
    });

    co_yield "anvil-game: a multiplayer lobby from the application's session; the policy suspends in it (anvil#466)";
    anvil_test::guarded([&] {
        static std::vector<std::string> lobby;
        bus.subscribe(
            "listener", ANVIL_LOBBY_EVENT,
            [](const char*, const void* payload, void*) {
                const auto* l = static_cast<const AnvilLobby*>(payload);
                lobby.push_back(l->size == sizeof(AnvilLobby) && l->change == ANVIL_LOBBY_ENTERED ? "entered"
                                : l->size == sizeof(AnvilLobby) && l->change == ANVIL_LOBBY_LEFT  ? "left"
                                                                                                           : "bad");
            },
            nullptr);
        // The session the commands post to, and single player's dummy flag (Steam's offsets).
        alignas(16) static uint8_t app_session[0x880] = {};
        const auto set_app_session = [&](const void* p) { FakeWorld::set(game.app, 0x370, reinterpret_cast<uintptr_t>(p)); };
        app_session[0x55] = 1;
        set_app_session(app_session);

        // In a session, once: the idler's application (+0x330) is the frame's.
        FakeWorld::set(game.session, 0x330, reinterpret_cast<uintptr_t>(game.app));
        game.set_session(game.session);
        frame(game.app, 1);
        CHECK(contains(log, "anvil-game: the session's idler names the frame's application: the lobby read holds"));
        FakeWorld::set(game.session, 0x330, uintptr_t{0});
        // The front end with single player's dummy, then with no session: no lobby.
        game.set_session(game.frontend);
        frame(game.app, 1);
        set_app_session(nullptr);
        frame(game.app, 1);
        CHECK((lobby.empty() && !policy.lobby() && !changes.suspended(gp)));

        // Hosting or joining: a real session on the front end. gp goes before any session.
        app_session[0x55] = 0;
        set_app_session(app_session);
        heard.events.clear();
        frame(game.app, 1);
        CHECK(((lobby == std::vector<std::string>{"entered"}) && heard.events.size() == 1));  // no session event
        CHECK(contains(log, "anvil-game: multiplayer lobby entered (the application's session is not single player's)"));
        CHECK((policy.lobby() && !policy.session() && changes.suspended(gp) && image.base[0x205000] != 0x90));
        CHECK(contains(log, "anvil: multiplayer lobby entered: 1 gameplay plugin(s) or module(s) suspended, "
                            "0 allowed by the player"));
        CHECK((service->session(nullptr) == 0 && service->main_menu() == 1));  // the session's meaning is kept
        frame(game.app, 1);
        CHECK((lobby.size() == 1));
        // A root between sessions (the game loading) and an unreadable application session change nothing.
        game.set_session(nullptr);
        frame(game.app, 1);
        game.set_session(game.frontend);
        set_app_session(reinterpret_cast<const void*>(uintptr_t{0x10}));
        frame(game.app, 1);
        set_app_session(app_session);
        CHECK((lobby.size() == 1 && changes.suspended(gp)));

        // Start: a multiplayer session; gp stays out, and the dummy flag is not read in it.
        g_multiplayer = true;
        game.set_session(game.session);
        heard.events.clear();
        frame(game.app, 1);
        CHECK((heard.events[0].starts_with("session started") && heard.events[0].ends_with("mp=1")));
        CHECK((changes.suspended(gp) && lobby.size() == 1));
        app_session[0x55] = 1;
        frame(game.app, 1);
        CHECK((lobby.size() == 1));
        app_session[0x55] = 0;
        // Its end, back in the lobby: still out.
        game.set_session(game.frontend);
        frame(game.app, 1);
        CHECK((!policy.session() && policy.lobby() && changes.suspended(gp) && lobby.size() == 1));
        CHECK(contains(log, "anvil: game session ended, the multiplayer lobby is still entered: 1 gameplay plugin(s) or "
                            "module(s) suspended, 0 allowed by the player"));
        // The lobby left: gp back.
        app_session[0x55] = 1;
        frame(game.app, 1);
        CHECK((lobby == std::vector<std::string>{"entered", "left"}));
        CHECK((!policy.lobby() && !changes.suspended(gp) && image.base[0x205000] == 0x90));
        CHECK(contains(log, "anvil-game: multiplayer lobby left"));

        // As the test before left it: a single-player game.
        g_multiplayer = false;
        set_app_session(nullptr);
        game.set_session(game.session);
        frame(game.app, 1);
        CHECK((service->session(nullptr) == 1 && !changes.suspended(gp)));
    });

    co_yield "anvil-game: the in-game menu from its window, only in a session and not over a loading screen";
    anvil_test::guarded([&] {
        REQUIRE(ANVIL_GAME_HAS(service, in_game_menu));
        static const AnvilGameService* svc = service;
        static std::vector<int>* inside = new std::vector<int>;
        // The session's menu window (Steam +0x12F0) and its shown byte (+0xF5).
        alignas(16) static uint8_t window[0x100] = {};
        const uintptr_t at = reinterpret_cast<uintptr_t>(window);
        std::memcpy(game.session + 0x12F0, &at, sizeof(at));
        heard.events.clear();
        frame(game.app, 1);
        CHECK((service->in_game_menu() == 0 && heard.events.size() == 1));  // a closed menu: no event
        heard.events.clear();
        window[0xF5] = 1;
        frame(game.app, 1);
        CHECK((heard.events.size() == 2 && heard.events[0] == "in-game menu 1" && service->in_game_menu() == 1));
        heard.events.clear();
        frame(game.app, 1);
        CHECK(heard.events.size() == 1);  // no change, no event

        // A frame drawn inside a game update or a save load is not the menu.
        g_inside_frame = [] { inside->push_back(svc->in_game_menu()); };
        frame(game.app, 1);
        frame(game.app, 0);
        g_inside_frame = nullptr;
        CHECK(((*inside == std::vector<int>{1, 0}) && service->in_game_menu() == 1));

        // Closed (Close or Resume).
        heard.events.clear();
        window[0xF5] = 0;
        frame(game.app, 1);
        CHECK((heard.events.size() == 2 && heard.events[0] == "in-game menu 0" && service->in_game_menu() == 0));

        // No session: the menu window is not read, whatever it holds.
        window[0xF5] = 1;
        frame(game.app, 1);
        CHECK(service->in_game_menu() == 1);
        heard.events.clear();
        game.set_session(game.frontend);
        frame(game.app, 1);
        CHECK((service->in_game_menu() == 0 && heard.events.size() == 4 && heard.events[2] == "in-game menu 0"));
        game.set_session(game.session);
        window[0xF5] = 0;
        frame(game.app, 1);
        CHECK(service->in_game_menu() == 0);
        const uintptr_t none = 0;
        std::memcpy(game.session + 0x12F0, &none, sizeof(none));
    });

    co_yield "anvil-game: restart() writes the game's own flags after the next frame (ADR 0012)";
    anvil_test::guarded([&] {
        CHECK(ANVIL_GAME_HAS(service, restart));
        if (!ANVIL_GAME_HAS(service, restart)) return;
        constexpr uint32_t kClose = ANVIL_GAME_RESTART_CLOSE_CAMPAIGN;
        const auto flags = [&](uint8_t v) { return game.app[0x83] == v && game.app[0x84] == v; };
        // A single-player game, as the test before left it.
        game.set_session(game.session);
        frame(game.app, 1);
        AnvilGameSession s{};
        CHECK((service->session(&s) == 1 && !s.multiplayer));
        CHECK(service->restart(nullptr, 0) == ANVIL_ERROR_WRONG_PHASE);
        CHECK(service->restart(nullptr, 0x2) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(contains(log, "anvil-game: restart asked by an unknown caller: refused, a campaign runs, and closing it was not asked for"));
        frame(game.app, 1);
        CHECK((game.session[0x12E9] == 0 && flags(0)));

        // Multiplayer: refused, also with the flag.
        g_multiplayer = true;
        frame(game.app, 1);
        CHECK(service->restart(nullptr, kClose) == ANVIL_ERROR_WRONG_PHASE);
        g_multiplayer = false;
        frame(game.app, 1);

        // With the flag: the in-game loop's resign flag (+0x12E9) after the next frame, the application's flags untouched.
        AnvilGameSession closed{};
        CHECK(service->session(&closed) == 1);
        CHECK(service->restart(nullptr, kClose) == ANVIL_OK);
        CHECK(game.session[0x12E9] == 0);  // only queued
        frame(game.app, 1);
        CHECK((game.session[0x12E9] == 1 && flags(0)));
        CHECK(contains(log, "anvil-game: restart asked by an unknown caller: the game's Exit to Menu (session " +
                                std::to_string(closed.number) + ")"));

        // A plugin that turns Exit to Menu into a return: the main menu, then after
        // 30 frames of it the application's flags, and the main loop stops.
        game.session[0x12E9] = 0;
        const uintptr_t vtable = image.address(0x1D5A8C8);
        std::memcpy(game.frontend, &vtable, sizeof(vtable));
        game.set_front_end_state(0);
        game.set_session(game.frontend);
        for (uint32_t i = 0; i < anvil_game::kRestartMenuFrames; ++i) {
            CHECK(flags(0));
            frame(game.app, 1);
        }
        CHECK(flags(1));
        CHECK(contains(log, "anvil-game: restart asked by an unknown caller: application flags set (the main menu after the campaign); the game quits and starts again"));
        const uint64_t frames = game.frame_counter();
        const uint64_t published = service->frame_number();
        frame(game.app, 1);
        CHECK((game.frame_counter() == frames + 1 && service->frame_number() == published));  // quitting: nothing runs
        game.app[0x83] = game.app[0x84] = 0;

        // The nation selection: the flags in the next frame.
        game.set_front_end_state(3);
        frame(game.app, 1);
        CHECK(service->restart(nullptr, 0) == ANVIL_OK);
        frame(game.app, 1);
        CHECK((flags(1) && contains(log, "anvil-game: restart asked by an unknown caller: application flags set (no session); the game quits and starts again")));
        game.app[0x83] = game.app[0x84] = 0;
        game.set_front_end_state(0);
        frame(game.app, 1);
    });

    co_yield "anvil-game: out of sync from the handler and the game-speed object";
    anvil_test::guarded([&] {
        CHECK(ANVIL_GAME_HAS(service, out_of_sync));
        const auto oos_events = [&] {
            return std::count_if(heard.events.begin(), heard.events.end(), [](const std::string& e) { return e.starts_with("oos"); });
        };
        const uintptr_t root = reinterpret_cast<uintptr_t>(game.root);
        std::memcpy(image.base + 0x233FE78, &root, sizeof(root));
        game.set_session(game.session);
        game.set_date(58'860'240);
        frame(game.app, 1);
        AnvilGameSession s{};
        CHECK(service->session(&s) == 1);
        const std::string number = std::to_string(s.number);
        heard.events.clear();

        // The session has no handler yet, then one in sync.
        CHECK(service->out_of_sync() == 0);
        const uintptr_t handler = reinterpret_cast<uintptr_t>(game.oos_handler);
        std::memcpy(game.session + 0x4D8, &handler, sizeof(handler));
        frame(game.app, 1);
        CHECK((service->out_of_sync() == 0 && oos_events() == 0));

        game.oos_handler[8] = 1;
        frame(game.app, 1);
        CHECK(service->out_of_sync() == ANVIL_GAME_OOS_DETECTED);
        CHECK((contains(heard.events, "oos 0 to 1 in " + number) && oos_events() == 1));
        CHECK(contains(log, "anvil-game: out of sync: detected true, paused false (session " + number + ")"));
        frame(game.app, 1);
        CHECK(oos_events() == 1);

        game.speed[0x19] = 1;
        frame(game.app, 1);
        CHECK(service->out_of_sync() == (ANVIL_GAME_OOS_DETECTED | ANVIL_GAME_OOS_PAUSED));
        CHECK(contains(heard.events, "oos 1 to 3 in " + number));

        // The session ends with the flags up: the service says 0 and no event comes.
        heard.events.clear();
        alignas(16) static uint8_t other_session[0x4E0] = {};
        game.set_session(other_session);
        frame(game.app, 1);
        CHECK((service->out_of_sync() == 0 && service->session(nullptr) == 0 && oos_events() == 0));

        game.oos_handler[8] = 0;
        game.speed[0x19] = 0;
        std::memset(game.session + 0x4D8, 0, sizeof(handler));
        game.set_session(game.session);
        frame(game.app, 1);
        CHECK((service->session(nullptr) == 1 && service->out_of_sync() == 0));
    });

    co_yield "anvil-game: the game's write folder from PhysFS, once it is set";
    anvil_test::guarded([&] {
        CHECK(ANVIL_GAME_HAS(service, user_dir));
        if (!ANVIL_GAME_HAS(service, user_dir)) return;
        // PhysFS' call takes its state lock: a fault inside it goes on to the crash handler,
        // since a swallowed one would leave the lock held.
        g_write_dir_faults = true;
        CHECK(faults_through([](void* s) { (void)static_cast<const AnvilGameService*>(s)->user_dir(); },
                             const_cast<AnvilGameService*>(service)));
        g_write_dir_faults = false;
        // The string it answers is read under SEH: one that cannot be read costs the answer.
        g_write_dir = reinterpret_cast<const char*>(std::uintptr_t{0x10});
        CHECK(service->user_dir() == nullptr);
        g_write_dir = nullptr;
        CHECK(service->user_dir() == nullptr);
        g_write_dir = "";
        CHECK(service->user_dir() == nullptr);
        // A folder longer than MAX_PATH (-userdir with long paths on): given whole.
        static const std::string written =
            "C:/Users/Zo\xC3\xAB/Documents/Paradox Interactive/" + std::string(1200, 'd') + "/";
        static const std::string shorter =
            "C:/Users/Zo\xC3\xAB/Documents/Paradox Interactive/" + std::string(1100, 'd') + "/";
        // It grew between the measure and the copy: not given, asked again next time.
        g_write_dir = "D:/x/";
        g_write_dir_later = written.c_str();
        g_write_dir_switch = 1;
        CHECK(service->user_dir() == nullptr);
        CHECK((g_write_dir == written.c_str() && g_write_dir_switch == -1));
        // It got shorter: given at its copied length, not padded to the measured one (no NULs
        // after it, the trailing slash removed).
        g_write_dir_later = shorter.c_str();
        g_write_dir_switch = 1;
        const wchar_t* dir = service->user_dir();
        CHECK((g_write_dir == shorter.c_str() && g_write_dir_switch == -1));
        CHECK((dir != nullptr && std::wstring(dir) == L"C:\\Users\\Zo\u00EB\\Documents\\Paradox Interactive\\" + std::wstring(1100, L'd')));
        // Given once, it stays: the same string, whatever PhysFS says later.
        g_write_dir = "D:/other/";
        CHECK(service->user_dir() == dir);
        std::wstring from_thread;
        std::thread([&] { from_thread = service->user_dir(); }).join();
        CHECK(from_thread == dir);
        g_write_dir = nullptr;
        CHECK(service->user_dir() == dir);
    });

    co_yield "anvil-game: the write folder's path";
    anvil_test::guarded([&] {
        using anvil_game::user_dir_path;
        CHECK(user_dir_path("").empty());
        CHECK(user_dir_path("C:\\Games\\EU4\\\\") == L"C:\\Games\\EU4");
        CHECK(user_dir_path("C:/") == L"C:\\");
        CHECK(user_dir_path("\\\\server\\share/eu4") == L"\\\\server\\share\\eu4");
        CHECK(user_dir_path("C:/\xE6\x97\xA5\xE6\x9C\xAC") == L"C:\\\u65E5\u672C");
        // Not UTF-8: the ANSI code page, whatever it is, gives one character for the byte.
        CHECK(user_dir_path("C:/Zo\xEB").size() == 6);
    });

    co_yield "anvil-game: the speed from the root and the pause from the game-speed object";
    anvil_test::guarded([&] {
        CHECK((ANVIL_GAME_HAS(service, speed) && ANVIL_GAME_HAS(service, paused)));
        if (!ANVIL_GAME_HAS(service, paused)) return;
        const uintptr_t root = reinterpret_cast<uintptr_t>(game.root);
        std::memcpy(image.base + 0x233FE78, &root, sizeof(root));
        game.set_session(game.session);
        game.set_date(58'860'240);
        const auto set_speed = [&](int32_t value) { std::memcpy(game.root + 0x1E08, &value, sizeof(value)); };
        set_speed(1);
        frame(game.app, 1);
        int32_t speed = 0;
        uint32_t flags = 0xFF;
        CHECK((service->speed(&speed) == 1 && speed == 2 && service->speed(nullptr) == 1));
        CHECK((service->paused(&flags) == 0 && flags == 0 && service->paused(nullptr) == 0));

        // The player's pause keeps the speed.
        game.speed[0x48] = 1;
        frame(game.app, 1);
        CHECK((service->paused(&flags) == 1 && flags == ANVIL_GAME_PAUSE_PLAYER && service->paused(nullptr) == 1));
        CHECK((service->speed(&speed) == 1 && speed == 2));
        game.speed[0x48] = 0;

        // An entry in the game's pause list pauses a single-player game; multiplayer ignores the list.
        alignas(8) static uint8_t entry[8] = {};
        const uintptr_t begin = reinterpret_cast<uintptr_t>(entry), end = begin + sizeof(entry);
        std::memcpy(game.speed, &begin, sizeof(begin));
        std::memcpy(game.speed + 8, &end, sizeof(end));
        set_speed(4);
        frame(game.app, 1);
        CHECK((service->paused(&flags) == 1 && flags == ANVIL_GAME_PAUSE_GAME));
        CHECK((service->speed(&speed) == 1 && speed == 5));
        // Both pauses at once: one reason, the player's (the header's contract).
        game.speed[0x48] = 1;
        frame(game.app, 1);
        CHECK((service->paused(&flags) == 1 && flags == ANVIL_GAME_PAUSE_PLAYER));
        game.speed[0x48] = 0;
        frame(game.app, 1);
        CHECK((service->paused(&flags) == 1 && flags == ANVIL_GAME_PAUSE_GAME));
        g_multiplayer = true;
        frame(game.app, 1);
        CHECK((service->paused(&flags) == 0 && flags == 0 && service->speed(&speed) == 1 && speed == 5));
        g_multiplayer = false;
        std::memset(game.speed, 0, 16);

        // A value off the speed bar is no speed.
        set_speed(7);
        frame(game.app, 1);
        speed = -1;
        CHECK((service->speed(&speed) == 0 && speed == -1));

        // Without a session both answer 0, whatever the memory says.
        alignas(16) static uint8_t menu[0x420] = {};
        game.set_session(menu);
        set_speed(2);
        game.speed[0x48] = 1;
        frame(game.app, 1);
        flags = 0xFF;
        CHECK((service->speed(&speed) == 0 && speed == -1 && service->paused(&flags) == 0 && flags == 0));
        game.speed[0x48] = 0;
        set_speed(0);
        game.set_session(game.session);
        frame(game.app, 1);
    });

    co_yield "anvil-game: the GUI's keyboard from its text receiver and the shortcut editor";
    anvil_test::guarded([&] {
        CHECK(ANVIL_GAME_HAS(service, keyboard));
        if (!ANVIL_GAME_HAS(service, keyboard)) return;
        // The interface root's global, where gui_text_receiver points on Steam.
        constexpr uint32_t kGui = 0x23494F0;
        image.commit(kGui & ~0xFFFu, PAGE_READWRITE);
        uint32_t flags = 0xFF;
        image.put_pointer(kGui, 0);
        CHECK((service->keyboard(&flags) == 1 && flags == 0));
        alignas(16) static uint8_t gui[0x278] = {};
        image.put_pointer(kGui, reinterpret_cast<uintptr_t>(gui));
        CHECK((service->keyboard(&flags) == 1 && flags == 0 && service->keyboard(nullptr) == 1));
        const uintptr_t receiver = reinterpret_cast<uintptr_t>(gui + 0x100);
        std::memcpy(gui + 0x210, &receiver, sizeof(receiver));
        CHECK((service->keyboard(&flags) == 1 && flags == ANVIL_GAME_KEYBOARD_TEXT));
        // The shortcut editor on, but with no listener yet, takes nothing.
        gui[0x230] = 1;
        CHECK((service->keyboard(&flags) == 1 && flags == ANVIL_GAME_KEYBOARD_TEXT));
        const uint64_t listeners = 1;
        std::memcpy(gui + 0x248, &listeners, sizeof(listeners));
        CHECK((service->keyboard(&flags) == 1 && flags == (ANVIL_GAME_KEYBOARD_TEXT | ANVIL_GAME_KEYBOARD_SHORTCUT)));
        std::memset(gui + 0x210, 0, sizeof(receiver));
        gui[0x230] = 0;
        CHECK((service->keyboard(&flags) == 1 && flags == 0));
        // A pointer to nowhere is caught.
        image.put_pointer(kGui, 0x10);
        CHECK((service->keyboard(&flags) == 1 && flags == 0));
        image.put_pointer(kGui, 0);
    });

    co_yield "anvil-game.camera: the map camera, and a pan as the arrow keys make it";
    anvil_test::guarded([&] {
        const auto* cam = static_cast<const AnvilGameCameraService*>(
            bus.get_service(ANVIL_GAME_CAMERA_SERVICE, ANVIL_GAME_CAMERA_SERVICE_VERSION));
        CHECK((cam != nullptr && cam->size == sizeof(AnvilGameCameraService) && ANVIL_GAME_CAMERA_HAS(cam, view) &&
              ANVIL_GAME_CAMERA_HAS(cam, pan)));
        if (cam == nullptr) return;
        CHECK(contains(log, "anvil-game: service anvil-game.camera v1: arrows' speed scroll * 2.5 * clamp(height / 150, "
                            "1, 10), frame time at most 0.7"));
        // camera_pan's first bytes jump to a stand-in that records the call.
        using Pan = FakePan;
        uint8_t jump[12] = {0x48, 0xB8};  // mov rax, imm64; jmp rax
        const auto target = reinterpret_cast<uintptr_t>(&Pan::call);
        std::memcpy(jump + 2, &target, sizeof(target));
        jump[10] = 0xFF;
        jump[11] = 0xE0;
        std::memcpy(image.base + 0x109EF10, jump, sizeof(jump));
        FlushInstructionCache(GetCurrentProcess(), image.base + 0x109EF10, sizeof(jump));
        const auto put_float = [](uint8_t* at, float v) { std::memcpy(at, &v, sizeof(v)); };
        const auto close_to = [](float a, float b) { return std::fabs(a - b) < 1e-4f; };
        // The settings object's global, where camera_key_speed points on Steam; the scroll speed at +0xC8.
        constexpr uint32_t kSettings = 0x242BDE8;
        image.commit(kSettings & ~0xFFFu, PAGE_READWRITE);
        alignas(16) static uint8_t settings[0x100] = {};
        put_float(settings + 0xC8, 2.0f);
        image.put_pointer(kSettings, reinterpret_cast<uintptr_t>(settings));
        // The camera: its position +0x67C (its height +0x680), the point it looks at +0x688, the lock flag +0x758;
        // the idler holds it at +0x1200 and the frame time at +0x1658.
        alignas(16) static uint8_t camera[0x760] = {};
        for (int i = 0; i < 3; ++i) {
            put_float(camera + 0x67C + 4 * i, std::array{10.0f, 300.0f, 20.0f}[i]);
            put_float(camera + 0x688 + 4 * i, std::array{10.0f, 0.0f, 40.0f}[i]);
        }
        const auto set_camera = [&](uintptr_t c) { std::memcpy(game.session + 0x1200, &c, sizeof(c)); };
        set_camera(reinterpret_cast<uintptr_t>(camera));
        put_float(game.session + 0x1658, 0.016f);
        const uintptr_t root = reinterpret_cast<uintptr_t>(game.root);
        std::memcpy(image.base + 0x233FE78, &root, sizeof(root));
        game.set_session(game.session);
        game.set_date(58'860'240);
        frame(game.app, 1);
        CHECK(service->session(nullptr) == 1);

        // Off the moment: between frames, and arguments that are wrong anywhere.
        AnvilGameCameraView view{};
        view.size = sizeof(view);
        CHECK((cam->view(&view) == ANVIL_ERROR_WRONG_PHASE && cam->pan(1, 0) == ANVIL_ERROR_WRONG_PHASE));
        CHECK(cam->view(nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
        AnvilGameCameraView tiny{};
        tiny.size = 8;
        CHECK(cam->view(&tiny) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK((cam->pan(std::nanf(""), 0) == ANVIL_ERROR_INVALID_ARGUMENT &&
              cam->pan(0, INFINITY) == ANVIL_ERROR_INVALID_ARGUMENT));
        CHECK(Pan::calls == 0);

        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            AnvilGameCameraView now{};
            now.size = sizeof(now);
            CHECK((cam->view(&now) == ANVIL_OK && now.size == sizeof(now) && now.flags == 0));
            CHECK((now.position[0] == 10.0f && now.position[1] == 300.0f && now.position[2] == 20.0f));
            CHECK((now.look_at[0] == 10.0f && now.look_at[1] == 0.0f && now.look_at[2] == 40.0f));
            // A struct of an older header gets what its size covers.
            AnvilGameCameraView old{};
            old.size = offsetof(AnvilGameCameraView, look_at);
            old.look_at[0] = -1;
            old.flags = 77;
            CHECK((cam->view(&old) == ANVIL_OK && old.size == offsetof(AnvilGameCameraView, look_at)));
            CHECK((old.position[1] == 300.0f && old.look_at[0] == -1 && old.flags == 77));
            // A struct of a newer header: its size comes back as what was written.
            struct Newer {
                AnvilGameCameraView known;
                uint32_t later;
            } newer{};
            newer.known.size = sizeof(newer);
            newer.later = 77;
            CHECK((cam->view(&newer.known) == ANVIL_OK && newer.known.size == sizeof(AnvilGameCameraView) &&
                  newer.known.position[1] == 300.0f && newer.later == 77));
            std::thread([&] { CHECK(cam->view(&now) == ANVIL_ERROR_WRONG_PHASE); }).join();
            std::thread([&] { CHECK(cam->pan(1, 0) == ANVIL_ERROR_WRONG_PHASE); }).join();

            // (0, 0) does nothing; the right arrow at height 300 is scroll 2 * 2.5 * 300 / 150.
            CHECK((cam->pan(0, 0) == ANVIL_OK && Pan::calls == 0));
            CHECK((cam->pan(1, 0) == ANVIL_OK && Pan::calls == 1));
            CHECK((Pan::camera == camera && Pan::keys && close_to(Pan::vector[0], 10) && Pan::vector[1] == 0 &&
                  close_to(Pan::time, 0.016f)));
            CHECK((cam->pan(0.5f, -0.5f) == ANVIL_OK && close_to(Pan::vector[0], 5) && close_to(Pan::vector[1], -5)));
            // A longer vector is shortened to length 1.
            CHECK((cam->pan(3, 4) == ANVIL_OK && close_to(Pan::vector[0], 6) && close_to(Pan::vector[1], 8)));
            CHECK((cam->pan(-1e30f, 0) == ANVIL_OK && close_to(Pan::vector[0], -10) && Pan::vector[1] == 0));
            // The height's factor stays within [1, 10].
            put_float(camera + 0x680, 30.0f);
            CHECK((cam->pan(0, 1) == ANVIL_OK && Pan::vector[0] == 0 && close_to(Pan::vector[1], 5)));
            put_float(camera + 0x680, 3000.0f);
            CHECK((cam->pan(0, 1) == ANVIL_OK && close_to(Pan::vector[1], 50)));
            put_float(camera + 0x680, 300.0f);
            // The frame time is capped as the game caps it.
            put_float(game.session + 0x1658, 2.0f);
            CHECK((cam->pan(1, 0) == ANVIL_OK && close_to(Pan::time, 0.7f)));
            put_float(game.session + 0x1658, 0.016f);
            CHECK(Pan::calls == 7);

            // A locked camera says so and does not pan.
            camera[0x758] = 1;
            CHECK((cam->view(&now) == ANVIL_OK && now.flags == ANVIL_GAME_CAMERA_LOCKED));
            CHECK((cam->pan(1, 0) == ANVIL_ERROR_WRONG_PHASE && Pan::calls == 7));
            camera[0x758] = 0;
            // No camera yet, a camera to nowhere, no settings.
            set_camera(0);
            CHECK((cam->view(&now) == ANVIL_ERROR_WRONG_PHASE && cam->pan(1, 0) == ANVIL_ERROR_WRONG_PHASE));
            set_camera(0x10);
            CHECK((cam->view(&now) == ANVIL_ERROR_INTERNAL && cam->pan(1, 0) == ANVIL_ERROR_INTERNAL));
            set_camera(reinterpret_cast<uintptr_t>(camera));
            image.put_pointer(kSettings, 0);
            CHECK(cam->pan(1, 0) == ANVIL_ERROR_INTERNAL);
            // The view needs no settings.
            CHECK((cam->view(&now) == ANVIL_OK && now.position[1] == 300.0f));
            image.put_pointer(kSettings, reinterpret_cast<uintptr_t>(settings));
            CHECK(Pan::calls == 7);
            // A fault in the game's pan goes on to the crash handler: the pan writes the
            // camera field by field, so a swallowed fault would leave it half moved.
            Pan::fault = true;
            CHECK(faults_through([](void* c) { (void)static_cast<const AnvilGameCameraService*>(c)->pan(1, 0); },
                                 const_cast<AnvilGameCameraService*>(cam)));
            Pan::fault = false;
            CHECK((Pan::calls == 7 && cam->pan(1, 0) == ANVIL_OK && Pan::calls == 8));
        };
        frame(game.app, 1);
        CHECK(ran);
        set_camera(0);
    });

    co_yield "anvil-game.primitives: the game's allocator, strings, root, live date and console";
    anvil_test::guarded([&] {
        const auto* prim = static_cast<const AnvilGamePrimitivesService*>(
            bus.get_service(ANVIL_GAME_PRIMITIVES_SERVICE, ANVIL_GAME_PRIMITIVES_SERVICE_VERSION));
        CHECK((prim != nullptr && prim->size == sizeof(AnvilGamePrimitivesService) &&
              ANVIL_GAME_PRIMITIVES_HAS(prim, console)));
        CHECK(contains(log, "anvil-game: service anvil-game.primitives v1"));
        CHECK(bus.get_service(ANVIL_GAME_PRIMITIVES_SERVICE, ANVIL_GAME_PRIMITIVES_SERVICE_VERSION + 1) == nullptr);
        if (prim == nullptr) return;
        // The four game functions are handed out as they are: their addresses in the image.
        CHECK(reinterpret_cast<uintptr_t>(prim->alloc) == image.address(0x1A332D4));
        CHECK(reinterpret_cast<uintptr_t>(prim->free) == image.address(0x17394F0));
        CHECK(reinterpret_cast<uintptr_t>(prim->string_assign) == image.address(0x95110));
        CHECK(reinterpret_cast<uintptr_t>(prim->string_free) == image.address(0x95660));
        const auto jump = [&](uint32_t rva, const void* target) {
            image.put(rva, {0x48, 0xB8});
            image.put_pointer(rva + 2, reinterpret_cast<uintptr_t>(target));
            image.put(rva + 10, {0xFF, 0xE0});
        };
        jump(0x1A332D4, reinterpret_cast<const void*>(&fake_operator_new));
        jump(0x17394F0, reinterpret_cast<const void*>(&fake_operator_delete));
        jump(0x95110, reinterpret_cast<const void*>(&fake_string_assign));
        jump(0x95660, reinterpret_cast<const void*>(&fake_string_clear));
        jump(0x1721320, reinterpret_cast<const void*>(&fake_console_dispatch));

        // Called straight, from any thread.
        void* block = prim->alloc(0x40);
        CHECK((block != nullptr && FakePrimitives::news == 1));
        prim->free(block);
        prim->free(nullptr);
        CHECK(FakePrimitives::deletes == 1);
        AnvilGameString text{};
        text.capacity = 15;
        CHECK((prim->string_assign(&text, "short", 5) == &text && text.length == 5 && text.capacity == 15 &&
              std::string(text.text.buffer) == "short"));
        const std::string long_text = "a text longer than the sixteen bytes of the buffer";
        prim->string_assign(&text, long_text.data(), long_text.size());
        CHECK((text.length == long_text.size() && text.capacity >= 16 && fake_text(text) == long_text));
        prim->string_free(&text);
        CHECK((text.length == 0 && text.capacity == 15 && FakePrimitives::clears == 1));

        // The root from its global, and the live date in it.
        uintptr_t root = 0;
        CHECK(prim->root(nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK((prim->root(&root) == ANVIL_OK && root == reinterpret_cast<uintptr_t>(game.root)));
        AnvilGameDate date{};
        int32_t hours = 0;
        game.set_date(58'860'240 + 48);  // two days past the last frame's date
        CHECK((prim->date_now(&date, &hours) == ANVIL_OK && hours == 58'860'240 + 48));
        AnvilGameSession session{};
        CHECK(service->session(&session) == 1);
        CHECK((date.year == 1719 && date.month == 3 && date.day == 19 && date.session == session.number));
        AnvilGameDate as_of_frame{};
        CHECK((service->date(&as_of_frame) == 1 && as_of_frame.day == 17));  // date() keeps the frame's
        CHECK(prim->date_now(nullptr, nullptr) == ANVIL_OK);
        game.set_date(43'800'000 + 365 * 24);  // the root's date with no game
        CHECK(prim->date_now(&date, &hours) == ANVIL_ERROR_WRONG_PHASE);
        game.set_date(58'860'240);
        std::thread([&] {
            uintptr_t r = 0;
            int32_t h = 0;
            CHECK((prim->root(&r) == ANVIL_OK && prim->date_now(nullptr, &h) == ANVIL_OK && h == 58'860'240));
        }).join();
        image.put_pointer(0x233FE78, 0);
        CHECK((prim->root(&root) == ANVIL_ERROR_WRONG_PHASE && prim->date_now(nullptr, &hours) == ANVIL_ERROR_WRONG_PHASE));
        image.put_pointer(0x233FE78, reinterpret_cast<uintptr_t>(game.root));

        // The console: wrong arguments anywhere, then only after an outer frame on the main thread.
        const char* help[] = {"help"};
        char answer[64] = {};
        uint32_t length = 0;
        int32_t success = -1;
        const char* none[] = {nullptr};
        const char* empty[] = {""};
        std::vector<const char*> many(ANVIL_GAME_CONSOLE_MAX_TOKENS + 1, "echo");
        CHECK(prim->console(nullptr, 1, answer, sizeof answer, &length, &success) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(prim->console(help, 0, answer, sizeof answer, &length, &success) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(prim->console(many.data(), static_cast<uint32_t>(many.size()), answer, sizeof answer, &length,
                            &success) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(prim->console(none, 1, answer, sizeof answer, &length, &success) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(prim->console(empty, 1, answer, sizeof answer, &length, &success) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(prim->console(help, 1, nullptr, 8, &length, &success) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(prim->console(help, 1, answer, sizeof answer, &length, &success) == ANVIL_ERROR_WRONG_PHASE);
        CHECK((FakePrimitives::line.empty() && success == -1));

        constexpr uint32_t kManagerGlobal = 0x2357B58;
        image.commit(kManagerGlobal & ~0xFFFu, PAGE_READWRITE);
        alignas(16) static uint8_t manager[0x80] = {};
        FakePrimitives::manager = manager;
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            // Before the game made its console.
            CHECK(prim->console(help, 1, answer, sizeof answer, &length, &success) == ANVIL_ERROR_WRONG_PHASE);
            image.put_pointer(kManagerGlobal, reinterpret_cast<uintptr_t>(manager));
            FakePrimitives::assigns = FakePrimitives::clears = 0;
            // The game's answer as UTF-8, without its colour codes.
            CHECK(prim->console(help, 1, answer, sizeof answer, &length, &success) == ANVIL_OK);
            CHECK((success == 1 && std::string(answer) == "Commands: help, echo" && length == 20));
            CHECK(FakePrimitives::line == "help");
            // A long token and a long answer: the game's strings hold them outside their buffer.
            const char* echo[] = {"echo", "a token longer than sixteen bytes", "and", "more"};
            CHECK(prim->console(echo, 4, answer, sizeof answer, &length, &success) == ANVIL_OK);
            CHECK((success == 1 && std::string(answer) == "a token longer than sixteen bytes and more"));
            CHECK(FakePrimitives::line == "echo a token longer than sixteen bytes and more");
            // Cut at the caller's buffer; the length is the whole answer's. NULLs are allowed.
            char small[8] = {};
            CHECK(prim->console(echo, 4, small, sizeof small, &length, nullptr) == ANVIL_OK);
            CHECK((std::string(small) == "a token" && length == 42));
            CHECK(prim->console(echo, 4, nullptr, 0, nullptr, nullptr) == ANVIL_OK);
            // A command the game does not know: its own verdict and answer.
            const char* unknown[] = {"no_such_command"};
            CHECK(prim->console(unknown, 1, answer, sizeof answer, &length, &success) == ANVIL_OK);
            CHECK((success == 0 && std::string(answer) == "Unknown command: no_such_command"));
            // Every string built for a line was cleared again: the tokens and the answers.
            CHECK(FakePrimitives::assigns == 1 + 4 + 4 + 4 + 1);
            CHECK(FakePrimitives::clears == FakePrimitives::assigns + 5);
            // A fault inside the command goes on to the crash handler, as in the player's
            // console: the command may have changed the game and allocated (design.md, Faults).
            FakePrimitives::fault = true;
            CHECK(faults_through(
                [](void* p) {
                    const char* line[] = {"help"};
                    (void)static_cast<const AnvilGamePrimitivesService*>(p)->console(line, 1, nullptr, 0, nullptr,
                                                                                     nullptr);
                },
                const_cast<AnvilGamePrimitivesService*>(prim)));
            FakePrimitives::fault = false;
            // An answer that is not a string: ANVIL_ERROR_INTERNAL, logged, and the answer left alone.
            FakePrimitives::bad_answer = true;
            const int clears_before = FakePrimitives::clears;
            CHECK(prim->console(help, 1, answer, sizeof answer, &length, &success) == ANVIL_ERROR_INTERNAL);
            CHECK(FakePrimitives::clears == clears_before + 1);  // the token only
            FakePrimitives::bad_answer = false;
            CHECK((prim->console(help, 1, answer, sizeof answer, &length, &success) == ANVIL_OK && success == 1));
            // Off the main thread, also during the frame.
            std::thread([&] {
                char a[8];
                CHECK(prim->console(help, 1, a, sizeof a, nullptr, nullptr) == ANVIL_ERROR_WRONG_PHASE);
            }).join();
        };
        frame(game.app, 1);
        CHECK(ran);
        CHECK(contains(log, "anvil-game: console: the game's answer to 'help' was not a string; it is left as it is"));
        // Between frames again.
        CHECK(prim->console(help, 1, answer, sizeof answer, &length, &success) == ANVIL_ERROR_WRONG_PHASE);
        image.put_pointer(kManagerGlobal, 0);
    });

    co_yield "anvil-game: only anvil-game publishes its events";
    anvil_test::guarded([&] {
        AnvilPlugin& other = *start.handle("other");
        AnvilGameSession forged{};
        forged.size = sizeof(forged);
        forged.change = ANVIL_GAME_SESSION_STARTED;
        forged.ironman = 1;
        CHECK(host.publish(&other, ANVIL_GAME_EVENT_SESSION, &forged) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(host.publish(&other, "other.event", nullptr) == ANVIL_OK);
        CHECK(!changes.suspended(gp));
        CHECK(contains(log, "other: publish anvil-game.session refused: plugins publish only events named other.<name>"));
    });
    co_return 0;
}
ANVIL_SEQUENCE(core_steps, core_sequence(anvil_test::argc(), anvil_test::argv()),
    "anvil-game: symbols verify and the plugin loads",
    "anvil-game: frames before readiness, nested frames, other threads",
    "anvil-game: readiness once, from the game's ready flag",
    "anvil-game: work runs on the main thread after the next frame, before its event",
    "anvil-game: sessions from the game root; the policy suspends in ironman and multiplayer",
    "anvil-game: a fault while reading the session changes nothing",
    "anvil-game: a save loaded from the game menu ends the session and starts the next",
    "anvil-game.save and .load: the game's own save and load, told after the outer frame",
    "anvil-game: the main menu from the front end's state, not over a loading screen",
    "anvil-game: a multiplayer lobby from the application's session; the policy suspends in it (anvil#466)",
    "anvil-game: the in-game menu from its window, only in a session and not over a loading screen",
    "anvil-game: restart() writes the game's own flags after the next frame (ADR 0012)",
    "anvil-game: out of sync from the handler and the game-speed object",
    "anvil-game: the game's write folder from PhysFS, once it is set",
    "anvil-game: the write folder's path",
    "anvil-game: the speed from the root and the pause from the game-speed object",
    "anvil-game: the GUI's keyboard from its text receiver and the shortcut editor",
    "anvil-game.camera: the map camera, and a pan as the arrow keys make it",
    "anvil-game.primitives: the game's allocator, strings, root, live date and console",
    "anvil-game: only anvil-game publishes its events");
TEST_CASE("anvil-game: symbols verify and the plugin loads", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: symbols verify and the plugin loads"); }
TEST_CASE("anvil-game: frames before readiness, nested frames, other threads", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: frames before readiness, nested frames, other threads"); }
TEST_CASE("anvil-game: readiness once, from the game's ready flag", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: readiness once, from the game's ready flag"); }
TEST_CASE("anvil-game: work runs on the main thread after the next frame, before its event", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: work runs on the main thread after the next frame, before its event"); }
TEST_CASE("anvil-game: sessions from the game root; the policy suspends in ironman and multiplayer", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: sessions from the game root; the policy suspends in ironman and multiplayer"); }
TEST_CASE("anvil-game: a fault while reading the session changes nothing", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: a fault while reading the session changes nothing"); }
TEST_CASE("anvil-game: a save loaded from the game menu ends the session and starts the next", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: a save loaded from the game menu ends the session and starts the next"); }
TEST_CASE("anvil-game.save and .load: the game's own save and load, told after the outer frame", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game.save and .load: the game's own save and load, told after the outer frame"); }
TEST_CASE("anvil-game: the main menu from the front end's state, not over a loading screen", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: the main menu from the front end's state, not over a loading screen"); }
TEST_CASE("anvil-game: a multiplayer lobby from the application's session; the policy suspends in it (anvil#466)", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: a multiplayer lobby from the application's session; the policy suspends in it (anvil#466)"); }
TEST_CASE("anvil-game: the in-game menu from its window, only in a session and not over a loading screen", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: the in-game menu from its window, only in a session and not over a loading screen"); }
TEST_CASE("anvil-game: restart() writes the game's own flags after the next frame (ADR 0012)", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: restart() writes the game's own flags after the next frame (ADR 0012)"); }
TEST_CASE("anvil-game: out of sync from the handler and the game-speed object", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: out of sync from the handler and the game-speed object"); }
TEST_CASE("anvil-game: the game's write folder from PhysFS, once it is set", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: the game's write folder from PhysFS, once it is set"); }
TEST_CASE("anvil-game: the write folder's path", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: the write folder's path"); }
TEST_CASE("anvil-game: the speed from the root and the pause from the game-speed object", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: the speed from the root and the pause from the game-speed object"); }
TEST_CASE("anvil-game: the GUI's keyboard from its text receiver and the shortcut editor", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: the GUI's keyboard from its text receiver and the shortcut editor"); }
TEST_CASE("anvil-game.camera: the map camera, and a pan as the arrow keys make it", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game.camera: the map camera, and a pan as the arrow keys make it"); }
TEST_CASE("anvil-game.primitives: the game's allocator, strings, root, live date and console", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game.primitives: the game's allocator, strings, root, live date and console"); }
TEST_CASE("anvil-game: only anvil-game publishes its events", "[anvil_game_plugin_tests]") { core_steps.step("anvil-game: only anvil-game publishes its events"); }

}  // namespace anvil_game_tests
