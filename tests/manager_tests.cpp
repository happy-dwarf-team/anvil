// Unit tests for the Manager's core (tools/manager, design §15, issue #59):
// zips, Steam's files, the install, repair and uninstall plans, plugin zips
// the release check and the plugin catalog, on made-up game folders in the
// temporary folder.
// Nothing here needs, or touches, a real game.
// Usage: anvil_manager_tests <path of version.dll>
#include "catalog.hpp"
#include "crash_summaries.hpp"
#include "elevated_step.hpp"
#include "core/game_build.hpp"
#include "core/versions.hpp"
#include "update/update.hpp"
#include "files.hpp"
#include "game.hpp"
#include "install.hpp"
#include "mods.hpp"
#include "core/trust.hpp"
#include "core/anvil_toml_edit.hpp"
#include "core/list_declined.hpp"
#include "core/withdrawn_kept.hpp"
#include "core/retired_move.hpp"
#include "plugin_zip.hpp"
#include "plugins_snapshot.hpp"
#include "net/release_check.hpp"
#include "start_menu.hpp"
#include "team_list.hpp"
#include "write_gate.hpp"
#include "core/log_line.hpp"
#include "core/trusted_list.hpp"
#include "test_image.hpp"
#include "test_support.hpp"
#include "i18n/translate.hpp"
#include "zip.hpp"

#include <windows.h>

#include <objbase.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

using namespace anvil;
using namespace anvil::manager;
using namespace anvil::net;
namespace fs = std::filesystem;

void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

std::string zip_refusal(const std::vector<std::pair<std::string, std::string>>& files) {
    std::string error;
    return ZipArchive::open(make_zip(files), error) ? std::string() : error;
}

std::optional<ZipArchive> zip_of(const std::vector<std::pair<std::string, std::string>>& files) {
    std::string error;
    auto zip = ZipArchive::open(make_zip(files), error);
    if (!zip) std::printf("  zip error: %s\n", error.c_str());
    return zip;
}

// A temporary folder removed at the end of a test.
struct TempDir {
    fs::path dir;
    explicit TempDir(const std::string& name) {
        dir = fs::temp_directory_path() / ("anvil_manager_tests_" + name + "_" + std::to_string(GetCurrentProcessId()));
        fs::remove_all(dir);
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

// A game folder with a synthetic eu4.exe (the build is unknown to Anvil).
fs::path make_game(const fs::path& dir) {
    const auto bytes = TestImage().file();
    write(dir / "eu4.exe", std::string(bytes.begin(), bytes.end()));
    return dir;
}

// The package's version folder and its standard plugins (ADR 0026), as
// package paths and below a game folder.
const std::string kVersionFolder = std::string("anvil/versions/") + ANVIL_VERSION;
const std::string kStd = kVersionFolder + "/plugins/";
fs::path std_plugins(const fs::path& game) { return game / "anvil" / "versions" / ANVIL_VERSION / "plugins"; }

// A package like the one the Manager carries, with the real version.dll.
std::optional<Package> make_package(const std::string& version_dll) {
    // The version folder's files, and the manifest.txt the release build would write for them.
    const std::vector<std::pair<std::string, std::string>> folder = {
        {"anvil_core.dll", "MZ core"},
        {"plugins/anvil-game/plugin.toml", plugin_toml("anvil-game")},
        {"plugins/anvil-game/anvil-game.dll", "MZ game"},
        {"plugins/anvil-overlay/plugin.toml", plugin_toml("anvil-overlay")},
        {"plugins/anvil-overlay/anvil-overlay.dll", "MZ overlay"},
        {"docs/LICENSE", "MIT"},
        {"docs/third-party/miniz-LICENSE.txt", "MIT"},
    };
    std::string error;
    std::string manifest;
    {
        const TempDir staging("manifest");
        for (const auto& [path, bytes] : folder) write(staging.dir / fs::path(path), bytes);
        const auto m = versions::manifest_of_folder(staging.dir, ANVIL_VERSION, error);
        if (!m) return std::nullopt;
        manifest = versions::format_manifest(*m);
    }
    std::vector<std::pair<std::string, std::string>> files = {
        {"version.dll", version_dll},
        {"anvil/anvil.toml", "enabled = true\ndisabled_plugins = []\n"},
        {"anvil/plugins/README.txt", "Put each plugin into its own folder here.\n"},
        {kVersionFolder + "/manifest.txt", manifest},
    };
    for (const auto& [path, bytes] : folder) files.push_back({kVersionFolder + "/" + path, bytes});
    auto zip = ZipArchive::open(make_zip(files), error);
    if (!zip) return std::nullopt;
    auto package = load_package(std::move(*zip), ANVIL_VERSION, error);
    if (!package) std::printf("  package error: %s\n", error.c_str());
    return package;
}

bool has_step(const Plan& plan, Step::Kind kind, const std::string& path) {
    return std::any_of(plan.steps.begin(), plan.steps.end(),
                       [&](const Step& s) { return s.kind == kind && s.path == path; });
}

// The synthetic PE with another Machine: 0x014C makes it a 32-bit x86 file.
std::string pe_with_machine(uint16_t machine) {
    auto bytes = TestImage().file();
    uint32_t pe = 0;
    std::memcpy(&pe, bytes.data() + 0x3C, 4);
    std::memcpy(bytes.data() + pe + 4, &machine, 2);
    return std::string(bytes.begin(), bytes.end());
}

// A game folder with EU4DLL as release 93 lays it out (lab#104).
void add_eu4dll(const fs::path& game) {
    write(game / "version.dll", read(game / "eu4.exe"));  // a PE without Anvil's resource
    write(game / "d3d9.dll", pe_with_machine(0x014C));
    write(game / ".dist.v1.json", "{}");
    write(game / "README.md", "EU4DLL");
    for (const char* file : {"plugin64.dll", "plugin.ini", "Plugin.dll", "dllautoupdater.exe", "autoupdate64.bat"}) {
        write(game / "plugins" / file, file);
    }
}

bool make_junction(const fs::path& link, const fs::path& target) {
    const std::wstring command = L"cmd /c mklink /J \"" + link.wstring() + L"\" \"" + target.wstring() + L"\" >nul";
    return _wsystem(command.c_str()) == 0;
}

}  // namespace

// The program as a helper process: its mode is on the command line.
int test_mode(int argc, char** argv) {
    // The "game" of the running-game test, and the crash helper process of the apply test.
    if (argc >= 2 && std::string(argv[1]) == "--sleep") {
        Sleep(argc >= 3 ? static_cast<DWORD>(std::atoi(argv[2])) : 30000);
        return 0;
    }
    // The runner tests' game; also started as eu4.exe by a Manager (no arguments, the arm in its environment).
    if ((argc >= 2 && std::string(argv[1]) == "--bench-game") || (argc == 1 && GetEnvironmentVariableW(L"ANVIL_BENCHMARK", nullptr, 0) != 0)) {
        return fake_benchmark_game();
    }
    return -1;
}
ANVIL_TEST_MODE(test_mode);

anvil_test::Sequence main_sequence(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: anvil_manager_tests <version.dll>\n");
        co_return 2;
    }
    const std::string version_dll = read(argv[1]);
    CHECK(!version_dll.empty());

    co_yield "zip: names that would leave the folder or alias another are refused";
    anvil_test::guarded([] {
        CHECK(zip_refusal({{"a/b.txt", "x"}, {"c.txt", "y"}}).empty());
        CHECK(contains(zip_refusal({{"../evil.dll", "x"}}), "'..' part"));
        CHECK(contains(zip_refusal({{"a/../../evil.dll", "x"}}), "'..' part"));
        CHECK(contains(unsafe_path_reason("/abs.dll"), "absolute path"));  // miniz will not even write it
        CHECK(contains(zip_refusal({{"\\abs.dll", "x"}}), "absolute path"));
        CHECK(contains(zip_refusal({{"C:/x.dll", "x"}}), "drive or stream"));
        CHECK(contains(zip_refusal({{"a.dll:stream", "x"}}), "drive or stream"));
        CHECK(contains(zip_refusal({{"a/./b", "x"}}), "'.' part"));
        CHECK(contains(zip_refusal({{"a//b", "x"}}), "empty folder name"));
        CHECK(contains(zip_refusal({{"a/b.", "x"}}), "ending in a dot or space"));
        CHECK(contains(zip_refusal({{"a /b", "x"}}), "ending in a dot or space"));
        CHECK(contains(zip_refusal({{"con.txt", "x"}}), "reserved device name"));
        CHECK(contains(zip_refusal({{"a/LPT1", "x"}}), "reserved device name"));
        CHECK(zip_refusal({{"a/com10.txt", "x"}, {"console.txt", "y"}}).empty());
        CHECK(contains(zip_refusal({{"a?.txt", "x"}}), "does not allow"));
        CHECK(contains(zip_refusal({{"A.txt", "x"}, {"a.txt", "y"}}), "differ only in case"));
        // NTFS folds case beyond ASCII: "Ä.txt" and "ä.txt" are one file, also as folders.
        CHECK(contains(zip_refusal({{"\xC3\x84.txt", "x"}, {"\xC3\xA4.txt", "y"}}), "differ only in case"));
        CHECK(contains(zip_refusal({{"\xC5\x81\xC3\x93" "D\xC5\xB9/a", "x"}, {"\xC5\x82\xC3\xB3" "d\xC5\xBA/a", "y"}}),
                       "differ only in case"));
        CHECK(contains(zip_refusal({{"\xC5\xBC", "x"}, {"\xC5\xBB/b", "y"}}), "both a file and a folder"));
        CHECK(zip_refusal({{"\xC3\xA4.txt", "x"}, {"a.txt", "y"}, {"\xC3\xA5.txt", "z"}}).empty());
        // COM0, LPT0 and the superscript forms are devices too.
        CHECK(contains(zip_refusal({{"com0.txt", "x"}}), "reserved device name"));
        CHECK(contains(zip_refusal({{"a/LPT0", "x"}}), "reserved device name"));
        CHECK(contains(zip_refusal({{"COM\xC2\xB9.log", "x"}}), "reserved device name"));
        CHECK(contains(zip_refusal({{"lpt\xC2\xB3", "x"}}), "reserved device name"));
        CHECK(contains(zip_refusal({{"a", "x"}, {"a/b", "y"}}), "both a file and a folder"));
        std::string error;
        CHECK((!ZipArchive::open(std::vector<uint8_t>{'P', 'K', 3, 4}, error) && contains(error, "not a zip archive")));
    });

    co_yield "zip: backslashes are separators, UTF-8 names and contents read back";
    anvil_test::guarded([] {
        const auto zip = zip_of({{"dir\\file.txt", "one"}, {"zaż\xC3\xB3\xC5\x82\xC4\x87.txt", std::string(100000, 'z')}});
        CHECK(zip.has_value());
        if (!zip) return;
        CHECK(zip->entries().size() == 2);
        const ZipEntry* file = zip->find("dir/file.txt");
        CHECK((file != nullptr && file->size == 3));
        std::string error;
        CHECK((file != nullptr && zip->read(*file, error) == std::optional<std::string>("one")));
        const ZipEntry* utf8 = zip->find("zaż\xC3\xB3\xC5\x82\xC4\x87.txt");
        CHECK((utf8 != nullptr && zip->read(*utf8, error)->size() == 100000));
    });

    co_yield "files: remove_tree removes a junction, never what it points to";
    anvil_test::guarded([] {
        const TempDir temp("tree");
        write(temp.dir / "outside" / "keep.txt", "keep");
        write(temp.dir / "tree" / "a" / "b.txt", "b");
        CHECK(make_junction(temp.dir / "tree" / "link", temp.dir / "outside"));
        std::vector<fs::path> files;
        list_files(temp.dir / "tree", files);
        CHECK(files.size() == 2);  // a/b.txt and the link itself
        CHECK(SetFileAttributesW((temp.dir / "tree" / "a" / "b.txt").c_str(), FILE_ATTRIBUTE_READONLY));
        CHECK(remove_tree(temp.dir / "tree") == 0);
        CHECK((!fs::exists(temp.dir / "tree") && read(temp.dir / "outside" / "keep.txt") == "keep"));
        CHECK(remove_tree(temp.dir / "missing") == 0);
    });

    co_yield "files: a held folder stays in place, and a link on the way to it is refused";
    anvil_test::guarded([] {
        const TempDir temp("pin");
        const fs::path root = temp.dir / "game";
        const fs::path folder = root / "anvil" / "data" / "hello";
        const fs::path outside = temp.dir / "outside";
        fs::create_directories(root);
        write(outside / "keep.txt", "keep");
        const auto moves = [&](const fs::path& from) {
            const fs::path to = temp.dir / "moved";
            if (!MoveFileExW(from.c_str(), to.c_str(), 0)) return false;
            return MoveFileExW(to.c_str(), from.c_str(), 0) != FALSE;
        };
        {
            FolderPin pin;
            CHECK(pin.hold(root, folder) == 0);  // created
            // Neither it nor a folder above it moves away or goes, so no link takes its place.
            if (under_wine()) {
                wine_skip("a folder with an open file in it cannot be renamed (Wine allows it)");
            } else {
                CHECK((!moves(folder) && !moves(root / "anvil" / "data") && !moves(root / "anvil")));
            }
            CHECK(!RemoveDirectoryW(folder.c_str()));
            // What the step does there still works, by another pin too.
            std::string error;
            CHECK((write_file_atomic(folder / "settings.toml", "x = 1\n", error) && read(folder / "settings.toml") == "x = 1\n"));
            // A file planted at the temporary name, the same file as one elsewhere: that one keeps its bytes.
            write(outside / "victim.txt", "victim");
            CHECK(CreateHardLinkW((folder / "settings.toml.anvil-new").c_str(), (outside / "victim.txt").c_str(), nullptr));
            CHECK((write_file_atomic(folder / "settings.toml", "x = 2\n", error) && read(folder / "settings.toml") == "x = 2\n"));
            CHECK(read(outside / "victim.txt") == "victim");
            FolderPin second;
            CHECK(second.hold(root, folder) == 0);
            pin = std::move(second);
            CHECK((DeleteFileW((folder / "settings.toml").c_str()) && !fs::is_empty(folder)));
        }
        CHECK((fs::is_empty(folder) && moves(folder)));  // nothing is left of them

        // A link on the way, as one that appeared after a check: refused, and no file is left behind it.
        CHECK(make_junction(root / "anvil" / "data" / "linked", outside));
        FolderPin pin;
        CHECK(pin.hold(root, root / "anvil" / "data" / "linked") == ERROR_STOPPED_ON_SYMLINK);
        CHECK(pin.hold(root, root / "anvil" / "data" / "linked" / "deeper") == ERROR_STOPPED_ON_SYMLINK);
        CHECK((!fs::exists(outside / ".pin0") && fs::is_empty(outside / "deeper")));
        // The game folder itself may be reached through one.
        CHECK(make_junction(temp.dir / "library", root));
        CHECK(pin.hold(temp.dir / "library", temp.dir / "library" / "anvil" / "data" / "hello") == 0);
        pin.release();
        RemoveDirectoryW((root / "anvil" / "data" / "linked").c_str());  // the junctions alone
        RemoveDirectoryW((temp.dir / "library").c_str());
        CHECK(read(outside / "keep.txt") == "keep");
    });

    co_yield "--game: a relative folder is made absolute against the current one (MU7)";
    anvil_test::guarded([] {
        CHECK(absolute_folder("eu4-copy").is_absolute());
        CHECK(absolute_folder("eu4-copy") == (fs::current_path() / "eu4-copy").lexically_normal());
        CHECK(absolute_folder("a/../eu4-copy") == (fs::current_path() / "eu4-copy").lexically_normal());
        CHECK(absolute_folder("C:/Games/EU4") == fs::path("C:/Games/EU4").lexically_normal());
        CHECK(absolute_folder("").empty());
    });

    co_yield "steam: libraryfolders.vdf in both formats, app manifests, game folders";
    anvil_test::guarded([] {
        const std::string current =
            "\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"C:\\\\Program Files (x86)\\\\Steam\"\n"
            "\t\t\"apps\"\n\t\t{\n\t\t\t\"228980\"\t\t\"1\"\n\t\t}\n\t}\n\t\"1\"\n\t{\n\t\t\"path\"\t\t\"D:\\\\Games\\\\Steam\"\n"
            "\t\t\"apps\"\n\t\t{\n\t\t\t\"236850\"\t\t\"123\"\n\t\t}\n\t}\n}\n";
        std::string error;
        const auto vdf = parse_vdf(current, error);
        CHECK(vdf.has_value());
        if (vdf) {
            const auto libraries = steam_libraries(*vdf);
            // The library that has the game comes first.
            CHECK((libraries.size() == 2 && libraries[0] == fs::path(L"D:\\Games\\Steam") &&
                  libraries[1] == fs::path(L"C:\\Program Files (x86)\\Steam")));
        }
        const auto old = parse_vdf("\"LibraryFolders\" { \"TimeNextStatsReport\" \"1\" \"1\" \"E:\\\\Lib\" } // old\n", error);
        CHECK((old.has_value() && steam_libraries(*old) == std::vector<fs::path>({fs::path(L"E:\\Lib")})));
        CHECK((!parse_vdf("\"a\" { \"b\" \"c\"", error) && contains(error, "not closed")));
        CHECK(!parse_vdf("\"a\" \"b\" }", error));
        CHECK(!parse_vdf("\"a\" \"unterminated", error));

        const TempDir temp("steam");
        const fs::path steam = temp.dir / "Steam";
        const fs::path library = temp.dir / "Library";
        std::string escaped = library.string();
        for (size_t at = escaped.find('\\'); at != std::string::npos; at = escaped.find('\\', at + 2)) escaped.insert(at, "\\");
        write(steam / "steamapps" / "libraryfolders.vdf",
              "\"libraryfolders\" { \"0\" { \"path\" \"" + escaped + "\" \"apps\" { \"236850\" \"1\" } } }");
        CHECK(find_steam_games(steam).empty());  // no eu4.exe yet
        write(library / "steamapps" / "appmanifest_236850.acf", "\"AppState\" { \"appid\" \"236850\" \"installdir\" \"EU4 Custom\" }");
        make_game(library / "steamapps" / "common" / "EU4 Custom");
        make_game(steam / "steamapps" / "common" / "Europa Universalis IV");  // the default name in Steam's own library
        const auto games = find_steam_games(steam);
        CHECK(games.size() == 2);
        if (games.size() == 2) {
            CHECK(same_file(games[0], library / "steamapps" / "common" / "EU4 Custom"));
            CHECK(same_file(games[1], steam / "steamapps" / "common" / "Europa Universalis IV"));
        }
        // Play starts Steam's own folder: a folder Steam does not list (a copy) is told so.
        CHECK(steam_starts_instead(games, steam / "steamapps" / "common" / "Europa Universalis IV").empty());
        CHECK(steam_starts_instead({}, temp.dir / "Copy").empty());  // no Steam: nothing to say
        make_game(temp.dir / "Copy");
        if (!games.empty()) CHECK(same_file(steam_starts_instead(games, temp.dir / "Copy"), games[0]));
        // Play's steam:// link (#494): Windows' way on Windows whatever the environment says, Linux's under Proton.
        for (const wchar_t* variable : {L"", L"winebrowser", L"xdg-open", L"shell", L"unknown"}) {
            for (const bool proton : {false, true}) {
                CHECK(steam_command(steam_route(false, proton, variable), L"C:\\windows\\system32").empty());
            }
        }
        CHECK(steam_route(true, true, L"") == SteamRoute::Winebrowser);
        CHECK(steam_route(true, true, L"unknown") == SteamRoute::Winebrowser);
        CHECK(steam_route(true, true, L"shell") == SteamRoute::Shell);
        CHECK(steam_route(true, false, L"") == SteamRoute::Shell);  // a Wine prefix with Windows' Steam in it
        CHECK(steam_route(true, false, L"WineBrowser") == SteamRoute::Winebrowser);
        CHECK(steam_route(true, false, L"XDG-Open") == SteamRoute::XdgOpen);
        CHECK(steam_command(SteamRoute::Winebrowser, L"C:\\windows\\system32") ==
              L"\"C:\\windows\\system32\\winebrowser.exe\" \"steam://rungameid/236850\"");
        CHECK(steam_command(SteamRoute::XdgOpen, L"C:\\windows\\system32") ==
              L"\"C:\\windows\\system32\\start.exe\" /unix /usr/bin/xdg-open \"steam://rungameid/236850\"");
        // An installdir that would leave steamapps/common is not followed.
        write(library / "steamapps" / "appmanifest_236850.acf", "\"AppState\" { \"installdir\" \"..\\\\..\" }");
        CHECK(find_steam_games(steam).size() == 1);
    });

    co_yield "game folder: eu4.exe hashed, its build looked up";
    anvil_test::guarded([] {
        const TempDir temp("folder");
        CHECK(inspect_game_folder(temp.dir / "missing").error == "the folder does not exist");
        CHECK(contains(inspect_game_folder(temp.dir).error, "no eu4.exe"));
        make_game(temp.dir);
        const GameFolder game = inspect_game_folder(temp.dir);
        CHECK((game.error.empty() && game.has_exe && game.exe_sha256 == sha256_file(temp.dir / "eu4.exe")));
        CHECK(game.build.empty());  // the synthetic image is no known build
        CHECK(!is_gog_folder(temp.dir));
        CHECK(gog_program(temp.dir) == temp.dir / "eu4.exe");
        write(temp.dir / "goggame-2057001589.info", "{}");
        write(temp.dir / "dowser.exe", "launcher");
        CHECK(is_gog_folder(temp.dir));
        CHECK(inspect_game_folder(temp.dir).gog);
        CHECK(gog_program(temp.dir) == temp.dir / "dowser.exe");
        CHECK(same_file(temp.dir / "eu4.exe", temp.dir / "." / "EU4.EXE"));
        CHECK(!same_file(temp.dir / "eu4.exe", temp.dir / "missing.exe"));
        CHECK(runs_from(temp.dir / "AnvilManager.exe", temp.dir));
    });

