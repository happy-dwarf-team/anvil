// A player's choices as layers (ADR 0023): the player's file in format 2,
// every shape a released Anvil wrote read as that Anvil meant it, and the
// values and module switches in effect. Part of anvil_tests.
//
// The fixtures of format 1 are checked two ways: against what each must read
// as, and against the path 1.28 takes for the same files (the retired move
// into the lists, the lists, the profile's copy), which must give the same
// values and switches.
#include "core/player_state.hpp"
#include "core/profiles.hpp"
#include "core/retired_move.hpp"
#include "core/settings.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

using namespace anvil;

namespace {

bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

bool warns(const std::vector<std::string>& warnings, const std::string& part) {
    for (const std::string& w : warnings) {
        if (has(w, part)) return true;
    }
    return false;
}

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

[[modules]]
id = "calls"
name = "Game calls"
affects_gameplay = false
)toml";

// The settings both plugins declare: two values, and two settings an earlier
// version had (a mode that became the switch of `fast`, an opt-in of `calls`).
constexpr const char* kValues = R"toml(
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

[setting.ratio]
type = "float"
default = 0.5
label = "Ratio"

[retired.fast_mode]
module = "fast"
off = ["off"]
on = ["on", "verify"]

[retired.fast_switch]
module = "fast"
off = [false]
on = [true]

[retired.calls_ironman]
module = "calls"
ironman = [true]
)toml";

constexpr const char* kProfiles = R"toml(
[setting.profile]
type = "profile"
label = "Settings profile"

[profile.default]
label = "Default"

[profile.mt3]
label = "MEIOU and Taxes 3.0"
match = [{ workshop_id = "2630437525", version = ">=3.0, <3.1" }]
modules = { big = true, fast = false }
values = { budget_mb = 2048 }
)toml";

SettingsFile schema_of(const std::string& text) {
    const SettingsFileResult r = parse_settings_text(text);
    if (!r.file) throw std::runtime_error("settings error: " + r.error);
    return *r.file;
}

// A plugin without a selector, and one with profiles.
const SettingsFile& plain() {
    static const SettingsFile s = schema_of(kValues);
    return s;
}
const SettingsFile& chooser() {
    static const SettingsFile s = schema_of(std::string(kProfiles) + kValues);
    return s;
}
const Manifest& plugin() {
    static const Manifest m = manifest(plugin_toml("bellows", kModules));
    return m;
}

PlaysetMod mt3_mod() {
    PlaysetMod m;
    m.name = "MEIOU and Taxes v3.0";
    m.version = "v3.0";
    m.workshop_id = "2630437525";
    m.descriptor = "mod/ugc_2630437525.mod";
    return m;
}

AnvilSettings lists(std::vector<std::string> enabled, std::vector<std::string> disabled) {
    AnvilSettings l;
    for (std::string& id : enabled) l.enabled_modules.push_back("bellows." + id);
    for (std::string& id : disabled) l.disabled_modules.push_back("bellows." + id);
    return l;
}

bool same_value(const Setting& s, const SettingValue& a, const SettingValue& b) {
    if (s.type == SettingType::Float) return a.real == b.real;
    if (s.type == SettingType::String) return a.text == b.text;
    return a.integer == b.integer;
}

int64_t value(const SettingsFile& schema, const EffectiveChoices& e, const char* name) {
    return e.values[schema.find(name)->id].integer;
}
std::optional<int64_t> own_value(const SettingsFile& schema, const ChoiceLayer& layer, const char* name) {
    const auto& v = layer.values[schema.find(name)->id];
    return v ? std::optional<int64_t>(v->integer) : std::nullopt;
}

// Module indexes of kModules.
constexpr size_t kFast = 0;
constexpr size_t kBig = 1;
constexpr size_t kCalls = 2;

struct Case {
    const char* name;
    const SettingsFile* schema;
    std::optional<std::string> text;
    AnvilSettings anvil_toml;
    std::vector<MovedRetired> recorded;
};

struct Read {
    PlayerFile file;
    PlayerState state;
    EffectiveChoices effective;
};

