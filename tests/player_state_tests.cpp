// A player's choices as layers (ADR 0023): the player's file in format 2,
// every shape a released Anvil wrote read as that Anvil meant it, and the
// values and module switches in effect. Part of anvil_tests.
//
// The fixtures of format 1 are checked two ways: against what each must read
// as, and against the path 1.28 takes for the same files (the retired move
// into the lists, the lists, the profile's copy), which must give the same
// values and switches. The retired move of 1.28 is kept for this in
// retired_move_1_28.hpp; the core no longer has it.
#include "core/last_start.hpp"
#include "core/player_save.hpp"
#include "core/player_state.hpp"
#include "core/profiles.hpp"
#include "core/retired_move.hpp"
#include "core/settings.hpp"
#include "retired_move_1_28.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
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

// `earlier_selector`: the last start was an Anvil before 1.29 and the plugin had its selector at it.
Read read(const Case& c, const std::vector<PlaysetMod>& mods, bool earlier_selector = true,
          const std::optional<std::string>& environment = std::nullopt) {
    Read r;
    r.file = parse_player_file(*c.schema, plugin(), c.text);
    PlayerInputs inputs;
    inputs.lists = &c.anvil_toml;
    inputs.recorded = &c.recorded;
    inputs.earlier_selector = earlier_selector;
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
    add("plain: retired values that disagree, off in the mode", plain(), "fast_switch = true\nfast_mode = \"off\"\n");
    add("plain: retired values that agree on on, over a list entry", plain(), "fast_mode = \"on\"\nfast_switch = true\n",
        lists({}, {"fast"}));
    add("plain: retired values in none of their lists", plain(), "fast_mode = \"quick\"\ncalls_ironman = false\n",
        lists({}, {"fast"}));
    add("plain: a retired value the record has as moved, switched since", plain(), "fast_mode = \"off\"\ncalls_ironman = true\n",
        lists({}, {}), {{"fast_mode", "\"off\""}, {"calls_ironman", "true"}});
    add("plain: a retired value whose text changed since the record", plain(), "fast_mode = \"off\"\n", lists({}, {}),
        {{"fast_mode", "\"verify\""}});
    add("plain: a recorded off value beside a new on value of its module", plain(), "fast_mode = \"off\"\nfast_switch = true\n",
        lists({}, {"fast"}), {{"fast_mode", "\"off\""}});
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

// The files of a plugin without a selector, read by the version of it that has
// one: the selector is new since the last start (the amendment of ADR 0023).
std::vector<Case> selector_is_new_shapes() {
    std::vector<Case> cases;
    for (const Case& c : released_shapes()) {
        if (c.schema == &plain()) cases.push_back({c.name, &chooser(), c.text, c.anvil_toml, c.recorded});
    }
    return cases;
}

// The second case of the rule the migration is held to: what the player's file
// and the lists said stays in effect, and where they were silent the profile
// underneath decides.
bool said_stays(const Case& c, const std::vector<PlaysetMod>& mods) {
    const Case without{c.name, &plain(), c.text, c.anvil_toml, c.recorded};
    const Earlier before = earlier(without, mods);
    const PlayerSettings said = parse_player_settings(plain(), c.text.value_or(""));
    const Read now = read(c, mods, false);
    const std::string underneath = now.effective.underneath;
    const std::vector<SettingValue> under = profile_values(chooser(), underneath, underneath);
    const std::vector<bool> under_modules = profile_modules_on(chooser(), plugin(), underneath);
    const auto in = [](const std::vector<std::string>& list, const std::string& key) {
        return std::find(list.begin(), list.end(), key) != list.end();
    };
    bool ok = !now.state.set_aside && now.state.base == "auto";
    if (!ok) std::printf("  %s: read as a custom set 1.28 kept\n", c.name);
    for (const Setting& s : plain().settings) {
        const Setting& with = *chooser().find(s.name);
        const SettingValue& expected = said.values[s.id] ? before.values[s.id] : under[with.id];
        if (!same_value(s, now.effective.values[with.id], expected)) {
            std::printf("  %s: %s is neither what the file said nor the profile's\n", c.name, s.name.c_str());
            ok = false;
        }
    }
    for (size_t i = 0; i < plugin().modules.size(); ++i) {
        const std::string key = module_key(plugin(), plugin().modules[i]);
        // The lists said it, or a retired value of the file did: one in an `on` list leaves no entry behind
        // for a module that is on by default, and is still the player's word against a profile that has it off.
        bool was_said = in(before.anvil_toml.enabled_modules, key) || in(before.anvil_toml.disabled_modules, key);
        for (const RetiredMove::Item& item : now.file.retired) {
            const bool moved_before = std::find(c.recorded.begin(), c.recorded.end(), MovedRetired{item.name, item.value}) != c.recorded.end();
            was_said = was_said || (item.module == plugin().modules[i].id && (item.turns_on || item.turns_off) && !moved_before);
        }
        if (now.effective.modules_on[i] != (was_said ? before.modules[i] : under_modules[i])) {
            std::printf("  %s: module %s is neither what the lists said nor the profile's\n", c.name, plugin().modules[i].id.c_str());
            ok = false;
        }
    }
    bool grants = in(c.anvil_toml.allow_ironman, "bellows.calls");
    for (const RetiredGrant& g : now.state.grants) grants = grants || (g.module == "calls" && g.ironman);
    if (grants != in(before.anvil_toml.allow_ironman, "bellows.calls")) {
        std::printf("  %s: the ironman opt-in of calls differs from 1.28\n", c.name);
        ok = false;
    }
    return ok;
}

}  // namespace

