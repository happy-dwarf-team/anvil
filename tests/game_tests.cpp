// Unit tests for anvil check --game (design §16) on a made-up game folder:
// a synthetic eu4.exe and plugins in anvil/plugins. Nothing here needs, or
// touches, a real game.
// Usage: anvil_game_tests <path of anvil.exe>
#include "cli/game.hpp"
#include "core/game_build.hpp"
#include "core/mod_plugins.hpp"
#include "core/plugin_hash.hpp"
#include "core/trust.hpp"
#include "core/trusted_list.hpp"
#include "test_image.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

namespace {

using namespace anvil;
using namespace anvil::cli;
namespace fs = std::filesystem;

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

// A symbol over the 8 bytes at 0x1000 of the test image (4A 8B 81 18 04 00 00 C3).
std::string symbols(const std::string& build, const std::string& name = "speed_object", uint32_t rva = 0x1000,
                    const std::string& bytes = "4A 8B 81 18 04 00 00 C3") {
    char at[16];
    std::snprintf(at, sizeof(at), "0x%X", rva);
    return "build = \"" + build + "\"\n\n[symbol." + name + "]\nrva = " + at + "\nbytes = \"" + bytes +
           "\"\nmemory = \"code\"\n";
}

struct Game {
    fs::path root;
    fs::path dir;  // the EU4 folder
    fs::path user;  // EU4's user folder: dlc_load.json and mod/
    std::string exe_sha256;

    Game() {
        root = fs::temp_directory_path() / ("anvil_game_tests_" + std::to_string(GetCurrentProcessId()));
        fs::remove_all(root);
        dir = root / "eu4";
        const auto bytes = TestImage().file();
        write(dir / "eu4.exe", std::string(bytes.begin(), bytes.end()));
        exe_sha256 = sha256_file(dir / "eu4.exe");
        fs::create_directories(dir / "anvil" / "plugins");
        user = root / "user";
        fs::create_directories(user / "mod");
    }
    ~Game() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    // anvil/plugins/<id> with plugin.toml (+ symbols.toml when given) and its entry DLL.
    void plugin(const std::string& id, const std::string& extra = "", const std::string& symbols_text = "",
                const std::string& phase = "main", bool with_entry = true) const {
        const fs::path folder = dir / "anvil" / "plugins" / id;
        fs::remove_all(folder);
        // Keys before tables: the symbols key goes first.
        write(folder / "plugin.toml", plugin_toml(id, (symbols_text.empty() ? "" : "symbols = \"symbols.toml\"\n") + extra, "1.0.0", phase));
        if (!symbols_text.empty()) write(folder / "symbols.toml", symbols_text);
        if (with_entry) write(folder / (id + ".dll"), "MZ");
    }

    void settings(const std::string& text) const { write(dir / "anvil" / "anvil.toml", text); }

    // A local mod <user>/mod/<mod>, enabled in dlc_load.json, with a plugin in its anvil/<id>.
    fs::path mod_plugin(const std::string& mod, const std::string& id, const std::string& extra = "",
                        const std::string& symbols_text = "") {
        const fs::path folder = user / "mod" / mod / "anvil" / id;
        write(folder / "plugin.toml", plugin_toml(id, (symbols_text.empty() ? "" : "symbols = \"symbols.toml\"\n") + extra));
        if (!symbols_text.empty()) write(folder / "symbols.toml", symbols_text);
        write(folder / (id + ".dll"), "MZ " + mod);
        write(user / "mod" / (mod + ".mod"), "name=\"" + mod + "\"\npath=\"mod/" + mod + "\"\n");
        if (std::find(mods.begin(), mods.end(), mod) == mods.end()) mods.push_back(mod);
        std::string json = "{\"enabled_mods\":[";
        for (size_t i = 0; i < mods.size(); ++i) json += (i ? ",\"mod/" : "\"mod/") + mods[i] + ".mod\"";
        write(user / "dlc_load.json", json + "],\"disabled_dlcs\":[]}");
        return folder;
    }

    // Approves the plugin `id` of `mod` as the overlay or the Manager does.
    bool approve(const std::string& id, const std::string& mod) const {
        const ModDiscovery d = discover_mod_plugins(dir / "anvil", user, {});
        for (const ModPlugin& p : d.plugins) {
            std::string error;
            if (p.id == id && p.mod.name == mod) return approve_mod_plugin(dir / "anvil", p, p.hash, "", error);
        }
        return false;
    }

    std::vector<std::string> mods;

    GameReport check(const fs::path& game = {}, std::shared_ptr<const trusted::List> list = nullptr) const {
        GameOptions options;
        options.list = std::move(list);
        options.game_dir = game.empty() ? dir : game;
        options.user_dir = user;
        const std::string sha = exe_sha256;
        options.build_of = [sha](std::string_view actual) -> const char* { return actual == sha ? "test-build" : nullptr; };
        return check_game(options);
    }
};

std::string requires_plugin(const std::string& id) { return "\n[[dependencies]]\nid = \"" + id + "\"\nversion = \"*\"\n"; }
std::string conflicts_with(const std::string& id) { return "\n[[conflicts]]\nid = \"" + id + "\"\n"; }

bool skipped_for(const GameReport& report, const std::string& id, const std::string& reason_part, bool disabled = false) {
    for (const auto& s : report.plan.skipped) {
        if (s.id == id) return s.reason.disabled == disabled && contains(s.reason.english(), reason_part);
    }
    return false;
}

std::string loaded(const GameReport& report) {
    std::string out;
    for (const auto& p : report.plan.load) out += (out.empty() ? "" : ",") + p.id;
    return out;
}

const GamePlugin* plugin_of(const GameReport& report, const std::string& folder) {
    for (const auto& p : report.plugins) {
        if (p.folder == folder) return &p;
    }
    return nullptr;
}

std::string status_of(const GameReport& report, const std::string& folder) {
    return status_name(planned(report, *plugin_of(report, folder)));
}

std::string status_of(const GameReport& report, const GameModPlugin& plugin) { return status_name(planned(report, plugin)); }

struct Run {
    int exit_code = -1;
    std::string out;
};

Run run_anvil(const std::string& anvil, const std::string& args) {
    constexpr char kCr = 13;
    const std::string command = "\"\"" + anvil + "\" " + args + " 2>nul\"";
    Run run;
    FILE* pipe = _popen(command.c_str(), "rb");
    if (pipe == nullptr) return run;
    char buffer[4096];
    for (size_t n; (n = std::fread(buffer, 1, sizeof(buffer), pipe)) > 0;) run.out.append(buffer, n);
    std::erase(run.out, kCr);  // the console text mode of anvil.exe
    run.exit_code = _pclose(pipe);
    return run;
}

std::string quoted(const fs::path& path) { return "\"" + path.string() + "\""; }

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

std::string utf16(std::string_view ascii) {
    std::string out;
    for (const char c : ascii) out += {c, '\0'};
    return out;
}

// The build's version.dll with `version` in place of its own in the strings
// of its version resource (ProductVersion, FileVersion): an older Anvil
// installed in a game folder. `version` is not longer than ANVIL_VERSION; the
// rest of the string is NULs, where a reader stops.
std::string version_dll_of(const fs::path& built, std::string_view version) {
    std::string bytes = read(built);
    const std::string own = utf16(ANVIL_VERSION) + std::string(2, '\0');
    std::string other = utf16(version);
    other.resize(own.size(), '\0');
    size_t replaced = 0;
    for (size_t at = bytes.find(own); at != std::string::npos; at = bytes.find(own, at + own.size()), ++replaced) {
        bytes.replace(at, own.size(), other);
    }
    CHECK(replaced >= 1);
    return bytes;
}

}  // namespace