Read read(const Case& c, const std::vector<PlaysetMod>& mods, bool earlier_start = true,
          const std::optional<std::string>& environment = std::nullopt) {
    Read r;
    r.file = parse_player_file(*c.schema, plugin(), c.text);
    PlayerInputs inputs;
    inputs.lists = &c.anvil_toml;
    inputs.recorded = &c.recorded;
    inputs.earlier_start = earlier_start;
    inputs.mods = &mods;
    r.state = read_player_state(*c.schema, plugin(), r.file, inputs);
    r.effective = effective_choices(*c.schema, plugin(), r.state, environment);
    return r;
}

// What 1.28 gives for the same files, by its own functions in the order its
// start runs them (plan_start, then PluginSettings::init).
struct Earlier {
    std::vector<SettingValue> values;
    std::vector<bool> modules;
    AnvilSettings anvil_toml;  // after the retired settings moved
};

Earlier earlier(const Case& c, const std::vector<PlaysetMod>& mods, const std::optional<std::string>& environment = std::nullopt) {
    Earlier out;
    out.anvil_toml = c.anvil_toml;
    (void)plan_retired_settings(plugin(), *c.schema, c.text, out.anvil_toml, true, c.recorded);
    for (const Module& m : plugin().modules) {
        out.modules.push_back(module_enabled(out.anvil_toml, module_key(plugin(), m), m.enabled_by_default));
    }
    const PlayerSettings player = parse_player_settings(*c.schema, c.text.value_or(""));
    for (const Setting& s : c.schema->settings) out.values.push_back(player.values[s.id].value_or(s.default_value));
    if (c.schema->selector() != nullptr) {
        const ProfileResolution r = resolve_profile(*c.schema, c.text, environment, mods);
        if (!r.custom()) {
            out.modules = profile_modules_on(*c.schema, plugin(), r.resolved);
            out.values = profile_values(*c.schema, r.resolved, r.resolved);
        }
    }
    return out;
}

// The values and switches in effect are those of 1.28, and so are the opt-ins a retired value grants.
bool as_before(const Case& c, const std::vector<PlaysetMod>& mods, const std::optional<std::string>& environment = std::nullopt) {
    const Read now = read(c, mods, true, environment);
    const Earlier before = earlier(c, mods, environment);
    bool ok = true;
    for (const Setting& s : c.schema->settings) {
        if (s.profile_selector) continue;
        if (!same_value(s, now.effective.values[s.id], before.values[s.id])) {
            std::printf("  %s: %s differs from 1.28\n", c.name, s.name.c_str());
            ok = false;
        }
    }
    for (size_t i = 0; i < plugin().modules.size(); ++i) {
        if (now.effective.modules_on[i] != before.modules[i]) {
            std::printf("  %s: module %s is %s, 1.28 has it %s\n", c.name, plugin().modules[i].id.c_str(),
                        now.effective.modules_on[i] ? "on" : "off", before.modules[i] ? "on" : "off");
            ok = false;
        }
    }
    const auto in = [](const std::vector<std::string>& list, const char* key) {
        return std::find(list.begin(), list.end(), key) != list.end();
    };
    bool grants = in(c.anvil_toml.allow_ironman, "bellows.calls");
    for (const RetiredGrant& g : now.state.grants) grants = grants || (g.module == "calls" && g.ironman);
    if (grants != in(before.anvil_toml.allow_ironman, "bellows.calls")) {
        std::printf("  %s: the ironman opt-in of calls differs from 1.28\n", c.name);
        ok = false;
    }
    return ok;
}