anvil_test::Sequence player_state_tests_sequence() {
    const std::vector<PlaysetMod> no_mods;
    const std::vector<PlaysetMod> with_mt3 = {mt3_mod()};

    co_yield "player state: every released shape gives the values and switches 1.28 gave (ADR 0023, point 12)";
    anvil_test::guarded([&] {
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
            CHECK((a.state.own == b.state.own && a.state.set_aside == b.state.set_aside && a.state.pins == b.state.pins &&
                  a.state.dropped_pins == b.state.dropped_pins && a.state.base == b.state.base));
        }
    });

    co_yield "player state: without a selector the file's values are the player's own and the lists are pins";
    anvil_test::guarded([&] {
        const Case c{"", &plain(), "interval_ms = 5\n", lists({"big"}, {"calls"}), {}};
        const Read r = read(c, no_mods);
        CHECK((r.file.read == PlayerFile::Read::Ok && r.file.format == 1 && r.state.usable && r.state.migrates));
        CHECK((!r.state.has_selector && r.state.base.empty() && !r.effective.profile));
        CHECK((own_value(plain(), r.state.own, "interval_ms") == 5 && r.state.own.count() == 1));
        CHECK((r.state.pins[kBig] == std::optional<bool>(true) && r.state.pins[kCalls] == std::optional<bool>(false) && !r.state.pins[kFast]));
        CHECK((r.state.dropped_pins.empty() && !r.state.set_aside));
        CHECK((r.effective.modules_on[kFast] && r.effective.modules_on[kBig] && !r.effective.modules_on[kCalls]));
        CHECK((r.effective.module_from[kBig] == ChoiceFrom::Pin && r.effective.module_from[kFast] == ChoiceFrom::Default));
        CHECK((r.effective.value_from[plain().find("interval_ms")->id] == ChoiceFrom::Own &&
              r.effective.value_from[plain().find("budget_mb")->id] == ChoiceFrom::Default));
        CHECK((r.state.own_count() == 3 && r.effective.own == 3 && r.effective.differs == 3));
        // No file and nothing in the lists: nothing to write.
        const Read none = read({"", &plain(), std::nullopt, {}, {}}, no_mods);
        CHECK((none.file.read == PlayerFile::Read::Missing && !none.state.migrates && none.state.own_count() == 0));
    });

    co_yield "player state: a retired value is the switch of its module, read where it is (point 11)";
    anvil_test::guarded([&] {
        // It wins over the entry anvil.toml has for the module, which leaves the lists.
        const Read on = read({"", &plain(), "fast_mode = \"on\"\n", lists({}, {"fast"}), {}}, no_mods);
        CHECK((on.state.own.modules[kFast] == std::optional<bool>(true) && !on.state.pins[kFast]));
        CHECK((on.state.dropped_pins == std::vector<std::string>{"fast"} && on.effective.modules_on[kFast]));
        CHECK((on.effective.module_from[kFast] == ChoiceFrom::Own && on.state.migrates));
        const Read off = read({"", &plain(), "fast_mode = \"off\"\n", {}, {}}, no_mods);
        CHECK((off.state.own.modules[kFast] == std::optional<bool>(false) && !off.effective.modules_on[kFast] &&
              off.state.dropped_pins.empty()));
        // An opt-in waits as a grant; it is not a switch.
        const Read grant = read({"", &plain(), "calls_ironman = true\n", {}, {}}, no_mods);
        CHECK((grant.state.grants.size() == 1 && grant.state.grants[0].module == "calls" && grant.state.grants[0].ironman &&
              !grant.state.grants[0].multiplayer && grant.state.grants[0].name == "calls_ironman" &&
              grant.state.grants[0].value == "true"));
        CHECK((!grant.state.own.modules[kCalls] && grant.effective.modules_on[kCalls]));
        // A value retired-moved.toml has as moved is not applied again: the player switched the module since.
        const Read recorded = read({"", &plain(), "fast_mode = \"off\"\ncalls_ironman = true\n", {}, {{"fast_mode", "\"off\""},
                                                                                                  {"calls_ironman", "true"}}},
                                   no_mods);
        CHECK((!recorded.state.own.modules[kFast] && recorded.effective.modules_on[kFast] && recorded.state.grants.empty()));
        CHECK(recorded.state.migrates);  // the next write still drops the values
    });

    co_yield "player state: 1.28's Custom becomes the places where it differs from Automatic (point 12)";
    anvil_test::guarded([&] {
        // One change under Automatic: 1.28 wrote the copy of 'default' (nothing to write) and the change.
        const Case one{"", &chooser(), "profile = \"custom\"\ninterval_ms = 5\n", {}, {}};
        Read r = read(one, no_mods);
        CHECK((r.state.base == "auto" && r.state.own.count() == 1 && own_value(chooser(), r.state.own, "interval_ms") == 5));
        CHECK((r.effective.profile && r.effective.profile->selected == "custom" && r.effective.profile->resolved == "custom" &&
              r.effective.profile->automatic == "default" && r.effective.underneath == "default"));
        CHECK((r.effective.own == 1 && r.effective.differs == 1 && !r.state.set_aside && r.state.migrates));
        // The same file once the player enables the mod: the copy was of 'default', so it differs from 'mt3' in
        // every place 'mt3' moves, each written out although the old set had the plugin's default there.
        r = read(one, with_mt3);
        CHECK((r.effective.underneath == "mt3" && r.effective.profile->automatic == "mt3"));
        CHECK((own_value(chooser(), r.state.own, "budget_mb") == 1024 && own_value(chooser(), r.state.own, "interval_ms") == 5));
        CHECK((r.state.own.modules[kBig] == std::optional<bool>(false) && r.state.own.modules[kFast] == std::optional<bool>(true) &&
              !r.state.own.modules[kCalls]));
        CHECK((r.effective.own == 4 && r.effective.differs == 4));
        CHECK((value(chooser(), r.effective, "budget_mb") == 1024 && r.effective.modules_on[kFast] && !r.effective.modules_on[kBig]));
        // The copy of 'mt3' with one switch: the list entries leave anvil.toml, and one own switch is left.
        const Case copy{"", &chooser(), "profile = \"custom\"\nbudget_mb = 2048\n", lists({"big"}, {"fast", "calls"}), {}};
        r = read(copy, with_mt3);
        CHECK((r.state.own.count() == 1 && r.state.own.modules[kCalls] == std::optional<bool>(false)));
        CHECK((r.state.dropped_pins.size() == 3 && r.state.pins == std::vector<std::optional<bool>>(3)));
        CHECK((r.effective.own == 1 && r.effective.profile->selected == "custom"));
        CHECK((r.effective.module_from[kBig] == ChoiceFrom::Profile && r.effective.module_from[kCalls] == ChoiceFrom::Own &&
              r.effective.value_from[chooser().find("budget_mb")->id] == ChoiceFrom::Profile));
        // Custom that changed nothing is the profile: the player's layer is empty, so it is not Custom.
        r = read({"", &chooser(), "profile = \"custom\"\n", {}, {}}, no_mods);
        CHECK((r.state.own.count() == 0 && r.effective.profile->selected == "auto" && r.effective.profile->resolved == "default"));
    });

    co_yield "player state: what 1.28 kept for Custom under a profile is set aside (point 12)";
    anvil_test::guarded([&] {
        const Case waits{"", &chooser(), "budget_mb = 4096\n", lists({"big"}, {}), {}};
        Read r = read(waits, no_mods);
        CHECK((r.state.base == "auto" && r.state.own.count() == 0 && r.state.set_aside));
        CHECK((r.state.set_aside && own_value(chooser(), *r.state.set_aside, "budget_mb") == 4096 &&
              r.state.set_aside->modules[kBig] == std::optional<bool>(true) && r.state.set_aside->count() == 2));
        CHECK((r.state.dropped_pins == std::vector<std::string>{"big"} && !r.state.pins[kBig]));
        CHECK((r.effective.profile->selected == "auto" && r.effective.profile->resolved == "default" && r.effective.own == 0 &&
              r.effective.has_set_aside));
        CHECK((value(chooser(), r.effective, "budget_mb") == 1024 && !r.effective.modules_on[kBig]));
        // Under a named profile the same, over that profile.
        r = read({"", &chooser(), "profile = \"mt3\"\nbudget_mb = 512\n", lists({}, {"calls"}), {}}, no_mods);
        CHECK((r.state.base == "mt3" && r.effective.underneath == "mt3" && r.effective.profile->selected == "mt3" &&
              r.effective.profile->resolved == "mt3" && r.effective.profile->source == ProfileResolution::Source::File));
        // The set 1.28 kept was whole: 'fast' on and 'big' off in it, which 'mt3' has the other way round.
        CHECK((r.state.set_aside && r.state.set_aside->count() == 4 &&
              r.state.set_aside->modules[kFast] == std::optional<bool>(true) &&
              r.state.set_aside->modules[kBig] == std::optional<bool>(false) &&
              r.state.set_aside->modules[kCalls] == std::optional<bool>(false)));
        CHECK((value(chooser(), r.effective, "budget_mb") == 2048 && r.effective.modules_on[kBig] && !r.effective.modules_on[kFast]));
        // The variable `custom` uses what is set aside for one start, as 1.28 used the custom set.
        r = read({"", &chooser(), "profile = \"mt3\"\nbudget_mb = 512\n", lists({}, {"calls"}), {}}, no_mods, true, std::string("custom"));
        CHECK((value(chooser(), r.effective, "budget_mb") == 512 && !r.effective.modules_on[kBig] && r.effective.modules_on[kFast] &&
              !r.effective.modules_on[kCalls]));
        CHECK((r.effective.profile->selected == "custom" && r.effective.profile->source == ProfileResolution::Source::Environment));
        // With nothing of the player's own and nothing set aside, the variable `custom` leaves the profile.
        r = read({"", &chooser(), std::nullopt, {}, {}}, with_mt3, true, std::string("custom"));
        CHECK((value(chooser(), r.effective, "budget_mb") == 2048 && r.effective.modules_on[kBig] &&
              r.effective.profile->selected == "auto" && r.effective.profile->resolved == "mt3"));
    });

    co_yield "player state: list entries without a file are pins, unless 1.28 could have left them (point 12)";
    anvil_test::guarded([&] {
        const Case c{"", &chooser(), std::nullopt, lists({"big"}, {"calls"}), {}};
        // The last start was 1.28: the entries were a custom set that was not in use.
        Read r = read(c, no_mods, true);
        CHECK((r.state.set_aside && r.state.set_aside->count() == 2 && r.state.dropped_pins.size() == 2 && r.state.migrates));
        CHECK((!r.effective.modules_on[kBig] && r.effective.modules_on[kCalls] && r.effective.profile->selected == "auto"));
        // Otherwise they are what the lists always were: switches, which make the plugin Custom.
        r = read(c, no_mods, false);
        CHECK((!r.state.set_aside && r.state.dropped_pins.empty() && !r.state.migrates));
        CHECK((r.state.pins[kBig] == std::optional<bool>(true) && r.state.pins[kCalls] == std::optional<bool>(false)));
        CHECK((r.effective.modules_on[kBig] && !r.effective.modules_on[kCalls]));
        CHECK((r.effective.profile->selected == "custom" && r.effective.profile->resolved == "custom" && r.effective.own == 2 &&
              r.effective.underneath == "default"));
    });

    co_yield "player state: a selector the plugin did not have at the last start leaves the player's choices in effect (#773)";
    anvil_test::guarded([&] {
        // The file and the list entries of a plugin without a selector, read by the version that has one.
        const Case c{"", &chooser(), "budget_mb = 4096\n", lists({"big"}, {"fast"}), {}};
        Read r = read(c, no_mods, false);
        CHECK((r.state.selector_is_new && r.state.migrates && r.state.base == "auto" && !r.state.set_aside && r.state.dropped_pins.empty()));
        CHECK((own_value(chooser(), r.state.own, "budget_mb") == 4096 && r.state.own.count() == 1));
        CHECK((r.state.pins[kBig] == std::optional<bool>(true) && r.state.pins[kFast] == std::optional<bool>(false) && !r.state.pins[kCalls]));
        CHECK((value(chooser(), r.effective, "budget_mb") == 4096 && r.effective.modules_on[kBig] && !r.effective.modules_on[kFast]));
        CHECK((r.effective.profile->selected == "custom" && r.effective.underneath == "default" && r.effective.own == 3 &&
              r.effective.differs == 3));
        // Had the plugin its selector at the last start of 1.28, the same file waited for Custom (point 12).
        r = read(c, no_mods, true);
        CHECK((!r.state.selector_is_new && r.state.set_aside && r.state.set_aside->count() == 3 && r.effective.own == 0));
        CHECK((value(chooser(), r.effective, "budget_mb") == 1024 && !r.effective.modules_on[kBig] && r.effective.modules_on[kFast]));
        // A file that names a profile was written under a selector, whatever the record of the last start has.
        r = read({"", &chooser(), "profile = \"mt3\"\nbudget_mb = 512\n", lists({}, {"calls"}), {}}, no_mods, false);
        CHECK((!r.state.selector_is_new && r.state.base == "mt3" && r.state.set_aside && r.effective.own == 0 &&
              r.state.dropped_pins == std::vector<std::string>{"calls"}));
        r = read({"", &chooser(), "profile = \"custom\"\ninterval_ms = 5\n", {}, {}}, no_mods, false);
        CHECK((!r.state.selector_is_new && r.state.own.count() == 1 && r.effective.profile->selected == "custom"));
        // A retired value is the switch it was, over the entry anvil.toml has for the module.
        r = read({"", &chooser(), "fast_mode = \"off\"\ncalls_ironman = true\n", lists({"fast"}, {}), {}}, no_mods, false);
        CHECK((r.state.own.modules[kFast] == std::optional<bool>(false) && !r.effective.modules_on[kFast] &&
              r.state.dropped_pins == std::vector<std::string>{"fast"} && r.state.grants.size() == 1 && !r.state.set_aside));
        // Every file of a plugin without a selector: what it said stays, and the profile decides the rest.
        for (const Case& shape : selector_is_new_shapes()) {
            CHECK(said_stays(shape, no_mods));
            CHECK(said_stays(shape, with_mt3));
        }
    });

    co_yield "player state: format 2 holds the player's own entries over the profile (points 1, 3 and 6)";
    anvil_test::guarded([&] {
        const std::string text = "# bellows: your own choices.\n"
                                 "anvil-format = 2\n"
                                 "interval_ms = 5\n"
                                 "budget_mb = 1024\n"
                                 "module-switch.calls = false\n"
                                 "set-aside.value.budget_mb = 512\n"
                                 "set-aside.module-switch.big = true\n"
                                 "dropped-pins = [\"fast\"]\n";
        const Case c{"", &chooser(), text, lists({"big"}, {"fast"}), {}};
        Read r = read(c, with_mt3, false);
        CHECK((r.file.format == 2 && r.file.read == PlayerFile::Read::Ok && r.file.warnings.empty() && !r.state.migrates));
        CHECK((r.state.base == "auto" && r.effective.underneath == "mt3"));
        // The profile shows through wherever the layer is silent; an own value may equal the plugin's default.
        CHECK((value(chooser(), r.effective, "budget_mb") == 1024 && value(chooser(), r.effective, "interval_ms") == 5));
        CHECK((r.effective.value_from[chooser().find("budget_mb")->id] == ChoiceFrom::Own &&
              r.effective.value_from[chooser().find("ratio")->id] == ChoiceFrom::Default));
        // 'fast': its entry in anvil.toml is named in dropped-pins, so the profile decides. 'big': a pin.
        CHECK((!r.effective.modules_on[kFast] && r.effective.module_from[kFast] == ChoiceFrom::Profile));
        CHECK((r.effective.modules_on[kBig] && r.effective.module_from[kBig] == ChoiceFrom::Pin));
        CHECK((!r.effective.modules_on[kCalls] && r.effective.module_from[kCalls] == ChoiceFrom::Own));
        // Four entries: two values, an own switch, a pin. The pin equals the profile today and still counts as one.
        CHECK((r.effective.own == 4 && r.effective.differs == 3 && r.effective.has_set_aside));
        CHECK((r.effective.profile->selected == "custom" && r.effective.profile->resolved == "custom" &&
              r.effective.profile->automatic == "mt3" && r.effective.profile->mod_workshop_id == "2630437525"));
        // Another mod set: the same entries over another profile.
        r = read(c, no_mods, false);
        CHECK((r.effective.underneath == "default" && r.effective.modules_on[kFast] && r.effective.differs == 3));
        // The selector's variable gives a profile alone, for one start.
        r = read(c, no_mods, false, std::string("mt3"));
        CHECK((r.effective.underneath == "mt3" && value(chooser(), r.effective, "budget_mb") == 2048 &&
              value(chooser(), r.effective, "interval_ms") == 100 && r.effective.modules_on[kBig] && r.effective.modules_on[kCalls]));
        CHECK((r.effective.profile->selected == "mt3" && r.effective.profile->resolved == "mt3" && r.effective.own == 0));
        r = read(c, no_mods, false, std::string("nothing"));
        CHECK((has(r.effective.profile->warning, "'nothing' is not a profile") && r.effective.profile->selected == "custom"));
        // An empty layer over a named profile is that profile.
        r = read({"", &chooser(), "anvil-format = 2\nprofile = \"mt3\"\n", {}, {}}, no_mods, false);
        CHECK((r.state.base == "mt3" && r.effective.profile->selected == "mt3" && r.effective.profile->resolved == "mt3" &&
              r.effective.own == 0 && value(chooser(), r.effective, "budget_mb") == 2048));
        // "custom" is no longer a choice the file stores: read as Automatic.
        r = read({"", &chooser(), "anvil-format = 2\nprofile = \"custom\"\n", {}, {}}, no_mods, false);
        CHECK((r.state.base == "auto" && r.effective.profile->selected == "auto"));
        // In format 2 the file's values apply under Automatic, where 1.28 held them back.
        r = read({"", &chooser(), "anvil-format = 2\nbudget_mb = 4096\n", lists({"big"}, {}), {}}, no_mods, true);
        CHECK((value(chooser(), r.effective, "budget_mb") == 4096 && r.effective.modules_on[kBig] && !r.state.set_aside &&
              r.effective.profile->selected == "custom"));
    });

    co_yield "player state: what the reader does not know is a warning, and the file says so (point 7)";
    anvil_test::guarded([&] {
        const std::string text = "anvil-format = 2\n"
                                 "newer = 3\n"
                                 "budget_mb = 9\n"
                                 "module-switch.gone = false\n"
                                 "module-switch.fast = \"off\"\n"
                                 "set-aside.value.older = 1\n"
                                 "set-aside.later = 2\n"
                                 "dropped-pins = \"fast\"\n";
        const Read r = read({"", &plain(), text, {}, {}}, no_mods, false);
        CHECK((r.file.read == PlayerFile::Read::Ok && r.state.usable && r.state.own.count() == 0));
        CHECK(warns(r.file.warnings, "line 2: 'newer' is not a setting of this plugin; ignored and kept in the file"));
        CHECK((warns(r.file.warnings, "line 3: budget_mb") && warns(r.file.warnings, "'gone' is not a module of this plugin")));
        CHECK((warns(r.file.warnings, "module-switch.fast must be true or false") && warns(r.file.warnings, "'older' is not a setting")));
        CHECK((warns(r.file.warnings, "'set-aside.later' is not known") && warns(r.file.warnings, "dropped-pins must be a list")));
        CHECK((r.file.warnings.size() == 7 && r.state.warnings == r.file.warnings));
        // Each is kept for the next writer (the save tests write them back).
        CHECK((r.state.own.kept_values.size() == 2 && r.state.own.kept_modules.size() == 2 && r.state.set_aside &&
              r.state.set_aside->kept_values.size() == 1));
        // The reserved names of format 2 mean nothing in a file without the marker.
        const Read unmarked = read({"", &plain(), "module-switch.fast = false\n", {}, {}}, no_mods);
        CHECK((unmarked.effective.modules_on[kFast] && warns(unmarked.file.warnings, "'module-switch' is read only in a file that says anvil-format = 2")));
    });

    co_yield "player state: a file Anvil cannot use is left alone (points 7 and 12)";
    anvil_test::guarded([&] {
        // Does not parse: nothing of the file applies, and nothing may rewrite
        // it. The pin of anvil.toml stays, so the player's layer is not empty:
        // Custom over Automatic's mt3 (#820).
        Read r = read({"", &chooser(), "budget_mb = = 4\n", lists({"big"}, {}), {}}, with_mt3);
        CHECK((r.file.read == PlayerFile::Read::Invalid && !r.file.usable() && !r.state.usable && !r.state.migrates));
        CHECK(warns(r.file.warnings, "the file is ignored and every setting has its default"));
        CHECK((r.effective.profile->selected == "custom" && r.effective.profile->resolved == "custom" && r.effective.modules_on[kBig] &&
              !r.effective.modules_on[kFast] && r.state.dropped_pins.empty() && r.effective.module_from[kBig] == ChoiceFrom::Pin));
        // A newer format: not read, with what to do.
        r = read({"", &plain(), "anvil-format = 3\nbudget_mb = 4096\n", lists({"big"}, {}), {}}, no_mods);
        CHECK((r.file.read == PlayerFile::Read::Newer && r.file.format == 3 && !r.state.usable));
        CHECK(warns(r.file.warnings, "format 3 is newer than this Anvil reads (2): update Anvil"));
        CHECK((value(plain(), r.effective, "budget_mb") == 1024 && r.effective.modules_on[kBig]));  // without a selector the lists hold
        // With a selector the pins hold too: they are above the file (points 1
        // and 7, #820). Automatic gives mt3 (big on, fast off) underneath.
        // Also where the last start was an Anvil before 1.29 with the plugin's
        // selector: the next start would read the entries as pins anyway, so
        // they hold from this one on, not one start later.
        for (const char* text : {"budget_mb = = 4\n", "anvil-format = 3\nbudget_mb = 4096\n"}) {
            for (const bool earlier_selector : {false, true}) {
                r = read({"", &chooser(), text, lists({"fast"}, {"big"}), {}}, with_mt3, earlier_selector);
                CHECK((!r.state.usable && r.state.pins[kFast] == std::optional<bool>(true) &&
                       r.state.pins[kBig] == std::optional<bool>(false) && r.state.dropped_pins.empty()));
                CHECK((r.effective.modules_on[kFast] && !r.effective.modules_on[kBig] &&
                       r.effective.profile->resolved == "custom" && value(chooser(), r.effective, "budget_mb") == 2048));
            }
        }
        // A file that exists and cannot be read (locked, no access): the same.
        PlayerFileText locked;
        locked.unreadable = true;
        const PlayerFile unread = player_file_of(chooser(), plugin(), locked);
        const AnvilSettings pinned = lists({"fast"}, {"big"});
        for (const bool earlier_selector : {false, true}) {
            PlayerInputs locked_inputs;
            locked_inputs.lists = &pinned;
            locked_inputs.mods = &with_mt3;
            locked_inputs.earlier_selector = earlier_selector;
            const PlayerState locked_state = read_player_state(chooser(), plugin(), unread, locked_inputs);
            CHECK((unread.read == PlayerFile::Read::Unreadable && !locked_state.usable &&
                   locked_state.pins[kFast] == std::optional<bool>(true) && locked_state.pins[kBig] == std::optional<bool>(false)));
            const EffectiveChoices in_effect = effective_choices(chooser(), plugin(), locked_state, std::nullopt);
            CHECK((in_effect.modules_on[kFast] && !in_effect.modules_on[kBig] && in_effect.profile->resolved == "custom" &&
                   value(chooser(), in_effect, "budget_mb") == 2048));
        }
        // A marker that is not a format.
        r = read({"", &plain(), "anvil-format = \"two\"\n", {}, {}}, no_mods);
        CHECK((r.file.read == PlayerFile::Read::Invalid && warns(r.file.warnings, "anvil-format must be 1 or 2")));
        r = read({"", &plain(), "anvil-format = 1\nbudget_mb = 4096\n", {}, {}}, no_mods);
        CHECK((r.file.read == PlayerFile::Read::Ok && r.file.format == 1 && value(plain(), r.effective, "budget_mb") == 4096));
    });

    co_yield "player state: a format 2 file reads from disk as it does from text";
    anvil_test::guarded([&] {
        namespace fs = std::filesystem;
        const fs::path dir = fs::temp_directory_path() / ("anvil_player_state_tests_" + std::to_string(GetCurrentProcessId()));
        fs::remove_all(dir);
        fs::create_directories(dir);
        const fs::path file = dir / "settings.toml";
        const std::string layered = "anvil-format = 2\nbudget_mb = 4096\nmodule-switch.fast = false\n";
        std::ofstream(file, std::ios::binary) << layered;
        const PlayerFile loaded = load_player_file(plain(), plugin(), file);
        CHECK((loaded.read == PlayerFile::Read::Ok && loaded.format == 2 && loaded.own.modules[kFast] == std::optional<bool>(false)));
        CHECK(load_player_file(plain(), plugin(), dir / "none.toml").read == PlayerFile::Read::Missing);
        fs::remove_all(dir);
    });
    co_return 0;
}