    co_yield "game running: an eu4.exe from this folder makes the Manager read-only";
    anvil_test::guarded([&] {
        const TempDir temp("running");
        const fs::path game = make_game(temp.dir / "game");
        const fs::path other = make_game(temp.dir / "other");
        CHECK(!game_running(game));
        wchar_t self[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        CHECK(CopyFileW(self, (game / "eu4.exe").c_str(), FALSE));
        std::wstring command = L"\"" + (game / "eu4.exe").wstring() + L"\" --sleep";
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION process{};
        CHECK(CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process));
        CHECK(game_running(game));
        CHECK(!game_running(other));
        // Seen from the other folder, the game runs elsewhere (issue #253); from its own, it started now.
        FILETIME created{}, exited{}, kernel{}, user{};
        CHECK(GetProcessTimes(process.hProcess, &created, &exited, &kernel, &user));
        const GameProcesses here = game_processes(game);
        CHECK((here.here && here.here_started == ((static_cast<uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime)));
        CHECK(std::none_of(here.elsewhere.begin(), here.elsewhere.end(), [&](const fs::path& f) { return same_file(f, game); }));
        const GameProcesses there = game_processes(other);
        CHECK((!there.here && there.here_started == 0));
        CHECK(std::any_of(there.elsewhere.begin(), there.elsewhere.end(), [&](const fs::path& f) { return same_file(f, game); }));
        TerminateProcess(process.hProcess, 0);
        WaitForSingleObject(process.hProcess, 5000);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        CHECK(!game_running(game));
        const GameProcesses after = game_processes(other);
        CHECK(std::none_of(after.elsewhere.begin(), after.elsewhere.end(), [&](const fs::path& f) { return same_file(f, game); }));
    });

    co_yield "anvil.log: a game that ended without writing it ran without Anvil (issue #253)";
    anvil_test::guarded([&] {
        const TempDir temp("missed");
        const fs::path log = temp.dir / "anvil.log";
        CHECK(!file_written(log));
        CHECK(!file_written(temp.dir));  // a folder is no log
        write(log, "anvil 1.0 starting\n");
        const auto written = file_written(log);
        CHECK((written.has_value() && *written > 0));
        CHECK(!anvil_missed_game(written, *written));       // written as the game started
        CHECK(!anvil_missed_game(written, *written - 10));  // written during the game
        CHECK(anvil_missed_game(written, *written + 10));   // from an earlier game
        CHECK(anvil_missed_game(std::nullopt, *written));   // never written
        CHECK(!anvil_missed_game(std::nullopt, 0));         // the start is not known
    });

    co_yield "package: version.dll's resource names Anvil and its version";
    anvil_test::guarded([&] {
        const TempDir temp("product");
        write(temp.dir / "version.dll", version_dll);
        const auto product = read_dll_product(temp.dir / "version.dll");
        CHECK((product && product->name == "Anvil" && product->version == ANVIL_VERSION));
        write(temp.dir / "plain.dll", read(temp.dir / "version.dll").substr(0, 64));
        CHECK(!read_dll_product(temp.dir / "plain.dll"));
        const auto exe = TestImage().file();
        write(temp.dir / "image.dll", std::string(exe.begin(), exe.end()));
        CHECK(!read_dll_product(temp.dir / "image.dll"));  // no version resource

        std::string error;
        auto not_package = zip_of({{"readme.txt", "x"}});
        CHECK((not_package && !load_package(std::move(*not_package), "1.0.0", error) && contains(error, "no version.dll")));
    });

    co_yield "install: everything is written, version.dll last, the Manager copied";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        CHECK(package.has_value());
        if (!package) return;
        CHECK(package->standard_plugins == std::vector<std::string>({"anvil-game", "anvil-overlay"}));
        const TempDir temp("install");
        const fs::path game = make_game(temp.dir / "game");
        write(temp.dir / "Downloads" / "AnvilManager.exe", "manager");
        const fs::path manager = temp.dir / "Downloads" / "AnvilManager.exe";

        Installation before = inspect_installation(*package, game);
        CHECK((before.dll == Installation::Dll::Missing && !before.anvil_folder && !before.intact()));
        CHECK(before.missing.size() == package->files.size());
        const Plan plan = plan_install(*package, before, game, manager, false);
        CHECK((plan.refused.empty() && plan.steps.size() == package->files.size() + 3));
        // Spec §6's order: the folder, its check, the loader, the switch last.
        CHECK((plan.steps.back().kind == Step::Kind::Switch && plan.steps.back().path == ANVIL_VERSION));
        const auto at = [&](Step::Kind kind, const std::string& path) {
            return std::find_if(plan.steps.begin(), plan.steps.end(),
                                [&](const Step& s) { return s.kind == kind && s.path == path; }) - plan.steps.begin();
        };
        CHECK(at(Step::Kind::Write, kStd + "anvil-game/anvil-game.dll") < at(Step::Kind::Verify, ANVIL_VERSION));
        CHECK(at(Step::Kind::Verify, ANVIL_VERSION) < at(Step::Kind::Write, "version.dll"));
        CHECK((has_step(plan, Step::Kind::CopyManager, "AnvilManager.exe") && has_step(plan, Step::Kind::Write, kPlayerToml)));
        const ApplyResult applied = apply_plan(*package, plan, game, manager);
        CHECK((applied.ok && applied.done == plan.steps.size()));
        CHECK((read(game / "AnvilManager.exe") == "manager" && read(game / "version.dll") == version_dll));
        CHECK(read(std_plugins(game) / "anvil-game" / "anvil-game.dll") == "MZ game");
        const auto current = versions::read_current(game / "anvil" / "versions" / "current.toml");
        CHECK((current && current->current == ANVIL_VERSION && current->pending && current->previous.empty()));

        const Installation after = inspect_installation(*package, game, manager);
        CHECK((after.intact() && after.installed() && after.dll_version == ANVIL_VERSION && after.manager_copy &&
              after.manager_current));
        // Nothing to do: the same Manager again, or the Manager running from the folder.
        CHECK(plan_install(*package, after, game, manager, false).steps.empty());
        // A folder the game may not write in (anvil#817): no log, crash report or start journal there.
        CHECK(!after.unwritable);
        const std::wstring anvil_folder = L"\"" + (game / "anvil").wstring() + L"\"";
        CHECK(_wsystem((L"icacls " + anvil_folder + L" /deny *S-1-1-0:(W) >nul").c_str()) == 0);
        const bool unwritable = inspect_installation(*package, game, manager).unwritable;
        _wsystem((L"icacls " + anvil_folder + L" /remove:d *S-1-1-0 >nul").c_str());
        if (under_wine()) {
            wine_skip("an ACL that denies writing is enforced (Wine does not enforce ACLs)");
        } else {
            CHECK(unwritable);
        }
        CHECK(plan_install(*package, inspect_installation(*package, game, game / "AnvilManager.exe"), game,
                           game / "AnvilManager.exe", false).steps.empty());
        // A newer Manager replaces the copy in the folder.
        write(manager, "newer manager");
        const Installation older_copy = inspect_installation(*package, game, manager);
        CHECK(!older_copy.manager_current);
        const Plan copy = plan_install(*package, older_copy, game, manager, false);
        CHECK((copy.steps.size() == 1 && copy.steps[0].kind == Step::Kind::CopyManager));
        CHECK((apply_plan(*package, copy, game, manager).ok && read(game / "AnvilManager.exe") == "newer manager"));
        CHECK(!fs::exists(game / "anvil" / "anvil.toml.anvil-new"));
    });

    co_yield "apply: a file the folder's crash helper process holds waits for it to end";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        if (!package) return;
        const TempDir temp("helper");
        const fs::path game = make_game(temp.dir / "game");
        apply_plan(*package, plan_install(*package, inspect_installation(*package, game), game, {}, false), game, {});
        // The test stands in for anvil-crash.exe, which runs on for a moment after its game.
        wchar_t self[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        const fs::path helper = game / kCrashHelperExe;
        CHECK(CopyFileW(self, helper.c_str(), FALSE));
        const auto start = [&](const wchar_t* sleep_ms) {
            std::wstring command = L"\"" + helper.wstring() + L"\" --sleep " + sleep_ms;
            STARTUPINFOW startup{sizeof(startup)};
            PROCESS_INFORMATION process{};
            CHECK(CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process));
            CloseHandle(process.hThread);
            return process.hProcess;
        };
        // Still running after the wait: the plan stops, saying so, and elevation would not help.
        HANDLE process = start(L"30000");
        Plan remove;
        remove.steps.push_back({Step::Kind::Remove, kCrashHelperExe});
        const ApplyResult held = apply_plan(*package, remove, game, {}, 200);
        CHECK((!held.ok && held.helper_running && !held.access_denied && held.done == 0));
        CHECK((contains(held.error, "anvil-crash.exe") && fs::exists(helper)));
        TerminateProcess(process, 0);
        WaitForSingleObject(process, 5000);
        CloseHandle(process);
        // Ending within the wait: uninstalling everything goes through.
        process = start(L"1000");
        const Plan uninstall = plan_uninstall(*package, inspect_installation(*package, game), true);
        const ApplyResult removed = apply_plan(*package, uninstall, game, {});
        CHECK((removed.ok && !removed.helper_running && removed.done == uninstall.steps.size()));
        CHECK((!fs::exists(game / "anvil") && !fs::exists(game / "version.dll")));
        CHECK(WaitForSingleObject(process, 0) == WAIT_OBJECT_0);
        CloseHandle(process);
    });

    co_yield "install: a version folder that does not match its manifest stops before the loader and the switch";
    anvil_test::guarded([&] {
        std::string error;
        auto zip = ZipArchive::open(make_zip({
                                        {"version.dll", version_dll},
                                        {"anvil/anvil.toml", "enabled = true\n"},
                                        {kVersionFolder + "/anvil_core.dll", "MZ core"},
                                        {kVersionFolder + "/manifest.txt", "anvil-manifest 1\nversion " ANVIL_VERSION
                                                                           "\nloader_abi 1\ncore_min_loader_abi 1\n"},
                                        {kStd + "anvil-game/plugin.toml", plugin_toml("anvil-game")},
                                    }),
                                    error);
        CHECK(zip.has_value());
        if (!zip) return;
        const auto bad = load_package(std::move(*zip), ANVIL_VERSION, error);
        CHECK(bad.has_value());
        if (!bad) return;
        const TempDir temp("verify");
        const fs::path game = make_game(temp.dir / "game");
        const Plan plan = plan_install(*bad, inspect_installation(*bad, game), game, {}, false);
        const ApplyResult applied = apply_plan(*bad, plan, game, {});
        CHECK((!applied.ok && contains(applied.error, "does not match its manifest")));
        CHECK((!fs::exists(game / "version.dll") && !fs::exists(game / "anvil" / "versions" / "current.toml")));
    });

    co_yield "repair: a version that failed to start here twice is repaired, not switched to";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        if (!package) return;
        const TempDir temp("held");
        const fs::path game = make_game(temp.dir / "game");
        apply_plan(*package, plan_install(*package, inspect_installation(*package, game), game, {}, false), game, {});
        fs::create_directories(game / "anvil" / "versions" / "1.0.0");
        std::string error;
        CHECK(versions::write_current(game / "anvil" / "versions" / "current.toml",
                                      versions::CurrentFile{"1.0.0", "", false, 0, ANVIL_VERSION}, error));
        const Installation rolled = inspect_installation(*package, game);
        CHECK((rolled.rolled_back_from == ANVIL_VERSION && !rolled.switch_needed));
        const Plan plan = plan_install(*package, rolled, game, {}, false);
        CHECK(!has_step(plan, Step::Kind::Switch, ANVIL_VERSION));
        CHECK(std::any_of(plan.notes.begin(), plan.notes.end(),
                          [](const std::string& n) { return contains(n, "failed to start in this game folder"); }));
        // The team withdrew it (ADR 0026 point 17): the plan says that instead.
        CHECK(versions::record_withdrawn(game / "anvil", {7, {ANVIL_VERSION}}, error));
        const Installation withdrawn = inspect_installation(*package, game);
        CHECK((withdrawn.rolled_back_withdrawn && !withdrawn.previous_withdrawn && !withdrawn.switch_needed));
        const Plan kept = plan_install(*package, withdrawn, game, {}, false);
        CHECK(!has_step(kept, Step::Kind::Switch, ANVIL_VERSION));
        CHECK(std::any_of(kept.notes.begin(), kept.notes.end(),
                          [](const std::string& n) { return contains(n, "The Anvil team withdrew Anvil"); }));
    });

    co_yield "repair: what differs is written again, extra files go, anvil.toml stays";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        if (!package) return;
        const TempDir temp("repair");
        const fs::path game = make_game(temp.dir / "game");
        apply_plan(*package, plan_install(*package, inspect_installation(*package, game), game, {}, false), game, {});
        write(game / "anvil" / "anvil.toml", "# mine\ndisabled_plugins = [\"x\"]\n");
        write(std_plugins(game) / "anvil-game" / "anvil-game.dll", "changed");
        fs::remove(game / "anvil" / "plugins" / "README.txt");
        write(std_plugins(game) / "anvil-overlay" / "stale.txt", "old");
        write(temp.dir / "outside" / "keep.txt", "keep");
        CHECK(make_junction(std_plugins(game) / "anvil-overlay" / "link", temp.dir / "outside"));
        write(game / "anvil" / "plugins" / "mine" / "plugin.toml", plugin_toml("mine"));

        const Installation broken = inspect_installation(*package, game);
        CHECK((!broken.intact() && broken.installed()));
        CHECK(broken.differing == std::vector<std::string>({kStd + "anvil-game/anvil-game.dll"}));
        CHECK(broken.missing == std::vector<std::string>({"anvil/plugins/README.txt"}));
        CHECK(broken.extra == std::vector<std::string>({kStd + "anvil-overlay/link", kStd + "anvil-overlay/stale.txt"}));
        const Plan plan = plan_install(*package, broken, game, {}, false);
        CHECK((plan.steps.size() == 5 && has_step(plan, Step::Kind::Remove, kStd + "anvil-overlay/link") &&
              has_step(plan, Step::Kind::Verify, ANVIL_VERSION)));
        CHECK(apply_plan(*package, plan, game, {}).ok);
        CHECK(inspect_installation(*package, game).intact());
        CHECK(read(game / "anvil" / "anvil.toml") == "# mine\ndisabled_plugins = [\"x\"]\n");
        CHECK(read(temp.dir / "outside" / "keep.txt") == "keep");
        CHECK(fs::exists(game / "anvil" / "plugins" / "mine" / "plugin.toml"));
    });

    co_yield "repair: a standard plugin's folder that is a junction: the link goes, nothing behind it";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        if (!package) return;
        const TempDir temp("repair-link");
        const fs::path game = make_game(temp.dir / "game");
        apply_plan(*package, plan_install(*package, inspect_installation(*package, game), game, {}, false), game, {});
        // A developer's copy: anvil-overlay links to a build folder with the
        // package's files and the build's own.
        const fs::path build = temp.dir / "build" / "anvil-overlay";
        fs::create_directories(build);
        for (const auto& entry : fs::directory_iterator(std_plugins(game) / "anvil-overlay")) {
            fs::copy_file(entry.path(), build / entry.path().filename());
        }
        write(build / "anvil-overlay.pdb", "symbols");
        write(build / "anvil-overlay.dll", "a newer build");
        CHECK(remove_tree(std_plugins(game) / "anvil-overlay") == 0);
        CHECK(make_junction(std_plugins(game) / "anvil-overlay", build));

        const Installation linked = inspect_installation(*package, game);
        CHECK(!linked.intact());
        CHECK(linked.extra == std::vector<std::string>({kStd + "anvil-overlay"}));
        CHECK(std::find(linked.missing.begin(), linked.missing.end(), kStd + "anvil-overlay/anvil-overlay.dll") !=
              linked.missing.end());
        const Plan plan = plan_install(*package, linked, game, {}, false);
        CHECK((has_step(plan, Step::Kind::Remove, kStd + "anvil-overlay") &&
              has_step(plan, Step::Kind::Write, kStd + "anvil-overlay/anvil-overlay.dll")));
        CHECK(apply_plan(*package, plan, game, {}).ok);
        // The build folder is as it was; the game has a folder of its own again.
        CHECK((read(build / "anvil-overlay.pdb") == "symbols" && read(build / "anvil-overlay.dll") == "a newer build"));
        const DWORD a = GetFileAttributesW((std_plugins(game) / "anvil-overlay").c_str());
        CHECK((a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT) == 0));
        CHECK(inspect_installation(*package, game).intact());
    });

    co_yield "install: a switch over a pending version keeps the version before it as previous";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        if (!package) return;
        const TempDir temp("install-over-pending");
        const fs::path game = make_game(temp.dir / "game");
        CHECK(apply_plan(*package, plan_install(*package, inspect_installation(*package, game), game, {}, false), game, {}).ok);
        // An update staged 0.9.1 over 0.9.0 and the game has not started it yet; 0.9.2 failed before.
        const fs::path anvil = game / "anvil";
        fs::create_directories(versions::version_dir(anvil, "0.9.0"));
        fs::create_directories(versions::version_dir(anvil, "0.9.1"));
        std::string error;
        CHECK(versions::write_current(versions::current_file(anvil),
                                      versions::CurrentFile{"0.9.1", "0.9.0", true, 0, "99.0.0"}, error));
        const Plan plan = plan_install(*package, inspect_installation(*package, game), game, {}, false);
        CHECK(has_step(plan, Step::Kind::Switch, ANVIL_VERSION));
        CHECK(apply_plan(*package, plan, game, {}).ok);
        const auto current = versions::read_current(versions::current_file(anvil));
        // 0.9.1 never reached the menu: a rollback goes back to 0.9.0, which retention then keeps.
        CHECK((current && current->current == ANVIL_VERSION && current->pending && current->previous == "0.9.0"));
        // The version Anvil went back from is newer than this one: it stays recorded.
        CHECK((current && current->rolled_back_from == "99.0.0"));
    });

    co_yield "repair: a package file on disk in another case is the package's, not an extra one";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        if (!package) return;
        const TempDir temp("repair-case");
        const fs::path game = make_game(temp.dir / "game");
        apply_plan(*package, plan_install(*package, inspect_installation(*package, game), game, {}, false), game, {});
        const fs::path lower = std_plugins(game) / "anvil-game" / "plugin.toml";
        const std::string bytes = read(lower);
        fs::rename(lower, lower.parent_path() / "Plugin.toml");
        const Installation renamed = inspect_installation(*package, game);
        CHECK((renamed.extra.empty() && renamed.missing.empty() && renamed.differing.empty()));
        CHECK(renamed.intact());
        CHECK(apply_plan(*package, plan_install(*package, renamed, game, {}, false), game, {}).ok);
        CHECK(read(lower) == bytes);
    });

    co_yield "install: another mod's version.dll is replaced only on purpose";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        if (!package) return;
        const TempDir temp("foreign");
        const fs::path game = make_game(temp.dir / "game");
        write(game / "version.dll", read(game / "eu4.exe"));  // a PE without Anvil's resource
        const Installation foreign = inspect_installation(*package, game);
        CHECK((foreign.dll == Installation::Dll::Foreign && !foreign.installed()));
        const Plan refused = plan_install(*package, foreign, game, {}, false);
        CHECK((!refused.refused.empty() && refused.steps.empty()));
        CHECK(!apply_plan(*package, refused, game, {}).ok);
        CHECK(foreign.legacy.empty());  // not a legacy text patch: an unknown proxy
        const Plan replace = plan_install(*package, foreign, game, {}, true, "2026-11-09");
        CHECK((replace.refused.empty() && has_step(replace, Step::Kind::Write, "version.dll") &&
              replace.steps.back().kind == Step::Kind::Switch));
        // It is not overwritten: it moves to the backup first (lab#104).
        CHECK((replace.steps.front().kind == Step::Kind::Move && replace.steps.front().path == "version.dll" &&
              replace.steps.front().to == "anvil-legacy-backup/version-dll-2026-11-09/version.dll"));
        CHECK((apply_plan(*package, replace, game, {}).ok && inspect_installation(*package, game).intact()));
        CHECK(read(game / "anvil-legacy-backup" / "version-dll-2026-11-09" / "version.dll") == read(game / "eu4.exe"));
        const auto unknown_backup = inspect_installation(*package, game).backup;
        CHECK((unknown_backup && unknown_backup->name == "version.dll" && unknown_backup->taken.empty()));
        // Uninstall leaves a foreign version.dll alone.
        write(game / "version.dll", read(game / "eu4.exe"));
        const Plan uninstall = plan_uninstall(*package, inspect_installation(*package, game), false);
        CHECK(!has_step(uninstall, Step::Kind::Remove, "version.dll"));
        CHECK((apply_plan(*package, uninstall, game, {}).ok && fs::exists(game / "version.dll")));
    });

    co_yield "install: Harmony is set aside, switched back to, and left by an uninstall";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        if (!package) return;
        const std::string harmony = read(ANVIL_FAKE_HARMONY);
        CHECK(!harmony.empty());
        const TempDir temp("harmony");
        const fs::path game = make_game(temp.dir / "game");
        const fs::path active = game / "version.dll", parked = game / "version.dll.harmony", ours = game / "version.dll.anvil";
        write(active, harmony);
        write(parked, harmony);  // an older one of its own: replaced
        Installation inst = inspect_installation(*package, game);
        CHECK((inst.dll == Installation::Dll::Foreign && inst.harmony && inst.harmony_parked && !inst.harmony_name_taken));
        CHECK(!plan_install(*package, inst, game, {}, false).refused.empty());  // only on purpose
        CHECK(!plan_switch_to_harmony(inst).refused.empty());                   // it runs already
        // Another mod's file at the parked name stays, and the install is refused.
        write(parked, "another mod's");
        inst = inspect_installation(*package, game);
        CHECK((inst.harmony_name_taken && !inst.harmony_parked));
        const Plan refused = plan_install(*package, inst, game, {}, true);
        CHECK((contains(refused.refused, "version.dll.harmony") && refused.steps.empty()));
        write(parked, harmony);
        const Plan install = plan_install(*package, inspect_installation(*package, game), game, {}, true);
        CHECK((install.refused.empty() && apply_plan(*package, install, game, {}).ok));
        CHECK((read(active) == version_dll && read(parked) == harmony && !fs::exists(game / "anvil-legacy-backup")));
        inst = inspect_installation(*package, game);
        CHECK((inst.intact() && inst.harmony_parked && !inst.harmony));

        // To Harmony and, by installing Anvil, back: the parked Anvil goes.
        CHECK(apply_plan(*package, plan_switch_to_harmony(inst), game, {}).ok);
        CHECK((read(active) == harmony && read(ours) == version_dll && !fs::exists(parked)));
        inst = inspect_installation(*package, game);
        CHECK((inst.harmony && inst.anvil_parked && !inst.installed()));
        CHECK(apply_plan(*package, plan_install(*package, inst, game, {}, true), game, {}).ok);
        CHECK((read(active) == version_dll && read(parked) == harmony && !fs::exists(ours)));

        // A switch that stopped between its renames is finished.
        fs::rename(active, ours);
        CHECK(apply_plan(*package, plan_switch_to_harmony(inspect_installation(*package, game)), game, {}).ok);
        CHECK((read(active) == harmony && read(ours) == version_dll));
        // Another mod's file at version.dll.anvil is not replaced.
        write(ours, "another mod's");
        fs::rename(active, parked);
        write(active, version_dll);
        CHECK(contains(plan_switch_to_harmony(inspect_installation(*package, game)).refused, "version.dll.anvil"));
        fs::remove(ours);

        // Uninstalling leaves Harmony's file, or starts the game with it again.
        ElevatedStep step;
        step.game = game;
        step.uninstall = true;
        CHECK(run_step(step, temp.dir, *package, {}).ok);
        CHECK((!fs::exists(active) && read(parked) == harmony));
        write(active, version_dll);
        step.restore_backup = true;
        CHECK(run_step(step, temp.dir, *package, {}).ok);
        CHECK((read(active) == harmony && !fs::exists(parked)));
        // With Harmony running, only Anvil's parked file goes.
        write(ours, version_dll);
        CHECK(run_step(step, temp.dir, *package, {}).ok);
        CHECK((read(active) == harmony && !fs::exists(ours)));
        // The switch as the step Windows asked about.
        write(active, version_dll);
        write(parked, harmony);
        step = ElevatedStep{};
        step.game = game;
        step.to_harmony = true;
        std::string error;
        const std::string sha = write_step_request(temp.dir / "step", step, nullptr, error);
        const auto back = read_step_request(temp.dir / "step", sha, error);
        CHECK((back && back->to_harmony));
        if (back) CHECK(run_step(*back, temp.dir, *package, {}).ok);
        CHECK((read(active) == harmony && read(ours) == version_dll));
    });

    co_yield "update: Anvil 1.28 that Harmony replaced, in a Steam and a GOG folder";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        if (!package) return;
        const std::string harmony = read(ANVIL_FAKE_HARMONY);
        for (const bool gog : {false, true}) {
            for (const bool harmony_parks : {false, true}) {  // a Harmony that keeps Anvil's file, and one that does not
                const TempDir temp("harmony_128");
                const fs::path game = make_game(temp.dir / "game");
                if (gog) write(game / "goggame-2057001589.info", "{}");
                // 1.28's layout (before ADR 0026): the standard plugins in anvil/plugins, no version folder.
                write(game / "version.dll", harmony);
                if (harmony_parks) write(game / "version.dll.anvil", version_dll);
                write(game / "anvil" / "anvil.toml", "# the player's\n");
                write(game / "anvil" / "plugins" / "anvil-game" / "plugin.toml", plugin_toml("anvil-game"));
                write(game / "anvil" / "plugins" / "bellows" / "plugin.toml", plugin_toml("bellows"));
                write(game / "anvil" / "data" / "bellows" / "settings.toml", "a = 1\n");
                Installation inst = inspect_installation(*package, game);
                CHECK((inst.harmony && inst.anvil_parked == harmony_parks && !inst.installed()));
                const Plan plan = plan_install(*package, inst, game, {}, true);
                CHECK((plan.refused.empty() && apply_plan(*package, plan, game, {}).ok));
                inst = inspect_installation(*package, game);
                CHECK((inst.intact() && inst.harmony_parked && !inst.anvil_parked));
                CHECK((read(game / "version.dll") == version_dll && read(game / "version.dll.harmony") == harmony));
                CHECK(!fs::exists(game / "version.dll.anvil"));
                CHECK((!fs::exists(game / "anvil" / "plugins" / "anvil-game") && fs::exists(std_plugins(game) / "anvil-game")));
                CHECK((fs::exists(game / "anvil" / "plugins" / "bellows" / "plugin.toml") &&
                       read(game / "anvil" / "anvil.toml") == "# the player's\n" &&
                       read(game / "anvil" / "data" / "bellows" / "settings.toml") == "a = 1\n"));
                // Without a switch, a repair with Harmony set aside leaves its file.
                write(std_plugins(game) / "anvil-game" / "extra.txt", "x");
                CHECK(apply_plan(*package, plan_install(*package, inspect_installation(*package, game), game, {}, true), game, {}).ok);
                CHECK(read(game / "version.dll.harmony") == harmony);
            }
        }
    });

    co_yield "pe_machine: x64, x86 and not a PE";
    anvil_test::guarded([&] {
        const TempDir temp("pe_machine");
        write(temp.dir / "x64.dll", pe_with_machine(0x8664));
        write(temp.dir / "x86.dll", pe_with_machine(0x014C));
        write(temp.dir / "text.dll", "not a PE");
        CHECK(pe_machine(temp.dir / "x64.dll") == uint16_t(0x8664));
        CHECK(pe_machine(temp.dir / "x86.dll") == uint16_t(0x014C));
        CHECK((!pe_machine(temp.dir / "text.dll") && !pe_machine(temp.dir / "missing.dll")));
    });

    co_yield "legacy text patch: EU4DLL is named, moved to a backup and replaced in one plan";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        if (!package) return;
        const TempDir temp("legacy_eu4dll");
        const fs::path game = make_game(temp.dir / "game");
        add_eu4dll(game);
        const std::string original = read(game / "version.dll");
        const Installation found = inspect_installation(*package, game);
        CHECK((found.dll == Installation::Dll::Foreign && found.legacy.size() == 1 && !found.legacy_over_anvil()));
        CHECK((found.legacy_name() == "EU4DLL" && found.other_plugins.empty() && !found.backup));
        CHECK(found.legacy[0].files == std::vector<std::string>({"d3d9.dll", ".dist.v1.json", "README.md", "plugins/plugin64.dll",
                                                                 "plugins/plugin.ini", "plugins/Plugin.dll",
                                                                 "plugins/dllautoupdater.exe", "plugins/autoupdate64.bat"}));
        // No checkbox: the plan is the one confirmation.
        const Plan plan = plan_install(*package, found, game, {}, false, "2026-11-09");
        CHECK(plan.refused.empty());
        CHECK((plan.steps.front().kind == Step::Kind::Move && plan.steps.front().path == "version.dll"));  // vanilla at once
        CHECK((has_step(plan, Step::Kind::RemoveIfEmpty, "plugins") && has_step(plan, Step::Kind::Write, "version.dll") &&
              plan.steps.back().kind == Step::Kind::Switch));
        CHECK((!plan.notes.empty() && contains(plan.notes[0], "EU4DLL") &&
              contains(plan.notes[0], "anvil-legacy-backup/eu4dll-2026-11-09")));
        CHECK(apply_plan(*package, plan, game, {}).ok);
        CHECK(inspect_installation(*package, game).intact());
        const fs::path backup = game / "anvil-legacy-backup" / "eu4dll-2026-11-09";
        CHECK((read(backup / "version.dll") == original && fs::exists(backup / "plugins" / "plugin64.dll")));
        CHECK((fs::exists(backup / "d3d9.dll") && fs::exists(backup / ".dist.v1.json") && fs::exists(backup / "README.md")));
        CHECK((!fs::exists(game / "plugins") && !fs::exists(game / "d3d9.dll") && !fs::exists(game / ".dist.v1.json")));

        // Uninstall offers it back; without the choice it stays in the backup.
        const Installation installed = inspect_installation(*package, game);
        CHECK((installed.backup && installed.backup->name == "EU4DLL" && installed.backup->files.size() == 9 &&
              installed.backup->taken.empty()));
        const Plan keep = plan_uninstall(*package, installed, false);
        CHECK(std::none_of(keep.steps.begin(), keep.steps.end(), [](const Step& s) { return s.kind == Step::Kind::Move; }));
        write(game / "README.md", "another mod's");  // its place is taken: that file stays in the backup
        const Installation taken = inspect_installation(*package, game);
        CHECK((taken.backup && taken.backup->taken == std::vector<std::string>({"README.md"})));
        const Plan restore = plan_uninstall(*package, taken, false, true);
        CHECK((restore.steps.front().kind == Step::Kind::Remove && restore.steps.front().path == "version.dll"));
        const auto last_move = std::find_if(restore.steps.rbegin(), restore.steps.rend(),
                                            [](const Step& s) { return s.kind == Step::Kind::Move; });
        CHECK((last_move != restore.steps.rend() && last_move->to == "version.dll"));  // the loader last
        CHECK(!has_step(restore, Step::Kind::Move, "anvil-legacy-backup/eu4dll-2026-11-09/README.md"));
        CHECK(std::any_of(restore.notes.begin(), restore.notes.end(), [](const std::string& n) { return contains(n, "Mei"); }));
        CHECK(std::any_of(restore.notes.begin(), restore.notes.end(), [](const std::string& n) { return contains(n, "README.md"); }));
        CHECK(apply_plan(*package, restore, game, {}).ok);
        CHECK((read(game / "version.dll") == original && read(game / "plugins" / "plugin64.dll") == "plugin64.dll"));
        CHECK((fs::exists(game / "d3d9.dll") && read(game / "README.md") == "another mod's"));
        CHECK((read(backup / "README.md") == "EU4DLL" && !fs::exists(backup / "plugins")));
        // With nothing left behind, the backup folders go too.
        fs::remove(game / "README.md");
        const Plan rest = plan_uninstall(*package, inspect_installation(*package, game), false, true);
        CHECK(apply_plan(*package, rest, game, {}).ok);
        CHECK((read(game / "README.md") == "EU4DLL" && !fs::exists(game / "anvil-legacy-backup")));
    });

    co_yield "legacy text patch: an interrupted replace is finished in its own backup (M2, #541)";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        if (!package) return;
        const TempDir temp("legacy_interrupted");
        const fs::path game = make_game(temp.dir / "game");
        add_eu4dll(game);
        const std::string original = read(game / "version.dll");
        const Plan plan = plan_install(*package, inspect_installation(*package, game), game, {}, false, "2026-11-09");
        CHECK(has_step(plan, Step::Kind::Mark, "anvil-legacy-backup/eu4dll-2026-11-09/" + std::string(kBackupComplete)));
        // Stopped after the first move: version.dll is in the backup, the rest of EU4DLL is not.
        Plan first = plan;
        first.steps.resize(1);
        CHECK(apply_plan(*package, first, game, {}).ok);
        const Installation stopped = inspect_installation(*package, game);
        CHECK((stopped.dll == Installation::Dll::Missing && stopped.unfinished == "eu4dll-2026-11-09"));
        CHECK((stopped.legacy.size() == 1 && stopped.legacy_name() == "EU4DLL" && stopped.legacy[0].files.size() == 8));
        CHECK((stopped.backup && !stopped.backup->complete));
        // Run again (another day): the same backup, no second folder, no version.dll move.
        const Plan again = plan_install(*package, stopped, game, {}, false, "2026-11-10");
        CHECK((again.refused.empty() && !has_step(again, Step::Kind::Move, "version.dll")));
        CHECK(has_step(again, Step::Kind::Move, "plugins/plugin64.dll"));
        CHECK(std::none_of(again.steps.begin(), again.steps.end(),
                           [](const Step& s) { return contains(s.to, "2026-11-10"); }));
        CHECK(std::any_of(again.notes.begin(), again.notes.end(),
                          [](const std::string& n) { return contains(n, "anvil-legacy-backup/eu4dll-2026-11-09"); }));
        CHECK(apply_plan(*package, again, game, {}).ok);
        const fs::path backup = game / "anvil-legacy-backup" / "eu4dll-2026-11-09";
        const Installation done = inspect_installation(*package, game);
        CHECK((done.intact() && done.unfinished.empty() && done.backup && done.backup->complete));
        CHECK((done.backup_folders == std::vector<std::string>({"eu4dll-2026-11-09"}) && done.backup->files.size() == 9));
        CHECK((fs::exists(backup / kBackupComplete) && read(backup / "version.dll") == original));
        CHECK((!fs::exists(game / "plugins") && !fs::exists(game / "d3d9.dll") && fs::exists(backup / "plugins" / "plugin64.dll")));
        // Uninstall restores that one backup, the marker staying behind with nothing.
        const Plan restore = plan_uninstall(*package, done, false, true);
        CHECK(!has_step(restore, Step::Kind::Move, "anvil-legacy-backup/eu4dll-2026-11-09/" + std::string(kBackupComplete)));
        CHECK(apply_plan(*package, restore, game, {}).ok);
        CHECK((read(game / "version.dll") == original && read(game / "plugins" / "plugin64.dll") == "plugin64.dll"));
        CHECK((!fs::exists(game / kBackupComplete) && !fs::exists(game / "anvil-legacy-backup")));
    });

    co_yield "legacy text patch: a 64-bit d3d9.dll is not EU4DLL's";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        if (!package) return;
        const TempDir temp("legacy_d3d9");
        const fs::path game = make_game(temp.dir / "game");
        write(game / "version.dll", read(game / "eu4.exe"));
        write(game / "d3d9.dll", pe_with_machine(0x8664));  // another tool's, such as a shader injector
        CHECK(inspect_installation(*package, game).legacy.empty());
        write(game / "d3d9.dll", pe_with_machine(0x014C));
        const Installation eu4dll = inspect_installation(*package, game);
        CHECK((eu4dll.legacy.size() == 1 && eu4dll.legacy[0].files == std::vector<std::string>({"d3d9.dll"})));
    });

    co_yield "legacy text patch: Unicode Patch goes, other files in plugins stay and are named";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        if (!package) return;
        const TempDir temp("legacy_unicode");
        const fs::path game = make_game(temp.dir / "game");
        write(game / "VERSION.dll", read(game / "eu4.exe"));
        write(game / "plugins" / "eu4_unicode_patch.dll", "patch");
        write(game / "plugins" / "eu4_unicode_patch" / "config.toml", "x = 1");
        write(game / "plugins" / "eu4_unicode_patch.log", "log");
        write(game / "plugins" / "menu_patch.dll", "another plugin");
        write(game / "gfx" / "fonts" / "eu4-unicode" / "cache" / "a.dds", "atlas");
        write(game / "gfx" / "fonts" / "vanilla.fnt", "game's own");
        write(game / "EU4UnicodePatch.crash.txt", "crash");
        write(game / "EU4UnicodePatchNotes.md", "not one of its files");
        const Installation found = inspect_installation(*package, game);
        CHECK((found.legacy.size() == 1 && found.legacy_name() == "EU4 Unicode Patch"));
        CHECK(found.legacy[0].files == std::vector<std::string>({"plugins/eu4_unicode_patch.dll", "plugins/eu4_unicode_patch",
                                                                 "plugins/eu4_unicode_patch.log", "gfx/fonts/eu4-unicode",
                                                                 "EU4UnicodePatch.crash.txt"}));
        CHECK(found.other_plugins == std::vector<std::string>({"plugins/menu_patch.dll"}));
        const Plan plan = plan_install(*package, found, game, {}, false, "2026-11-09");
        CHECK(std::any_of(plan.notes.begin(), plan.notes.end(),
                          [](const std::string& n) { return contains(n, "plugins/menu_patch.dll"); }));
        CHECK((apply_plan(*package, plan, game, {}).ok && inspect_installation(*package, game).intact()));
        const fs::path backup = game / "anvil-legacy-backup" / "eu4-unicode-patch-2026-11-09";
        CHECK(fs::exists(backup / "plugins" / "eu4_unicode_patch" / "config.toml"));
        CHECK((fs::exists(backup / "gfx" / "fonts" / "eu4-unicode" / "cache" / "a.dds") && fs::exists(backup / "version.dll")));
        CHECK((fs::exists(backup / "EU4UnicodePatch.crash.txt") && fs::exists(game / "EU4UnicodePatchNotes.md")));
        CHECK((read(game / "plugins" / "menu_patch.dll") == "another plugin" && !fs::exists(game / "plugins" / "eu4_unicode_patch")));
        CHECK((fs::exists(game / "gfx" / "fonts" / "vanilla.fnt") && !fs::exists(game / "gfx" / "fonts" / "eu4-unicode")));
    });

    co_yield "legacy text patch over Anvil: told apart, the same replace brings Anvil back";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        if (!package) return;
        const TempDir temp("legacy_over_anvil");
        const fs::path game = make_game(temp.dir / "game");
        CHECK(apply_plan(*package, plan_install(*package, inspect_installation(*package, game), game, {}, false), game, {}).ok);
        write(game / "anvil" / "anvil.toml", "# mine\n");
        write(game / "anvil-legacy-backup" / "eu4dll-2026-11-09" / "plugins" / "plugin64.dll", "an earlier one");
        add_eu4dll(game);  // as the translation mod's FAQ says: install EU4DLL again
        const Installation over = inspect_installation(*package, game);
        CHECK((over.legacy_over_anvil() && !over.installed()));
        const Plan plan = plan_install(*package, over, game, {}, false, "2026-11-09");
        CHECK((plan.refused.empty() && plan.steps.front().to == "anvil-legacy-backup/eu4dll-2026-11-09-2/version.dll"));
        CHECK(apply_plan(*package, plan, game, {}).ok);
        const Installation back = inspect_installation(*package, game);
        CHECK((back.intact() && read(game / "anvil" / "anvil.toml") == "# mine\n"));
        CHECK((back.backup && back.backup->folder == "anvil-legacy-backup/eu4dll-2026-11-09-2"));  // the newest
        CHECK(read(game / "anvil-legacy-backup" / "eu4dll-2026-11-09" / "plugins" / "plugin64.dll") == "an earlier one");
    });

    co_yield "update: an older Anvil is noted and replaced";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        if (!package) return;
        Installation older;
        older.dll = Installation::Dll::Anvil;
        older.dll_version = "0.9.0";
        older.differing = {"version.dll"};
        const Plan plan = plan_install(*package, older, fs::temp_directory_path(), {}, false);
        CHECK((plan.steps.size() == 3 && plan.steps[0].kind == Step::Kind::Verify &&
              plan.steps[1].path == "version.dll" && plan.steps[2].kind == Step::Kind::Switch));
        CHECK((!plan.notes.empty() && contains(plan.notes[0], "Anvil 0.9.0 is updated to")));
    });

    co_yield "uninstall: the player's data stays unless everything goes";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        if (!package) return;
        for (const bool everything : {false, true}) {
            const TempDir temp(everything ? "uninstall_all" : "uninstall");
            const fs::path game = make_game(temp.dir / "game");
            write(temp.dir / "AnvilManager.exe", "manager");
            apply_plan(*package, plan_install(*package, inspect_installation(*package, game), game, temp.dir / "AnvilManager.exe", false),
                       game, temp.dir / "AnvilManager.exe");
            write(game / "anvil" / "plugins" / "mine" / "plugin.toml", plugin_toml("mine"));
            write(game / "anvil" / "data" / "mine" / "settings.toml", "x = 1\n");
            write(game / "anvil" / "crashes" / "2026-10-20_10-00-00.json", "{}");
            write(game / "anvil" / "anvil.log", "log");

            const Plan plan = plan_uninstall(*package, inspect_installation(*package, game), everything);
            CHECK((plan.steps.front().kind == Step::Kind::Remove && plan.steps.front().path == "version.dll"));
            CHECK(has_step(plan, Step::Kind::RemoveManager, "AnvilManager.exe"));
            const ApplyResult result = apply_plan(*package, plan, game, temp.dir / "AnvilManager.exe");
            CHECK((result.ok && !result.manager_left));
            CHECK((!fs::exists(game / "version.dll") && !fs::exists(game / "AnvilManager.exe") && fs::exists(game / "eu4.exe")));
            CHECK(fs::exists(temp.dir / "AnvilManager.exe"));  // the one that ran
            if (everything) {
                CHECK(!fs::exists(game / "anvil"));
            } else {
                CHECK(!fs::exists(game / "anvil" / "versions"));
                CHECK(!fs::exists(game / "anvil" / "plugins" / "README.txt"));
                CHECK(fs::exists(game / "anvil" / "plugins" / "mine" / "plugin.toml"));
                CHECK(fs::exists(game / "anvil" / "data" / "mine" / "settings.toml"));
                CHECK((fs::exists(game / "anvil" / "crashes") && fs::exists(game / "anvil" / "anvil.log")));
                CHECK(fs::exists(game / "anvil" / "anvil.toml"));
            }
        }
        // Running from the folder: the exe is left to the caller.
        const TempDir temp("uninstall_self");
        const fs::path game = make_game(temp.dir / "game");
        apply_plan(*package, plan_install(*package, inspect_installation(*package, game), game, {}, false), game, {});
        write(game / "AnvilManager.exe", "manager");
        fs::create_directories(game / "anvil" / "crashes");  // as crash capture leaves it after a start
        const Plan plan = plan_uninstall(*package, inspect_installation(*package, game), false);
        CHECK(has_step(plan, Step::Kind::RemoveIfEmpty, "anvil/crashes"));
        const ApplyResult result = apply_plan(*package, plan, game, game / "AnvilManager.exe");
        CHECK((result.ok && result.manager_left && fs::exists(game / "AnvilManager.exe")));
        // Without a plugin of the player's or a crash report, the empty folders
        // go too (issue #108); anvil.toml keeps anvil/.
        CHECK((!fs::exists(game / "anvil" / "plugins") && !fs::exists(game / "anvil" / "crashes")));
        CHECK(fs::exists(game / "anvil" / "anvil.toml"));
    });

    co_yield "plugin zip: a folder the player cannot write offers the administrator";
    anvil_test::guarded([&] {
        // Program Files without Steam's permissions (GOG Galaxy's default), and no
        // anvil/data yet: the game never ran with Anvil.
        const TempDir temp("plugin_zip_denied");
        const fs::path game = make_game(temp.dir / "game");
        fs::create_directories(game / "anvil" / "plugins");
        const auto zip = zip_of({{"plugin.toml", plugin_toml("hello")}, {"hello.dll", "MZ"}});
        CHECK(zip.has_value());
        if (!zip) return;
        const PluginZipCheck check = check_plugin_zip(*zip, game, temp.dir / "tmp", {});
        CHECK(check.error.empty());
        const std::wstring folder = L"\"" + (game / "anvil").wstring() + L"\"";
        CHECK(_wsystem((L"icacls " + folder + L" /deny *S-1-1-0:(AD) >nul").c_str()) == 0);
        const PluginInstallResult installed = install_plugin_zip(*zip, check, game);
        _wsystem((L"icacls " + folder + L" /remove:d *S-1-1-0 >nul").c_str());
        if (under_wine()) {
            wine_skip("an ACL that denies writing is enforced (Wine does not enforce ACLs)");
        } else {
            CHECK((!installed.ok && installed.access_denied));
        }
    });

    co_yield "plugin zip: checked against eu4.exe before anything is copied";
    anvil_test::guarded([&] {
        const TempDir temp("plugin_zip");
        const fs::path game = make_game(temp.dir / "game");
        fs::create_directories(game / "anvil" / "plugins");
        const std::vector<std::string> standard = {"anvil-game", "anvil-overlay"};
        std::string gameplay = plugin_toml("hello", "", "1.2.0");
        gameplay.replace(gameplay.find("affects_gameplay = false"), 24, "affects_gameplay = true");

        // The template's layout: <id>/... at the root of the zip.
        auto zip = zip_of({{"hello/plugin.toml", plugin_toml("hello", "authors = [\"Ann\"]\n")}, {"hello/hello.dll", "MZ"}});
        CHECK(zip.has_value());
        if (!zip) return;
        PluginZipCheck check = check_plugin_zip(*zip, game, temp.dir / "tmp", standard);
        CHECK((check.error.empty() && check.id == "hello" && check.version == "1.0.0" && check.root == "hello/"));
        CHECK((!check.would_skip && check.installed_folder.empty() && check.files.size() == 2));
        CHECK((check.report.manifest && check.report.manifest->authors == std::vector<std::string>({"Ann"})));
        CHECK(!fs::exists(game / "anvil" / "plugins" / "hello"));  // checking copies nothing into the game
        CHECK(fs::is_empty(temp.dir / "tmp"));
        PluginInstallResult installed = install_plugin_zip(*zip, check, game);
        CHECK((installed.ok && read(game / "anvil" / "plugins" / "hello" / "hello.dll") == "MZ"));

        // A newer version replaces it; the player's data stays.
        write(game / "anvil" / "data" / "hello" / "settings.toml", "x = 1\n");
        write(game / "anvil" / "plugins" / "hello" / "old.txt", "old");
        zip = zip_of({{"plugin.toml", plugin_toml("hello", "", "1.1.0")}, {"hello.dll", "MZ 1.1"}});
        check = check_plugin_zip(*zip, game, temp.dir / "tmp", standard);
        CHECK((check.error.empty() && check.root.empty() && check.installed_folder == "hello" && check.installed_version == "1.0.0"));
        installed = install_plugin_zip(*zip, check, game);
        CHECK((installed.ok && read(game / "anvil" / "plugins" / "hello" / "hello.dll") == "MZ 1.1"));
        CHECK(!fs::exists(game / "anvil" / "plugins" / "hello" / "old.txt"));
        CHECK(read(game / "anvil" / "data" / "hello" / "settings.toml") == "x = 1\n");
        CHECK(fs::is_empty(game / "anvil" / "data" / "anvil" / "manager"));

        // Installed under another folder name: that folder is replaced by anvil/plugins/<id>.
        fs::rename(game / "anvil" / "plugins" / "hello", game / "anvil" / "plugins" / "hello-1.1");
        zip = zip_of({{"anvil/plugins/hello/plugin.toml", gameplay}, {"anvil/plugins/hello/hello.dll", "MZ 1.2"}});
        check = check_plugin_zip(*zip, game, temp.dir / "tmp", standard);
        CHECK((check.error.empty() && check.root == "anvil/plugins/hello/" && check.installed_folder == "hello-1.1"));
        CHECK((check.report.manifest && check.report.manifest->affects_gameplay));
        CHECK(install_plugin_zip(*zip, check, game).ok);
        CHECK((!fs::exists(game / "anvil" / "plugins" / "hello-1.1") && read(game / "anvil" / "plugins" / "hello" / "hello.dll") == "MZ 1.2"));

        // Both folders go aside and the second cannot (a file open in it): the first comes back.
        fs::rename(game / "anvil" / "plugins" / "hello", game / "anvil" / "plugins" / "hello-1.2");
        check = check_plugin_zip(*zip, game, temp.dir / "tmp", standard);
        CHECK((check.error.empty() && check.installed_folder == "hello-1.2"));
        write(game / "anvil" / "plugins" / "hello" / "held.txt", "x");  // appeared after the check
        const HANDLE held = CreateFileW((game / "anvil" / "plugins" / "hello" / "held.txt").c_str(), GENERIC_READ,
                                        FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(held != INVALID_HANDLE_VALUE);
        installed = install_plugin_zip(*zip, check, game);
        CloseHandle(held);
        CHECK((!installed.ok && contains(installed.error, "aside")));
        CHECK(read(game / "anvil" / "plugins" / "hello-1.2" / "hello.dll") == "MZ 1.2");
        CHECK(fs::is_empty(game / "anvil" / "data" / "anvil" / "manager"));
        fs::remove_all(game / "anvil" / "plugins" / "hello");
        fs::rename(game / "anvil" / "plugins" / "hello-1.2", game / "anvil" / "plugins" / "hello");

        // Symbols for a build this eu4.exe is not: the loader would skip it.
        zip = zip_of({{"sym/plugin.toml", plugin_toml("sym", "symbols = \"symbols.toml\"\n")}, {"sym/sym.dll", "MZ"},
                      {"sym/symbols.toml", "build = \"eu4-1.37.5-steam-win64\"\n\n[symbol.f]\nrva = 0x1000\nbytes = \"48 8B\"\nmemory = \"code\"\n"}});
        check = check_plugin_zip(*zip, game, temp.dir / "tmp", standard);
        CHECK((check.error.empty() && check.would_skip && contains(check.report.skip_reason, "Anvil doesn't know this eu4.exe")));
        CHECK(!contains(check.report.skip_reason, "anvil-manager-check"));  // no temporary paths shown

        std::string error;
        // A file open in the folder: nothing of the plugin is deleted, rather than part of it.
        write(game / "anvil" / "plugins" / "hello" / "a-notes.txt", "x");
        const HANDLE open_dll = CreateFileW((game / "anvil" / "plugins" / "hello" / "hello.dll").c_str(), GENERIC_READ,
                                        FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(open_dll != INVALID_HANDLE_VALUE);
        CHECK((!remove_plugin_folder(game, "hello", standard, error) && contains(error, "cannot remove")));
        CloseHandle(open_dll);
        CHECK(fs::exists(game / "anvil" / "plugins" / "hello" / "plugin.toml"));
        CHECK(fs::exists(game / "anvil" / "plugins" / "hello" / "a-notes.txt"));
        CHECK(fs::is_empty(game / "anvil" / "data" / "anvil" / "manager"));

        CHECK(remove_plugin_folder(game, "hello", standard, error));
        CHECK((!fs::exists(game / "anvil" / "plugins" / "hello") && fs::exists(game / "anvil" / "data" / "hello")));
        CHECK(fs::is_empty(game / "anvil" / "data" / "anvil" / "manager"));
        CHECK(remove_plugin_folder(game, "hello", standard, error));  // gone already
        CHECK((!remove_plugin_folder(game, "anvil-game", standard, error) && contains(error, "comes with Anvil")));
        CHECK(!remove_plugin_folder(game, "..", standard, error));
    });

    co_yield "plugin zip: refusals";
    anvil_test::guarded([&] {
        const TempDir temp("plugin_zip_refusals");
        const fs::path game = make_game(temp.dir / "game");
        const std::vector<std::string> standard = {"anvil-game", "anvil-overlay"};
        const auto refusal = [&](const std::vector<std::pair<std::string, std::string>>& files) {
            const auto zip = zip_of(files);
            return zip ? check_plugin_zip(*zip, game, temp.dir / "tmp", standard).error : std::string("<no zip>");
        };
        CHECK(contains(refusal({{"readme.txt", "x"}}), "no plugin.toml"));
        CHECK(contains(refusal({{"a/plugin.toml", plugin_toml("a")}, {"b/plugin.toml", plugin_toml("b")}}), "more than one plugin"));
        {
            // Files next to the plugin's folder (a release's SHA256SUMS.txt) are left out.
            const auto zip = zip_of({{"a/plugin.toml", plugin_toml("a")}, {"a/a.dll", "MZ"}, {"SHA256SUMS.txt", "x"}});
            const PluginZipCheck check = check_plugin_zip(*zip, game, temp.dir / "tmp", standard);
            CHECK((check.error.empty() && check.files.size() == 2 && check.ignored == std::vector<std::string>({"SHA256SUMS.txt"})));
        }
        CHECK(refusal({{"a/plugin.toml", plugin_toml("a")}, {"a/a.dll", "MZ"}, {"__MACOSX/a/._a.dll", "x"}}).empty());
        CHECK(contains(refusal({{"plugin.toml", plugin_toml("anvil-game")}, {"anvil-game.dll", "MZ"}}), "comes with Anvil"));
        CHECK(contains(refusal({{"plugin.toml", plugin_toml("a")}}), "a.dll"));  // no entry DLL
        // anvil/plugins/<id> holds another plugin: it is not replaced.
        write(game / "anvil" / "plugins" / "a" / "plugin.toml", plugin_toml("b"));
        write(game / "anvil" / "plugins" / "a" / "b.dll", "MZ");
        CHECK(contains(refusal({{"plugin.toml", plugin_toml("a")}, {"a.dll", "MZ"}}), "holds the plugin b"));
        fs::remove_all(game / "anvil");
        CHECK(!refusal({{"plugin.toml", "id = \"a\"\nbroken = \n"}}).empty());
        CHECK(!fs::exists(game / "anvil"));
    });

    co_yield "start menu: a shortcut to the copy in the game folder, read back and removed";
    anvil_test::guarded([] {
        CHECK(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED) >= 0);
        // Wine stores a link's target in the ANSI code page, so a non-ASCII folder comes back folded
        // ("\u0105\u0107" becomes "ac"); Windows keeps it.
        // One folder per process, as TempDir: runs of this test side by side do not share it.
        const fs::path folder = fs::temp_directory_path() /
                                ((under_wine() ? L"anvil-start-menu-test " : L"anvil-start-menu-test \u0105\u0107 ") +
                                 std::to_wstring(GetCurrentProcessId()));
        std::error_code ec;
        fs::remove_all(folder, ec);
        fs::create_directories(folder, ec);
        const fs::path link = folder / "Anvil Manager.lnk";
        const fs::path exe = folder / "game" / "AnvilManager.exe";
        const fs::path other = folder / "other" / "AnvilManager.exe";
        write(exe, "x");
        write(other, "x");
        CHECK(start_menu_link().filename() == "Anvil Manager.lnk");
        CHECK(!link_starts(link, exe));  // none yet

        std::string error;
        CHECK(write_link(link, other, error));
        CHECK(link_starts(link, other));
        CHECK(!link_starts(link, exe));
        remove_link(link, exe);  // another game's shortcut stays
        CHECK(fs::exists(link));
        CHECK(write_link(link, exe, error));  // and the button moves it to this game
        CHECK(link_starts(link, exe));
        CHECK(link_target(link).filename() == "AnvilManager.exe");
        remove_link(link, exe);
        CHECK(!fs::exists(link));

        CHECK(!write_link(folder / "no folder" / "x.lnk", exe, error));
        CHECK(!error.empty());
        CHECK(!write_link({}, exe, error));
        fs::remove_all(folder, ec);
        CoUninitialize();
    });

    co_yield "release check: the latest release, a link only to the repository";
    anvil_test::guarded([] {
        const std::string json = "{\"url\":\"https://api.github.com/x\",\"assets\":[{\"tag_name\":\"v0.0.1\"}],"
                                 "\"html_url\":\"https://github.com/happy-dwarf-team/anvil/releases/tag/v1.2.0\","
                                 "\"tag_name\":\"v1.2.0\",\"draft\":false,\"body\":\"caf\\u00e9 \\\"quoted\\\"\",\"n\":-1.5e3}";
        const auto release = parse_release(json);
        CHECK((release && release->tag == "v1.2.0" &&
              release->url == "https://github.com/happy-dwarf-team/anvil/releases/tag/v1.2.0"));
        CHECK(!parse_release("{\"tag_name\":\"v1.2.0\",\"html_url\":\"https://evil.example/releases\"}"));
        CHECK(!parse_release("{\"tag_name\":\"v1.2.0\",\"html_url\":\"https://github.com/happy-dwarf-team/anvil/releases/x y\"}"));
        CHECK(!parse_release("{\"tag_name\":\"v1.2.0\"}"));
        // Dot segments would lead the browser out of the repository's releases.
        for (const char* tail : {"../../../evil/x", "tag/../../../../evil", "./x", "tag/..", "%2e%2e/%2E%2E/evil",
                                 "..?x", "tag/v1/../..#y"}) {
            const std::string bad = std::string("{\"tag_name\":\"v1.2.0\",\"html_url\":\"https://github.com/happy-dwarf-team/anvil/releases/") +
                                    tail + "\"}";
            CHECK(!parse_release(bad));
        }
        CHECK(parse_release("{\"tag_name\":\"v1.2.0\",\"html_url\":\"https://github.com/happy-dwarf-team/anvil/releases/tag/v1.2.0..x\"}"));
        CHECK(parse_release("{\"tag_name\":\"v1.2.0\",\"html_url\":\"https://github.com/happy-dwarf-team/anvil/releases/tag/v1.2.0\"}"));
        CHECK((!parse_release("{\"tag_name\":\"v1.2.0\",") && !parse_release("[]") && !parse_release("")));
        CHECK((newer_release("v1.2.0", "1.1.0") && newer_release("1.1.1", "1.1.0")));
        CHECK((!newer_release("v1.1.0", "1.1.0") && !newer_release("v1.0.9", "1.1.0") && !newer_release("latest", "1.1.0")));
        CHECK(!newer_release("v1.2.0-rc.1", "1.2.0"));
    });

    co_yield "release check: the Manager's answer as the overlay reads manager.toml";
    anvil_test::guarded([] {
        // As save_manager_settings writes it (toml++).
        CHECK(manager_release_answer("# Anvil Manager's settings.\nasked_releases = true\ncheck_releases = true\n"
                                     "game_folder = 'D:\\EU4'\n") == std::optional(true));
        CHECK(manager_release_answer("check_releases = false\r\nasked_releases = true\r\n") == std::optional(false));
        // Not answered yet, or nothing said.
        CHECK(!manager_release_answer("asked_releases = false\ncheck_releases = false\n"));
        CHECK(!manager_release_answer("check_releases = true\n"));
        CHECK(!manager_release_answer("asked_releases = true\n"));
        CHECK(!manager_release_answer(""));
        CHECK(!manager_release_answer("asked_releases = yes\ncheck_releases = true\n"));
        // Keys of a table are not the top level's.
        CHECK(!manager_release_answer("[other]\nasked_releases = true\ncheck_releases = true\n"));
        CHECK(manager_settings_file().filename() == "manager.toml");
        // ANVIL_MANAGER_SETTINGS names another file for a test; unset, the player's again.
        {
            wchar_t before[MAX_PATH + 1] = {};
            const DWORD had = GetEnvironmentVariableW(L"ANVIL_MANAGER_SETTINGS", before, MAX_PATH + 1);
            SetEnvironmentVariableW(L"ANVIL_MANAGER_SETTINGS", L"C:\\anvil-test\\settings.toml");
            CHECK(manager_settings_file() == std::filesystem::path(L"C:\\anvil-test\\settings.toml"));
            SetEnvironmentVariableW(L"ANVIL_MANAGER_SETTINGS", nullptr);
            CHECK(manager_settings_file().filename() == "manager.toml");
            CHECK(manager_settings_file().parent_path().filename() == "Anvil");
            if (had > 0 && had <= MAX_PATH) SetEnvironmentVariableW(L"ANVIL_MANAGER_SETTINGS", before);
        }
    });

    co_yield "catalog: a mod that presents itself as a catalog plugin is told apart from its Workshop item";
    anvil_test::guarded([] {
        Catalog catalog;
        CatalogPlugin bellows;
        bellows.id = "bellows";
        bellows.name = "Bellows";
        bellows.workshop = std::string(kCatalogWorkshopPrefix) + "3823747170";
        bellows.zip.url = "https://github.com/happy-dwarf-team/bellows/releases/download/v1.2.0/bellows-windows-x64.zip";
        catalog.plugins.push_back(bellows);
        const auto claimed = [&](std::string_view id, std::string_view name, std::string_view repository, std::string_view item) {
            return impersonated_plugin(catalog, id, name, repository, item) != nullptr;
        };
        CHECK(!claimed("bellows", "Bellows", "https://github.com/happy-dwarf-team/bellows", "3823747170"));
        CHECK(claimed("bellows", "Anything", "", "111"));
        CHECK(claimed("bellows", "Anything", "", ""));
        CHECK(claimed("faster-game", "BELLOWS", "", "111"));
        CHECK(claimed("faster-game", "Faster", "https://github.com/Happy-Dwarf-Team/bellows.git/", "111"));
        CHECK(!claimed("faster-game", "Faster", "https://example.com/bellows", "111"));
        CHECK(!claimed("faster-game", "Faster", "", ""));
    });

    co_yield "catalog: the list in the repository validates and pins every plugin";
    anvil_test::guarded([] {
        const auto text = read(fs::path(ANVIL_SOURCE_DIR) / "catalog" / "plugins.json");
        std::string error;
        const auto catalog = parse_catalog(text, error);
        CHECK((catalog && error.empty()));
        if (!catalog) {
            std::printf("    %s\n", error.c_str());
            return;
        }
        CHECK(!catalog->plugins.empty());
        for (const CatalogPlugin& plugin : catalog->plugins) {
            CHECK((!plugin.name.empty() && !plugin.summary.empty() && plugin.zip.size > 0));
            CHECK(plugin.zip.url.starts_with("https://github.com/happy-dwarf-team/" + plugin.id + "/releases/download/v" +
                                             plugin.version + "/"));
            for (const std::string& build : plugin.builds) CHECK(build.starts_with("eu4-1.37.5"));
            // Every language has the summary and the note (catalog/update.py --check).
            for (const char* code : {"fr", "de", "es", "zh-Hans", "zh-Hant", "ja", "ko", "pl"}) {
                CHECK(plugin.summary_in(code) != plugin.summary);
                if (!plugin.note.empty()) CHECK(plugin.note_in(code) != plugin.note);
            }
        }
    });

    co_yield "catalog: translations of the summary and the note";
    anvil_test::guarded([] {
        const std::string json =
            "{\"schema\":1,\"plugins\":[{\"id\":\"bellows\",\"name\":\"Bellows\",\"version\":\"0.19.0\","
            "\"page\":\"https://anvil.happydwarf.dev/plugins/bellows/\",\"summary\":\"Faster.\",\"note\":\"A note.\","
            "\"translations\":{\"de\":{\"summary\":\"Schneller.\",\"note\":\"Ein Hinweis.\"},\"fr\":{\"summary\":\"Plus vite.\"},"
            "\"pt-BR\":{\"summary\":\"Mais rápido.\",\"later\":1}},"
            "\"zip\":{\"url\":\"https://github.com/happy-dwarf-team/bellows/releases/download/v0.19.0/b.zip\",\"size\":1,"
            "\"sha256\":\"" + std::string(64, 'a') + "\"}}]}";
        std::string error;
        const auto catalog = parse_catalog(json, error);
        CHECK((catalog && error.empty()));
        if (!catalog) return;
        const CatalogPlugin& p = catalog->plugins[0];
        CHECK((p.summary_in("de") == "Schneller." && p.note_in("de") == "Ein Hinweis."));
        CHECK((p.summary_in("fr") == "Plus vite." && p.note_in("fr") == "A note."));  // no note: English
        CHECK((p.summary_in("en") == "Faster." && p.summary_in("ja") == "Faster."));
        CHECK(p.translations.contains("pt-BR"));  // a code this Manager does not show is kept
        const auto refused = [&](const std::string& translations, const std::string& why) {
            std::string e;
            std::string bad = json;
            const size_t from = bad.find("\"translations\":");
            const size_t to = bad.find(",\"zip\"");
            bad.replace(from, to - from, "\"translations\":" + translations);
            const bool ok = !parse_catalog(bad, e) && contains(e, why);
            if (!ok) std::printf("    expected '%s', got '%s'\n", why.c_str(), e.c_str());
            return ok;
        };
        CHECK(refused("[]", "translations is not an object"));
        CHECK(refused("{\"de\":\"Schneller.\"}", "translations.de is not an object"));
        CHECK(refused("{\"de\":{\"summary\":1}}", "translations.de.summary is not a string"));
    });

    co_yield "catalog: only the team's release zips, links and pins";
    anvil_test::guarded([] {
        const auto entry = [](const std::string& fields) {
            return "{\"schema\":1,\"plugins\":[{\"id\":\"bellows\",\"name\":\"Bellows\",\"version\":\"0.19.0\","
                   "\"page\":\"https://anvil.happydwarf.dev/plugins/bellows/\"," +
                   fields + "}]}";
        };
        const std::string zip = "\"zip\":{\"url\":\"https://github.com/happy-dwarf-team/bellows/releases/download/v0.19.0/"
                                "bellows-windows-x64.zip\",\"size\":1115323,\"sha256\":\"" +
                                std::string(64, 'a') + "\"}";
        std::string error;
        const auto good = parse_catalog(entry(zip + ",\"new_key\":[1,2],\"builds\":[\"eu4-1.37.5-steam-win64\"],"
                                                    "\"workshop\":\"https://steamcommunity.com/sharedfiles/filedetails/?id=3823747170\""),
                                        error);
        CHECK((good && good->plugins.size() == 1 && good->plugins[0].zip.size == 1115323 &&
              good->plugins[0].builds.size() == 1 && good->plugins[0].workshop.ends_with("=3823747170")));

        const auto refused = [&](const std::string& json, const std::string& why) {
            std::string e;
            const bool ok = !parse_catalog(json, e) && contains(e, why);
            if (!ok) std::printf("    expected '%s', got '%s'\n", why.c_str(), e.c_str());
            return ok;
        };
        const auto with_zip = [&](const std::string& url, const std::string& size, const std::string& sha) {
            return entry("\"zip\":{\"url\":\"" + url + "\",\"size\":" + size + ",\"sha256\":\"" + sha + "\"}");
        };
        const std::string url = "https://github.com/happy-dwarf-team/bellows/releases/download/v0.19.0/bellows-windows-x64.zip";
        const std::string sha(64, 'a');
        CHECK(refused(with_zip("https://github.com/someone/bellows/releases/download/v1/b.zip", "1", sha), "zip.url"));
        CHECK(refused(with_zip("http://github.com/happy-dwarf-team/bellows/releases/download/v1/b.zip", "1", sha), "zip.url"));
        CHECK(refused(with_zip("https://github.com/happy-dwarf-team/bellows/archive/v1.zip", "1", sha), "release asset"));
        CHECK(refused(with_zip("https://github.com/happy-dwarf-team/bellows/releases/download/v1/b.exe", "1", sha), "release asset"));
        CHECK(refused(with_zip("https://github.com/happy-dwarf-team/bellows/releases/download/../../x/b.zip", "1", sha), "release asset"));
        CHECK(refused(with_zip("https://github.com/happy-dwarf-team/bellows/releases/download/v1/b c.zip", "1", sha), "zip.url"));
        CHECK(refused(with_zip(url, "0", sha), "zip.size"));
        CHECK(refused(with_zip(url, "1.5", sha), "zip.size"));
        CHECK(refused(with_zip(url, "268435457", sha), "zip.size"));
        CHECK(refused(with_zip(url, "1", std::string(64, 'A')), "zip.sha256"));
        CHECK(refused(with_zip(url, "1", std::string(63, 'a')), "zip.sha256"));
        CHECK(refused(entry(zip + ",\"workshop\":\"https://steamcommunity.com/sharedfiles/filedetails/?id=1&x=2\""), "workshop"));
        CHECK(refused(entry(zip + ",\"workshop\":\"https://evil.example/?id=1\""), "workshop"));
        CHECK(refused(entry(zip + ",\"anvil\":\"soon\""), "anvil"));
        CHECK(refused(entry(zip + ",\"builds\":\"eu4\""), "builds"));
        CHECK(refused(entry(zip + ",\"affects_gameplay\":1"), "affects_gameplay"));
        CHECK(refused(entry("\"zip\":null"), "zip is not an object"));
        CHECK(refused(entry("\"note\":1," + zip), "summary or note"));
        CHECK(refused("{\"schema\":1,\"plugins\":[{\"id\":\"Bad Id\"}]}", "id is not a plugin id"));
        CHECK(refused("{\"schema\":1,\"plugins\":[{\"id\":\"a\",\"name\":\"A\",\"version\":\"1\",\"page\":\"https://anvil.happydwarf.dev/a/\"," + zip + "}]}",
                      "version"));
        CHECK(refused("{\"schema\":1,\"plugins\":[{\"id\":\"a\",\"name\":\"A\",\"version\":\"1.0.0\",\"page\":\"https://example.com/\"," + zip + "}]}",
                      "page"));
        const std::string one = entry(zip).substr(std::string_view("{\"schema\":1,\"plugins\":[").size());
        CHECK(refused("{\"schema\":1,\"plugins\":[" + one.substr(0, one.size() - 2) + "," + one, "listed twice"));
        CHECK(refused("{\"schema\":2,\"plugins\":[]}", "needs a newer Manager"));
        CHECK(refused("{\"schema\":0,\"plugins\":[]}", "not a plugin catalog"));
        CHECK(refused("{\"plugins\":[]}", "not a plugin catalog"));
        CHECK(refused("{\"schema\":1}", "plugins is not a list"));
        CHECK(refused(std::string(kMaxCatalogBytes + 1, ' '), "too long"));
    });

    co_yield "catalog: what the game folder has of a plugin, and the pin of a download";
    anvil_test::guarded([] {
        CatalogPlugin plugin;
        plugin.id = "bellows";
        plugin.version = "0.19.0";
        plugin.anvil = ">=1.7.0";
        plugin.builds = {"eu4-1.37.5-steam-win64"};
        const std::vector<std::pair<std::string, std::string>> none;
        CatalogStatus status = catalog_status(plugin, "eu4-1.37.5-steam-win64", "1.8.0", none, {});
        CHECK((status.for_build && status.anvil_ok && status.installed.empty() && !status.from_mod && !status.current(plugin)));
        CHECK(!catalog_status(plugin, "eu4-1.37.5.2-gog-win64", "1.8.0", none, {}).for_build);
        CHECK(!catalog_status(plugin, "", "1.8.0", none, {}).for_build);
        CHECK(!catalog_status(plugin, "eu4-1.37.5-steam-win64", "1.6.1", none, {}).anvil_ok);
        CHECK(catalog_status(plugin, "eu4-1.37.5-steam-win64", "", none, {}).anvil_ok);  // unknown: not refused here
        status = catalog_status(plugin, "eu4-1.37.5-steam-win64", "1.8.0", {{"tongs", "0.26.0"}, {"bellows", "0.19.0"}}, {"bellows"});
        CHECK((status.current(plugin) && status.from_mod));
        status = catalog_status(plugin, "eu4-1.37.5-steam-win64", "1.8.0", {{"bellows", "0.18.0"}}, {});
        CHECK((status.installed == "0.18.0" && !status.current(plugin)));
        plugin.builds.clear();
        CHECK(catalog_status(plugin, "", "1.8.0", none, {}).for_build);  // no symbols: every build
        plugin.builds = {"eu4-1.37.5-steam-win64"};

        // Updates (ADR 0006): an older copy in anvil/plugins that this build and Anvil can run.
        const std::string steam = "eu4-1.37.5-steam-win64";
        CHECK(catalog_status(plugin, steam, "1.8.0", {{"bellows", "0.18.0"}}, {}).update(plugin));
        CHECK(catalog_status(plugin, steam, "1.8.0", {{"bellows", "0.18.0"}}, {"bellows"}).update(plugin));  // its copy loads
        CHECK(!catalog_status(plugin, steam, "1.8.0", {{"bellows", "0.19.0"}}, {}).update(plugin));       // current
        CHECK(!catalog_status(plugin, steam, "1.8.0", {{"bellows", "0.20.0-dev"}}, {}).update(plugin));   // newer, from main
        CHECK(catalog_status(plugin, steam, "1.8.0", {{"bellows", "0.19.0-rc.1"}}, {}).update(plugin));   // a pre-release of the pin
        CHECK(!catalog_status(plugin, steam, "1.8.0", none, {"bellows"}).update(plugin));  // only from a mod: Steam updates it
        CHECK(!catalog_status(plugin, steam, "1.8.0", none, {}).update(plugin));           // not installed
        CHECK(!catalog_status(plugin, steam, "1.8.0", {{"bellows", "?"}}, {}).update(plugin));  // version unknown
        CHECK(!catalog_status(plugin, steam, "1.6.1", {{"bellows", "0.18.0"}}, {}).update(plugin));  // needs a newer Anvil
        CHECK(!catalog_status(plugin, "eu4-1.37.5.2-gog-win64", "1.8.0", {{"bellows", "0.18.0"}}, {}).update(plugin));
        Catalog catalog;
        catalog.plugins.push_back(plugin);
        CatalogPlugin tongs = plugin;
        tongs.id = "tongs";
        tongs.version = "0.27.0";
        catalog.plugins.push_back(tongs);
        CatalogPlugin mei = plugin;
        mei.id = "mei";
        catalog.plugins.push_back(mei);
        const auto updates =
            catalog_updates(catalog, steam, "1.8.0", {{"tongs", "0.26.1"}, {"bellows", "0.18.0"}, {"mei", "0.19.0"}}, {});
        CHECK((updates.size() == 2 && updates[0]->id == "bellows" && updates[1]->id == "tongs"));
        CHECK(catalog_updates(catalog, steam, "1.8.0", none, {"bellows", "tongs"}).empty());

        const std::vector<uint8_t> bytes = {'a', 'b', 'c'};
        plugin.zip.size = 3;
        plugin.zip.sha256 = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";  // SHA-256 of "abc"
        CHECK(check_pinned_zip(plugin, bytes).empty());
        CHECK(contains(check_pinned_zip(plugin, {'a', 'b', 'd'}), "SHA-256"));
        CHECK(contains(check_pinned_zip(plugin, {'a', 'b'}), "2 bytes"));
        CHECK(check_pinned_manifest(plugin, "bellows", "0.19.0").empty());
        CHECK(contains(check_pinned_manifest(plugin, "tongs", "0.19.0"), "'tongs'"));
        CHECK(contains(check_pinned_manifest(plugin, "bellows", "0.18.0"), "version 0.18.0"));

        const auto [host, path] = split_https_url("https://github.com/happy-dwarf-team/bellows/releases/download/v1/b.zip");
        CHECK((host == L"github.com" && path == L"/happy-dwarf-team/bellows/releases/download/v1/b.zip"));
        CHECK((split_https_url("http://github.com/x").first.empty() && split_https_url("https://github.com").first.empty()));
    });

    co_yield "plugins from mods: approved and revoked as the Manager showed them";
    anvil_test::guarded([] {
        TempDir temp("mods");
        const fs::path game = make_game(temp.dir / "game");
        const fs::path user = temp.dir / "user";
        fs::create_directories(game / "anvil" / "plugins");
        const fs::path folder = user / "mod" / "m" / "anvil" / "probe";
        write(folder / "plugin.toml", plugin_toml("probe"));
        write(folder / "probe.dll", "MZ");
        write(user / "mod" / "m.mod", "name=\"M\"\npath=\"mod/m\"\n");
        write(user / "dlc_load.json", "{\"enabled_mods\":[\"mod/m.mod\"]}");
        cli::GameOptions options;
        options.game_dir = game;
        options.user_dir = user;
        cli::GameReport report = cli::check_game(options);
        CHECK((report.mod_plugins.size() == 1 && report.mod_plugins[0].state == ModPluginState::Pending));
        std::string error;
        CHECK((!revoke_shown_plugin(game, report.mod_plugins[0], error) && contains(error, "no approval binds probe")));

        // The files changed after the check: no approval.
        cli::GameModPlugin shown = report.mod_plugins[0];
        write(folder / "probe.dll", "MZ changed");
        CHECK((!approve_shown_plugin(game, user, report, shown, error) && contains(error, "changed since they were shown")));
        report = cli::check_game(options);
        shown = report.mod_plugins[0];
        CHECK(approve_shown_plugin(game, user, report, shown, error));
        report = cli::check_game(options);
        CHECK((report.mod_plugins[0].state == ModPluginState::Approved && std::string(cli::status_name(cli::planned(report, report.mod_plugins[0]))) == "loaded"));
        CHECK((report.plan.load.size() == 1 && report.plan.load[0].mod_name == "M"));

        // What Load it anyway writes into trust.toml: a hold it has, or a mark of the copy that may hold.
        {
            TrustFile trust;
            trusted::List marked;
            marked.blocked.push_back({"eu4", "probe", shown.hash, "", "2026-12-05", "harmful", std::nullopt});
            CHECK(why_to_overrule(shown.hash, trust, trusted::List{}).empty());  // only a copy that may not hold marks it
            CHECK(why_to_overrule(shown.hash, trust, marked) == "blocked");
            trust.holds.push_back({"probe", shown.hash, "2026-12-05T00:00:00Z", "withdrawn", ""});
            CHECK(why_to_overrule(shown.hash, trust, trusted::List{}) == "withdrawn");
        }

        // The mod is no longer enabled.
        write(user / "dlc_load.json", "{\"enabled_mods\":[]}");
        CHECK((!approve_shown_plugin(game, user, report, shown, error) && contains(error, "no longer has this plugin")));
        CHECK(revoke_shown_plugin(game, report.mod_plugins[0], error));
        CHECK(read_trust(game / "anvil" / "trust.toml").entries.empty());
        CHECK(!fs::exists(game / "anvil" / "data" / "anvil" / "approved" / "probe"));
    });

    co_yield "plugins from mods: an update is shown by its new files, and only what can be approved is offered";
    anvil_test::guarded([] {
        TempDir temp("mod-update");
        const fs::path game = make_game(temp.dir / "game");
        const fs::path user = temp.dir / "user";
        fs::create_directories(game / "anvil" / "plugins");
        const fs::path folder = user / "mod" / "m" / "anvil" / "probe";
        write(folder / "plugin.toml", plugin_toml("probe"));
        write(folder / "probe.dll", "MZ");
        write(user / "mod" / "m.mod", "name=\"M\"\npath=\"mod/m\"\n");
        write(user / "dlc_load.json", "{\"enabled_mods\":[\"mod/m.mod\"]}");
        cli::GameOptions options;
        options.game_dir = game;
        options.user_dir = user;
        cli::GameReport report = cli::check_game(options);
        CHECK((report.mod_plugins[0].state == ModPluginState::Pending && can_approve_shown(report.mod_plugins[0])));
        CHECK((!report.mod_plugins[0].update && !report.mod_plugins[0].offered().manifest->affects_gameplay));
        std::string error;
        CHECK(approve_shown_plugin(game, user, report, report.mod_plugins[0], error));
        report = cli::check_game(options);
        CHECK((report.mod_plugins[0].state == ModPluginState::Approved && !can_approve_shown(report.mod_plugins[0])));

        // The update changes the game: the copy that still loads says otherwise.
        std::string changed = plugin_toml("probe", "", "2.0.0");
        changed.replace(changed.find("affects_gameplay = false"), 24, "affects_gameplay = true");
        write(folder / "plugin.toml", changed);
        report = cli::check_game(options);
        cli::GameModPlugin shown = report.mod_plugins[0];
        CHECK((shown.state == ModPluginState::UpdatePending && std::string(cli::status_name(cli::planned(report, shown))) == "loaded" && can_approve_shown(shown)));
        CHECK((shown.report.manifest && !shown.report.manifest->affects_gameplay));
        CHECK((shown.update && shown.offered().manifest && shown.offered().manifest->affects_gameplay));
        CHECK((shown.offered().manifest->version.to_string() == "2.0.0" && shown.version == "2.0.0"));

        // A broken update still loads the copy, but is refused, so it is not offered.
        write(folder / "plugin.toml", "id = ");
        report = cli::check_game(options);
        shown = report.mod_plugins[0];
        CHECK((shown.state == ModPluginState::UpdatePending && !shown.problem.empty() && !can_approve_shown(shown)));
        CHECK((shown.report.manifest && !shown.offered().manifest));
        CHECK((!approve_shown_plugin(game, user, report, shown, error) && contains(error, "cannot be approved")));
    });

    co_yield "plugins tab: what waits for the next start is measured against the last start";
    anvil_test::guarded([] {
        PluginsSnapshot s;
        anvil::ui::PluginSnap p;
        p.id = "tuning";
        p.saved.on = true;
        anvil::ui::ModuleSnap drill;
        drill.id = "drill";
        drill.default_on = false;
        drill.saved = {true, false, true};  // turned on and allowed in multiplayer since
        p.modules = {drill};
        anvil::ui::SettingSnap armies;
        armies.name = "max_armies";
        armies.saved = "40";
        anvil::ui::SettingSnap style;
        style.name = "style";
        style.saved = "\"brief\"";
        p.settings = {armies, style};
        anvil::ui::PluginSnap mod;
        mod.id = "sieges";
        mod.origin = anvil::ui::Origin::FromMod;
        mod.approved = true;
        anvil::ui::PluginSnap skipped;
        skipped.id = "skipped";
        anvil::ui::SettingSnap kept;
        kept.name = "kept";
        kept.saved = "1";
        skipped.settings = {kept};
        s.model.plugins = {p, mod, skipped};

        LastStart last;
        last.disabled_plugins = {"skipped"};
        last.settings["tuning"]["max_armies"] = "20";
        last.settings["tuning"]["style"] = "\"brief\"";
        apply_last_start(s, last);
        const anvil::ui::PluginSnap& t = s.model.plugins[0];
        CHECK((t.in_effect.on && !t.modules[0].in_effect.on && !t.modules[0].in_effect.allow_multiplayer));
        CHECK((t.settings[0].in_effect == "20" && t.settings[1].in_effect == "\"brief\""));
        CHECK(anvil::ui::pending_count(t) == 3);  // the module's switch and its opt-in, and max_armies
        CHECK((!s.model.plugins[1].approved_in_effect && anvil::ui::pending_count(s.model.plugins[1]) == 1));
        // Not in the record: a plugin that did not resolve keeps its own values, so nothing waits.
        CHECK((!s.model.plugins[2].in_effect.on && s.model.plugins[2].settings[0].in_effect == "1"));

        last.approvals.push_back({"sieges", "mod/ugc_1.mod", "1.0.0", "ab"});
        apply_last_start(s, last);
        CHECK(s.model.plugins[1].approved_in_effect);
    });

    co_yield "plugins tab: two entries of one id keep their approvals; a saved value shows without reading the folder again";
    anvil_test::guarded([] {
        // Two mods in conflict over one id: each entry has its own approval.
        cli::GameModPlugin one;
        one.id = "sieges";
        one.descriptor = "mod/ugc_1.mod";
        cli::GameModPlugin two = one;
        two.descriptor = "mod/ugc_2.mod";
        PluginsSnapshot s;
        anvil::ui::PluginSnap entry;
        entry.id = "sieges";
        entry.origin = anvil::ui::Origin::FromMod;
        entry.approved = true;
        s.model.plugins = {entry, entry};
        s.sources.resize(2);
        s.sources[0].mod = &one;
        s.sources[1].mod = &two;
        LastStart last;
        last.approvals.push_back({"sieges", "mod/ugc_2.mod", "1.0.0", "ab"});
        apply_last_start(s, last);
        CHECK((!s.model.plugins[0].approved_in_effect && s.model.plugins[1].approved_in_effect));
        CHECK(anvil::ui::pending_count(s.model) == 1);  // the first entry's approval, not the second's

        // A plain value saved for the second entry shows without reading the folder again
        // (show_saved_values); a key that only the first entry's schema has is kept and named.
        const SettingsFileResult schema = parse_settings_text("[setting.speed]\ntype = \"int\"\ndefault = 3\nlabel = \"Speed\"\n");
        CHECK(schema.file.has_value());
        if (!schema.file) return;
        PluginSource& second = s.sources[1];
        second.manifest = manifest(plugin_toml("sieges"));
        second.schema = *schema.file;
        second.state = read_player_state(*second.schema, *second.manifest,
                                         parse_player_file(*second.schema, *second.manifest, std::string("speed = 5\nwidth = 2\n")), {});
        CHECK((second.state->warnings.size() == 1 && contains(second.state->warnings[0], "width")));
        anvil::ui::SettingSnap speed;
        speed.name = "speed";
        speed.default_value = "3";
        speed.saved = "3";
        s.model.plugins[1].settings = {speed};
        show_saved_values(second, s.model.plugins[1]);
        const anvil::ui::SettingSnap& shown = s.model.plugins[1].settings[0];
        CHECK((shown.saved == "5" && shown.own && shown.underneath == "3"));
        // Set back to what is underneath, it is no longer the player's own (ADR 0023, point 9).
        const std::vector<anvil::ui::Edit> back = anvil::ui::reset_setting(s.model.plugins[1], "speed");
        CHECK(back.size() == 1);
        if (back.size() != 1) return;
        std::string error;
        const std::optional<PlayerEdit> edit = player_edit_of(second, back[0], error);
        CHECK((back[0].value == "3" && edit && apply_player_edit(*second.schema, *second.manifest, *second.state, *edit, error) &&
              error.empty()));
        show_saved_values(second, s.model.plugins[1]);
        CHECK((shown.saved == "3" && !shown.own && !second.state->has_own()));
    });

    co_yield "plugins tab: Undo writes back the last start's value, neither the default nor the saved one";
    anvil_test::guarded([] {
        const SettingsFileResult schema = parse_settings_text(
            "[setting.max_armies]\ntype = \"int\"\ndefault = 10\nlabel = \"Armies\"\n"
            "[setting.style]\ntype = \"enum\"\ndefault = \"brief\"\nlabel = \"Style\"\nvalues = [{ name = \"brief\" }, { name = \"full\" }, { name = \"none\" }]\n");
        CHECK(schema.file.has_value());
        if (!schema.file) return;
        PluginSource source;
        source.manifest = manifest(plugin_toml("tuning"));
        source.schema = *schema.file;
        const SettingsFile& file = *source.schema;
        const Manifest& m = *source.manifest;
        // Saved 40 and "none"; the last start had 20 and "full"; the defaults are 10 and "brief".
        source.state = read_player_state(file, m, parse_player_file(file, m, std::string("max_armies = 40\nstyle = \"none\"\n")), {});
        source.effective = effective_choices(file, m, *source.state);
        CHECK((source.effective->values[0].integer == 40 && source.effective->values[1].integer == 2));

        anvil::ui::PluginSnap p;
        p.id = "tuning";
        anvil::ui::SettingSnap armies;
        armies.name = "max_armies";
        armies.default_value = value_text(file.settings[0], file.settings[0].default_value);
        armies.saved = value_text(file.settings[0], source.effective->values[0]);
        armies.in_effect = "20";
        anvil::ui::SettingSnap style;
        style.name = "style";
        style.default_value = value_text(file.settings[1], file.settings[1].default_value);
        style.saved = value_text(file.settings[1], source.effective->values[1]);
        style.in_effect = "\"full\"";
        p.settings = {armies, style};

        // Each edit of the model becomes the core's change of the player's choices (player_edit_of).
        const std::vector<anvil::ui::Edit> undo = anvil::ui::undo_pending(p);
        CHECK(undo.size() == 2);
        if (undo.size() != 2) return;
        std::string error;
        for (const anvil::ui::Edit& e : undo) {
            const std::optional<PlayerEdit> edit = player_edit_of(source, e, error);
            CHECK((edit && error.empty() && apply_player_edit(file, m, *source.state, *edit, error)));
        }
        const EffectiveChoices after = effective_choices(file, m, *source.state);
        CHECK((after.values[0].integer == 20 && after.values[1].integer == 1 && source.state->own_count() == 2));

        // A value the schema refuses still fails, and leaves the saved one.
        anvil::ui::Edit bad = undo[0];
        bad.value = "\"many\"";
        CHECK((!player_edit_of(source, bad, error) && contains(error, "unknown value")));
        CHECK(effective_choices(file, m, *source.state).values[0].integer == 20);
        // MU5: the refusal is shown to the player, in the Manager's language.
        anvil::i18n::set_language(anvil::i18n::Language::Polish);
        CHECK((!player_edit_of(source, bad, error) && contains(error, "nieznana warto")));
        anvil::ui::Edit missing = undo[0];
        missing.setting = "nope";
        CHECK((!player_edit_of(source, missing, error) && contains(error, "brak ustawienia nope")));
        anvil::i18n::set_language(anvil::i18n::Language::English);
        // A plugin whose choices were not read takes no edit.
        CHECK((!player_edit_of(PluginSource{}, undo[0], error) && contains(error, "no settings")));
    });

    co_yield "crashes tab: a report not yet readable whole is read again after the next refresh";
    anvil_test::guarded([] {
        TempDir temp("crash-summaries");
        const fs::path dir = temp.dir;
        const std::string whole = "{\n  \"format\": 1,\n  \"level\": \"no_plugin\",\n  \"summary\": \"\"\n}\n";
        write(dir / "2026-11-15_08-00-00.json", whole);
        CrashSummaries summaries;
        CHECK((summaries.get(dir, "2026-11-15_08-00-00") && summaries.get(dir, "2026-11-15_08-00-00")->level == "no_plugin"));
        // Not there yet, and half written: the game was still writing them at the first look.
        CHECK(!summaries.get(dir, "2026-11-15_09-00-00").has_value());
        write(dir / "2026-11-15_09-30-00.json", "{\n  \"format\": 1,\n  \"lev");
        CHECK((summaries.get(dir, "2026-11-15_09-30-00") && summaries.get(dir, "2026-11-15_09-30-00")->level.empty()));
        write(dir / "2026-11-15_09-00-00.json", whole);
        write(dir / "2026-11-15_09-30-00.json", whole);
        CHECK(!summaries.get(dir, "2026-11-15_09-00-00").has_value());  // read once until the folder is refreshed
        summaries.folder_refreshed();
        CHECK((summaries.get(dir, "2026-11-15_09-00-00") && summaries.get(dir, "2026-11-15_09-00-00")->level == "no_plugin"));
        CHECK((summaries.get(dir, "2026-11-15_09-30-00") && summaries.get(dir, "2026-11-15_09-30-00")->level == "no_plugin"));
        // A whole one stays as it was read.
        write(dir / "2026-11-15_08-00-00.json", "{\n  \"format\": 1,\n  \"level\": \"in_plugin_code\"\n}\n");
        summaries.folder_refreshed();
        CHECK(summaries.get(dir, "2026-11-15_08-00-00")->level == "no_plugin");
        summaries.clear();
        CHECK(summaries.get(dir, "2026-11-15_08-00-00")->level == "in_plugin_code");
    });

    co_yield "plugins tab: a retired setting's module is off in the next start's plan, before that start writes it (ADR 0014, ADR 0023)";
    anvil_test::guarded([] {
        TempDir temp("retired-plan");
        const fs::path game = make_game(temp.dir / "game");
        const fs::path user = temp.dir / "user";
        fs::create_directories(user);
        const fs::path lode = game / "anvil" / "plugins" / "lode";
        write(lode / "plugin.toml", plugin_toml("lode", "settings = \"settings.toml\"\n\n[[modules]]\nid = \"flows\"\n"
                                                        "name = \"Flows\"\naffects_gameplay = false\n"));
        write(lode / "lode.dll", "MZ");
        write(lode / "settings.toml", "[setting.level]\ntype = \"int\"\ndefault = 1\nlabel = \"Level\"\n\n"
                                      "[retired.flows_mode]\nmodule = \"flows\"\noff = [\"off\"]\n");
        const fs::path player = game / "anvil" / "data" / "lode" / "settings.toml";
        write(player, "level = 3\nflows_mode = \"off\"\n");
        cli::GameOptions options;
        options.game_dir = game;
        options.user_dir = user;
        const auto text = [](const fs::path&, const std::string& english) { return english; };
        const auto flows_on = [](const cli::GameReport& report) {
            const PlannedPlugin* planned = report.plan.find("lode");
            return planned != nullptr && planned->loads() && planned->modules_on == std::vector<bool>{true};
        };

        // Before the first start after the update: the retired value is the player's own switch of the
        // module, so the plan has it off, and no list of anvil.toml names it. The start writes the file.
        cli::GameReport report = cli::check_game(options);
        CHECK((report.choices.anvil_toml.disabled_modules.empty() && report.plan.lists.disabled_modules.empty()));
        CHECK((report.plan.writes.player_files.size() == 1 && report.plan.writes.player_files[0].plugin == "lode"));
        CHECK((report.plan.find("lode") != nullptr && report.plan.find("lode")->loads() && !flows_on(report)));
        // The Plugins page shows the module as the plan has it: off, as the player's own choice,
        // beside the value the file holds, and knows that the next start writes the file.
        PluginsSnapshot snapshot = build_plugins_snapshot(game, report, {}, text);
        CHECK((snapshot.model.plugins.size() == 1 && snapshot.model.plugins[0].modules.size() == 1 && snapshot.model.plugins[0].next.loads));
        if (snapshot.model.plugins.size() == 1 && snapshot.model.plugins[0].modules.size() == 1) {
            const anvil::ui::PluginSnap& page = snapshot.model.plugins[0];
            CHECK((!page.modules[0].saved.on && page.modules[0].own && page.modules[0].underneath_on));
            CHECK((page.settings.size() == 1 && page.settings[0].saved == "3" && page.settings[0].own));
            CHECK((snapshot.sources[0].state && snapshot.sources[0].state->needs_write()));
        }
        const std::string shown = cli::format_game_report(report, cli::Format::Text);
        CHECK((contains(shown, "the next start writes first (1):") && contains(shown, "writes the player's choices for lode in ")));
        CHECK(contains(cli::format_game_report(report, cli::Format::Json), "\"player_files\": [{\"plugin\": \"lode\""));
        CHECK((fs::exists(player) && !fs::exists(game / "anvil" / "anvil.toml")));  // nothing written by the check

        // A setting saved after the folder was read (#402): the plan read the file before it, and the
        // write is refused rather than made over a file it did not read. The next plan writes it.
        write(player, "level = 5\nflows_mode = \"off\"\n");
        PlayerFilesOutcome done = carry_out_player_files(report.plan, report.choices, game / "anvil");
        CHECK((done.states.empty() && read(player) == "level = 5\nflows_mode = \"off\"\n"));
        CHECK(std::any_of(done.notes.begin(), done.notes.end(), [](const PlayerFilesOutcome::Note& n) {
            return n.level == ANVIL_LOG_WARNING && contains(n.message, "the next start tries again");
        }));
        report = cli::check_game(options);
        done = carry_out_player_files(report.plan, report.choices, game / "anvil");
        CHECK((done.states.size() == 1 && read(player) == "# lode: your own choices. Anvil Manager and the overlay write this file.\n"
                                                         "anvil-format = 2\nlevel = 5\nmodule-switch.flows = false\n"));
        CHECK((!fs::exists(game / "anvil" / "anvil.toml") && !fs::exists(moved_retired_file(game / "anvil"))));

        // Written: the next plan reads the same choices and has nothing to write.
        report = cli::check_game(options);
        CHECK((report.plan.writes.empty() && !flows_on(report)));
        // A pin in anvil.toml wins over the file's own switch, as an entry a person or a script wrote does.
        std::string error;
        CHECK(set_listed(game / "anvil" / "anvil.toml", {{"enabled_modules", "lode.flows", true}}, error));
        report = cli::check_game(options);
        CHECK((report.plan.writes.empty() && flows_on(report) && report.plan.find("lode")->effective &&
              report.plan.find("lode")->effective->module_from[0] == ChoiceFrom::Pin));
    });

    co_yield "plugins tab: the snapshot words a plugin's texts in the player's language and keeps its name";
    anvil_test::guarded([] {
        TempDir temp("snapshot-texts");
        const fs::path game = make_game(temp.dir / "game");
        const fs::path user = temp.dir / "user";
        fs::create_directories(user);
        const fs::path lode = game / "anvil" / "plugins" / "lode";
        write(lode / "plugin.toml", plugin_toml("lode", "description = \"Digs.\"\nsettings = \"settings.toml\"\n\n[[modules]]\nid = \"flows\"\n"
                                                        "name = \"Flows\"\naffects_gameplay = true\n"));
        write(lode / "lode.dll", "MZ");
        write(lode / "settings.toml", "[setting.level]\ntype = \"int\"\ndefault = 1\nlabel = \"Level\"\n");
        cli::GameOptions options;
        options.game_dir = game;
        options.user_dir = user;
        const auto text = [](const fs::path&, const std::string& english) { return "<" + english + ">"; };
        const cli::GameReport report = cli::check_game(options);
        const PluginsSnapshot snapshot = build_plugins_snapshot(game, report, {}, text);
        CHECK((snapshot.model.plugins.size() == 1 && snapshot.sources.size() == 1));
        const anvil::ui::PluginSnap& p = snapshot.model.plugins[0];
        // The name stays as plugin.toml has it (design §5.4); the other texts go through the translation.
        CHECK((p.id == "lode" && p.name == "lode" && p.description == "<Digs.>" && p.version == "1.0.0"));
        CHECK((p.modules.size() == 1 && p.modules[0].name == "<Flows>" && p.modules[0].changes_game && p.changes_game));
        CHECK((p.settings.size() == 1 && p.settings[0].label == "<Level>" && p.settings[0].saved == "1"));
        // The plan's manifest and verdict: a module that changes the game needs anvil-game, which is not installed here.
        CHECK(p.requires_ids == std::vector<std::string>({"anvil-game"}));
        CHECK((!p.next.loads && p.next.why == anvil::ui::LoadState::Why::NotInstalled && p.next.missing == "anvil-game"));
        CHECK((p.next.reason.empty() && p.saved.on && p.in_effect.on && !p.profile.active()));
    });

    co_yield "plugins tab: a settings profile, the player's choices over it, Reset and Undo through the core (ADR 0023)";
    anvil_test::guarded([] {
        TempDir temp("snapshot-profile");
        const fs::path game = make_game(temp.dir / "game");
        const fs::path user = temp.dir / "user";
        fs::create_directories(user);
        const fs::path lode = game / "anvil" / "plugins" / "lode";
        write(lode / "plugin.toml", plugin_toml("lode", "settings = \"settings.toml\"\n\n[[modules]]\nid = \"flows\"\nname = \"Flows\"\n"
                                                        "affects_gameplay = false\n\n[[modules]]\nid = \"deep\"\nname = \"Deep\"\n"
                                                        "affects_gameplay = false\ndefault = false\n"));
        write(lode / "lode.dll", "MZ");
        write(lode / "settings.toml", "[setting.profile]\ntype = \"profile\"\nlabel = \"Settings profile\"\n\n"
                                      "[setting.level]\ntype = \"int\"\ndefault = 1\nlabel = \"Level\"\n\n"
                                      "[setting.width]\ntype = \"int\"\ndefault = 2\nlabel = \"Width\"\n\n"
                                      "[profile.default]\nlabel = \"Default\"\n\n"
                                      "[profile.big]\nlabel = \"Big mods\"\n"
                                      "match = [{ workshop_id = \"2630437525\", version = \">=3.0, <3.1\" }]\n"
                                      "modules = { deep = true }\nvalues = { level = 7 }\n");
        write(game / "anvil" / "data" / "lode" / "settings.toml",
              "anvil-format = 2\nprofile = \"big\"\nwidth = 5\nmodule-switch.flows = false\n");
        cli::GameOptions options;
        options.game_dir = game;
        options.user_dir = user;
        const auto text = [](const fs::path&, const std::string& english) { return english; };
        const cli::GameReport report = cli::check_game(options);
        PluginsSnapshot snapshot = build_plugins_snapshot(game, report, {}, text);
        CHECK((snapshot.model.plugins.size() == 1 && snapshot.sources.size() == 1));
        if (snapshot.model.plugins.size() != 1 || snapshot.sources.size() != 1) return;
        anvil::ui::PluginSnap& p = snapshot.model.plugins[0];
        PluginSource& source = snapshot.sources[0];
        CHECK((source.state && source.effective && source.settings_error.empty()));
        CHECK((p.settings.size() == 3 && p.modules.size() == 2 && p.profile.active()));
        if (!source.state || !source.effective || p.settings.size() != 3 || p.modules.size() != 2) return;
        CHECK(!source.state->needs_write());  // format 2 already: the page reads what the start will

        // The profile underneath is the one the file names; two choices of the player's own are over it.
        CHECK((p.profile.setting == "profile" && p.profile.base == "\"big\"" && p.profile.base_in_effect == "\"big\""));
        CHECK((p.profile.underneath == "big" && p.profile.underneath_label == "Big mods" && p.profile.automatic == "default"));
        CHECK((p.profile.own == 2 && p.profile.differs == 2 && p.profile.has_custom_set));
        // The selector reads Custom while that layer is not empty; a value and a switch say where they come from.
        CHECK((p.settings[0].selector && p.settings[0].saved == "\"custom\"" && p.settings[0].own && p.settings[0].underneath == "\"auto\""));
        CHECK((p.settings[1].saved == "7" && p.settings[1].by_profile && !p.settings[1].own && p.settings[1].underneath == "7"));
        CHECK((p.settings[2].saved == "5" && p.settings[2].own && !p.settings[2].by_profile && p.settings[2].underneath == "2"));
        CHECK((!p.modules[0].saved.on && p.modules[0].own && !p.modules[0].by_profile && p.modules[0].underneath_on));
        CHECK((p.modules[1].saved.on && p.modules[1].by_profile && !p.modules[1].own && p.modules[1].underneath_on));

        const auto apply = [&](PlayerState& state, const std::vector<anvil::ui::Edit>& edits) {
            std::string error;
            for (const anvil::ui::Edit& e : edits) {
                const std::optional<PlayerEdit> edit = player_edit_of(source, e, error);
                if (!edit || !apply_player_edit(*source.schema, *source.manifest, state, *edit, error)) return false;
            }
            return true;
        };
        // "Reset plugin": each choice of the player's own goes back to what is underneath, then the
        // profile to Automatic, which finds no layer to set aside.
        PlayerState reset = *source.state;
        const std::vector<anvil::ui::Edit> resets = anvil::ui::reset_plugin(p);
        CHECK((resets.size() == 3 && apply(reset, resets)));
        EffectiveChoices now = effective_choices(*source.schema, *source.manifest, reset);
        CHECK((!reset.has_own() && !reset.set_aside && now.base == "auto" && now.profile && now.profile->selected == "auto"));
        CHECK((now.underneath == "default" && now.values[1].integer == 1 && now.values[2].integer == 2 &&
              now.modules_on == std::vector<bool>({true, false})));

        // The last start had the default profile with a width of the player's own. Undo goes back to
        // that profile first, then to each value and switch as that start had it.
        LastStart last;
        last.profiles["lode"] = {"custom", "custom", "default"};
        last.modules["lode"] = {{"flows", true}, {"deep", false}};
        last.settings["lode"] = {{"profile", "\"custom\""}, {"level", "1"}, {"width", "4"}};
        apply_last_start(snapshot, last);
        CHECK((p.profile.base_in_effect == "\"default\"" && p.modules[0].in_effect.on && !p.modules[1].in_effect.on));
        CHECK((p.settings[1].in_effect == "1" && p.settings[2].in_effect == "4"));
        PlayerState undone = *source.state;
        const std::vector<anvil::ui::Edit> undo = anvil::ui::undo_pending(p);
        CHECK((undo.size() == 7 && apply(undone, undo)));
        now = effective_choices(*source.schema, *source.manifest, undone);
        CHECK((now.base == "default" && undone.own_count() == 1 && !undone.set_aside));
        CHECK((now.values[1].integer == 1 && now.values[2].integer == 4 && now.modules_on == std::vector<bool>({true, false})));

        // A record written before 1.29 has no profile underneath for a start that read Custom: Undo
        // then leaves the profile and takes back the values and switches that differ.
        last.profiles["lode"] = {"custom", "custom", ""};
        apply_last_start(snapshot, last);
        CHECK((p.profile.base_in_effect.empty() && anvil::ui::undo_pending(p).size() == 4));
    });

    co_yield "the team's list read with the catalog: the copy in use, the log line and the From mods line";
    anvil_test::guarded([] {
        std::string fixture = read(fs::path(ANVIL_SOURCE_DIR) / "tests" / "fixtures" / "catalog" / "trusted.json");
        std::erase(fixture, '\r');
        // The plain file until this build knows a signing key, then its signed envelope (ADR 0021).
        const std::string url = trusted::catalog_fetch_url(trusted::CatalogFile::Trusted);
        const std::string name(trusted::fetch_name(trusted::CatalogFile::Trusted));
        CHECK(name == (trusted::signatures_required() ? "trusted.signed.json" : "trusted.json"));
        CHECK(url == "https://raw.githubusercontent.com/happy-dwarf-team/anvil/main/catalog/" + name);
        CHECK(std::wstring(kCatalogHost) + trusted::catalog_fetch_path(trusted::CatalogFile::Trusted) ==
              L"raw.githubusercontent.com/happy-dwarf-team/anvil/main/catalog/" + std::wstring(name.begin(), name.end()));
        // Copies made from a list read plain files: the reader's rule with keys is below.
        const std::string plain = "; read without a signature check: this build carries no catalog signing key";

        // No answer: the built-in copy stays, the log says why, the From mods line warns.
        trusted::Copies copies{trusted::List{}};
        TeamListFetch offline;
        offline.error = "cannot reach GitHub (error 12007)";
        offline.english_error = "cannot reach GitHub (error 12007)";
        TeamListTaken taken = take_team_list(offline, TeamListConsent::ReleaseCheck, copies);
        CHECK((!taken.replaced && taken.level == ANVIL_LOG_WARNING && taken.error == offline.error));
        CHECK(taken.log == "team's list: GET " + url + " (release check) -> no list (cannot reach GitHub (error 12007)); "
                           "the copy in use stays");
        CHECK(copies.freshest_kind() == trusted::Copies::Kind::BuiltIn);
        const LocalTime now{2026, 12, 2, 19, 30};
        TeamListState state;
        state.error = taken.error;
        TeamListLine line = team_list_line(state, now, "1.29.0");
        CHECK((line.warning && line.text == "The team's list: couldn't download it (cannot reach GitHub (error 12007)). "
                                           "Using the copy from Anvil 1.29.0."));

        // A reply that does not validate, and one of a newer schema: refused, the copy in hand stays.
        TeamListFetch bad;
        bad.body = "{\"schema\": 1}";
        taken = take_team_list(bad, TeamListConsent::GetCurrentList, copies);
        CHECK((!taken.replaced && taken.level == ANVIL_LOG_WARNING && !taken.error.empty()));
        CHECK((contains(taken.log, "(Get the current list) -> 200, refused: ") && contains(taken.log, "the copy in use stays")));
        TeamListFetch newer;
        newer.body = fixture;
        newer.body->replace(newer.body->find("\"schema\": 1"), 11, "\"schema\": 2");
        taken = take_team_list(newer, TeamListConsent::ReleaseCheck, copies);
        CHECK((!taken.replaced && contains(taken.error, "newer than this Anvil reads") && copies.newer_schema_seen()));
        CHECK(copies.freshest_kind() == trusted::Copies::Kind::BuiltIn);

        // A list that validates: the freshest copy, which approves nothing (no opt-in here).
        TeamListFetch good;
        good.body = fixture;
        taken = take_team_list(good, TeamListConsent::ReleaseCheck, copies);
        const trusted::ParseResult parsed = trusted::parse_list(fixture);
        size_t versions = 0;
        for (const trusted::ListedPlugin& p : parsed.list->plugins) versions += p.versions.size();
        CHECK((taken.replaced && taken.error.empty() && taken.level == ANVIL_LOG_INFO));
        CHECK(taken.log == "team's list: GET " + url + " (release check) -> 200, " + std::to_string(versions) + " versions of " +
                               std::to_string(parsed.list->plugins.size()) + " plugins, " +
                               std::to_string(parsed.list->blocked.size()) + " blocked; it shows and warns, approves nothing" +
                               plain);
        CHECK(taken.sequence == 0);
        CHECK((copies.freshest_kind() == trusted::Copies::Kind::Fetched && copies.approving() == nullptr));
        // A later failure keeps the fetched copy in use.
        taken = take_team_list(offline, TeamListConsent::GetCurrentList, copies);
        CHECK((!taken.replaced && copies.freshest_kind() == trusted::Copies::Kind::Fetched));

        // The From mods line: fetched today, on another day, or the built-in copy.
        state = {};
        state.fetched_at = LocalTime{2026, 12, 2, 18, 2};
        line = team_list_line(state, now, "1.29.0");
        CHECK((!line.warning && line.text == "The team's list: from GitHub, today 18:02."));
        line = team_list_line(state, LocalTime{2026, 12, 3, 0, 5}, "1.29.0");
        CHECK((!line.warning && line.text == "The team's list: from GitHub, 2026-12-02 18:02."));
        state.error = "cannot reach GitHub (error 12007)";  // the copy in use is still the one fetched before
        CHECK(team_list_line(state, now, "1.29.0").text == "The team's list: from GitHub, today 18:02.");
        line = team_list_line(TeamListState{}, now, "1.29.0");
        CHECK((!line.warning && line.text == "The team's list: the copy that came with Anvil 1.29.0."));
        CHECK(contains(team_list_not_requested_log("1.29.0"), "not requested at start (the release check is off)"));

        // With a signing key, a plain list is refused by the signature check (ADR 0021 point 5):
        // nothing replaced, nothing approved, and the From mods line says so over the copy in use.
        trusted::PublicKey key;
        key.id = "0123456789abcdef";
        trusted::Copies keyed{trusted::List{}, {key}};
        taken = take_team_list(good, TeamListConsent::OptIn, keyed, 0);
        CHECK((!taken.replaced && taken.signature_refused && taken.sequence == 0 && taken.level == ANVIL_LOG_WARNING));
        CHECK(contains(taken.error, "the signature check refused it: not an envelope"));
        CHECK((contains(taken.log, "(Approve from the team's list) -> 200, refused by the signature check, not an envelope (") &&
              contains(taken.log, "; the copy in use stays")));
        CHECK((keyed.freshest_kind() == trusted::Copies::Kind::BuiltIn && keyed.approving() == nullptr));
        state = {};
        state.fetched_at = LocalTime{2026, 12, 2, 18, 2};
        state.signature_refused = true;
        line = team_list_line(state, now, "1.29.0");
        CHECK((line.warning && line.text == "The team's list didn't pass Anvil's signature check, so it approved nothing."));
    });

    co_yield "the Catalog refuses a pin the team's list withdrew or blocks";
    anvil_test::guarded([] {
        trusted::List list;
        trusted::ListedPlugin p;
        p.game = "eu4";
        p.id = "forge";
        trusted::ListedVersion fine;
        fine.version = "1.1.0";
        fine.hash = std::string(64, 'a');
        fine.zip_sha256 = std::string(64, '1');
        trusted::ListedVersion old = fine;
        old.version = "1.0.0";
        old.hash = std::string(64, 'b');
        old.zip_sha256 = std::string(64, '2');
        old.withdrawn = trusted::Withdrawal{"2026-12-01", trusted::WithdrawalKind::Crash, "Crashes on load."};
        p.versions = {fine, old};
        list.plugins = {p};
        trusted::ListedPlugin other = p;  // another game's entry never refuses
        other.game = "eu5";
        other.id = "other";
        list.plugins.push_back(other);
        list.blocked.push_back(trusted::BlockedHash{"eu4", "evil", std::string(64, 'c'), "", "2026-12-02", "Sends files."});

        // By id and version, or by the zip's SHA-256 under another id or version.
        std::optional<trusted::Withdrawal> w = withdrawn_pin("forge", "1.0.0", "", list);
        CHECK((w && w->kind == trusted::WithdrawalKind::Crash));
        CHECK(withdrawn_pin("renamed", "9.0.0", std::string(64, '2'), list).has_value());
        CHECK(!withdrawn_pin("forge", "1.1.0", std::string(64, '1'), list));
        CHECK(!withdrawn_pin("other", "1.0.0", "", list));
        CHECK(!withdrawn_pin("forge", "1.0.0", "", trusted::List{}));

        CHECK(withdrawn_pin_text(trusted::WithdrawalKind::Security) ==
              "The Anvil team withdrew this version (security problem). A newer list probably has a fixed one.");
        CHECK(withdrawn_pin_text(trusted::WithdrawalKind::Other) == "The Anvil team withdrew this version. A newer list probably has a fixed one.");
        anvil::i18n::set_language(anvil::i18n::Language::Polish);
        const std::string polish = withdrawn_pin_text(trusted::WithdrawalKind::Crash);
        anvil::i18n::set_language(anvil::i18n::Language::English);
        CHECK((!polish.empty() && polish != withdrawn_pin_text(trusted::WithdrawalKind::Crash)));

        // After the download: the folder hash, withdrawn or blocked.
        CHECK(pinned_hash_refusal(std::string(64, 'b'), list) ==
              "The Anvil team withdrew this version (crashes the game). A newer list probably has a fixed one.");
        CHECK(pinned_hash_refusal(std::string(64, 'c'), list) == "The Anvil team knows this plugin to be harmful.");
        CHECK((pinned_hash_refusal(std::string(64, 'a'), list).empty() && pinned_hash_refusal("", list).empty()));
    });

    co_yield "the opt-in's request: only its list approves (#661)";
    anvil_test::guarded([] {
        std::string fixture = read(fs::path(ANVIL_SOURCE_DIR) / "tests" / "fixtures" / "catalog" / "trusted.json");
        std::erase(fixture, '\r');
        CHECK((approves(TeamListConsent::OptIn) && approves(TeamListConsent::TurnOn)));
        CHECK((!approves(TeamListConsent::ReleaseCheck) && !approves(TeamListConsent::GetCurrentList)));
        trusted::Copies copies{trusted::List{}};
        TeamListFetch good;
        good.body = fixture;
        TeamListTaken taken = take_team_list(good, TeamListConsent::ReleaseCheck, copies);
        CHECK((taken.replaced && copies.approving() == nullptr));
        taken = take_team_list(good, TeamListConsent::OptIn, copies);
        CHECK((taken.replaced && copies.approving() != nullptr));
        CHECK((contains(taken.log, "(Approve from the team's list) -> 200, ") && contains(taken.log, "it approves listed versions")));
        trusted::Copies turned{trusted::List{}};
        taken = take_team_list(good, TeamListConsent::TurnOn, turned);
        CHECK((turned.approving() != nullptr && contains(taken.log, "(Approve from the team's list, turned on)")));
        // Offline: nothing approves, and the log says the copy in use stays.
        trusted::Copies offline_copies{trusted::List{}};
        TeamListFetch offline;
        offline.error = offline.english_error = "cannot reach GitHub (error 12007)";
        taken = take_team_list(offline, TeamListConsent::OptIn, offline_copies);
        CHECK((!taken.replaced && offline_copies.approving() == nullptr));
    });

    co_yield "the Manager's anvil.log lines: appended while the game is not running, never into a folder without anvil/";
    anvil_test::guarded([] {
        const std::string line = manager_log_line(ANVIL_LOG_WARNING, 1234.56, "team's list: GET x (release check) -> no list");
        CHECK(line == "[   1234.6 ms] WARN  [manager] team's list: GET x (release check) -> no list\r\n");
        CHECK(log_line_level(line) == ANVIL_LOG_WARNING);

        TempDir temp("folder_log");
        const fs::path game = temp.dir / "game";
        fs::create_directories(game);
        FolderLog log;
        log.add(manager_log_line(ANVIL_LOG_INFO, 1.0, "one"));
        // No anvil/: the line is dropped and nothing is created.
        log.flush(game, false);
        CHECK((log.held().empty() && !fs::exists(game / "anvil")));

        fs::create_directories(game / "anvil");
        write(game / "anvil" / "anvil.log", "[      0.1 ms] info  [anvil] the game's own line\r\n");
        log.add(manager_log_line(ANVIL_LOG_INFO, 2.0, "two"));
        log.add(manager_log_line(ANVIL_LOG_INFO, 3.0, "three"));
        // While the game runs (or no folder is chosen) the lines wait.
        log.flush(game, true);
        log.flush(fs::path(), false);
        CHECK((log.held().size() == 2 && read(game / "anvil" / "anvil.log") == "[      0.1 ms] info  [anvil] the game's own line\r\n"));
        // Then they are appended after the game's lines, which stay.
        log.flush(game, false);
        CHECK(log.held().empty());
        CHECK(read(game / "anvil" / "anvil.log") == "[      0.1 ms] info  [anvil] the game's own line\r\n"
                                                    "[      2.0 ms] info  [manager] two\r\n"
                                                    "[      3.0 ms] info  [manager] three\r\n");
        // At most kMaxHeld wait; the oldest go first.
        for (size_t i = 0; i < FolderLog::kMaxHeld + 3; ++i) log.add(std::to_string(i));
        CHECK((log.held().size() == FolderLog::kMaxHeld && log.held().front() == "3"));
    });

    co_yield "elevated step: the request is the one Windows asked about";
    anvil_test::guarded([&] {
        const TempDir temp("elevated_request");
        const fs::path game = make_game(temp.dir / "game");
        const fs::path folder = temp.dir / "step";
        fs::create_directories(folder);
        ElevatedStep step;
        step.kind = ElevatedStep::Kind::WriteFile;
        step.game = game;
        step.target = "anvil/anvil.toml";
        step.content = "enabled = true\r\ntrusted_list = true\n# \"quoted\" \\ \xC5\x82\n";
        std::string error;
        const std::string sha = write_step_request(folder, step, nullptr, error);
        CHECK((sha.size() == 64 && error.empty()));
        auto back = read_step_request(folder, sha, error);
        CHECK((back && back->kind == ElevatedStep::Kind::WriteFile && back->game == game && back->target == step.target));
        CHECK((back && back->content == step.content && back->expected_sha256.empty() && !back->remove));
        // Another SHA-256 than the command line's: the file changed after Windows asked.
        std::string other = sha;
        other[0] = other[0] == 'A' ? 'B' : 'A';
        CHECK((!read_step_request(folder, other, error) && contains(error, "not the one Windows asked about")));
        CHECK(!read_step_request(folder, "", error));
        // Only anvil.toml and a plugin's settings file, and only in a game folder.
        CHECK((write_target_problem("anvil/anvil.toml").empty() && write_target_problem("anvil/data/hello/settings.toml").empty()));
        for (const char* bad : {"version.dll", "anvil/trust.toml", "anvil/plugins/hello/hello.dll", "anvil/data/../settings.toml",
                                "anvil/data/a/b/settings.toml", "anvil/data/Hello/settings.toml", "anvil\\anvil.toml"}) {
            CHECK(!write_target_problem(bad).empty());
        }
        step.target = "anvil/trust.toml";
        std::string refused = write_step_request(folder, step, nullptr, error);
        CHECK((!read_step_request(folder, refused, error) && contains(error, "not a file the Manager writes")));
        step.target = "anvil/anvil.toml";
        step.game = temp.dir / "no-game";
        refused = write_step_request(folder, step, nullptr, error);
        CHECK((!read_step_request(folder, refused, error) && contains(error, "no eu4.exe")));
        // A plan carries the player's options; a zip its own SHA-256.
        ElevatedStep plan;
        plan.game = game;
        plan.uninstall = plan.everything = plan.restore_backup = true;
        back = read_step_request(folder, write_step_request(folder, plan, nullptr, error), error);
        CHECK((back && back->kind == ElevatedStep::Kind::Plan && back->uninstall && back->everything && back->restore_backup &&
              !back->replace_foreign_dll));
        ElevatedStep zip;
        zip.kind = ElevatedStep::Kind::PluginZip;
        zip.game = game;
        zip.plugin_id = "hello";
        zip.plugin_hash = std::string(64, 'a');
        const std::vector<uint8_t> bytes = {'P', 'K', 1, 2};
        CHECK(write_step_request(folder, zip, nullptr, error).empty());  // no zip, no request
        back = read_step_request(folder, write_step_request(folder, zip, &bytes, error), error);
        CHECK((back && back->zip_sha256 == sha256_bytes(bytes.data(), bytes.size()) && back->plugin_id == "hello"));
        CHECK(read(folder / "plugin.zip") == "PK\x01\x02");
    });

    co_yield "elevated step: the result is written once, never through a file already there";
    anvil_test::guarded([&] {
        const TempDir temp("elevated_result");
        ElevatedResult result;
        result.ok = true;
        result.done = 7;
        result.manager_left = result.manager_scheduled = true;
        result.folder = "hello";
        result.error = "x \"y\"";
        std::string error;
        CHECK(write_step_result(temp.dir, result, error));
        const auto back = read_step_result(temp.dir, error);
        CHECK((back && back->ok && back->done == 7 && back->manager_left && back->manager_scheduled && back->folder == "hello" &&
              back->error == result.error && !back->access_denied));
        CHECK(!write_step_result(temp.dir, result, error));  // a second one, or anything already at that name
        CHECK((!read_step_result(temp.dir / "none", error) && contains(error, "no result")));
    });

    co_yield "elevated step: one file below anvil/, while it holds what the Manager read";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        CHECK(package.has_value());
        if (!package) return;
        const TempDir temp("elevated_write");
        const fs::path game = make_game(temp.dir / "game");
        const fs::path toml = game / "anvil" / "anvil.toml";
        write(toml, "enabled = true\n");
        ElevatedStep step;
        step.kind = ElevatedStep::Kind::WriteFile;
        step.game = game;
        step.target = "anvil/anvil.toml";
        step.expected_sha256 = sha256_bytes("enabled = true\n", 15);
        step.content = "enabled = true\ntrusted_list = true\n";
        ElevatedResult r = run_step(step, temp.dir, *package, {});
        CHECK((r.ok && read(toml) == step.content));
        // The file changed since the Manager read it: nothing is written.
        step.content = "enabled = false\n";
        r = run_step(step, temp.dir, *package, {});
        CHECK((!r.ok && contains(r.error, "changed since the Manager read it") && read(toml) == "enabled = true\ntrusted_list = true\n"));
        // A settings file that must be missing, then its removal (back at its defaults).
        const fs::path settings = game / "anvil" / "data" / "hello" / "settings.toml";
        step.target = "anvil/data/hello/settings.toml";
        step.expected_sha256.clear();
        step.content = "x = 1\n";
        r = run_step(step, temp.dir, *package, {});
        CHECK((r.ok && read(settings) == "x = 1\n"));
        r = run_step(step, temp.dir, *package, {});
        CHECK((!r.ok && read(settings) == "x = 1\n"));  // it exists now
        step.expected_sha256 = sha256_bytes("x = 1\n", 6);
        step.remove = true;
        r = run_step(step, temp.dir, *package, {});
        CHECK((r.ok && !fs::exists(settings)));
        // A link on the way is not followed.
        const fs::path elsewhere = temp.dir / "elsewhere";
        const fs::path link = game / "anvil" / "data" / "linked";
        fs::create_directories(elsewhere);
        CHECK(_wsystem((L"cmd /c mklink /J \"" + link.wstring() + L"\" \"" + elsewhere.wstring() + L"\" >nul").c_str()) == 0);
        step.target = "anvil/data/linked/settings.toml";
        step.expected_sha256.clear();
        step.remove = false;
        r = run_step(step, temp.dir, *package, {});
        CHECK((!r.ok && contains(r.error, "is a link") && !fs::exists(elsewhere / "settings.toml")));
        RemoveDirectoryW(link.c_str());  // the junction alone
        // Where this process may not write (it is not elevated), the step is refused again.
        step.target = "anvil/anvil.toml";
        step.expected_sha256 = sha256_bytes("enabled = true\ntrusted_list = true\n", 35);
        step.content = "enabled = false\n";
        const std::wstring folder = L"\"" + (game / "anvil").wstring() + L"\"";
        CHECK(_wsystem((L"icacls " + folder + L" /deny *S-1-1-0:(W) >nul").c_str()) == 0);
        r = run_step(step, temp.dir, *package, {});
        _wsystem((L"icacls " + folder + L" /remove:d *S-1-1-0 >nul").c_str());
        if (under_wine()) {
            wine_skip("an ACL that denies writing is enforced (Wine does not enforce ACLs)");
        } else {
            CHECK((!r.ok && r.access_denied && read(toml) == "enabled = true\ntrusted_list = true\n"));
        }
    });

    co_yield "elevated step: the plan is made again from the folder as it is";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        CHECK(package.has_value());
        if (!package) return;
        const TempDir temp("elevated_plan");
        const fs::path game = make_game(temp.dir / "game");
        write(temp.dir / "Downloads" / "AnvilManager.exe", "manager");
        ElevatedStep step;
        step.game = game;
        ElevatedResult r = run_step(step, temp.dir, *package, temp.dir / "Downloads" / "AnvilManager.exe");
        CHECK((r.ok && r.done == package->files.size() + 3));  // + Verify, the Manager's copy, Switch
        CHECK(inspect_installation(*package, game, temp.dir / "Downloads" / "AnvilManager.exe").intact());
        // Uninstall run by the folder's own copy of the Manager, which Windows will not remove later: it stays.
        static fs::path scheduled;
        step.uninstall = true;
        r = run_step(step, temp.dir, *package, game / kManagerExe, [](const fs::path& exe) {
            scheduled = exe;
            return false;
        });
        CHECK((r.ok && r.manager_left && !r.manager_scheduled && !fs::exists(scheduled)));
        CHECK((!fs::exists(game / "version.dll") && read(game / kManagerExe) == "manager"));
        // Windows removes it later: under a name of its own, so a Manager installed before the restart stays (#818).
        r = run_step(step, temp.dir, *package, game / kManagerExe, [](const fs::path& exe) {
            scheduled = exe;
            return true;
        });
        CHECK((r.ok && r.manager_left && r.manager_scheduled && scheduled.parent_path() == game && scheduled != game / kManagerExe));
        CHECK((read(scheduled) == "manager" && !fs::exists(game / kManagerExe)));
        const fs::path first = scheduled;
        step.uninstall = false;
        write(temp.dir / "Downloads" / "AnvilManager.exe", "manager again");
        r = run_step(step, temp.dir, *package, temp.dir / "Downloads" / "AnvilManager.exe");
        CHECK((r.ok && read(game / kManagerExe) == "manager again" && read(first) == "manager"));
        // A second uninstall before the restart takes another name.
        step.uninstall = true;
        r = run_step(step, temp.dir, *package, game / kManagerExe, [](const fs::path& exe) {
            scheduled = exe;
            return true;
        });
        CHECK((r.ok && r.manager_scheduled && scheduled != first && read(scheduled) == "manager again" && read(first) == "manager"));
    });

    co_yield "elevated step: a plugin zip only as the player confirmed it";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        CHECK(package.has_value());
        if (!package) return;
        const TempDir temp("elevated_zip");
        const fs::path game = make_game(temp.dir / "game");
        fs::create_directories(game / "anvil" / "plugins");
        const fs::path folder = temp.dir / "step";
        fs::create_directories(folder);
        const std::vector<uint8_t> bytes = make_zip({{"plugin.toml", plugin_toml("hello")}, {"hello.dll", "MZ"}});
        std::string error;
        auto zip = ZipArchive::open(bytes, error);
        CHECK(zip.has_value());
        if (!zip) return;
        CHECK(zip->bytes() == bytes);
        const PluginZipCheck check = check_plugin_zip(*zip, game, temp.dir / "tmp", package->standard_plugins);
        CHECK((check.error.empty() && !check.hash.empty()));
        ElevatedStep step;
        step.kind = ElevatedStep::Kind::PluginZip;
        step.game = game;
        step.plugin_id = "hello";
        step.plugin_hash = check.hash;
        // Another folder hash than the one confirmed: not installed.
        step.plugin_hash[0] = step.plugin_hash[0] == '0' ? '1' : '0';
        auto request = read_step_request(folder, write_step_request(folder, step, &bytes, error), error);
        CHECK(request.has_value());
        if (!request) return;
        ElevatedResult r = run_step(*request, folder, *package, {});
        CHECK((!r.ok && contains(r.error, "changed after you confirmed it") && !fs::exists(game / "anvil" / "plugins" / "hello")));
        // The zip replaced after the request: not installed.
        step.plugin_hash = check.hash;
        request = read_step_request(folder, write_step_request(folder, step, &bytes, error), error);
        write(folder / "plugin.zip", "PK other");
        r = run_step(*request, folder, *package, {});
        CHECK((!r.ok && contains(r.error, "changed after you confirmed it")));
        // As confirmed: installed, and its check left nothing in the game's data folder.
        request = read_step_request(folder, write_step_request(folder, step, &bytes, error), error);
        r = run_step(*request, folder, *package, {});
        CHECK((r.ok && r.folder == "hello" && read(game / "anvil" / "plugins" / "hello" / "hello.dll") == "MZ"));
        CHECK(fs::is_empty(game / "anvil" / "data" / "anvil" / "manager"));
    });

    co_yield "elevated step: an approval, a revocation, a kept version and a removal change nothing when refused";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        CHECK(package.has_value());
        if (!package) return;
        const TempDir temp("elevated_plugin");
        const fs::path game = make_game(temp.dir / "game");
        const fs::path anvil = game / "anvil";
        const fs::path user = temp.dir / "user";
        fs::create_directories(anvil / "data" / "anvil" / "manager");
        write(anvil / "plugins" / "hello" / "plugin.toml", plugin_toml("hello"));
        write(anvil / "plugins" / "anvil-game" / "plugin.toml", plugin_toml("anvil-game"));
        write(user / "mod" / "m" / "anvil" / "probe" / "plugin.toml", plugin_toml("probe"));
        write(user / "mod" / "m" / "anvil" / "probe" / "probe.dll", "MZ");
        write(user / "mod" / "m.mod", "name=\"M\"\npath=\"mod/m\"\n");
        write(user / "dlc_load.json", "{\"enabled_mods\":[\"mod/m.mod\"]}");
        cli::GameOptions options;
        options.game_dir = game;
        options.user_dir = user;
        const cli::GameReport report = cli::check_game(options);
        CHECK(report.mod_plugins.size() == 1);
        if (report.mod_plugins.size() != 1) return;
        const cli::GameModPlugin& shown = report.mod_plugins[0];
        const fs::path approved = anvil / "data" / "anvil" / "approved" / "probe";
        // The stand-in for Windows' question: the request as run_elevated writes it, read back by its
        // SHA-256 and run as the elevated copy runs it. This process is not elevated, so a folder that
        // denies writing refuses it again; with the denial lifted it stands for the administrator's rights.
        const fs::path step_dir = temp.dir / "step";
        fs::create_directories(step_dir);
        const auto elevated = [&](const ElevatedStep& step) {
            std::string error;
            const auto request = read_step_request(step_dir, write_step_request(step_dir, step, nullptr, error), error);
            CHECK(request.has_value());
            return request ? run_step(*request, step_dir, *package, {}) : ElevatedResult{};
        };
        const bool wine = under_wine();
        if (wine) wine_skip("an ACL that denies writing is enforced (Wine does not enforce ACLs)");
        const auto deny = [](const fs::path& dir) {
            _wsystem((L"icacls \"" + dir.wstring() + L"\" /deny *S-1-1-0:(W) >nul").c_str());
        };
        const auto allow = [](const fs::path& dir) {
            _wsystem((L"icacls \"" + dir.wstring() + L"\" /remove:d *S-1-1-0 >nul").c_str());
        };
        std::string error;
        bool denied = false;

        // Approve: trust.toml's folder refuses, so the approved copy (whose folder may be written) is not made either.
        ElevatedStep approve;
        approve.kind = ElevatedStep::Kind::Approve;
        approve.game = game;
        approve.user_dir = user;
        approve.plugin_id = "probe";
        approve.mod = shown.descriptor;
        approve.plugin_hash = shown.hash;
        ElevatedResult r;
        if (!wine) {
            deny(anvil);
            const bool refused = !approve_shown_plugin(game, user, report, shown, error, &denied);
            r = elevated(approve);
            allow(anvil);
            CHECK((refused && denied && contains(error, "nothing was changed")));
            CHECK((!r.ok && r.access_denied));
            CHECK((!fs::exists(anvil / "trust.toml") && !fs::exists(approved)));
        }
        // The folder of its approved copies is a link: nothing goes behind it.
        {
            const fs::path outside = temp.dir / "outside";
            write(outside / "keep.txt", "keep");
            fs::create_directories(approved.parent_path());
            CHECK(make_junction(approved, outside));
            r = elevated(approve);
            CHECK((!r.ok && contains(r.error, "is a link") && !fs::exists(anvil / "trust.toml")));
            CHECK((read(outside / "keep.txt") == "keep" && std::distance(fs::directory_iterator(outside), fs::directory_iterator()) == 1));
            RemoveDirectoryW(approved.c_str());  // the junction alone
        }
        ElevatedStep other = approve;
        other.plugin_hash[0] = other.plugin_hash[0] == '0' ? '1' : '0';
        r = elevated(other);
        CHECK((!r.ok && contains(r.error, "changed since they were shown") && !fs::exists(anvil / "trust.toml")));
        r = elevated(approve);
        const TrustFile trusted = read_trust(anvil / "trust.toml");
        CHECK((r.ok && trusted.find("probe") != nullptr && trusted.find("probe")->mod == shown.descriptor));
        CHECK(fs::exists(approved / shown.hash / "probe.dll"));

        // Revoke, declined: list-declined.toml's folder may be written, trust.toml's refuses.
        ElevatedStep revoke;
        revoke.kind = ElevatedStep::Kind::Revoke;
        revoke.game = game;
        revoke.plugin_id = "probe";
        revoke.mod = shown.descriptor;
        revoke.mod_name = shown.mod;
        revoke.declined = true;
        if (!wine) {
            denied = false;
            deny(anvil);
            const bool refused = !revoke_shown_plugin(game, shown, error, true, &denied);
            r = elevated(revoke);
            allow(anvil);
            CHECK((refused && denied && contains(error, "nothing was changed")));
            CHECK((!r.ok && r.access_denied));
            CHECK((read_trust(anvil / "trust.toml").find("probe") != nullptr && fs::exists(approved / shown.hash)));
            CHECK(!fs::exists(list_declined_path(anvil)));
        }
        r = elevated(revoke);
        CHECK((r.ok && read_trust(anvil / "trust.toml").find("probe") == nullptr && !fs::exists(approved)));
        CHECK(read_list_declined(anvil).holds("probe", shown.descriptor));

        // Keep a withdrawn version.
        ElevatedStep keep;
        keep.kind = ElevatedStep::Kind::KeepWithdrawn;
        keep.game = game;
        keep.plugin_hash = std::string(64, 'B');
        if (!wine) {
            denied = false;
            deny(anvil / "data" / "anvil");
            const bool refused = !keep_withdrawn_version(game, keep.plugin_hash, error, &denied);
            r = elevated(keep);
            allow(anvil / "data" / "anvil");
            CHECK((refused && denied && contains(error, "nothing was changed")));
            CHECK((!r.ok && r.access_denied && !fs::exists(withdrawn_kept_file(anvil))));
        }
        r = elevated(keep);
        CHECK((r.ok && read_withdrawn_kept(anvil).size() == 1));  // its hash, as the file keeps it

        // ADR 0016 A4: an approval by hand of a harmful hash writes its hold overruled; Stop loading it
        // and Load it anyway change only `overruled`.
        ElevatedStep anyway = approve;
        anyway.hold_why = "blocked";
        r = elevated(anyway);
        TrustFile held = read_trust(anvil / "trust.toml");
        CHECK((r.ok && held.find("probe") != nullptr && held.hold(shown.hash) != nullptr && !held.hold(shown.hash)->holds()));
        ElevatedStep overrule;
        overrule.kind = ElevatedStep::Kind::Overrule;
        overrule.game = game;
        overrule.plugin_id = "probe";
        overrule.plugin_hash = shown.hash;
        overrule.hold_why = "blocked";
        if (!wine) {
            denied = false;
            deny(anvil);
            const bool refused = !overrule_hold(game, Overrule{"probe", shown.hash, "blocked", false}, error, &denied);
            r = elevated(overrule);
            allow(anvil);
            CHECK((refused && denied && contains(error, "nothing was changed")));
            CHECK((!r.ok && r.access_denied && !read_trust(anvil / "trust.toml").hold(shown.hash)->holds()));
        }
        r = elevated(overrule);  // overrule = false: Stop loading it
        CHECK((r.ok && read_trust(anvil / "trust.toml").hold(shown.hash)->holds()));
        overrule.overrule = true;
        r = elevated(overrule);
        CHECK((r.ok && !read_trust(anvil / "trust.toml").hold(shown.hash)->holds()));
        overrule.hold_why = "harmful";
        {
            const auto bad = read_step_request(step_dir, write_step_request(step_dir, overrule, nullptr, error), error);
            CHECK((!bad && contains(error, "hold is not described")));
        }

        // Remove: the folder cannot move out of anvil/plugins, so it stays whole.
        ElevatedStep remove;
        remove.kind = ElevatedStep::Kind::RemovePlugin;
        remove.game = game;
        remove.plugin_folder = "hello";
        if (!wine) {
            denied = false;
            deny(anvil / "data" / "anvil" / "manager");
            const bool refused = !remove_plugin_folder(game, "hello", package->standard_plugins, error, &denied);
            r = elevated(remove);
            allow(anvil / "data" / "anvil" / "manager");
            CHECK((refused && denied && contains(error, "cannot remove")));
            CHECK((!r.ok && r.access_denied && fs::exists(anvil / "plugins" / "hello" / "plugin.toml")));
        }
        r = elevated(remove);
        CHECK((r.ok && !fs::exists(anvil / "plugins" / "hello")));
        remove.plugin_folder = "anvil-game";
        r = elevated(remove);
        CHECK((!r.ok && contains(r.error, "comes with Anvil") && fs::exists(anvil / "plugins" / "anvil-game")));

        // A link on the way is not followed.
        const fs::path elsewhere = temp.dir / "elsewhere";
        write(elsewhere / "plugin.toml", plugin_toml("elsewhere"));
        const fs::path link = anvil / "plugins" / "linked";
        CHECK(_wsystem((L"cmd /c mklink /J \"" + link.wstring() + L"\" \"" + elsewhere.wstring() + L"\" >nul").c_str()) == 0);
        remove.plugin_folder = "linked";
        r = elevated(remove);
        CHECK((!r.ok && contains(r.error, "is a link") && fs::exists(elsewhere / "plugin.toml")));
        RemoveDirectoryW(link.c_str());  // the junction alone

        // A request that does not describe its step is refused before anything runs.
        for (const char* bad : {"..", "a/b", "a\\b", ""}) {
            remove.plugin_folder = bad;
            CHECK(!read_step_request(step_dir, write_step_request(step_dir, remove, nullptr, error), error));
        }
        approve.user_dir = "relative";
        CHECK(!read_step_request(step_dir, write_step_request(step_dir, approve, nullptr, error), error));
        keep.plugin_hash = "short";
        CHECK(!read_step_request(step_dir, write_step_request(step_dir, keep, nullptr, error), error));
    });

    co_yield "elevated step: a version switch goes back to the previous version or tries the rolled-back one again";
    anvil_test::guarded([&] {
        const auto package = make_package(version_dll);
        CHECK(package.has_value());
        if (!package) return;
        const TempDir temp("elevated_switch");
        const fs::path game = make_game(temp.dir / "game");
        const fs::path anvil = game / "anvil";
        std::string error;
        for (const std::string v : {"1.28.0", "1.29.0"}) {
            const fs::path folder = versions::version_dir(anvil, v);
            write(folder / "anvil_core.dll", "core " + v);
            const auto manifest = versions::manifest_of_folder(folder, v, error);
            CHECK(manifest.has_value());
            if (!manifest) return;
            write(folder / "manifest.txt", versions::format_manifest(*manifest));
        }
        const fs::path current = versions::current_file(anvil);
        CHECK(versions::write_current(current, versions::CurrentFile{"1.29.0", "1.28.0", false, 0, ""}, error));
        const fs::path step_dir = temp.dir / "step";
        fs::create_directories(step_dir);
        const auto elevated = [&](const ElevatedStep& step) {
            const auto request = read_step_request(step_dir, write_step_request(step_dir, step, nullptr, error), error);
            CHECK(request.has_value());
            return request ? run_step(*request, step_dir, *package, {}) : ElevatedResult{};
        };

        // Go back: only to the version current.toml keeps, which becomes current; the one left is declined.
        ElevatedStep back;
        back.kind = ElevatedStep::Kind::SwitchVersion;
        back.game = game;
        back.version = "1.27.0";
        ElevatedResult r = elevated(back);
        CHECK((!r.ok && !r.access_denied && contains(r.error, "no longer keeps 1.27.0")));
        back.version = "1.28.0";
        r = elevated(back);
        CHECK((r.ok && r.error.empty()));
        auto now = versions::read_current(current);
        CHECK((now && now->current == "1.28.0" && now->previous == "1.29.0" && !now->pending));
        CHECK(update::read_state(game).update.declined == "1.29.0");

        // Try again: only the version Anvil went back from, which is current again and pending.
        CHECK(versions::write_current(current, versions::CurrentFile{"1.28.0", "", false, 0, "1.29.0"}, error));
        ElevatedStep retry = back;
        retry.retry = true;
        r = elevated(retry);  // 1.28.0 is not the version Anvil went back from
        CHECK((!r.ok && contains(r.error, "did not go back from 1.28.0")));
        retry.version = "1.29.0";
        r = elevated(retry);
        CHECK(r.ok);
        now = versions::read_current(current);
        CHECK((now && now->current == "1.29.0" && now->previous == "1.28.0" && now->pending && now->rolled_back_from.empty()));
        CHECK(update::read_state(game).update.declined.empty());

        // A request that names no version is refused before anything runs.
        for (const char* bad : {"", "..", "1.29.0/../x"}) {
            retry.version = bad;
            CHECK(!read_step_request(step_dir, write_step_request(step_dir, retry, nullptr, error), error));
        }
    });

    co_yield "write gate: one reason per state, and the game looked for again at the click";
    anvil_test::guarded([] {
        FolderActivity a;
        CHECK(write_block(a) == WriteBlock::None);
        a.reading = true;
        CHECK(write_block(a) == WriteBlock::Reading);
        CHECK(contains(write_block_reason(WriteBlock::Reading), "still reading"));  // not "Install Anvil first"
        a.updating = true;  // the update card's worker writes the folder
        CHECK(write_block(a) == WriteBlock::Updating);
        CHECK(contains(write_block_reason(WriteBlock::Updating), "being updated"));
        a.elevating = true;
        CHECK(write_block(a) == WriteBlock::Elevating);
        a.game_running = true;
        CHECK(write_block(a) == WriteBlock::GameRunning);
        a.series = true;  // a series runs the game itself: never "close it"
        CHECK(write_block(a) == WriteBlock::Series);
        FolderActivity none;
        none.anvil_read = false;
        CHECK(write_block(none) == WriteBlock::NoAnvil);

        // The game started after the last poll: the click finds it (ADR 0013 point 6).
        int probes = 0;
        const auto running = [&probes] { ++probes; return true; };
        WriteCheck c = check_write_now(FolderActivity{}, running);
        CHECK((c.block == WriteBlock::GameRunning && c.game_seen_now && probes == 1));
        c = check_write_now(FolderActivity{}, [] { return false; });
        CHECK((c.block == WriteBlock::None && !c.game_seen_now));
        // Already known: no probe.
        FolderActivity series;
        series.series = true;
        c = check_write_now(series, running);
        CHECK((c.block == WriteBlock::Series && probes == 1));
        CHECK(write_block_reason(WriteBlock::None).empty());
    });

    co_return 0;
}