// Every shape of the player's file a released Anvil wrote (ADR 0023, point 12).
std::vector<Case> released_shapes() {
    std::vector<Case> cases;
    const auto add = [&](const char* name, const SettingsFile& schema, std::optional<std::string> text, AnvilSettings l = {},
                         std::vector<MovedRetired> recorded = {}) {
        cases.push_back({name, &schema, std::move(text), std::move(l), std::move(recorded)});
    };
    const std::string header_1_1 = "# The player's values of this plugin's settings that differ from the defaults (settings.toml in\n"
                                   "# the plugin folder). Anvil rewrites this file when a value changes; edit it while the game is closed.\n";
    // Without a selector (1.1 and later).
    add("plain: no file", plain(), std::nullopt);
    add("plain: no file, list entries", plain(), std::nullopt, lists({"big"}, {"fast"}));
    add("plain: values", plain(), header_1_1 + "budget_mb = 4096\nratio = 0.25\n");
    add("plain: values and list entries", plain(), header_1_1 + "interval_ms = 5\n", lists({"big"}, {"calls"}));
    add("plain: a byte order mark and a comment by hand", plain(), "\xEF\xBB\xBF# mine\nbudget_mb = 512 # low\n");
    // Retired values (1.23 and later), also in the block 1.27 writes them back in.
    add("plain: a retired value turns its module off", plain(), "fast_mode = \"off\"\nbudget_mb = 2048\n");
    add("plain: a retired value over a list entry", plain(), "fast_mode = \"on\"\n", lists({}, {"fast"}));
    add("plain: the 1.27 block of retired values", plain(),
        header_1_1 + "budget_mb = 2048\n\n# Retired settings: the next start moves them into anvil.toml.\nfast_mode = \"off\"\n"
                     "calls_ironman = true\n");
    add("plain: a retired value in an on list", plain(), "fast_mode = \"verify\"\n", lists({}, {"fast"}));
    add("plain: retired values of one module that disagree", plain(), "fast_switch = false\nfast_mode = \"on\"\n");
    add("plain: retired values that disagree, the other way round", plain(), "fast_mode = \"on\"\nfast_switch = false\n",
        lists({"fast"}, {}));
    add("plain: a retired value the record has as moved, switched since", plain(), "fast_mode = \"off\"\ncalls_ironman = true\n",
        lists({}, {}), {{"fast_mode", "\"off\""}, {"calls_ironman", "true"}});
    add("plain: a retired value whose text changed since the record", plain(), "fast_mode = \"off\"\n", lists({}, {}),
        {{"fast_mode", "\"verify\""}});
    // Names and values the plugin does not take, with the block main writes them back in.
    add("plain: names the plugin does not declare", plain(),
        "budget_mb = 2048\n\n# Not settings of this copy of the plugin; kept for the copy that wrote them.\nnewer = 3\n\n[table]\nx = 1\n");
    add("plain: a value that does not fit", plain(), "budget_mb = 9\ninterval_ms = \"fast\"\nratio = 2\n");
    // With a selector (1.28).
    add("chooser: no file", chooser(), std::nullopt);
    add("chooser: no file, list entries 1.28 kept for Custom", chooser(), std::nullopt, lists({"big"}, {"calls"}));
    add("chooser: a named profile", chooser(), "profile = \"mt3\"\n");
    add("chooser: Custom, the copy of 'default' and one change", chooser(), "profile = \"custom\"\ninterval_ms = 5\n");
    add("chooser: Custom, the copy of 'mt3' and one switch", chooser(), "profile = \"custom\"\nbudget_mb = 2048\n",
        lists({"big"}, {"fast", "calls"}));
    add("chooser: Custom with nothing changed", chooser(), "profile = \"custom\"\n");
    add("chooser: Automatic over a custom set that waits", chooser(), "budget_mb = 4096\n", lists({"big"}, {}));
    add("chooser: a named profile over a custom set that waits", chooser(), "profile = \"mt3\"\nbudget_mb = 512\ninterval_ms = 7\n",
        lists({}, {"calls"}));
    add("chooser: Custom and a retired value", chooser(), "profile = \"custom\"\nfast_mode = \"off\"\ncalls_ironman = true\n");
    add("chooser: Automatic and a retired value", chooser(), "fast_mode = \"off\"\n");
    add("chooser: a profile the plugin no longer declares", chooser(), "profile = \"gone\"\nbudget_mb = 4096\n");
    add("chooser: the selector is not a string", chooser(), "profile = 3\n");
    return cases;
}

}  // namespace

