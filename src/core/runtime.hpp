#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace anvil {

class PluginSettings;

// From version.txt via CMake (ANVIL_VERSION on anvil_core).
constexpr const char* kAnvilVersion = ANVIL_VERSION;

// The version folder this start runs from (ADR 0026): what the loader
// passed in anvil_loader_info. Empty `version_dir`: the layout before ADR
// 0026, where the standard plugins and anvil-crash.exe are in anvil/ itself
// (the tests and `anvil load-test` start that way).
struct StartVersion {
    std::filesystem::path version_dir;  // <EU4>/anvil/versions/<v>
    std::string version;
    bool pending = false;               // one of the first starts of a new version
    bool rolled_back = false;           // the loader went back to this version at this start
    std::string rolled_back_from;
    std::string loader_log;             // the loader's lines, '\n'-separated
};

// Runs once on the game's main thread at the executable entry point, before
// the game's C runtime initializes. Never throws; on any problem Anvil logs it
// and leaves the game alone.
void startup(const std::filesystem::path& game_dir, const StartVersion& version = {});

// Runs once when the process exits: when the game calls ExitProcess (the
// core replaces that import of eu4.exe), or else from DllMain
// (DLL_PROCESS_DETACH, before the DLL's own static objects go). With
// profile = true it writes the call counters to anvil.log; an exit before
// game_ready without a crash is not counted for safe mode. It never waits for
// a lock (at DLL_PROCESS_DETACH other threads are gone and may have died
// holding one); it writes nothing instead.
void shutdown();

// The settings of a plugin that resolved (loaded, failed or not loaded yet),
// for in-game editors (design §11): PluginSettings::set saves a value and
// applies it. nullptr for any other id, or before start-up has resolved the
// plugins. The overlay reaches it through anvil.control (control.hpp).
PluginSettings* plugin_settings(std::string_view plugin_id);

}  // namespace anvil
