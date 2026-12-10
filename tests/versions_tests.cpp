// The versioned install (ADR 0026, docs/spec/versioned-install-v1.md):
// current.toml, manifest.txt, the loader's choice of version and its rollback.
#include "core/versions.hpp"

#include <catch2/catch_test_macros.hpp>

#include <windows.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

namespace {

using namespace anvil::versions;
namespace fs = std::filesystem;

void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

struct Temp {
    fs::path dir;
    Temp() {
        dir = fs::temp_directory_path() / ("anvil_versions_tests_" + std::to_string(GetCurrentProcessId()) + "_" +
                                           std::to_string(GetTickCount64()));
        fs::create_directories(dir);
    }
    ~Temp() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

// A version folder with a core and a plugin, and its manifest.
fs::path make_version(const fs::path& anvil, const std::string& v) {
    const fs::path folder = version_dir(anvil, v);
    write(folder / "anvil_core.dll", "core " + v);
    write(folder / "plugins" / "anvil-game" / "plugin.toml", "id = \"anvil-game\"\n");
    std::string error;
    const auto m = manifest_of_folder(folder, v, error);
    REQUIRE(m);
    write(folder / "manifest.txt", format_manifest(*m));
    return folder;
}

const auto always = [](const std::string&) { return std::string(); };

}  // namespace

TEST_CASE("versions: names and order", "[versions]") {
    CHECK(valid_version_name("1.29.0"));
    CHECK(valid_version_name("1.29.0-rc.1"));
    CHECK(valid_version_name("1.29.0+build.5"));
    CHECK_FALSE(valid_version_name(""));
    CHECK_FALSE(valid_version_name("1.29"));
    CHECK_FALSE(valid_version_name("1.29.0.staging"));
    CHECK_FALSE(valid_version_name("../1.0.0"));
    CHECK_FALSE(valid_version_name("1.0.0/x"));
    CHECK_FALSE(valid_version_name("01.0.0"));
    CHECK(compare_versions("1.29.0", "1.28.9") > 0);
    CHECK(compare_versions("1.29.0-rc.1", "1.29.0") < 0);
    CHECK(compare_versions("1.29.0-rc.2", "1.29.0-rc.10") < 0);
    CHECK(compare_versions("1.10.0", "1.9.0") > 0);
    CHECK(compare_versions("1.29.0", "1.29.0") == 0);
}

TEST_CASE("versions: current.toml reads what it writes and refuses the rest", "[versions]") {
    CurrentFile f{"1.29.0", "1.28.0", true, 1, ""};
    const auto back = parse_current(format_current(f));
    REQUIRE(back);
    CHECK(back->current == "1.29.0");
    CHECK(back->previous == "1.28.0");
    CHECK(back->pending);
    CHECK(back->pending_starts == 1);
    CHECK(parse_current("schema = 1\ncurrent = \"1.0.0\" # a comment\r\npending = false\n"));
    CHECK_FALSE(parse_current("current = \"1.0.0\"\n"));                    // no schema
    CHECK_FALSE(parse_current("schema = 2\ncurrent = \"1.0.0\"\n"));        // another schema
    CHECK_FALSE(parse_current("schema = 1\n"));                             // no current
    CHECK_FALSE(parse_current("schema = 1\ncurrent = \"x\"\n"));            // not a version
    CHECK_FALSE(parse_current("schema = 1\ncurrent = \"1.0.0\"\nother = 1\n"));
    CHECK_FALSE(parse_current("schema = 1\ncurrent = \"1.0.0\"\ncurrent = \"1.0.1\"\n"));
    CHECK_FALSE(parse_current("schema = 1\ncurrent = \"1.0.0\"\npending = yes\n"));

    Temp t;
    std::string error;
    const fs::path file = t.dir / "anvil" / "versions" / "current.toml";
    REQUIRE(write_current(file, f, error));
    CHECK(read_current(file)->current == "1.29.0");
    f.current = "1.30.0";
    REQUIRE(write_current(file, f, error));  // replaces
    CHECK(read_current(file)->current == "1.30.0");
    CHECK_FALSE(fs::exists(file.string() + ".tmp"));
}

TEST_CASE("versions: a manifest lists the folder and the checks find changes", "[versions]") {
    Temp t;
    const fs::path anvil = t.dir / "anvil";
    const fs::path folder = make_version(anvil, "1.29.0");
    CHECK(check_at_start(folder, "1.29.0").empty());
    CHECK(check_full(folder, "1.29.0").empty());
    CHECK_FALSE(check_at_start(folder, "1.30.0").empty());  // names another version

    write(folder / "extra.txt", "x");
    CHECK(check_at_start(folder, "1.29.0").empty());  // a start does not look for extra files
    CHECK(check_full(folder, "1.29.0") == "extra.txt is not in manifest.txt");
    fs::remove(folder / "extra.txt");

    // The updater's loader files beside a version are its own, not the version's.
    write(folder / "version.dll.next", "next");
    write(folder / "Version.dll.retired", "old");
    CHECK(check_full(folder, "1.29.0").empty());
    write(folder / "plugins" / "version.dll.next", "x");  // only beside the version's root
    CHECK(check_full(folder, "1.29.0") == "plugins/version.dll.next is not in manifest.txt");
    fs::remove(folder / "plugins" / "version.dll.next");
    fs::remove(folder / "version.dll.next");
    fs::remove(folder / "Version.dll.retired");

    write(folder / "plugins" / "anvil-game" / "plugin.toml", "id = \"anvil-gamE\"\n");  // same size, other bytes
    CHECK(check_at_start(folder, "1.29.0").empty());
    CHECK(check_full(folder, "1.29.0") == "plugins/anvil-game/plugin.toml differs from manifest.txt");

    write(folder / "anvil_core.dll", "core 1.29.X");
    CHECK(check_at_start(folder, "1.29.0") == "anvil_core.dll differs from manifest.txt");
    fs::remove(folder / "anvil_core.dll");
    CHECK(check_at_start(folder, "1.29.0") == "anvil_core.dll is missing");

    std::string error;
    CHECK_FALSE(parse_manifest("anvil-manifest 1\nversion 1.0.0\nloader_abi 1\ncore_min_loader_abi 1\n"
                               "file " + std::string(64, 'a') + " 1 ../x\n", error));
    CHECK_FALSE(parse_manifest("anvil-manifest 1\nversion 1.0.0\nloader_abi 1\ncore_min_loader_abi 1\n"
                               "file " + std::string(64, 'a') + " 1 b\nfile " + std::string(64, 'a') + " 1 a\n", error));
    CHECK(parse_manifest("anvil-manifest 1\nversion 1.0.0\nloader_abi 1\ncore_min_loader_abi 1\n"
                         "file " + std::string(64, 'a') + " 1 docs/a b.txt\n", error));
}

TEST_CASE("versions: the loader starts current and counts a pending version's starts", "[versions]") {
    const std::vector<std::string> folders{"1.28.0", "1.29.0"};
    Choice c = choose_version(CurrentFile{"1.29.0", "1.28.0", false, 0, ""}, folders, always);
    CHECK(c.version == "1.29.0");
    CHECK_FALSE(c.write);

    c = choose_version(CurrentFile{"1.29.0", "1.28.0", true, 0, ""}, folders, always);
    CHECK(c.version == "1.29.0");
    CHECK(c.pending);
    REQUIRE(c.write);
    CHECK(c.updated.pending_starts == 1);

    c = choose_version(CurrentFile{"1.29.0", "1.28.0", true, 1, ""}, folders, always);
    CHECK(c.version == "1.29.0");
    CHECK(c.updated.pending_starts == 2);
}

TEST_CASE("versions: two failed starts of a new version go back to the previous one", "[versions]") {
    const std::vector<std::string> folders{"1.28.0", "1.29.0"};
    Choice c = choose_version(CurrentFile{"1.29.0", "1.28.0", true, 2, ""}, folders, always);
    CHECK(c.version == "1.28.0");
    CHECK(c.rolled_back);
    CHECK(c.rolled_back_from == "1.29.0");
    REQUIRE(c.write);
    CHECK(c.updated.current == "1.28.0");
    CHECK(c.updated.previous.empty());
    CHECK_FALSE(c.updated.pending);
    CHECK(c.updated.rolled_back_from == "1.29.0");

    // Without a previous version it keeps trying the new one.
    c = choose_version(CurrentFile{"1.29.0", "", true, 2, ""}, folders, always);
    CHECK(c.version == "1.29.0");
    CHECK_FALSE(c.rolled_back);
}

TEST_CASE("versions: a withdrawn current version gives way to its previous one", "[versions]") {
    const std::vector<std::string> folders{"1.28.0", "1.29.0"};
    const CurrentFile current{"1.29.0", "1.28.0", false, 0, ""};
    const Withdrawn withdrawn{7, {"1.29.0"}};
    Choice c = choose_version(current, folders, always, withdrawn);
    CHECK(c.version == "1.28.0");
    CHECK(c.rolled_back);
    CHECK(c.rolled_back_from == "1.29.0");
    REQUIRE(c.write);
    CHECK(c.updated.current == "1.28.0");
    CHECK(c.updated.previous.empty());
    CHECK_FALSE(c.updated.pending);
    CHECK(c.updated.rolled_back_from == "1.29.0");
    CHECK(c.log == std::vector<std::string>{"Anvil 1.29.0 was withdrawn by the Anvil team; back on 1.28.0"});
    // The next start stays there.
    CHECK_FALSE(choose_version(c.updated, folders, always, withdrawn).write);

    // Another version on the list, or a pending one that is not: as without a list.
    CHECK(choose_version(current, folders, always, {7, {"1.28.0"}}).version == "1.29.0");

    // No previous, or one that is missing, fails the check or is withdrawn too: current stays.
    c = choose_version(CurrentFile{"1.29.0", "", false, 0, ""}, folders, always, withdrawn);
    CHECK((c.version == "1.29.0" && !c.rolled_back && !c.write && c.log.size() == 1));
    c = choose_version(current, {"1.29.0"}, always, withdrawn);
    CHECK((c.version == "1.29.0" && !c.rolled_back && !c.write));
    CHECK(c.log == std::vector<std::string>{"the Anvil team withdrew Anvil 1.29.0, but it stays: Anvil 1.28.0 cannot "
                                            "start: its folder is missing"});
    const auto broken_128 = [](const std::string& v) { return v == "1.28.0" ? std::string("broken") : std::string(); };
    c = choose_version(current, folders, broken_128, withdrawn);
    CHECK((c.version == "1.29.0" && !c.rolled_back && !c.write));
    c = choose_version(current, folders, always, {7, {"1.28.0", "1.29.0"}});
    CHECK((c.version == "1.29.0" && !c.rolled_back && !c.write));
    // A pending one that stays still counts its starts.
    c = choose_version(CurrentFile{"1.29.0", "", true, 0, ""}, folders, always, withdrawn);
    CHECK((c.version == "1.29.0" && c.pending && c.updated.pending_starts == 1));
}

TEST_CASE("versions: anvil-withdrawn.txt keeps the newest list", "[versions]") {
    const auto parsed = parse_withdrawn_file("anvil-withdrawn 1\r\nsequence 7\r\nversion 1.29.0\r\nversion 1.29.1\r\n");
    REQUIRE(parsed);
    CHECK(parsed->sequence == 7);
    CHECK(parsed->versions == std::vector<std::string>{"1.29.0", "1.29.1"});
    CHECK(parse_withdrawn_file("anvil-withdrawn 1\nsequence 7\n"));
    CHECK_FALSE(parse_withdrawn_file(""));
    CHECK_FALSE(parse_withdrawn_file("anvil-withdrawn 2\nsequence 7\n"));
    CHECK_FALSE(parse_withdrawn_file("anvil-withdrawn 1\nversion 1.29.0\n"));
    CHECK_FALSE(parse_withdrawn_file("anvil-withdrawn 1\nsequence -7\n"));
    CHECK_FALSE(parse_withdrawn_file("anvil-withdrawn 1\nsequence 7\nversion ../x\n"));

    Temp t;
    const fs::path anvil = t.dir / "anvil";
    std::string error;
    CHECK(record_withdrawn(anvil, {7, {}}, error));
    CHECK_FALSE(fs::exists(withdrawn_file(anvil)));  // nothing withdrawn, nothing to keep
    REQUIRE(record_withdrawn(anvil, {7, {"1.29.0"}}, error));
    CHECK(read_withdrawn(anvil).has("1.29.0"));
    CHECK_FALSE(read_withdrawn(anvil).has("1.28.0"));
    // A list of an older sequence changes nothing.
    CHECK(record_withdrawn(anvil, {6, {"1.28.0"}}, error));
    CHECK(record_withdrawn(anvil, {6, {}}, error));
    CHECK(read_withdrawn(anvil).versions == std::vector<std::string>{"1.29.0"});
    // The same list of a newer one keeps its sequence; a newer one can be empty.
    CHECK(record_withdrawn(anvil, {8, {"1.29.0"}}, error));
    CHECK(read_withdrawn(anvil).sequence == 8);
    CHECK(record_withdrawn(anvil, {9, {}}, error));
    CHECK(read_withdrawn(anvil).sequence == 9);
    CHECK(read_withdrawn(anvil).versions.empty());
    write(withdrawn_file(anvil), "damaged");
    CHECK(read_withdrawn(anvil).versions.empty());
}

TEST_CASE("versions: a broken current folder falls back", "[versions]") {
    const std::vector<std::string> folders{"1.27.0", "1.28.0", "1.29.0"};
    const auto broken_129 = [](const std::string& v) { return v == "1.29.0" ? std::string("broken") : std::string(); };
    Choice c = choose_version(CurrentFile{"1.29.0", "1.28.0", false, 0, ""}, folders, broken_129);
    CHECK(c.version == "1.28.0");
    CHECK(c.rolled_back);

    // No previous: the newest other folder that can start.
    c = choose_version(CurrentFile{"1.29.0", "", false, 0, ""}, folders, broken_129);
    CHECK(c.version == "1.28.0");
    CHECK_FALSE(c.rolled_back);
    CHECK(c.updated.current == "1.28.0");

    // No current.toml: the newest folder that can start, written down, pending until a start confirms it.
    c = choose_version(std::nullopt, folders, always);
    CHECK(c.version == "1.29.0");
    REQUIRE(c.write);
    CHECK(c.updated.current == "1.29.0");
    CHECK(c.pending);
    CHECK(c.updated.pending);
    CHECK(c.updated.pending_starts == 1);
    CHECK(c.updated.previous == "1.28.0");

    // After a rollback from 1.30 to 1.29 with no previous, 1.29 breaks: the fallback never picks 1.30 again,
    // and keeps it recorded.
    const std::vector<std::string> with_130{"1.28.0", "1.29.0", "1.30.0"};
    c = choose_version(CurrentFile{"1.29.0", "", false, 0, "1.30.0"}, with_130, broken_129);
    CHECK(c.version == "1.28.0");
    CHECK(c.updated.rolled_back_from == "1.30.0");
    CHECK(c.updated.pending);

    // Nothing can start: the game starts without Anvil.
    c = choose_version(std::nullopt, folders, [](const std::string&) { return std::string("broken"); });
    CHECK(c.version.empty());
    c = choose_version(std::nullopt, {}, always);
    CHECK(c.version.empty());
}

TEST_CASE("versions: reaching the menu clears pending, and folders are listed", "[versions]") {
    Temp t;
    const fs::path anvil = t.dir / "anvil";
    make_version(anvil, "1.29.0");
    make_version(anvil, "1.28.0");
    fs::create_directories(versions_dir(anvil) / "1.30.0.staging");
    fs::create_directories(versions_dir(anvil) / "notes");
    auto folders = version_folders(anvil);
    std::sort(folders.begin(), folders.end());
    CHECK(folders == std::vector<std::string>{"1.28.0", "1.29.0"});

    std::string error;
    REQUIRE(write_current(current_file(anvil), CurrentFile{"1.29.0", "1.28.0", true, 1, ""}, error));
    CHECK(mark_reached_menu(anvil, "1.28.0").empty());  // another version: nothing changes
    CHECK(read_current(current_file(anvil))->pending);
    CHECK(mark_reached_menu(anvil, "1.29.0").empty());
    const auto after = read_current(current_file(anvil));
    CHECK_FALSE(after->pending);
    CHECK(after->pending_starts == 0);
    CHECK(after->previous == "1.28.0");
}

TEST_CASE("versions: whether current.toml can be replaced here (anvil#865)", "[versions]") {
    Temp t;
    const fs::path anvil = t.dir / "anvil";
    CHECK(current_replaceable(anvil));  // no current.toml: not the case it tells
    std::string error;
    REQUIRE(write_current(current_file(anvil), CurrentFile{"1.29.0", "1.28.0", true, 0, ""}, error));
    CHECK(current_replaceable(anvil));
    // A read-only current.toml refuses the replace, as a folder only an administrator can write does.
    const fs::path file = current_file(anvil);
    REQUIRE(SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_READONLY));
    CHECK_FALSE(current_replaceable(anvil));
    CHECK_FALSE(write_current(file, CurrentFile{"1.29.0", "1.28.0", true, 1, ""}, error));
    CHECK(error.find("(error 5)") != std::string::npos);
    REQUIRE(SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_NORMAL));
    CHECK(current_replaceable(anvil));
    // The probe leaves nothing behind.
    size_t entries = 0;
    for (const auto& e : fs::directory_iterator(versions_dir(anvil))) entries += e.path().filename() != "current.toml";
    CHECK(entries == 0);
}