void player_state_tests() {
    const std::vector<PlaysetMod> no_mods;
    const std::vector<PlaysetMod> with_mt3 = {mt3_mod()};

    run("player state: every released shape gives the values and switches 1.28 gave (ADR 0023, point 12)", [&] {
        for (const Case& c : released_shapes()) {
            CHECK(as_before(c, no_mods));
            CHECK(as_before(c, with_mt3));
            // The selector's variable, for one start.
            if (c.schema->selector() != nullptr) {
                for (const char* variable : {"auto", "default", "mt3", "custom"}) {
                    for (const std::vector<PlaysetMod>* mods : {&no_mods, &with_mt3}) {
                        // `custom` with no custom set: 1.28 gave the plugin's defaults without a profile.
                        // Now it changes nothing (checked with the set-aside cases).
                        const Read saved = read(c, *mods);
                        if (std::string_view(variable) == "custom" && !saved.state.has_own() && !saved.state.set_aside) continue;
                        CHECK(as_before(c, *mods, std::string(variable)));
                    }
                }
            }
            // Reading is repeatable: the same files give the same state.
            const Read a = read(c, with_mt3);
            const Read b = read(c, with_mt3);
            CHECK(a.state.own == b.state.own && a.state.set_aside == b.state.set_aside && a.state.pins == b.state.pins &&
                  a.state.dropped_pins == b.state.dropped_pins && a.state.base == b.state.base);
        }
    });

    run("player state: without a selector the file's values are the player's own and the lists are pins", [&] {
        const Case c{"", &plain(), "interval_ms = 5\n", lists({"big"}, {"calls"}), {}};
        const Read r = read(c, no_mods);
        CHECK(r.file.read == PlayerFile::Read::Ok && r.file.format == 1 && r.state.usable && r.state.migrates);
        CHECK(!r.state.has_selector && r.state.base.empty() && !r.effective.profile);
        CHECK(own_value(plain(), r.state.own, "interval_ms") == 5 && r.state.own.count() == 1);
        CHECK(r.state.pins[kBig] == std::optional<bool>(true) && r.state.pins[kCalls] == std::optional<bool>(false) && !r.state.pins[kFast]);
        CHECK(r.state.dropped_pins.empty() && !r.state.set_aside);
        CHECK(r.effective.modules_on[kFast] && r.effective.modules_on[kBig] && !r.effective.modules_on[kCalls]);
        CHECK(r.effective.module_from[kBig] == ChoiceFrom::Pin && r.effective.module_from[kFast] == ChoiceFrom::Default);
        CHECK(r.effective.value_from[plain().find("interval_ms")->id] == ChoiceFrom::Own &&
              r.effective.value_from[plain().find("budget_mb")->id] == ChoiceFrom::Default);
        CHECK(r.state.own_count() == 3 && r.effective.own == 3 && r.effective.differs == 3);
        // No file and nothing in the lists: nothing to write.
        const Read none = read({"", &plain(), std::nullopt, {}, {}}, no_mods);
        CHECK(none.file.read == PlayerFile::Read::Missing && !none.state.migrates && none.state.own_count() == 0);
    });

    run("player state: a retired value is the switch of its module, read where it is (point 11)", [&] {
        // It wins over the entry anvil.toml has for the module, which leaves the lists.
        const Read on = read({"", &plain(), "fast_mode = \"on\"\n", lists({}, {"fast"}), {}}, no_mods);
        CHECK(on.state.own.modules[kFast] == std::optional<bool>(true) && !on.state.pins[kFast]);
        CHECK(on.state.dropped_pins == std::vector<std::string>{"fast"} && on.effective.modules_on[kFast]);
        CHECK(on.effective.module_from[kFast] == ChoiceFrom::Own && on.state.migrates);
        const Read off = read({"", &plain(), "fast_mode = \"off\"\n", {}, {}}, no_mods);
        CHECK(off.state.own.modules[kFast] == std::optional<bool>(false) && !off.effective.modules_on[kFast] &&
              off.state.dropped_pins.empty());
        // An opt-in waits as a grant; it is not a switch.
        const Read grant = read({"", &plain(), "calls_ironman = true\n", {}, {}}, no_mods);
        CHECK(grant.state.grants.size() == 1 && grant.state.grants[0].module == "calls" && grant.state.grants[0].ironman &&
              !grant.state.grants[0].multiplayer && grant.state.grants[0].name == "calls_ironman" &&
              grant.state.grants[0].value == "true");
        CHECK(!grant.state.own.modules[kCalls] && grant.effective.modules_on[kCalls]);
        // A value retired-moved.toml has as moved is not applied again: the player switched the module since.
        const Read recorded = read({"", &plain(), "fast_mode = \"off\"\ncalls_ironman = true\n", {}, {{"fast_mode", "\"off\""},
                                                                                                  {"calls_ironman", "true"}}},
                                   no_mods);
        CHECK(!recorded.state.own.modules[kFast] && recorded.effective.modules_on[kFast] && recorded.state.grants.empty());
        CHECK(recorded.state.migrates);  // the next write still drops the values
    });

    run("player state: 1.28's Custom becomes the places where it differs from Automatic (point 12)", [&] {
        // One change under Automatic: 1.28 wrote the copy of 'default' (nothing to write) and the change.
        const Case one{"", &chooser(), "profile = \"custom\"\ninterval_ms = 5\n", {}, {}};
        Read r = read(one, no_mods);
        CHECK(r.state.base == "auto" && r.state.own.count() == 1 && own_value(chooser(), r.state.own, "interval_ms") == 5);
        CHECK(r.effective.profile && r.effective.profile->selected == "custom" && r.effective.profile->resolved == "custom" &&
              r.effective.profile->automatic == "default" && r.effective.underneath == "default");
        CHECK(r.effective.own == 1 && r.effective.differs == 1 && !r.state.set_aside && r.state.migrates);
        // The same file once the player enables the mod: the copy was of 'default', so it differs from 'mt3' in
        // every place 'mt3' moves, each written out although the old set had the plugin's default there.
        r = read(one, with_mt3);
        CHECK(r.effective.underneath == "mt3" && r.effective.profile->automatic == "mt3");
        CHECK(own_value(chooser(), r.state.own, "budget_mb") == 1024 && own_value(chooser(), r.state.own, "interval_ms") == 5);
        CHECK(r.state.own.modules[kBig] == std::optional<bool>(false) && r.state.own.modules[kFast] == std::optional<bool>(true) &&
              !r.state.own.modules[kCalls]);
        CHECK(r.effective.own == 4 && r.effective.differs == 4);
        CHECK(value(chooser(), r.effective, "budget_mb") == 1024 && r.effective.modules_on[kFast] && !r.effective.modules_on[kBig]);
        // The copy of 'mt3' with one switch: the list entries leave anvil.toml, and one own switch is left.
        const Case copy{"", &chooser(), "profile = \"custom\"\nbudget_mb = 2048\n", lists({"big"}, {"fast", "calls"}), {}};
        r = read(copy, with_mt3);
        CHECK(r.state.own.count() == 1 && r.state.own.modules[kCalls] == std::optional<bool>(false));
        CHECK(r.state.dropped_pins.size() == 3 && r.state.pins == std::vector<std::optional<bool>>(3));
        CHECK(r.effective.own == 1 && r.effective.profile->selected == "custom");
        CHECK(r.effective.module_from[kBig] == ChoiceFrom::Profile && r.effective.module_from[kCalls] == ChoiceFrom::Own &&
              r.effective.value_from[chooser().find("budget_mb")->id] == ChoiceFrom::Profile);
        // Custom that changed nothing is the profile: the player's layer is empty, so it is not Custom.
        r = read({"", &chooser(), "profile = \"custom\"\n", {}, {}}, no_mods);
        CHECK(r.state.own.count() == 0 && r.effective.profile->selected == "auto" && r.effective.profile->resolved == "default");
    });

    run("player state: what 1.28 kept for Custom under a profile is set aside (point 12)", [&] {
        const Case waits{"", &chooser(), "budget_mb = 4096\n", lists({"big"}, {}), {}};
        Read r = read(waits, no_mods);
        CHECK(r.state.base == "auto" && r.state.own.count() == 0 && r.state.set_aside);
        CHECK(r.state.set_aside && own_value(chooser(), *r.state.set_aside, "budget_mb") == 4096 &&
              r.state.set_aside->modules[kBig] == std::optional<bool>(true) && r.state.set_aside->count() == 2);
        CHECK(r.state.dropped_pins == std::vector<std::string>{"big"} && !r.state.pins[kBig]);
        CHECK(r.effective.profile->selected == "auto" && r.effective.profile->resolved == "default" && r.effective.own == 0 &&
              r.effective.has_set_aside);
        CHECK(value(chooser(), r.effective, "budget_mb") == 1024 && !r.effective.modules_on[kBig]);
        // Under a named profile the same, over that profile.
        r = read({"", &chooser(), "profile = \"mt3\"\nbudget_mb = 512\n", lists({}, {"calls"}), {}}, no_mods);
        CHECK(r.state.base == "mt3" && r.effective.underneath == "mt3" && r.effective.profile->selected == "mt3" &&
              r.effective.profile->resolved == "mt3" && r.effective.profile->source == ProfileResolution::Source::File);
        // The set 1.28 kept was whole: 'fast' on and 'big' off in it, which 'mt3' has the other way round.
        CHECK(r.state.set_aside && r.state.set_aside->count() == 4 &&
              r.state.set_aside->modules[kFast] == std::optional<bool>(true) &&
              r.state.set_aside->modules[kBig] == std::optional<bool>(false) &&
              r.state.set_aside->modules[kCalls] == std::optional<bool>(false));
        CHECK(value(chooser(), r.effective, "budget_mb") == 2048 && r.effective.modules_on[kBig] && !r.effective.modules_on[kFast]);
        // The variable `custom` uses what is set aside for one start, as 1.28 used the custom set.
        r = read({"", &chooser(), "profile = \"mt3\"\nbudget_mb = 512\n", lists({}, {"calls"}), {}}, no_mods, true, std::string("custom"));
        CHECK(value(chooser(), r.effective, "budget_mb") == 512 && !r.effective.modules_on[kBig] && r.effective.modules_on[kFast] &&
              !r.effective.modules_on[kCalls]);
        CHECK(r.effective.profile->selected == "custom" && r.effective.profile->source == ProfileResolution::Source::Environment);
        // With nothing of the player's own and nothing set aside, the variable `custom` leaves the profile.
        r = read({"", &chooser(), std::nullopt, {}, {}}, with_mt3, true, std::string("custom"));
        CHECK(value(chooser(), r.effective, "budget_mb") == 2048 && r.effective.modules_on[kBig] &&
              r.effective.profile->selected == "auto" && r.effective.profile->resolved == "mt3");
    });

    run("player state: list entries without a file are pins, unless 1.28 could have left them (point 12)", [&] {
        const Case c{"", &chooser(), std::nullopt, lists({"big"}, {"calls"}), {}};
        // The last start was 1.28: the entries were a custom set that was not in use.
        Read r = read(c, no_mods, true);
        CHECK(r.state.set_aside && r.state.set_aside->count() == 2 && r.state.dropped_pins.size() == 2 && r.state.migrates);
        CHECK(!r.effective.modules_on[kBig] && r.effective.modules_on[kCalls] && r.effective.profile->selected == "auto");
        // Otherwise they are what the lists always were: switches, which make the plugin Custom.
        r = read(c, no_mods, false);
        CHECK(!r.state.set_aside && r.state.dropped_pins.empty() && !r.state.migrates);
        CHECK(r.state.pins[kBig] == std::optional<bool>(true) && r.state.pins[kCalls] == std::optional<bool>(false));
        CHECK(r.effective.modules_on[kBig] && !r.effective.modules_on[kCalls]);
        CHECK(r.effective.profile->selected == "custom" && r.effective.profile->resolved == "custom" && r.effective.own == 2 &&
              r.effective.underneath == "default");
    });

    run("player state: format 2 holds the player's own entries over the profile (points 1, 3 and 6)", [&] {
        const std::string text = "# Bellows: your own choices.\n"
                                 "anvil-format = 2\n"
                                 "interval_ms = 5\n"
                                 "budget_mb = 1024\n"
                                 "module-switch.calls = false\n"
                                 "set-aside.value.budget_mb = 512\n"
                                 "set-aside.module-switch.big = true\n"
                                 "dropped-pins = [\"fast\"]\n";
        const Case c{"", &chooser(), text, lists({"big"}, {"fast"}), {}};
        Read r = read(c, with_mt3, false);
        CHECK(r.file.format == 2 && r.file.read == PlayerFile::Read::Ok && r.file.warnings.empty() && !r.state.migrates);
        CHECK(r.state.base == "auto" && r.effective.underneath == "mt3");
        // The profile shows through wherever the layer is silent; an own value may equal the plugin's default.
        CHECK(value(chooser(), r.effective, "budget_mb") == 1024 && value(chooser(), r.effective, "interval_ms") == 5);
        CHECK(r.effective.value_from[chooser().find("budget_mb")->id] == ChoiceFrom::Own &&
              r.effective.value_from[chooser().find("ratio")->id] == ChoiceFrom::Default);
        // 'fast': its entry in anvil.toml is named in dropped-pins, so the profile decides. 'big': a pin.
        CHECK(!r.effective.modules_on[kFast] && r.effective.module_from[kFast] == ChoiceFrom::Profile);
        CHECK(r.effective.modules_on[kBig] && r.effective.module_from[kBig] == ChoiceFrom::Pin);
        CHECK(!r.effective.modules_on[kCalls] && r.effective.module_from[kCalls] == ChoiceFrom::Own);
        // Four entries: two values, an own switch, a pin. The pin equals the profile today and still counts as one.
        CHECK(r.effective.own == 4 && r.effective.differs == 3 && r.effective.has_set_aside);
        CHECK(r.effective.profile->selected == "custom" && r.effective.profile->resolved == "custom" &&
              r.effective.profile->automatic == "mt3" && r.effective.profile->mod_workshop_id == "2630437525");
        // Another mod set: the same entries over another profile.
        r = read(c, no_mods, false);
        CHECK(r.effective.underneath == "default" && r.effective.modules_on[kFast] && r.effective.differs == 3);
        // The selector's variable gives a profile alone, for one start.
        r = read(c, no_mods, false, std::string("mt3"));
        CHECK(r.effective.underneath == "mt3" && value(chooser(), r.effective, "budget_mb") == 2048 &&
              value(chooser(), r.effective, "interval_ms") == 100 && r.effective.modules_on[kBig] && r.effective.modules_on[kCalls]);
        CHECK(r.effective.profile->selected == "mt3" && r.effective.profile->resolved == "mt3" && r.effective.own == 0);
        r = read(c, no_mods, false, std::string("nothing"));
        CHECK(has(r.effective.profile->warning, "'nothing' is not a profile") && r.effective.profile->selected == "custom");
        // An empty layer over a named profile is that profile.
        r = read({"", &chooser(), "anvil-format = 2\nprofile = \"mt3\"\n", {}, {}}, no_mods, false);
        CHECK(r.state.base == "mt3" && r.effective.profile->selected == "mt3" && r.effective.profile->resolved == "mt3" &&
              r.effective.own == 0 && value(chooser(), r.effective, "budget_mb") == 2048);
        // "custom" is no longer a choice the file stores: read as Automatic.
        r = read({"", &chooser(), "anvil-format = 2\nprofile = \"custom\"\n", {}, {}}, no_mods, false);
        CHECK(r.state.base == "auto" && r.effective.profile->selected == "auto");
        // In format 2 the file's values apply under Automatic, where 1.28 held them back.
        r = read({"", &chooser(), "anvil-format = 2\nbudget_mb = 4096\n", lists({"big"}, {}), {}}, no_mods, true);
        CHECK(value(chooser(), r.effective, "budget_mb") == 4096 && r.effective.modules_on[kBig] && !r.state.set_aside &&
              r.effective.profile->selected == "custom");
    });

    run("player state: what the reader does not know is a warning, and the file says so (point 7)", [&] {
        const std::string text = "anvil-format = 2\n"
                                 "newer = 3\n"
                                 "budget_mb = 9\n"
                                 "module-switch.gone = false\n"
                                 "module-switch.fast = \"off\"\n"
                                 "set-aside.value.older = 1\n"
                                 "set-aside.later = 2\n"
                                 "dropped-pins = \"fast\"\n";
        const Read r = read({"", &plain(), text, {}, {}}, no_mods, false);
        CHECK(r.file.read == PlayerFile::Read::Ok && r.state.usable && r.state.own.count() == 0);
        CHECK(warns(r.file.warnings, "line 2: 'newer' is not a setting of this plugin; ignored and kept in the file"));
        CHECK(warns(r.file.warnings, "line 3: budget_mb") && warns(r.file.warnings, "'gone' is not a module of this plugin"));
        CHECK(warns(r.file.warnings, "module-switch.fast must be true or false") && warns(r.file.warnings, "'older' is not a setting"));
        CHECK(warns(r.file.warnings, "'set-aside.later' is not known") && warns(r.file.warnings, "dropped-pins must be a list"));
        CHECK(r.file.warnings.size() == 7 && r.state.warnings == r.file.warnings);
        // The reserved names of format 2 mean nothing in a file without the marker.
        const Read unmarked = read({"", &plain(), "module-switch.fast = false\n", {}, {}}, no_mods);
        CHECK(unmarked.effective.modules_on[kFast] && warns(unmarked.file.warnings, "'module-switch' is not a setting"));
    });

    run("player state: a file Anvil cannot use is left alone (points 7 and 12)", [&] {
        // Does not parse: nothing of the player's own applies, and nothing may rewrite it.
        Read r = read({"", &chooser(), "budget_mb = = 4\n", lists({"big"}, {}), {}}, with_mt3);
        CHECK(r.file.read == PlayerFile::Read::Invalid && !r.file.usable() && !r.state.usable && !r.state.migrates);
        CHECK(warns(r.file.warnings, "the file is ignored and every setting has its default"));
        CHECK(r.effective.profile->selected == "auto" && r.effective.profile->resolved == "mt3" && r.effective.modules_on[kBig] &&
              !r.effective.modules_on[kFast] && r.state.dropped_pins.empty());
        // A newer format: not read, with what to do.
        r = read({"", &plain(), "anvil-format = 3\nbudget_mb = 4096\n", lists({"big"}, {}), {}}, no_mods);
        CHECK(r.file.read == PlayerFile::Read::Newer && r.file.format == 3 && !r.state.usable);
        CHECK(warns(r.file.warnings, "format 3 is newer than this Anvil reads (2): update Anvil"));
        CHECK(value(plain(), r.effective, "budget_mb") == 1024 && r.effective.modules_on[kBig]);  // without a selector the lists hold
        // A marker that is not a format.
        r = read({"", &plain(), "anvil-format = \"two\"\n", {}, {}}, no_mods);
        CHECK(r.file.read == PlayerFile::Read::Invalid && warns(r.file.warnings, "anvil-format must be 1 or 2"));
        r = read({"", &plain(), "anvil-format = 1\nbudget_mb = 4096\n", {}, {}}, no_mods);
        CHECK(r.file.read == PlayerFile::Read::Ok && r.file.format == 1 && value(plain(), r.effective, "budget_mb") == 4096);
    });

    run("player state: the writer of format 1 does not rewrite a format 2 file", [&] {
        namespace fs = std::filesystem;
        const fs::path dir = fs::temp_directory_path() / ("anvil_player_state_tests_" + std::to_string(GetCurrentProcessId()));
        fs::remove_all(dir);
        fs::create_directories(dir);
        const fs::path file = dir / "settings.toml";
        const auto text_of = [&] {
            std::ifstream in(file, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        };
        const std::string layered = "anvil-format = 2\nbudget_mb = 4096\nmodule-switch.fast = false\n";
        std::ofstream(file, std::ios::binary) << layered;
        std::vector<SettingValue> values;
        for (const Setting& s : plain().settings) values.push_back(s.default_value);
        values[plain().find("budget_mb")->id].integer = 512;
        std::string error;
        CHECK(!write_player_settings(plain(), values, file, error));
        CHECK(has(error, "a format this Anvil reads and does not write") && text_of() == layered);
        // From disk the file reads as it does from text.
        const PlayerFile loaded = load_player_file(plain(), plugin(), file);
        CHECK(loaded.read == PlayerFile::Read::Ok && loaded.format == 2 && loaded.own.modules[kFast] == std::optional<bool>(false));
        CHECK(load_player_file(plain(), plugin(), dir / "none.toml").read == PlayerFile::Read::Missing);
        // A file marked format 1 is the old writer's as before.
        std::ofstream(file, std::ios::binary | std::ios::trunc) << "budget_mb = 4096\n";
        error.clear();
        CHECK(write_player_settings(plain(), values, file, error) && has(text_of(), "budget_mb = 512") && error.empty());
        fs::remove_all(dir);
    });
}