anvil_test::Sequence main_sequence(int argc, char** argv) {
    if (argc < 3) {
        std::printf("usage: anvil_game_tests <anvil.exe> <version.dll>\n");
        co_return 2;
    }
    const std::string anvil = fs::path(argv[1]).make_preferred().string();
    const fs::path built_dll = fs::path(argv[2]).make_preferred();

    co_yield "host version: the installed version.dll's, this build's without one, or --host-version (#544)";
    anvil_test::guarded([&] {
        const Game game;
        // Needs this build or newer: an older Anvil installed in the folder skips it.
        game.plugin("a-new", "anvil = \">=" + std::string(ANVIL_VERSION) + "\"\n");
        game.plugin("b-any");

        // No version.dll: this build's own version, and why.
        const GameReport none = game.check();
        CHECK((none.host_source == HostVersionSource::Tool && none.host_version == ANVIL_VERSION));
        CHECK(contains(none.host_note, "no version.dll in"));
        CHECK((loaded(none) == "a-new,b-any" && none.exit_code == kExitOk));
        const std::string none_text = format_game_report(none, Format::Text);
        CHECK(contains(none_text, "plugins checked against Anvil " + std::string(ANVIL_VERSION) +
                                      ", the version of this anvil check: no version.dll in "));
        CHECK(contains(format_game_report(none, Format::Json), "\"host\": {\"version\": \"" + std::string(ANVIL_VERSION) +
                                                                   "\", \"source\": \"tool\", \"note\": \"no version.dll in "));

        // A version.dll that is not Anvil's (no version resource): the same, with that reason.
        const auto image = TestImage().file();
        write(game.dir / "version.dll", std::string(image.begin(), image.end()));
        const GameReport foreign = game.check();
        CHECK((foreign.host_source == HostVersionSource::Tool && foreign.host_version == ANVIL_VERSION));
        CHECK((contains(foreign.host_note, "version.dll is not Anvil's") && loaded(foreign) == "a-new,b-any"));

        // This build's version.dll: its version resource.
        write(game.dir / "version.dll", read(built_dll));
        const GameReport same = game.check();
        CHECK((same.host_source == HostVersionSource::VersionDll && same.host_version == ANVIL_VERSION && same.host_note.empty()));
        CHECK(loaded(same) == "a-new,b-any");
        CHECK(contains(format_game_report(same, Format::Text), "plugins checked against Anvil " + std::string(ANVIL_VERSION) +
                                                                   " (the version.dll installed in "));

        // An older Anvil installed: the plan is that Anvil's, as its loader decides.
        write(game.dir / "version.dll", version_dll_of(built_dll, "0.0.1"));
        const GameReport older = game.check();
        CHECK((older.host_source == HostVersionSource::VersionDll && older.host_version == "0.0.1"));
        CHECK((loaded(older) == "b-any" && skipped_for(older, "a-new", "0.0.1") && older.exit_code == kExitProblems));
        CHECK(contains(format_game_report(older, Format::Json), "\"host\": {\"version\": \"0.0.1\", \"source\": \"version.dll\"},"));

        // An Anvil version.dll without a version: this build's, with that reason.
        write(game.dir / "version.dll", version_dll_of(built_dll, ""));
        const GameReport unnamed = game.check();
        CHECK((unnamed.host_source == HostVersionSource::Tool && unnamed.host_version == ANVIL_VERSION));
        CHECK(contains(unnamed.host_note, "names no version"));

        // --host-version overrides the installed version.dll.
        write(game.dir / "version.dll", version_dll_of(built_dll, "0.0.1"));
        GameOptions options;
        options.game_dir = game.dir;
        options.user_dir = game.user;
        const std::string sha = game.exe_sha256;
        options.build_of = [sha](std::string_view actual) -> const char* { return actual == sha ? "test-build" : nullptr; };
        options.host_version = Version::parse(ANVIL_VERSION);
        const GameReport chosen = check_game(options);
        CHECK((chosen.host_source == HostVersionSource::Option && chosen.host_version == ANVIL_VERSION));
        CHECK(loaded(chosen) == "a-new,b-any");
        CHECK(contains(format_game_report(chosen, Format::Text), " (--host-version)\n"));

        // anvil.exe: the option, and its usage errors.
        const std::string at = " --user-dir " + quoted(game.user);
        const Run installed = run_anvil(anvil, "check --game " + quoted(game.dir) + at);
        CHECK((installed.exit_code == 1 && contains(installed.out, "plugins checked against Anvil 0.0.1 (the version.dll installed in ")));
        const Run picked = run_anvil(anvil, "check --game " + quoted(game.dir) + at + " --host-version " + ANVIL_VERSION + " --format json");
        CHECK((picked.exit_code == 0 && contains(picked.out, "\"source\": \"option\"")));
        const Run picked_eq = run_anvil(anvil, "check --game " + quoted(game.dir) + at + " --host-version=0.0.2");
        CHECK((picked_eq.exit_code == 1 && contains(picked_eq.out, "Anvil 0.0.2 (--host-version)")));
        CHECK(run_anvil(anvil, "check --game " + quoted(game.dir) + " --host-version").exit_code == 2);
        CHECK(run_anvil(anvil, "check --game " + quoted(game.dir) + " --host-version one").exit_code == 2);
        CHECK(run_anvil(anvil, "check " + quoted(game.dir) + " --host-version 1.0.0").exit_code == 2);
        CHECK(contains(run_anvil(anvil, "--help").out, "[--host-version <x.y.z>]"));

        // ADR 0026: current.toml names the version folder that starts, over version.dll (the loader);
        // a name without its folder falls back to version.dll.
        write(game.dir / "anvil" / "versions" / "current.toml", "schema = 1\ncurrent = \"0.0.3\"\npending = false\npending_starts = 0\n");
        const GameReport no_folder = game.check();
        CHECK((no_folder.host_source == HostVersionSource::VersionDll && no_folder.host_version == "0.0.1"));
        fs::create_directories(game.dir / "anvil" / "versions" / "0.0.3" / "plugins");
        const GameReport folder = game.check();
        CHECK((folder.host_source == HostVersionSource::VersionFolder && folder.host_version == "0.0.3"));
        CHECK(contains(format_game_report(folder, Format::Text), "Anvil 0.0.3 (anvil/versions/current.toml in "));
        CHECK(contains(format_game_report(folder, Format::Json), "\"source\": \"current.toml\""));
        fs::remove_all(game.dir / "anvil" / "versions");
    });

    co_yield "a game folder without plugins is fine, one that is not a game folder cannot be checked";
    anvil_test::guarded([&] {
        const Game game;
        const GameReport empty = game.check();
        CHECK((empty.exit_code == kExitOk && empty.plugins.empty() && empty.plan.load.empty() && empty.plan.skipped.empty()));
        CHECK((empty.exe_build == "test-build" && empty.plan.enabled));

        CHECK(game.check(game.root / "missing").exit_code == kExitCannotCheck);
        fs::create_directories(game.root / "no-exe" / "anvil");
        const GameReport no_exe = game.check(game.root / "no-exe");
        CHECK((no_exe.exit_code == kExitCannotCheck && contains(no_exe.cannot_check, "no eu4.exe in")));
        fs::create_directories(game.root / "no-anvil");
        write(game.root / "no-anvil" / "eu4.exe", "MZ");
        const GameReport no_anvil = game.check(game.root / "no-anvil");
        CHECK((no_anvil.exit_code == kExitCannotCheck && contains(no_anvil.cannot_check, "no anvil folder in")));
        fs::create_directories(game.root / "bad-exe" / "anvil");
        write(game.root / "bad-exe" / "eu4.exe", "not a pe file");
        CHECK(game.check(game.root / "bad-exe").exit_code == kExitCannotCheck);
        // Without a plugins folder there is nothing to load.
        fs::remove_all(game.dir / "anvil" / "plugins");
        CHECK(game.check().exit_code == kExitOk);
    });

    co_yield "plugins are resolved as at start-up: order, skips and their reasons";
    anvil_test::guarded([&] {
        const Game game;
        game.plugin("a-core", "", symbols("test-build"), "early");
        game.plugin("b-user", requires_plugin("a-core"), symbols("test-build"));
        game.plugin("c-plain");
        game.plugin("d-stale", "", symbols("other-build"));
        game.plugin("e-conflict", conflicts_with("a-core"));
        game.plugin("f-needs-d", requires_plugin("d-stale"));
        game.plugin("g-off");
        game.plugin("h-no-entry", "", "", "main", false);
        game.plugin("k-one", "load_after = [\"k-two\"]\n");
        game.plugin("k-two", "load_after = [\"k-one\"]\n");
        game.plugin("m-bad-symbol", "", symbols("test-build", "wrong", 0x1000, "90 90"));
        write(game.dir / "anvil" / "plugins" / "i-broken" / "plugin.toml", plugin_toml("i-broken", "bogus = 1\n"));
        write(game.dir / "anvil" / "plugins" / "i-broken" / "i-broken.dll", "MZ");
        write(game.dir / "anvil" / "plugins" / "not-a-plugin" / "readme.txt", "x");
        write(game.dir / "anvil" / "plugins" / "loose-file.txt", "x");
        game.settings("disabled_plugins = [\"g-off\"]\n");

        const GameReport r = game.check();
        CHECK(r.exit_code == kExitProblems);
        CHECK(loaded(r) == "a-core,b-user,c-plain");  // early first, then main by id
        CHECK((r.plan.load[0].manifest->phase == Phase::Early && r.plan.load[1].manifest->phase == Phase::Main &&
              r.plan.load[0].manifest->version.to_string() == "1.0.0"));
        CHECK(r.plugins[static_cast<size_t>(r.plan.load[0].local)].folder == "a-core");
        CHECK(skipped_for(r, "d-stale", "symbols.toml is for build other-build, the game is test-build"));
        CHECK(skipped_for(r, "e-conflict", "conflicts with a-core 1.0.0; disable one of them"));
        CHECK(skipped_for(r, "f-needs-d", "requires plugin 'd-stale'"));
        CHECK(skipped_for(r, "g-off", "disabled in anvil.toml", true));
        CHECK(skipped_for(r, "h-no-entry", "entry h-no-entry.dll not found"));
        CHECK((skipped_for(r, "k-one", "cycle") && skipped_for(r, "k-two", "cycle")));
        CHECK(skipped_for(r, "m-bad-symbol", "(EU4 updated or eu4.exe modified?)"));
        CHECK(skipped_for(r, "i-broken", "bogus"));
        CHECK(skipped_for(r, "not-a-plugin", "plugin.toml"));
        CHECK(r.plugins.size() == 13);  // folders only, in discovery order
        CHECK((status_of(r, "a-core") == "loaded" && status_of(r, "g-off") == "disabled" && status_of(r, "d-stale") == "skipped"));
        // The plugins' own problems are reported at their lines, and nothing is written into the game folder.
        const GamePlugin* stale = plugin_of(r, "d-stale");
        CHECK((stale->report.exit_code == kExitProblems && !stale->report.problems.empty() && stale->report.lock.empty()));
        CHECK(!fs::exists(game.dir / "anvil" / "plugins" / "a-core" / "symbols.lock"));
        CHECK(plugin_of(r, "a-core")->report.exit_code == kExitOk);
        CHECK((plugin_of(r, "i-broken")->report.problems.size() == 1 && plugin_of(r, "i-broken")->report.problems[0].line == 8));
        CHECK(plugin_of(r, "not-a-plugin")->report.problems.size() == 1);
        CHECK(r.plan.skipped.size() == 10);
        // The same folder on a second run gives the same answer.
        const GameReport again = game.check();
        CHECK((loaded(again) == loaded(r) && again.plan.skipped.size() == r.plan.skipped.size()));
    });

    co_yield "what the player disabled does not make the check fail";
    anvil_test::guarded([&] {
        const Game game;
        game.plugin("a-ok");
        game.plugin("b-stale", "", symbols("other-build"));
        CHECK(game.check().exit_code == kExitProblems);
        game.settings("disabled_plugins = [\"b-stale\"]\n");
        const GameReport disabled = game.check();
        CHECK((disabled.exit_code == kExitOk && loaded(disabled) == "a-ok"));
        CHECK((!plugin_of(disabled, "b-stale")->report.problems.empty() && turned_off(disabled, *plugin_of(disabled, "b-stale"))));
        game.settings("enabled = false\n");
        const GameReport off = game.check();
        CHECK((off.exit_code == kExitOk && !off.plan.enabled && off.plan.load.empty() && off.plan.skipped.size() == 2));
        CHECK(skipped_for(off, "a-ok", "enabled = false", true));
        // A broken anvil.toml loads no plugin (K3, #537): a problem here, with its line.
        game.settings("enabled = [\n");
        const GameReport broken = game.check();
        CHECK((broken.exit_code == kExitProblems && broken.problems.size() == 1 && broken.problems[0].line != 0));
        CHECK((contains(broken.problems[0].file, "anvil.toml") && !broken.plan.enabled && broken.plan.load.empty()));
        CHECK(contains(broken.problems[0].message, "loads no plugin"));
        CHECK(skipped_for(broken, "a-ok", "anvil.toml cannot be read (line 1)", true));
        // A list of the wrong type is the same error, at the key's line: b-stale would load again otherwise.
        game.settings("# the player's\ndisabled_plugins = \"b-stale\"\n");
        const GameReport wrong = game.check();
        CHECK((wrong.exit_code == kExitProblems && wrong.problems.size() == 1 && wrong.problems[0].line == 2));
        CHECK((!wrong.plan.enabled && wrong.plan.load.empty() && skipped_for(wrong, "a-ok", "(line 2)", true)));
        game.settings("disabled_plugins = [\"b-stale\", 3]\n");
        CHECK(game.check().plan.load.empty());
    });

    co_yield "overlapping code ranges of plugins that load together are warnings";
    anvil_test::guarded([&] {
        const Game game;
        game.plugin("a-first", "", symbols("test-build"));
        game.plugin("b-same", "", symbols("test-build", "same_function"));  // the same range: a chain
        game.plugin("c-inside", "", symbols("test-build", "tail", 0x1005, "00 00 C3"));
        game.plugin("d-apart", "", symbols("test-build", "elsewhere", 0x1010, "48 8B 05 F1 1F 00 00"));
        const GameReport r = game.check();
        CHECK((r.exit_code == kExitOk && loaded(r) == "a-first,b-same,c-inside,d-apart"));
        CHECK(r.warnings.size() == 2);  // a-first/c-inside and b-same/c-inside
        CHECK((r.warnings[0].plugin == "a-first" && r.warnings[0].other == "c-inside" && r.warnings[0].line == 3));
        CHECK(contains(r.warnings[0].message, "symbol speed_object (rva 0x1000, 8 byte(s)) overlaps symbol tail of plugin c-inside"));
        CHECK((contains(r.warnings[0].file, "a-first") && contains(r.warnings[0].file, "symbols.toml")));
        CHECK((r.warnings[1].plugin == "b-same" && r.warnings[1].other == "c-inside"));

        // The same address with fewer verified bytes is a chain too: the length is not what a plugin changes.
        const Game shorter;
        shorter.plugin("a-first", "", symbols("test-build"));
        shorter.plugin("b-shorter", "", symbols("test-build", "shorter", 0x1000, "4A 8B 81 18"));
        const GameReport chain = shorter.check();
        CHECK((chain.exit_code == kExitOk && loaded(chain) == "a-first,b-shorter" && chain.warnings.empty()));

        // A plugin that is skipped overlaps nothing.
        game.plugin("c-inside", conflicts_with("a-first"), symbols("test-build", "tail", 0x1005, "00 00 C3"));
        const GameReport skipped = game.check();
        CHECK((skipped.warnings.empty() && skipped_for(skipped, "c-inside", "conflicts with a-first")));
        // Overlaps within one plugin are its own business.
        const Game alone;
        alone.plugin("e-self", "", "build = \"test-build\"\n\n[symbol.one]\nrva = 0x1000\nbytes = \"4A 8B 81 18\"\nmemory = \"code\"\n"
                                  "\n[symbol.two]\nrva = 0x1002\nbytes = \"81 18 04 00\"\nmemory = \"code\"\n");
        CHECK((alone.check().warnings.empty() && alone.check().exit_code == kExitOk));

        // Code one of the two only reads, by its `changes`, is no conflict; code both may change still is.
        const auto reads = [](const std::string& text) { return "changes = []\n" + text; };
        const Game reader;
        reader.plugin("a-reads", "", reads(symbols("test-build")));
        reader.plugin("c-inside", "", symbols("test-build", "tail", 0x1005, "00 00 C3"));
        CHECK((loaded(reader.check()) == "a-reads,c-inside" && reader.check().warnings.empty()));
        reader.plugin("a-reads", "", "changes = [\"speed_object\"]\n" + symbols("test-build"));
        CHECK(reader.check().warnings.size() == 1);
        reader.plugin("c-inside", "", reads(symbols("test-build", "tail", 0x1005, "00 00 C3")));
        CHECK((reader.check().exit_code == kExitOk && reader.check().warnings.empty()));
    });

    co_yield "plugins in mods: approved, pending, conflicting, shadowed and invalid ones with their reasons";
    anvil_test::guarded([&] {
        Game game;
        game.plugin("a-local");
        game.plugin("z-needs-mod", requires_plugin("m-approved"));
        game.mod_plugin("Mod One", "m-approved", requires_plugin("a-local"));
        game.mod_plugin("Mod One", "m-pending");
        game.mod_plugin("Mod One", "a-local");  // the local plugin wins
        game.mod_plugin("Mod One", "m-twice");
        game.mod_plugin("Mod Two", "m-twice");
        game.mod_plugin("Mod Two", "Bad");  // not a plugin id
        CHECK(game.approve("m-approved", "Mod One"));
        GameReport r = game.check();
        const auto mod_plugin = [&](const std::string& id, const std::string& mod) -> const GameModPlugin* {
            for (const auto& p : r.mod_plugins) {
                if (p.id == id && p.mod == mod) return &p;
            }
            return nullptr;
        };
        CHECK((r.inventory.playset.found && r.inventory.playset.mods.size() == 2 && r.mod_plugins.size() == 6 && r.mod_warnings.empty()));
        CHECK(loaded(r) == "a-local,m-approved,z-needs-mod");
        const GameModPlugin* approved = mod_plugin("m-approved", "Mod One");
        CHECK((approved->state == ModPluginState::Approved && status_of(r, *approved) == "loaded" && !approved->copy_missing));
        CHECK(contains(approved->loads_from, "/anvil/data/anvil/approved/m-approved/" + approved->hash));
        CHECK((approved->approved_hash == approved->hash && approved->approved_version == "1.0.0" && approved->workshop_id.empty()));
        CHECK((approved->report.manifest && approved->report.manifest->folder.wstring().find(L"approved") != std::wstring::npos));
        CHECK((mod_plugin("m-pending", "Mod One")->state == ModPluginState::Pending && status_of(r, *mod_plugin("m-pending", "Mod One")) == "skipped"));
        CHECK(mod_plugin("a-local", "Mod One")->state == ModPluginState::Shadowed);
        CHECK((mod_plugin("m-twice", "Mod One")->state == ModPluginState::Conflict && mod_plugin("m-twice", "Mod Two")->others[0] == "Mod One"));
        CHECK(mod_plugin("Bad", "Mod Two")->state == ModPluginState::Invalid);
        CHECK(r.exit_code == kExitProblems);  // the invalid one; the others wait for the player

        const std::string text = format_game_report(r, Format::Text);
        CHECK(contains(text, "plugins in mods (6, 2 enabled mod(s) in "));
        CHECK(contains(text, "  m-approved 1.0.0 in mod 'Mod One' (local mod): approved; approved on "));
        CHECK((contains(text, " (loads)\n") && contains(text, "  m-pending 1.0.0 in mod 'Mod One' (local mod): pending; waiting for approval")));
        CHECK(contains(text, "  2. m-approved 1.0.0 (main) from mod 'Mod One'\n"));
        CHECK(contains(text, ", 6 in mods (3 waiting for the player): 1 problem(s)\n"));
        const std::string json = format_game_report(r, Format::Json);
        CHECK((contains(json, "\"mods\": {\"user_dir\": ") && contains(json, "\"dlc_load\": true, \"enabled\": 2, \"warnings\": []},")));
        CHECK((contains(json, "\"mod_plugins\": [\n    {\n      \"id\": ") && contains(json, "\"state\": \"conflict\"")));
        CHECK(contains(json, "\"phase\": \"main\", \"folder\": \"\", \"mod\": \"Mod One\"}"));
        CHECK(contains(json, "\"approved\": {\"version\": \"1.0.0\", \"hash\": \"" + approved->hash + "\", \"date\": \""));
        CHECK((contains(json, "\"workshop_id\": null") && contains(json, "\"approved\": null")));
        const std::string github = format_game_report(r, Format::Github);
        CHECK((contains(github, "::error file=") && contains(github, "Mod Two/anvil/Bad/plugin.toml,title=anvil check::Bad in mod")));

        fs::remove_all(game.user / "mod" / "Mod Two" / "anvil" / "Bad");
        CHECK(game.check().exit_code == kExitOk);

        // Disabled in anvil.toml: listed as such, and what needs it is skipped.
        game.settings("disabled_plugins = [\"m-approved\"]\n");
        r = game.check();
        CHECK((status_of(r, *mod_plugin("m-approved", "Mod One")) == "disabled" && skipped_for(r, "m-approved", "disabled in anvil.toml", true)));
        CHECK((skipped_for(r, "z-needs-mod", "m-approved") && r.exit_code == kExitProblems));
        CHECK(contains(format_game_report(r, Format::Text), "  m-approved from mod 'Mod One' (disabled): disabled in anvil.toml\n"));
    });

    co_yield "plugins in mods: an update loads the approved copy; a missing copy is reported, not made";
    anvil_test::guarded([&] {
        Game game;
        const fs::path folder = game.mod_plugin("M", "p");
        CHECK(game.approve("p", "M"));
        GameReport r = game.check();
        const std::string hash = r.mod_plugins[0].hash;
        const fs::path copy = approved_copy(game.dir / "anvil", "p", hash);
        write(folder / "p.dll", "MZ new");  // Steam updates the mod
        r = game.check();
        CHECK((r.mod_plugins[0].state == ModPluginState::UpdatePending && status_of(r, r.mod_plugins[0]) == "loaded" && loaded(r) == "p"));
        CHECK((r.mod_plugins[0].hash != hash && r.mod_plugins[0].approved_hash == hash && r.exit_code == kExitOk));
        CHECK((r.mod_plugins[0].report.manifest && r.mod_plugins[0].report.manifest->folder == copy));

        write(folder / "p.dll", "MZ M");  // back to the approved files, without the copy
        fs::remove_all(copy);
        r = game.check();
        CHECK((r.mod_plugins[0].state == ModPluginState::Approved && r.mod_plugins[0].copy_missing && loaded(r) == "p"));
        CHECK((r.mod_plugins[0].report.manifest && r.mod_plugins[0].report.manifest->folder == folder));
        CHECK(!fs::exists(copy));
        CHECK(contains(format_game_report(r, Format::Json), "\"copy_missing\": true"));
    });

    co_yield "plugin inventory: every folder, checked once, and the approved copies that may load";
    anvil_test::guarded([&] {
        Game game;
        game.plugin("a-local", "", symbols("test-build"));
        write(game.dir / "anvil" / "plugins" / "broken" / "plugin.toml", "id = ");
        const fs::path folder = game.mod_plugin("M", "p");
        CHECK(game.approve("p", "M"));
        GameReport r = game.check();
        const PluginInventory& inv = r.inventory;
        CHECK((inv.local.size() == 2 && inv.local[0].id == "a-local" && inv.local[1].id == "broken"));
        CHECK((inv.local[0].check.loadable() && inv.local[0].check.verified && inv.local[0].check.symbols.has_value()));
        CHECK((!inv.local[1].check.loadable() && !inv.local[1].check.manifest.manifest));
        CHECK(((inv.local_ids() == std::set<std::string>{"a-local", "broken"}) && inv.installed("p") && !inv.installed("q")));
        CHECK((inv.mods.size() == 1 && inv.mods[0].found.id == "p" && inv.mods[0].check.loadable()));
        // The copy has the mod's own hash: the folder's check stands for it.
        const std::string hash = inv.mods[0].found.hash;
        CHECK((inv.copies.size() == 1 && inv.copies[0].name == hash && !inv.copies[0].check && inv.copy_exists("p", hash)));

        // An update waits: the copy that still loads is checked on its own.
        write(folder / "p.dll", "MZ new");
        write(folder / "plugin.toml", "id = ");
        r = game.check();
        CHECK((r.inventory.copies.size() == 1 && r.inventory.copies[0].check && r.inventory.copies[0].check->loadable()));
        CHECK((!r.inventory.mods[0].check.loadable() && loaded(r) == "a-local,p"));
        CHECK(r.mod_plugins[0].state == ModPluginState::UpdatePending);

        // An unfinished copy (a name starting with '.') is never checked, and the next start removes it.
        fs::create_directories(game.dir / "anvil" / "data" / "anvil" / "approved" / "p" / ".partial");
        r = game.check();
        const auto partial = std::find_if(r.inventory.copies.begin(), r.inventory.copies.end(),
                                          [](const InventoryCopy& c) { return c.name == ".partial"; });
        CHECK((partial != r.inventory.copies.end() && !partial->check));
        CHECK((r.plan.writes.remove.size() == 1 && r.plan.writes.remove[0].filename() == ".partial"));
        CHECK(contains(format_game_report(r, Format::Json), "\"remove\": [\""));
    });

    co_yield "plugins in mods: a dlc_load.json or trust.toml that does not parse is a problem";
    anvil_test::guarded([&] {
        Game game;
        game.mod_plugin("M", "p");
        write(game.user / "dlc_load.json", "{");
        GameReport r = game.check();
        CHECK((r.exit_code == kExitProblems && r.mod_plugins.empty() && r.problems.size() == 1));
        CHECK((contains(r.problems[0].file, "dlc_load.json") && contains(r.problems[0].message, "no plugins from mods")));
        game.mod_plugin("M", "p");
        write(game.dir / "anvil" / "trust.toml", "[[plugin]]\nid = 1\n");
        r = game.check();
        CHECK((r.exit_code == kExitProblems && r.problems.size() == 1 && r.problems[0].line == 2));
        CHECK((contains(r.problems[0].message, "approves no plugin from a mod") && r.mod_plugins[0].state == ModPluginState::Pending));
        fs::remove(game.dir / "anvil" / "trust.toml");
        write(game.user / "mod" / "M.mod", "name=\"M\"\n");
        r = game.check();
        CHECK((r.mod_warnings.size() == 1 && contains(r.mod_warnings[0], "mod mod/M.mod: the descriptor has no path")));
        CHECK((r.exit_code == kExitOk && contains(format_game_report(r, Format::Text), "warning: mod mod/M.mod: the descriptor has no path")));
    });

    co_yield "output formats";
    anvil_test::guarded([&] {
        const Game game;
        game.plugin("a-core", "", symbols("test-build"));
        game.plugin("b-tail", "", symbols("test-build", "tail", 0x1005, "00 00 C3"));
        game.plugin("c-conflict", conflicts_with("a-core"));
        game.plugin("d-stale", "", symbols("other-build"));
        game.plugin("e-off");
        game.settings("disabled_plugins = [\"e-off\"]\n");
        const GameReport r = game.check();

        const std::string text = format_game_report(r, Format::Text);
        CHECK(contains(text, "load order (2):\n  1. a-core 1.0.0 (main)\n  2. b-tail 1.0.0 (main)\n"));
        CHECK(contains(text, "skipped (3):\n"));
        CHECK(contains(text, "  c-conflict: conflicts with a-core 1.0.0; disable one of them\n"));
        CHECK(contains(text, "  e-off (disabled): disabled in anvil.toml\n"));
        CHECK(contains(text, "d-stale/symbols.toml:1: error: symbols.toml is for other-build, eu4.exe is test-build\n"));
        CHECK(contains(text, "a-core/symbols.toml:3: warning: code range of symbol speed_object"));
        CHECK(contains(text, "a-core: 1 symbol(s) for test-build, checked against eu4.exe (test-build): OK\n"));
        CHECK(contains(text, ": 5 plugin(s), 2 will load, 3 skipped, 1 warning(s): 2 problem(s)\n"));

        const std::string github = format_game_report(r, Format::Github);
        CHECK(contains(github, "::error file=" + github_escape(r.game_dir + "/anvil/plugins/c-conflict/plugin.toml", true) + ",title=anvil check::c-conflict is skipped: conflicts with a-core"));
        CHECK(contains(github, "::warning file="));
        CHECK(contains(github, "symbols.toml,line=1,title=anvil check::symbols.toml is for other-build"));
        // A plugin whose own problems explain the skip gets no second annotation.
        CHECK(!contains(github, "d-stale is skipped"));
        CHECK(!contains(github, "e-off is skipped"));

        const std::string json = format_game_report(r, Format::Json);
        CHECK((contains(json, "\"result\": \"problems\"") && contains(json, "\"exit_code\": 1")));
        CHECK((contains(json, "\"game\": {\"folder\": ") && contains(json, "\"exe\": {\"name\": \"eu4.exe\", \"sha256\": \"" + game.exe_sha256)));
        CHECK(contains(json, "\"build\": \"test-build\"}"));
        CHECK(contains(json, "\"anvil_toml\": {\"enabled\": true, \"disabled_plugins\": [\"e-off\"], \"trusted_list\": false, \"warnings\": []}"));
        CHECK(contains(json, "\"plugins\": [\n    {\n      \"folder\": \"a-core\",\n      \"status\": \"loaded\",\n      \"result\": \"ok\""));
        CHECK((contains(json, "\"status\": \"disabled\"") && contains(json, "\"status\": \"skipped\"")));
        CHECK(contains(json, "\"load_order\": [\n    {\"id\": \"a-core\", \"version\": \"1.0.0\", \"phase\": \"main\", \"folder\": \"a-core\"},\n"));
        CHECK(contains(json, "{\"id\": \"e-off\", \"folder\": \"e-off\", \"reason\": \"disabled in anvil.toml\", \"disabled\": true}"));
        CHECK((contains(json, "\"warnings\": [\n    {\"file\": ") && contains(json, "\"plugins\": [\"a-core\", \"b-tail\"]}")));
        CHECK((json.back() == '\n' && json.find("\"tool\": \"anvil ") != std::string::npos));

        // The same folder with nothing wrong.
        const Game clean;
        clean.plugin("a-core", "", symbols("test-build"));
        const std::string clean_json = format_game_report(clean.check(), Format::Json);
        CHECK((contains(clean_json, "\"result\": \"ok\"") && contains(clean_json, "\"problems\": [],\n  \"plugins\": [")));
        CHECK(contains(clean_json, "\"skipped\": [],\n  \"next_start\": {\"safe_mode\": false, \"unfinished_starts\": 0, \"safe\": \"none\", "
                                   "\"crashed_in\": [], "
                                   "\"writes\": {\"remove\": [], \"copies\": [], \"player_files\": []}},\n"));
        CHECK(contains(clean_json, "\"warnings\": []\n}\n"));
        const std::string cannot_json = format_game_report(clean.check(clean.root / "none"), Format::Json);
        CHECK((contains(cannot_json, "\"result\": \"cannot-check\"") && contains(cannot_json, "\"cannot_check\": ") &&
              contains(cannot_json, "\"plugins\": [],")));
        CHECK(format_game_report(clean.check(clean.root / "none"), Format::Github).starts_with("::error title=anvil check::"));
    });

    co_yield "anvil.toml warnings and the start journal's decision (design §10, §16)";
    anvil_test::guarded([&] {
        Game game;
        game.plugin("anvil-game");
        game.plugin("anvil-overlay");
        game.plugin("x-crashy");
        game.plugin("y-plain");

        // Keys and values the loader reads as the default: warnings at their
        // line, which never change the exit code.
        game.settings("disabled_plugin = [\"y-plain\"]\nlog_level = \"loud\"\n");
        GameReport r = game.check();
        CHECK((r.exit_code == kExitOk && r.settings_warnings.size() == 2 && r.problems.empty()));
        std::string text = format_game_report(r, Format::Text);
        CHECK(contains(text, "anvil/anvil.toml:1: warning: unknown key 'disabled_plugin' (did you mean 'disabled_plugins'?); ignored\n"));
        CHECK(contains(text, "anvil/anvil.toml:2: warning: log_level is not \"debug\", \"info\", \"warning\" or \"error\""));
        CHECK(contains(text, ", 2 warning(s): OK\n"));
        CHECK(contains(format_game_report(r, Format::Github), ",line=1,title=anvil check::unknown key 'disabled_plugin'"));
        CHECK(contains(format_game_report(r, Format::Json),
                       "\"trusted_list\": false, \"warnings\": [{\"line\": 1, \"message\": \"unknown key 'disabled_plugin' "
                       "(did you mean 'disabled_plugins'?); ignored\"}, {\"line\": 2, \"message\": \"log_level is not "));
        game.settings("");

        const fs::path journal_file = game.dir / "anvil" / "data" / "anvil" / "start-journal.txt";
        const auto journal = [&](const std::string& lines) { write(journal_file, lines); };
        const auto report = [&](const std::string& name, const std::string& start, const std::string& plugin) {
            write(game.dir / "anvil" / "crashes" / (name + ".json"),
                  "{\n  \"format\": 1,\n  \"before_game_ready\": true,\n  \"start\": \"" + start +
                      "\",\n  \"stage\": \"main_plugins\",\n  \"level\": \"in_plugin_code\",\n  \"summary\": \"in plugin " +
                      plugin + "'s code\",\n  \"plugins_involved\": [\"" + plugin + "\"]\n}\n");
        };

        // No journal, and a last start that reached the menu: nothing to say.
        CHECK(!contains(format_game_report(game.check(), Format::Text), "failed"));
        journal("start 1-A stage menu end clean safe none\n");
        CHECK(!contains(format_game_report(game.check(), Format::Text), "failed"));

        // One failed start: counted, no safe start yet.
        journal("start 1-A stage early_plugins end unknown safe none\n");
        r = game.check();
        CHECK((r.next_start.unfinished == 1 && r.next_start.safe() == SafeStart::none));
        text = format_game_report(r, Format::Text);
        CHECK(contains(text, "\nthe last start failed; after 2 failed starts in a row the next start is a safe start\n"));
        CHECK(!contains(format_game_report(r, Format::Github), "::warning title=anvil check::the last start"));
        CHECK(contains(format_game_report(r, Format::Json),
                       "\"next_start\": {\"safe_mode\": false, \"unfinished_starts\": 1, \"safe\": \"none\", \"crashed_in\": [], "));

        // Two failed starts without a report naming a plugin: safe mode.
        journal("start 1-A stage early_plugins end unknown safe none\nstart 1-B stage main_plugins end unknown safe none\n");
        r = game.check();
        CHECK((r.next_start.safe() == SafeStart::all_off && r.exit_code == kExitOk));
        text = format_game_report(r, Format::Text);
        CHECK(contains(text, "\nthe next start is in safe mode after 2 failed starts in a row: it loads only the standard plugins "
                             "the overlay needs; the load order above is that of a normal start\n"));
        CHECK(contains(format_game_report(r, Format::Github), "::warning title=anvil check::the next start is in safe mode after 2"));
        CHECK(contains(format_game_report(r, Format::Json),
                       "\"next_start\": {\"safe_mode\": true, \"unfinished_starts\": 2, \"safe\": \"all_off\", \"crashed_in\": [], "));

        // Two failed starts whose crashes were in a plugin's code: only that
        // plugin is left out, and the line says so (not "safe mode").
        report("2026-12-03_01-00-00", "2-A", "x-crashy");
        report("2026-12-03_01-00-01", "2-B", "x-crashy");
        journal("start 2-A stage main_plugins end crash safe none report 2026-12-03_01-00-00\n"
                "start 2-B stage main_plugins end crash safe none report 2026-12-03_01-00-01\n");
        r = game.check();
        CHECK((r.next_start.safe() == SafeStart::plugins_off && r.next_start.unfinished == 2));
        text = format_game_report(r, Format::Text);
        CHECK(contains(text, "\nthe next start is a safe start after 2 failed starts in a row: it leaves out only x-crashy, which a "
                             "crash of those starts was in; the other plugins load; the load order above is that of a normal start\n"));
        CHECK(!contains(text, "safe mode"));
        CHECK(contains(format_game_report(r, Format::Json),
                       "\"safe_mode\": false, \"unfinished_starts\": 2, \"safe\": \"plugins_off\", \"crashed_in\": [\"x-crashy\"], "));

        // That safe start failed too: safe mode, and a standard plugin a
        // crash was in is named as left out of it.
        report("2026-12-03_01-00-02", "2-C", "anvil-overlay");
        journal("start 2-A stage main_plugins end crash safe none report 2026-12-03_01-00-00\n"
                "start 2-C stage main_plugins end crash safe plugins_off report 2026-12-03_01-00-02\n");
        r = game.check();
        CHECK(r.next_start.safe() == SafeStart::all_off);
        CHECK(contains(format_game_report(r, Format::Text),
                       "it loads only the standard plugins the overlay needs, without anvil-overlay, which a crash of those "
                       "starts was in; the load order above"));
        CHECK(contains(format_game_report(r, Format::Json), "\"safe\": \"all_off\", \"crashed_in\": [\"anvil-overlay\", \"x-crashy\"], "));
    });

    co_yield "a hold in trust.toml: anvil check --game skips the plugin with held, or loads it overruled (ADR 0016 A2)";
    anvil_test::guarded([&] {
        Game game;
        game.plugin("l-held");
        game.plugin("l-overruled");
        game.plugin("l-free");
        game.plugin("l-needs", requires_plugin("l-held"));
        const fs::path m_held = game.mod_plugin("Mod A", "m-held");
        CHECK(game.approve("m-held", "Mod A"));
        const fs::path local = game.dir / "anvil" / "plugins";
        const auto hash_of = [](const fs::path& folder) { return hash_plugin_folder(folder).sha256; };
        std::string error;
        CHECK(write_holds(game.dir / "anvil" / "trust.toml",
                          {Hold{"l-held", hash_of(local / "l-held"), "2026-12-07T18:05:11Z", "blocked", ""},
                           Hold{"l-overruled", hash_of(local / "l-overruled"), "2026-12-07T18:05:11Z", "withdrawn",
                                "2026-12-08T09:12:40Z"},
                           Hold{"m-held", hash_of(m_held), "2026-12-07T18:05:11Z", "blocked", ""}},
                          error));
        // No hold names l-free: the check hashes only l-held and l-overruled. Neither the hold nor the plugin
        // that needs the held one fails the check (ADR 0016 A3).
        const GameReport r = game.check();
        CHECK((loaded(r) == "l-free,l-overruled" && r.exit_code == kExitOk));
        CHECK(skipped_for(r, "l-needs", "requires plugin 'l-held'"));
        CHECK((r.choices.held_local_hashes.size() == 2 && r.choices.trust.holds.size() == 3));
        CHECK(skipped_for(r, "l-held", "the Anvil team's list marks this version as harmful (held since 2026-12-07)"));
        CHECK(skipped_for(r, "m-held", "from mod 'Mod A' (local mod): the Anvil team's list marks this version as harmful"));
        const std::string json = format_game_report(r, Format::Json);
        CHECK((contains(json, "\"id\": \"l-held\", \"folder\": ") &&
              contains(json, "\"disabled\": false, \"held\": {\"why\": \"blocked\", \"since\": \"2026-12-07T18:05:11Z\"}}")));
        CHECK(contains(json, "\"mod\": \"Mod A\", \"held\": {\"why\": \"blocked\", \"since\": \"2026-12-07T18:05:11Z\"}}"));
        CHECK(contains(json, "\"held\": {\"why\": \"withdrawn\", \"since\": \"2026-12-07T18:05:11Z\", \"overruled\": "
                             "\"2026-12-08T09:12:40Z\"}}"));
        const std::string text = format_game_report(r, Format::Text);
        CHECK(contains(text, "the Anvil team's list marks this version as harmful (held since 2026-12-07)"));
        // The summary counts as the exit code does: the holds and l-needs are no problem.
        CHECK(!contains(text, "problem(s)"));
    });

    co_yield "the team's list: source levels, withdrawals, blocks and who approved (ADR 0016, design §16)";
    anvil_test::guarded([&] {
        Game game;
        game.plugin("anvil-game", "repository = \"https://github.com/happy-dwarf-team/anvil\"\n");
        game.plugin("l-verified");
        game.plugin("l-declared", "repository = \"https://codeberg.org/x/l-declared\"\n");
        game.plugin("l-none");
        game.plugin("l-http", "repository = \"http://example.org/l-http\"\n");
        game.plugin("l-withdrawn", "repository = \"https://github.com/o/l-withdrawn\"\n");
        game.plugin("l-blocked");
        const fs::path m_verified = game.mod_plugin("Mod A", "m-verified");
        const fs::path m_blocked = game.mod_plugin("Mod A", "m-blocked");
        const fs::path m_update = game.mod_plugin("Mod A", "m-update", "repository = \"https://github.com/o/m-update\"\n");
        CHECK((game.approve("m-verified", "Mod A") && game.approve("m-update", "Mod A")));
        // The list approved m-verified (A9 writes this; here by hand).
        const fs::path trust_file = game.dir / "anvil" / "trust.toml";
        TrustFile trust = read_trust(trust_file);
        for (TrustEntry& e : trust.entries) {
            if (e.id == "m-verified") e.by = "list";
        }
        std::string error;
        CHECK(write_trust(trust_file, trust.entries, error));
        const fs::path local = game.dir / "anvil" / "plugins";
        const auto hash_of = [](const fs::path& folder) { return hash_plugin_folder(folder).sha256; };
        const std::string m_update_old = hash_of(m_update);
        write(m_update / "m-update.dll", "MZ new");  // an update that is not listed yet

        auto list = std::make_shared<trusted::List>();
        const auto add = [&](const std::string& game_name, const std::string& id, const std::string& hash, char commit,
                             std::optional<trusted::Withdrawal> withdrawn = std::nullopt) {
            trusted::ListedPlugin p;
            p.game = game_name;
            p.id = id;
            p.repository = "https://github.com/o/" + id;
            p.repository_id = 1;
            p.workflow = ".github/workflows/release.yml";
            trusted::ListedVersion v;
            v.version = "1.0.0";
            v.hash = hash;
            v.commit = std::string(40, commit);
            v.listed = "2026-12-02";
            v.basis = commit == 'b' ? trusted::Basis::Baseline : trusted::Basis::Reviewed;
            v.withdrawn = std::move(withdrawn);
            p.versions.push_back(v);
            list->plugins.push_back(p);
        };
        add("eu4", "l-verified", hash_of(local / "l-verified"), 'a');
        add("eu4", "l-withdrawn", hash_of(local / "l-withdrawn"), 'c',
            trusted::Withdrawal{"2026-12-05", trusted::WithdrawalKind::Security, "Leaks."});
        add("eu4", "m-verified", hash_of(m_verified), 'b');
        add("eu4", "m-update", m_update_old, 'd', trusted::Withdrawal{"2026-12-06", trusted::WithdrawalKind::Crash, "Crashes."});
        add("ck3", "l-none", hash_of(local / "l-none"), 'e');  // another game's entry: passed by
        list->blocked.push_back({"eu4", "l-blocked", hash_of(local / "l-blocked"), "", "2026-12-07", "Harmful."});
        list->blocked.push_back({"eu4", "m-blocked", hash_of(m_blocked), "", "2026-12-08", "Also harmful."});

        const GameReport r = game.check({}, list);
        const auto source = [&](const std::string& folder) { return plugin_of(r, folder)->list.source; };
        const auto mod = [&](const std::string& id) -> const GameModPlugin& {
            for (const auto& p : r.mod_plugins) {
                if (p.id == id) return p;
            }
            throw std::runtime_error("no mod plugin " + id);
        };
        CHECK((source("anvil-game").standard && source("anvil-game").level == trusted::Level::Declared));
        CHECK((source("l-verified").level == trusted::Level::Verified && !source("l-verified").standard));
        CHECK((source("l-verified").repository == "https://github.com/o/l-verified" && source("l-verified").commit == std::string(40, 'a')));
        CHECK((source("l-declared").level == trusted::Level::Declared && source("l-declared").repository == "https://codeberg.org/x/l-declared"));
        CHECK((source("l-none").level == trusted::Level::None && source("l-http").level == trusted::Level::None));
        CHECK((source("l-withdrawn").level == trusted::Level::Verified && plugin_of(r, "l-withdrawn")->list.withdrawn));
        CHECK((source("l-blocked").level == trusted::Level::None && plugin_of(r, "l-blocked")->list.blocked));
        CHECK(plugin_of(r, "l-none")->hash == hash_of(local / "l-none"));
        CHECK((mod("m-verified").list.source.level == trusted::Level::Verified && mod("m-verified").approved_by == "list"));
        CHECK((mod("m-blocked").list.blocked && mod("m-blocked").state == ModPluginState::Pending));
        const GameModPlugin& update = mod("m-update");
        CHECK((update.state == ModPluginState::UpdatePending && update.approved_by == "player"));
        CHECK((update.list.source.level == trusted::Level::Declared && !update.list.withdrawn));
        CHECK((update.approved_list && update.approved_list->withdrawn && update.approved_list->source.level == trusted::Level::Verified));
        // Warnings, never problems: the exit code is the one without the list.
        CHECK((r.list_warnings.size() == 4 && r.exit_code == kExitOk && game.check().exit_code == kExitOk));
        CHECK(game.check().list_warnings.empty());

        const std::string json = format_game_report(r, Format::Json);
        CHECK(contains(json, "\"trusted_list\": false, \"warnings\": []}"));
        CHECK(contains(json, "\"hash\": \"" + hash_of(local / "l-verified") + "\",\n      \"source\": {\"level\": \"verified\", "
                             "\"repository\": \"https://github.com/o/l-verified\", \"commit\": \"" + std::string(40, 'a') +
                             "\", \"basis\": \"reviewed\"}"));
        CHECK(contains(json, "\"source\": {\"level\": \"declared\", \"repository\": \"https://codeberg.org/x/l-declared\"}"));
        CHECK(contains(json, "\"source\": {\"level\": \"declared\", \"repository\": \"https://github.com/happy-dwarf-team/anvil\", "
                             "\"standard\": true}"));
        CHECK(contains(json, "\"source\": {\"level\": \"none\"}"));
        CHECK(contains(json, "\"withdrawn\": {\"date\": \"2026-12-05\", \"kind\": \"security\", \"reason\": \"Leaks.\"}"));
        CHECK(contains(json, "\"blocked\": {\"date\": \"2026-12-07\", \"reason\": \"Harmful.\"}"));
        CHECK(contains(json, "\"source\": {\"level\": \"verified\", \"repository\": \"https://github.com/o/m-verified\", \"commit\": \"" +
                             std::string(40, 'b') + "\", \"basis\": \"baseline\"},"));
        CHECK(contains(json, "\"blocked\": {\"date\": \"2026-12-08\", \"reason\": \"Also harmful.\"},\n"));
        CHECK((contains(json, "\"by\": \"list\"}") && contains(json, "\"by\": \"player\", \"withdrawn\": {\"date\": \"2026-12-06\", "
                                                                     "\"kind\": \"crash\", \"reason\": \"Crashes.\"}}")));

        const std::string text = format_game_report(r, Format::Text);
        CHECK(contains(text, "l-withdrawn/plugin.toml: warning: l-withdrawn 1.0.0: the team withdrew this version from its list "
                             "on 2026-12-05 (security): Leaks.\n"));
        CHECK(contains(text, "warning: l-blocked 1.0.0: the team's list knows this plugin folder to be harmful (blocked on 2026-12-07): Harmful."));
        CHECK(contains(text, "warning: m-blocked 1.0.0 in mod 'Mod A': the team's list knows"));
        CHECK(contains(text, "warning: the approved copy of m-update 1.0.0 from mod 'Mod A': the team withdrew this version"));
        CHECK(contains(text, ", 4 warning(s): OK\n"));
        const std::string github = format_game_report(r, Format::Github);
        CHECK((contains(github, "::warning file=") && contains(github, "title=anvil check::l-withdrawn 1.0.0: the team withdrew")));

        game.settings("trusted_list = true\n");
        CHECK(contains(format_game_report(game.check({}, list), Format::Json), "\"trusted_list\": true, \"warnings\": []}"));
    });

    co_yield "anvil.exe check --game: arguments, exit codes and output";
    anvil_test::guarded([&] {
        const Game game;
        game.plugin("a-plain");
        game.plugin("b-conflict", conflicts_with("a-plain"));
        // anvil.exe knows only real game builds, so a plugin with symbols fails here by design.
        game.plugin("c-symbols", "", symbols("test-build"));

        const Run json = run_anvil(anvil, "check --game " + quoted(game.dir) + " --user-dir " + quoted(game.user) + " --format json");
        CHECK((json.exit_code == 1 && contains(json.out, "\"load_order\"") && contains(json.out, "\"skipped\"")));
        CHECK(contains(json.out, "is not a game build this Anvil knows"));
        const Run text = run_anvil(anvil, "check --game=" + quoted(game.dir) + " --user-dir=" + quoted(game.user));
        std::printf("%d\n%s\n", text.exit_code, text.out.c_str());
        CHECK((text.exit_code == 1 && contains(text.out, "load order (1):\n  1. a-plain 1.0.0 (main)\n")));
        CHECK(contains(text.out, "  b-conflict: conflicts with a-plain 1.0.0"));
        CHECK(!fs::exists(game.dir / "anvil" / "plugins" / "c-symbols" / "symbols.lock"));

        const Game clean;
        clean.plugin("a-plain");
        const Run ok = run_anvil(anvil, "check --game " + quoted(clean.dir) + " --user-dir " + quoted(clean.user) + " --format github");
        CHECK((ok.exit_code == 0 && contains(ok.out, "1 will load, 0 skipped: OK")));

        CHECK(run_anvil(anvil, "check --game " + quoted(game.root / "missing")).exit_code == 2);
        CHECK(run_anvil(anvil, "check --game").exit_code == 2);
        CHECK(run_anvil(anvil, "check --game " + quoted(game.dir) + " " + quoted(game.dir)).exit_code == 2);
        CHECK(run_anvil(anvil, "check --game " + quoted(game.dir) + " --exe " + quoted(game.dir / "eu4.exe")).exit_code == 2);
        CHECK(run_anvil(anvil, "check --game " + quoted(game.dir) + " --format xml").exit_code == 2);
        CHECK(run_anvil(anvil, "check --game " + quoted(game.dir) + " --user-dir").exit_code == 2);
        CHECK(run_anvil(anvil, "check " + quoted(game.dir) + " --user-dir " + quoted(game.user)).exit_code == 2);
        CHECK(contains(run_anvil(anvil, "--help").out, "check --game <EU4 folder> [--format text|json|github]"));
    });
    co_return 0;
}

