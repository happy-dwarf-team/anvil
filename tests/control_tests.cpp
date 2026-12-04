// anvil.control (src/control/anvil_control.h, design §15): editing anvil.toml
// for "disable at the next start", reading crash reports back, safe mode's
// exclusions, the log tail and the service table the overlay calls.
#include "core/anvil_toml_edit.hpp"
#include "core/c_api.hpp"
#include "core/catalog_signature.hpp"
#include "core/control.hpp"
#include "core/crash_history.hpp"
#include "core/discovery.hpp"
#include "core/list_declined.hpp"
#include "core/log.hpp"
#include "core/mod_plugins.hpp"
#include "core/plugin_hash.hpp"
#include "core/plugin_inventory.hpp"
#include "core/resolver.hpp"
#include "core/safe_mode.hpp"
#include "core/services.hpp"
#include "core/withdrawn_kept.hpp"
#include "core/settings.hpp"
#include "plugin_set_fixture.hpp"

#include <windows.h>

#include <anvil/anvil_game.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <new>
#include <stdexcept>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace anvil;
namespace fs = std::filesystem;

std::string edit(std::string_view text, std::string_view id) {
    std::string error;
    const auto out = with_disabled_plugin(text, id, error);
    if (!out) std::printf("  edit error: %s\n", error.c_str());
    return out.value_or("<error>");
}

bool edit_fails(std::string_view text, std::string_view id, std::string& error) {
    error.clear();
    return !with_disabled_plugin(text, id, error).has_value() && !error.empty();
}