ANVIL_SEQUENCE(player_state_tests_steps, player_state_tests_sequence(),
    "player state: every released shape gives the values and switches 1.28 gave (ADR 0023, point 12)",
    "player state: without a selector the file's values are the player's own and the lists are pins",
    "player state: a retired value is the switch of its module, read where it is (point 11)",
    "player state: 1.28's Custom becomes the places where it differs from Automatic (point 12)",
    "player state: what 1.28 kept for Custom under a profile is set aside (point 12)",
    "player state: list entries without a file are pins, unless 1.28 could have left them (point 12)",
    "player state: a selector the plugin did not have at the last start leaves the player's choices in effect (#773)",
    "player state: format 2 holds the player's own entries over the profile (points 1, 3 and 6)",
    "player state: what the reader does not know is a warning, and the file says so (point 7)",
    "player state: a file Anvil cannot use is left alone (points 7 and 12)",
    "player state: a format 2 file reads from disk as it does from text");
TEST_CASE("player state: every released shape gives the values and switches 1.28 gave (ADR 0023, point 12)", "[player_state_tests]") { player_state_tests_steps.step("player state: every released shape gives the values and switches 1.28 gave (ADR 0023, point 12)"); }
TEST_CASE("player state: without a selector the file's values are the player's own and the lists are pins", "[player_state_tests]") { player_state_tests_steps.step("player state: without a selector the file's values are the player's own and the lists are pins"); }
TEST_CASE("player state: a retired value is the switch of its module, read where it is (point 11)", "[player_state_tests]") { player_state_tests_steps.step("player state: a retired value is the switch of its module, read where it is (point 11)"); }
TEST_CASE("player state: 1.28's Custom becomes the places where it differs from Automatic (point 12)", "[player_state_tests]") { player_state_tests_steps.step("player state: 1.28's Custom becomes the places where it differs from Automatic (point 12)"); }
TEST_CASE("player state: what 1.28 kept for Custom under a profile is set aside (point 12)", "[player_state_tests]") { player_state_tests_steps.step("player state: what 1.28 kept for Custom under a profile is set aside (point 12)"); }
TEST_CASE("player state: list entries without a file are pins, unless 1.28 could have left them (point 12)", "[player_state_tests]") { player_state_tests_steps.step("player state: list entries without a file are pins, unless 1.28 could have left them (point 12)"); }
TEST_CASE("player state: a selector the plugin did not have at the last start leaves the player's choices in effect (#773)", "[player_state_tests]") { player_state_tests_steps.step("player state: a selector the plugin did not have at the last start leaves the player's choices in effect (#773)"); }
TEST_CASE("player state: format 2 holds the player's own entries over the profile (points 1, 3 and 6)", "[player_state_tests]") { player_state_tests_steps.step("player state: format 2 holds the player's own entries over the profile (points 1, 3 and 6)"); }
TEST_CASE("player state: what the reader does not know is a warning, and the file says so (point 7)", "[player_state_tests]") { player_state_tests_steps.step("player state: what the reader does not know is a warning, and the file says so (point 7)"); }
TEST_CASE("player state: a file Anvil cannot use is left alone (points 7 and 12)", "[player_state_tests]") { player_state_tests_steps.step("player state: a file Anvil cannot use is left alone (points 7 and 12)"); }
TEST_CASE("player state: a format 2 file reads from disk as it does from text", "[player_state_tests]") { player_state_tests_steps.step("player state: a format 2 file reads from disk as it does from text"); }


