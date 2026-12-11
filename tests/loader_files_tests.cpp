// The version.dll files Anvil and EU4 Harmony keep in one game folder (design
// §2): whose a file is, and the switch between the two.
#include "core/loader_files.hpp"
#include "core/versions.hpp"

#include <catch2/catch_test_macros.hpp>

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace {

using namespace anvil::loaders;
namespace fs = std::filesystem;

struct Game {
    fs::path dir;
    Game() {
        dir = fs::temp_directory_path() / ("anvil_loader_files_tests_" + std::to_string(GetCurrentProcessId()) + "_" +
                                           std::to_string(GetTickCount64()));
        fs::create_directories(dir);
    }
    ~Game() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void put(const char* dll, const char* name) const {
        fs::copy_file(dll, dir / name, fs::copy_options::overwrite_existing);
    }
    void text(const char* name) const { std::ofstream(dir / name) << "not a DLL"; }
    bool has(const char* name) const { return fs::exists(dir / name); }
    std::optional<Loader> whose(const char* name) const { return loader_of(dir / name); }
};

}  // namespace

TEST_CASE("loader files: whose a version.dll is", "[loader_files]") {
    const Game game;
    CHECK_FALSE(game.whose("version.dll"));
    game.text("version.dll");
    CHECK_FALSE(game.whose("version.dll"));
    game.put(ANVIL_VERSION_DLL, "version.dll");
    CHECK(game.whose("version.dll") == Loader::Anvil);
    game.put(ANVIL_FAKE_HARMONY, "version.dll");
    CHECK(game.whose("version.dll") == Loader::Harmony);
    wchar_t system[MAX_PATH] = {};
    GetSystemDirectoryW(system, MAX_PATH);
    CHECK_FALSE(loader_of(fs::path(system) / L"version.dll"));  // a ProductName, but neither's
}

TEST_CASE("loader files: parked only when the file is that loader's", "[loader_files]") {
    const Game game;
    CHECK_FALSE(parked(game.dir, Loader::Harmony));
    game.text("version.dll.harmony");
    CHECK_FALSE(parked(game.dir, Loader::Harmony));
    game.put(ANVIL_VERSION_DLL, "version.dll.harmony");
    CHECK_FALSE(parked(game.dir, Loader::Harmony));
    game.put(ANVIL_FAKE_HARMONY, "version.dll.harmony");
    CHECK(parked(game.dir, Loader::Harmony));
    CHECK_FALSE(parked(game.dir, Loader::Anvil));
}

TEST_CASE("loader files: a switch there and back", "[loader_files]") {
    const Game game;
    game.put(ANVIL_VERSION_DLL, "version.dll");
    game.put(ANVIL_FAKE_HARMONY, "version.dll.harmony");
    SwitchResult r = switch_to(game.dir, Loader::Harmony);
    INFO(r.error);
    REQUIRE(r.ok);
    CHECK(game.whose("version.dll") == Loader::Harmony);
    CHECK(parked(game.dir, Loader::Anvil));
    CHECK_FALSE(game.has("version.dll.harmony"));
    // Twice: the second finds nothing to do and changes nothing.
    r = switch_to(game.dir, Loader::Harmony);
    CHECK_FALSE(r.ok);
    CHECK(game.whose("version.dll") == Loader::Harmony);
    REQUIRE(switch_to(game.dir, Loader::Anvil).ok);
    CHECK(game.whose("version.dll") == Loader::Anvil);
    CHECK(parked(game.dir, Loader::Harmony));
    CHECK_FALSE(game.has("version.dll.anvil"));
}

TEST_CASE("loader files: an older parked file of its own is replaced, another mod's refuses the switch", "[loader_files]") {
    const Game game;
    game.put(ANVIL_VERSION_DLL, "version.dll");
    game.put(ANVIL_FAKE_HARMONY, "version.dll.harmony");
    game.text("version.dll.anvil");
    const SwitchResult r = switch_to(game.dir, Loader::Harmony);
    CHECK_FALSE(r.ok);
    CHECK_FALSE(r.denied);
    CHECK(game.whose("version.dll") == Loader::Anvil);
    CHECK(parked(game.dir, Loader::Harmony));
    game.put(ANVIL_VERSION_DLL, "version.dll.anvil");
    CHECK(switch_to(game.dir, Loader::Harmony).ok);
    CHECK(parked(game.dir, Loader::Anvil));
}

TEST_CASE("loader files: a switch needs both loaders' files", "[loader_files]") {
    const Game game;
    game.put(ANVIL_VERSION_DLL, "version.dll");
    CHECK_FALSE(switch_to(game.dir, Loader::Harmony).ok);  // Harmony is not there
    game.put(ANVIL_FAKE_HARMONY, "version.dll.harmony");
    game.text("version.dll");
    CHECK_FALSE(switch_to(game.dir, Loader::Harmony).ok);  // version.dll is another mod's
    CHECK(game.has("version.dll"));
    CHECK(parked(game.dir, Loader::Harmony));
}

TEST_CASE("loader files: the running game's version.dll is switched, as Windows renames a loaded DLL", "[loader_files]") {
    const Game game;
    game.put(ANVIL_VERSION_DLL, "version.dll");
    game.put(ANVIL_FAKE_HARMONY, "version.dll.harmony");
    const HMODULE loaded = LoadLibraryExW((game.dir / "version.dll").c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    REQUIRE(loaded != nullptr);
    const SwitchResult r = switch_to(game.dir, Loader::Harmony);
    INFO(r.error);
    CHECK(r.ok);
    CHECK(game.whose("version.dll") == Loader::Harmony);
    FreeLibrary(loaded);
}

TEST_CASE("loader files: a second rename that fails puts the first back", "[loader_files]") {
    const Game game;
    game.put(ANVIL_VERSION_DLL, "version.dll");
    game.put(ANVIL_FAKE_HARMONY, "version.dll.harmony");
    // Held without FILE_SHARE_DELETE: Windows refuses its rename.
    const HANDLE held = CreateFileW((game.dir / "version.dll.harmony").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, 0, nullptr);
    REQUIRE(held != INVALID_HANDLE_VALUE);
    const SwitchResult r = switch_to(game.dir, Loader::Harmony);
    CHECK_FALSE(r.ok);
    CHECK(r.code == ERROR_SHARING_VIOLATION);
    CloseHandle(held);
    CHECK(game.whose("version.dll") == Loader::Anvil);
    CHECK(parked(game.dir, Loader::Harmony));
    CHECK_FALSE(game.has("version.dll.anvil"));
}