TEST_CASE("versions: retention keeps current and previous, old staging folders go", "[versions]") {
    Temp t;
    const fs::path anvil = t.dir / "anvil";
    make_version(anvil, "1.29.0");
    make_version(anvil, "1.28.0");
    make_version(anvil, "1.27.0");
    write(versions_dir(anvil) / "1.30.0.staging" / "anvil_core.dll", "half");
    write(versions_dir(anvil) / "notes" / "keep.txt", "not a version");
    // Without current.toml nothing goes.
    CHECK(remove_old_versions(anvil).empty());
    CHECK(fs::exists(version_dir(anvil, "1.27.0")));

    std::string error;
    REQUIRE(write_current(current_file(anvil), CurrentFile{"1.29.0", "1.28.0", false, 0, ""}, error));
    // A core another game has mapped stays, and so does the rest of its folder.
    wchar_t system[MAX_PATH] = {};
    GetSystemDirectoryW(system, MAX_PATH);
    const fs::path core = version_dir(anvil, "1.27.0") / "anvil_core.dll";
    fs::copy_file(fs::path(system) / "version.dll", core, fs::copy_options::overwrite_existing);
    const HMODULE mapped = LoadLibraryExW(core.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    REQUIRE(mapped != nullptr);
    auto log = remove_old_versions(anvil);
    FreeLibrary(mapped);
    REQUIRE(log.size() == 1);
    CHECK(log[0].find("1.27.0 is kept") != std::string::npos);
    CHECK(fs::exists(core));
    CHECK(fs::exists(version_dir(anvil, "1.27.0") / "manifest.txt"));
    CHECK(fs::exists(version_dir(anvil, "1.27.0") / "plugins" / "anvil-game" / "plugin.toml"));
    CHECK(fs::exists(versions_dir(anvil) / "1.30.0.staging"));  // younger than a day

    log = remove_old_versions(anvil, std::chrono::seconds(0));
    CHECK(log.size() == 2);
    CHECK_FALSE(fs::exists(version_dir(anvil, "1.27.0")));
    CHECK_FALSE(fs::exists(versions_dir(anvil) / "1.30.0.staging"));
    CHECK(fs::exists(version_dir(anvil, "1.29.0")));
    CHECK(fs::exists(version_dir(anvil, "1.28.0")));
    CHECK(fs::exists(versions_dir(anvil) / "notes" / "keep.txt"));
}

TEST_CASE("versions: retention keeps a staged version and waits for another writer", "[versions]") {
    Temp t;
    const fs::path anvil = t.dir / "anvil";
    for (const char* v : {"1.30.0", "1.29.0", "1.28.0", "1.27.0"}) make_version(anvil, v);
    std::string error;
    REQUIRE(write_current(current_file(anvil), CurrentFile{"1.29.0", "1.28.0", true, 1, ""}, error));
    CHECK(game_dir_of(anvil) == t.dir.lexically_normal());
    CHECK(game_dir_of(t.dir / "anvil" / "") == t.dir.lexically_normal());

    {
        // Another writer holds the folder: on a thread of its own, since the owning thread may take it again.
        std::atomic<bool> held{false}, done{false};
        std::thread writer([&] {
            const FolderLock lock(t.dir, 0);
            held = lock.held();
            while (!done) Sleep(1);
        });
        while (!held) Sleep(1);
        CHECK(mark_reached_menu(anvil, "1.29.0") == kFolderBusyReason);
        CHECK(read_current(current_file(anvil))->pending);
        const auto log = remove_old_versions(anvil, std::chrono::seconds(0));
        REQUIRE(log.size() == 1);
        CHECK(log[0] == "anvil/versions: old versions stay until a later start (another Anvil update works on this "
                        "game folder)");
        CHECK(fs::exists(version_dir(anvil, "1.27.0")));
        // The same thread takes it again.
        const FolderLock again(t.dir, 0);
        done = true;
        writer.join();
    }
    {
        const FolderLock mine(t.dir, 0);
        CHECK(mine.held());
        const FolderLock nested(t.dir / "anvil" / "..", 0);  // the owning thread, another spelling of the folder
        CHECK(nested.held());
    }

    CHECK(mark_reached_menu(anvil, "1.29.0").empty());
    // update-state.toml's staged or loader_waiting: the version folder stays with its loader.
    write(version_dir(anvil, "1.30.0") / "version.dll.next", "loader 1.30.0");
    const auto log = remove_old_versions(anvil, std::chrono::seconds(0), {"", "1.30.0"});
    REQUIRE(log.size() == 1);
    CHECK(log[0] == "anvil/versions/1.27.0 removed (neither current nor previous)");
    CHECK(fs::exists(version_dir(anvil, "1.30.0") / "version.dll.next"));
    CHECK(fs::exists(version_dir(anvil, "1.29.0")));
    CHECK(fs::exists(version_dir(anvil, "1.28.0")));
}

TEST_CASE("versions: the rolled-back version stays; a BOM parses; the fallback keeps a previous", "[versions]") {
    Temp t;
    const fs::path anvil = t.dir / "anvil";
    make_version(anvil, "1.29.0");
    make_version(anvil, "1.28.0");
    make_version(anvil, "1.27.0");
    std::string error;
    REQUIRE(write_current(current_file(anvil), CurrentFile{"1.28.0", "", false, 0, "1.29.0"}, error));
    const auto log = remove_old_versions(anvil, std::chrono::seconds(0));
    CHECK(log.size() == 1);
    CHECK(fs::exists(version_dir(anvil, "1.29.0")));
    CHECK_FALSE(fs::exists(version_dir(anvil, "1.27.0")));

    const auto bom = parse_current("\xEF\xBB\xBF# hand edit\nschema = 1\ncurrent = \"1.28.0\"\npending = false\npending_starts = 0\n");
    REQUIRE(bom);
    CHECK(bom->current == "1.28.0");

    const Choice c = choose_version(std::nullopt, {"1.28.0", "1.29.0", "1.27.0"}, always);
    CHECK(c.version == "1.29.0");
    CHECK(c.updated.previous == "1.28.0");
}
