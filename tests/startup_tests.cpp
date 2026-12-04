// The loader's start-up with plugins in mods (design §14, #60), end to end:
// each case runs the real anvil::startup() in a child process of this test on
// a made-up game folder whose userdir.txt names a made-up user folder with
// dlc_load.json and mods, then reads anvil.log. The plugin is mod-probe
// (tests/plugins/mod-probe), which has no symbols and loads in any process.
// Nothing here needs, or touches, a real game or EU4's user folder.
// Usage: anvil_startup_tests <folder of the built mod-probe plugin>
#include "core/log.hpp"
#include "core/mod_plugins.hpp"
#include "core/plugin_hash.hpp"
#include "core/runtime.hpp"
#include "test_support.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace anvil;
namespace fs = std::filesystem;

void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string read(const fs::path& path) {
    // anvil.log stays open in the child while it runs.
    const HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    std::string text;
    char buffer[16384];
    DWORD n = 0;
    while (ReadFile(f, buffer, sizeof(buffer), &n, nullptr) && n > 0) text.append(buffer, n);
    CloseHandle(f);
    return text;
}

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

std::string generic(const fs::path& path) {
    const auto u8 = path.lexically_normal().generic_u8string();
    return std::string(u8.begin(), u8.end());
}

// The child: start-up as at the game's entry point, until the main phase has
// written its summary; then the exit the game makes: ExitProcess through this
// image's import, which start-up replaced as it does eu4.exe's.
int child(const fs::path& game_dir) {
    anvil::startup(game_dir);
    const fs::path log = game_dir / "anvil" / "anvil.log";
    const ULONGLONG deadline = GetTickCount64() + 30000;
    while (!contains(read(log), "[anvil] status: ") && GetTickCount64() < deadline) Sleep(5);
    // A copy of mod-probe published anvil-game.ready: wait until the benchmark start would quit.
    if (GetEnvironmentVariableW(L"ANVIL_PROBE_PUBLISH", nullptr, 0) > 0 &&
        GetEnvironmentVariableW(L"ANVIL_BENCHMARK", nullptr, 0) > 0) {
        while (!contains(read(log), " after ready; quitting") && GetTickCount64() < deadline) Sleep(5);
    }
    if (GetEnvironmentVariableW(L"ANVIL_PROBE_HOOK", nullptr, 0) > 0) {
        while (!contains(read(log), "probe target called") && GetTickCount64() < deadline) Sleep(5);
    }
    ExitProcess(contains(read(log), "[anvil] status: ") ? 0 : 1);
}

struct Game {
    fs::path root, dir, anvil, user;
    fs::path probe;  // the built plugin
    std::vector<std::string> enabled;

    explicit Game(const fs::path& built_probe) : probe(built_probe) {
        root = fs::temp_directory_path() / ("anvil_startup_tests_" + std::to_string(GetCurrentProcessId()));
        fs::remove_all(root);
        dir = root / "eu4";
        anvil = dir / "anvil";
        user = root / "user";
        write(anvil / "anvil.toml", "enabled = true\n");
        fs::create_directories(anvil / "plugins");
        write(dir / "userdir.txt", generic(user) + "\n");
        fs::create_directories(user / "mod");
    }
    ~Game() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    // A local mod with mod-probe in its anvil/mod-probe, enabled.
    fs::path mod(const std::string& name) {
        const fs::path folder = user / "mod" / name;
        fs::create_directories(folder / "anvil" / "mod-probe");
        fs::copy(probe, folder / "anvil" / "mod-probe", fs::copy_options::overwrite_existing | fs::copy_options::recursive);
        write(user / "mod" / (name + ".mod"), "name=\"" + name + "\"\npath=\"mod/" + name + "\"\n");
        enabled.push_back("mod/" + name + ".mod");
        std::string json = "{\"enabled_mods\":[";
        for (size_t i = 0; i < enabled.size(); ++i) json += (i ? ",\"" : "\"") + enabled[i] + "\"";
        write(user / "dlc_load.json", json + "],\"disabled_dlcs\":[]}");
        return folder / "anvil" / "mod-probe";
    }

