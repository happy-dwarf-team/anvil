// Settings profiles that follow the mod set (ADR 0015): the selector and the
// [profile.<id>] tables of settings.toml, version ranges, Automatic's choice,
// the start plan's module switches, the values a plugin reads and the
// player's file (the custom set). Part of anvil_tests.
#include "core/last_start.hpp"
#include "core/plugin_settings.hpp"
#include "core/profiles.hpp"
#include "core/settings.hpp"
#include "core/start_plan.hpp"
#include "test_support.hpp"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace anvil;
namespace fs = std::filesystem;

namespace {

bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

constexpr const char* kModules = R"toml(
[[modules]]
id = "fast"
name = "Fast"
affects_gameplay = false

[[modules]]
id = "big"
name = "For big mods"
affects_gameplay = false
default = false
)toml";

constexpr const char* kSettings = R"toml(
[setting.profile]
type = "profile"
label = "Settings profile"

[setting.budget_mb]
type = "int"
default = 1024
min = 64
max = 8192
label = "Budget (MB)"

[setting.interval_ms]
type = "int"
default = 100
min = 0
max = 1000
label = "Interval (ms)"
restart = false

[profile.default]
label = "Default"

[profile.mt3]
label = "MEIOU and Taxes 3.0"
description = "For its script variables."
match = [{ workshop_id = "2630437525", version = ">=3.0, <3.1" }]
modules = { big = true }
values = { budget_mb = 2048 }

[profile.anbennar]
label = "Anbennar"
match = [{ name = "Anbennar: A Fantasy Total Conversion" }]
modules = { fast = false }
)toml";

SettingsFile schema(const std::string& text = kSettings) {
    const SettingsFileResult r = parse_settings_text(text);
    if (!r.file) std::printf("  settings error: %s (line %u)\n", r.error.c_str(), r.line);
    return r.file ? *r.file : SettingsFile{};
}

std::string error_of(const std::string& text) {
    const SettingsFileResult r = parse_settings_text(text);
    return r.file ? std::string() : r.error;
}

PlaysetMod mod(const std::string& name, const std::string& version, const std::string& workshop) {
    PlaysetMod m;
    m.name = name;
    m.version = version;
    m.workshop_id = workshop;
    m.descriptor = "mod/ugc_" + workshop + ".mod";
    return m;
}

const PlaysetMod kMt3 = mod("MEIOU and Taxes v3.0", "v3.0", "2630437525");

fs::path scratch(const char* name) {
    const auto dir = fs::temp_directory_path() / ("anvil_profile_tests_" + std::to_string(GetCurrentProcessId())) / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

void write(const fs::path& file, const std::string& text) { std::ofstream(file, std::ios::binary) << text; }

int64_t int_of(const PluginSettings& p, const SettingsFile& s, const char* name) { return p.get_int(s.find(name)->id); }

}  // namespace