std::string read_file(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

void write_file(const fs::path& file, std::string_view text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

// One folder per process: a second run of these tests at the same time does not share it.
fs::path fresh_dir(const char* name) {
    const fs::path dir = fs::temp_directory_path() / (std::string(name) + "-" + std::to_string(GetCurrentProcessId()));
    std::error_code ignored;
    fs::remove_all(dir, ignored);
    fs::create_directories(dir);
    return dir;
}

// A report in the core's format 1 (only the keys parse_crash_summary reads,
// laid out as build_report writes them).
std::string report_json(const std::string& level, const std::vector<std::string>& plugins, bool before_ready,
                        const std::string& summary = "", const std::string& issues_url = "") {
    std::string j = "{\n  \"format\": 1,\n  \"anvil\": \"1.1.0\",\n  \"time\": \"2026-10-20 18:05:11\",\n";
    j += std::string("  \"seconds_since_start\": 3.5,\n  \"before_game_ready\": ") + (before_ready ? "true" : "false") +
         ",\n  \"safe_mode\": false,\n  \"unfinished_starts\": 1,\n";
    j += "  \"exception\": {\"code\": \"0xC0000005\", \"name\": \"access violation\"},\n  \"thread\": 7,\n";
    j += "  \"main_thread\": true,\n  \"level\": \"" + level + "\",\n  \"summary\": \"" + summary + "\",\n";
    j += "  \"plugins_involved\": [";
    for (size_t i = 0; i < plugins.size(); ++i) j += (i ? ", \"" : "\"") + plugins[i] + "\"";
    j += "],\n  \"issues\": [";
    if (!issues_url.empty()) j += "{\"plugin\": \"" + plugins.front() + "\", \"url\": \"" + issues_url + "\"}";
    j += "],\n  \"stack\": [\n  ],\n  \"plugins\": [\n    {\"id\": \"x\", \"issues\": \"https://wrong\"}\n  ]\n}\n";
    return j;
}

constexpr const char* kOverlaySchema = R"toml(
[setting.panel_key]
type = "key"
default = "Ctrl+Shift+F12"
label = "Panel key"
restart = false

[setting.scale]
type = "float"
default = 1
min = 0.5
max = 2
label = "Scale"
restart = false

[setting.mode]
type = "enum"
values = [{ name = "off", label = "Off" }, { name = "on", label = "On" }]
default = "on"
label = "Mode"

[setting.title]
type = "string"
default = "Anvil"
label = "Title"
restart = false

[setting.count]
type = "int"
default = 3
min = 1
max = 9
step = 1
label = "Count"

[setting.notify]
type = "bool"
default = true
label = "Notify"
restart = false
)toml";

// A plugin of the start, as the start resolves it: plugin.toml with `extra`
// and version 1.2.3, settings.toml from `schema`, the player's values under
// `data_root`. When it `loads`, its entry is mod-probe's DLL, so its load
// succeeds; otherwise its DLL is missing and its load fails.
anvil::ResolvedPlugin& add_plugin(TestStart& start, const std::string& id, bool loads, const std::string& extra,
                                  const fs::path& data_root, const char* schema = nullptr,
                                  const std::string& phase = "main") {
    anvil::ResolvedPlugin& r = start.add(plugin_toml(id, extra, "1.2.3", phase));
    if (loads) r.manifest.entry = narrow((mod_probe_dir() / "mod-probe.dll").wstring());
    r.data_dir = data_root / id;
    if (schema != nullptr) {
        auto parsed = parse_settings_text(schema);
        if (!parsed.file) std::printf("  schema error: %s\n", parsed.error.c_str());
        r.settings = std::move(*parsed.file);
    }
    return r;
}

// The player's choices of a plugin added by hand, as the start plan reads them
// (ADR 0023): its file under data_dir, anvil.toml above anvil/data, Automatic
// for `mods`. Its modules and profile at this start follow from them.
void read_choices(anvil::ResolvedPlugin& r, const std::vector<anvil::PlaysetMod>& mods = {}) {
    static const anvil::SettingsFile none;
    anvil::PluginChoices c =
        anvil::read_plugin_choices(r.settings ? *r.settings : none, r.manifest, r.data_dir / "settings.toml",
                                   r.data_dir.parent_path().parent_path() / "anvil.toml", mods);
    r.choices = std::move(c.state);
    r.effective = std::move(c.start);
    r.modules_on = r.effective->modules_on;
    r.profile = r.effective->profile;
}

const char* const kChoicesHead = ": your own choices. Anvil Manager and the overlay write this file.\nanvil-format = 2\n";

struct Text {
    std::string value;
    static void sink(void* context, const char* text, size_t size) {
        static_cast<Text*>(context)->value.assign(text, size);
    }
};

bool contains_text(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

int g_notified = 0;
void count_notification(AnvilSetting, void*) { ++g_notified; }

// The overlay Anvil ships, as the runtime names it to anvil.control
// (ControlSources::overlay, shipped_overlay): a handle these tests make.
AnvilPlugin* test_overlay() {
    static AnvilPlugin handle;
    handle.name = "anvil-overlay";
    return &handle;
}

// The writes anvil.control gives that overlay (design §15, "Who writes").
const AnvilControlWrites& writes_of(const AnvilControlService& svc) {
    const AnvilControlWrites* writes = svc.writes(test_overlay());
    if (writes == nullptr) {
        std::printf("  anvil.control gave the tests' overlay no writes\n");
        std::abort();
    }
    return *writes;
}

// Functions of the C API's shapes that throw (anvil#457).
AnvilResult api_out_of_memory(int) { throw std::bad_alloc(); }
AnvilResult api_other(int) { throw std::runtime_error("broken"); }
AnvilResult api_answers(int x) { return x == 1 ? ANVIL_OK : ANVIL_ERROR_NOT_FOUND; }
uint32_t api_count() { throw std::bad_alloc(); }
int api_found(const char*) { throw std::bad_alloc(); }
const char* api_text() { throw std::bad_alloc(); }
const wchar_t* api_path() { throw std::bad_alloc(); }
const void* api_pointer() { throw std::bad_alloc(); }
int g_api_void_calls = 0;
void api_void(int*) {
    ++g_api_void_calls;
    throw std::runtime_error("broken");
}

}  // namespace

void control_tests() {
    run("C API boundary: no exception leaves a call, each type answers its nothing", [] {
        static_assert(noexcept(c_api<api_out_of_memory>(0)));
        CHECK(c_api<api_out_of_memory>(0) == ANVIL_ERROR_OUT_OF_MEMORY);
        CHECK(c_api<api_other>(0) == ANVIL_ERROR_INTERNAL);
        CHECK(c_api<api_answers>(1) == ANVIL_OK && c_api<api_answers>(2) == ANVIL_ERROR_NOT_FOUND);
        CHECK(c_api<api_count>() == 0);
        CHECK(c_api<api_found>("x") == 0);
        const char* text = c_api<api_text>();
        CHECK(text != nullptr && text[0] == '\0');
        const wchar_t* path = c_api<api_path>();
        CHECK(path != nullptr && path[0] == L'\0');
        CHECK(c_api<api_pointer>() == nullptr);
        c_api<api_void>(nullptr);
        CHECK(g_api_void_calls == 1);
    });
    run("anvil.toml edit: the shipped file keeps its comments", [] {
        const std::string shipped = read_file(fs::path(ANVIL_SOURCE_DIR) / "dist" / "anvil.toml");
        CHECK(shipped.find("disabled_plugins = []") != std::string::npos);
        std::string expected = shipped;
        expected.replace(expected.find("disabled_plugins = []"), 21, "disabled_plugins = [\"bellows\"]");
        CHECK(edit(shipped, "bellows") == expected);
        const std::string twice = edit(expected, "tongs");
        CHECK(twice.find("disabled_plugins = [\"bellows\", \"tongs\"]") != std::string::npos);
        CHECK(edit(twice, "tongs") == twice);  // already listed: unchanged
    });

    run("anvil.toml edit: lists of every shape", [] {
        CHECK(edit("", "x") == "disabled_plugins = [\"x\"]\n");
        CHECK(edit("disabled_plugins = [\"a\"] # keep\n", "x") == "disabled_plugins = [\"a\", \"x\"] # keep\n");
        CHECK(edit("disabled_plugins = [ ]\n", "x") == "disabled_plugins = [\"x\" ]\n");
        CHECK(edit("disabled_plugins = [\n  \"a\", # first\n  \"b\",\n]\n", "x") ==
              "disabled_plugins = [\n  \"a\", # first\n  \"b\", \"x\"\n]\n");
        CHECK(edit("disabled_plugins = [\n  \"a\" # a ] in a comment\n]\n", "x") ==
              "disabled_plugins = [\n  \"a\", \"x\" # a ] in a comment\n]\n");
        CHECK(edit("disabled_plugins = [\"we]ird\", 'li]t', \"\"\"m]\"\"\"]\n", "x") ==
              "disabled_plugins = [\"we]ird\", 'li]t', \"\"\"m]\"\"\", \"x\"]\n");
        CHECK(edit("\"disabled_plugins\" = [\"a\"]\n", "x") == "\"disabled_plugins\" = [\"a\", \"x\"]\n");
        // Non-ASCII comments, CRLF, a BOM.
        CHECK(edit("# zażółć gęślą jaźń\r\ndisabled_plugins = []\r\nenabled = true\r\n", "x") ==
              "# zażółć gęślą jaźń\r\ndisabled_plugins = [\"x\"]\r\nenabled = true\r\n");
        CHECK(edit("enabled = true\r\n", "x") == "enabled = true\r\ndisabled_plugins = [\"x\"]\r\n");
        CHECK(edit("enabled = true", "x") == "enabled = true\ndisabled_plugins = [\"x\"]\n");
        CHECK(edit("\xEF\xBB\xBFlog_level = \"info\"\n", "x") ==
              "\xEF\xBB\xBFlog_level = \"info\"\ndisabled_plugins = [\"x\"]\n");
        // A new key goes before the first table, where it stays top-level.
        CHECK(edit("enabled = true\n\n[extra]\nk = 1\n", "x") ==
              "enabled = true\n\ndisabled_plugins = [\"x\"]\n\n[extra]\nk = 1\n");
        CHECK(edit("enabled = true\n[[list]]\nk = 1\n", "x") ==
              "enabled = true\ndisabled_plugins = [\"x\"]\n\n[[list]]\nk = 1\n");
    });

    run("anvil.toml edit: removing an id and the other lists", [] {
        const auto unlisted = [](std::string_view text, std::string_view id, std::string_view key = "disabled_plugins") {
            std::string error;
            const auto out = with_plugin_listed(text, key, id, false, error);
            if (!out) std::printf("  edit error: %s\n", error.c_str());
            return out.value_or("<error>");
        };
        CHECK(unlisted("disabled_plugins = [\"x\"]\n", "x") == "disabled_plugins = []\n");
        CHECK(unlisted("disabled_plugins = [\"a\", \"x\"] # keep\n", "x") == "disabled_plugins = [\"a\"] # keep\n");
        CHECK(unlisted("disabled_plugins = [\"x\", \"a\"]\n", "x") == "disabled_plugins = [\"a\"]\n");
        CHECK(unlisted("disabled_plugins = [\"a\", 'x' , \"b\"]\n", "x") == "disabled_plugins = [\"a\", \"b\"]\n");
        CHECK(unlisted("disabled_plugins = [\n  \"a\", # first\n  \"x\",\n]\n", "x") ==
              "disabled_plugins = [\n  \"a\", # first\n]\n");
        CHECK(unlisted("disabled_plugins = [\n  \"a\",\n  \"x\" # gone\n]\n", "x") ==
              "disabled_plugins = [\n  \"a\" # gone\n]\n");
        CHECK(unlisted("disabled_plugins = [\"x\", \"a\", \"x\"]\r\n", "x") == "disabled_plugins = [\"a\"]\r\n");
        CHECK(unlisted("\xEF\xBB\xBF" "disabled_plugins = [\"x\"]\n", "x") == "\xEF\xBB\xBF" "disabled_plugins = []\n");
        // A value written with escapes or as a multi-line string is the id the
        // loader reads, so it is found and removed too.
        CHECK(unlisted("disabled_plugins = [\"\\u0062ellows\", \"a\"]\n", "bellows") == "disabled_plugins = [\"a\"]\n");
        CHECK(unlisted("disabled_plugins = [\"a\", \"b\\u0065llows\", \"\"\"bellows\"\"\"]\n", "bellows") ==
              "disabled_plugins = [\"a\"]\n");
        CHECK(unlisted("disabled_plugins = ['''bellows''']\n", "bellows") == "disabled_plugins = []\n");
        // Nothing to remove: the text is unchanged, a missing key included.
        CHECK(unlisted("disabled_plugins = [\"a\"]\n", "x") == "disabled_plugins = [\"a\"]\n");
        CHECK(unlisted("enabled = true\n", "x") == "enabled = true\n");
        // allow_ironman and allow_multiplayer work the same way.
        std::string error;
        CHECK(with_plugin_listed("allow_ironman = []\n", "allow_ironman", "x", true, error) ==
              std::optional<std::string>("allow_ironman = [\"x\"]\n"));
        CHECK(unlisted("allow_multiplayer = [\"x\"]\n", "x", "allow_multiplayer") == "allow_multiplayer = []\n");
        CHECK(!with_plugin_listed("", "log_level", "x", true, error) && error.find("not a list of plugin ids") != std::string::npos);
        // Modules (ADR 0011): enabled_modules and disabled_modules take "<plugin>.<module>", the
        // opt-in lists take both, disabled_plugins only plugin ids.
        CHECK(with_plugin_listed("enabled = true\n", "disabled_modules", "smithy.drill_all", true, error) ==
              std::optional<std::string>("enabled = true\ndisabled_modules = [\"smithy.drill_all\"]\n"));
        CHECK(unlisted("enabled_modules = [\"smithy.sharp_text\", \"a.b\"]\n", "smithy.sharp_text", "enabled_modules") ==
              "enabled_modules = [\"a.b\"]\n");
        CHECK(with_plugin_listed("allow_ironman = [\"tongs\"]\n", "allow_ironman", "smithy.drill_all", true, error) ==
              std::optional<std::string>("allow_ironman = [\"tongs\", \"smithy.drill_all\"]\n"));
        CHECK(!with_plugin_listed("", "enabled_modules", "smithy", true, error) && error.find("is not a module") != std::string::npos);
        CHECK(!with_plugin_listed("", "disabled_plugins", "smithy.drill_all", true, error) &&
              error.find("is not a plugin id") != std::string::npos);
        for (const char* bad : {"smithy.", ".drill", "smithy.Drill", "smithy.1x", "smithy.a-b", "smithy.a.b"}) {
            CHECK(!with_plugin_listed("", "disabled_modules", bad, true, error));
        }
        // An id written with escapes is the id it spells, as the loader reads it.
        CHECK(with_plugin_listed("disabled_plugins = [\"\\u0078\"]\n", "disabled_plugins", "x", false, error) ==
              std::optional<std::string>("disabled_plugins = []\n"));

        const fs::path dir = fresh_dir("anvil-control-toml-remove");
        const fs::path file = dir / "anvil.toml";
        CHECK(set_plugin_listed(file, "disabled_plugins", "x", false, error) && !fs::exists(file));
        write_file(file, "# mine\ndisabled_plugins = [\"bellows\", \"tongs\"]\n");
        CHECK(set_plugin_listed(file, "disabled_plugins", "bellows", false, error));
        CHECK(read_file(file) == "# mine\ndisabled_plugins = [\"tongs\"]\n");
        fs::remove_all(dir);
    });

    run("anvil.toml edit: refusals", [] {
        std::string error;
        CHECK(edit_fails("", "Bad Id", error) && error.find("not a plugin id") != std::string::npos);
        CHECK(edit_fails("", "", error));
        CHECK(edit_fails("", std::string(65, 'a'), error));
        CHECK(edit_fails("enabled = \n", "x", error) && error.find("does not parse") != std::string::npos);
        CHECK(edit_fails("disabled_plugins = \"x\"\n", "y", error) && error.find("not a list") != std::string::npos);
    });

    run("anvil.toml edit: trusted_list, the opt-in (ADR 0016 point 23)", [] {
        std::string error;
        const auto on = [&](std::string_view text) { return with_trusted_list(text, true, error).value_or("<refused>"); };
        const auto off = [&](std::string_view text) { return with_trusted_list(text, false, error).value_or("<refused>"); };
        CHECK(on("") == "trusted_list = true\n");
        CHECK(off("") == "");  // missing is off
        CHECK(on("enabled = true") == "enabled = true\ntrusted_list = true\n");
        CHECK(on("# mine\r\nenabled = true\r\n") == "# mine\r\nenabled = true\r\ntrusted_list = true\r\n");
        CHECK(on("enabled = true\n\n[tongs]\ninput = true\n") ==
              "enabled = true\n\ntrusted_list = true\n\n[tongs]\ninput = true\n");
        CHECK(off("trusted_list = true  # me\nenabled = true\n") == "trusted_list = false  # me\nenabled = true\n");
        CHECK(on("trusted_list=false#x\n") == "trusted_list=true#x\n");
        CHECK(on("trusted_list = true\n") == "trusted_list = true\n");
        CHECK(off("trusted_list = false\n") == "trusted_list = false\n");
        CHECK(on("trusted_list = \"yes\" # typo\n") == "trusted_list = true # typo\n");
        CHECK(off("trusted_list = 1\n") == "trusted_list = false\n");
        CHECK(on("\xEF\xBB\xBF" "enabled = true\n") == "\xEF\xBB\xBF" "enabled = true\ntrusted_list = true\n");
        CHECK(!with_trusted_list("trusted_list = [true]\n", true, error) && error.find("not a single value") != std::string::npos);
        CHECK(!with_trusted_list("trusted_list = \n", true, error) && error.find("does not parse") != std::string::npos);
        // On the file: a missing file stays missing when turned off.
        const fs::path dir = fresh_dir("anvil-control-trusted-list");
        const fs::path file = dir / "anvil" / "anvil.toml";
        CHECK(set_trusted_list(file, false, error) && !fs::exists(file));
        CHECK(set_trusted_list(file, true, error) && read_file(file) == "trusted_list = true\n");
        CHECK(read_anvil_settings(file).trusted_list);
        CHECK(set_trusted_list(file, false, error) && read_file(file) == "trusted_list = false\n");
        CHECK(!read_anvil_settings(file).trusted_list && !fs::exists(dir / "anvil" / "anvil.toml.anvil-new"));
    });

    run("anvil.toml edit: the file is replaced in one step", [] {
        const fs::path dir = fresh_dir("anvil-control-toml");
        const fs::path file = dir / "anvil" / "anvil.toml";
        std::string error;
        CHECK(add_disabled_plugin(file, "bellows", error));  // a missing file is an empty one
        CHECK(read_file(file) == "disabled_plugins = [\"bellows\"]\n");
        write_file(file, "# mine\nenabled = true\ndisabled_plugins = [\"a\"]  # player\nprofile = false\n");
        CHECK(add_disabled_plugin(file, "tongs", error));
        CHECK(read_file(file) == "# mine\nenabled = true\ndisabled_plugins = [\"a\", \"tongs\"]  # player\nprofile = false\n");
        CHECK(!fs::exists(dir / "anvil" / "anvil.toml.anvil-new"));
        const AnvilSettings read = read_anvil_settings(file);
        CHECK(read.error.empty() && read.disabled_plugins == std::vector<std::string>({"a", "tongs"}));
        CHECK(add_disabled_plugin(file, "tongs", error));  // already listed
        write_file(file, "enabled = = true\n");
        CHECK(!add_disabled_plugin(file, "x", error) && read_file(file) == "enabled = = true\n");
        fs::remove_all(dir);
    });

    run("crash history: names, summaries, attribution", [] {
        const fs::path dir = fresh_dir("anvil-control-crashes");
        write_file(dir / "2026-10-19_10-00-00.json", report_json("no_plugin", {}, false));
        write_file(dir / "2026-10-20_18-05-11.json",
                   report_json("in_plugin_code", {"anvil-overlay", "tongs"}, true,
                               "in plugin anvil-overlay's code, \\\"quoted\\\" caf\\u00e9 \\ud83d\\ude00",
                               "https://example.org/issues"));
        write_file(dir / "2026-10-20_18-05-11-2.json", "{\n  \"format\": 1,\n  \"level\": \"plugin_on_");  // partial
        write_file(dir / "not-a-report.txt", "x");
        const auto names = crash_report_names(dir);
        CHECK(names == std::vector<std::string>({"2026-10-20_18-05-11-2", "2026-10-20_18-05-11", "2026-10-19_10-00-00"}));
        const auto crash = load_crash_summary(dir, "2026-10-20_18-05-11");
        CHECK(crash.has_value());
        CHECK(crash->name == "2026-10-20_18-05-11" && crash->level == "in_plugin_code" && crash->before_game_ready);
        CHECK(crash->plugins == std::vector<std::string>({"anvil-overlay", "tongs"}));
        CHECK(crash->summary == "in plugin anvil-overlay's code, \"quoted\" caf\xC3\xA9 \xF0\x9F\x98\x80");
        CHECK(crash->issues == "https://example.org/issues");
        CHECK(crash->time == "2026-10-20 18:05:11");
        CHECK(crash_in_plugin(*crash, "anvil-overlay") && crash_in_plugin(*crash, "tongs"));
        CHECK(!crash_in_plugin(*crash, "anvil-game"));
        const auto partial = load_crash_summary(dir, "2026-10-20_18-05-11-2");
        CHECK(partial && partial->level.empty() && partial->plugins.empty() && !partial->before_game_ready);
        CHECK(!load_crash_summary(dir, "missing").has_value());
        // Cut off right after a list's key: nothing is read at or past the end
        // (the byte after the view is a '[' here, as it would be in a longer file).
        for (const char* key : {"plugins_involved", "issues"}) {
            const std::string text = std::string("{\n  \"") + key + "\": [\"x\"]";
            const std::string_view cut = std::string_view(text).substr(0, text.find('['));
            const CrashSummary s = parse_crash_summary(cut);
            CHECK(s.plugins.empty() && s.issues.empty());
        }
        CrashSummary on_stack = *crash;
        on_stack.level = "plugin_on_stack";
        CHECK(!crash_in_plugin(on_stack, "anvil-overlay"));
        on_stack.level = "in_plugin_change";
        CHECK(crash_in_plugin(on_stack, "anvil-overlay"));
        CHECK(crash_report_names(dir / "missing").empty());
        fs::remove_all(dir);
    });

    run("crash history: the newest report by creation time, when the clocks went back (T5)", [] {
        const fs::path dir = fresh_dir("anvil-control-crashes-dst");
        // 02:45 before the clocks went back, then 02:10 local, 25 minutes later.
        write_file(dir / "2026-10-25_02-45-00.json", report_json("no_plugin", {}, true));
        write_file(dir / "2026-10-25_02-10-00.json", report_json("no_plugin", {}, true));
        write_file(dir / "2026-10-25_01-00-00.json", report_json("no_plugin", {}, true));
        const auto created = [&](const char* name, unsigned long long minutes) {
            const HANDLE file = CreateFileW((dir / name).c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr,
                                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            CHECK(file != INVALID_HANDLE_VALUE);
            const unsigned long long time = 134000000000000000ULL + minutes * 600000000ULL;
            const FILETIME at{static_cast<DWORD>(time), static_cast<DWORD>(time >> 32)};
            CHECK(SetFileTime(file, &at, nullptr, nullptr));
            CloseHandle(file);
        };
        created("2026-10-25_01-00-00.json", 0);
        created("2026-10-25_02-45-00.json", 105);
        created("2026-10-25_02-10-00.json", 130);
        CHECK(crash_report_names(dir) ==
              std::vector<std::string>({"2026-10-25_02-10-00", "2026-10-25_02-45-00", "2026-10-25_01-00-00"}));
        fs::remove_all(dir);
    });

    run("safe mode: a standard plugin the crash was in is left out", [] {
        CHECK(loads_in_safe_mode("anvil-game") && loads_in_safe_mode("anvil-overlay") && !loads_in_safe_mode("tongs"));
        const fs::path dir = fresh_dir("anvil-control-safe");
        write_file(dir / "2026-10-20_10-00-00.json", report_json("in_plugin_code", {"anvil-overlay"}, true, "in X"));
        write_file(dir / "2026-10-20_11-00-00.json", report_json("in_plugin_code", {"anvil-game"}, false));
        write_file(dir / "2026-10-20_12-00-00.json", report_json("plugin_on_stack", {"anvil-game"}, true));
        // The reports of the two failed starts (the start journal picks them).
        const std::vector<CrashSummary> crashes = {*load_crash_summary(dir, "2026-10-20_12-00-00"),
                                                   *load_crash_summary(dir, "2026-10-20_10-00-00")};
        const std::string reason = anvil::i18n::english(safe_mode_exclusion("anvil-overlay", crashes));
        CHECK(reason.find("safe mode") == 0 && reason.find("in X") != std::string::npos &&
              reason.find("2026-10-20_10-00-00") != std::string::npos);
        CHECK(safe_mode_exclusion("anvil-game", crashes).empty());  // only on the stack
        CHECK(crash_plugins(crashes) == std::vector<std::string>({"anvil-overlay"}));
        CHECK(safe_mode_exclusion("anvil-overlay", {crashes[0]}).empty());
        CHECK(!load_crash_summary(dir / "missing", "2026-10-20_12-00-00"));
        fs::remove_all(dir);
    });

    run("text files: the tail of a log", [] {
        const fs::path dir = fresh_dir("anvil-control-tail");
        const fs::path log = dir / "anvil.log";
        write_file(log, "\xEF\xBB\xBFone\r\ntwo\r\nthree\r\n");
        CHECK(read_text_tail(log, 10, 4096) == "one\r\ntwo\r\nthree\r\n");
        CHECK(read_text_tail(log, 2, 4096) == "two\r\nthree\r\n");
        CHECK(read_text_tail(log, 10, 12) == "three\r\n");  // the cut first line is dropped
        CHECK(read_text_tail(dir / "missing.log", 10, 4096).empty());
        write_file(log, "a\nb");  // no newline at the end
        CHECK(read_text_tail(log, 1, 4096) == "b");
        CHECK(read_text_file(log, 3) == "a\nb" && !read_text_file(log, 2).has_value());
        fs::remove_all(dir);
    });

    run("log: warnings are kept for the overlay", [] {
        const size_t before = Log::instance().warning_count();
        Log::instance().write(ANVIL_LOG_WARNING, "control-test", "a warning");
        Log::instance().write(ANVIL_LOG_INFO, "control-test", "not kept");
        Log::instance().write(ANVIL_LOG_ERROR, "control-test", "an error");
        const auto lines = Log::instance().warnings();
        CHECK(Log::instance().warning_count() == before + 2 || before + 2 > Log::kMaxWarnings);
        if (lines.size() >= 2 && before + 2 <= Log::kMaxWarnings) {
            CHECK(lines[lines.size() - 2] == "[control-test] a warning" && lines.back() == "[control-test] an error");
        }
    });

    run("log: a message that is not UTF-8 is written as Windows-1252 read into UTF-8", [] {
        CHECK(log_text("caf\xC3\xA9 \xF0\x9F\x98\x80") == "caf\xC3\xA9 \xF0\x9F\x98\x80");  // UTF-8 stays
        CHECK(log_text("") == "");
        // The game's own text: Windows-1252 "Kraków" and "€".
        CHECK(log_text("Krak\xF3w \x80") == "Krak\xC3\xB3w \xE2\x82\xAC");
        // A valid start is kept; from the first bad byte on, every byte is one character.
        CHECK(log_text("\xC3\xA9 \xC3") == "\xC3\xA9 \xC3\x83");
        CHECK(log_text("\xED\xA0\x80") == "\xC3\xAD\xC2\xA0\xE2\x82\xAC");  // a surrogate is not UTF-8
        CHECK(log_text("\xC0\xAF") == "\xC3\x80\xC2\xAF");                  // nor an overlong form
        CHECK(log_text("\x81\x8D\x8F\x90\x9D") == "\xC2\x81\xC2\x8D\xC2\x8F\xC2\x90\xC2\x9D");  // unassigned
        const size_t before = Log::instance().warning_count();
        Log::instance().write(ANVIL_LOG_WARNING, "control-test", "Krak\xF3w");
        const auto lines = Log::instance().warnings();
        if (before < Log::kMaxWarnings) CHECK(lines.back() == "[control-test] Krak\xC3\xB3w");
    });

    run("control: setting text and the plugin-set hash", [] {
        auto schema = parse_settings_text(kOverlaySchema);
        CHECK(schema.file.has_value());
        if (!schema.file) {
            std::printf("  %s\n", schema.error.c_str());
            return;
        }
        for (const Setting& s : schema.file->settings) {
            const std::string text = setting_text(s, s.default_value);
            std::string error;
            const auto back = parse_setting_text(s, text, error);
            CHECK(back.has_value() && *back == s.default_value);
        }
        CHECK(setting_text(*schema.file->find("panel_key"), schema.file->find("panel_key")->default_value) ==
              "Ctrl+Shift+F12");
        CHECK(setting_text(*schema.file->find("mode"), schema.file->find("mode")->default_value) == "on");
        CHECK(setting_text(*schema.file->find("scale"), SettingValue{0, 1.25, {}}) == "1.25");
        CHECK(plugin_set_hash({}).empty());
        const std::string h = plugin_set_hash({"b 1.0.0", "a 2.0.0"});
        CHECK(h.size() == 19 && h[4] == '-' && h[9] == '-' && h[14] == '-');
        CHECK(h == plugin_set_hash({"a 2.0.0", "b 1.0.0"}));
        CHECK(h != plugin_set_hash({"a 2.0.0", "b 1.0.1"}));
        // The multiplayer code adds Anvil's version to the lines, and is "" when nothing acts.
        CHECK(multiplayer_code("1.29.0", {}).empty());
        CHECK(multiplayer_code("1.29.0", {"a 2.0.0"}) == plugin_set_hash({"a 2.0.0", "anvil 1.29.0"}));
        CHECK(multiplayer_code("1.29.0", {"a 2.0.0"}) != multiplayer_code("1.28.0", {"a 2.0.0"}));
    });

    run("multiplayer code: the bytes that loaded and Anvil's version (design §13)", [] {
        const fs::path dir = fresh_dir("anvil-control-mp-code");
        // Three folders of one plugin with the same id and version: b differs
        // from a by one byte, c is a copy of a.
        const auto folder = [&](const char* name, std::string_view data) {
            fs::create_directories(dir / name);
            write_file(dir / name / "data.txt", data);
            return dir / name;
        };
        const fs::path a = folder("a", "flip_ratio = 1.5"), b = folder("b", "flip_ratio = 1.6"), c = folder("c", "flip_ratio = 1.5");
        // The code of a start with lode from `from`: a local plugin, or one from a
        // mod whose approved copy it is (`approved`), and the hash it loaded with.
        const auto code = [&](const fs::path& from, const char* version, bool approved, std::string* loaded = nullptr) {
            TestStart start;
            ResolvedPlugin& r = start.add(plugin_toml("lode", "", "1.2.3", "main"), from);
            r.manifest.entry = narrow((mod_probe_dir() / "mod-probe.dll").wstring());
            r.manifest.affects_gameplay = true;
            if (approved) r.approved_hash = hash_plugin_folder(from).sha256;
            start.make();
            CHECK(start.load("lode") != nullptr);
            if (loaded != nullptr) *loaded = start.plugin("lode").loaded_hash();
            ControlSources sources;
            sources.anvil_dir = dir / "anvil";
            sources.anvil_version = version;
            sources.plugins = &start.set();
            sources.overlay = test_overlay();
            Control control(sources);
            control.loading_done();
            AnvilControlStatus s{};
            s.size = sizeof(s);
            control.service()->status(&s);
            CHECK(std::string(s.next_game_hash).empty());  // lode offers no multiplayer
            return std::string(s.gameplay_hash);
        };
        std::string loaded;
        const std::string local_a = code(a, "1.29.0", false, &loaded);
        CHECK(loaded == hash_plugin_folder(a).sha256 && loaded.size() == 64);
        CHECK(local_a == multiplayer_code("1.29.0", {"lode 1.2.3 " + loaded}));
        // The same id and version with other bytes is another code; the same bytes the same one.
        CHECK(code(b, "1.29.0", false) != local_a);
        CHECK(code(c, "1.29.0", false) == local_a);
        // Another Anvil is another code.
        CHECK(code(a, "1.28.0", false) != local_a);
        // From a mod, the approved hash checked at load: the same bytes, the same code.
        CHECK(code(a, "1.29.0", true, &loaded) == local_a && loaded == hash_plugin_folder(a).sha256);
    });

    run("control: status, plugins and the service table", [] {
        const fs::path dir = fresh_dir("anvil-control-service");
        const fs::path anvil = dir / "anvil";
        TestStart start;
        add_plugin(start, "anvil-overlay", true, "", anvil / "data", kOverlaySchema, "early");
        add_plugin(start, "gameplay", true,
                   "issues = \"https://example.org/g\"\ndescription = \"Moves armies.\"\nauthors = [\"A\", \"B\"]\n", anvil / "data")
            .manifest.affects_gameplay = true;
        add_plugin(start, "broken", false, "", anvil / "data");
        start.skip(skipped_for("off", "disabled in anvil.toml", anvil / "plugins" / "off", SkipKind::other, true));
        start.skip(skipped_for("tongs", "safe mode", anvil / "plugins" / "tongs"));
        start.make();
        for (const char* id : {"anvil-overlay", "gameplay", "broken"}) start.load(id);
        ControlSources sources;
        sources.anvil_dir = anvil;
        sources.anvil_version = "1.1.0";
        sources.game_build = "eu4-1.37.5-steam-win64";
        sources.plugins = &start.set();
        sources.disabled = {"off"};
        sources.safe_mode = true;
        sources.unfinished_starts = 2;
        sources.overlay = test_overlay();
        Control control(sources);
        const AnvilControlService& svc = *control.service();
        CHECK(svc.size == sizeof(AnvilControlService));

        AnvilControlStatus status{};
        status.size = sizeof(status);
        svc.status(&status);
        CHECK(status.size == sizeof(status) && status.safe_mode == 1 && status.unfinished_starts == 2);
        CHECK(std::string(status.anvil_version) == "1.1.0" && std::string(status.game_build) == "eu4-1.37.5-steam-win64");
        CHECK(status.plugins == 5 && status.skipped == 2 && status.loading_done == 0 && status.loaded == 0);
        AnvilControlPlugin p{};
        p.size = sizeof(p);
        CHECK(svc.plugin(0, &p) == 1 && std::string(p.state) == "pending");  // states only after loading

        control.loading_done();
        svc.status(&status);
        CHECK(status.loading_done == 1 && status.loaded == 2 && status.failed == 1 && status.session == 0);
        // Its folder does not exist, so the code has '?' for its bytes, and the log says why.
        CHECK(status.gameplay_active == 1 &&
              std::string(status.gameplay_hash) == multiplayer_code("1.1.0", {"gameplay 1.2.3 ?"}));
        CHECK(start.logged_containing("cannot hash its folder for the multiplayer code") == 1);
        CHECK(start.plugin("anvil-overlay").loaded_hash().empty());  // it does not change the game: not hashed
        CHECK(svc.plugin(0, &p) == 1 && std::string(p.id) == "anvil-overlay" && std::string(p.version) == "1.2.3");
        CHECK(std::string(p.state) == "loaded" && p.early == 1 && p.settings == 6 && p.disabled_next_start == 0);
        CHECK(svc.plugin(1, &p) == 1 && p.affects_gameplay == 1 && std::string(p.issues) == "https://example.org/g");
        // A plugin's description and authors as plugin.toml has them (appended in 1.29); "" when it has
        // none, or when plugin.toml is not known. A caller built before them gets only its part.
        CHECK(std::string(p.description) == "Moves armies." && std::string(p.authors) == "A, B");
        AnvilControlPlugin before{};
        before.size = offsetof(AnvilControlPlugin, description);
        CHECK(svc.plugin(1, &before) == 1 && before.description == nullptr && before.authors == nullptr &&
              before.repository != nullptr && before.size == offsetof(AnvilControlPlugin, description));
        CHECK(svc.plugin(0, &p) == 1 && std::string(p.description).empty() && std::string(p.authors).empty());
        CHECK(svc.plugin(3, &p) == 1 && std::string(p.id) == "off" && std::string(p.description).empty() &&
              std::string(p.authors).empty());
        CHECK(svc.plugin(2, &p) == 1 && std::string(p.state) == "failed" &&
              std::string(p.reason).starts_with("cannot load broken.dll (error "));
        CHECK(svc.plugin(3, &p) == 1 && std::string(p.id) == "off" && std::string(p.state) == "skipped" &&
              p.disabled == 1 && p.disabled_next_start == 1 && std::string(p.name).empty());
        CHECK(svc.plugin(4, &p) == 1 && std::string(p.reason) == "safe mode" && p.disabled == 0);
        CHECK(svc.plugin(5, &p) == 0);

        Text text;
        CHECK(status.warnings == Log::instance().warning_count());
        if (status.warnings > 0) CHECK(svc.warning(0, Text::sink, &text) == 1 && !text.value.empty());
        CHECK(svc.warning(status.warnings, Text::sink, &text) == 0);

        // Settings.
        CHECK(svc.setting_count("anvil-overlay") == 6 && svc.setting_count("gameplay") == 0 &&
              svc.setting_count("missing") == 0 && svc.setting_count(nullptr) == 0);
        AnvilControlSetting info{};
        info.size = sizeof(info);
        CHECK(svc.setting_info("anvil-overlay", 0, &info) == 1 && std::string(info.name) == "panel_key" &&
              std::string(info.label) == "Panel key" && info.type == ANVIL_CONTROL_SETTING_KEY && info.restart == 0);
        CHECK(svc.setting_info("anvil-overlay", 1, &info) == 1 && info.type == ANVIL_CONTROL_SETTING_FLOAT &&
              info.has_min && info.min == 0.5 && info.has_max && info.max == 2.0 && !info.has_step);
        CHECK(svc.setting_info("anvil-overlay", 4, &info) == 1 && info.type == ANVIL_CONTROL_SETTING_INT &&
              info.min == 1.0 && info.max == 9.0 && info.has_step && info.step == 1.0 && info.restart == 1);
        CHECK(svc.setting_info("anvil-overlay", 2, &info) == 1 && info.options == 2 &&
              std::string(info.label) == "Mode");
        CHECK(svc.setting_info("anvil-overlay", 6, &info) == 0);
        const char* name = nullptr;
        const char* label = nullptr;
        CHECK(svc.setting_option("anvil-overlay", 2, 1, &name, &label) == 1 && std::string(name) == "on" &&
              std::string(label) == "On");
        CHECK(svc.setting_option("anvil-overlay", 2, 2, &name, &label) == 0);
        CHECK(svc.setting_value("anvil-overlay", 0, ANVIL_CONTROL_VALUE_CURRENT, Text::sink, &text) == 1 &&
              text.value == "Ctrl+Shift+F12");
        CHECK(svc.setting_value("anvil-overlay", 0, 7, Text::sink, &text) == 0);

        PluginSettings& settings = start.plugin("anvil-overlay").settings();
        g_notified = 0;
        CHECK(settings.subscribe(0, count_notification, nullptr) == ANVIL_OK);
        AnvilControlResult result{};
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "anvil-overlay", 0, "Ctrl+F11", &result) == ANVIL_OK);
        CHECK(result.applied == 1 && result.saved == 1 && result.notified == 1 && g_notified == 1);
        CHECK(svc.setting_value("anvil-overlay", 0, ANVIL_CONTROL_VALUE_CURRENT, Text::sink, &text) == 1 &&
              text.value == "Ctrl+F11");
        CHECK(read_file(anvil / "data" / "anvil-overlay" / "settings.toml").find("panel_key = \"Ctrl+F11\"") !=
              std::string::npos);
        // restart = true: saved now, current at the next start.
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "anvil-overlay", 4, "7", &result) == ANVIL_OK && result.applied == 0 &&
              result.saved == 1);
        CHECK(svc.setting_value("anvil-overlay", 4, ANVIL_CONTROL_VALUE_CURRENT, Text::sink, &text) && text.value == "3");
        CHECK(svc.setting_value("anvil-overlay", 4, ANVIL_CONTROL_VALUE_SAVED, Text::sink, &text) && text.value == "7");
        CHECK(svc.setting_value("anvil-overlay", 4, ANVIL_CONTROL_VALUE_DEFAULT, Text::sink, &text) && text.value == "3");
        AnvilControlValue value{0, 1.5, nullptr};
        CHECK(writes_of(svc).setting_set(test_overlay(), "anvil-overlay", 1, &value, &result) == ANVIL_OK && result.applied == 1);
        CHECK(settings.get_float(1) == 1.5);
        value = {0, 0, "Overlay"};
        CHECK(writes_of(svc).setting_set(test_overlay(), "anvil-overlay", 3, &value, &result) == ANVIL_OK &&
              std::string(settings.get_string(3)) == "Overlay");
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "anvil-overlay", 4, "99", &result) == ANVIL_ERROR_INVALID_ARGUMENT &&
              result.error[0] != '\0');
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "anvil-overlay", 42, "1", &result) == ANVIL_ERROR_NOT_DECLARED);
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "missing", 0, "1", &result) == ANVIL_ERROR_NOT_FOUND &&
              std::string(result.error) == "no such plugin");
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "anvil-overlay", 0, nullptr, &result) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(writes_of(svc).setting_reset(test_overlay(), "anvil-overlay", 0, &result) == ANVIL_OK && g_notified == 2);
        CHECK(svc.setting_value("anvil-overlay", 0, ANVIL_CONTROL_VALUE_SAVED, Text::sink, &text) &&
              text.value == "Ctrl+Shift+F12");
        CHECK(svc.setting_warning("anvil-overlay", 0, Text::sink, &text) == 0);

        // The log tail.
        write_file(anvil / "anvil.log", "\xEF\xBB\xBF[1] a\r\n[2] b\r\n[3] c\r\n");
        CHECK(svc.log_tail(2, Text::sink, &text) == 2 && text.value == "[2] b\r\n[3] c\r\n");
        CHECK(svc.log_tail(100, Text::sink, &text) == 3);

        // No crash before this start.
        AnvilControlCrash crash{};
        crash.size = sizeof(crash);
        CHECK(svc.previous_crash(&crash) == 0);

        // Disable at the next start.
        CHECK(writes_of(svc).disable_next_start(test_overlay(), "missing", &result) == ANVIL_ERROR_NOT_FOUND && result.error[0] != '\0');
        CHECK(writes_of(svc).disable_next_start(test_overlay(), "gameplay", &result) == ANVIL_OK && result.saved == 1);
        CHECK(read_anvil_settings(anvil / "anvil.toml").disabled_plugins == std::vector<std::string>({"gameplay"}));
        CHECK(svc.plugin(1, &p) == 1 && p.disabled_next_start == 1);
        CHECK(writes_of(svc).disable_next_start(test_overlay(), "tongs", &result) == ANVIL_OK);  // a skipped plugin
        CHECK(read_anvil_settings(anvil / "anvil.toml").disabled_plugins ==
              std::vector<std::string>({"gameplay", "tongs"}));
        write_file(anvil / "anvil.toml", "broken = = 1\n");
        CHECK(writes_of(svc).disable_next_start(test_overlay(), "broken", &result) == ANVIL_ERROR_INTERNAL &&
              std::string(result.error).find("does not parse") != std::string::npos);

        // The team's list (#660): a local plugin's folder hash, and Keep using it.
        CHECK(writes_of(svc).size == sizeof(AnvilControlWrites) && writes_of(svc).keep_withdrawn != nullptr);
        CHECK(svc.plugin_hash("missing", Text::sink, &text) == 0);
        CHECK(svc.plugin_hash(nullptr, Text::sink, &text) == 0);
        const std::string kept(64, 'e');
        CHECK(writes_of(svc).keep_withdrawn(test_overlay(), kept.c_str(), &result) == ANVIL_OK && result.saved == 1);
        CHECK(read_withdrawn_kept(anvil).contains(kept));
        CHECK(writes_of(svc).keep_withdrawn(test_overlay(), "not-a-hash", &result) == ANVIL_ERROR_INVALID_ARGUMENT && result.saved == 0 &&
              result.error[0] != '\0');
        CHECK(writes_of(svc).keep_withdrawn(test_overlay(), nullptr, &result) == ANVIL_ERROR_INVALID_ARGUMENT);

        // The signed catalog (ADR 0021): the overlay records an accepted sequence, raised only.
        CHECK(writes_of(svc).record_catalog_seen(test_overlay(), "trusted.json", 7, &result) == ANVIL_OK && result.saved == 1);
        CHECK(writes_of(svc).record_catalog_seen(test_overlay(), "trusted.json", 5, &result) == ANVIL_OK);
        CHECK(writes_of(svc).record_catalog_seen(test_overlay(), "plugins.json", 3, &result) == ANVIL_OK);
        CHECK(trusted::read_catalog_seen(anvil).trusted == 7 && trusted::read_catalog_seen(anvil).plugins == 3);
        CHECK(writes_of(svc).record_catalog_seen(test_overlay(), "keys.json", 9, &result) == ANVIL_ERROR_INVALID_ARGUMENT &&
              result.error[0] != '\0');
        CHECK(writes_of(svc).record_catalog_seen(test_overlay(), "trusted.json", 0, &result) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(writes_of(svc).record_catalog_seen(test_overlay(), nullptr, 9, &result) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(trusted::read_catalog_seen(anvil).trusted == 7);
        fs::remove_all(dir);
    });

    // anvil_control.h: "Every function may be called from any thread." Readers on
    // several threads while loading ends and settings and the next start change.
    run("control: calls from several threads at once", [] {
        const fs::path dir = fresh_dir("anvil-control-threads");
        const fs::path anvil = dir / "anvil";
        TestStart start;
        add_plugin(start, "anvil-overlay", true, "", anvil / "data", kOverlaySchema, "early");
        add_plugin(start, "gameplay", true, "", anvil / "data").manifest.affects_gameplay = true;
        add_plugin(start, "broken", false, "", anvil / "data");
        start.skip(skipped_for("off", "disabled in anvil.toml", anvil / "plugins" / "off", SkipKind::other, true));
        start.make();
        for (const char* id : {"anvil-overlay", "gameplay", "broken"}) start.load(id);
        write_file(anvil / "anvil.log", "[1] a\r\n[2] b\r\n");
        ControlSources sources;
        sources.anvil_dir = anvil;
        sources.anvil_version = "1.1.0";
        sources.game_build = "eu4-1.37.5-steam-win64";
        sources.plugins = &start.set();
        sources.disabled = {"off"};
        sources.overlay = test_overlay();
        Control control(sources);
        const AnvilControlService& svc = *control.service();

        std::atomic<bool> stop{false};
        std::atomic<int> bad{0};
        std::atomic<long> calls{0};
        std::vector<std::thread> readers;
        for (int r = 0; r < 6; ++r) {
            readers.emplace_back([&] {
                while (!stop.load()) {
                    AnvilControlStatus status{};
                    status.size = sizeof(status);
                    svc.status(&status);
                    if (status.plugins != 4) ++bad;
                    for (uint32_t i = 0; i < 5; ++i) {
                        AnvilControlPlugin p{};
                        p.size = sizeof(p);
                        if (svc.plugin(i, &p) != (i < 4 ? 1 : 0)) ++bad;
                        if (i < 4 && (p.id == nullptr || p.state == nullptr || p.reason_message == nullptr)) ++bad;
                    }
                    Text text;
                    if (svc.setting_value("anvil-overlay", 1, ANVIL_CONTROL_VALUE_CURRENT, Text::sink, &text) != 1) ++bad;
                    if (svc.log_tail(1, Text::sink, &text) != 1) ++bad;
                    AnvilControlCrash crash{};
                    crash.size = sizeof(crash);
                    if (svc.previous_crash(&crash) != 0) ++bad;
                    ++calls;
                }
            });
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        control.loading_done();
        AnvilControlResult result{};
        for (int i = 0; i < 200; ++i) {
            AnvilControlValue value{0, i % 2 == 0 ? 1.5 : 1.0, nullptr};
            if (writes_of(svc).setting_set(test_overlay(), "anvil-overlay", 1, &value, &result) != ANVIL_OK) ++bad;
        }
        if (writes_of(svc).disable_next_start(test_overlay(), "gameplay", &result) != ANVIL_OK) ++bad;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        stop = true;
        for (auto& t : readers) t.join();
        CHECK(bad.load() == 0);
        CHECK(calls.load() > 6);
        std::printf("    %ld rounds of reads on 6 threads\n", calls.load());
        AnvilControlStatus status{};
        status.size = sizeof(status);
        svc.status(&status);
        CHECK(status.loading_done == 1 && status.loaded == 2 && status.failed == 1);
        AnvilControlPlugin p{};
        p.size = sizeof(p);
        CHECK(svc.plugin(1, &p) == 1 && p.disabled_next_start == 1);
        Text text;
        CHECK(svc.setting_value("anvil-overlay", 1, ANVIL_CONTROL_VALUE_CURRENT, Text::sink, &text) == 1 && text.value == "1");
        fs::remove_all(dir);
    });

    run("control: modules in the plugin-set hash and plugin_of (ADR 0011)", [] {
        const fs::path dir = fresh_dir("anvil-control-modules");
        TestStart start;
        add_plugin(start, "smithy", true, R"([[modules]]
id = "ui_fix"
name = "UI fix"
affects_gameplay = false

[[modules]]
id = "drill_all"
name = "Drill"
affects_gameplay = true

[[modules]]
id = "chase"
name = "Chase"
affects_gameplay = true
default = false
)",
                   dir / "data");
        add_plugin(start, "tongs", true, "", dir / "data").manifest.affects_gameplay = true;
        start.make();
        CHECK(start.load("smithy") != nullptr && start.load("tongs") != nullptr);
        AnvilPlugin& smithy = *start.handle("smithy");
        ControlSources sources;
        sources.anvil_dir = dir / "anvil";
        sources.plugins = &start.set();
        sources.overlay = test_overlay();
        Control control(sources);
        control.loading_done();
        const AnvilControlService& svc = *control.service();

        // The plugin's own handle does not affect gameplay; drill_all does and
        // is on; chase is off by default; tongs is a whole gameplay plugin.
        AnvilControlStatus status{};
        status.size = sizeof(status);
        svc.status(&status);
        CHECK(status.gameplay_active == 2 &&
              std::string(status.gameplay_hash) == multiplayer_code("", {"smithy.drill_all 1.2.3 ?", "tongs 1.2.3 ?"}));
        CHECK(std::string(status.gameplay_hash) != multiplayer_code("", {"smithy 1.2.3 ?", "tongs 1.2.3 ?"}));

        AnvilControlPlugin p{};
        p.size = sizeof(p);
        CHECK(svc.plugin_of(&smithy, &p) == 1 && std::string(p.id) == "smithy" && p.affects_gameplay == 0);
        CHECK(svc.plugin_of(start.module("smithy", "smithy.drill_all"), &p) == 1 && std::string(p.id) == "smithy.drill_all" &&
              p.affects_gameplay == 1 && p.suspended == 0 && std::string(p.state) == "loaded" && p.early == 0);
        CHECK(std::string(p.name) == "smithy: Drill");
        CHECK(svc.plugin_of(start.module("smithy", "smithy.ui_fix"), &p) == 1 && p.affects_gameplay == 0);
        // A module that is off has no handle (ADR 0011).
        CHECK(start.module("smithy", "smithy.chase") == nullptr);
        int other = 0;
        CHECK(svc.plugin_of(reinterpret_cast<const AnvilPlugin*>(&other), &p) == 0);
        // The modules are not plugins of their own in the list.
        CHECK(status.plugins == 2);

        // Their entries for the overlay (module_count, module).
        CHECK(svc.module_count("smithy") == 3 && svc.module_count("tongs") == 0 && svc.module_count("nope") == 0);
        AnvilControlModule entry{};
        entry.size = sizeof(entry);
        CHECK(svc.module("smithy", 1, &entry) == 1 && std::string(entry.key) == "smithy.drill_all" &&
              std::string(entry.id) == "drill_all" && std::string(entry.name) == "Drill");
        CHECK(entry.affects_gameplay == 1 && entry.offers_ironman == 0 && entry.on_by_default == 1 && entry.enabled == 1 &&
              std::string(entry.state) == "loaded" && entry.suspended == 0);
        CHECK(svc.module("smithy", 2, &entry) == 1 && entry.on_by_default == 0 && entry.enabled == 0 &&
              std::string(entry.state) == "disabled");
        CHECK(svc.module("smithy", 3, &entry) == 0 && svc.module("tongs", 0, &entry) == 0 && svc.module(nullptr, 0, &entry) == 0);
        fs::remove_all(dir);
    });

    run("control: switches and opt-ins for the next start, module settings (ADR 0013)", [] {
        const fs::path dir = fresh_dir("anvil-control-switches");
        TestStart start;
        add_plugin(start, "anvil-game", true, "", dir / "anvil" / "data");
        add_plugin(start, "anvil-overlay", true, "[[dependencies]]\nid = \"anvil-game\"\nversion = \"^1\"\noptional = true\n",
                   dir / "anvil" / "data", nullptr, "early");
        constexpr const char* kSmithySettings = R"toml([setting.drill_key]
type = "key"
default = "F9"
label = "Drill key"
module = "drill_all"
advanced = true

[setting.picture_prefix]
type = "string"
default = "x"
label = "Prefix"
)toml";
        ResolvedPlugin& smithy = add_plugin(start, "smithy", true, R"([[modules]]
id = "ui_fix"
name = "UI fix"
group = "Interface"
affects_gameplay = false

[[modules]]
id = "drill_all"
name = "Drill"
affects_gameplay = true
allow_multiplayer = "opt-in"

[[modules]]
id = "chase"
name = "Chase"
affects_gameplay = true
default = false
)",
                                            dir / "anvil" / "data", kSmithySettings);
        smithy.manifest.affects_gameplay = true;  // plugin_toml writes false
        smithy.manifest.allow_ironman = Allow::OptIn;
        const fs::path toml = dir / "anvil" / "anvil.toml";
        const fs::path player = dir / "anvil" / "data" / "smithy" / "settings.toml";
        write_file(toml, "# mine\ndisabled_plugins = [\"tongs\"]\ndisabled_modules = [\"smithy.drill_all\"]\n");
        read_choices(smithy);  // drill_all off at this start: its entry of disabled_modules is a pin
        CHECK((smithy.modules_on == std::vector<bool>{true, false, false}));
        start.skip(skipped_for("tongs", i18n::Message("disabled", {}), dir / "tongs", SkipKind::other, true));
        start.make();
        ControlSources sources;
        sources.anvil_dir = dir / "anvil";
        sources.plugins = &start.set();
        sources.disabled = {"tongs"};
        sources.disabled_modules = {"smithy.drill_all"};
        sources.last_start = "format = 1\n";
        sources.overlay = test_overlay();
        Control control(sources);
        control.loading_done();
        const AnvilControlService& svc = *control.service();
        CHECK(svc.size >= offsetof(AnvilControlService, last_start) + sizeof(svc.last_start));

        const auto state = [&](const char* key, uint32_t which) {
            AnvilControlSwitch s{};
            s.size = sizeof(s);
            const int found = svc.switch_state(key, which, &s);
            return found ? std::optional<AnvilControlSwitch>(s) : std::nullopt;
        };
        // The plugin's own switch: on, off by the player at this start, needed by the overlay.
        auto s = state("smithy", ANVIL_CONTROL_SWITCH_ON);
        CHECK(s && s->this_start == 1 && s->next_start == 1 && s->can_set == 1 && std::string(s->refusal).empty());
        s = state("tongs", ANVIL_CONTROL_SWITCH_ON);
        CHECK(s && s->this_start == 0 && s->next_start == 0 && s->can_set == 1);
        for (const char* needed : {"anvil-overlay", "anvil-game"}) {
            s = state(needed, ANVIL_CONTROL_SWITCH_ON);
            CHECK(s && s->next_start == 1 && s->can_set == 0 && std::string(s->refusal) == "needed");
        }
        // Modules: by the player's choices (here a pin of anvil.toml) and `default`.
        s = state("smithy.drill_all", ANVIL_CONTROL_SWITCH_ON);
        CHECK(s && s->this_start == 0 && s->next_start == 0 && s->can_set == 1 && s->from == ANVIL_CONTROL_FROM_PIN);
        s = state("smithy.chase", ANVIL_CONTROL_SWITCH_ON);
        CHECK(s && s->this_start == 0 && s->next_start == 0 && s->from == ANVIL_CONTROL_FROM_DEFAULT);
        CHECK(!state("smithy.nope", ANVIL_CONTROL_SWITCH_ON) && !state("nope", ANVIL_CONTROL_SWITCH_ON) &&
              !state("tongs.x", ANVIL_CONTROL_SWITCH_ON) && !state("smithy", 7));
        // Opt-ins: only where plugin.toml offers them.
        s = state("smithy", ANVIL_CONTROL_SWITCH_IRONMAN);
        CHECK(s && s->this_start == 0 && s->next_start == 0 && s->can_set == 1);
        s = state("smithy", ANVIL_CONTROL_SWITCH_MULTIPLAYER);
        CHECK(s && s->can_set == 0 && std::string(s->refusal) == "not-offered");
        s = state("smithy.drill_all", ANVIL_CONTROL_SWITCH_MULTIPLAYER);
        CHECK(s && s->can_set == 1);

        const auto set = [&](const char* key, uint32_t which, int on, AnvilControlSwitch* after = nullptr) {
            AnvilControlResult r{};
            r.size = sizeof(r);
            const AnvilResult result = writes_of(svc).switch_set(test_overlay(), key, which, on, after, &r);
            return std::pair<AnvilResult, std::string>(result, r.error);
        };
        // Turn drill_all on: it is on by default, so its pin leaves anvil.toml and nothing takes its place.
        // chase on and ui_fix off are the player's own switches, in the plugin's file (ADR 0023, point 9).
        AnvilControlSwitch after{};
        after.size = sizeof(after);
        CHECK(set("smithy.drill_all", ANVIL_CONTROL_SWITCH_ON, 1, &after).first == ANVIL_OK);
        CHECK(after.this_start == 0 && after.next_start == 1);  // the running game does not change
        CHECK(after.from == ANVIL_CONTROL_FROM_DEFAULT);
        CHECK(set("smithy.chase", ANVIL_CONTROL_SWITCH_ON, 1).first == ANVIL_OK);
        CHECK(set("smithy.ui_fix", ANVIL_CONTROL_SWITCH_ON, 0).first == ANVIL_OK);
        CHECK(set("tongs", ANVIL_CONTROL_SWITCH_ON, 1).first == ANVIL_OK);
        CHECK(set("smithy", ANVIL_CONTROL_SWITCH_ON, 0).first == ANVIL_OK);
        CHECK(set("smithy", ANVIL_CONTROL_SWITCH_IRONMAN, 1).first == ANVIL_OK);
        CHECK(set("smithy.drill_all", ANVIL_CONTROL_SWITCH_MULTIPLAYER, 1).first == ANVIL_OK);
        CHECK(read_file(toml) == "# mine\ndisabled_plugins = [\"smithy\"]\ndisabled_modules = []\n"
                                 "allow_ironman = [\"smithy\"]\nallow_multiplayer = [\"smithy.drill_all\"]\n");
        CHECK(read_file(player) == "# smithy" + std::string(kChoicesHead) + "module-switch.ui_fix = false\nmodule-switch.chase = true\n");
        // What the files now say reads back as the next start's state, which the Manager reads alike.
        {
            const PluginRecord& record = start.plugin("smithy");
            const PluginChoices next = read_plugin_choices(record.settings().schema(), record.manifest(), player, toml);
            CHECK((next.start.modules_on == std::vector<bool>{false, true, true}) && next.start.own == 2);
        }
        s = state("smithy.chase", ANVIL_CONTROL_SWITCH_ON);
        CHECK(s && s->this_start == 0 && s->next_start == 1 && s->from == ANVIL_CONTROL_FROM_OWN);
        // Off again: chase is off by default, so its switch only leaves the file.
        CHECK(set("smithy.chase", ANVIL_CONTROL_SWITCH_ON, 0).first == ANVIL_OK);
        CHECK(read_file(player) == "# smithy" + std::string(kChoicesHead) + "module-switch.ui_fix = false\n");
        // Already so: OK, nothing written.
        const std::string before = read_file(toml);
        CHECK(set("smithy", ANVIL_CONTROL_SWITCH_ON, 0).first == ANVIL_OK && read_file(toml) == before);
        AnvilControlPlugin entry{};
        entry.size = sizeof(entry);
        CHECK(svc.plugin(2, &entry) == 1 && std::string(entry.id) == "smithy" && entry.disabled_next_start == 1 &&
              entry.offers_ironman == 1 && entry.offers_multiplayer == 0);

        // Refusals.
        auto refused = set("anvil-overlay", ANVIL_CONTROL_SWITCH_ON, 0);
        CHECK(refused.first == ANVIL_ERROR_UNSUPPORTED && contains_text(refused.second, "turn it off in Anvil Manager"));
        CHECK(set("anvil-game", ANVIL_CONTROL_SWITCH_ON, 0).first == ANVIL_ERROR_UNSUPPORTED);
        CHECK(set("smithy", ANVIL_CONTROL_SWITCH_MULTIPLAYER, 1).first == ANVIL_ERROR_NOT_DECLARED);
        CHECK(set("nope", ANVIL_CONTROL_SWITCH_ON, 0).first == ANVIL_ERROR_NOT_FOUND);
        CHECK(set("smithy", 9, 1).first == ANVIL_ERROR_INVALID_ARGUMENT);
        // "Disable at the next start" refuses the same plugins as the switch.
        for (const char* needed : {"anvil-overlay", "anvil-game"}) {
            AnvilControlResult r{};
            r.size = sizeof(r);
            CHECK(writes_of(svc).disable_next_start(test_overlay(), needed, &r) == ANVIL_ERROR_UNSUPPORTED && r.saved == 0 &&
                  contains_text(r.error, "turn it off in Anvil Manager"));
            s = state(needed, ANVIL_CONTROL_SWITCH_ON);
            CHECK(s && s->next_start == 1);
        }
        CHECK(read_file(toml) == before);
        // anvil.toml that does not parse: INTERNAL, the state stays.
        write_file(toml, "disabled_plugins = [\n");
        CHECK(set("tongs", ANVIL_CONTROL_SWITCH_ON, 0).first == ANVIL_ERROR_INTERNAL);
        s = state("tongs", ANVIL_CONTROL_SWITCH_ON);
        CHECK(s && s->next_start == 1);

        // A module's group and a setting's module index and `advanced`.
        AnvilControlModule module{};
        module.size = sizeof(module);
        CHECK(svc.module("smithy", 0, &module) == 1 && std::string(module.group) == "Interface");
        CHECK(svc.module("smithy", 1, &module) == 1 && std::string(module.group).empty());
        AnvilControlSetting setting{};
        setting.size = sizeof(setting);
        CHECK(svc.setting_info("smithy", 0, &setting) == 1 && setting.module == 1 && setting.advanced == 1);
        CHECK(svc.setting_info("smithy", 1, &setting) == 1 && setting.module == -1 && setting.advanced == 0);
        // A caller built before 1.23 gets only the fields it knows.
        AnvilControlSetting old{};
        old.size = offsetof(AnvilControlSetting, module);
        old.module = 77;
        CHECK(svc.setting_info("smithy", 0, &old) == 1 && old.size == offsetof(AnvilControlSetting, module) &&
              old.module == 77 && std::string(old.name) == "drill_key");

        // The record of the last start.
        Text record;
        CHECK(svc.last_start(Text::sink, &record) == 1 && record.value == "format = 1\n");
        fs::remove_all(dir);
    });

    run("control: taking an opt-in back removes the retired value that grants it first (ADR 0023, point 11)", [] {
        const fs::path dir = fresh_dir("anvil-control-grant");
        TestStart start;
        add_plugin(start, "anvil-overlay", true, "", dir / "anvil" / "data", nullptr, "early");
        constexpr const char* kLodeSettings = "[retired.flows_mp]\nmodule = \"flows\"\nmultiplayer = [true]\n";
        ResolvedPlugin& lode = add_plugin(start, "lode", true,
                                          "[[modules]]\nid = \"flows\"\nname = \"Flows\"\naffects_gameplay = true\n"
                                          "allow_multiplayer = \"opt-in\"\n",
                                          dir / "anvil" / "data", kLodeSettings);
        const fs::path toml = dir / "anvil" / "anvil.toml";
        const fs::path player = dir / "anvil" / "data" / "lode" / "settings.toml";
        // A start that could not write the files (a benchmark start, a file in use): the value
        // still waits in the player's file, and this start's lists have the opt-in it grants.
        write_file(toml, "enabled = true\n");
        write_file(player, "flows_mp = true\n");
        read_choices(lode);
        CHECK(lode.choices && lode.choices->grants.size() == 1);
        start.make();
        ControlSources sources;
        sources.anvil_dir = dir / "anvil";
        sources.plugins = &start.set();
        sources.allow_multiplayer = {"lode.flows"};
        sources.overlay = test_overlay();
        Control control(sources);
        control.loading_done();
        const AnvilControlService& svc = *control.service();
        const auto opted_in = [&] {
            AnvilControlSwitch s{};
            s.size = sizeof(s);
            return svc.switch_state("lode.flows", ANVIL_CONTROL_SWITCH_MULTIPLAYER, &s) == 1 ? s.next_start : -1;
        };
        const auto take_back = [&] {
            AnvilControlResult r{};
            r.size = sizeof(r);
            const AnvilResult result = writes_of(svc).switch_set(test_overlay(), "lode.flows", ANVIL_CONTROL_SWITCH_MULTIPLAYER, 0, nullptr, &r);
            return std::pair<AnvilResult, std::string>(result, r.error);
        };
        CHECK(opted_in() == 1);
        // While the file cannot be written the opt-in stays: the next start would grant it again.
        {
            const HANDLE held = CreateFileW(player.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            CHECK(held != INVALID_HANDLE_VALUE);
            const auto refused = take_back();
            CHECK(refused.first == ANVIL_ERROR_INTERNAL &&
                  contains_text(refused.second, "a retired setting in data/lode/settings.toml still allows it, and that file cannot be written"));
            CloseHandle(held);
            CHECK(opted_in() == 1 && read_file(player) == "flows_mp = true\n");
        }
        // Written: the file loses the value, in format 2, with the file as it was in a backup.
        CHECK(take_back().first == ANVIL_OK && opted_in() == 0);
        CHECK(read_file(player) == "# lode" + std::string(kChoicesHead));
        CHECK(read_anvil_settings(toml).allow_multiplayer.empty());
        {
            const PluginRecord& record = start.plugin("lode");
            const PluginChoices next = read_plugin_choices(record.settings().schema(), record.manifest(), player, toml);
            CHECK(next.state.grants.empty() && !next.state.needs_write());
        }
        size_t backups = 0;
        for (const auto& e : fs::recursive_directory_iterator(dir / "anvil" / "data" / "anvil" / "backup")) {
            if (e.path().filename() == "settings.toml") backups += read_file(e.path()) == "flows_mp = true\n" ? 1 : 0;
        }
        CHECK(backups == 1);
        fs::remove_all(dir);
    });

    run("control: settings in the multiplayer code, the code for a game started now, the lock (ADR 0013)", [] {
        const fs::path dir = fresh_dir("anvil-control-mp-settings");
        TestStart start(0, 0, nullptr, GameplayOptIns{{}, {"lode"}});  // the policy's allow_multiplayer
        constexpr const char* kLodeSettings = R"toml([setting.cooldown_months]
type = "int"
default = 24
label = "Cooldown"

[setting.log_flows]
type = "bool"
default = false
label = "Log flows"
affects_gameplay = false
restart = false

[setting.panel_key]
type = "key"
default = "F9"
label = "Panel key"
restart = false

[setting.flip_ratio]
type = "float"
default = 1.5
label = "Flip ratio"
module = "flows"
restart = false

[setting.colour]
type = "string"
default = "red"
label = "Colour"
module = "look"
restart = false
)toml";
        ResolvedPlugin& lode = add_plugin(start, "lode", true, R"([[modules]]
id = "flows"
name = "Flows"
affects_gameplay = true
allow_multiplayer = "opt-in"

[[modules]]
id = "look"
name = "Look"
affects_gameplay = false
)",
                                          dir / "anvil" / "data", kLodeSettings);
        lode.manifest.affects_gameplay = true;  // plugin_toml writes false
        lode.manifest.allow_multiplayer = Allow::OptIn;
        start.make();
        CHECK(start.load("lode") != nullptr);
        ControlSources sources;
        sources.anvil_dir = dir / "anvil";
        sources.plugins = &start.set();
        sources.policy = &start.policy;
        sources.allow_multiplayer = {"lode"};  // not lode.flows
        sources.overlay = test_overlay();
        Control control(sources);
        control.loading_done();
        const AnvilControlService& svc = *control.service();
        const auto status = [&] {
            AnvilControlStatus s{};
            s.size = sizeof(s);
            svc.status(&s);
            return s;
        };
        const std::string own = "lode 1.2.3 ? cooldown_months=24";
        // Outside a session every gameplay handle acts; a multiplayer game
        // started now would keep only lode, which the player allows.
        AnvilControlStatus s = status();
        CHECK(std::string(s.gameplay_hash) == multiplayer_code("", {own, "lode.flows 1.2.3 ? flip_ratio=1.5"}));
        CHECK(std::string(s.next_game_hash) == multiplayer_code("", {own}) && s.settings_locked == 0);
        CHECK(std::string(s.gameplay_hash) != multiplayer_code("", {"lode 1.2.3 ?", "lode.flows 1.2.3 ?"}));

        AnvilControlSetting info{};
        info.size = sizeof(info);
        const auto counts = [&](AnvilSetting id) { return svc.setting_info("lode", id, &info) == 1 ? info.counts : -1; };
        CHECK(counts(0) == 1 && counts(1) == 0 && counts(2) == 0 && counts(3) == 1 && counts(4) == 0 && info.locked == 0);

        AnvilControlResult r{};
        r.size = sizeof(r);
        // A restart = false value changes the code at once; a restart = true one at the next start.
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "lode", 3, "2", &r) == ANVIL_OK && r.applied == 1);
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "lode", 0, "12", &r) == ANVIL_OK && r.applied == 0);
        s = status();
        CHECK(std::string(s.gameplay_hash) == multiplayer_code("", {own, "lode.flows 1.2.3 ? flip_ratio=2"}));
        CHECK(std::string(s.next_game_hash) == multiplayer_code("", {own}));
        // What does not count changes no code.
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "lode", 1, "true", &r) == ANVIL_OK && writes_of(svc).setting_set_text(test_overlay(), "lode", 4, "blue", &r) == ANVIL_OK);
        CHECK(std::string(status().gameplay_hash) == std::string(s.gameplay_hash));

        // A multiplayer session: flows is suspended, the counting settings lock.
        start.policy.session_started(SessionMode{false, true});
        s = status();
        CHECK(s.multiplayer == 1 && s.settings_locked == 1 && std::string(s.gameplay_hash) == multiplayer_code("", {own}) &&
              std::string(s.next_game_hash) == std::string(s.gameplay_hash));
        CHECK(svc.setting_info("lode", 0, &info) == 1 && info.counts == 1 && info.locked == 1);
        CHECK(svc.setting_info("lode", 1, &info) == 1 && info.locked == 0);
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "lode", 0, "6", &r) == ANVIL_ERROR_WRONG_PHASE &&
              std::string(r.error) == "locked in a multiplayer game");
        AnvilControlValue value{};
        value.real = 3.0;
        CHECK(writes_of(svc).setting_set(test_overlay(), "lode", 3, &value, &r) == ANVIL_ERROR_WRONG_PHASE);
        CHECK(writes_of(svc).setting_reset(test_overlay(), "lode", 3, &r) == ANVIL_ERROR_WRONG_PHASE);
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "lode", 1, "false", &r) == ANVIL_OK);  // logging does not lock
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "lode", 2, "F10", &r) == ANVIL_OK);    // nor does a key
        Text text;
        CHECK(svc.setting_value("lode", 3, ANVIL_CONTROL_VALUE_CURRENT, Text::sink, &text) == 1 && text.value == "2");
        start.policy.session_ended();
        CHECK(status().settings_locked == 0 && writes_of(svc).setting_reset(test_overlay(), "lode", 3, &r) == ANVIL_OK);

        // Ironman alone locks nothing.
        start.policy.session_started(SessionMode{true, false});
        CHECK(status().settings_locked == 0 && writes_of(svc).setting_set_text(test_overlay(), "lode", 3, "1.25", &r) == ANVIL_OK);
        start.policy.session_ended();

        // A caller built before 1.23 gets only the fields it knows.
        AnvilControlStatus old{};
        old.size = offsetof(AnvilControlStatus, next_game_hash);
        old.settings_locked = 7;
        svc.status(&old);
        CHECK(old.size == offsetof(AnvilControlStatus, next_game_hash) && old.loading_done == 1 &&
              old.next_game_hash[0] == '\0' && old.settings_locked == 7);
        fs::remove_all(dir);
    });

    run("control: a settings profile and the player's own choices over it (ADR 0015, ADR 0023)", [] {
        const fs::path dir = fresh_dir("anvil-control-profiles");
        TestStart start;
        add_plugin(start, "anvil-game", true, "", dir / "anvil" / "data");
        add_plugin(start, "anvil-overlay", true, "[[dependencies]]\nid = \"anvil-game\"\nversion = \"^1\"\noptional = true\n",
                   dir / "anvil" / "data", nullptr, "early");
        constexpr const char* kLodeSettings = R"toml([setting.profile]
type = "profile"
label = "Settings profile"
restart = true

[setting.x]
type = "int"
default = 1
min = 0
max = 9
label = "X"
module = "a"

[profile.default]
label = "Default"

[profile.fast]
label = "Fast"
match = [{ workshop_id = "1" }]
modules = { b = true }
values = { x = 5 }
)toml";
        ResolvedPlugin& lode = add_plugin(start, "lode", true, R"([[modules]]
id = "a"
name = "A"
affects_gameplay = false

[[modules]]
id = "b"
name = "B"
affects_gameplay = false
default = false
)",
                                          dir / "anvil" / "data", kLodeSettings);
        const fs::path toml = dir / "anvil" / "anvil.toml";
        const fs::path player = dir / "anvil" / "data" / "lode" / "settings.toml";
        write_file(toml, "# mine\n");
        PlaysetMod fast;
        fast.name = "Fast mod";
        fast.version = "2";
        fast.workshop_id = "1";
        fast.descriptor = "mod/ugc_1.mod";
        read_choices(lode, {fast});  // Automatic gives 'fast': b on, x = 5
        CHECK((lode.modules_on == std::vector<bool>{true, true}));
        start.make();
        ControlSources sources;
        sources.anvil_dir = dir / "anvil";
        sources.plugins = &start.set();
        sources.last_start = "format = 1\n";
        sources.overlay = test_overlay();
        Control control(sources);
        control.loading_done();
        const AnvilControlService& svc = *control.service();
        CHECK(svc.size >= offsetof(AnvilControlService, profile) + sizeof(svc.profile) && writes_of(svc).profile_to_custom != nullptr);

        AnvilControlProfile profile{};
        profile.size = sizeof(profile);
        CHECK(svc.profile("anvil-game", &profile) == 0 && svc.profile("nope", &profile) == 0);
        CHECK(svc.profile("lode", &profile) == 1 && std::string(profile.setting) == "profile" &&
              std::string(profile.resolved) == "fast" && std::string(profile.automatic) == "fast" &&
              std::string(profile.mod_name) == "Fast mod" && std::string(profile.mod_version) == "2" &&
              profile.has_custom_set == 0);
        CHECK(std::string(profile.base) == "auto" && std::string(profile.underneath) == "fast" && profile.own == 0 &&
              profile.differs == 0 && profile.has_set_aside == 0 && std::string(profile.base_at_start) == "auto");
        // A caller built before 1.29 gets only the fields it knows.
        AnvilControlProfile old{};
        old.size = offsetof(AnvilControlProfile, base);
        old.own = 77;
        CHECK(svc.profile("lode", &old) == 1 && old.size == offsetof(AnvilControlProfile, base) && old.own == 77);
        AnvilControlSwitch narrow{};
        narrow.size = offsetof(AnvilControlSwitch, underneath);
        narrow.underneath = 77;
        CHECK(svc.switch_state("lode.b", ANVIL_CONTROL_SWITCH_ON, &narrow) == 1 && narrow.underneath == 77 &&
              narrow.from == ANVIL_CONTROL_FROM_PROFILE);
        const auto state = [&](const char* key) {
            AnvilControlSwitch st{};
            st.size = sizeof(st);
            svc.switch_state(key, ANVIL_CONTROL_SWITCH_ON, &st);
            return st;
        };
        const auto saved = [&](AnvilSetting id) {
            Text text;
            svc.setting_value("lode", id, ANVIL_CONTROL_VALUE_SAVED, Text::sink, &text);
            return text.value;
        };
        const auto from = [&](AnvilSetting id) {
            AnvilControlSetting info{};
            info.size = sizeof(info);
            svc.setting_info("lode", id, &info);
            return info.from;
        };
        // What a value is without the player's own entry: what a reset goes back to.
        const auto under = [&](AnvilSetting id) {
            Text text;
            svc.setting_value("lode", id, ANVIL_CONTROL_VALUE_UNDERNEATH, Text::sink, &text);
            return text.value;
        };
        const std::string head = "# lode" + std::string(kChoicesHead);
        // Under the profile its switches and values are in effect.
        CHECK(state("lode.b").this_start == 1 && state("lode.b").next_start == 1 && state("lode.b").from == ANVIL_CONTROL_FROM_PROFILE);
        CHECK(saved(0) == "auto" && saved(1) == "5" && from(1) == ANVIL_CONTROL_FROM_PROFILE);
        CHECK(under(0) == "auto" && under(1) == "5" && state("lode.b").underneath == 1 && state("lode.a").underneath == 1);
        // The plugin's own switch and an opt-in have nothing underneath: the same as the next start's.
        CHECK(state("lode").underneath == state("lode").next_start);
        // Automatic that resolved to the profile it names is no pending change: in effect it is Automatic too.
        Text current;
        svc.setting_value("lode", 0, ANVIL_CONTROL_VALUE_CURRENT, Text::sink, &current);
        CHECK(current.value == "auto");

        // Custom with nothing of the player's own, and nothing set aside, changes nothing (point 9).
        AnvilControlResult result{};
        result.size = sizeof(result);
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "lode", 0, "custom", &result) == ANVIL_OK);
        CHECK(saved(0) == "auto" && saved(1) == "5" && state("lode.b").next_start == 1 && read_file(toml) == "# mine\n");
        // profile_to_custom makes no copy of the profile any more.
        CHECK(writes_of(svc).profile_to_custom(test_overlay(), "lode", &result) == ANVIL_OK && saved(0) == "auto" &&
              !fs::exists(player));
        CHECK(writes_of(svc).profile_to_custom(test_overlay(), "nope", &result) == ANVIL_ERROR_NOT_FOUND);

        // Turning b off is one own switch: Custom on Automatic, the profile's value still underneath.
        CHECK(writes_of(svc).switch_set(test_overlay(), "lode.b", ANVIL_CONTROL_SWITCH_ON, 0, nullptr, &result) == ANVIL_OK);
        CHECK(saved(0) == "custom" && saved(1) == "5");
        CHECK(state("lode.b").this_start == 1 && state("lode.b").next_start == 0 && state("lode.a").next_start == 1 &&
              state("lode.b").from == ANVIL_CONTROL_FROM_OWN);
        CHECK(read_file(player) == head + "module-switch.b = false\n" && read_file(toml) == "# mine\n");
        CHECK(svc.profile("lode", &profile) == 1 && profile.has_custom_set == 1 && profile.own == 1 && profile.differs == 1 &&
              std::string(profile.base) == "auto" && std::string(profile.underneath) == "fast" &&
              std::string(profile.resolved) == "fast");  // this start's profile does not change
        // Underneath b is still the profile's, and the selector's is the profile under the choice, not Custom.
        CHECK(state("lode.b").underneath == 1 && under(0) == "auto" && std::string(profile.base_at_start) == "auto");

        // Back to Automatic: the profile again, and the player's switch waits for Custom.
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "lode", 0, "auto", &result) == ANVIL_OK);
        CHECK(saved(0) == "auto" && saved(1) == "5" && state("lode.b").next_start == 1);
        CHECK(read_file(player) == head + "set-aside.module-switch.b = false\n");
        CHECK(svc.profile("lode", &profile) == 1 && profile.has_custom_set == 1 && profile.own == 0 && profile.has_set_aside == 1);
        // A change the settings refuse leaves both files as they were: a value
        // out of range, text that does not parse, a setting the plugin does
        // not declare.
        const std::string toml_before = read_file(toml);
        const std::string player_before = read_file(player);
        AnvilControlValue big{};
        big.integer = 99;
        CHECK(writes_of(svc).setting_set(test_overlay(), "lode", 1, &big, &result) == ANVIL_ERROR_INVALID_ARGUMENT &&
              contains_text(result.error, "above the maximum"));
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "lode", 1, "seven", &result) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(writes_of(svc).setting_set(test_overlay(), "lode", 42, &big, &result) == ANVIL_ERROR_NOT_DECLARED);
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "lode", 42, "1", &result) == ANVIL_ERROR_NOT_DECLARED);
        CHECK(writes_of(svc).setting_reset(test_overlay(), "lode", 42, &result) == ANVIL_ERROR_NOT_DECLARED && result.saved == 0);
        CHECK(saved(0) == "auto" && saved(1) == "5" && state("lode.b").next_start == 1);
        CHECK(read_file(toml) == toml_before && read_file(player) == player_before);
        // A setting changed under the profile is one own value; b stays the profile's.
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "lode", 1, "7", &result) == ANVIL_OK && result.saved == 1);
        CHECK(saved(0) == "custom" && saved(1) == "7" && state("lode.b").next_start == 1 && from(1) == ANVIL_CONTROL_FROM_OWN);
        CHECK(under(1) == "5");
        CHECK(read_file(player) == head + "x = 7\nset-aside.module-switch.b = false\n" && read_file(toml) == toml_before);
        // Reset takes the own value back: the profile's again, and Automatic by itself.
        CHECK(writes_of(svc).setting_reset(test_overlay(), "lode", 1, &result) == ANVIL_OK && result.saved == 1);
        CHECK(saved(0) == "auto" && saved(1) == "5" && from(1) == ANVIL_CONTROL_FROM_PROFILE);
        // Custom brings back what waits.
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "lode", 0, "custom", &result) == ANVIL_OK);
        CHECK(saved(0) == "custom" && state("lode.b").next_start == 0 && read_file(player) == head + "module-switch.b = false\n");
        fs::remove_all(dir);
    });

    run("control: modules, settings and dependencies of a plugin that is off at this start (ADR 0013)", [] {
        const fs::path dir = fresh_dir("anvil-control-off");
        TestStart start;
        add_plugin(start, "anvil-game", true, "", dir / "anvil" / "data");
        // A disabled plugin whose plugin.toml and settings.toml parse, as the
        // runtime keeps them; and one whose plugin.toml does not.
        auto parsed = parse_manifest_text(plugin_toml("lode", R"(issues = "https://example.org/lode"
allow_ironman = "opt-in"

[[dependencies]]
id = "smithy"
version = "^1.2"
optional = true

[[modules]]
id = "flows"
name = "Flows"
affects_gameplay = true

[[modules]]
id = "extra"
name = "Extra"
affects_gameplay = true
allow_multiplayer = "opt-in"
default = false
)",
                                                          "2.0.0"),
                                              dir / "plugins" / "lode");
        CHECK(parsed.manifest.has_value());
        if (!parsed.manifest) return;
        Skipped lode = skipped_for("lode", i18n::Message("disabled", {}), dir / "plugins" / "lode", SkipKind::other, true);
        lode.manifest = std::move(*parsed.manifest);
        lode.manifest->affects_gameplay = true;
        add_implied_dependencies(*lode.manifest);
        auto schema = parse_settings_text(R"toml([setting.ratio]
type = "float"
default = 1.5
label = "Ratio"
module = "flows"
restart = false

[setting.note]
type = "string"
default = "x"
label = "Note"
affects_gameplay = false
restart = false
)toml");
        CHECK(schema.file.has_value());
        lode.settings = std::move(*schema.file);
        lode.data_dir = dir / "anvil" / "data" / "lode";
        const fs::path player = lode.data_dir / "settings.toml";
        write_file(player, "ratio = 2.5\n");
        const fs::path toml = dir / "anvil" / "anvil.toml";
        write_file(toml, "disabled_plugins = [\"lode\", \"broken\"]\n");
        start.skip(std::move(lode));
        start.skip(skipped_for("broken", i18n::Message("disabled", {}), dir / "plugins" / "broken", SkipKind::other, true));
        start.make();
        ControlSources sources;
        sources.anvil_dir = dir / "anvil";
        sources.plugins = &start.set();
        sources.policy = &start.policy;
        sources.disabled = {"lode", "broken"};
        sources.overlay = test_overlay();
        Control control(sources);
        control.loading_done();
        const AnvilControlService& svc = *control.service();
        CHECK(svc.size >= offsetof(AnvilControlService, requirement) + sizeof(svc.requirement));

        // Its entry: what plugin.toml says, still skipped and disabled.
        AnvilControlPlugin entry{};
        entry.size = sizeof(entry);
        CHECK(svc.plugin(1, &entry) == 1 && std::string(entry.id) == "lode" && std::string(entry.name) == "lode" &&
              std::string(entry.version) == "2.0.0" && std::string(entry.state) == "skipped" && entry.disabled == 1 &&
              entry.affects_gameplay == 1 && entry.offers_ironman == 1 && entry.offers_multiplayer == 0 &&
              entry.settings == 2 && std::string(entry.issues) == "https://example.org/lode");
        CHECK(svc.plugin(2, &entry) == 1 && std::string(entry.id) == "broken" && std::string(entry.name).empty() &&
              std::string(entry.version).empty() && entry.settings == 0);

        // Its modules: declared, without handles.
        CHECK(svc.module_count("lode") == 2 && svc.module_count("broken") == 0);
        AnvilControlModule module{};
        module.size = sizeof(module);
        CHECK(svc.module("lode", 1, &module) == 1 && std::string(module.key) == "lode.extra" &&
              std::string(module.state) == "skipped" && module.enabled == 0 && module.on_by_default == 0 &&
              module.offers_multiplayer == 1);
        CHECK(svc.module("lode", 2, &module) == 0);
        CHECK(start.plugin("lode").modules().size() == 2 && start.plugin("lode").modules()[0].handle == nullptr &&
              start.plugin("lode").handle() == nullptr);

        // Its settings: the player's values; a change only saves the file.
        CHECK(svc.setting_count("lode") == 2 && svc.setting_count("broken") == 0);
        AnvilControlSetting setting{};
        setting.size = sizeof(setting);
        CHECK(svc.setting_info("lode", 0, &setting) == 1 && std::string(setting.name) == "ratio" && setting.module == 0 &&
              setting.counts == 1 && setting.locked == 0);
        Text value;
        CHECK(svc.setting_value("lode", 0, ANVIL_CONTROL_VALUE_CURRENT, Text::sink, &value) == 1 && value.value == "2.5");
        AnvilControlResult result{};
        result.size = sizeof(result);
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "lode", 0, "3.5", &result) == ANVIL_OK && result.applied == 0 && result.saved == 1 &&
              result.notified == 0);
        CHECK(svc.setting_value("lode", 0, ANVIL_CONTROL_VALUE_CURRENT, Text::sink, &value) == 1 && value.value == "2.5");
        CHECK(svc.setting_value("lode", 0, ANVIL_CONTROL_VALUE_SAVED, Text::sink, &value) == 1 && value.value == "3.5");
        CHECK(contains_text(read_file(player), "ratio = 3.5"));
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "lode", 1, "y", &result) == ANVIL_OK && result.applied == 0);
        CHECK(writes_of(svc).setting_set_text(test_overlay(), "broken", 0, "1", &result) == ANVIL_ERROR_NOT_FOUND);

        // Its switches: the module keys answer as for a plugin that loads.
        AnvilControlSwitch s{};
        s.size = sizeof(s);
        CHECK(svc.switch_state("lode.extra", ANVIL_CONTROL_SWITCH_ON, &s) == 1 && s.this_start == 0 && s.next_start == 0);
        CHECK(writes_of(svc).switch_set(test_overlay(), "lode.extra", ANVIL_CONTROL_SWITCH_ON, 1, &s, &result) == ANVIL_OK && s.next_start == 1);
        CHECK(writes_of(svc).switch_set(test_overlay(), "lode.extra", ANVIL_CONTROL_SWITCH_MULTIPLAYER, 1, nullptr, &result) == ANVIL_OK);
        CHECK(writes_of(svc).switch_set(test_overlay(), "lode", ANVIL_CONTROL_SWITCH_IRONMAN, 1, nullptr, &result) == ANVIL_OK);
        // The module's switch is in the plugin's file, the opt-ins in anvil.toml.
        CHECK(read_file(toml) == "disabled_plugins = [\"lode\", \"broken\"]\n"
                                 "allow_multiplayer = [\"lode.extra\"]\nallow_ironman = [\"lode\"]\n");
        CHECK(read_file(player) == "# lode" + std::string(kChoicesHead) + "ratio = 3.5\nnote = \"y\"\nmodule-switch.extra = true\n");
        // The file was in the earlier shape: its first write here kept a copy (ADR 0023, point 13).
        CHECK(fs::exists(dir / "anvil" / "data" / "anvil" / "backup"));
        CHECK(svc.switch_state("broken.x", ANVIL_CONTROL_SWITCH_ON, &s) == 0);

        // Its dependencies, in plugin.toml order, then the implied one.
        AnvilControlRequirement need{};
        need.size = sizeof(need);
        CHECK(svc.requirement("lode", 0, &need) == 1 && std::string(need.id) == "smithy" &&
              std::string(need.version) == "^1.2" && need.optional == 1 && need.implied == 0);
        CHECK(svc.requirement("lode", 1, &need) == 1 && std::string(need.id) == "anvil-game" &&
              std::string(need.version) == "*" && need.optional == 0 && need.implied == 1);
        CHECK(svc.requirement("lode", 2, &need) == 0 && svc.requirement("anvil-game", 0, &need) == 0 &&
              svc.requirement("broken", 0, &need) == 0 && svc.requirement("nope", 0, &need) == 0);
        // A smaller caller gets only what it knows.
        AnvilControlRequirement small{};
        small.size = offsetof(AnvilControlRequirement, optional);
        small.optional = 7;
        CHECK(svc.requirement("lode", 0, &small) == 1 && small.optional == 7 && std::string(small.id) == "smithy");
        fs::remove_all(dir);
    });

    run("control: a module that is on shares its plugin's failed outcome, also before anvil_plugin_load ran", [] {
        const fs::path dir = fresh_dir("anvil-control-module-failed");
        TestStart start;
        const std::string modules = "[[modules]]\nid = \"on\"\nname = \"On\"\naffects_gameplay = false\n\n"
                                    "[[modules]]\nid = \"off\"\nname = \"Off\"\naffects_gameplay = false\ndefault = false\n";
        const fs::path probe = mod_probe_dir() / "mod-probe.dll";
        add_plugin(start, "missing", false, modules, dir / "data");  // LoadLibrary fails
        add_plugin(start, "needs", true, "[[dependencies]]\nid = \"missing\"\n\n" + modules, dir / "data");  // its dependency failed
        anvil::ResolvedPlugin& copy = start.add(plugin_toml("copy", modules, "1.2.3"), mod_probe_dir());
        copy.manifest.entry = narrow(probe.wstring());
        copy.approved_hash = std::string(64, '0');  // the approved copy changed
        wchar_t kernel32[MAX_PATH] = {};
        GetModuleFileNameW(GetModuleHandleW(L"kernel32.dll"), kernel32, MAX_PATH);
        add_plugin(start, "no-export", true, modules, dir / "data").manifest.entry = narrow(std::wstring(kernel32));  // no export
        add_plugin(start, "fine", true, modules, dir / "data");
        add_plugin(start, "later", true, modules, dir / "data");  // its load has not run
        start.make();
        for (const char* id : {"missing", "needs", "copy", "no-export", "fine"}) start.load(id);
        for (const char* id : {"missing", "needs", "copy", "no-export"}) {
            const anvil::Outcome* o = start.plugin(id).outcome();
            CHECK(o != nullptr && o->kind == anvil::Outcome::Kind::failed && start.plugin(id).dll() == nullptr);
        }
        CHECK(start.plugin("needs").outcome()->reason.why().code == "dependency_failed" &&
              start.plugin("copy").outcome()->reason.english().starts_with("its approved copy changed") &&
              start.plugin("no-export").outcome()->reason.english() == "the entry DLL does not export anvil_plugin_load");
        ControlSources sources;
        sources.anvil_dir = dir / "anvil";
        sources.plugins = &start.set();
        sources.overlay = test_overlay();
        Control control(sources);
        const AnvilControlService& svc = *control.service();
        AnvilControlModule entry{};
        entry.size = sizeof(entry);
        AnvilControlPlugin p{};
        p.size = sizeof(p);

        // Before the loading is done every module that is on is pending.
        CHECK(svc.module("needs", 0, &entry) == 1 && std::string(entry.state) == "pending");
        CHECK(svc.module("needs", 1, &entry) == 1 && std::string(entry.state) == "disabled");
        CHECK(svc.plugin_of(start.module("needs", "needs.on"), &p) == 1 && std::string(p.state) == "pending");
        control.loading_done();

        // A plugin that failed, at any step: its module that is on failed with it,
        // the one that is off stays disabled.
        for (const char* id : {"missing", "needs", "copy", "no-export"}) {
            const std::string key = std::string(id) + ".on";
            CHECK(svc.module(id, 0, &entry) == 1 && std::string(entry.key) == key && entry.enabled == 1 &&
                  std::string(entry.state) == "failed");
            CHECK(svc.module(id, 1, &entry) == 1 && entry.enabled == 0 && std::string(entry.state) == "disabled");
            CHECK(svc.plugin_of(start.module(id, key), &p) == 1 && std::string(p.id) == key && std::string(p.state) == "failed");
            CHECK(svc.plugin_of(start.handle(id), &p) == 1 && std::string(p.state) == "failed");
        }
        // One that loaded, and one whose load has not run.
        CHECK(svc.module("fine", 0, &entry) == 1 && std::string(entry.state) == "loaded");
        CHECK(svc.plugin_of(start.module("fine", "fine.on"), &p) == 1 && std::string(p.state) == "loaded");
        CHECK(svc.module("later", 0, &entry) == 1 && std::string(entry.state) == "pending");
        CHECK(svc.plugin_of(start.module("later", "later.on"), &p) == 1 && std::string(p.state) == "pending");
        CHECK(svc.module("later", 1, &entry) == 1 && std::string(entry.state) == "disabled");
        fs::remove_all(dir);
    });

    run("control: a plugin's reason reaches anvil.control as its outcome carries it", [] {
        const fs::path dir = fresh_dir("anvil-control-reason");
        TestStart start;
        add_plugin(start, "missing", false, "", dir / "data");  // LoadLibrary fails
        add_plugin(start, "needs", true, "[[dependencies]]\nid = \"missing\"\n", dir / "data");
        start.skip(skipped_for("safe", i18n::Message("safe_mode", {}), dir / "plugins" / "safe", SkipKind::safe_mode));
        Skipped off = skipped_for("off", i18n::Message("benchmark_without", {"off"}), dir / "plugins" / "off", SkipKind::other, true);
        off.reason.benchmark_arm = true;
        start.skip(off);
        start.make();
        for (const char* id : {"missing", "needs"}) start.load(id);
        ControlSources sources;
        sources.anvil_dir = dir / "anvil";
        sources.plugins = &start.set();
        Control control(sources);
        const AnvilControlService& svc = *control.service();
        control.loading_done();
        AnvilControlPlugin p{};
        p.size = sizeof(p);
        for (uint32_t i = 0; i < start.set().size(); ++i) {
            const anvil::Outcome* o = start.set().at(i).outcome();
            CHECK(svc.plugin(i, &p) == 1 && o != nullptr && !o->reason.empty());
            // The words of the outcome itself: made once, where the reason was decided.
            CHECK(p.reason == o->reason.english().c_str() && p.reason_message == o->reason.message().c_str());
            CHECK(i18n::parse(p.reason_message) == o->reason.why() && i18n::english(i18n::parse(p.reason_message)) == p.reason);
        }
        CHECK(svc.plugin(1, &p) == 1 && std::string(p.reason) == "requires plugin 'missing', which failed to load" &&
              i18n::parse(p.reason_message).code == "dependency_failed");
        CHECK(svc.plugin(2, &p) == 1 && std::string(p.state) == "skipped" && std::string(p.reason) == "safe mode" && p.disabled == 0);
        CHECK(svc.plugin(3, &p) == 1 && p.disabled == 1 && i18n::parse(p.reason_message).code == "benchmark_without");
        CHECK(start.plugin("off").outcome()->kind == anvil::Outcome::Kind::disabled && start.plugin("off").outcome()->reason.benchmark_arm);
        fs::remove_all(dir);
    });

    run("control: plugins in mods, approved and revoked for the next start", [] {
        const fs::path dir = fresh_dir("anvil-control-mods");
        const fs::path anvil = dir / "eu4" / "anvil";
        const fs::path user = dir / "user";
        const fs::path mod = user / "mod" / "probe-mod";
        write_file(mod / "anvil" / "probe" / "plugin.toml",
                   plugin_toml("probe", "symbols = \"symbols.toml\"\nauthors = [\"A\", \"B\"]\nrepository = \"https://example.org/p\"\n"
                                        "\n[[modules]]\nid = \"look\"\nname = \"Look\"\naffects_gameplay = false\n"
                                        "\n[[modules]]\nid = \"act\"\nname = \"Act\"\ndescription = \"Posts commands\"\n"
                                        "affects_gameplay = true\nallow_ironman = \"opt-in\"\ndefault = false\n"));
        write_file(mod / "anvil" / "probe" / "symbols.toml",
                   "build = \"b\"\n\n[symbol.one]\nrva = 0x1000\nbytes = \"C3\"\nmemory = \"code\"\n\n"
                   "[symbol.two]\nrva = 0x1010\nbytes = \"C3\"\nmemory = \"code\"\n");
        write_file(mod / "anvil" / "probe" / "probe.dll", "MZ");
        write_file(user / "mod" / "probe-mod.mod", "name=\"Probe Mod\"\npath=\"mod/probe-mod\"\n");
        write_file(user / "dlc_load.json", "{\"enabled_mods\":[\"mod/probe-mod.mod\"]}");

        ModDiscovery mods = discover_mod_plugins(anvil, user, {});
        TestStart start;
        Skipped waiting = skipped_for("probe", "from mod 'Probe Mod' (local mod): waiting", mods.plugins[0].folder);
        waiting.mod = "Probe Mod";
        waiting.reason.awaiting_approval = true;
        start.skip(waiting);
        ControlSources sources;
        sources.anvil_dir = anvil;
        sources.plugins = &start.make();
        sources.mods = &mods;
        std::string hash;
        {
            sources.overlay = test_overlay();
            Control control(sources);
            control.loading_done();
            const AnvilControlService& svc = *control.service();
            CHECK(svc.mod_plugin_count() == 1);
            AnvilControlModPlugin m{};
            m.size = sizeof(m);
            CHECK(svc.mod_plugin(0, &m) == 1 && std::string(m.id) == "probe" && std::string(m.state) == "pending");
            CHECK(std::string(m.mod) == "Probe Mod" && std::string(m.workshop_id).empty() && std::string(m.authors) == "A, B");
            CHECK(std::string(m.repository) == "https://example.org/p" && m.symbols == 2 && m.affects_gameplay == 0);
            CHECK(std::string(m.hash).size() == 64 && m.can_approve == 1 && m.can_revoke == 0 && m.loaded == 0);
            CHECK(std::string(m.approved_hash).empty() && svc.mod_plugin(1, &m) == 0);
            // Its modules, as plugin.toml declares them, for the approval prompt.
            CHECK(svc.mod_plugin_module_count(0) == 2 && svc.mod_plugin_module_count(1) == 0);
            AnvilControlModule entry{};
            entry.size = sizeof(entry);
            CHECK(svc.mod_plugin_module(0, 1, &entry) == 1 && std::string(entry.key) == "probe.act" &&
                  std::string(entry.name) == "Act" && std::string(entry.description) == "Posts commands");
            CHECK(entry.affects_gameplay == 1 && entry.offers_ironman == 1 && entry.offers_multiplayer == 0 &&
                  entry.on_by_default == 0 && std::string(entry.state).empty() && entry.enabled == 0);
            CHECK(svc.mod_plugin_module(0, 0, &entry) == 1 && std::string(entry.key) == "probe.look" && entry.on_by_default == 1);
            CHECK(svc.mod_plugin_module(0, 2, &entry) == 0 && svc.mod_plugin_module(1, 0, &entry) == 0);
            hash = m.hash;
            AnvilControlPlugin p{};
            p.size = sizeof(p);
            CHECK(svc.plugin(0, &p) == 1 && std::string(p.mod) == "Probe Mod" && p.awaiting_approval == 1);
            // A caller built before the fields were appended gets only its part.
            AnvilControlPlugin short_struct{};
            short_struct.size = offsetof(AnvilControlPlugin, mod);
            CHECK(svc.plugin(0, &short_struct) == 1 && short_struct.mod == nullptr &&
                  short_struct.size == offsetof(AnvilControlPlugin, mod));

            AnvilControlResult result{};
            CHECK(writes_of(svc).approve_mod_plugin(test_overlay(), 0, "00", &result) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(writes_of(svc).approve_mod_plugin(test_overlay(), 1, hash.c_str(), &result) == ANVIL_ERROR_NOT_FOUND);
            CHECK(writes_of(svc).revoke_mod_plugin(test_overlay(), 0, &result) == ANVIL_ERROR_NOT_FOUND);
            CHECK(writes_of(svc).approve_mod_plugin(test_overlay(), 0, hash.c_str(), &result) == ANVIL_OK && result.saved == 1);
            CHECK(svc.mod_plugin(0, &m) == 1 && m.approved_next_start == 1 && m.can_approve == 0 && m.can_revoke == 1);
            CHECK(std::string(m.state) == "pending");  // this start's decision stays
            CHECK(read_trust(anvil / "trust.toml").find("probe") != nullptr);
            CHECK(fs::exists(approved_copy(anvil, "probe", hash) / "probe.dll"));
            CHECK(writes_of(svc).revoke_mod_plugin(test_overlay(), 0, &result) == ANVIL_OK);
            CHECK(svc.mod_plugin(0, &m) == 1 && m.approved_next_start == 0 && m.can_approve == 1 && m.can_revoke == 0);
            CHECK(read_trust(anvil / "trust.toml").find("probe") == nullptr);
            CHECK(writes_of(svc).approve_mod_plugin(test_overlay(), 0, hash.c_str(), &result) == ANVIL_OK);

            // The team's list (ADR 0016): no approval at this start, the opt-in off.
            CHECK(svc.mod_plugin(0, &m) == 1 && std::string(m.approved_by).empty() && m.list_may_approve == 0);
            CHECK(m.list_declined == 0 && m.list_approved_next_start == 0 && svc.trusted_list() == 0);
            // Revoked by the player: list-declined.toml holds it, so the list may not approve it.
            CHECK(writes_of(svc).revoke_mod_plugin_declined(test_overlay(), 0, &result) == ANVIL_OK && result.saved == 1);
            CHECK(read_list_declined(anvil).holds("probe", "mod/probe-mod.mod"));
            CHECK(svc.mod_plugin(0, &m) == 1 && m.list_declined == 1 && m.list_may_approve == 0 && m.can_revoke == 0);
            CHECK(writes_of(svc).approve_mod_plugin_by_list(test_overlay(), 0, hash.c_str(), &result) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  contains_text(result.error, "is off"));
            CHECK(writes_of(svc).set_trusted_list(test_overlay(), 1, &result) == ANVIL_OK && result.saved == 1 && svc.trusted_list() == 1);
            CHECK(read_anvil_settings(anvil / "anvil.toml").trusted_list);
            CHECK(writes_of(svc).approve_mod_plugin_by_list(test_overlay(), 0, hash.c_str(), &result) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  contains_text(result.error, "declined"));
            // A hand approval lifts the refusal.
            CHECK(writes_of(svc).approve_mod_plugin(test_overlay(), 0, hash.c_str(), &result) == ANVIL_OK);
            CHECK(!read_list_declined(anvil).holds("probe", "mod/probe-mod.mod"));
            CHECK(svc.mod_plugin(0, &m) == 1 && m.list_declined == 0 && m.list_may_approve == 0);  // approved now
            CHECK(writes_of(svc).approve_mod_plugin_by_list(test_overlay(), 0, hash.c_str(), &result) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  contains_text(result.error, "approved"));
            // Revoked from a withdrawal warning: nothing recorded, the list may approve it.
            CHECK(writes_of(svc).revoke_mod_plugin(test_overlay(), 0, &result) == ANVIL_OK);
            CHECK(svc.mod_plugin(0, &m) == 1 && m.list_declined == 0 && m.list_may_approve == 1);
            CHECK(writes_of(svc).approve_mod_plugin_by_list(test_overlay(), 0, "00", &result) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(writes_of(svc).approve_mod_plugin_by_list(test_overlay(), 0, hash.c_str(), &result) == ANVIL_OK && result.saved == 1);
            CHECK(svc.mod_plugin(0, &m) == 1 && m.approved_next_start == 1 && m.list_approved_next_start == 1);
            CHECK(m.list_may_approve == 0 && read_trust(anvil / "trust.toml").find("probe")->by == "list");
            // Turning the opt-in off keeps the list's approvals.
            CHECK(writes_of(svc).set_trusted_list(test_overlay(), 0, &result) == ANVIL_OK && svc.trusted_list() == 0);
            CHECK(!read_anvil_settings(anvil / "anvil.toml").trusted_list);
            CHECK(read_trust(anvil / "trust.toml").find("probe")->by == "list");
            // A caller built before 1.29 gets none of the new fields.
            AnvilControlModPlugin old{};
            old.size = offsetof(AnvilControlModPlugin, approved_by);
            CHECK(svc.mod_plugin(0, &old) == 1 && old.approved_by == nullptr && old.list_may_approve == 0);
            // The player approves it again for the next start below.
            CHECK(writes_of(svc).approve_mod_plugin(test_overlay(), 0, hash.c_str(), &result) == ANVIL_OK);
            CHECK(read_trust(anvil / "trust.toml").find("probe")->by.empty());
            CHECK(svc.mod_plugin(0, &m) == 1 && m.list_approved_next_start == 0);
        }
        {
            // The next start: approved and loaded from its copy, which stays when revoked.
            mods = discover_mod_plugins(anvil, user, {});
            CHECK(mods.plugins[0].state == ModPluginState::Approved);
            TestStart next;
            anvil::ResolvedPlugin& loaded = add_plugin(next, "probe", true, "", anvil / "data");
            loaded.manifest.folder = mods.plugins[0].load_folder;
            loaded.approved_hash = hash;
            sources.plugins = &next.make();
            CHECK(next.load("probe") != nullptr);  // its approved copy still has the approved hash
            sources.overlay = test_overlay();
            Control control(sources);
            control.loading_done();
            const AnvilControlService& svc = *control.service();
            AnvilControlModPlugin m{};
            m.size = sizeof(m);
            CHECK(svc.mod_plugin(0, &m) == 1 && std::string(m.state) == "approved" && m.loaded == 1);
            CHECK(std::string(m.approved_hash) == hash && m.can_approve == 0 && m.can_revoke == 1 && m.approved_next_start == 0);
            CHECK(std::string(m.approved_by) == "player" && m.list_may_approve == 0);
            AnvilControlPlugin p{};
            p.size = sizeof(p);
            CHECK(svc.plugin(0, &p) == 1 && std::string(p.mod) == "Probe Mod" && p.awaiting_approval == 0);
            AnvilControlResult result{};
            CHECK(writes_of(svc).revoke_mod_plugin(test_overlay(), 0, &result) == ANVIL_OK);
            CHECK(svc.mod_plugin(0, &m) == 1 && m.revoked_next_start == 1 && m.can_approve == 1);
            CHECK(fs::exists(approved_copy(anvil, "probe", hash)));  // in use by this start
        }
        fs::remove_all(dir);
    });
    run("control: the next start's plan, from this start's inventory and the choices saved now", [] {
        const fs::path dir = fresh_dir("anvil-control-next-start");
        const fs::path anvil = dir / "anvil";
        const fs::path user = dir / "user";
        for (const char* id : {"a", "b"}) {
            write_file(anvil / "plugins" / id / "plugin.toml",
                       plugin_toml(id, std::string(id) == "b" ? "\n[[dependencies]]\nid = \"a\"\nversion = \"*\"\n" : ""));
            write_file(anvil / "plugins" / id / (std::string(id) + ".dll"), "MZ");
        }
        const fs::path mod = user / "mod" / "probe-mod";
        write_file(mod / "anvil" / "probe" / "plugin.toml", plugin_toml("probe"));
        write_file(mod / "anvil" / "probe" / "probe.dll", "MZ");
        write_file(user / "mod" / "probe-mod.mod", "name=\"Probe Mod\"\npath=\"mod/probe-mod\"\n");
        write_file(user / "dlc_load.json", "{\"enabled_mods\":[\"mod/probe-mod.mod\"]}");

        const PluginInventory inventory = take_inventory(anvil, user, GameImage{});
        ModDiscovery mods = discover_mod_plugins(anvil, user, inventory.local_ids());
        TestStart start;
        add_plugin(start, "a", true, "", anvil / "data");
        add_plugin(start, "b", true, "[[dependencies]]\nid = \"a\"\nversion = \"*\"\n", anvil / "data");
        ControlSources sources;
        sources.anvil_dir = anvil;
        sources.plugins = &start.make();
        sources.mods = &mods;
        sources.inventory = &inventory;
        sources.overlay = test_overlay();
        Control control(sources);
        control.loading_done();
        const AnvilControlService& svc = *control.service();
        CHECK(svc.size >= offsetof(AnvilControlService, mod_plugin_next_start) + sizeof(void*));
        AnvilControlNextStart n{};
        n.size = sizeof(n);
        CHECK(svc.next_start("b", &n) == 1 && n.loads == 1 && std::string(n.why).empty() && std::string(n.reason).empty());
        CHECK(svc.mod_plugin_next_start(0, &n) == 1 && n.loads == 0 && std::string(n.why) == "approval");
        // Turned off in the game: the plan of the next start says so, and what needs it.
        AnvilControlResult result{};
        CHECK(writes_of(svc).switch_set(test_overlay(), "a", ANVIL_CONTROL_SWITCH_ON, 0, nullptr, &result) == ANVIL_OK);
        CHECK(svc.next_start("a", &n) == 1 && n.loads == 0 && std::string(n.why) == "off");
        CHECK(svc.next_start("b", &n) == 1 && n.loads == 0 && std::string(n.why) == "needs" && std::string(n.needs) == "a" &&
              std::string(n.through).empty() && i18n::parse(n.reason_message).code == "requires_missing");
        // Approved in the game: it loads from the next start.
        AnvilControlModPlugin m{};
        m.size = sizeof(m);
        CHECK(svc.mod_plugin(0, &m) == 1);
        const std::string hash = m.hash;
        CHECK(writes_of(svc).approve_mod_plugin(test_overlay(), 0, hash.c_str(), &result) == ANVIL_OK);
        CHECK(svc.mod_plugin_next_start(0, &n) == 1 && n.loads == 1);
        // A plugin installed while the game runs is in the plan after a restart, not now.
        write_file(anvil / "plugins" / "c" / "plugin.toml", plugin_toml("c"));
        write_file(anvil / "plugins" / "c" / "c.dll", "MZ");
        CHECK(svc.next_start("c", &n) == 0 && svc.mod_plugin_next_start(1, &n) == 0);
        // Everything turned off in anvil.toml: no plan to report.
        CHECK(writes_of(svc).disable_next_start != nullptr);
        write_file(anvil / "anvil.toml", "enabled = false\n");
        CHECK(writes_of(svc).switch_set(test_overlay(), "a", ANVIL_CONTROL_SWITCH_ON, 1, nullptr, &result) == ANVIL_OK);
        CHECK(svc.next_start("b", &n) == 0);
        fs::remove_all(dir);
    });
    run("control: the overlay writes holds from a copy's marks, and the next start's plan skips a held hash (ADR 0016 A2, A5)", [] {
        const fs::path dir = fresh_dir("anvil-control-holds");
        const fs::path anvil = dir / "anvil";
        const fs::path user = dir / "user";
        for (const char* id : {"a", "b"}) {
            write_file(anvil / "plugins" / id / "plugin.toml", plugin_toml(id));
            write_file(anvil / "plugins" / id / (std::string(id) + ".dll"), "MZ");
        }
        const fs::path mod = user / "mod" / "probe-mod";
        write_file(mod / "anvil" / "probe" / "plugin.toml", plugin_toml("probe"));
        write_file(mod / "anvil" / "probe" / "probe.dll", "MZ");
        write_file(user / "mod" / "probe-mod.mod", "name=\"Probe Mod\"\npath=\"mod/probe-mod\"\n");
        write_file(user / "dlc_load.json", "{\"enabled_mods\":[\"mod/probe-mod.mod\"]}");

        const PluginInventory inventory = take_inventory(anvil, user, GameImage{});
        ModDiscovery mods = discover_mod_plugins(anvil, user, inventory.local_ids());
        TestStart start;
        add_plugin(start, "a", true, "", anvil / "data");
        add_plugin(start, "b", true, "", anvil / "data");
        ControlSources sources;
        sources.anvil_dir = anvil;
        sources.plugins = &start.make();
        sources.mods = &mods;
        sources.inventory = &inventory;
        sources.overlay = test_overlay();
        Control control(sources);
        control.loading_done();
        const AnvilControlService& svc = *control.service();
        AnvilControlModPlugin m{};
        m.size = sizeof(m);
        CHECK(svc.mod_plugin(0, &m) == 1);
        const std::string probe = m.hash;
        AnvilControlResult result{};
        CHECK(writes_of(svc).approve_mod_plugin(test_overlay(), 0, probe.c_str(), &result) == ANVIL_OK);
        const std::string a = hash_plugin_folder(anvil / "plugins" / "a").sha256;
        // A copy that blocks the approved hash of probe and withdraws a's version as harmful;
        // b is named by no mark, so its folder is not hashed and nothing holds it.
        const auto mark = [](const std::string& hash, const char* why, const char* id, const char* cleared) {
            return AnvilControlHoldMark{sizeof(AnvilControlHoldMark), hash.c_str(), why, id, "", "2026-12-05",
                                        "Sends the save to a server.", cleared, *cleared ? "Another plugin's report." : ""};
        };
        AnvilControlHoldMark marks[2] = {mark(probe, "blocked", "probe", ""), mark(a, "withdrawn", "a", "")};
        CHECK(writes_of(svc).update_holds(test_overlay(), marks, 2, &result) == ANVIL_OK && result.saved == 1);
        TrustFile trust = read_trust(anvil / "trust.toml");
        CHECK(trust.error.empty() && trust.holds.size() == 2 && trust.find("probe") != nullptr);
        CHECK(trust.hold(probe)->why == "blocked" && trust.hold(probe)->holds() && trust.hold(a)->why == "withdrawn");
        AnvilControlNextStart n{};
        n.size = sizeof(n);
        CHECK(svc.mod_plugin_next_start(0, &n) == 1 && n.loads == 0 && std::string(n.why) == "held");
        CHECK(std::string(n.hold_why) == "blocked" && std::string(n.hold_since) == trust.hold(probe)->since &&
              std::string(n.hold_overruled).empty());
        CHECK(svc.next_start("a", &n) == 1 && n.loads == 0 && std::string(n.why) == "held");
        // The hold's own facts, for an overlay whose copy of the list in hand no longer marks it.
        CHECK(std::string(n.hold_why) == "withdrawn" && std::string(n.hold_since) == trust.hold(a)->since);
        CHECK(svc.next_start("b", &n) == 1 && n.loads == 1 && std::string(n.hold_why).empty());
        // The same copy again: nothing to write.
        CHECK(writes_of(svc).update_holds(test_overlay(), marks, 2, &result) == ANVIL_OK && result.saved == 0);
        // The team takes back its mark on probe (A5): its hold goes and it loads again; a's stays.
        AnvilControlHoldMark cleared = mark(probe, "", "", "2026-12-09");
        CHECK(writes_of(svc).update_holds(test_overlay(), &cleared, 1, &result) == ANVIL_OK && result.saved == 1);
        trust = read_trust(anvil / "trust.toml");
        CHECK(trust.holds.size() == 1 && trust.hold(probe) == nullptr && trust.hold(a) != nullptr);
        CHECK(svc.mod_plugin_next_start(0, &n) == 1 && n.loads == 1);
        // Refused, and nothing written: a short hash, a `why` that is not a hold's, a mark that
        // neither holds nor clears, an entry size that is not the core's.
        AnvilControlHoldMark bad = marks[1];
        const std::string two_digits = "00";
        bad.hash = two_digits.c_str();
        CHECK(writes_of(svc).update_holds(test_overlay(), &bad, 1, &result) == ANVIL_ERROR_INVALID_ARGUMENT);
        bad = marks[1];
        bad.why = "crash";
        CHECK(writes_of(svc).update_holds(test_overlay(), &bad, 1, &result) == ANVIL_ERROR_INVALID_ARGUMENT);
        bad.why = "";
        CHECK(writes_of(svc).update_holds(test_overlay(), &bad, 1, &result) == ANVIL_ERROR_INVALID_ARGUMENT);
        bad = marks[1];
        bad.size = sizeof(bad) - 1;
        CHECK(writes_of(svc).update_holds(test_overlay(), &bad, 1, &result) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(writes_of(svc).update_holds(test_overlay(), nullptr, 1, &result) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(read_trust(anvil / "trust.toml").holds.size() == 1);
        fs::remove_all(dir);
    });

    run("control: only the overlay Anvil ships writes, and anvil.log names the writer (design §15)", [] {
        const fs::path dir = fresh_dir("anvil-control-writer");
        const fs::path anvil = dir / "anvil";
        // This process's log goes to the start's anvil.log, which log_tail reads back.
        Log::instance().open(anvil / "anvil.log");

        // shipped_overlay: the overlay by how the start loaded it, not by its id.
        {
            TestStart start;
            start.add(plugin_toml("anvil-overlay", "", "1.2.3", "early"), anvil / "plugins" / "anvil-overlay");
            start.add(plugin_toml("tongs"), anvil / "plugins" / "tongs");
            const PluginSet& set = start.make();
            CHECK(shipped_overlay(set, anvil / "plugins") == start.handle("anvil-overlay"));
            CHECK(shipped_overlay(set, anvil / "Plugins" / ".") == start.handle("anvil-overlay"));  // case, form
            CHECK(shipped_overlay(set, dir / "elsewhere") == nullptr);
        }
        {
            TestStart start;  // a copy with the id, from another folder
            start.add(plugin_toml("anvil-overlay", "", "1.2.3", "early"), dir / "copy" / "anvil-overlay");
            CHECK(shipped_overlay(start.make(), anvil / "plugins") == nullptr);
        }
        {
            TestStart start;  // from a mod: it runs from its approved copy
            start.add(plugin_toml("anvil-overlay", "", "1.2.3", "early"), anvil / "plugins" / "anvil-overlay").approved_hash =
                std::string(64, 'a');
            CHECK(shipped_overlay(start.make(), anvil / "plugins") == nullptr);
        }
        {
            TestStart start;  // none
            start.add(plugin_toml("tongs"), anvil / "plugins" / "tongs");
            CHECK(shipped_overlay(start.make(), anvil / "plugins") == nullptr);
        }

        TestStart start;
        add_plugin(start, "anvil-overlay", true, "", anvil / "data", kOverlaySchema, "early");
        add_plugin(start, "tongs", true, "", anvil / "data");
        ControlSources sources;
        sources.anvil_dir = anvil;
        sources.plugins = &start.make();
        AnvilPlugin* overlay = start.handle("anvil-overlay");
        AnvilPlugin* tongs = start.handle("tongs");
        sources.overlay = overlay;
        Control control(sources);
        const AnvilControlService& svc = *control.service();
        const AnvilControlWrites* w = svc.writes(overlay);
        CHECK(w != nullptr && w->size == sizeof(AnvilControlWrites));
        if (w == nullptr) return;
        // Any other caller gets no writes; a pointer that is no handle is only compared.
        const size_t warnings = Log::instance().warning_count();
        CHECK(svc.writes(tongs) == nullptr && svc.writes(nullptr) == nullptr);
        CHECK(svc.writes(reinterpret_cast<AnvilPlugin*>(uintptr_t{0x10})) == nullptr);
        // A write that names another caller changes nothing.
        AnvilControlResult result{};
        result.size = sizeof(result);
        CHECK(w->disable_next_start(tongs, "tongs", &result) == ANVIL_ERROR_UNSUPPORTED && result.saved == 0 &&
              contains_text(result.error, "only the overlay Anvil ships writes"));
        CHECK(w->setting_set_text(tongs, "anvil-overlay", 0, "F11", &result) == ANVIL_ERROR_UNSUPPORTED);
        CHECK(w->set_trusted_list(nullptr, 1, &result) == ANVIL_ERROR_UNSUPPORTED && svc.trusted_list() == 0);
        CHECK(!fs::exists(anvil / "anvil.toml") && !control.disabled_next_start("tongs"));
        Text value;
        CHECK(svc.setting_value("anvil-overlay", 0, ANVIL_CONTROL_VALUE_SAVED, Text::sink, &value) == 1 &&
              value.value == "Ctrl+Shift+F12");
        // anvil.log notes each refused caller once: tongs, null and 0x10.
        CHECK(Log::instance().warning_count() == warnings + 3);
        if (Log::instance().warning_count() <= Log::kMaxWarnings) {
            const auto lines = Log::instance().warnings();
            CHECK(contains_text(lines[lines.size() - 3], "plugin tongs asked to change the player's choices through anvil.control"));
            CHECK(contains_text(lines.back(), "a caller without a plugin's handle"));
        }

        // The overlay's writes go through, and each line names it; a setting's line has no value.
        CHECK(w->setting_set_text(overlay, "anvil-overlay", 0, "F11", &result) == ANVIL_OK);
        CHECK(w->setting_reset(overlay, "anvil-overlay", 1, &result) == ANVIL_OK);
        CHECK(w->disable_next_start(overlay, "tongs", &result) == ANVIL_OK && result.saved == 1);
        Text tail;
        svc.log_tail(20, Text::sink, &tail);
        CHECK(contains_text(tail.value, "[anvil] anvil-overlay's setting panel_key is changed (by anvil-overlay)"));
        CHECK(contains_text(tail.value, "[anvil] anvil-overlay's setting scale is reset (by anvil-overlay)"));
        CHECK(contains_text(tail.value, "tongs is disabled from the next start (disabled_plugins in anvil.toml) (by anvil-overlay)"));
        CHECK(contains_text(tail.value, "plugin tongs asked to change the player's choices"));
    });

    run("control: the generation moves when a read may answer otherwise, and only then (design §15)", [] {
        const fs::path dir = fresh_dir("anvil-control-generation");
        const fs::path anvil = dir / "anvil";
        TestStart start;
        add_plugin(start, "anvil-overlay", true, "", anvil / "data", kOverlaySchema, "early");
        add_plugin(start, "tongs", true, "", anvil / "data");
        ControlSources sources;
        sources.anvil_dir = anvil;
        sources.plugins = &start.make();
        AnvilPlugin* overlay = start.handle("anvil-overlay");
        sources.overlay = overlay;
        Control control(sources);
        const AnvilControlService& svc = *control.service();
        CHECK(svc.size >= offsetof(AnvilControlService, generation) + sizeof(void*));
        const uint64_t g0 = svc.generation();

        // Reads leave it.
        AnvilControlStatus status{};
        status.size = sizeof(status);
        svc.status(&status);
        AnvilControlPlugin p{};
        p.size = sizeof(p);
        CHECK(svc.plugin(0, &p) == 1);
        Text value;
        CHECK(svc.setting_value("anvil-overlay", 0, ANVIL_CONTROL_VALUE_SAVED, Text::sink, &value) == 1);
        CHECK(svc.generation() == g0);

        // The end of loading, a warning the log keeps, a session: each moves it.
        control.loading_done();
        const uint64_t g1 = svc.generation();
        CHECK(g1 != g0);
        const size_t kept = Log::instance().warning_count();
        Log::instance().write(ANVIL_LOG_WARNING, "tongs", "a warning the panel lists");
        const uint64_t g2 = svc.generation();
        if (kept < Log::kMaxWarnings) {
            CHECK(g2 != g1);
            CHECK(Log::instance().warning(kept) == std::optional<std::string>("[tongs] a warning the panel lists"));
        } else {
            CHECK(g2 == g1);  // the log keeps no more, so the list does not change
        }
        CHECK(!Log::instance().warning(Log::instance().warning_count()).has_value());
        ServiceBus bus;
        control.follow_sessions(bus);
        CHECK(bus.publish(ANVIL_GAME_EVENT_SESSION, nullptr) == 1);
        const uint64_t g3 = svc.generation();
        CHECK(g3 != g2);

        // A write moves it once it is over; the reads after it leave it.
        AnvilControlResult result{};
        CHECK(control.writes(overlay)->setting_set_text(overlay, "anvil-overlay", 0, "F11", &result) == ANVIL_OK);
        const uint64_t g4 = svc.generation();
        CHECK(g4 != g3);
        svc.status(&status);
        CHECK(svc.setting_value("anvil-overlay", 0, ANVIL_CONTROL_VALUE_SAVED, Text::sink, &value) == 1 &&
              value.value == "F11");
        CHECK(svc.generation() == g4);

        // A struct with a size of 0 gets nothing (v1 filled status and
        // setting_info whole, past the struct of a caller with an older header).
        constexpr size_t kLarger = sizeof(AnvilControlStatus) > sizeof(AnvilControlSetting) ? sizeof(AnvilControlStatus)
                                                                                         : sizeof(AnvilControlSetting);
        alignas(8) unsigned char raw[kLarger + 16];
        std::memset(raw, 0xAB, sizeof(raw));
        const uint32_t zero = 0;
        std::memcpy(raw, &zero, sizeof(zero));
        svc.status(reinterpret_cast<AnvilControlStatus*>(raw));
        bool untouched = true;
        for (size_t i = sizeof(zero); i < sizeof(raw); ++i) untouched = untouched && raw[i] == 0xAB;
        CHECK(untouched);
        std::memset(raw, 0xAB, sizeof(raw));
        std::memcpy(raw, &zero, sizeof(zero));
        CHECK(svc.setting_info("anvil-overlay", 0, reinterpret_cast<AnvilControlSetting*>(raw)) == 0);
        untouched = true;
        for (size_t i = sizeof(zero); i < sizeof(raw); ++i) untouched = untouched && raw[i] == 0xAB;
        CHECK(untouched);
    });

    run("control: the previous crash is new once", [] {
        const fs::path dir = fresh_dir("anvil-control-previous");
        const fs::path anvil = dir / "anvil";
        write_file(anvil / "crashes" / "2026-10-20_18-05-11.json",
                   report_json("in_plugin_change", {"tongs", "bellows"}, true, "in plugin tongs's change",
                               "https://example.org/t"));
        write_file(anvil / "crashes" / "2026-10-20_18-05-11.txt", "Anvil crash report\r\n");
        ControlSources sources;
        sources.anvil_dir = anvil;
        sources.previous_crash = crash_report_names(anvil / "crashes").front();
        {
            sources.overlay = test_overlay();
            Control control(sources);
            AnvilControlCrash crash{};
            crash.size = sizeof(crash);
            CHECK(control.service()->previous_crash(&crash) == 1);
            CHECK(crash.is_new == 1 && std::string(crash.name) == "2026-10-20_18-05-11");
            CHECK(std::string(crash.level) == "in_plugin_change" && std::string(crash.plugins) == "tongs, bellows");
            CHECK(std::string(crash.summary) == "in plugin tongs's change" && crash.before_game_ready == 1);
            CHECK(std::string(crash.issues) == "https://example.org/t" &&
                  std::string(crash.report) == "Anvil crash report\r\n");
            CHECK(fs::path(crash.path) == anvil / "crashes" / "2026-10-20_18-05-11.txt");
            CHECK(crash.size == sizeof(crash) && crash.of_failed_starts == 0);  // no start counted it
            AnvilControlCrash again{};
            again.size = sizeof(again);
            CHECK(control.service()->previous_crash(&again) == 1 && again.is_new == 1);  // the same in this process
            CHECK(read_file(anvil / "data" / "anvil" / "crash-shown.txt") == "2026-10-20_18-05-11\n");
        }
        {
            Control next_start(sources);
            AnvilControlCrash crash{};
            crash.size = sizeof(crash);
            CHECK(next_start.service()->previous_crash(&crash) == 1 && crash.is_new == 0);
        }
        {
            // A failed start this start counted wrote it; a caller built
            // before of_failed_starts gets nothing past its own struct.
            sources.previous_crash_of_failed_starts = true;
            Control control(sources);
            AnvilControlCrash crash{};
            crash.size = sizeof(crash);
            CHECK(control.service()->previous_crash(&crash) == 1 && crash.of_failed_starts == 1);
            AnvilControlCrash older{};
            older.size = static_cast<uint32_t>(offsetof(AnvilControlCrash, of_failed_starts));
            older.of_failed_starts = 7;
            CHECK(control.service()->previous_crash(&older) == 1 && older.size == offsetof(AnvilControlCrash, of_failed_starts));
            CHECK(std::string(older.name) == "2026-10-20_18-05-11" && older.of_failed_starts == 7);
            AnvilControlCrash none{};
            CHECK(control.service()->previous_crash(&none) == 0 && none.name == nullptr);  // size 0: nothing
            sources.previous_crash_of_failed_starts = false;
        }
        {
            sources.previous_crash = "missing";
            sources.overlay = test_overlay();
            Control control(sources);
            AnvilControlCrash crash{};
            crash.size = sizeof(crash);
            CHECK(control.service()->previous_crash(&crash) == 0);
        }
        // Without a Control (the table outlives it) every call reports nothing.
        const AnvilControlService* svc = nullptr;
        {
            sources.overlay = test_overlay();
            Control control(sources);
            svc = control.service();
        }
        AnvilControlStatus status{};
        status.size = sizeof(status);
        svc->status(&status);
        AnvilControlPlugin p{};
        AnvilControlCrash crash{};
        crash.size = sizeof(crash);
        CHECK(status.size == sizeof(status) && status.plugins == 0 && svc->plugin(0, &p) == 0);
        CHECK(svc->previous_crash(&crash) == 0 && svc->setting_count("x") == 0);
        fs::remove_all(dir);
    });
}