    const ModPlugin* plugin(const ModDiscovery& d, const std::string& mod) const {
        for (const ModPlugin& p : d.plugins) {
            if (p.mod.name == mod) return &p;
        }
        return nullptr;
    }

    bool approve(const std::string& mod) const {
        const ModDiscovery d = discover_mod_plugins(anvil, user, {});
        const ModPlugin* p = plugin(d, mod);
        std::string error;
        if (p != nullptr && approve_mod_plugin(anvil, *p, p->hash, "", error)) return true;
        std::printf("  approve: %s\n", error.c_str());
        return false;
    }

    std::string approved_hash() const {
        const TrustFile trust = read_trust(anvil / "trust.toml");
        return trust.entries.empty() ? std::string() : trust.entries[0].hash;
    }

    // One start; the log it wrote.
    std::string start() const {
        fs::remove(anvil / "anvil.log");
        fs::remove(anvil / "anvil.prev.log");
        wchar_t self[MAX_PATH * 2] = {};
        GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)));
        std::wstring command = L"\"" + std::wstring(self) + L"\" --child \"" + dir.wstring() + L"\"";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return {};
        WaitForSingleObject(pi.hProcess, 60000);
        DWORD code = 1;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        const std::string log = read(anvil / "anvil.log");
        if (code != 0) std::printf("  the child failed (%lu); its log:\n%s\n", code, log.c_str());
        return log;
    }
};

const char* kRunning = "[mod-probe] mod probe is running";

}  // namespace

// The program as a helper process: its mode is on the command line.
int test_mode(int argc, char** argv) {
    if (argc >= 3 && std::string(argv[1]) == "--child") return child(fs::path(widen(argv[2])));
    return -1;
}
ANVIL_TEST_MODE(test_mode);

