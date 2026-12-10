// The loader end to end (ADR 0026): a made-up game folder with
// loader_probe.exe in the place of eu4.exe, the built version.dll next to it
// and version folders holding copies of the built anvil_core.dll. Each case
// runs the probe (ANVIL_ANY_EXE=1) and reads which core it loaded,
// current.toml and anvil.log. No game is needed or touched.
// Usage: anvil_loader_tests <version.dll> <anvil_core.dll> <loader_probe.exe>
#include "core/versions.hpp"
#include "harness.hpp"

#include <catch2/catch_test_macros.hpp>

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace {

using namespace anvil::versions;
namespace fs = std::filesystem;

fs::path arg(int i) { return fs::absolute(anvil_test::argv()[i]); }

void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string read(const fs::path& path) {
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

struct Game {
    fs::path dir, anvil;
    Game() {
        dir = fs::temp_directory_path() /
              ("anvil_loader_tests_" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(GetTickCount64()));
        anvil = dir / "anvil";
        fs::create_directories(dir);
        fs::copy_file(arg(1), dir / "version.dll");
        fs::copy_file(arg(3), dir / "loader_probe.exe");
    }
    ~Game() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void version(const std::string& v) const {
        const fs::path folder = version_dir(anvil, v);
        fs::create_directories(folder);
        fs::copy_file(arg(2), folder / "anvil_core.dll");
        std::string error;
        const auto m = manifest_of_folder(folder, v, error);
        REQUIRE(m);
        write(folder / "manifest.txt", format_manifest(*m));
    }
    void current(const CurrentFile& f) const {
        std::string error;
        REQUIRE(write_current(current_file(anvil), f, error));
    }
    // Runs the probe; its output.
    std::string run() const {
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE read_end = nullptr, write_end = nullptr;
        REQUIRE(CreatePipe(&read_end, &write_end, &sa, 0));
        SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = write_end;
        si.hStdError = write_end;
        PROCESS_INFORMATION pi{};
        std::wstring command = L"\"" + (dir / "loader_probe.exe").wstring() + L"\"";
        SetEnvironmentVariableW(L"ANVIL_ANY_EXE", L"1");
        const BOOL started = CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, 0, nullptr,
                                            dir.c_str(), &si, &pi);
        SetEnvironmentVariableW(L"ANVIL_ANY_EXE", nullptr);
        CloseHandle(write_end);
        REQUIRE(started);
        std::string out;
        char buffer[4096];
        DWORD n = 0;
        while (ReadFile(read_end, buffer, sizeof(buffer), &n, nullptr) && n > 0) out.append(buffer, n);
        WaitForSingleObject(pi.hProcess, 60000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        CloseHandle(read_end);
        return out;
    }
    std::string log() const { return read(anvil / "anvil.log"); }
};

}  // namespace

TEST_CASE("loader: starts the core of current.toml's version", "[loader]") {
    Game g;
    g.version("1.29.0");
    g.version("1.28.0");
    g.current(CurrentFile{"1.29.0", "1.28.0", false, 0, ""});
    const std::string out = g.run();
    INFO(out << g.log());
    CHECK(contains(out, "version_info_size"));  // the proxy still forwards
    CHECK(contains(out, "versions\\1.29.0\\anvil_core.dll"));
    CHECK(contains(g.log(), "version folder: anvil/versions/1.29.0"));
}

TEST_CASE("loader: without current.toml it starts the newest folder and writes it down", "[loader]") {
    Game g;
    g.version("1.28.0");
    g.version("1.29.0");
    const std::string out = g.run();
    INFO(out << g.log());
    CHECK(contains(out, "versions\\1.29.0\\anvil_core.dll"));
    const auto current = read_current(current_file(g.anvil));
    REQUIRE(current);
    CHECK(current->current == "1.29.0");
}

TEST_CASE("loader: counts a new version's starts, and goes back after two that failed", "[loader]") {
    Game g;
    g.version("1.28.0");
    g.version("1.29.0");
    g.current(CurrentFile{"1.29.0", "1.28.0", true, 0, ""});
    // The probe never reaches the main menu: each start counts as failed.
    CHECK(contains(g.run(), "versions\\1.29.0\\"));
    CHECK(read_current(current_file(g.anvil))->pending_starts == 1);
    CHECK(contains(g.run(), "versions\\1.29.0\\"));
    CHECK(read_current(current_file(g.anvil))->pending_starts == 2);
    const std::string out = g.run();
    INFO(out << g.log());
    CHECK(contains(out, "versions\\1.28.0\\anvil_core.dll"));
    const auto current = read_current(current_file(g.anvil));
    REQUIRE(current);
    CHECK(current->current == "1.28.0");
    CHECK(current->rolled_back_from == "1.29.0");
    CHECK_FALSE(current->pending);
    CHECK(contains(g.log(), "did not reach the main menu in two starts; back on 1.28.0"));
}

TEST_CASE("loader: leaves a version the team withdrew for the previous one", "[loader]") {
    Game g;
    g.version("1.28.0");
    g.version("1.29.0");
    g.current(CurrentFile{"1.29.0", "1.28.0", false, 0, ""});
    std::string error;
    REQUIRE(record_withdrawn(g.anvil, {7, {"1.29.0"}}, error));

    SECTION("a good previous version") {
        const std::string out = g.run();
        INFO(out << g.log());
        CHECK(contains(out, "versions\\1.28.0\\anvil_core.dll"));
        CHECK(contains(g.log(), "Anvil 1.29.0 was withdrawn by the Anvil team; back on 1.28.0"));
        const auto current = read_current(current_file(g.anvil));
        REQUIRE(current);
        CHECK(current->current == "1.28.0");
        CHECK(current->rolled_back_from == "1.29.0");
        CHECK_FALSE(current->pending);
        CHECK(contains(g.run(), "versions\\1.28.0\\anvil_core.dll"));
    }
    SECTION("a previous version that fails the check: current stays") {
        {
            std::ofstream out(version_dir(g.anvil, "1.28.0") / "anvil_core.dll", std::ios::binary | std::ios::app);
            out << "x";
        }
        const std::string out = g.run();
        INFO(out << g.log());
        CHECK(contains(out, "versions\\1.29.0\\anvil_core.dll"));
        CHECK(contains(g.log(), "the Anvil team withdrew Anvil 1.29.0, but it stays: Anvil 1.28.0 cannot start"));
        CHECK(read_current(current_file(g.anvil))->current == "1.29.0");
    }
    SECTION("no previous version: current stays") {
        g.current(CurrentFile{"1.29.0", "", false, 0, ""});
        const std::string out = g.run();
        INFO(out << g.log());
        CHECK(contains(out, "versions\\1.29.0\\anvil_core.dll"));
        CHECK(read_current(current_file(g.anvil))->current == "1.29.0");
    }
    SECTION("a current.toml it cannot replace: the previous version, for each start anew") {
        const fs::path file = current_file(g.anvil);
        REQUIRE(SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_READONLY));
        const std::string first = g.run(), second = g.run();
        INFO(first << g.log());
        CHECK(contains(first, "versions\\1.28.0\\anvil_core.dll"));
        CHECK(contains(second, "versions\\1.28.0\\anvil_core.dll"));
        CHECK(contains(g.log(), "cannot write anvil/versions/current.toml"));
        CHECK(read_current(file)->current == "1.29.0");
        SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_NORMAL);
    }
}