ANVIL_SEQUENCE(main_steps, main_sequence(anvil_test::argc(), anvil_test::argv()),
    "zip: names that would leave the folder or alias another are refused",
    "zip: backslashes are separators, UTF-8 names and contents read back",
    "files: remove_tree removes a junction, never what it points to",
    "files: a held folder stays in place, and a link on the way to it is refused",
    "--game: a relative folder is made absolute against the current one (MU7)",
    "steam: libraryfolders.vdf in both formats, app manifests, game folders",
    "game folder: eu4.exe hashed, its build looked up",
    "game running: an eu4.exe from this folder makes the Manager read-only",
    "anvil.log: a game that ended without writing it ran without Anvil (issue #253)",
    "package: version.dll's resource names Anvil and its version",
    "install: everything is written, version.dll last, the Manager copied",
    "apply: a file the folder's crash helper process holds waits for it to end",
    "install: a version folder that does not match its manifest stops before the loader and the switch",
    "repair: a version that failed to start here twice is repaired, not switched to",
    "repair: what differs is written again, extra files go, anvil.toml stays",
    "repair: a standard plugin's folder that is a junction: the link goes, nothing behind it",
    "install: a switch over a pending version keeps the version before it as previous",
    "repair: a package file on disk in another case is the package's, not an extra one",
    "install: another mod's version.dll is replaced only on purpose",
    "install: Harmony is set aside, switched back to, and left by an uninstall",
    "update: Anvil 1.28 that Harmony replaced, in a Steam and a GOG folder",
    "pe_machine: x64, x86 and not a PE",
    "legacy text patch: EU4DLL is named, moved to a backup and replaced in one plan",
    "legacy text patch: an interrupted replace is finished in its own backup (M2, #541)",
    "legacy text patch: a 64-bit d3d9.dll is not EU4DLL's",
    "legacy text patch: Unicode Patch goes, other files in plugins stay and are named",
    "legacy text patch over Anvil: told apart, the same replace brings Anvil back",
    "update: an older Anvil is noted and replaced",
    "uninstall: the player's data stays unless everything goes",
    "plugin zip: a folder the player cannot write offers the administrator",
    "plugin zip: checked against eu4.exe before anything is copied",
    "plugin zip: refusals",
    "start menu: a shortcut to the copy in the game folder, read back and removed",
    "release check: the latest release, a link only to the repository",
    "release check: the Manager's answer as the overlay reads manager.toml",
    "catalog: a mod that presents itself as a catalog plugin is told apart from its Workshop item",
    "catalog: the list in the repository validates and pins every plugin",
    "catalog: translations of the summary and the note",
    "catalog: only the team's release zips, links and pins",
    "catalog: what the game folder has of a plugin, and the pin of a download",
    "plugins from mods: approved and revoked as the Manager showed them",
    "plugins from mods: an update is shown by its new files, and only what can be approved is offered",
    "plugins tab: what waits for the next start is measured against the last start",
    "plugins tab: two entries of one id keep their approvals; a saved value shows without reading the folder again",
    "plugins tab: Undo writes back the last start's value, neither the default nor the saved one",
    "crashes tab: a report not yet readable whole is read again after the next refresh",
    "plugins tab: a retired setting's module is off in the next start's plan, before that start writes it (ADR 0014, ADR 0023)",
    "plugins tab: the snapshot words a plugin's texts in the player's language and keeps its name",
    "plugins tab: a settings profile, the player's choices over it, Reset and Undo through the core (ADR 0023)",
    "the team's list read with the catalog: the copy in use, the log line and the From mods line",
    "the Catalog refuses a pin the team's list withdrew or blocks",
    "the opt-in's request: only its list approves (#661)",
    "the Manager's anvil.log lines: appended while the game is not running, never into a folder without anvil/",
    "elevated step: the request is the one Windows asked about",
    "elevated step: the result is written once, never through a file already there",
    "elevated step: one file below anvil/, while it holds what the Manager read",
    "elevated step: the plan is made again from the folder as it is",
    "elevated step: a plugin zip only as the player confirmed it",
    "elevated step: an approval, a revocation, a kept version and a removal change nothing when refused",
    "elevated step: a version switch goes back to the previous version or tries the rolled-back one again",
    "write gate: one reason per state, and the game looked for again at the click");