anvil_test::Sequence main_sequence(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: anvil_startup_tests <mod-probe plugin folder>\n");
        co_return 2;
    }
    SetEnvironmentVariableW(L"ANVIL_DISABLE", nullptr);  // the child inherits it; its start-up must load
    SetEnvironmentVariableW(L"ANVIL_BENCHMARK", nullptr);
    const fs::path probe = fs::path(widen(argv[1]));

    co_yield "start-up: a plugin in a mod waits for approval, then loads from its approved copy";
    anvil_test::guarded([&] {
        Game game(probe);
        const fs::path in_mod = game.mod("Probe Mod");
        std::string log = game.start();
        CHECK(contains(log, "mod-probe: skipped — from mod 'Probe Mod' (local mod): waiting for approval (hash "));
        CHECK((contains(log, "found 1 plugin(s) in 1 enabled mod(s) at ") && !contains(log, kRunning)));

        CHECK(game.approve("Probe Mod"));
        const fs::path copy = approved_copy(game.anvil, "mod-probe", game.approved_hash());
        log = game.start();
        CHECK((contains(log, "mod-probe from mod 'Probe Mod' (local mod): approved on ") &&
              contains(log, "; loads from " + narrow(copy.wstring()))));
        CHECK((contains(log, kRunning) && contains(log, "mod-probe 1.0.0: loaded (main, ")));

        // A missing copy of the approved hash is made again from the mod.
        fs::remove_all(copy);
        log = game.start();
        CHECK((contains(log, "mod-probe from mod 'Probe Mod' (local mod): made the approved copy") && contains(log, kRunning)));
        CHECK(hash_plugin_folder(copy).sha256 == game.approved_hash());

        // The approved copy changed while the mod still has the approved files: made again,
        // and it loads (T4, #543).
        write(copy / "extra.txt", "changed");
        log = game.start();
        CHECK((contains(log, "mod-probe from mod 'Probe Mod' (local mod): made the approved copy") && contains(log, kRunning)));
        CHECK((!fs::exists(copy / "extra.txt") && hash_plugin_folder(copy).sha256 == game.approved_hash()));

        // Steam (or the author) changes the mod: the approved copy keeps loading.
        write(in_mod / "README.txt", "new");
        log = game.start();
        CHECK(contains(log, "which is not approved; the approved 1.0.0 loads until then; loads from " +
                                narrow(copy.wstring())));
        CHECK(contains(log, kRunning));
        // Approving the new version: the old copy goes at the next start.
        CHECK(game.approve("Probe Mod"));
        const fs::path new_copy = approved_copy(game.anvil, "mod-probe", game.approved_hash());
        log = game.start();
        CHECK((contains(log, "; loads from " + narrow(new_copy.wstring())) && contains(log, kRunning)));
        CHECK((!fs::exists(copy) && fs::exists(new_copy)));

        // Disabling the mod stops the plugin; the approval stays.
        write(game.user / "dlc_load.json", "{\"enabled_mods\":[],\"disabled_dlcs\":[]}");
        log = game.start();
        CHECK((!contains(log, kRunning) && !game.approved_hash().empty() && fs::exists(new_copy)));
    });

    // Two mods with one id and no approval load neither: a start plan test
    // ("two mods with one id load neither until the player approves one").
    // Here what needs a process: the approved one loads, a local one wins.
    co_yield "start-up: of two mods with one id the approved one loads; a local plugin wins over both";
    anvil_test::guarded([&] {
        Game game(probe);
        game.mod("Mod A");
        game.mod("Mod B");
        CHECK(game.approve("Mod B"));
        std::string log = game.start();
        CHECK((contains(log, "mod-probe from mod 'Mod B' (local mod): approved on ") && contains(log, kRunning)));
        CHECK(contains(log, "mod-probe: skipped — from mod 'Mod A' (local mod): mod 'Mod B' has this plugin too"));

        fs::copy(probe, game.anvil / "plugins" / "mod-probe", fs::copy_options::recursive);
        log = game.start();
        CHECK(contains(log, "mod-probe: the local plugin in anvil/plugins wins over the same id in mod(s) 'Mod A', 'Mod B'"));
        CHECK((contains(log, kRunning) && !contains(log, "loads from")));
    });

    co_yield "start-up: the benchmark arm leaves the compared plugin out without touching anvil.toml";
    anvil_test::guarded([&] {
        Game game(probe);
        fs::copy(probe, game.anvil / "plugins" / "mod-probe", fs::copy_options::recursive);
        const std::string toml = read(game.anvil / "anvil.toml");

        SetEnvironmentVariableW(L"ANVIL_BENCHMARK", L"without:mod-probe");
        std::string log = game.start();
        CHECK(contains(log, "benchmark start: arm without:mod-probe"));
        CHECK(contains(log, "mod-probe: skipped — left out by the start-up benchmark (ANVIL_BENCHMARK=without:mod-probe)"));
        CHECK(!contains(log, kRunning));
        CHECK(read(game.anvil / "anvil.toml") == toml);

        SetEnvironmentVariableW(L"ANVIL_BENCHMARK", L"with:mod-probe");
        log = game.start();
        CHECK((contains(log, "benchmark start: arm with:mod-probe") && contains(log, kRunning)));

        // Another plugin's arm leaves this one alone.
        SetEnvironmentVariableW(L"ANVIL_BENCHMARK", L"without:bellows");
        log = game.start();
        CHECK((contains(log, "benchmark start: arm without:bellows") && contains(log, kRunning)));

        SetEnvironmentVariableW(L"ANVIL_BENCHMARK", L"off:mod-probe");
        log = game.start();
        CHECK(contains(log, "ANVIL_BENCHMARK=off:mod-probe ignored, so this is not a benchmark start: expected "));
        CHECK((contains(log, kRunning) && !contains(log, "benchmark start: arm")));

        SetEnvironmentVariableW(L"ANVIL_BENCHMARK", nullptr);
        log = game.start();
        CHECK((!contains(log, "ANVIL_BENCHMARK") && contains(log, kRunning)));
        CHECK(read(game.anvil / "anvil.toml") == toml);
    });

    co_yield "start-up: a start writes a player's file of an earlier version in format 2; a benchmark start does not (ADR 0023)";
    anvil_test::guarded([&] {
        Game game(probe);
        const fs::path local = game.anvil / "plugins" / "mod-probe";
        fs::copy(probe, local, fs::copy_options::recursive);
        write(local / "plugin.toml", read(local / "plugin.toml") +
                                         "settings = \"settings.toml\"\n\n[[modules]]\nid = \"flows\"\nname = \"Flows\"\n"
                                         "affects_gameplay = false\n");
        const std::string retired = "[setting.level]\ntype = \"int\"\ndefault = 1\nlabel = \"Level\"\n\n"
                                    "[retired.flows_mode]\nmodule = \"flows\"\noff = [\"off\"]\n";
        const std::string renamed = "[setting.level]\ntype = \"int\"\ndefault = 1\nlabel = \"Level\"\n\n"
                                    "[setting.flows_mode]\ntype = \"string\"\ndefault = \"on\"\nlabel = \"Mode\"\n";
        write(local / "settings.toml", retired);
        const fs::path player = game.anvil / "data" / "mod-probe" / "settings.toml";
        const fs::path last_start = game.anvil / "data" / "anvil" / "last-start.toml";
        const fs::path backup = game.anvil / "data" / "anvil" / "backup";
        const std::string head = "# Mod probe: your own choices. Anvil Manager and the overlay write this file.\nanvil-format = 2\n";
        const std::string off_by_player = "mod-probe.flows: module off at this start (the player's choice in data/mod-probe/settings.toml)";
        const auto backups = [&] {
            std::vector<fs::path> out;
            std::error_code ec;
            for (const auto& e : fs::directory_iterator(backup, ec)) out.push_back(e.path());
            std::sort(out.begin(), out.end());  // named after their time: oldest first
            return out;
        };
        write(player, "flows_mode = \"off\"\n");
        const std::string toml = read(game.anvil / "anvil.toml");

        // A benchmark start: the retired value is the module's switch at this start, read in memory, and no file changes.
        SetEnvironmentVariableW(L"ANVIL_BENCHMARK", L"with:mod-probe");
        std::string log = game.start();
        SetEnvironmentVariableW(L"ANVIL_BENCHMARK", nullptr);
        CHECK((contains(log, "[mod-probe] a benchmark start writes neither anvil.toml nor settings.toml") && contains(log, off_by_player)));
        CHECK((read(game.anvil / "anvil.toml") == toml && read(player) == "flows_mode = \"off\"\n" && backups().empty()));

        // A second folder with the same id loses, and the file is read by the rules of the folder that
        // loads: there flows_mode is a setting, so its value is the player's own, and the module stays on.
        const fs::path twin = game.anvil / "plugins" / "mod-probe-2";
        fs::copy(local, twin, fs::copy_options::recursive);
        write(local / "settings.toml", renamed);
        log = game.start();
        CHECK((contains(log, "skipped") && contains(log, kRunning) && !contains(log, "module off at this start")));
        CHECK(contains(log, "[mod-probe] settings.toml is now format 2: 1 own choice; backup in data/anvil/backup/20"));
        CHECK((read(game.anvil / "anvil.toml") == toml && read(player) == head + "flows_mode = \"off\"\n"));
        CHECK((backups().size() == 1 && read(backups()[0] / "mod-probe" / "settings.toml") == "flows_mode = \"off\"\n"));
        CHECK((contains(read(last_start), "[settings.\"mod-probe\"]\nflows_mode = \"off\"\nlevel = 1\n") &&
              contains(read(last_start), "[modules.\"mod-probe\"]\nflows = true\n")));

        // The first folder of the id fails another check (it asks for a newer Anvil) and the second one
        // loads: the first one's retired rules leave the loaded one's data alone.
        const std::string manifest = read(local / "plugin.toml");
        write(local / "plugin.toml", "anvil = \">=99.0.0\"\n" + manifest);
        write(local / "settings.toml", retired);
        write(twin / "settings.toml", renamed);
        log = game.start();
        CHECK((contains(log, "skipped") && contains(log, kRunning) && !contains(log, "module off at this start")));
        CHECK((!contains(log, "is now format 2") && read(player) == head + "flows_mode = \"off\"\n" && backups().size() == 1));
        write(local / "plugin.toml", manifest);

        // Alone again with its retired setting, and a file as 1.28 left it: the value is the module's own
        // switch, the entry of anvil.toml for that module no longer counts and leaves it, and the file is
        // format 2 from this start on. The start reads what the files held before it.
        fs::remove_all(twin);
        write(local / "settings.toml", retired);
        write(player, "# The player's values\nlevel = 2\nflows_mode = \"off\"\nfuture_knob = 3\n");
        write(game.anvil / "anvil.toml", toml + "# mine\nenabled_modules = [\"mod-probe.flows\", \"other.x\"]\n");
        Sleep(1100);  // a backup folder is named to the second: this start's must not be the earlier one's
        log = game.start();
        CHECK(contains(log, "[mod-probe] settings.toml is now format 2: 2 own choices; 1 entry left anvil.toml; backup in data/anvil/backup/20"));
        CHECK((contains(log, off_by_player) && contains(log, kRunning)));
        CHECK(contains(log, "data/mod-probe/settings.toml, line 4: 'future_knob' is not a setting of this plugin; ignored and kept in the file"));
        CHECK(read(player) == head + "level = 2\nfuture_knob = 3\nmodule-switch.flows = false\n");
        CHECK(read(game.anvil / "anvil.toml") == toml + "# mine\nenabled_modules = [\"other.x\"]\n");
        CHECK(backups().size() == 2);
        if (backups().size() == 2) {
            CHECK((read(backups()[1] / "mod-probe" / "settings.toml") == "# The player's values\nlevel = 2\nflows_mode = \"off\"\nfuture_knob = 3\n" &&
                  read(backups()[1] / "anvil.toml") == toml + "# mine\nenabled_modules = [\"mod-probe.flows\", \"other.x\"]\n"));
        }
        CHECK((contains(read(last_start), "[settings.\"mod-probe\"]\nlevel = 2\n") && contains(read(last_start), "[modules.\"mod-probe\"]\nflows = false\n")));
        // The next start reads the same choices and writes nothing.
        const std::string player_after = read(player);
        log = game.start();
        CHECK((!contains(log, "is now format 2") && contains(log, off_by_player) && read(player) == player_after && backups().size() == 2));
        CHECK(contains(read(last_start), "[modules.\"mod-probe\"]\nflows = false\n"));

        // A file of an earlier version that cannot be replaced (read-only): it is left as it is, with the
        // reason, and the start reads it in memory all the same. The next start that can write it does.
        write(game.anvil / "anvil.toml", toml);
        fs::remove(player);
        write(player, "level = 3\nflows_mode = \"off\"\n");
        SetFileAttributesW(player.c_str(), FILE_ATTRIBUTE_READONLY);
        log = game.start();
        CHECK((contains(log, "[mod-probe] cannot write settings.toml") && contains(log, "the next start tries again")));
        CHECK((contains(log, off_by_player) && contains(log, kRunning)));
        CHECK((read(game.anvil / "anvil.toml") == toml && read(player) == "level = 3\nflows_mode = \"off\"\n"));
        CHECK(!fs::exists(game.anvil / "data" / "anvil" / "retired-moved.toml"));
        CHECK((contains(read(last_start), "[settings.\"mod-probe\"]\nlevel = 3\n") && contains(read(last_start), "[modules.\"mod-probe\"]\nflows = false\n")));
        SetFileAttributesW(player.c_str(), FILE_ATTRIBUTE_NORMAL);
        log = game.start();
        CHECK((contains(log, "[mod-probe] settings.toml is now format 2: 2 own choices") && contains(log, off_by_player)));
        CHECK((read(game.anvil / "anvil.toml") == toml && read(player) == head + "level = 3\nmodule-switch.flows = false\n"));

        // A file that does not parse is never written over (anvil#694): the plugin's defaults apply, with a warning.
        write(player, "level = \n");
        log = game.start();
        CHECK((contains(log, "data/mod-probe/settings.toml") && !contains(log, "module off at this start") && contains(log, kRunning)));
        CHECK((read(player) == "level = \n" && contains(read(last_start), "[settings.\"mod-probe\"]\nlevel = 1\n")));
    });

    co_yield "start-up: a benchmark start writes its record at ready and when it quits";
    anvil_test::guarded([&] {
        Game game(probe);
        fs::copy(probe, game.anvil / "plugins" / "mod-probe", fs::copy_options::recursive);
        // A stand-in for anvil-game: a copy of mod-probe whose id owns
        // anvil-game.ready, loaded after mod-probe has joined.
        const fs::path stand_in = game.anvil / "plugins" / "anvil-game";
        fs::copy(probe, stand_in, fs::copy_options::recursive);
        std::string toml = read(stand_in / "plugin.toml");
        toml.replace(toml.find("id = \"mod-probe\""), 16, "id = \"anvil-game\"");
        write(stand_in / "plugin.toml", toml + "load_after = [\"mod-probe\"]\n");
        const fs::path record_file = game.anvil / "data" / "anvil" / "benchmark-start.json";
        SetEnvironmentVariableW(L"ANVIL_PROBE_BENCHMARK", L"1");
        SetEnvironmentVariableW(L"ANVIL_PROBE_PUBLISH", L"anvil-game.ready");

        // Not a benchmark start: the fields are taken and checked, no record.
        std::string log = game.start();
        CHECK(contains(log, "[mod-probe] benchmark fields set (inactive)"));
        CHECK((contains(log, "game ready at ") && !fs::exists(record_file)));
        CHECK(fs::exists(game.anvil / "data" / "anvil" / "last-start.txt"));

        SetEnvironmentVariableW(L"ANVIL_BENCHMARK", L"with:mod-probe");
        log = game.start();
        CHECK(contains(log, "[mod-probe] benchmark fields set (active)"));
        CHECK(contains(log, "benchmark: start record written at ready"));
        CHECK((contains(log, "benchmark: every participant is done ") && contains(log, " after ready; quitting")));
        std::string record = read(record_file);
        CHECK(contains(record, "{\"format\":1,\"write\":\"end\",\"anvil\":\""));
        CHECK(contains(record, "\"arm\":{\"with\":true,\"plugin\":\"mod-probe\"}"));
        CHECK((contains(record, "\"time_ms\":") && !contains(record, "\"ready_qpc\":null")));
        CHECK(contains(record, "{\"id\":\"anvil-game\",\"version\":\"1.0.0\",\"state\":\"loaded\",\"participant\":true"));
        CHECK(contains(record, "{\"id\":\"mod-probe\",\"version\":\"1.0.0\",\"state\":\"loaded\",\"participant\":true,"
                               "\"done\":true,\"learning\":null,\"open_cost\":{\"files\":42,\"ms\":2.25}"));
        CHECK(contains(record, "{\"name\":\"probe.mode\",\"kind\":\"enum\",\"unit\":null,\"label\":\"Mode \\\"quoted\\\"\","
                               "\"options\":[\"cold\",\"warm\"]}"));
        CHECK(contains(record, "\"fields\":{\"probe.files\":42,\"probe.time\":1.5,\"probe.mode\":\"warm\",\"probe.ok\":true,"
                               "\"unset\":null}"));
        CHECK(contains(record, "\"game_first_opens\":{\"files\":"));
        // The previous start left its history: this one is not the first since boot.
        CHECK(contains(record, "\"labels\":{\"first_start_since_boot\":false,\"definitions_changed\":"));
        CHECK(contains(record, "\"input_during_start\":"));

        // Without the plugin: it is disabled by the arm.
        SetEnvironmentVariableW(L"ANVIL_BENCHMARK", L"without:mod-probe");
        log = game.start();
        record = read(record_file);
        CHECK(contains(record, "\"arm\":{\"with\":false,\"plugin\":\"mod-probe\"}"));
        CHECK(contains(record, "{\"id\":\"mod-probe\",\"state\":\"disabled\",\"by\":\"arm\",\"participant\":false}"));

        // No ready: the old record is gone and no new one is written.
        SetEnvironmentVariableW(L"ANVIL_PROBE_PUBLISH", nullptr);
        log = game.start();
        CHECK((!fs::exists(record_file) && !contains(log, "start record written")));
        SetEnvironmentVariableW(L"ANVIL_PROBE_BENCHMARK", nullptr);
        SetEnvironmentVariableW(L"ANVIL_BENCHMARK", nullptr);
    });

    // The game quits through the C runtime's ExitProcess; in the lab a driver's
    // DLL_PROCESS_DETACH then ended the process before Anvil's (anvil#164), so
    // the exit work runs from the import replacement, before any DLL detaches.
    co_yield "start-up: the exit through ExitProcess writes the call counters and ends the start";
    anvil_test::guarded([&] {
        Game game(probe);
        fs::copy(probe, game.anvil / "plugins" / "mod-probe", fs::copy_options::recursive);
        write(game.anvil / "anvil.toml", "enabled = true\nprofile = true\n");
        SetEnvironmentVariableW(L"ANVIL_PROBE_HOOK", L"1");
        std::string log = game.start();
        SetEnvironmentVariableW(L"ANVIL_PROBE_HOOK", nullptr);
        CHECK(contains(log, "[mod-probe] probe target called 3 times"));
        CHECK(contains(log, "[anvil] call counters at exit (profile = true): 1 counted change(s)"));
        CHECK((contains(log, "[mod-probe] calls: function hook ") && contains(log, ": 3 calls")));
        // Closed before the game was ready, without a crash: a clean end in
        // the start journal, which the next start does not count.
        std::ifstream journal_file(game.anvil / "data" / "anvil" / "start-journal.txt");
        const std::string journal((std::istreambuf_iterator<char>(journal_file)), std::istreambuf_iterator<char>());
        CHECK(contains(journal, " end clean "));
        log = game.start();
        CHECK((contains(log, kRunning) && !contains(log, "previous start(s) failed")));
    });
    co_return 0;
}

