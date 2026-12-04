// examples/hello-script against stand-ins of the services it uses. The built
// plugin loads through the host table, registers its two effects and its Day
// end handler, and the test calls them as anvil-script does. The stand-in of
// anvil-script.scripted_effects knows only the scripted effects the example's
// mod defines (mod/common/scripted_effects) and runs their statements on a
// small world, so the plugin and its mod cannot drift apart unnoticed: a name
// or an argument that one of them changes fails here.
// Usage: anvil_hello_script_tests <the built plugin's folder> <the example's mod folder> [--old-anvil]
#include "plugin_set_fixture.hpp"

#include <anvil/anvil_game.h>
#include <anvil/anvil_plugin.h>
#include <anvil/anvil_script.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;

// ---- the mod's scripted effects, read from its file -------------------------

using Statement = std::pair<std::string, std::string>;  // name = value
std::map<std::string, std::vector<Statement>> g_definitions;

std::string read_text(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

// The file's words, without comments: a name, `=`, `{`, `}`.
std::vector<std::string> words(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        line = line.substr(0, line.find('#'));
        std::istringstream in(line);
        std::string word;
        while (in >> word) out.push_back(word);
    }
    return out;
}

// `name = { a = b ... }` at the top level, each with its statements.
void read_definitions(const fs::path& file) {
    const std::vector<std::string> w = words(read_text(file));
    for (std::size_t i = 0; i + 2 < w.size(); ++i) {
        if (w[i + 1] != "=" || w[i + 2] != "{") continue;
        std::vector<Statement>& body = g_definitions[w[i]];
        std::size_t j = i + 3;
        for (; j + 2 < w.size() && w[j] != "}"; j += 3) {
            CHECK(w[j + 1] == "=");
            body.emplace_back(w[j], w[j + 2]);
        }
        i = j;
    }
}

// ---- a small world ------------------------------------------------------------

struct Province {
    int base_tax = 0;
    std::string owner;
};
std::map<int, Province> g_provinces;
std::map<std::string, int> g_prestige;
std::set<std::string> g_flags;  // "<TAG>:<flag>"

AnvilResult world_province(int32_t id, AnvilGameProvince* out) {
    if (out == nullptr || out->size < offsetof(AnvilGameProvince, base_production)) return ANVIL_ERROR_INVALID_ARGUMENT;
    const auto it = g_provinces.find(id);
    if (it == g_provinces.end()) return ANVIL_ERROR_NOT_FOUND;
    AnvilGameProvince p{};
    p.size = out->size;
    p.id = id;
    std::snprintf(p.owner.text, sizeof p.owner.text, "%s", it->second.owner.c_str());
    p.base_tax = it->second.base_tax * 1000;
    std::memcpy(out, &p, std::min<std::size_t>(out->size, sizeof p));
    return ANVIL_OK;
}

AnvilResult world_country(const char* tag, AnvilGameCountry* out) {
    if (tag == nullptr || out == nullptr || out->size < sizeof(AnvilGameCountry)) return ANVIL_ERROR_INVALID_ARGUMENT;
    const auto it = g_prestige.find(tag);
    if (it == g_prestige.end()) return ANVIL_ERROR_NOT_FOUND;
    AnvilGameCountry c{};
    c.size = out->size;
    std::snprintf(c.tag.text, sizeof c.tag.text, "%s", tag);
    c.prestige = it->second * 1000;
    std::memcpy(out, &c, sizeof c);
    return ANVIL_OK;
}

// ---- anvil-script's services ---------------------------------------------------

struct Registered {
    std::string key;
    std::uint32_t flags = 0;
    std::uint32_t version = 0;  // of the service it came through
    AnvilScriptExecute execute = nullptr;
    AnvilScriptDescribe describe = nullptr;
    void* context = nullptr;
};
std::vector<Registered> g_registered;
AnvilPlugin* g_registrant = nullptr;