// ---- writing: the file of format 2, the edits and the save (ADR 0023, points 6, 8, 9, 11 and 13) ----

namespace {

namespace fs = std::filesystem;

std::string file_text(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void write_text(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
}

// A game folder's anvil directory for one test.
struct Folder {
    fs::path anvil;
    explicit Folder(const char* name)
        : anvil(fs::temp_directory_path() / ("anvil_player_save_" + std::to_string(GetCurrentProcessId())) / name / "anvil") {
        fs::remove_all(anvil.parent_path());
        fs::create_directories(anvil);
    }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(anvil.parent_path(), ec);
    }
    fs::path player() const { return anvil / "data" / "bellows" / "settings.toml"; }
    fs::path toml() const { return anvil / "anvil.toml"; }
    PlayerSaveTarget target() const { return {player(), toml(), nullptr, nullptr, {}}; }
    // The state as a start reads it from the files.
    PlayerState state(const SettingsFile& schema, const std::vector<PlaysetMod>& mods, bool earlier_selector = false) const {
        const AnvilSettings lists = read_anvil_settings(toml());
        PlayerInputs inputs;
        inputs.lists = &lists;
        inputs.earlier_selector = earlier_selector;
        inputs.mods = &mods;
        return read_player_state(schema, plugin(), load_player_file(schema, plugin(), player()), inputs);
    }
    std::vector<fs::path> backups() const {
        std::vector<fs::path> out;
        std::error_code ec;
        for (fs::directory_iterator it(anvil / "data" / "anvil" / "backup", ec), end; !ec && it != end; it.increment(ec)) out.push_back(it->path());
        std::sort(out.begin(), out.end());
        return out;
    }
};

// anvil.toml as a start applies it once `state` is written out: without the
// entries that leave it, with the opt-ins retired values grant.
AnvilSettings lists_after(const AnvilSettings& before, const PlayerState& state) {
    AnvilSettings out = before;
    for (const std::string& id : state.dropped_pins) {
        std::erase(out.enabled_modules, "bellows." + id);
        std::erase(out.disabled_modules, "bellows." + id);
    }
    for (const RetiredGrant& g : state.grants) {
        if (g.ironman) out.allow_ironman.push_back("bellows." + g.module);
    }
    return out;
}

bool same_effect(const SettingsFile& schema, const EffectiveChoices& a, const EffectiveChoices& b) {
    for (const Setting& s : schema.settings) {
        if (!same_value(s, a.values[s.id], b.values[s.id])) return false;
    }
    const bool profiles = a.profile.has_value() == b.profile.has_value() &&
                          (!a.profile || (a.profile->selected == b.profile->selected && a.profile->resolved == b.profile->resolved));
    return profiles && a.modules_on == b.modules_on && a.own == b.own && a.differs == b.differs && a.underneath == b.underneath;
}

PlayerState edited(const SettingsFile& schema, PlayerState state, const PlayerEdit& edit) {
    std::string error;
    if (!apply_player_edit(schema, plugin(), state, edit, error)) throw std::runtime_error("edit refused: " + error);
    return state;
}

SettingValue integer(int64_t value) {
    SettingValue v;
    v.integer = value;
    return v;
}

}  // namespace