ANVIL_SEQUENCE(main_steps, main_sequence(anvil_test::argc(), anvil_test::argv()),
    "start-up: a plugin in a mod waits for approval, then loads from its approved copy",
    "start-up: of two mods with one id the approved one loads; a local plugin wins over both",
    "start-up: the benchmark arm leaves the compared plugin out without touching anvil.toml",
    "start-up: a start writes a player's file of an earlier version in format 2; a benchmark start does not (ADR 0023)",
    "start-up: a benchmark start writes its record at ready and when it quits",
    "start-up: the exit through ExitProcess writes the call counters and ends the start");
TEST_CASE("start-up: a plugin in a mod waits for approval, then loads from its approved copy", "[startup_tests]") { main_steps.step("start-up: a plugin in a mod waits for approval, then loads from its approved copy"); }
TEST_CASE("start-up: of two mods with one id the approved one loads; a local plugin wins over both", "[startup_tests]") { main_steps.step("start-up: of two mods with one id the approved one loads; a local plugin wins over both"); }
TEST_CASE("start-up: the benchmark arm leaves the compared plugin out without touching anvil.toml", "[startup_tests]") { main_steps.step("start-up: the benchmark arm leaves the compared plugin out without touching anvil.toml"); }
TEST_CASE("start-up: a start writes a player's file of an earlier version in format 2; a benchmark start does not (ADR 0023)", "[startup_tests]") { main_steps.step("start-up: a start writes a player's file of an earlier version in format 2; a benchmark start does not (ADR 0023)"); }
TEST_CASE("start-up: a benchmark start writes its record at ready and when it quits", "[startup_tests]") { main_steps.step("start-up: a benchmark start writes its record at ready and when it quits"); }
TEST_CASE("start-up: the exit through ExitProcess writes the call counters and ends the start", "[startup_tests]") { main_steps.step("start-up: the exit through ExitProcess writes the call counters and ends the start"); }