TEST_CASE("loader: a version whose core differs from its manifest does not start", "[loader]") {
    Game g;
    g.version("1.29.0");
    g.current(CurrentFile{"1.29.0", "", false, 0, ""});
    {
        std::ofstream out(version_dir(g.anvil, "1.29.0") / "anvil_core.dll", std::ios::binary | std::ios::app);
        out << "x";
    }
    const std::string out = g.run();
    INFO(out << g.log());
    CHECK(contains(out, "core (none)"));
    CHECK(contains(g.log(), "Anvil did not start"));
    CHECK(contains(g.log(), "anvil_core.dll has another size than manifest.txt says"));
}

TEST_CASE("loader: without anvil/ it is a pure proxy and writes nothing", "[loader]") {
    Game g;
    const std::string out = g.run();
    CHECK(contains(out, "core (none)"));
    CHECK(contains(out, "version_info_size"));
    CHECK_FALSE(fs::exists(g.anvil));
}

TEST_CASE("loader: the development layout starts anvil_core.dll next to version.dll, in the layout before", "[loader]") {
    Game g;
    fs::create_directories(g.anvil / "plugins");
    fs::copy_file(arg(2), g.dir / "anvil_core.dll");
    const std::string out = g.run();
    INFO(out << g.log());
    CHECK(contains(out, "version_info_size"));
    CHECK(contains(out, "\\anvil_core.dll"));
    CHECK_FALSE(contains(out, "core (none)"));
    CHECK_FALSE(contains(g.log(), "version folder:"));
    CHECK_FALSE(fs::exists(g.anvil / "versions"));
    // With anvil/versions there, the version folders decide: the copy next to version.dll is not used.
    fs::create_directories(g.anvil / "versions");
    const std::string none = g.run();
    CHECK(contains(none, "core (none)"));
    CHECK(contains(g.log(), "Anvil did not start"));
}
