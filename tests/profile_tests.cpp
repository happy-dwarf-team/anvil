// Settings profiles that follow the mod set (ADR 0015): the selector and the
// [profile.<id>] tables of settings.toml, version ranges, Automatic's choice,
// the start plan's module switches, the values a plugin reads and the
// player's own choices over a profile (ADR 0023). Part of anvil_tests.
#include "core/discovery.hpp"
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

    run("profiles: the start plan reads the player's pins and switches over the profile (ADR 0023)", [] {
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
        StartConditions conditions;
        StartPlan plan = plan_start(inventory, choices, conditions);
        const PlannedPlugin* planned = plan.find("bellows");
        CHECK(planned != nullptr && planned->profile && planned->profile->selected == "auto" && planned->profile->resolved == "mt3");
        CHECK(planned != nullptr && (planned->modules_on == std::vector<bool>{true, true}) && plan.writes.empty());
        // An entry of anvil.toml is a pin, the player's own: Custom on Automatic, that module off.
        choices.anvil_toml.disabled_modules = {"bellows.fast"};
        plan = plan_start(inventory, choices, conditions);
        planned = plan.find("bellows");
        CHECK(planned != nullptr && planned->profile && planned->profile->custom() && planned->effective &&
              planned->effective->underneath == "mt3" && planned->effective->own == 1 &&
              planned->effective->module_from[0] == ChoiceFrom::Pin);
        CHECK(planned != nullptr && (planned->modules_on == std::vector<bool>{false, true}));
        CHECK((plan.lists.disabled_modules == std::vector<std::string>{"bellows.fast"}) && plan.writes.empty());
        // The same entry after a start of 1.28, which held it as a custom set that was not in use
        // (point 12): it waits for Custom, and leaves anvil.toml where it would be a pin now.
        choices.earlier_selectors = {"bellows"};
        plan = plan_start(inventory, choices, conditions);
        planned = plan.find("bellows");
        CHECK(planned != nullptr && planned->profile && planned->profile->resolved == "mt3" && planned->effective->has_set_aside);
        CHECK(planned != nullptr && (planned->modules_on == std::vector<bool>{true, true}));
        CHECK(plan.lists.disabled_modules.empty() && plan.writes.player_files.size() == 1 &&
              plan.writes.player_files[0].plugin == "bellows" &&
              plan.writes.player_files[0].player_file == inventory.anvil_dir / "data" / "bellows" / "settings.toml");
        // 1.28's Custom: the file's values and the list entries were one set, which is the player's
        // layer where it differs from the profile (budget_mb 1024, fast off, big off against mt3).
        choices.settings_files["bellows"] = std::string("profile = \"custom\"\n");
        plan = plan_start(inventory, choices, conditions);
        planned = plan.find("bellows");
        CHECK(planned != nullptr && planned->profile && planned->profile->custom() && planned->effective->own == 3);
        CHECK(planned != nullptr && (planned->modules_on == std::vector<bool>{false, false}));
        CHECK(plan.lists.disabled_modules.empty() && plan.writes.player_files.size() == 1);
        // The environment chooses for one start, without the player's layer.
        conditions.profiles["bellows"] = "anbennar";
        plan = plan_start(inventory, choices, conditions);
        planned = plan.find("bellows");
        CHECK(planned != nullptr && planned->profile && planned->profile->resolved == "anbennar" &&
              planned->profile->source == ProfileResolution::Source::Environment);
        CHECK(planned != nullptr && (planned->modules_on == std::vector<bool>{false, false}));
        // Without a playset mod that matches: default.
        conditions.profiles.clear();
        choices = PlayerChoices{};
        inventory.playset.mods.clear();
        plan = plan_start(inventory, choices, conditions);
        planned = plan.find("bellows");
        CHECK(planned != nullptr && planned->profile && planned->profile->resolved == "default");
        CHECK(planned != nullptr && (planned->modules_on == std::vector<bool>{true, false}));
    });

    run("profiles: the player's own values lie over the profile, and choosing one sets them aside (ADR 0023, point 9)", [] {
        const fs::path dir = scratch("layers");
        const fs::path file = dir / "data" / "bellows" / "settings.toml";
        const fs::path toml = dir / "anvil.toml";
        fs::create_directories(file.parent_path());
        const SettingsFile s = schema();
        const auto manifest = parse_manifest_text(plugin_toml("bellows", kModules), L"C:\\p").manifest;
        CHECK(manifest.has_value());
        if (!manifest) return;
        const auto none = [](const std::string&) { return std::optional<std::string>(); };
        const AnvilSetting budget = s.find("budget_mb")->id, interval = s.find("interval_ms")->id, selector = s.selector()->id;
        const int64_t custom = static_cast<int64_t>(s.selector()->options.size() - 1);
        const std::string head = "# bellows: your own choices. Anvil Manager and the overlay write this file.\nanvil-format = 2\n";
        PluginSettings p;
        p.init(s, read_plugin_choices(s, *manifest, file, toml, {kMt3}), none);
        CHECK(int_of(p, s, "budget_mb") == 2048);  // the profile's
        CHECK(std::string(p.get_string(selector)) == "mt3" && !fs::exists(file));
        CHECK(p.current(selector)->integer == 0 && p.saved(selector)->integer == 0);  // Automatic now and next
        CHECK(p.value_from(budget) == ChoiceFrom::Profile && p.value_from(interval) == ChoiceFrom::Default);

        // One own value: Custom on Automatic, and the file holds that value alone.
        PluginSettings::Change c = p.set_text(interval, "50");
        CHECK(c.result == ANVIL_OK && c.applied && c.saved && int_of(p, s, "interval_ms") == 50);
        CHECK(read(file) == head + "interval_ms = 50\n");
        EffectiveChoices next = p.next();
        CHECK(next.profile && next.profile->custom() && next.own == 1 && next.differs == 1 && next.underneath == "mt3" &&
              next.base == "auto");
        CHECK(p.saved(selector)->integer == custom && p.saved(budget)->integer == 2048 && p.value_from(interval) == ChoiceFrom::Own);
        CHECK(p.current(selector)->integer == 0 && std::string(p.get_string(selector)) == "mt3");  // this start does not change
        // Back to the value underneath: the entry goes, and the plugin is on its profile again by itself.
        c = p.set_text(interval, "100");
        CHECK(c.saved && c.applied && read(file) == head && p.next().own == 0 && p.saved(selector)->integer == 0);
        // A restart = true value waits for the next start.
        c = p.set_text(budget, "512");
        CHECK(c.result == ANVIL_OK && c.saved && !c.applied && int_of(p, s, "budget_mb") == 2048 &&
              p.saved(budget)->integer == 512);
        CHECK(p.set_text(interval, "50").applied);

        // Choosing a profile sets the player's layer aside; a restart = false value it moves applies at once.
        c = p.set_text(selector, "default");
        CHECK(c.result == ANVIL_OK && c.saved && c.applied && int_of(p, s, "interval_ms") == 100);
        CHECK(read(file) == head + "profile = \"default\"\nset-aside.value.budget_mb = 512\nset-aside.value.interval_ms = 50\n");
        next = p.next();
        CHECK(next.profile && next.profile->resolved == "default" && next.own == 0 && next.has_set_aside &&
              p.saved(budget)->integer == 1024);
        CHECK(int_of(p, s, "budget_mb") == 2048);  // restart = true: this start keeps what it read
        // Custom brings the choices back, over the profile that was chosen.
        c = p.set_text(selector, "custom");
        CHECK(c.result == ANVIL_OK && c.saved && p.saved(budget)->integer == 512 && int_of(p, s, "interval_ms") == 50);
        CHECK(read(file) == head + "profile = \"default\"\nbudget_mb = 512\ninterval_ms = 50\n");
        next = p.next();
        CHECK(next.own == 2 && next.base == "default" && !next.has_set_aside && p.saved(selector)->integer == custom);
        // Custom with choices of the player's own already changes nothing.
        const std::string before = read(file);
        CHECK(p.set_text(selector, "custom").result == ANVIL_OK && read(file) == before);
        // Automatic again: no selector line, and the choices wait once more.
        c = p.set_text(selector, "auto");
        CHECK(read(file) == head + "set-aside.value.budget_mb = 512\nset-aside.value.interval_ms = 50\n");
        CHECK(p.saved(budget)->integer == 2048 && p.saved(selector)->integer == 0);

        // A multiplayer session: an edit that names a locked setting, or would move one, is refused.
        PluginSettings::EditOptions session;
        session.locked.assign(s.settings.size(), false);
        session.locked[budget] = true;
        SettingValue wanted;
        wanted.integer = 4096;
        c = p.edit(PlayerEdit::set_value(budget, wanted), session);
        CHECK(c.result == ANVIL_ERROR_WRONG_PHASE && c.error == "locked in a multiplayer game");
        c = p.edit(PlayerEdit::choose_profile("default"), session);
        CHECK(c.result == ANVIL_ERROR_WRONG_PHASE && c.error == "it would change budget_mb, which is locked in a multiplayer game");
        wanted.integer = 70;
        c = p.edit(PlayerEdit::set_value(interval, wanted), session);
        CHECK(c.result == ANVIL_OK && c.saved && int_of(p, s, "interval_ms") == 70 && p.saved(budget)->integer == 2048);

        // What the files hold is what the next start reads.
        PluginSettings again;
        again.init(s, read_plugin_choices(s, *manifest, file, toml, {kMt3}), none);
        CHECK(int_of(again, s, "interval_ms") == 70 && int_of(again, s, "budget_mb") == 2048 && again.start().has_set_aside &&
              again.start().own == 1);
    });

    run("profiles: a module's switch is an own entry, and a pin goes when its module is switched", [] {
        const fs::path dir = scratch("switches");
        const fs::path file = dir / "data" / "bellows" / "settings.toml";
        const fs::path toml = dir / "anvil.toml";
        fs::create_directories(file.parent_path());
        const SettingsFile s = schema();
        const auto manifest = parse_manifest_text(plugin_toml("bellows", kModules), L"C:\\p").manifest;
        CHECK(manifest.has_value());
        if (!manifest) return;
        const auto none = [](const std::string&) { return std::optional<std::string>(); };
        const std::string head = "# bellows: your own choices. Anvil Manager and the overlay write this file.\nanvil-format = 2\n";
        write(toml, "# mine\ndisabled_modules = [\"bellows.fast\"]\n");
        PluginSettings p;
        p.init(s, read_plugin_choices(s, *manifest, file, toml, {kMt3}), none);
        CHECK((p.start().modules_on == std::vector<bool>{false, true}) && p.start().module_from[0] == ChoiceFrom::Pin &&
              p.start().module_from[1] == ChoiceFrom::Profile && p.start().profile->custom());
        // On is what the profile says: the pin leaves anvil.toml and no entry is left.
        PluginSettings::Change c = p.edit(PlayerEdit::switch_module(0, true));
        // The edits name both module lists: the id is in neither afterwards.
        CHECK(c.result == ANVIL_OK && c.saved && c.list_edits.size() == 2 && c.list_edits[0].key == "enabled_modules" &&
              c.list_edits[1].key == "disabled_modules" && c.list_edits[1].id == "bellows.fast" && !c.list_edits[0].listed &&
              !c.list_edits[1].listed);
        CHECK(read_anvil_settings(toml).disabled_modules.empty() && read(file) == head);
        EffectiveChoices next = p.next();
        CHECK(next.own == 0 && (next.modules_on == std::vector<bool>{true, true}) && !next.profile->custom());
        CHECK((p.start().modules_on == std::vector<bool>{false, true}));  // this start does not change
        // Off against the profile: an own switch in the plugin's file, none in anvil.toml.
        c = p.edit(PlayerEdit::switch_module(1, false));
        CHECK(c.saved && c.list_edits.empty() && read(file) == head + "module-switch.big = false\n");
        next = p.next();
        CHECK(next.own == 1 && next.module_from[1] == ChoiceFrom::Own && (next.modules_on == std::vector<bool>{true, false}));
        CHECK(p.edit(PlayerEdit::switch_module(7, false)).result == ANVIL_ERROR_INVALID_ARGUMENT);
        // Taking it back.
        c = p.edit(PlayerEdit::reset_switch(1));
        CHECK(c.saved && read(file) == head && p.next().own == 0);

        // A file that cannot be written: the choices stay as they were, and a restart = false
        // value the edit names still holds for the session.
        SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_READONLY);
        c = p.set_text(s.find("interval_ms")->id, "30");
        CHECK(c.result == ANVIL_OK && !c.saved && !c.error.empty() && c.applied && int_of(p, s, "interval_ms") == 30);
        CHECK(p.saved(s.find("interval_ms")->id)->integer == 100 && p.next().own == 0);
        c = p.edit(PlayerEdit::switch_module(1, false));
        CHECK(c.result == ANVIL_OK && !c.saved && !c.error.empty() && (p.next().modules_on == std::vector<bool>{true, true}));
        SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_NORMAL);

        // Without a start plan and without mods (a caller that reads the files itself), Automatic is the default profile.
        PluginSettings alone;
        alone.init(s, dir / "data" / "other" / "settings.toml", "other", none, {});
        CHECK(alone.saved(s.find("budget_mb")->id)->integer == 1024 && alone.profile() && alone.profile()->resolved == "default");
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