anvil_test::Sequence player_save_tests_sequence() {
    const std::vector<PlaysetMod> no_mods;
    const std::vector<PlaysetMod> with_mt3 = {mt3_mod()};

    co_yield "player save: every released shape is in effect as before once it is written as format 2 (point 12)";
    anvil_test::guarded([&] {
        // Each shape as 1.28 left it, then the files of a plugin whose selector is new (the amendment).
        std::vector<std::pair<Case, bool>> shapes;
        for (const Case& c : released_shapes()) shapes.push_back({c, true});
        for (const Case& c : selector_is_new_shapes()) shapes.push_back({c, false});
        for (const auto& [c, earlier_selector] : shapes) {
            for (const std::vector<PlaysetMod>* mods : {&no_mods, &with_mt3}) {
                const Read before = read(c, *mods, earlier_selector);
                // The first write names what leaves anvil.toml; until that write of anvil.toml the entries do not count.
                const std::string committed = player_file_text(*c.schema, plugin(), before.state);
                const Case half{c.name, c.schema, committed.empty() ? std::optional<std::string>() : committed, c.anvil_toml, {}};
                const Read between = read(half, *mods, false);
                CHECK(same_effect(*c.schema, before.effective, between.effective));
                CHECK((between.state.own == before.state.own && between.state.set_aside == before.state.set_aside &&
                      between.state.base == before.state.base && between.state.dropped_pins == before.state.dropped_pins));
                // Then anvil.toml loses them and gets the opt-ins, and the file stops naming them.
                PlayerState settled_state = before.state;
                settled_state.dropped_pins.clear();
                settled_state.on_disk = !committed.empty();
                const std::string settled = player_file_text(*c.schema, plugin(), settled_state);
                const Case done{c.name, c.schema, settled.empty() ? std::optional<std::string>() : settled,
                                lists_after(c.anvil_toml, before.state), {}};
                const Read after = read(done, *mods, false);
                CHECK(same_effect(*c.schema, before.effective, after.effective));
                CHECK((after.state.own == before.state.own && after.state.set_aside == before.state.set_aside &&
                      after.state.base == before.state.base && after.state.pins == before.state.pins));
                CHECK((!after.state.needs_write() && after.state.grants.empty() && after.file.retired.empty()));
                // Written once: the file of what was read back is the same file.
                CHECK(player_file_text(*c.schema, plugin(), after.state) == settled);
                if (!settled.empty()) CHECK((has(settled, "anvil-format = 2\n") && after.file.format == 2));
                // No file where there was none and nothing to hold.
                if (!c.text && !before.state.needs_write()) CHECK(committed.empty());
            }
        }
    });

    co_yield "player save: the file of format 2, line by line (point 6)";
    anvil_test::guarded([&] {
        PlayerState s = read({"", &chooser(), std::nullopt, {}, {}}, no_mods, false).state;
        s.base = "mt3";
        s.own.values[chooser().find("interval_ms")->id] = integer(5);
        s.own.values[chooser().find("budget_mb")->id] = integer(1024);  // the plugin's default, over the profile's 2048
        s.own.modules[kFast] = true;
        s.set_aside = s.own;
        s.set_aside->values[chooser().find("interval_ms")->id].reset();
        s.set_aside->modules[kBig] = false;
        s.dropped_pins = {"fast", "calls"};
        const std::string text = player_file_text(chooser(), plugin(), s);
        CHECK(text == "# bellows: your own choices. Anvil Manager and the overlay write this file.\n"
                      "anvil-format = 2\n"
                      "profile = \"mt3\"\n"
                      "budget_mb = 1024\n"
                      "interval_ms = 5\n"
                      "module-switch.fast = true\n"
                      "set-aside.value.budget_mb = 1024\n"
                      "set-aside.module-switch.fast = true\n"
                      "set-aside.module-switch.big = false\n"
                      "dropped-pins = [\"fast\", \"calls\"]\n");
        const Read back = read({"", &chooser(), text, {}, {}}, no_mods, false);
        CHECK((back.file.warnings.empty() && back.state.base == "mt3" && back.state.own == s.own && back.state.set_aside == s.set_aside &&
              back.state.dropped_pins == s.dropped_pins && !back.state.migrates));
        // Automatic has no line; a file that exists keeps its marker when nothing else is left.
        PlayerState bare = read({"", &chooser(), "profile = \"custom\"\n", {}, {}}, no_mods).state;
        CHECK((bare.on_disk && player_file_text(chooser(), plugin(), bare) ==
                                  "# bellows: your own choices. Anvil Manager and the overlay write this file.\nanvil-format = 2\n"));
        bare.on_disk = false;
        CHECK(player_file_text(chooser(), plugin(), bare).empty());
        // Control characters in the plugin's name, DEL (U+007F) among them,
        // become spaces in the header comment, so the file parses back (#820).
        Manifest named = plugin();
        named.name = std::string("Bel\x7Flows\x01\tx");
        const std::string headed = player_file_text(chooser(), named, s);
        CHECK(headed.starts_with("# Bel lows  x: your own choices."));
        const PlayerFile again = parse_player_file(chooser(), named, headed);
        CHECK((again.read == PlayerFile::Read::Ok && again.warnings.empty() && again.selector == "mt3"));
    });

    co_yield "player save: what this copy of the plugin cannot use is written back (point 7)";
    anvil_test::guarded([&] {
        const std::string text = "anvil-format = 2\n"
                                 "newer = [ 1, 2 ]\n"
                                 "budget_mb = 9\n"
                                 "\"odd name\" = \"x\"\n"
                                 "module-switch.gone = false\n"
                                 "module-switch.fast = \"off\"\n"
                                 "set-aside.value.older = { a = 1 }\n"
                                 "set-aside.module-switch.gone = true\n"
                                 "\n[table]\nx = 1\n";
        const Read r = read({"", &plain(), text, {}, {}}, no_mods, false);
        CHECK((r.state.own.count() == 0 && r.state.own.kept_values.size() == 4 && r.state.own.kept_modules.size() == 2));
        CHECK((r.state.set_aside && r.state.set_aside->empty() && r.state.set_aside->kept_values.size() == 1 &&
              r.state.set_aside->kept_modules.size() == 1));
        const std::string written = player_file_text(plain(), plugin(), r.state);
        const Read back = read({"", &plain(), written, {}, {}}, no_mods, false);
        CHECK((back.file.read == PlayerFile::Read::Ok && back.state.own == r.state.own && back.state.set_aside == r.state.set_aside));
        CHECK((has(written, "newer = [ 1, 2 ]\n") && has(written, "budget_mb = 9\n") && has(written, "\"odd name\" = \"x\"\n") &&
              has(written, "table = { x = 1 }\n") && has(written, "module-switch.gone = false\n") &&
              has(written, "module-switch.fast = \"off\"\n") && has(written, "set-aside.value.older = { a = 1 }\n") &&
              has(written, "set-aside.module-switch.gone = true\n")));
        CHECK(player_file_text(plain(), plugin(), back.state) == written);
        // A value the player sets replaces the one that did not fit; so does a switch.
        PlayerState s = edited(plain(), r.state, PlayerEdit::set_value(plain().find("budget_mb")->id, integer(4096)));
        s = edited(plain(), s, PlayerEdit::switch_module(kFast, false));
        const std::string replaced = player_file_text(plain(), plugin(), s);
        CHECK((has(replaced, "budget_mb = 4096\n") && !has(replaced, "budget_mb = 9") && has(replaced, "module-switch.fast = false\n") &&
              !has(replaced, "\"off\"") && has(replaced, "newer = [ 1, 2 ]\n")));
        CHECK(read({"", &plain(), replaced, {}, {}}, no_mods, false).file.read == PlayerFile::Read::Ok);
        // A reserved name with something else in it is not carried on, and the warning says so.
        const Read damaged = read({"", &plain(), "anvil-format = 2\nmodule-switch = 3\nset-aside.later = 2\ndropped-pins = \"fast\"\n", {}, {}},
                                  no_mods, false);
        CHECK((damaged.file.warnings.size() == 3 && warns(damaged.file.warnings, "the next change of these choices removes it") &&
              !warns(damaged.file.warnings, "kept in the file")));
        CHECK(player_file_text(plain(), plugin(), damaged.state) ==
              "# bellows: your own choices. Anvil Manager and the overlay write this file.\nanvil-format = 2\n");
        // A profile the plugin no longer declares stays in the file until the player chooses one.
        const Read gone = read({"", &chooser(), "anvil-format = 2\nprofile = \"gone\"\n", {}, {}}, no_mods, false);
        CHECK((gone.state.base == "auto" && has(player_file_text(chooser(), plugin(), gone.state), "profile = \"gone\"\n")));
        const std::string chosen = player_file_text(chooser(), plugin(), edited(chooser(), gone.state, PlayerEdit::choose_profile("mt3")));
        CHECK((has(chosen, "profile = \"mt3\"\n") && !has(chosen, "gone")));
    });

    co_yield "player save: an edit writes one entry, and none for what is underneath (point 9)";
    anvil_test::guarded([&] {
        const uint32_t budget = chooser().find("budget_mb")->id;
        const uint32_t interval = chooser().find("interval_ms")->id;
        const Case none{"", &chooser(), std::nullopt, {}, {}};
        // Under Automatic with the mod: the profile mt3 gives budget_mb = 2048, big on, fast off.
        PlayerState s = read(none, with_mt3, false).state;
        s = edited(chooser(), s, PlayerEdit::set_value(interval, integer(5)));
        CHECK((s.own.count() == 1 && own_value(chooser(), s.own, "interval_ms") == 5 && s.base == "auto"));
        EffectiveChoices e = effective_choices(chooser(), plugin(), s);
        CHECK((e.profile->selected == "custom" && e.underneath == "mt3" && e.own == 1 && value(chooser(), e, "budget_mb") == 2048));
        // The profile's own value writes nothing; the plugin's default over the profile is an entry.
        s = edited(chooser(), s, PlayerEdit::set_value(budget, integer(2048)));
        CHECK(s.own.count() == 1);
        s = edited(chooser(), s, PlayerEdit::set_value(budget, integer(1024)));
        CHECK((s.own.count() == 2 && own_value(chooser(), s.own, "budget_mb") == 1024));
        // Without the mod the same entries hold, over the other profile: nothing was copied.
        PlayerState elsewhere = s;
        elsewhere.automatic = read(none, no_mods, false).state.automatic;
        e = effective_choices(chooser(), plugin(), elsewhere);
        CHECK((e.underneath == "default" && e.own == 2 && e.differs == 1 && value(chooser(), e, "budget_mb") == 1024 && !e.modules_on[kBig]));
        // Back to what is underneath, entry by entry: the last one to go leaves the profile.
        s = edited(chooser(), s, PlayerEdit::reset_value(budget));
        s = edited(chooser(), s, PlayerEdit::set_value(interval, integer(100)));
        CHECK((s.own.empty() && effective_choices(chooser(), plugin(), s).profile->selected == "auto"));
        // A module: an own switch where it differs from the profile, none where it does not.
        s = edited(chooser(), s, PlayerEdit::switch_module(kBig, false));
        CHECK((s.own.modules[kBig] == std::optional<bool>(false) && s.dropped_pins.empty()));
        s = edited(chooser(), s, PlayerEdit::switch_module(kBig, true));
        CHECK(s.own.empty());
        s = edited(chooser(), s, PlayerEdit::switch_module(kFast, true));
        s = edited(chooser(), s, PlayerEdit::reset_switch(kFast));
        CHECK((s.own.empty() && s.dropped_pins.empty()));
        // The selector as a setting: its options are the choices of a profile.
        const Setting& selector = *chooser().selector();
        s = edited(chooser(), s, PlayerEdit::set_value(selector.id, integer(*selector_index(selector, "mt3"))));
        CHECK(s.base == "mt3");
        s = edited(chooser(), s, PlayerEdit::reset_value(selector.id));
        CHECK(s.base == "auto");
        // What cannot be done changes nothing.
        const PlayerState kept = s;
        std::string error;
        CHECK((!apply_player_edit(chooser(), plugin(), s, PlayerEdit::set_value(budget, integer(9)), error) && has(error, "budget_mb")));
        CHECK((!apply_player_edit(chooser(), plugin(), s, PlayerEdit::set_value(99, integer(1)), error) && has(error, "not declared")));
        CHECK((!apply_player_edit(chooser(), plugin(), s, PlayerEdit::switch_module(7, true), error) && has(error, "module 7")));
        CHECK((!apply_player_edit(chooser(), plugin(), s, PlayerEdit::choose_profile("gone"), error) && has(error, "'gone' is not a settings profile")));
        CHECK((s.own == kept.own && s.base == kept.base && s.set_aside == kept.set_aside));
        PlayerState no_selector = read({"", &plain(), std::nullopt, {}, {}}, no_mods, false).state;
        CHECK((!apply_player_edit(plain(), plugin(), no_selector, PlayerEdit::choose_profile("auto"), error) && has(error, "no settings profiles")));
        PlayerState unread = read({"", &plain(), "budget_mb = = 4\n", {}, {}}, no_mods).state;
        CHECK((!apply_player_edit(plain(), plugin(), unread, PlayerEdit::set_value(budget, integer(512)), error) && has(error, "was not read") &&
               !has(error, "update Anvil")));
        // A newer Anvil's file: what to do (#820).
        PlayerState newer = read({"", &plain(), "anvil-format = 3\nbudget_mb = 4096\n", {}, {}}, no_mods).state;
        CHECK((newer.newer && !apply_player_edit(plain(), plugin(), newer, PlayerEdit::set_value(budget, integer(512)), error) &&
               has(error, "is from a newer Anvil") && has(error, "update Anvil")));
    });

    co_yield "player save: a pin goes when its module is switched, and a profile takes the layer aside (points 8 and 9)";
    anvil_test::guarded([&] {
        // Without a selector: calls is pinned off, big pinned on.
        PlayerState s = read({"", &plain(), "anvil-format = 2\ninterval_ms = 5\n", lists({"big"}, {"calls"}), {}}, no_mods, false).state;
        CHECK((s.pins[kBig] == std::optional<bool>(true) && s.pins[kCalls] == std::optional<bool>(false) && s.own_count() == 3));
        // On again is the default: no own switch, and the entry is to leave anvil.toml.
        s = edited(plain(), s, PlayerEdit::switch_module(kCalls, true));
        CHECK((!s.pins[kCalls] && !s.own.modules[kCalls] && s.dropped_pins == std::vector<std::string>{"calls"} && s.needs_write()));
        // Off for big differs from nothing underneath but its default: off is the default, so the pin alone goes.
        s = edited(plain(), s, PlayerEdit::switch_module(kBig, false));
        CHECK((!s.pins[kBig] && !s.own.modules[kBig] && s.dropped_pins.size() == 2 && s.own_count() == 1));
        // With a selector: a pin and two own entries move aside under the profile, as they applied.
        s = read({"", &chooser(), "anvil-format = 2\ninterval_ms = 5\nmodule-switch.fast = false\nmodule-switch.calls = true\n",
                  lists({}, {"calls"}), {}},
                 no_mods, false)
                .state;
        CHECK((effective_choices(chooser(), plugin(), s).profile->selected == "custom" && s.own_count() == 3));
        PlayerState on_profile = edited(chooser(), s, PlayerEdit::choose_profile("mt3"));
        CHECK((on_profile.base == "mt3" && on_profile.own.empty() && !on_profile.has_own() && on_profile.dropped_pins == std::vector<std::string>{"calls"}));
        CHECK((on_profile.set_aside && on_profile.set_aside->count() == 3 && on_profile.set_aside->modules[kCalls] == std::optional<bool>(false) &&
              on_profile.set_aside->modules[kFast] == std::optional<bool>(false) && own_value(chooser(), *on_profile.set_aside, "interval_ms") == 5));
        EffectiveChoices e = effective_choices(chooser(), plugin(), on_profile);
        CHECK((e.profile->selected == "mt3" && e.profile->resolved == "mt3" && e.has_set_aside && e.modules_on[kCalls] && e.own == 0));
        // Another profile over an empty layer keeps what waits; Custom brings it back over whatever is underneath then.
        PlayerState automatic = edited(chooser(), on_profile, PlayerEdit::choose_profile("auto"));
        CHECK((automatic.base == "auto" && automatic.set_aside == on_profile.set_aside));
        PlayerState custom = edited(chooser(), automatic, PlayerEdit::choose_profile("custom"));
        CHECK((!custom.set_aside && custom.own.count() == 3 && custom.own.modules[kCalls] == std::optional<bool>(false) && custom.base == "auto"));
        e = effective_choices(chooser(), plugin(), custom);
        CHECK((e.profile->selected == "custom" && !e.modules_on[kCalls] && !e.modules_on[kFast] && value(chooser(), e, "interval_ms") == 5));
        // Custom over an own layer, or with nothing set aside, changes nothing.
        CHECK(edited(chooser(), custom, PlayerEdit::choose_profile("custom")).own == custom.own);
        const PlayerState fresh = read({"", &chooser(), std::nullopt, {}, {}}, no_mods, false).state;
        CHECK(edited(chooser(), fresh, PlayerEdit::choose_profile("custom")).own.empty());
        // A new layer set aside replaces the one that waited.
        PlayerState again = edited(chooser(), on_profile, PlayerEdit::set_value(chooser().find("ratio")->id, [] {
                                       SettingValue v;
                                       v.real = 0.25;
                                       return v;
                                   }()));
        again = edited(chooser(), again, PlayerEdit::choose_profile("auto"));
        CHECK((again.set_aside && again.set_aside->count() == 1 && again.set_aside->values[chooser().find("ratio")->id]));
    });

    co_yield "player save: resetting a module's settings and a whole plugin (point 9)";
    anvil_test::guarded([&] {
        const SettingsFile owned = schema_of(std::string(kProfiles) + kValues +
                                             "\n[setting.depth]\ntype = \"int\"\ndefault = 3\nmodule = \"fast\"\nlabel = \"Depth\"\n"
                                             "\n[setting.width]\ntype = \"int\"\ndefault = 4\nmodule = \"fast\"\nlabel = \"Width\"\n");
        const std::string text = "anvil-format = 2\nprofile = \"mt3\"\nbudget_mb = 4096\ndepth = 9\nwidth = 8\nnewer = 1\n"
                                 "module-switch.calls = false\nset-aside.value.interval_ms = 7\ncalls_ironman = true\n";
        PlayerState s = read({"", &owned, text, lists({"big"}, {}), {}}, no_mods, false).state;
        CHECK((s.own_count() == 5 && s.grants.size() == 1 && s.pins[kBig] == std::optional<bool>(true)));
        PlayerState module = edited(owned, s, PlayerEdit::reset_module(kFast));
        CHECK((module.own.count() == 2 && own_value(owned, module.own, "budget_mb") == 4096 && !module.own.values[owned.find("depth")->id]));
        PlayerState all = edited(owned, s, PlayerEdit::reset_plugin());
        CHECK((all.base == "auto" && all.own.empty() && !all.set_aside && all.grants.empty() && !all.has_own() &&
              all.dropped_pins == std::vector<std::string>{"big"}));
        // The name another copy of the plugin wrote is not this copy's to remove.
        CHECK((all.own.kept_values.size() == 1 && all.own.kept_values[0] == KeptEntry("newer", "1")));
        // An opt-in taken back while a retired value still grants it: the value leaves the state, and so the file.
        PlayerState revoked = s;
        CHECK((!drop_grants(revoked, "calls", false) && revoked.grants.size() == 1));
        CHECK((drop_grants(revoked, "calls", true) && revoked.grants.empty()));
        CHECK(!has(player_file_text(owned, plugin(), revoked), "calls_ironman"));
    });

    co_yield "player save: a 1.28 Custom is migrated on disk, with a backup, once (point 13)";
    anvil_test::guarded([&] {
        const Folder f("custom");
        const std::string player_before = "# The player's values of this plugin's settings that differ from the defaults (settings.toml in\n"
                                          "# the plugin folder). Anvil rewrites this file when a value changes; edit it while the game is closed.\n"
                                          "profile = \"custom\"\nbudget_mb = 2048\ninterval_ms = 5\n";
        const std::string toml_before = "# mine\nenabled = true\ndisabled_plugins = [\"other\"]\n"
                                        "enabled_modules = [\"bellows.big\", \"other.x\"]  # kept\n"
                                        "disabled_modules = [\"bellows.fast\", \"bellows.calls\"]\n";
        write_text(f.player(), player_before);
        write_text(f.toml(), toml_before);
        // With the mod on, Automatic gives mt3: the copy 1.28 made of it is two entries now.
        PlayerState s = f.state(chooser(), with_mt3, true);
        const EffectiveChoices before = effective_choices(chooser(), plugin(), s);
        CHECK((s.migrates && s.needs_write() && s.dropped_pins.size() == 3 && s.own_count() == 2));
        const PlayerSave saved = save_player_state(chooser(), plugin(), s, f.target());
        CHECK((saved.saved && saved.lists_clean && saved.error.empty() && !s.needs_write()));
        CHECK(file_text(f.player()) == "# bellows: your own choices. Anvil Manager and the overlay write this file.\n"
                                       "anvil-format = 2\ninterval_ms = 5\nmodule-switch.calls = false\n");
        CHECK(saved.text == file_text(f.player()));
        // The rest of anvil.toml is as the player wrote it; a list that lost its last entry stays, empty.
        CHECK(file_text(f.toml()) == "# mine\nenabled = true\ndisabled_plugins = [\"other\"]\nenabled_modules = [\"other.x\"]  # kept\n"
                                     "disabled_modules = []\n");
        // The files as they were, byte for byte.
        const std::vector<fs::path> backups = f.backups();
        CHECK((backups.size() == 1 && file_text(backups[0] / "bellows" / "settings.toml") == player_before &&
              file_text(backups[0] / "anvil.toml") == toml_before));
        CHECK((saved.notes.size() == 1 &&
              has(saved.notes[0].message, "settings.toml is now format 2: Custom was 2 own choices on Automatic 'mt3'; 3 entries left "
                                          "anvil.toml; backup in data/anvil/backup/20")));
        // What a start reads now is what it read before, and there is nothing left to write.
        PlayerState again = f.state(chooser(), with_mt3, false);
        CHECK((same_effect(chooser(), before, effective_choices(chooser(), plugin(), again)) && !again.needs_write() && !again.migrates));
        const std::string player_after = file_text(f.player());
        const std::string toml_after = file_text(f.toml());
        const PlayerSave second = save_player_state(chooser(), plugin(), again, f.target());
        CHECK((second.saved && second.notes.empty() && file_text(f.player()) == player_after && file_text(f.toml()) == toml_after &&
              f.backups().size() == 1));
        // Without the mod the same file is the same two choices over the other profile.
        const EffectiveChoices other = effective_choices(chooser(), plugin(), f.state(chooser(), no_mods, false));
        CHECK((other.underneath == "default" && other.own == 2 && value(chooser(), other, "budget_mb") == 1024 && !other.modules_on[kCalls]));
    });

    co_yield "player save: the file of a plugin whose selector is new is written as the player's own (#773)";
    anvil_test::guarded([&] {
        const Folder f("new-selector");
        const std::string toml_before = "enabled = true\ndisabled_modules = [\"bellows.fast\"]\n";
        write_text(f.player(), "budget_mb = 4096\n");
        write_text(f.toml(), toml_before);
        PlayerState s = f.state(chooser(), no_mods, false);
        const EffectiveChoices before = effective_choices(chooser(), plugin(), s);
        CHECK((s.selector_is_new && s.migrates && s.own_count() == 2 && !before.modules_on[kFast] &&
              value(chooser(), before, "budget_mb") == 4096));
        const PlayerSave saved = save_player_state(chooser(), plugin(), s, f.target());
        CHECK((saved.saved && saved.error.empty() && !s.needs_write()));
        CHECK(file_text(f.player()) == "# bellows: your own choices. Anvil Manager and the overlay write this file.\n"
                                       "anvil-format = 2\nbudget_mb = 4096\n");
        // The entry of anvil.toml is a pin and stays where it is.
        CHECK(file_text(f.toml()) == toml_before);
        CHECK((saved.notes.size() == 1 &&
              has(saved.notes[0].message, "settings.toml is now format 2: 2 own choices on Automatic 'default', in effect as before "
                                          "(the plugin had no settings profile at the last start); backup in data/anvil/backup/20")));
        const PlayerState again = f.state(chooser(), no_mods, false);
        CHECK((same_effect(chooser(), before, effective_choices(chooser(), plugin(), again)) && !again.needs_write() &&
              !again.selector_is_new));
    });

    co_yield "player save: a retired value's opt-in reaches anvil.toml before the file loses the value (point 11)";
    anvil_test::guarded([&] {
        const Folder f("grant");
        const std::string player_before = "budget_mb = 2048\n\n# Retired settings: the next start moves them into anvil.toml.\n"
                                          "fast_mode = \"off\"\ncalls_ironman = true\n";
        write_text(f.player(), player_before);
        write_text(f.toml(), "disabled_modules = [\"bellows.fast\"]\n");
        PlayerState s = f.state(plain(), no_mods, true);
        CHECK((s.grants.size() == 1 && s.own.modules[kFast] == std::optional<bool>(false) && s.dropped_pins == std::vector<std::string>{"fast"}));
        // anvil.toml that cannot be edited: nothing is replaced, and the grant is still in the file.
        write_text(f.toml(), "disabled_modules = [\"bellows.fast\"\n");
        PlayerState blocked = s;
        const PlayerSave refused = save_player_state(plain(), plugin(), blocked, f.target());
        CHECK((!refused.saved && has(refused.error, "cannot write anvil.toml") && file_text(f.player()) == player_before &&
              blocked.grants.size() == 1 && blocked.needs_write()));
        write_text(f.toml(), "disabled_modules = [\"bellows.fast\"]\n");
        const PlayerSave saved = save_player_state(plain(), plugin(), s, f.target());
        CHECK((saved.saved && saved.lists_clean && s.grants.empty()));
        CHECK(file_text(f.player()) == "# bellows: your own choices. Anvil Manager and the overlay write this file.\n"
                                       "anvil-format = 2\nbudget_mb = 2048\nmodule-switch.fast = false\n");
        const AnvilSettings lists_now = read_anvil_settings(f.toml());
        CHECK((lists_now.allow_ironman == std::vector<std::string>{"bellows.calls"} && lists_now.disabled_modules.empty()));
        bool granted = false;
        for (const PlayerSave::Note& n : saved.notes) granted = granted || has(n.message, "retired setting calls_ironman = true: bellows.calls is allowed in ironman");
        CHECK(granted);
        const PlayerState again = f.state(plain(), no_mods, false);
        CHECK((!again.needs_write() && again.grants.empty() && again.own.modules[kFast] == std::optional<bool>(false)));
    });

    co_yield "player save: a file is never saved over when it cannot be read, parsed or copied first (point 13)";
    anvil_test::guarded([&] {
        const Folder f("refused");
        write_text(f.toml(), "enabled = true\n");
        PlayerState s = f.state(plain(), no_mods, false);
        s = edited(plain(), s, PlayerEdit::set_value(plain().find("budget_mb")->id, integer(4096)));
        // A file that appeared since the state was read.
        const std::optional<std::string> none;
        PlayerSaveTarget target = f.target();
        target.read_as = &none;
        write_text(f.player(), "budget_mb = 512\n");
        PlayerState copy = s;
        PlayerSave r = save_player_state(plain(), plugin(), copy, target);
        CHECK((!r.saved && r.error.starts_with(kPlayerFileChanged) && file_text(f.player()) == "budget_mb = 512\n"));
        // A file that does not parse, and one of a newer format.
        for (const char* text : {"budget_mb = = 4\n", "anvil-format = 3\nbudget_mb = 1\n"}) {
            write_text(f.player(), text);
            copy = s;
            r = save_player_state(plain(), plugin(), copy, f.target());
            CHECK((!r.saved && has(r.error, "settings.toml") && file_text(f.player()) == text));
        }
        // A state that was not read is not written either.
        PlayerState unread = f.state(plain(), no_mods, false);
        CHECK((!unread.usable && unread.newer));
        const PlayerSave refused = save_player_state(plain(), plugin(), unread, f.target());
        CHECK((!refused.saved && has(refused.error, "settings.toml is from a newer Anvil") && has(refused.error, "update Anvil")));
        // No backup, no migration: the place of the backups is taken by a file.
        write_text(f.player(), "budget_mb = 512\n");
        write_text(f.anvil / "data" / "anvil" / "backup", "not a folder");
        PlayerState earlier_shape = f.state(plain(), no_mods, false);
        CHECK(earlier_shape.migrates);
        r = save_player_state(plain(), plugin(), earlier_shape, f.target());
        CHECK((!r.saved && has(r.error, "no backup, so settings.toml is left as it is") && file_text(f.player()) == "budget_mb = 512\n" &&
              earlier_shape.migrates));
        fs::remove(f.anvil / "data" / "anvil" / "backup");
        r = save_player_state(plain(), plugin(), earlier_shape, f.target());
        CHECK((r.saved && has(file_text(f.player()), "anvil-format = 2\nbudget_mb = 512\n") && f.backups().size() == 1));
    });

    co_yield "player save: an entry that could not leave anvil.toml does not count, and the next save removes it (point 8)";
    anvil_test::guarded([&] {
        const Folder f("pins");
        write_text(f.player(), "anvil-format = 2\n");
        write_text(f.toml(), "disabled_modules = [\"bellows.calls\"]\n");
        PlayerState s = f.state(plain(), no_mods, false);
        CHECK((s.pins[kCalls] == std::optional<bool>(false) && !s.needs_write()));
        s = edited(plain(), s, PlayerEdit::switch_module(kCalls, true));
        // anvil.toml stops parsing between the two writes.
        write_text(f.toml(), "disabled_modules = [\"bellows.calls\"\n");
        PlayerSave r = save_player_state(plain(), plugin(), s, f.target());
        CHECK((r.saved && !r.lists_clean && has(r.error, "cannot write anvil.toml") && has(file_text(f.player()), "dropped-pins = [\"calls\"]\n")));
        CHECK((r.notes.size() == 1 && r.notes[0].level == ANVIL_LOG_WARNING && has(r.notes[0].message, "do not count")));
        // The player repairs it; the entry is still there and still does not count.
        write_text(f.toml(), "disabled_modules = [\"bellows.calls\"]\n");
        PlayerState next = f.state(plain(), no_mods, false);
        CHECK((!next.pins[kCalls] && effective_choices(plain(), plugin(), next).modules_on[kCalls] && next.needs_write()));
        r = save_player_state(plain(), plugin(), next, f.target());
        CHECK((r.saved && r.lists_clean && !next.needs_write() && !has(file_text(f.player()), "dropped-pins") &&
              read_anvil_settings(f.toml()).disabled_modules.empty()));
        // Other changes of anvil.toml ride in the same write as the pins.
        write_text(f.toml(), "allow_ironman = [\"bellows.calls\", \"other\"]\nenabled_modules = [\"bellows.big\"]\n");
        PlayerState reset = edited(plain(), f.state(plain(), no_mods, false), PlayerEdit::reset_plugin());
        PlayerSaveTarget target = f.target();
        target.also = {{"allow_ironman", "bellows.calls", false}};
        r = save_player_state(plain(), plugin(), reset, target);
        const AnvilSettings after = read_anvil_settings(f.toml());
        CHECK((r.saved && r.lists_clean && after.enabled_modules.empty() && after.allow_ironman == std::vector<std::string>{"other"}));
    });

    co_yield "player save: the five newest backups stay";
    anvil_test::guarded([&] {
        const Folder f("backups");
        const fs::path root = f.anvil / "data" / "anvil" / "backup";
        for (const char* name : {"2026-12-01T100000Z", "2026-12-02T100000Z", "2026-12-03T100000Z", "2026-12-03T110000Z",
                                 "2026-12-03T120000Z", "2026-12-03T130000Z", "2026-12-03T140000Z", "mine", "2026-12-03"}) {
            write_text(root / name / "anvil.toml", "x = 1\n");
        }
        prune_player_backups(f.anvil);
        CHECK((!fs::exists(root / "2026-12-01T100000Z") && !fs::exists(root / "2026-12-02T100000Z")));
        CHECK((fs::exists(root / "2026-12-03T100000Z") && fs::exists(root / "2026-12-03T140000Z")));
        // A folder Anvil did not name is someone else's.
        CHECK((fs::exists(root / "mine") && fs::exists(root / "2026-12-03")));
        // A copy that is already there is the older file, and stays.
        PlayerBackup backup{f.anvil, "2026-12-03T140000Z"};
        write_text(f.toml(), "x = 2\n");
        std::string error;
        CHECK((backup_file(backup, f.toml(), "anvil.toml", error) && file_text(root / "2026-12-03T140000Z" / "anvil.toml") == "x = 1\n"));
        CHECK((backup_file(backup, f.anvil / "none.toml", "none.toml", error) && !fs::exists(backup.dir() / "none.toml")));
        CHECK((new_player_backup(f.anvil).time.size() == 18 && backup.shown() == "data/anvil/backup/2026-12-03T140000Z"));
    });

    co_yield "last start: the modules in effect and the profile underneath (ADR 0023, point 14)";
    anvil_test::guarded([&] {
        LastStart last;
        last.anvil_version = "1.29.0";
        last.written = "2026-12-03T18:15:00Z";
        last.profiles["bellows"] = {"custom", "custom", "auto"};
        last.profiles["older"] = {"auto", "default", ""};
        last.modules["bellows"] = {{"fast", false}, {"big", true}};
        const std::string text = last_start_text(last);
        CHECK(has(text, "\"bellows\" = { selected = \"custom\", resolved = \"custom\", base = \"auto\" }\n"));
        CHECK(has(text, "\"older\" = { selected = \"auto\", resolved = \"default\" }\n"));
        CHECK(has(text, "\n[modules.\"bellows\"]\nbig = true\nfast = false\n"));
        std::string error;
        const std::optional<LastStart> back = parse_last_start(text, error);
        CHECK((back && *back == last));
        // A record from before these keys reads with none of them.
        const std::optional<LastStart> earlier_record =
            parse_last_start("format = 1\nanvil = \"1.28.0\"\n[profiles]\n\"bellows\" = { selected = \"auto\", resolved = \"mt3\" }\n", error);
        CHECK((earlier_record && earlier_record->modules.empty() && earlier_record->profiles.at("bellows").base.empty()));
    });
    co_return 0;
}