ANVIL_SEQUENCE(main_steps, main_sequence(anvil_test::argc(), anvil_test::argv()),
    "host version: the installed version.dll's, this build's without one, or --host-version (#544)",
    "a game folder without plugins is fine, one that is not a game folder cannot be checked",
    "plugins are resolved as at start-up: order, skips and their reasons",
    "what the player disabled does not make the check fail",
    "overlapping code ranges of plugins that load together are warnings",
    "plugins in mods: approved, pending, conflicting, shadowed and invalid ones with their reasons",
    "plugins in mods: an update loads the approved copy; a missing copy is reported, not made",
    "plugin inventory: every folder, checked once, and the approved copies that may load",
    "plugins in mods: a dlc_load.json or trust.toml that does not parse is a problem",
    "output formats",
    "anvil.toml warnings and the start journal's decision (design §10, §16)",
    "a hold in trust.toml: anvil check --game skips the plugin with held, or loads it overruled (ADR 0016 A2)",
    "the team's list: source levels, withdrawals, blocks and who approved (ADR 0016, design §16)",
    "anvil.exe check --game: arguments, exit codes and output");
TEST_CASE("host version: the installed version.dll's, this build's without one, or --host-version (#544)", "[game_tests]") { main_steps.step("host version: the installed version.dll's, this build's without one, or --host-version (#544)"); }
TEST_CASE("a game folder without plugins is fine, one that is not a game folder cannot be checked", "[game_tests]") { main_steps.step("a game folder without plugins is fine, one that is not a game folder cannot be checked"); }
TEST_CASE("plugins are resolved as at start-up: order, skips and their reasons", "[game_tests]") { main_steps.step("plugins are resolved as at start-up: order, skips and their reasons"); }
TEST_CASE("what the player disabled does not make the check fail", "[game_tests]") { main_steps.step("what the player disabled does not make the check fail"); }
TEST_CASE("overlapping code ranges of plugins that load together are warnings", "[game_tests]") { main_steps.step("overlapping code ranges of plugins that load together are warnings"); }
TEST_CASE("plugins in mods: approved, pending, conflicting, shadowed and invalid ones with their reasons", "[game_tests]") { main_steps.step("plugins in mods: approved, pending, conflicting, shadowed and invalid ones with their reasons"); }
TEST_CASE("plugins in mods: an update loads the approved copy; a missing copy is reported, not made", "[game_tests]") { main_steps.step("plugins in mods: an update loads the approved copy; a missing copy is reported, not made"); }
TEST_CASE("plugin inventory: every folder, checked once, and the approved copies that may load", "[game_tests]") { main_steps.step("plugin inventory: every folder, checked once, and the approved copies that may load"); }
TEST_CASE("plugins in mods: a dlc_load.json or trust.toml that does not parse is a problem", "[game_tests]") { main_steps.step("plugins in mods: a dlc_load.json or trust.toml that does not parse is a problem"); }
TEST_CASE("output formats", "[game_tests]") { main_steps.step("output formats"); }
TEST_CASE("anvil.toml warnings and the start journal's decision (design §10, §16)", "[game_tests]") { main_steps.step("anvil.toml warnings and the start journal's decision (design §10, §16)"); }
TEST_CASE("a hold in trust.toml: anvil check --game skips the plugin with held, or loads it overruled (ADR 0016 A2)", "[game_tests]") { main_steps.step("a hold in trust.toml: anvil check --game skips the plugin with held, or loads it overruled (ADR 0016 A2)"); }
TEST_CASE("the team's list: source levels, withdrawals, blocks and who approved (ADR 0016, design §16)", "[game_tests]") { main_steps.step("the team's list: source levels, withdrawals, blocks and who approved (ADR 0016, design §16)"); }
TEST_CASE("anvil.exe check --game: arguments, exit codes and output", "[game_tests]") { main_steps.step("anvil.exe check --game: arguments, exit codes and output"); }