void profile_tests() {
    run("profiles: the selector reads as an enum of auto, the profiles and custom (ADR 0015)", [] {
        const SettingsFile s = schema();
        const Setting* selector = s.selector();
        CHECK(selector != nullptr && selector->type == SettingType::Enum && selector->profile_selector);
        CHECK(selector != nullptr && selector->options.size() == 5);
        CHECK(selector != nullptr && selector->options[0].name == "auto" && selector->options[1].name == "default" &&
              selector->options[2].name == "mt3" && selector->options[3].name == "anbennar" &&
              selector->options[4].name == "custom");
        CHECK(selector != nullptr && selector->options[2].label == "MEIOU and Taxes 3.0");
        CHECK(selector != nullptr && selector->default_value.integer == 0 && selector->restart);
        CHECK(s.profiles.size() == 3);
        const Profile* mt3 = s.find_profile("mt3");
        CHECK(mt3 != nullptr && mt3->match.size() == 1 && mt3->match[0].workshop_id == "2630437525" &&
              mt3->match[0].version == ">=3.0, <3.1");
        CHECK((mt3 != nullptr && mt3->modules.size() == 1 && mt3->modules[0] == std::pair<std::string, bool>("big", true)));
        CHECK(mt3 != nullptr && mt3->values.size() == 1 && mt3->values[0].second.integer == 2048);
        // A plugin without a selector has no profiles and reads as before.
        const SettingsFile plain = schema("[setting.a]\ntype = \"bool\"\ndefault = true\nlabel = \"A\"\n");
        CHECK(plain.selector() == nullptr && plain.profiles.empty());
    });

    run("profiles: schema errors", [] {
        const std::string selector = "[setting.profile]\ntype = \"profile\"\nlabel = \"P\"\n";
        const std::string budget = "[setting.budget]\ntype = \"int\"\ndefault = 1\nlabel = \"B\"\n";
        const std::string fallback = "[profile.default]\nlabel = \"Default\"\n";
        CHECK(has(error_of(selector), "needs [profile.default]"));
        CHECK(has(error_of(budget + fallback), "need a setting of type = \"profile\""));
        CHECK(has(error_of(selector + "default = \"auto\"\n" + fallback), "does not take 'default'"));
        CHECK(has(error_of(selector + "restart = false\n" + fallback), "restart must be true"));
        CHECK(has(error_of(selector + fallback + "[setting.second]\ntype = \"profile\"\nlabel = \"Q\"\n"), "at most one"));
        CHECK(has(error_of(selector + "[profile.default]\nlabel = \"D\"\nmatch = [{ name = \"X\" }]\n"), "takes no 'match'"));
        CHECK(has(error_of(selector + fallback + "[profile.big]\nlabel = \"Big\"\n"), "missing 'match'"));
        CHECK(has(error_of(selector + fallback + "[profile.custom]\nlabel = \"C\"\nmatch = [{ name = \"X\" }]\n"),
                  "a choice of the selector"));
        CHECK(has(error_of(selector + fallback + "[profile.big]\nlabel = \"Big\"\nmatch = [{ version = \">=1\" }]\n"),
                  "needs workshop_id or name"));
        CHECK(has(error_of(selector + fallback + "[profile.big]\nlabel = \"Big\"\nmatch = [{ workshop_id = \"abc\" }]\n"),
                  "Workshop item's number"));
        CHECK(has(error_of(selector + fallback + "[profile.big]\nlabel = \"Big\"\nmatch = [{ name = \"X\", version = \"3.0\" }]\n"),
                  "must start with"));
        CHECK(has(error_of(selector + budget + fallback +
                           "[profile.big]\nlabel = \"Big\"\nmatch = [{ name = \"X\" }]\nvalues = { nothing = 1 }\n"),
                  "'nothing' is not a setting"));
        CHECK(has(error_of(selector + budget + fallback +
                           "[profile.big]\nlabel = \"Big\"\nmatch = [{ name = \"X\" }]\nvalues = { profile = \"auto\" }\n"),
                  "does not set the selector"));
        CHECK(has(error_of(selector + budget + fallback +
                           "[profile.big]\nlabel = \"Big\"\nmatch = [{ name = \"X\" }]\nvalues = { budget = \"many\" }\n"),
                  "values.budget"));
        CHECK(has(error_of(selector + fallback + "[profile.big]\nmatch = [{ name = \"X\" }]\n"), "missing 'label'"));
        // A module a profile names must be declared in plugin.toml.
        const SettingsFile s = schema();
        const auto manifest = parse_manifest_text(plugin_toml("p", kModules), L"C:\\p").manifest;
        uint32_t line = 0;
        CHECK(manifest && settings_module_error(s, *manifest, line).empty());
        const auto without = parse_manifest_text(plugin_toml("p", "[[modules]]\nid = \"fast\"\nname = \"F\"\naffects_gameplay = false\n"),
                                                 L"C:\\p")
                                 .manifest;
        CHECK(without && has(settings_module_error(s, *without, line), "profile mt3: modules: module 'big'") && line > 0);
    });

    run("profiles: versions and ranges", [] {
        CHECK(version_in_range("v3.0", ">=3.0, <3.1"));
        CHECK(version_in_range("3.0.2", ">=3.0, <3.1"));
        CHECK(!version_in_range("3.1", ">=3.0, <3.1"));
        CHECK(!version_in_range("v2.9.9", ">=3.0"));
        CHECK(version_in_range("1", "=1.0.0"));
        CHECK(version_in_range("V1.37.5b", ">1.37.4"));
        CHECK(!version_in_range("", ">=1"));        // no version: outside every range
        CHECK(!version_in_range("beta", ">=1"));    // no leading number
        CHECK(version_in_range("anything", ""));    // no range: any version
        CHECK(version_in_range("2", "<=2, >1"));
        std::string error;
        CHECK(!parse_version_range("~3.0", error) && has(error, "must start with"));
        CHECK(!parse_version_range(">=3.x", error) && has(error, "not a version"));
        CHECK(!parse_version_range(" ", error));
    });

    run("profiles: Automatic picks the first profile whose match holds", [] {
        const SettingsFile s = schema();
        ProfileResolution r = resolve_automatic(s, {mod("Other", "1", "1"), kMt3});
        CHECK(r.selected == "auto" && r.resolved == "mt3" && r.automatic == "mt3");
        CHECK(r.mod_name == "MEIOU and Taxes v3.0" && r.mod_version == "v3.0" && r.mod_workshop_id == "2630437525");
        CHECK(has(profile_log_line(s, r), "settings profile Automatic: 'mt3' (MEIOU and Taxes 3.0) (mod 'MEIOU and Taxes v3.0' v3.0, Workshop 2630437525)"));
        // File order decides, not the order of the mods.
        r = resolve_automatic(s, {mod("Anbennar: A Fantasy Total Conversion", "1", "1385440355"), kMt3});
        CHECK(r.resolved == "mt3");
        r = resolve_automatic(s, {mod("Anbennar: A Fantasy Total Conversion", "1", "1385440355")});
        CHECK(r.resolved == "anbennar");
        // No match: the default profile.
        r = resolve_automatic(s, {});
        CHECK(r.resolved == "default" && r.mod_name.empty() && r.outside.empty());
        CHECK(has(profile_log_line(s, r), "'default' (Default) (no profile matches the enabled mods)"));
        // An update outside the range falls back to default, and says so.
        r = resolve_automatic(s, {mod("MEIOU and Taxes v3.1", "v3.1", "2630437525")});
        CHECK(r.resolved == "default" && r.outside.size() == 1);
        CHECK(r.outside.size() == 1 && has(r.outside[0], "mod 'MEIOU and Taxes v3.1' v3.1 is outside the range of profile 'mt3' (>=3.0, <3.1)"));
        // Same identity, no version: outside too.
        r = resolve_automatic(s, {mod("M&T", "", "2630437525")});
        CHECK(r.resolved == "default" && r.outside.size() == 1 && has(r.outside[0], "(no version)"));
    });

    run("profiles: the player's choice and the environment", [] {
        const SettingsFile s = schema();
        ProfileResolution r = resolve_profile(s, std::string("profile = \"custom\"\n"), std::nullopt, {kMt3});
        CHECK(r.selected == "custom" && r.resolved == "custom" && r.custom() && r.automatic == "mt3");
        CHECK(r.source == ProfileResolution::Source::File);
        r = resolve_profile(s, std::string("profile = \"anbennar\"\n"), std::nullopt, {kMt3});
        CHECK(r.selected == "anbennar" && r.resolved == "anbennar" && r.automatic == "mt3");
        CHECK(has(profile_log_line(s, r), "settings profile 'anbennar'"));
        r = resolve_profile(s, std::string("profile = \"gone\"\n"), std::nullopt, {kMt3});
        CHECK(r.selected == "auto" && r.resolved == "mt3" && has(r.warning, "profile"));
        r = resolve_profile(s, std::nullopt, std::string("custom"), {kMt3});
        CHECK(r.resolved == "custom" && r.source == ProfileResolution::Source::Environment);
        CHECK(has(profile_log_line(s, r), "(environment variable)"));
        r = resolve_profile(s, std::string("profile = \"custom\"\n"), std::string("nope"), {kMt3});
        CHECK(r.resolved == "custom" && has(r.warning, "'nope' is not a profile"));
    });

    run("profiles: a profile's values and module switches", [] {
        const SettingsFile s = schema();
        const auto manifest = parse_manifest_text(plugin_toml("p", kModules), L"C:\\p").manifest;
        CHECK(manifest.has_value());
        if (!manifest) return;
        CHECK((profile_modules_on(s, *manifest, "default") == std::vector<bool>{true, false}));
        CHECK((profile_modules_on(s, *manifest, "mt3") == std::vector<bool>{true, true}));
        CHECK((profile_modules_on(s, *manifest, "anbennar") == std::vector<bool>{false, false}));
        const auto values = profile_values(s, "mt3", "auto");
        CHECK(values[s.find("budget_mb")->id].integer == 2048 && values[s.find("interval_ms")->id].integer == 100);
        CHECK(values[s.selector()->id].integer == 0);
        CHECK(profile_values(s, "default", "mt3")[s.find("budget_mb")->id].integer == 1024);
    });

    run("profiles: the start plan switches modules by the profile, and Custom by anvil.toml", [] {
        PluginInventory inventory;
        inventory.anvil_dir = L"C:\\game\\anvil";
        inventory.plugins_dir = inventory.anvil_dir / "plugins";
        InventoryPlugin p;
        p.id = "bellows";
        p.folder = inventory.plugins_dir / "bellows";
        p.check.manifest = parse_manifest_text(plugin_toml("bellows", kModules), p.folder);
        p.check.settings = schema();
        p.check.settings_fit = true;
        inventory.local.push_back(p);
        inventory.playset.mods = {kMt3};
        PlayerChoices choices;
        choices.anvil_toml.disabled_modules = {"bellows.fast"};  // the custom set
        StartConditions conditions;
        StartPlan plan = plan_start(inventory, choices, conditions);
        const PlannedPlugin* planned = plan.find("bellows");
        CHECK(planned != nullptr && planned->profile && planned->profile->resolved == "mt3");
        CHECK(planned != nullptr && (planned->modules_on == std::vector<bool>{true, true}));
        // anvil.toml stays as the player saved it: the custom set.
        CHECK((plan.lists.disabled_modules == std::vector<std::string>{"bellows.fast"}));
        choices.settings_files["bellows"] = std::string("profile = \"custom\"\n");
        plan = plan_start(inventory, choices, conditions);
        planned = plan.find("bellows");
        CHECK(planned != nullptr && planned->profile && planned->profile->custom());
        CHECK(planned != nullptr && (planned->modules_on == std::vector<bool>{false, false}));
        // The environment chooses for one start.
        conditions.profiles["bellows"] = "anbennar";
        plan = plan_start(inventory, choices, conditions);
        planned = plan.find("bellows");
        CHECK(planned != nullptr && planned->profile && planned->profile->resolved == "anbennar");
        CHECK(planned != nullptr && (planned->modules_on == std::vector<bool>{false, false}));
        // Without a playset mod that matches: default.
        conditions.profiles.clear();
        choices.settings_files.clear();
        inventory.playset.mods.clear();
        plan = plan_start(inventory, choices, conditions);
        planned = plan.find("bellows");
        CHECK(planned != nullptr && planned->profile && planned->profile->resolved == "default");
        CHECK(planned != nullptr && (planned->modules_on == std::vector<bool>{true, false}));
    });

    run("profiles: values in effect, the custom set and switching to Custom (points 7, 11, 12)", [] {
        const fs::path dir = scratch("custom");
        const fs::path file = dir / "settings.toml";
        const SettingsFile s = schema();
        const auto none = [](const std::string&) { return std::optional<std::string>(); };
        write(file, "budget_mb = 512\n");  // a custom set from earlier, unused under Automatic
        ProfileResolution r = resolve_profile(s, read(file), std::nullopt, {kMt3});
        PluginSettings p;
        p.init(s, file, "bellows", none, {}, r);
        CHECK(int_of(p, s, "budget_mb") == 2048);  // the profile's
        CHECK(std::string(p.get_string(s.selector()->id)) == "mt3");
        CHECK(p.saved(s.find("budget_mb")->id)->integer == 2048);
        CHECK(p.has_custom_values() && p.custom_set()[s.find("budget_mb")->id].integer == 512);
        // Choosing a named profile writes the selector only: the custom set stays.
        PluginSettings::Change c = p.set_text(s.selector()->id, "default");
        CHECK(c.result == ANVIL_OK && c.saved);
        CHECK(has(read(file), "budget_mb = 512") && has(read(file), "profile = \"default\""));
        CHECK(p.saved(s.find("budget_mb")->id)->integer == 1024);
        CHECK(int_of(p, s, "budget_mb") == 2048);  // restart = true: this start keeps the profile's
        // Custom returns to the custom set.
        c = p.set_text(s.selector()->id, "custom");
        CHECK(c.result == ANVIL_OK && p.saved(s.find("budget_mb")->id)->integer == 512);
        CHECK(has(read(file), "budget_mb = 512") && has(read(file), "profile = \"custom\""));
        // Back to Automatic; then an option changes: Custom from the profile's values plus the change.
        c = p.set_text(s.selector()->id, "auto");
        CHECK(!has(read(file), "profile =") && has(read(file), "budget_mb = 512"));
        c = p.set_text(s.find("interval_ms")->id, "50");
        CHECK(c.result == ANVIL_OK && c.applied);
        CHECK(int_of(p, s, "interval_ms") == 50);
        const std::string text = read(file);
        CHECK(has(text, "budget_mb = 2048") && has(text, "interval_ms = 50") && has(text, "profile = \"custom\""));
        CHECK(p.saved(s.selector()->id)->integer == static_cast<int64_t>(s.selector()->options.size() - 1));
        // to_custom under Custom changes nothing.
        c = p.to_custom();
        CHECK(!c.saved && read(file) == text);
    });

    run("profiles: Custom chosen with no custom set starts from the profile, to_custom writes it", [] {
        const fs::path dir = scratch("first");
        const fs::path file = dir / "settings.toml";
        const SettingsFile s = schema();
        const auto none = [](const std::string&) { return std::optional<std::string>(); };
        PluginSettings p;
        p.init(s, file, "bellows", none, {}, resolve_profile(s, std::nullopt, std::nullopt, {kMt3}));
        CHECK(!p.has_custom_values() && !fs::exists(file));
        PluginSettings::Change c = p.set_text(s.selector()->id, "custom");
        CHECK(c.result == ANVIL_OK && has(read(file), "budget_mb = 2048") && has(read(file), "profile = \"custom\""));
        PluginSettings q;
        fs::remove(file);
        q.init(s, file, "bellows", none, {}, resolve_profile(s, std::nullopt, std::nullopt, {kMt3}));
        c = q.to_custom();
        CHECK(c.saved && has(read(file), "budget_mb = 2048") && has(read(file), "profile = \"custom\""));
        // Without a resolution (a plugin off at this start), Automatic is the default profile.
        PluginSettings off;
        fs::remove(file);
        off.init(s, file, "bellows", none, {});
        CHECK(off.saved(s.find("budget_mb")->id)->integer == 1024);
    });

    run("profiles: last-start.toml records the profiles", [] {
        LastStart record;
        record.anvil_version = "1.29.0";
        record.profiles["bellows"] = {"auto", "mt3"};
        std::string error;
        const auto back = parse_last_start(last_start_text(record), error);
        CHECK(back && back->profiles.size() == 1 && back->profiles.at("bellows").selected == "auto" &&
              back->profiles.at("bellows").resolved == "mt3");
        CHECK(has(last_start_text(record), "[profiles]\n\"bellows\" = { selected = \"auto\", resolved = \"mt3\" }"));
    });
}
