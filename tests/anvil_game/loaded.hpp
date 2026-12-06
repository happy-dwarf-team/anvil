// What main built before the plugin loads, as one copy for the program: the
// image, the host, the listeners. The cases on the loaded plugin share it.
#pragma once

#include "anvil_game/fake_commands.hpp"

namespace anvil_game_tests {

inline std::filesystem::path plugins_dir;  // the program's first argument
// As in the game, the image, the host and the policy outlive the plugin
// (the DLL's handles use them while it detaches).
inline FakeEu4& image = *new FakeEu4;
inline GameObjects& game = *new GameObjects;
inline TestStart& start = *new TestStart(image.address(0), FakeEu4::kSize, kBuild);
inline ChangeRegistry& changes = start.changes;
inline ServiceBus& bus = start.bus;
inline std::vector<std::string>& log = start.log;
inline const AnvilHost& host = start.host;
inline GameplayPolicy& policy = start.policy;
// A benchmark start, as the core registers it before any plugin loads.
inline Benchmark& bench = *new Benchmark(true, [](const AnvilPlugin& p, const std::string& m) {
    log.push_back(p.name + ": " + m);
});
inline Heard& heard = *new Heard;
inline std::vector<std::string>& campaign = *new std::vector<std::string>;
inline std::vector<std::string> pending_heard;
inline std::vector<std::string>& owners_heard = *new std::vector<std::string>;
inline volatile uint8_t* const ready_flag = image.base + 0x233FF4E;
inline const auto frame = reinterpret_cast<uintptr_t (*)(void*, uint8_t)>(image.address(0x14C25A0));
inline AnvilPlugin* plugin = nullptr;
inline const AnvilGameService* service = nullptr;
inline OwnerId gp{};

// Subscribes the listeners and registers the benchmark service, as main did
// before the plugin loaded.
inline void setup_loaded() {
    bus.register_service("anvil", ANVIL_BENCHMARK_SERVICE, ANVIL_BENCHMARK_SERVICE_VERSION, bench.service());
    for (const char* event : {ANVIL_GAME_EVENT_DAY, ANVIL_GAME_EVENT_MONTH, ANVIL_GAME_EVENT_YEAR, ANVIL_GAME_EVENT_PLAYER,
                              ANVIL_GAME_EVENT_WAR, ANVIL_GAME_EVENT_PEACE}) {
        bus.subscribe("listener", event, listen_campaign, &campaign);
    }
    bus.subscribe("listener", ANVIL_GAME_EVENT_FRAME, run_in_frame_handler, nullptr);
    bus.subscribe("listener", ANVIL_GAME_EVENT_SESSION, run_in_session_handler, nullptr);
    bus.subscribe("listener", ANVIL_GAME_EVENT_PENDING, listen_pending, &pending_heard);
    bus.subscribe("listener", ANVIL_GAME_EVENT_PROVINCE_OWNER, listen_owner, &owners_heard);
    for (const char* event : {ANVIL_GAME_EVENT_READY, ANVIL_GAME_EVENT_FRAME, ANVIL_GAME_EVENT_SESSION,
                              ANVIL_GAME_EVENT_MAIN_MENU, ANVIL_GAME_EVENT_OOS, ANVIL_GAME_EVENT_SAVE,
                              ANVIL_GAME_EVENT_LOAD, ANVIL_GAME_EVENT_IN_GAME_MENU}) {
        bus.subscribe("listener", event, listen, &heard);
    }
}

}  // namespace anvil_game_tests