ANVIL_SEQUENCE(player_save_tests_steps, player_save_tests_sequence(),
    "player save: every released shape is in effect as before once it is written as format 2 (point 12)",
    "player save: the file of format 2, line by line (point 6)",
    "player save: what this copy of the plugin cannot use is written back (point 7)",
    "player save: an edit writes one entry, and none for what is underneath (point 9)",
    "player save: a pin goes when its module is switched, and a profile takes the layer aside (points 8 and 9)",
    "player save: resetting a module's settings and a whole plugin (point 9)",
    "player save: a 1.28 Custom is migrated on disk, with a backup, once (point 13)",
    "player save: the file of a plugin whose selector is new is written as the player's own (#773)",
    "player save: a retired value's opt-in reaches anvil.toml before the file loses the value (point 11)",
    "player save: a file is never saved over when it cannot be read, parsed or copied first (point 13)",
    "player save: an entry that could not leave anvil.toml does not count, and the next save removes it (point 8)",
    "player save: the five newest backups stay",
    "last start: the modules in effect and the profile underneath (ADR 0023, point 14)");
TEST_CASE("player save: every released shape is in effect as before once it is written as format 2 (point 12)", "[player_state_tests]") { player_save_tests_steps.step("player save: every released shape is in effect as before once it is written as format 2 (point 12)"); }
TEST_CASE("player save: the file of format 2, line by line (point 6)", "[player_state_tests]") { player_save_tests_steps.step("player save: the file of format 2, line by line (point 6)"); }
TEST_CASE("player save: what this copy of the plugin cannot use is written back (point 7)", "[player_state_tests]") { player_save_tests_steps.step("player save: what this copy of the plugin cannot use is written back (point 7)"); }
TEST_CASE("player save: an edit writes one entry, and none for what is underneath (point 9)", "[player_state_tests]") { player_save_tests_steps.step("player save: an edit writes one entry, and none for what is underneath (point 9)"); }
TEST_CASE("player save: a pin goes when its module is switched, and a profile takes the layer aside (points 8 and 9)", "[player_state_tests]") { player_save_tests_steps.step("player save: a pin goes when its module is switched, and a profile takes the layer aside (points 8 and 9)"); }
TEST_CASE("player save: resetting a module's settings and a whole plugin (point 9)", "[player_state_tests]") { player_save_tests_steps.step("player save: resetting a module's settings and a whole plugin (point 9)"); }
TEST_CASE("player save: a 1.28 Custom is migrated on disk, with a backup, once (point 13)", "[player_state_tests]") { player_save_tests_steps.step("player save: a 1.28 Custom is migrated on disk, with a backup, once (point 13)"); }
TEST_CASE("player save: the file of a plugin whose selector is new is written as the player's own (#773)", "[player_state_tests]") { player_save_tests_steps.step("player save: the file of a plugin whose selector is new is written as the player's own (#773)"); }
TEST_CASE("player save: a retired value's opt-in reaches anvil.toml before the file loses the value (point 11)", "[player_state_tests]") { player_save_tests_steps.step("player save: a retired value's opt-in reaches anvil.toml before the file loses the value (point 11)"); }
TEST_CASE("player save: a file is never saved over when it cannot be read, parsed or copied first (point 13)", "[player_state_tests]") { player_save_tests_steps.step("player save: a file is never saved over when it cannot be read, parsed or copied first (point 13)"); }
TEST_CASE("player save: an entry that could not leave anvil.toml does not count, and the next save removes it (point 8)", "[player_state_tests]") { player_save_tests_steps.step("player save: an entry that could not leave anvil.toml does not count, and the next save removes it (point 8)"); }
TEST_CASE("player save: the five newest backups stay", "[player_state_tests]") { player_save_tests_steps.step("player save: the five newest backups stay"); }
TEST_CASE("last start: the modules in effect and the profile underneath (ADR 0023, point 14)", "[player_state_tests]") { player_save_tests_steps.step("last start: the modules in effect and the profile underneath (ADR 0023, point 14)"); }