AnvilResult register_through(std::uint32_t version, AnvilPlugin* self, const AnvilScriptEffect* effect) {
    if (effect == nullptr || effect->key == nullptr || effect->execute == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
    // As anvil-script: version 1 takes no flag, version 2 the block flag.
    if ((effect->flags & ~(version >= 2 ? ANVIL_SCRIPT_EFFECT_BLOCK : 0u)) != 0) return ANVIL_ERROR_UNSUPPORTED;
    g_registrant = self;
    g_registered.push_back({effect->key, effect->flags, version, effect->execute, effect->describe, effect->context});
    return ANVIL_OK;
}
AnvilResult register_v1(AnvilPlugin* self, const AnvilScriptEffect* effect) { return register_through(1, self, effect); }
AnvilResult register_v2(AnvilPlugin* self, const AnvilScriptEffect* effect) { return register_through(2, self, effect); }

struct Ran {
    std::string effect;
    std::vector<Statement> arguments;
    int province = 0;
    std::string country;
    AnvilResult result = ANVIL_OK;
};
std::vector<Ran> g_runs;
bool g_in_callback = false;  // a run is allowed only inside the plugin's callback

// Runs a scripted effect of the mod's file on the small world: the three
// effects of the game the file uses, with $NAME$ replaced by the argument.
AnvilResult scripted_run(AnvilPlugin* self, const AnvilScriptRun* run) {
    if (run == nullptr || run->effect == nullptr || self != g_registrant) return ANVIL_ERROR_INVALID_ARGUMENT;
    Ran ran{run->effect, {}, run->province, run->country, ANVIL_OK};
    for (std::uint32_t i = 0; i < run->argument_count; ++i) {
        ran.arguments.emplace_back(run->arguments[i].name, run->arguments[i].value);
    }
    const auto answer = [&](AnvilResult result) {
        ran.result = result;
        g_runs.push_back(ran);
        return result;
    };
    if (!g_in_callback) return answer(ANVIL_ERROR_WRONG_PHASE);
    if ((run->province != 0) == (run->country[0] != '\0')) return answer(ANVIL_ERROR_INVALID_ARGUMENT);
    const auto definition = g_definitions.find(run->effect);
    if (definition == g_definitions.end()) return answer(ANVIL_ERROR_NOT_FOUND);
    if (run->province != 0 && !g_provinces.count(run->province)) return answer(ANVIL_ERROR_NOT_FOUND);
    if (run->country[0] != '\0' && !g_prestige.count(run->country)) return answer(ANVIL_ERROR_NOT_FOUND);
    std::set<std::string> used;
    for (const Statement& statement : definition->second) {
        std::string value = statement.second;
        if (value.size() > 2 && value.front() == '$' && value.back() == '$') {
            const std::string name = value.substr(1, value.size() - 2);
            const auto argument = std::find_if(ran.arguments.begin(), ran.arguments.end(),
                                               [&](const Statement& a) { return a.first == name; });
            // The game cannot build an effect whose argument is missing.
            CHECK(argument != ran.arguments.end());
            if (argument == ran.arguments.end()) return answer(ANVIL_ERROR_INVALID_ARGUMENT);
            value = argument->second;
            used.insert(name);
        }
        if (statement.first == "add_base_tax") {
            CHECK(run->province != 0);
            g_provinces[run->province].base_tax += std::atoi(value.c_str());
        } else if (statement.first == "add_prestige") {
            CHECK(run->country[0] != '\0');
            g_prestige[run->country] = std::min(100, g_prestige[run->country] + std::atoi(value.c_str()));
        } else if (statement.first == "set_country_flag") {
            CHECK(run->country[0] != '\0');
            g_flags.insert(std::string(run->country) + ":" + value);
        } else {
            std::printf("  the stand-in does not know the effect %s of the mod's file\n", statement.first.c_str());
            CHECK(false);
        }
    }
    // An argument the scripted effect does not use is the plugin's mistake.
    CHECK(used.size() == ran.arguments.size());
    return answer(ANVIL_OK);
}

AnvilScriptDayEnd g_day_end = nullptr;
int g_subscriptions = 0;
AnvilResult day_end_subscribe(AnvilPlugin*, AnvilScriptDayEnd callback, void*) {
    g_day_end = callback;
    ++g_subscriptions;
    return ANVIL_OK;
}

const AnvilScriptEffectsService kEffectsV1{sizeof(AnvilScriptEffectsService), register_v1};
const AnvilScriptEffectsService kEffectsV2{sizeof(AnvilScriptEffectsService), register_v2};
const AnvilScriptScriptedEffectsService kScripted{sizeof(AnvilScriptScriptedEffectsService), scripted_run};
const AnvilScriptDayEndService kDayEnd{sizeof(AnvilScriptDayEndService), day_end_subscribe};

const Registered* registered(const char* key) {
    for (const Registered& r : g_registered) {
        if (r.key == key) return &r;
    }
    return nullptr;
}

// One call of an effect, as anvil-script makes it.
struct Call {
    std::vector<AnvilScriptMember> members;
    AnvilScriptCall raw{};
    Call(const Registered& effect, const char* value, int province, const char* country,
         std::vector<AnvilScriptMember> block = {})
        : members(std::move(block)) {
        raw.size = sizeof raw;
        raw.key = effect.key.c_str();
        raw.value = value;
        raw.scope.size = sizeof raw.scope;
        raw.scope.province = province;
        std::snprintf(raw.scope.country, sizeof raw.scope.country, "%s", country);
        raw.members = members.empty() ? nullptr : members.data();
        raw.member_count = static_cast<std::uint32_t>(members.size());
    }
};

void execute(const Registered& effect, const Call& call) {
    g_in_callback = true;
    effect.execute(effect.context, &call.raw);
    g_in_callback = false;
}

std::string describe(const Registered& effect, const Call& call) {
    char line[128] = {};
    const std::uint32_t length = effect.describe(effect.context, &call.raw, line, sizeof line);
    CHECK(length == std::strlen(line));
    return line;
}

void day(int year, int month, int day_of_month, std::uint32_t flags) {
    AnvilScriptDay d{};
    d.size = sizeof d;
    d.year = year;
    d.month = month;
    d.day = day_of_month;
    d.flags = flags;
    g_in_callback = true;
    g_day_end(nullptr, &d);
    g_in_callback = false;
}

void reset_world() {
    g_provinces = {{1, {12, "SWE"}}, {33, {32, "RUS"}}, {900, {3, ""}}};
    g_prestige = {{"SWE", 50}, {"RUS", 100}};
    g_flags.clear();
    g_runs.clear();
}

int finish(const TestStart& start) {
    if (g_failures) start.dump();
    return g_failures ? 1 : 0;
}

// An Anvil before 1.29: the effects of version 1 and the Day end, and a world
// that does not answer inside a callback (version 1 only). The example loads,
// keeps its plain effect and changes nothing. A process of its own, since the
// plugin's DLL loads once.
anvil_test::Sequence old_anvil_tests_sequence(fs::path plugin_dir) {
    TestStart& start = *new TestStart;
    static AnvilGameWorldService world{};
    world.size = sizeof world;
    world.province = world_province;
    world.country = world_country;
    CHECK(start.bus.register_service("anvil-game", ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION, &world) ==
          ANVIL_OK);
    CHECK(start.bus.register_service("anvil-script", ANVIL_SCRIPT_EFFECTS_SERVICE, ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION,
                                     &kEffectsV1) == ANVIL_OK);
    CHECK(start.bus.register_service("anvil-script", ANVIL_SCRIPT_DAY_END_SERVICE, ANVIL_SCRIPT_DAY_END_SERVICE_VERSION,
                                     &kDayEnd) == ANVIL_OK);
    reset_world();
    co_yield "hello-script on an Anvil before 1.29: it loads with its plain effect and changes nothing";
    anvil_test::guarded([&] {
        CHECK(start.add(plugin_dir) != nullptr);
        start.make();
        CHECK(start.load("hello-script") != nullptr);
        CHECK((g_registered.size() == 1 && registered("hello_script_log") != nullptr));
        CHECK((g_subscriptions == 0 && g_runs.empty()));
        CHECK(start.logged("hello-script: no version 2 of anvil-game.world on this Anvil: the example reads nothing"));
        CHECK(start.logged("hello-script: no anvil-script.scripted_effects on this Anvil or build: the example changes "
                           "nothing"));
        CHECK(start.logged("hello-script: no version 2 of anvil-script.effects on this Anvil: no hello_script_develop"));
        CHECK(start.logged("hello-script: hello_script_log is a script effect now"));
        const Registered* log = registered("hello_script_log");
        if (log == nullptr) return;
        execute(*log, Call(*log, "the capital", 33, ""));
        CHECK(start.logged("hello-script: hello_script_log = the capital in province 33 of ''"));
    });
    co_return finish(start);
    co_return 0;
}

ANVIL_SEQUENCE(old_anvil_tests_steps, old_anvil_tests_sequence(std::filesystem::absolute(anvil_test::argv()[1])),
    "hello-script on an Anvil before 1.29: it loads with its plain effect and changes nothing");
TEST_CASE("hello-script on an Anvil before 1.29: it loads with its plain effect and changes nothing", "[.old-anvil]") { old_anvil_tests_steps.step("hello-script on an Anvil before 1.29: it loads with its plain effect and changes nothing"); }


}  // namespace