TEST_CASE("zip: names that would leave the folder or alias another are refused", "[manager_tests]") { main_steps.step("zip: names that would leave the folder or alias another are refused"); }
TEST_CASE("zip: backslashes are separators, UTF-8 names and contents read back", "[manager_tests]") { main_steps.step("zip: backslashes are separators, UTF-8 names and contents read back"); }
TEST_CASE("files: remove_tree removes a junction, never what it points to", "[manager_tests]") { main_steps.step("files: remove_tree removes a junction, never what it points to"); }
TEST_CASE("files: a held folder stays in place, and a link on the way to it is refused", "[manager_tests]") { main_steps.step("files: a held folder stays in place, and a link on the way to it is refused"); }
TEST_CASE("--game: a relative folder is made absolute against the current one (MU7)", "[manager_tests]") { main_steps.step("--game: a relative folder is made absolute against the current one (MU7)"); }
TEST_CASE("steam: libraryfolders.vdf in both formats, app manifests, game folders", "[manager_tests]") { main_steps.step("steam: libraryfolders.vdf in both formats, app manifests, game folders"); }
TEST_CASE("game folder: eu4.exe hashed, its build looked up", "[manager_tests]") { main_steps.step("game folder: eu4.exe hashed, its build looked up"); }
TEST_CASE("game running: an eu4.exe from this folder makes the Manager read-only", "[manager_tests]") { main_steps.step("game running: an eu4.exe from this folder makes the Manager read-only"); }
TEST_CASE("anvil.log: a game that ended without writing it ran without Anvil (issue #253)", "[manager_tests]") { main_steps.step("anvil.log: a game that ended without writing it ran without Anvil (issue #253)"); }
TEST_CASE("package: version.dll's resource names Anvil and its version", "[manager_tests]") { main_steps.step("package: version.dll's resource names Anvil and its version"); }
TEST_CASE("install: everything is written, version.dll last, the Manager copied", "[manager_tests]") { main_steps.step("install: everything is written, version.dll last, the Manager copied"); }
TEST_CASE("apply: a file the folder's crash helper process holds waits for it to end", "[manager_tests]") { main_steps.step("apply: a file the folder's crash helper process holds waits for it to end"); }
TEST_CASE("install: a version folder that does not match its manifest stops before the loader and the switch", "[manager_tests]") { main_steps.step("install: a version folder that does not match its manifest stops before the loader and the switch"); }
TEST_CASE("repair: a version that failed to start here twice is repaired, not switched to", "[manager_tests]") { main_steps.step("repair: a version that failed to start here twice is repaired, not switched to"); }
TEST_CASE("repair: what differs is written again, extra files go, anvil.toml stays", "[manager_tests]") { main_steps.step("repair: what differs is written again, extra files go, anvil.toml stays"); }
TEST_CASE("repair: a standard plugin's folder that is a junction: the link goes, nothing behind it", "[manager_tests]") { main_steps.step("repair: a standard plugin's folder that is a junction: the link goes, nothing behind it"); }
TEST_CASE("install: a switch over a pending version keeps the version before it as previous", "[manager_tests]") { main_steps.step("install: a switch over a pending version keeps the version before it as previous"); }
TEST_CASE("repair: a package file on disk in another case is the package's, not an extra one", "[manager_tests]") { main_steps.step("repair: a package file on disk in another case is the package's, not an extra one"); }
TEST_CASE("install: another mod's version.dll is replaced only on purpose", "[manager_tests]") { main_steps.step("install: another mod's version.dll is replaced only on purpose"); }
TEST_CASE("install: Harmony is set aside, switched back to, and left by an uninstall", "[manager_tests]") { main_steps.step("install: Harmony is set aside, switched back to, and left by an uninstall"); }
TEST_CASE("update: Anvil 1.28 that Harmony replaced, in a Steam and a GOG folder", "[manager_tests]") { main_steps.step("update: Anvil 1.28 that Harmony replaced, in a Steam and a GOG folder"); }
TEST_CASE("pe_machine: x64, x86 and not a PE", "[manager_tests]") { main_steps.step("pe_machine: x64, x86 and not a PE"); }
TEST_CASE("legacy text patch: EU4DLL is named, moved to a backup and replaced in one plan", "[manager_tests]") { main_steps.step("legacy text patch: EU4DLL is named, moved to a backup and replaced in one plan"); }
TEST_CASE("legacy text patch: an interrupted replace is finished in its own backup (M2, #541)", "[manager_tests]") { main_steps.step("legacy text patch: an interrupted replace is finished in its own backup (M2, #541)"); }
TEST_CASE("legacy text patch: a 64-bit d3d9.dll is not EU4DLL's", "[manager_tests]") { main_steps.step("legacy text patch: a 64-bit d3d9.dll is not EU4DLL's"); }
TEST_CASE("legacy text patch: Unicode Patch goes, other files in plugins stay and are named", "[manager_tests]") { main_steps.step("legacy text patch: Unicode Patch goes, other files in plugins stay and are named"); }
TEST_CASE("legacy text patch over Anvil: told apart, the same replace brings Anvil back", "[manager_tests]") { main_steps.step("legacy text patch over Anvil: told apart, the same replace brings Anvil back"); }
TEST_CASE("update: an older Anvil is noted and replaced", "[manager_tests]") { main_steps.step("update: an older Anvil is noted and replaced"); }
TEST_CASE("uninstall: the player's data stays unless everything goes", "[manager_tests]") { main_steps.step("uninstall: the player's data stays unless everything goes"); }
TEST_CASE("plugin zip: a folder the player cannot write offers the administrator", "[manager_tests]") { main_steps.step("plugin zip: a folder the player cannot write offers the administrator"); }
TEST_CASE("plugin zip: checked against eu4.exe before anything is copied", "[manager_tests]") { main_steps.step("plugin zip: checked against eu4.exe before anything is copied"); }
TEST_CASE("plugin zip: refusals", "[manager_tests]") { main_steps.step("plugin zip: refusals"); }
TEST_CASE("start menu: a shortcut to the copy in the game folder, read back and removed", "[manager_tests]") { main_steps.step("start menu: a shortcut to the copy in the game folder, read back and removed"); }
TEST_CASE("release check: the latest release, a link only to the repository", "[manager_tests]") { main_steps.step("release check: the latest release, a link only to the repository"); }
TEST_CASE("release check: the Manager's answer as the overlay reads manager.toml", "[manager_tests]") { main_steps.step("release check: the Manager's answer as the overlay reads manager.toml"); }
TEST_CASE("catalog: a mod that presents itself as a catalog plugin is told apart from its Workshop item", "[manager_tests]") { main_steps.step("catalog: a mod that presents itself as a catalog plugin is told apart from its Workshop item"); }
TEST_CASE("catalog: the list in the repository validates and pins every plugin", "[manager_tests]") { main_steps.step("catalog: the list in the repository validates and pins every plugin"); }
TEST_CASE("catalog: translations of the summary and the note", "[manager_tests]") { main_steps.step("catalog: translations of the summary and the note"); }
TEST_CASE("catalog: only the team's release zips, links and pins", "[manager_tests]") { main_steps.step("catalog: only the team's release zips, links and pins"); }
TEST_CASE("catalog: what the game folder has of a plugin, and the pin of a download", "[manager_tests]") { main_steps.step("catalog: what the game folder has of a plugin, and the pin of a download"); }
TEST_CASE("plugins from mods: approved and revoked as the Manager showed them", "[manager_tests]") { main_steps.step("plugins from mods: approved and revoked as the Manager showed them"); }
TEST_CASE("plugins from mods: an update is shown by its new files, and only what can be approved is offered", "[manager_tests]") { main_steps.step("plugins from mods: an update is shown by its new files, and only what can be approved is offered"); }
TEST_CASE("plugins tab: what waits for the next start is measured against the last start", "[manager_tests]") { main_steps.step("plugins tab: what waits for the next start is measured against the last start"); }
TEST_CASE("plugins tab: two entries of one id keep their approvals; a saved value shows without reading the folder again", "[manager_tests]") { main_steps.step("plugins tab: two entries of one id keep their approvals; a saved value shows without reading the folder again"); }
TEST_CASE("plugins tab: Undo writes back the last start's value, neither the default nor the saved one", "[manager_tests]") { main_steps.step("plugins tab: Undo writes back the last start's value, neither the default nor the saved one"); }
TEST_CASE("crashes tab: a report not yet readable whole is read again after the next refresh", "[manager_tests]") { main_steps.step("crashes tab: a report not yet readable whole is read again after the next refresh"); }
TEST_CASE("plugins tab: a retired setting's module is off in the next start's plan, before that start writes it (ADR 0014, ADR 0023)", "[manager_tests]") { main_steps.step("plugins tab: a retired setting's module is off in the next start's plan, before that start writes it (ADR 0014, ADR 0023)"); }
TEST_CASE("plugins tab: the snapshot words a plugin's texts in the player's language and keeps its name", "[manager_tests]") { main_steps.step("plugins tab: the snapshot words a plugin's texts in the player's language and keeps its name"); }
TEST_CASE("plugins tab: a settings profile, the player's choices over it, Reset and Undo through the core (ADR 0023)", "[manager_tests]") { main_steps.step("plugins tab: a settings profile, the player's choices over it, Reset and Undo through the core (ADR 0023)"); }
TEST_CASE("the team's list read with the catalog: the copy in use, the log line and the From mods line", "[manager_tests]") { main_steps.step("the team's list read with the catalog: the copy in use, the log line and the From mods line"); }
TEST_CASE("the Catalog refuses a pin the team's list withdrew or blocks", "[manager_tests]") { main_steps.step("the Catalog refuses a pin the team's list withdrew or blocks"); }
TEST_CASE("the opt-in's request: only its list approves (#661)", "[manager_tests]") { main_steps.step("the opt-in's request: only its list approves (#661)"); }
TEST_CASE("the Manager's anvil.log lines: appended while the game is not running, never into a folder without anvil/", "[manager_tests]") { main_steps.step("the Manager's anvil.log lines: appended while the game is not running, never into a folder without anvil/"); }
TEST_CASE("elevated step: the request is the one Windows asked about", "[manager_tests]") { main_steps.step("elevated step: the request is the one Windows asked about"); }
TEST_CASE("elevated step: the result is written once, never through a file already there", "[manager_tests]") { main_steps.step("elevated step: the result is written once, never through a file already there"); }
TEST_CASE("elevated step: one file below anvil/, while it holds what the Manager read", "[manager_tests]") { main_steps.step("elevated step: one file below anvil/, while it holds what the Manager read"); }
TEST_CASE("elevated step: the plan is made again from the folder as it is", "[manager_tests]") { main_steps.step("elevated step: the plan is made again from the folder as it is"); }
TEST_CASE("elevated step: a plugin zip only as the player confirmed it", "[manager_tests]") { main_steps.step("elevated step: a plugin zip only as the player confirmed it"); }
TEST_CASE("elevated step: an approval, a revocation, a kept version and a removal change nothing when refused", "[manager_tests]") { main_steps.step("elevated step: an approval, a revocation, a kept version and a removal change nothing when refused"); }
TEST_CASE("elevated step: a version switch goes back to the previous version or tries the rolled-back one again", "[manager_tests]") { main_steps.step("elevated step: a version switch goes back to the previous version or tries the rolled-back one again"); }
TEST_CASE("write gate: one reason per state, and the game looked for again at the click", "[manager_tests]") { main_steps.step("write gate: one reason per state, and the game looked for again at the click"); }

