// The Manager's own update (ADR 0026 point 14, tools/manager/src/self_update.hpp):
// the pinned AnvilManager.exe takes the running copy's place, or starts from
// where it was downloaded, and the old copy goes after the new one starts.
#include "core/versions.hpp"
#include "self_update.hpp"

#include <catch2/catch_test_macros.hpp>

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace anvil::manager;
namespace fs = std::filesystem;

namespace {

fs::path fresh(const char* name) {
    const fs::path dir = fs::temp_directory_path() / (std::string(name) + "-" + std::to_string(GetCurrentProcessId()));
    std::error_code ignored;
    fs::remove_all(dir, ignored);
    fs::create_directories(dir);
    return dir;
}

void write(const fs::path& file, std::string_view text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

struct Launched {
    fs::path exe;
    std::wstring arguments;
    std::string bytes;  // the exe's content when it was started
};

Launch recording(std::vector<Launched>& calls, DWORD answer = 0) {
    return [&calls, answer](const fs::path& exe, const std::wstring& arguments) -> DWORD {
        calls.push_back({exe, arguments, read(exe)});
        return answer;
    };
}

// A Manager folder with the running copy, and a download of the new one.
struct Layout {
    fs::path dir;
    fs::path running;
    fs::path downloaded;
    std::string sha;
};

Layout layout(const char* name) {
    Layout l;
    l.dir = fresh(name);
    l.running = l.dir / "manager" / "AnvilManager.exe";
    l.downloaded = l.dir / "download" / "AnvilManager-1.29.0.exe";
    write(l.running, "old manager");
    write(l.downloaded, "new manager");
    l.sha = anvil::versions::sha256_file(l.downloaded);
    return l;
}

}  // namespace

TEST_CASE("self update: the new Manager takes the running one's place and starts with --updated-from", "[self_update]") {
    const Layout l = layout("anvil-self-update-in-place");
    std::vector<Launched> calls;
    const Relaunch r = replace_and_relaunch(l.running, l.downloaded, l.sha, "1.28.0", l.dir / "game dir", recording(calls));
    CHECK(r.ok);
    CHECK(r.in_place);
    CHECK(r.started == l.running);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].exe == l.running);
    CHECK(calls[0].bytes == "new manager");
    CHECK(calls[0].arguments == L"--updated-from 1.28.0 --game \"" + (l.dir / "game dir").wstring() + L"\"");
    CHECK(read(l.dir / "manager" / "AnvilManager.old.exe") == "old manager");
    CHECK_FALSE(fs::exists(l.downloaded));

    CHECK(remove_old_manager(l.running, std::chrono::milliseconds(0)));
    CHECK_FALSE(fs::exists(l.dir / "manager" / "AnvilManager.old.exe"));
}

TEST_CASE("self update: a download without the pinned SHA-256 starts nothing and moves nothing", "[self_update]") {
    const Layout l = layout("anvil-self-update-hash");
    std::vector<Launched> calls;
    const Relaunch r = replace_and_relaunch(l.running, l.downloaded, std::string(64, 'a'), "1.28.0", {}, recording(calls));
    CHECK_FALSE(r.ok);
    CHECK_FALSE(r.error.empty());
    CHECK(calls.empty());
    CHECK(read(l.running) == "old manager");
    CHECK(read(l.downloaded) == "new manager");
}

TEST_CASE("self update: a new Manager that does not start puts the old one back", "[self_update]") {
    const Layout l = layout("anvil-self-update-no-start");
    std::vector<Launched> calls;
    const Relaunch r = replace_and_relaunch(l.running, l.downloaded, l.sha, "1.28.0", {}, recording(calls, ERROR_ACCESS_DENIED));
    CHECK_FALSE(r.ok);
    CHECK(r.win32 == ERROR_ACCESS_DENIED);
    CHECK(calls.size() == 1);
    CHECK(read(l.running) == "old manager");
    CHECK(read(l.downloaded) == "new manager");
    CHECK_FALSE(fs::exists(l.dir / "manager" / "AnvilManager.old.exe"));
}

TEST_CASE("self update: an old copy that cannot go makes the new Manager start from its download", "[self_update]") {
    const Layout l = layout("anvil-self-update-held-old");
    const fs::path old = l.dir / "manager" / "AnvilManager.old.exe";
    write(old, "older manager, still running");
    const HANDLE held = CreateFileW(old.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(held != INVALID_HANDLE_VALUE);
    std::vector<Launched> calls;
    const Relaunch r = replace_and_relaunch(l.running, l.downloaded, l.sha, "1.28.0", {}, recording(calls));
    CHECK_FALSE(remove_old_manager(l.running, std::chrono::milliseconds(200)));
    CloseHandle(held);
    CHECK(r.ok);
    CHECK_FALSE(r.in_place);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0].exe == l.downloaded);
    CHECK(calls[0].arguments == L"--updated-from 1.28.0");
    CHECK(read(l.running) == "old manager");
    CHECK(remove_old_manager(l.running, std::chrono::milliseconds(0)));
}

TEST_CASE("self update: the running exe of a real process can be renamed while it runs", "[self_update]") {
    // The step the in-place update depends on, with a mapped image rather than a plain file.
    const fs::path dir = fresh("anvil-self-update-running");
    wchar_t self[MAX_PATH] = {};
    REQUIRE(GetModuleFileNameW(nullptr, self, MAX_PATH) > 0);
    const fs::path copy = dir / "AnvilManager.exe";
    fs::copy_file(self, copy);
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    std::wstring command = L"\"" + copy.wstring() + L"\" --sleep-for-rename-test";
    REQUIRE(CreateProcessW(copy.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr,
                           &startup, &process));
    const bool renamed = MoveFileExW(copy.c_str(), (dir / "AnvilManager.old.exe").c_str(), MOVEFILE_WRITE_THROUGH) != 0;
    TerminateProcess(process.hProcess, 0);
    WaitForSingleObject(process.hProcess, 5000);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    CHECK(renamed);
    CHECK(remove_old_manager(dir / "AnvilManager.exe", std::chrono::milliseconds(2000)));
}

TEST_CASE("self update: relaunch arguments quote what CommandLineToArgvW must read back", "[self_update]") {
    const std::wstring args = relaunch_arguments("1.28.0", L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\EU4\\");
    CHECK(args == L"--updated-from 1.28.0 --game \"C:\\Program Files (x86)\\Steam\\steamapps\\common\\EU4\\\\\"");
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW((L"x.exe " + args).c_str(), &argc);
    REQUIRE(argc == 5);
    CHECK(std::wstring(argv[4]) == L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\EU4\\");
    LocalFree(argv);
}