anvil_test::Sequence main_sequence(int argc, char** argv) {
    if (argc < 3) {
        std::printf("usage: anvil_hello_script_tests <the built plugin's folder> <the example's mod folder> [--old-anvil]\n");
        co_return 2;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const fs::path plugin_dir = fs::absolute(argv[1]);
    const fs::path mod_dir = fs::absolute(argv[2]);

    co_yield "hello-script's mod defines the scripted effects, each with the game's effects the stand-in knows";
    anvil_test::guarded([&] {
        read_definitions(mod_dir / "common" / "scripted_effects" / "hello_script.txt");
        CHECK(g_definitions.size() == 2);
        CHECK((g_definitions["hello_script_add_base_tax"] == std::vector<Statement>{{"add_base_tax", "$AMOUNT$"}}));
        CHECK((g_definitions["hello_script_new_year"] ==
               std::vector<Statement>{{"add_prestige", "$AMOUNT$"}, {"set_country_flag", "hello_script_new_year"}}));
    });

    // As in the game, the host outlives the plugin.
    TestStart& start = *new TestStart;
    static AnvilGameWorldService world{};
    world.size = sizeof world;
    world.province = world_province;
    world.country = world_country;
    for (const std::uint32_t version : {ANVIL_GAME_WORLD_SERVICE_VERSION, ANVIL_GAME_WORLD_SERVICE_VERSION_2}) {
        CHECK(start.bus.register_service("anvil-game", ANVIL_GAME_WORLD_SERVICE, version, &world) == ANVIL_OK);
    }
    CHECK(start.bus.register_service("anvil-script", ANVIL_SCRIPT_EFFECTS_SERVICE, ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION,
                                     &kEffectsV1) == ANVIL_OK);
    CHECK(start.bus.register_service("anvil-script", ANVIL_SCRIPT_EFFECTS_SERVICE, ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION_2,
                                     &kEffectsV2) == ANVIL_OK);
    CHECK(start.bus.register_service("anvil-script", ANVIL_SCRIPT_SCRIPTED_EFFECTS_SERVICE,
                                     ANVIL_SCRIPT_SCRIPTED_EFFECTS_SERVICE_VERSION, &kScripted) == ANVIL_OK);
    CHECK(start.bus.register_service("anvil-script", ANVIL_SCRIPT_DAY_END_SERVICE, ANVIL_SCRIPT_DAY_END_SERVICE_VERSION,
                                     &kDayEnd) == ANVIL_OK);
    reset_world();

    co_yield "hello-script: an early gameplay plugin that registers a plain effect, a block effect and a Day end handler";
    anvil_test::guarded([&] {
        anvil::ResolvedPlugin* resolved = start.add(plugin_dir);
        CHECK(resolved != nullptr);
        if (resolved == nullptr) return;
        CHECK((resolved->manifest.phase == anvil::Phase::Early && resolved->manifest.affects_gameplay));
        CHECK(resolved->manifest.symbols.empty());
        start.make();
        AnvilPlugin* plugin = start.load("hello-script");
        CHECK((plugin != nullptr && plugin == g_registrant));
        const Registered* log = registered("hello_script_log");
        const Registered* develop = registered("hello_script_develop");
        CHECK((g_registered.size() == 2 && log != nullptr && develop != nullptr));
        if (log == nullptr || develop == nullptr) return;
        // The plain effect through version 1, the block effect through version 2 with its flag.
        CHECK((log->version == 1 && log->flags == 0 && log->describe != nullptr));
        CHECK((develop->version == 2 && develop->flags == ANVIL_SCRIPT_EFFECT_BLOCK && develop->describe != nullptr));
        CHECK((g_subscriptions == 1 && g_day_end != nullptr));
        CHECK(start.logged("hello-script: hello_script_log and hello_script_develop are script effects now"));
        CHECK(start.changes.count(plugin->owner) == 0);  // no change of its own in the game
    });
    const Registered* log = registered("hello_script_log");
    const Registered* develop = registered("hello_script_develop");
    if (log == nullptr || develop == nullptr || g_day_end == nullptr) co_return finish(start);

    co_yield "hello-script's mod uses both keys the plugin registers, and its event's block has the members it reads";
    anvil_test::guarded([&] {
        const std::vector<std::string> w = words(read_text(mod_dir / "events" / "hello_script.txt"));
        const auto follows = [&](std::initializer_list<const char*> sequence) {
            return std::search(w.begin(), w.end(), sequence.begin(), sequence.end(),
                               [](const std::string& a, const char* b) { return a == b; }) != w.end();
        };
        CHECK(follows({"hello_script_develop", "=", "{", "amount", "=", "2", "note", "="}));
        CHECK(follows({"hello_script_log", "="}));
    });

    co_yield "hello_script_develop reads the scope's province, runs the mod's scripted effect on it and logs both values";
    anvil_test::guarded([&] {
        reset_world();
        const Call call(*develop, "", 33, "", {{"amount", "2"}, {"note", "the capital"}});
        // The tooltip, before the option is chosen: what it would do.
        CHECK(describe(*develop, call) == "Base tax 32 -> 34 (hello-script)");
        CHECK((g_runs.empty() && g_provinces[33].base_tax == 32));
        execute(*develop, call);
        CHECK((g_runs.size() == 1 && g_provinces[33].base_tax == 34));
        if (g_runs.size() != 1) return;
        CHECK((g_runs[0].effect == "hello_script_add_base_tax" && g_runs[0].province == 33 && g_runs[0].country.empty()));
        CHECK(((g_runs[0].arguments == std::vector<Statement>{{"AMOUNT", "2"}}) && g_runs[0].result == ANVIL_OK));
        CHECK(start.logged("hello-script: hello_script_develop: province 33: base tax 32 -> 34 (amount 2, result 0, "
                           "note: the capital)"));
        CHECK(describe(*develop, call) == "Base tax 34 -> 36 (hello-script)");
    });

    co_yield "hello_script_develop: the amount is 1 without the member and stays within 1 to 10";
    anvil_test::guarded([&] {
        reset_world();
        execute(*develop, Call(*develop, "", 33, "", {{"note", "no amount"}}));
        CHECK(g_provinces[33].base_tax == 33);
        execute(*develop, Call(*develop, "", 33, "", {{"amount", "99"}}));
        CHECK(g_provinces[33].base_tax == 43);
        execute(*develop, Call(*develop, "", 33, "", {{"amount", "-4"}}));
        CHECK(g_provinces[33].base_tax == 44);
        // `hello_script_develop = yes`, the same key with a plain value: no members.
        execute(*develop, Call(*develop, "yes", 33, ""));
        CHECK((g_provinces[33].base_tax == 45 && g_runs.size() == 4));
        CHECK(start.logged("hello-script: hello_script_develop: province 33: base tax 44 -> 45 (amount 1, result 0)"));
    });

    co_yield "hello_script_develop outside a province, or on one the world does not have, changes nothing and says so";
    anvil_test::guarded([&] {
        reset_world();
        const Call country(*develop, "", 0, "RUS", {{"amount", "2"}});
        execute(*develop, country);
        execute(*develop, Call(*develop, "", 4242, "", {{"amount", "2"}}));
        CHECK(g_runs.empty());
        CHECK(start.logged("hello-script: hello_script_develop: needs a province scope and anvil-game.world (province 0)"));
        CHECK(start.logged("hello-script: hello_script_develop: needs a province scope and anvil-game.world (province "
                           "4242)"));
        CHECK(describe(*develop, country) == "Base tax +2");
    });

    co_yield "hello_script_develop reads a call of an anvil-script without members as one without a block";
    anvil_test::guarded([&] {
        reset_world();
        Call call(*develop, "", 33, "", {{"amount", "5"}});
        call.raw.size = offsetof(AnvilScriptCall, members);
        execute(*develop, call);
        CHECK(g_provinces[33].base_tax == 33);
    });

    co_yield "hello_script_log logs its value and the scope, with a tooltip line";
    anvil_test::guarded([&] {
        reset_world();
        const Call call(*log, "from the option", 0, "RUS");
        CHECK(describe(*log, call) == "Writes \"from the option\" to anvil.log");
        execute(*log, call);
        CHECK(g_runs.empty());
        CHECK(start.logged("hello-script: hello_script_log = from the option in province 0 of 'RUS'"));
    });

    co_yield "the Day end: on the first day of a year the owner of province 1 gets the mod's new year effect";
    anvil_test::guarded([&] {
        reset_world();
        day(1719, 3, 18, 0);
        day(1719, 4, 1, ANVIL_SCRIPT_DAY_NEW_MONTH);
        CHECK((g_runs.empty() && g_flags.empty()));
        day(1720, 1, 1, ANVIL_SCRIPT_DAY_NEW_MONTH | ANVIL_SCRIPT_DAY_NEW_YEAR);
        CHECK((g_runs.size() == 1 && g_prestige["SWE"] == 51 && g_flags.count("SWE:hello_script_new_year") == 1));
        if (g_runs.size() != 1) return;
        CHECK((g_runs[0].effect == "hello_script_new_year" && g_runs[0].province == 0 && g_runs[0].country == "SWE"));
        CHECK((g_runs[0].arguments == std::vector<Statement>{{"AMOUNT", "1"}}));
        CHECK(start.logged("hello-script: day end 1720-01-01: SWE owns province 1: prestige 50 -> 51 (result 0)"));
        // Province 1 without an owner: nothing to run on.
        g_provinces[1].owner.clear();
        day(1721, 1, 1, ANVIL_SCRIPT_DAY_NEW_MONTH | ANVIL_SCRIPT_DAY_NEW_YEAR);
        CHECK(g_runs.size() == 1);
        CHECK(start.logged("hello-script: day end 1721-01-01: province 1 has no owner to read"));
    });

    co_return finish(start);
    co_return 0;
}

ANVIL_SEQUENCE(main_steps, main_sequence(anvil_test::argc(), anvil_test::argv()),
    "hello-script's mod defines the scripted effects, each with the game's effects the stand-in knows",
    "hello-script: an early gameplay plugin that registers a plain effect, a block effect and a Day end handler",
    "hello-script's mod uses both keys the plugin registers, and its event's block has the members it reads",
    "hello_script_develop reads the scope's province, runs the mod's scripted effect on it and logs both values",
    "hello_script_develop: the amount is 1 without the member and stays within 1 to 10",
    "hello_script_develop outside a province, or on one the world does not have, changes nothing and says so",
    "hello_script_develop reads a call of an anvil-script without members as one without a block",
    "hello_script_log logs its value and the scope, with a tooltip line",
    "the Day end: on the first day of a year the owner of province 1 gets the mod's new year effect");
TEST_CASE("hello-script's mod defines the scripted effects, each with the game's effects the stand-in knows", "[hello_script_tests]") { main_steps.step("hello-script's mod defines the scripted effects, each with the game's effects the stand-in knows"); }
TEST_CASE("hello-script: an early gameplay plugin that registers a plain effect, a block effect and a Day end handler", "[hello_script_tests]") { main_steps.step("hello-script: an early gameplay plugin that registers a plain effect, a block effect and a Day end handler"); }
TEST_CASE("hello-script's mod uses both keys the plugin registers, and its event's block has the members it reads", "[hello_script_tests]") { main_steps.step("hello-script's mod uses both keys the plugin registers, and its event's block has the members it reads"); }
TEST_CASE("hello_script_develop reads the scope's province, runs the mod's scripted effect on it and logs both values", "[hello_script_tests]") { main_steps.step("hello_script_develop reads the scope's province, runs the mod's scripted effect on it and logs both values"); }
TEST_CASE("hello_script_develop: the amount is 1 without the member and stays within 1 to 10", "[hello_script_tests]") { main_steps.step("hello_script_develop: the amount is 1 without the member and stays within 1 to 10"); }
TEST_CASE("hello_script_develop outside a province, or on one the world does not have, changes nothing and says so", "[hello_script_tests]") { main_steps.step("hello_script_develop outside a province, or on one the world does not have, changes nothing and says so"); }
TEST_CASE("hello_script_develop reads a call of an anvil-script without members as one without a block", "[hello_script_tests]") { main_steps.step("hello_script_develop reads a call of an anvil-script without members as one without a block"); }
TEST_CASE("hello_script_log logs its value and the scope, with a tooltip line", "[hello_script_tests]") { main_steps.step("hello_script_log logs its value and the scope, with a tooltip line"); }
TEST_CASE("the Day end: on the first day of a year the owner of province 1 gets the mod's new year effect", "[hello_script_tests]") { main_steps.step("the Day end: on the first day of a year the owner of province 1 gets the mod's new year effect"); }

