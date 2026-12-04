// anvil-script (plugins/anvil-script): the key table on its own, and the
// plugin end to end. The DLL loads through the host table against a synthetic
// image with the symbols of symbols.toml laid out at their Steam RVAs
// (tests/synthetic_symbols.hpp): effect_read_member, the effect's constructor
// and destructor, array_append, cstring_from_text, daily_tick, has_dlc_assign
// and set_session jump to stand-ins after their declared bytes; the effect's
// vtable lies in .rdata. A stand-in of anvil.control answers who a plugin is.
// Usage: anvil_script_tests <folder with one folder per plugin>
#include "plugin_set_fixture.hpp"
#include "synthetic_symbols.hpp"

#include "../plugins/anvil-script/src/day_end.hpp"
#include "../plugins/anvil-script/src/dlc_gate.hpp"
#include "../plugins/anvil-game/src/world_window.h"
#include "../plugins/anvil-script/src/registry.hpp"
#include "../plugins/anvil-script/src/scripted.hpp"
#include "../plugins/anvil-script/src/triggers.hpp"
#include "anvil_control.h"

#include <anvil/anvil_game.h>
#include <anvil/anvil_plugin.h>
#include <anvil/anvil_script.h>
#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <new>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace anvil;
namespace fs = std::filesystem;

constexpr const char* kBuild = "eu4-1.37.5-steam-win64";

bool contains(const std::vector<std::string>& list, const std::string& item) {
    return std::find(list.begin(), list.end(), item) != list.end();
}

// ---- the key table on its own ------------------------------------------------------

void noop_execute(void*, const AnvilScriptCall*) {}

TEST_CASE("script registry: a key is <owner>_<name>", "[script_tests]") {
    CHECK(anvil_script::valid_key("chisel", "chisel_set_terrain"));
    CHECK(anvil_script::valid_key("my-plugin", "my_plugin_x"));
    CHECK(anvil_script::valid_key("chisel", "chisel_2"));
    CHECK(!anvil_script::valid_key("chisel", "chisel_"));
    CHECK(!anvil_script::valid_key("chisel", "chisel"));
    CHECK(!anvil_script::valid_key("chisel", "chiselx_set"));
    CHECK(!anvil_script::valid_key("chisel", "add_treasury"));
    CHECK(!anvil_script::valid_key("chisel", "Chisel_set"));
    CHECK(!anvil_script::valid_key("my-plugin", "my-plugin_x"));
    CHECK(!anvil_script::valid_key("chisel", "chisel_set terrain"));
    CHECK(!anvil_script::valid_key("chisel", "chisel_" + std::string(57, 'a')));
    CHECK(anvil_script::valid_key("chisel", "chisel_" + std::string(56, 'a')));
}

TEST_CASE("script registry: the checks come in the spec's order", "[script_tests]") {
    anvil_script::Registry r;
    const auto* self = reinterpret_cast<const AnvilPlugin*>(0x1000);
    anvil_script::Caller gameplay{true, "chisel", true, true};
    AnvilScriptEffect e{sizeof(e), 0, "chisel_set_terrain", noop_execute, nullptr, nullptr};
    std::string why;
    CHECK(r.add({}, self, &e, why) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK(r.add(gameplay, self, nullptr, why) == ANVIL_ERROR_INVALID_ARGUMENT);
    AnvilScriptEffect small = e;
    small.size = offsetof(AnvilScriptEffect, execute);
    CHECK(r.add(gameplay, self, &small, why) == ANVIL_ERROR_INVALID_ARGUMENT);
    AnvilScriptEffect bad_and_no_execute = e;
    bad_and_no_execute.execute = nullptr;
    CHECK(r.add(gameplay, self, &bad_and_no_execute, why) == ANVIL_ERROR_INVALID_ARGUMENT);
    AnvilScriptEffect bad_key = e;
    bad_key.key = "add_treasury";
    anvil_script::Caller reader{true, "chisel", false, true};
    CHECK(r.add(reader, self, &bad_key, why) == ANVIL_ERROR_WRONG_KIND);
    anvil_script::Caller main{true, "chisel", true, false};
    CHECK(r.add(main, self, &bad_key, why) == ANVIL_ERROR_WRONG_PHASE);
    CHECK(r.add(gameplay, self, &bad_key, why) == ANVIL_ERROR_INVALID_ARGUMENT);
    AnvilScriptEffect flagged = e;
    flagged.flags = 1;
    CHECK(r.add(gameplay, self, &flagged, why) == ANVIL_ERROR_UNSUPPORTED);
    CHECK((r.add(gameplay, self, &e, why) == ANVIL_OK && r.size() == 1));
    CHECK(r.add(gameplay, self, &e, why) == ANVIL_ERROR_ALREADY_EXISTS);
    CHECK((r.find("chisel_set_terrain") == 0 && r.find("CHISEL_Set_Terrain") == 0));
    CHECK((r.find("chisel_set_terrain2") == -1 && r.find("chisel_set_terrai") == -1 && r.find("add_treasury") == -1));
    r.close();
    AnvilScriptEffect late = e;
    late.key = "chisel_reset_terrain";
    CHECK((r.add(gameplay, self, &late, why) == ANVIL_ERROR_WRONG_PHASE && r.size() == 1));
}

TEST_CASE("script registry: a block effect needs the flag the service version takes", "[script_tests]") {
    anvil_script::Registry r;
    const auto* self = reinterpret_cast<const AnvilPlugin*>(0x1000);
    anvil_script::Caller gameplay{true, "chisel", true, true};
    std::string why;
    AnvilScriptEffect block{sizeof(block), ANVIL_SCRIPT_EFFECT_BLOCK, "chisel_shape", noop_execute, nullptr, nullptr};
    // Version 1 takes no flag, and says what a block needs.
    CHECK((r.add(gameplay, self, &block, why) == ANVIL_ERROR_UNSUPPORTED && why.find("version 2") != std::string::npos));
    // Version 2 takes the flags it knows.
    AnvilScriptEffect unknown = block;
    unknown.flags = ANVIL_SCRIPT_EFFECT_BLOCK | 0x2u;
    CHECK((r.add(gameplay, self, &unknown, why, ANVIL_SCRIPT_EFFECT_BLOCK) == ANVIL_ERROR_UNSUPPORTED && r.size() == 0));
    CHECK((r.add(gameplay, self, &block, why, ANVIL_SCRIPT_EFFECT_BLOCK) == ANVIL_OK && r.entry(0).block));
    AnvilScriptEffect plain{sizeof(plain), 0, "chisel_set_terrain", noop_execute, nullptr, nullptr};
    CHECK((r.add(gameplay, self, &plain, why, ANVIL_SCRIPT_EFFECT_BLOCK) == ANVIL_OK && !r.entry(1).block));
}

TEST_CASE("script registry: describe and context only when the size covers them", "[script_tests]") {
    anvil_script::Registry r;
    const auto* self = reinterpret_cast<const AnvilPlugin*>(0x1000);
    int context = 0;
    AnvilScriptEffect e{offsetof(AnvilScriptEffect, describe), 0, "chisel_a", noop_execute,
                        reinterpret_cast<AnvilScriptDescribe>(&noop_execute), &context};
    std::string why;
    CHECK(r.add({true, "chisel", true, true}, self, &e, why) == ANVIL_OK);
    CHECK((r.entry(0).describe == nullptr && r.entry(0).context == nullptr && r.entry(0).owner == self));
}

TEST_CASE("script registry: at most 256 keys", "[script_tests]") {
    anvil_script::Registry r;
    const auto* self = reinterpret_cast<const AnvilPlugin*>(0x1000);
    std::string why;
    std::vector<std::string> keys;
    for (int i = 0; i <= 256; ++i) keys.push_back("chisel_k" + std::to_string(i));
    AnvilResult last = ANVIL_OK;
    for (const auto& k : keys) {
        AnvilScriptEffect e{sizeof(e), 0, k.c_str(), noop_execute, nullptr, nullptr};
        last = r.add({true, "chisel", true, true}, self, &e, why);
    }
    CHECK((last == ANVIL_ERROR_OUT_OF_MEMORY && r.size() == 256 && r.find("chisel_k255") == 255));
}


// ---- the Day end on its own ---------------------------------------------------------

// The game's hours for a date: 365-day years from 1 January -5000.
std::int32_t hours_of(int year, int month, int day) {
    static const int kMonthDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int day_of_year = day - 1;
    for (int m = 1; m < month; ++m) day_of_year += kMonthDays[m - 1];
    return static_cast<std::int32_t>((static_cast<std::int64_t>(year) * 365 + day_of_year) * 24 + 43'800'000);
}

void noop_day(void*, const AnvilScriptDay*) {}

TEST_CASE("day end: the date and the flags of a month and a year", "[script_tests]") {
    AnvilScriptDay d = anvil_script::decode_day(hours_of(1445, 1, 1));
    CHECK((d.size == sizeof(AnvilScriptDay) && d.year == 1445 && d.month == 1 && d.day == 1 &&
          d.flags == (ANVIL_SCRIPT_DAY_NEW_MONTH | ANVIL_SCRIPT_DAY_NEW_YEAR)));
    d = anvil_script::decode_day(hours_of(1719, 3, 17));
    CHECK((d.year == 1719 && d.month == 3 && d.day == 17 && d.flags == 0));
    d = anvil_script::decode_day(hours_of(1444, 2, 1));
    CHECK((d.month == 2 && d.day == 1 && d.flags == ANVIL_SCRIPT_DAY_NEW_MONTH));
    d = anvil_script::decode_day(hours_of(1444, 12, 31));
    CHECK((d.month == 12 && d.day == 31 && d.flags == 0));
    // The game's "unset" date (43808760) still decodes: 1 January of year 1.
    d = anvil_script::decode_day(43'808'760);
    CHECK((d.year == 1 && d.month == 1 && d.day == 1));
}

TEST_CASE("day end: the checks come in the spec's order, and the list closes", "[script_tests]") {
    anvil_script::DayEndList l;
    const auto* self = reinterpret_cast<const AnvilPlugin*>(0x1000);
    std::string why;
    CHECK(l.add(false, true, self, noop_day, nullptr, why) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK(l.add(true, true, nullptr, noop_day, nullptr, why) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK(l.add(true, false, self, nullptr, nullptr, why) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK(l.add(true, false, self, noop_day, nullptr, why) == ANVIL_ERROR_WRONG_KIND);
    int context = 0;
    CHECK((l.add(true, true, self, noop_day, &context, why) == ANVIL_OK && l.size() == 1));
    CHECK((l.entry(0).owner == self && l.entry(0).context == &context));
    l.close();
    CHECK((l.add(true, true, self, noop_day, nullptr, why) == ANVIL_ERROR_WRONG_PHASE && l.size() == 1));
    CHECK(l.add(true, false, self, noop_day, nullptr, why) == ANVIL_ERROR_WRONG_KIND);
}

TEST_CASE("day end: at most 64 subscriptions", "[script_tests]") {
    anvil_script::DayEndList l;
    const auto* self = reinterpret_cast<const AnvilPlugin*>(0x1000);
    std::string why;
    AnvilResult last = ANVIL_OK;
    for (int i = 0; i <= 64; ++i) last = l.add(true, true, self, noop_day, nullptr, why);
    CHECK((last == ANVIL_ERROR_OUT_OF_MEMORY && l.size() == 64));
}


// ---- has_dlc's table on its own --------------------------------------------------

anvil_test::Sequence gate_tests_sequence() {
    using anvil_script::gate_id;
    co_yield "has_dlc gate: a name is anvil: and a plugin id";
    anvil_test::guarded([] {
        CHECK((gate_id("anvil:chisel") == "chisel" && gate_id("anvil:anvil-map") == "anvil-map" &&
              gate_id("anvil:a_b9") == "a_b9"));
        CHECK((gate_id("Conquest of Paradise").empty() && gate_id("anvil:").empty() && gate_id("Anvil:chisel").empty() &&
              gate_id("anvil:Chisel").empty() && gate_id("anvil:chi sel").empty() && gate_id("anvil: chisel").empty() &&
              gate_id("xanvil:chisel").empty()));
        CHECK((gate_id("anvil:" + std::string(64, 'a')).size() == 64 && gate_id("anvil:" + std::string(65, 'a')).empty()));
    });
    co_yield "has_dlc gate: false until a single-player session, then the active plugins";
    anvil_test::guarded([] {
        anvil_script::GateTable t;
        const int chisel = t.intern("chisel"), map = t.intern("anvil-map");
        CHECK((chisel == 0 && map == 1 && t.intern("chisel") == 0 && t.size() == 2 && t.parsed(0) == 2));
        CHECK((!t.answer(chisel) && !t.answer(map) && !t.answer(2) && !t.answer(-1)));
        t.update(true, {"chisel", "mei"});
        CHECK((t.answer(chisel) && !t.answer(map)));
        const int mei = t.intern("mei");  // first seen in a session: answered as of the last update
        CHECK((mei == 2 && t.answer(mei) && t.id(mei) == "mei"));
        t.update(false, {"chisel", "mei"});  // multiplayer, or the menu
        CHECK((!t.answer(chisel) && !t.answer(mei)));
    });
    co_yield "has_dlc gate: closed while a session is put in, until the next session event (G5, #545)";
    anvil_test::guarded([] {
        anvil_script::GateTable t;
        const int chisel = t.intern("chisel");
        t.update(true, {"chisel", "mei"});
        CHECK((t.answer(chisel) && !t.closed() && t.closed_answers() == 0));
        t.close();  // a save loads from the running session
        CHECK((t.closed() && !t.answer(chisel) && !t.answer(chisel) && t.closed_answers() == 2));
        t.close();  // the game calls it several times per load
        const int mei = t.intern("mei");  // parsed while closed: no as well
        CHECK((mei == 1 && !t.answer(mei) && t.closed_answers() == 3));
        t.update(true, {"chisel", "mei"});  // the new session's event
        CHECK((!t.closed() && t.answer(chisel) && t.answer(mei) && t.closed_answers() == 0));
        t.close();
        t.update(false, {});  // a multiplayer session, or the menu
        CHECK((!t.closed() && !t.answer(chisel) && t.closed_answers() == 0));
    });
    co_yield "has_dlc gate: at most 256 names";
    anvil_test::guarded([] {
        anvil_script::GateTable t;
        for (std::size_t i = 0; i < anvil_script::kMaxGates; ++i) CHECK(t.intern("p" + std::to_string(i)) == static_cast<int>(i));
        CHECK((t.intern("one-more") == -1 && t.size() == anvil_script::kMaxGates));
    });
    co_return 0;
}

ANVIL_SEQUENCE(gate_tests_steps, gate_tests_sequence(),
    "has_dlc gate: a name is anvil: and a plugin id",
    "has_dlc gate: false until a single-player session, then the active plugins",
    "has_dlc gate: closed while a session is put in, until the next session event (G5, #545)",
    "has_dlc gate: at most 256 names");
TEST_CASE("has_dlc gate: a name is anvil: and a plugin id", "[script_tests]") { gate_tests_steps.step("has_dlc gate: a name is anvil: and a plugin id"); }
TEST_CASE("has_dlc gate: false until a single-player session, then the active plugins", "[script_tests]") { gate_tests_steps.step("has_dlc gate: false until a single-player session, then the active plugins"); }
TEST_CASE("has_dlc gate: closed while a session is put in, until the next session event (G5, #545)", "[script_tests]") { gate_tests_steps.step("has_dlc gate: closed while a session is put in, until the next session event (G5, #545)"); }
TEST_CASE("has_dlc gate: at most 256 names", "[script_tests]") { gate_tests_steps.step("has_dlc gate: at most 256 names"); }


// ---- a mod's scripted effects: the checks, the callback, the seed, the table ------

anvil_test::Sequence scripted_tests_sequence() {
    using namespace anvil_script;
    auto* chisel = reinterpret_cast<AnvilPlugin*>(0x10);
    auto* late = reinterpret_cast<AnvilPlugin*>(0x30);

    co_yield "scripted effects: a name, an argument and a tag";
    anvil_test::guarded([] {
        CHECK((valid_effect_name("chisel_add_base_tax") && valid_effect_name("a.b-c_1") &&
              valid_effect_name(std::string(63, 'a'))));
        CHECK((!valid_effect_name("") && !valid_effect_name(std::string(64, 'a')) && !valid_effect_name("a b") &&
              !valid_effect_name("a{") && !valid_effect_name("a=b") && !valid_effect_name("$a$")));
        CHECK((valid_argument_name("AMOUNT") && valid_argument_name("who_2") && !valid_argument_name("") &&
              !valid_argument_name("A-B") && !valid_argument_name("A.B") && !valid_argument_name("$A$") &&
              !valid_argument_name(std::string(64, 'A'))));
        CHECK((valid_argument_value("2") && valid_argument_value("-0.5") && valid_argument_value("ROOT") &&
              valid_argument_value("event_target:hello") && valid_argument_value("@size") &&
              valid_argument_value(std::string(255, '1')) && !valid_argument_value(std::string(256, '1'))));
        // Nothing that could close the block the value is put into, start a
        // comment or a string, or name another argument.
        for (const char* bad : {"", "a b", "{", "}", "2 }", "#", "\"x\"", "$X$", "a=b", "a\nb", "a\tb"}) {
            CHECK(!valid_argument_value(bad));
        }
        CHECK((valid_tag("RUS") && valid_tag("C12") && !valid_tag("rus") && !valid_tag("RU") && !valid_tag("RUSS") &&
              !valid_tag("R-S") && !valid_tag("")));
    });

    co_yield "scripted effects: the checks of a run come in the header's order";
    anvil_test::guarded([&] {
        const AnvilScriptArgument amount[] = {{"AMOUNT", "2"}};
        AnvilScriptRun good{};
        good.size = sizeof good;
        good.effect = "chisel_add";
        good.arguments = amount;
        good.argument_count = 1;
        good.province = 295;
        Frame frame;
        frame.owner = chisel;
        frame.callback = Callback::Execute;
        RunRequest out;
        std::string why;
        const auto check = [&](const AnvilScriptRun& r, Frame* f, bool known = true, bool gameplay = true) {
            return check_run(known, gameplay, chisel, &r, f, out, why);
        };

        // What the call itself must be, before who calls and where.
        CHECK(check_run(true, true, nullptr, &good, &frame, out, why) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(check_run(true, true, chisel, nullptr, &frame, out, why) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(check(good, nullptr, false, false) == ANVIL_ERROR_INVALID_ARGUMENT);  // a caller the core does not know
        AnvilScriptRun bad = good;
        bad.size = offsetof(AnvilScriptRun, country);
        CHECK(check(bad, nullptr, true, false) == ANVIL_ERROR_INVALID_ARGUMENT);
        bad = good;
        bad.effect = nullptr;
        CHECK(check(bad, &frame) == ANVIL_ERROR_INVALID_ARGUMENT);
        bad = good;
        bad.arguments = nullptr;
        CHECK(check(bad, &frame) == ANVIL_ERROR_INVALID_ARGUMENT);

        // Who: a gameplay plugin. Where: its own Day end or execute.
        CHECK(check(good, nullptr, true, false) == ANVIL_ERROR_WRONG_KIND);
        const std::vector<AnvilScriptArgument> many(17, AnvilScriptArgument{"not a name", "{"});
        AnvilScriptRun crowded = good;
        crowded.arguments = many.data();
        crowded.argument_count = 17;
        CHECK(check(crowded, nullptr) == ANVIL_ERROR_WRONG_PHASE);
        Frame of_another = frame;
        of_another.owner = late;
        CHECK(check(good, &of_another) == ANVIL_ERROR_WRONG_PHASE);
        Frame describing = frame;
        describing.callback = Callback::Describe;
        CHECK(check(good, &describing) == ANVIL_ERROR_WRONG_PHASE);

        // The limits, before the texts are read.
        CHECK(check(crowded, &frame) == ANVIL_ERROR_LIMIT);
        Frame deep = frame;
        deep.depth = kMaxRunDepth;
        bad = good;
        bad.effect = "not a name";
        CHECK(check(bad, &deep) == ANVIL_ERROR_LIMIT);
        deep.depth = kMaxRunDepth - 1;
        CHECK((check(good, &deep) == ANVIL_OK && deep.runs == 1));

        // The texts and the target.
        CHECK(check(bad, &frame) == ANVIL_ERROR_INVALID_ARGUMENT);
        for (const AnvilScriptArgument wrong : {AnvilScriptArgument{"A-B", "2"}, AnvilScriptArgument{"AMOUNT", "2 }"},
                                                AnvilScriptArgument{nullptr, "2"}, AnvilScriptArgument{"AMOUNT", nullptr},
                                                AnvilScriptArgument{"AMOUNT", ""}}) {
            bad = good;
            bad.arguments = &wrong;
            CHECK(check(bad, &frame) == ANVIL_ERROR_INVALID_ARGUMENT);
        }
        const AnvilScriptArgument twice[] = {{"AMOUNT", "2"}, {"OTHER", "x"}, {"AMOUNT", "3"}};
        bad = good;
        bad.arguments = twice;
        bad.argument_count = 3;
        CHECK((check(bad, &frame) == ANVIL_ERROR_INVALID_ARGUMENT && why == "the same argument twice"));
        bad = good;
        std::memcpy(bad.country, "RUS", 3);  // a province and a country
        CHECK(check(bad, &frame) == ANVIL_ERROR_INVALID_ARGUMENT);
        bad.province = 0;
        std::memcpy(bad.country, "rus", 3);
        CHECK(check(bad, &frame) == ANVIL_ERROR_INVALID_ARGUMENT);
        std::memcpy(bad.country, "RUSS", 4);  // no end in its four bytes
        CHECK(check(bad, &frame) == ANVIL_ERROR_INVALID_ARGUMENT);
        std::memset(bad.country, 0, sizeof bad.country);  // neither
        CHECK(check(bad, &frame) == ANVIL_ERROR_INVALID_ARGUMENT);
        bad.province = -1;
        CHECK(check(bad, &frame) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(frame.runs == 0);  // a refused run is not counted

        // A run that passes: the request, the key of what the game builds for it, and the count.
        CHECK((check(good, &frame) == ANVIL_OK && frame.runs == 1));
        CHECK((out.effect == "chisel_add" && out.province == 295 && out.country[0] == '\0' &&
              out.arguments.size() == 1 && out.arguments[0].first == "AMOUNT" && out.arguments[0].second == "2"));
        CHECK(out.key == "chisel_add\x1f" "AMOUNT=2");
        AnvilScriptRun plain{};
        plain.size = sizeof plain;
        plain.effect = "chisel_plain";
        std::memcpy(plain.country, "RUS", 3);
        CHECK((check(plain, &frame) == ANVIL_OK && frame.runs == 2));
        CHECK((out.key == "chisel_plain" && out.arguments.empty() && out.province == 0 &&
              std::string(out.country) == "RUS"));
    });

    co_yield "scripted effects: the callback a thread is in, and the runs open around it";
    anvil_test::guarded([&] {
        CHECK((current_frame() == nullptr && open_runs() == 0));
        {
            const InCallback outer(chisel, Callback::DayEnd, 11);
            Frame* day = current_frame();
            CHECK((day != nullptr && day->owner == chisel && day->callback == Callback::DayEnd && day->seed == 11 &&
                  day->depth == 0 && day->runs == 0 && day->outer == nullptr));
            // No other thread is in it.
            Frame* elsewhere = day;
            std::thread([&] { elsewhere = current_frame(); }).join();
            CHECK(elsewhere == nullptr);
            {
                // A run, and inside it the game executes another plugin's effect.
                const InRun open;
                CHECK(open_runs() == 1);
                const InCallback inner(late, Callback::Execute, 12);
                Frame* execute = current_frame();
                CHECK((execute != day && execute->owner == late && execute->depth == 1 && execute->outer == day));
            }
            CHECK((current_frame() == day && open_runs() == 0));
        }
        CHECK(current_frame() == nullptr);
    });

    co_yield "scripted effects: a run's seed comes from the callback, the run's place and its target";
    anvil_test::guarded([&] {
        CHECK((day_seed(hours_of(1444, 11, 11)) == day_seed(hours_of(1444, 11, 11)) &&
              day_seed(hours_of(1444, 11, 11)) != day_seed(hours_of(1444, 11, 12))));
        std::set<std::uint32_t> seeds;
        for (std::uint32_t place = 0; place < 64; ++place) {
            for (int province : {0, 1, 295, 4000}) {
                const std::uint32_t seed = run_seed(1234, place, province, province == 0 ? "RUS" : "");
                CHECK(static_cast<int>(seed) >= 0);  // the game takes it as an int
                seeds.insert(seed);
            }
        }
        CHECK(seeds.size() == 256);
        CHECK((run_seed(1, 0, 0, "RUS") != run_seed(1, 0, 0, "SWE") && run_seed(1, 0, 295, "") != run_seed(2, 0, 295, "")));

        // Two machines in the same callback of the same day ask for the same runs: the same seeds.
        AnvilScriptRun plain{};
        plain.size = sizeof plain;
        plain.effect = "chisel_plain";
        std::memcpy(plain.country, "RUS", 3);
        const auto seeds_of = [&](std::uint32_t callback_seed) {
            Frame frame;
            frame.owner = chisel;
            frame.callback = Callback::DayEnd;
            frame.seed = callback_seed;
            std::vector<std::uint32_t> list;
            for (int i = 0; i < 3; ++i) {
                RunRequest out;
                std::string why;
                CHECK(check_run(true, true, chisel, &plain, &frame, out, why) == ANVIL_OK);
                list.push_back(out.seed);
            }
            return list;
        };
        const auto here = seeds_of(day_seed(hours_of(1500, 6, 1))), there = seeds_of(day_seed(hours_of(1500, 6, 1)));
        CHECK((here == there && here[0] != here[1] && here[1] != here[2]));
        CHECK(here != seeds_of(day_seed(hours_of(1500, 6, 2))));
    });

    co_yield "scripted effects: built effects are kept; the one unused longest goes, one in use stays";
    anvil_test::guarded([] {
        BuiltTable table(2);
        int a = 0, b = 0, c = 0, d = 0;
        void* evicted = &d;
        CHECK(table.acquire("a") == nullptr);
        CHECK((table.add("a", &a, evicted) && evicted == nullptr && table.size() == 1));
        CHECK((!table.add("a", &b, evicted) && evicted == nullptr));  // the key is there
        CHECK((table.add("b", &b, evicted) && evicted == nullptr));
        // A new effect is in use until released: both are, so there is no room and nothing goes.
        CHECK((!table.add("c", &c, evicted) && evicted == nullptr && table.size() == 2));
        table.release("a");
        table.release("b");
        // "a" was used after "b": "b" goes.
        CHECK(table.acquire("a") == &a);
        table.release("a");
        CHECK((table.add("c", &c, evicted) && evicted == &b && table.size() == 2));
        CHECK((table.acquire("b") == nullptr && table.acquire("c") == &c));
        // "c" is in use, twice; "a" is not.
        CHECK((table.add("d", &d, evicted) && evicted == &a && table.size() == 2));
        table.release("missing");  // nothing to release
        CHECK((table.acquire("c") == &c && table.acquire("d") == &d));
    });
    co_return 0;
}

ANVIL_SEQUENCE(scripted_tests_steps, scripted_tests_sequence(),
    "scripted effects: a name, an argument and a tag",
    "scripted effects: the checks of a run come in the header's order",
    "scripted effects: the callback a thread is in, and the runs open around it",
    "scripted effects: a run's seed comes from the callback, the run's place and its target",
    "scripted effects: built effects are kept; the one unused longest goes, one in use stays");
TEST_CASE("scripted effects: a name, an argument and a tag", "[script_tests]") { scripted_tests_steps.step("scripted effects: a name, an argument and a tag"); }
TEST_CASE("scripted effects: the checks of a run come in the header's order", "[script_tests]") { scripted_tests_steps.step("scripted effects: the checks of a run come in the header's order"); }
TEST_CASE("scripted effects: the callback a thread is in, and the runs open around it", "[script_tests]") { scripted_tests_steps.step("scripted effects: the callback a thread is in, and the runs open around it"); }
TEST_CASE("scripted effects: a run's seed comes from the callback, the run's place and its target", "[script_tests]") { scripted_tests_steps.step("scripted effects: a run's seed comes from the callback, the run's place and its target"); }
TEST_CASE("scripted effects: built effects are kept; the one unused longest goes, one in use stays", "[script_tests]") { scripted_tests_steps.step("scripted effects: built effects are kept; the one unused longest goes, one in use stays"); }


// ---- the plugin end to end ------------------------------------------------------

// An MSVC std::string as eu4.exe lays it out.
struct GameString {
    union {
        char buffer[16];
        char* pointer;
    };
    std::uint64_t size;
    std::uint64_t capacity;

    std::string text() const { return std::string(capacity > 15 ? pointer : buffer, size); }
};
static_assert(sizeof(GameString) == 32);

// A token of the script reader: the lexer's id, then the text.
struct Token {
    int id = 0;
    char text[0x204] = {};
};
// The script reader as far as the plugin reads it: the key's token at +0x30, the value's at +0x440.
struct Reader {
    std::uint8_t head[0x30] = {};
    Token lhs;
    std::uint8_t op[0x208] = {};
    Token rhs;
};
static_assert(offsetof(Reader, lhs) == 0x30 && offsetof(Reader, rhs) == 0x440);

// An effect: vtable, the children vector at +0x10, the token at +0x28.
struct FakeEffect {
    const void* vtable = nullptr;
    std::uint8_t type[8] = {};
    void** begin = nullptr;
    void** end = nullptr;
    void** cap = nullptr;
    int token = -1;
    std::uint8_t rest[0xC] = {};
};
static_assert(sizeof(FakeEffect) == 0x38 && offsetof(FakeEffect, begin) == 0x10 && offsetof(FakeEffect, token) == 0x28);

// A script scope as the plugin reads it: the province at +0x28, the country's
// tag at +0x2C and an override tag at +0x44 (a tag, valid at +7).
struct FakeScope {
    std::uint8_t head[0x28] = {};
    int province = 0;
    char tag[8] = {};
    std::uint8_t mid[0x10] = {};
    char override_tag[8] = {};
    FakeScope(int p, const char* t, const char* o = nullptr) : province(p) {
        if (t) {
            std::memcpy(tag, t, 3);
            tag[7] = 1;
        }
        if (o) {
            std::memcpy(override_tag, o, 3);
            override_tag[7] = 1;
        }
    }
};
static_assert(offsetof(FakeScope, province) == 0x28 && offsetof(FakeScope, tag) == 0x2C &&
              offsetof(FakeScope, override_tag) == 0x44);

// What the stand-ins of the game got.
std::vector<std::string> g_read_keys;       // effect_read_member reached the game
int g_ctors = 0, g_dtors = 0, g_grows = 0, g_base_descs = 0;
std::vector<std::string> g_strings;         // cstring_from_text
std::uintptr_t g_vtable_address = 0;

void fake_read_member(void*, void* reader, int) {
    g_read_keys.push_back(static_cast<Reader*>(reader)->lhs.text);
}
void* fake_ctor(void* effect) {
    ++g_ctors;
    auto* e = static_cast<FakeEffect*>(effect);
    e->vtable = reinterpret_cast<const void*>(g_vtable_address);
    e->token = -1;
    return effect;
}
void fake_dtor(void*) { ++g_dtors; }
void fake_grow(void*, void**) { ++g_grows; }
// array_append(array, item): the item at the end, or the growth path when the array is full.
void fake_append(void* array, void** item) {
    auto** slots = static_cast<void***>(array);
    if (slots[1] == slots[2]) return fake_grow(array, item);
    *slots[1] = *item;
    ++slots[1];
}
void* fake_cstring(void* string, const char* text) {
    g_strings.push_back(text);
    auto* s = static_cast<GameString*>(string);
    const std::size_t n = std::strlen(text);
    s->size = n;
    if (n < 16) {
        std::memcpy(s->buffer, text, n + 1);
        s->capacity = 15;
    } else {
        s->pointer = static_cast<char*>(std::malloc(n + 1));
        std::memcpy(s->pointer, text, n + 1);
        s->capacity = n;
    }
    return string;
}
void* fake_base_get_desc(void*, void* out, void*, void* prefix, int, bool) {
    ++g_base_descs;
    static_cast<GameString*>(prefix)->size = 0xDEAD;  // freed by the callee
    auto* s = static_cast<GameString*>(out);
    std::memset(s, 0, sizeof(*s));
    s->capacity = 15;
    return out;
}
void fake_slot() {}

// ---- stand-ins for the game's triggers (docs/adr/0020-game-triggers.md)
//
// The file in memory keeps its data at +0x40 and the size at +0x50, as the
// game's constructor does; the text lexer its file at +8; the reader its
// fault flag at +0x20, its lexer at +0x28 and whether it owns the lexer at
// +0x680. A root trigger's children are what the trigger member reader (the
// readable part's slot 4) got; the AND block's evaluation reads three made-up
// keys: `province = N`, `tag = XXX` (the scope's country) and `root = XXX`
// (ROOT's, which the stand-ins keep at +0x60 of a scope).
struct FakeRoot {
    std::vector<std::pair<std::string, std::string>> children;
};
std::map<void*, FakeRoot> g_roots;
// anvil-game as the trigger tests set it: the game ready, the thread its main
// one, and the world's province limit (0 where it does not answer).
int g_game_ready = 1;
bool g_off_main_thread = false;
std::int32_t g_province_limit = 5000;
int g_root_ctors = 0, g_root_dtors = 0, g_file_dtors = 0, g_lexer_dtors = 0, g_reader_dtors = 0;
int g_string_frees = 0, g_evaluated = 0, g_subscopes = 0, g_roots_validated = 0;
std::vector<std::string> g_reader_names, g_file_texts;
std::vector<unsigned> g_trigger_dtor_flags;
std::uintptr_t g_root_vtable_address = 0, g_persistent_vtable_address = 0, g_file_vtable_address = 0,
               g_lexer_vtable_address = 0;

void* fake_memory_file_ctor(void* file, const void* data, int size, int type, int mode, bool own) {
    CHECK((type == 1 && mode == 0 && !own));
    auto* bytes = static_cast<std::uint8_t*>(file);
    std::memcpy(bytes, &g_file_vtable_address, sizeof g_file_vtable_address);
    std::memcpy(bytes + 0x40, &data, sizeof data);
    std::memcpy(bytes + 0x50, &size, sizeof size);
    g_file_texts.emplace_back(static_cast<const char*>(data), static_cast<std::size_t>(size));
    return file;
}
void* fake_text_lexer_ctor(void* lexer, void* file, bool own_file) {
    CHECK(!own_file);
    std::memcpy(lexer, &g_lexer_vtable_address, sizeof g_lexer_vtable_address);
    std::memcpy(static_cast<std::uint8_t*>(lexer) + 8, &file, sizeof file);
    return lexer;
}
void* fake_reader_ctor(void* reader, void* lexer, const void* name, bool own_lexer) {
    auto* bytes = static_cast<std::uint8_t*>(reader);
    bytes[0x20] = 0;
    std::memcpy(bytes + 0x28, &lexer, sizeof lexer);
    const std::uint32_t own = own_lexer ? 1 : 0;
    std::memcpy(bytes + 0x680, &own, sizeof own);
    g_reader_names.push_back(static_cast<const GameString*>(name)->text());
    return reader;
}
void fake_reader_dtor(void* reader) {
    ++g_reader_dtors;
    std::uint32_t own = 1;
    std::memcpy(&own, static_cast<const std::uint8_t*>(reader) + 0x680, sizeof own);
    CHECK(own == 0);
}
void fake_string_free(void* string) {
    ++g_string_frees;
    auto* s = static_cast<GameString*>(string);
    if (s->capacity > 15) std::free(s->pointer);
    std::memset(s, 0, sizeof(GameString));
    s->capacity = 15;
}
void* fake_trigger_root_ctor(void* root) {
    ++g_root_ctors;
    std::memcpy(root, &g_root_vtable_address, sizeof g_root_vtable_address);
    std::memcpy(static_cast<std::uint8_t*>(root) + 0x38, &g_persistent_vtable_address, sizeof g_persistent_vtable_address);
    g_roots[root] = {};
    return root;
}
void fake_trigger_member(void* persistent, void* reader, int) {
    void* root = static_cast<std::uint8_t*>(persistent) - 0x38;
    const auto* r = static_cast<const Reader*>(reader);
    g_roots[root].children.emplace_back(r->lhs.text, r->rhs.text);
}
bool fake_root_validate(void* root) {
    ++g_roots_validated;
    for (const auto& child : g_roots[root].children) {
        if (child.first == "refuse") return false;
    }
    return true;
}
void* fake_root_dtor(void* root, unsigned flags) {
    ++g_root_dtors;
    g_trigger_dtor_flags.push_back(flags);
    g_roots.erase(root);
    return root;
}
void* fake_file_dtor(void* file, unsigned flags) {
    ++g_file_dtors;
    g_trigger_dtor_flags.push_back(flags);
    return file;
}
void* fake_lexer_dtor(void* lexer, unsigned flags) {
    ++g_lexer_dtors;
    g_trigger_dtor_flags.push_back(flags);
    return lexer;
}
// subscope_ctor(scope, type, parent): no province, the tag --- and the parent's ROOT.
void* fake_subscope_ctor(void* scope, int type, void* parent) {
    CHECK(type == 0);
    ++g_subscopes;
    auto* bytes = static_cast<std::uint8_t*>(scope);
    const int none = 0;
    const char no_tag[8] = {'-', '-', '-'};
    std::memcpy(bytes + 0x28, &none, sizeof none);
    std::memcpy(bytes + 0x2C, no_tag, sizeof no_tag);
    std::memcpy(bytes + 0x60, static_cast<const std::uint8_t*>(parent) + 0x60, 8);
    return scope;
}
bool fake_and_evaluate(void* root, void* scope) {
    ++g_evaluated;
    const auto* bytes = static_cast<const std::uint8_t*>(scope);
    int province = 0;
    std::memcpy(&province, bytes + 0x28, sizeof province);
    const auto tag_at = [&](std::size_t offset) {
        char tag[8];
        std::memcpy(tag, bytes + offset, sizeof tag);
        return tag[7] != 0 ? std::string(tag, 3) : std::string("---");
    };
    for (const auto& [name, value] : g_roots[root].children) {
        if (name == "province" && std::to_string(province) != value) return false;
        if (name == "tag" && tag_at(0x2C) != value) return false;
        if (name == "root" && tag_at(0x60) != value) return false;
    }
    return true;
}

// The statements of a trigger reader's file, `name = value` each; anything
// else is a fault the reader reports (its flag at +0x20).
std::vector<std::pair<std::string, std::string>> trigger_statements(Reader& reader) {
    void* lexer = nullptr;
    std::memcpy(&lexer, reader.head + 0x28, sizeof lexer);
    void* file = nullptr;
    std::memcpy(&file, static_cast<const std::uint8_t*>(lexer) + 8, sizeof file);
    const char* data = nullptr;
    int size = 0;
    std::memcpy(&data, static_cast<const std::uint8_t*>(file) + 0x40, sizeof data);
    std::memcpy(&size, static_cast<const std::uint8_t*>(file) + 0x50, sizeof size);
    std::vector<std::string> words;
    std::string word;
    for (int i = 0; i <= size; ++i) {
        const char c = i < size ? data[i] : ' ';
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            if (!word.empty()) words.push_back(word);
            word.clear();
        } else {
            word += c;
        }
    }
    std::vector<std::pair<std::string, std::string>> statements;
    for (std::size_t i = 0; i < words.size(); i += 3) {
        if (i + 2 >= words.size() || words[i + 1] != "=") {
            reader.head[0x20] = 1;
            break;
        }
        statements.emplace_back(words[i], words[i + 2]);
    }
    return statements;
}

// The game's block reader (the effect vtable's slot 3): it gives each
// `name = value` of the block to the object's member reader (slot 4), with
// the name and the value in the reader's tokens. A value "{" stands for a
// nested block: its token is the lexer's opening brace.
std::vector<std::pair<std::string, std::string>> g_block_script;
int g_block_reads = 0, g_block_skips = 0;
void fake_read_block(void* object, void* reader) {
    ++g_block_reads;
    auto* r = static_cast<Reader*>(reader);
    // A reader of anvil-script.triggers has a lexer (+0x28): its file's statements.
    void* lexer = nullptr;
    std::memcpy(&lexer, r->head + 0x28, sizeof lexer);
    const auto script = lexer != nullptr ? trigger_statements(*r) : g_block_script;
    for (const auto& [name, value] : script) {
        std::snprintf(r->lhs.text, sizeof r->lhs.text, "%s", name.c_str());
        std::snprintf(r->rhs.text, sizeof r->rhs.text, "%s", value.c_str());
        r->rhs.id = value == "{" ? 3 : 0;
        auto* const* slots = *static_cast<void* const* const*>(object);
        reinterpret_cast<void (*)(void*, void*, int)>(slots[4])(object, reader, 0xF);
    }
}
// The game's reader past a nested block.
bool fake_skip_block(void*) {
    ++g_block_skips;
    return true;
}

// CGameState as far as the Day end reads it: the date at +0x1DD0.
struct FakeGameState {
    std::uint8_t head[0x1DD0] = {};
    std::int32_t date = 0;
};
static_assert(offsetof(FakeGameState, date) == 0x1DD0);
int g_days_run = 0;
std::function<void()> g_inside_day;  // runs inside the game's day
void fake_daily_tick(void* game_state) {
    ++g_days_run;
    static_cast<FakeGameState*>(game_state)->date += 24;
    if (g_inside_day) g_inside_day();
}

// A has_dlc trigger: vtable, the trigger base's fields, the DLC bits at +0x68, padding.
struct FakeDlcTrigger {
    const void* vtable = nullptr;
    std::uint8_t trigger[0x60] = {};
    std::uint32_t bits = 0;
    std::uint32_t padding = 0xCDCDCDCD;
};
static_assert(sizeof(FakeDlcTrigger) == 0x70 && offsetof(FakeDlcTrigger, bits) == 0x68);
std::uintptr_t g_dlc_vtable_address = 0;
std::vector<std::string> g_dlc_names;  // what reached the game's Assign
bool fake_has_dlc_assign(void* trigger, const void* token) {
    g_dlc_names.push_back(static_cast<const Token*>(token)->text);
    if (std::strcmp(static_cast<const Token*>(token)->text, "Art of War") == 0) static_cast<FakeDlcTrigger*>(trigger)->bits |= 8;
    return true;
}
bool fake_has_dlc_evaluate(void* trigger, void*) { return (static_cast<FakeDlcTrigger*>(trigger)->bits & 8) != 0; }
int g_set_session_calls = 0;
// set_session (0x756A30): stores the session at root+0x1E00.
void fake_set_session(void* root, void* session) {
    ++g_set_session_calls;
    std::memcpy(static_cast<std::uint8_t*>(root) + 0x1E00, &session, sizeof session);
}

// ---- stand-ins for the game's scripted effects (docs/adr/0018-scripted-effect-runs.md)

// A scripted effect's template: the game asks its vtable's slot 8 whether it is usable.
struct FakeTemplate {
    const void* vtable = nullptr;
    bool valid = false;
};
FakeTemplate g_template, g_null_template;   // the template of every known name, and of an unknown one
int g_templates_object = 0, g_countries_object = 0;
std::vector<std::string> g_scripted_names;  // what common/scripted_effects holds
std::vector<std::string> g_scripted_found;  // the names scripted_effect_find got
std::string g_scripted_last;                // the name the last usable template was found by

// What the stand-ins saw of one scripted effect object.
struct FakeScripted {
    std::string name;
    std::vector<std::pair<std::string, std::string>> arguments;
    int built = 0, validated = 0, executed = 0;
};
std::map<void*, FakeScripted> g_scripted;
int g_scripted_ctors = 0, g_scripted_dtors = 0;
std::vector<unsigned> g_scripted_dtor_flags;
std::uintptr_t g_scripted_vtable_address = 0;

// A scope the game's constructor made for a run.
struct ScopeMade {
    std::string tag;  // empty for the tag of no country
    int province = 0;
    int seed = 0;
};
std::vector<ScopeMade> g_scopes;
int g_scope_dtors = 0;
std::function<void(void* effect, void* scope)> g_inside_scripted;  // runs inside a scripted effect's execution

void* fake_templates() { return &g_templates_object; }
bool fake_template_valid(void* scripted_template) { return static_cast<FakeTemplate*>(scripted_template)->valid; }
// scripted_effect_find(templates, name): the game destroys the name it got by value.
void* fake_scripted_find(void* templates, void* name) {
    CHECK(templates == &g_templates_object);
    auto* s = static_cast<GameString*>(name);
    const std::string text = s->text();
    if (s->capacity > 15) std::free(s->pointer);
    g_scripted_found.push_back(text);
    if (!contains(g_scripted_names, text)) return &g_null_template;
    g_scripted_last = text;
    return &g_template;
}
void* fake_scripted_ctor(void* effect, void* scripted_template) {
    CHECK(scripted_template == &g_template);
    ++g_scripted_ctors;
    *static_cast<const void**>(effect) = reinterpret_cast<const void*>(g_scripted_vtable_address);
    g_scripted[effect] = FakeScripted{g_scripted_last, {}};
    return effect;
}
// argument_append(the array at effect + 0x58, pair): both strings are moved out of the pair.
void fake_argument_append(void* arguments, void* pair) {
    auto* strings = static_cast<GameString*>(pair);
    void* effect = static_cast<std::uint8_t*>(arguments) - 0x58;
    g_scripted[effect].arguments.emplace_back(strings[0].text(), strings[1].text());
    for (int i = 0; i < 2; ++i) {
        if (strings[i].capacity > 15) std::free(strings[i].pointer);
        std::memset(&strings[i], 0, sizeof(GameString));
        strings[i].capacity = 15;
    }
}
void fake_scripted_build(void* effect) { ++g_scripted[effect].built; }
void fake_validate(void* effect) { ++g_scripted[effect].validated; }
// scope_ctor(scope, tag, province, seed): the province at +0x28, the tag at +0x2C, the seed at +0x38.
void* fake_scope_ctor(void* scope, unsigned long long tag, int province, int seed) {
    auto* bytes = static_cast<std::uint8_t*>(scope);
    std::memcpy(bytes + 0x28, &province, sizeof province);
    std::memcpy(bytes + 0x2C, &tag, sizeof tag);
    std::memcpy(bytes + 0x38, &seed, sizeof seed);
    std::memcpy(bytes + 0x60, &tag, sizeof tag);  // ROOT is the scope itself
    char text[4] = {};
    if ((tag >> 56) != 0) std::memcpy(text, &tag, 3);
    g_scopes.push_back({text, province, seed});
    return scope;
}
void fake_scope_dtor(void*) { ++g_scope_dtors; }
// country_tag_find(countries, tag, text, exact): the tag with its valid byte (+7), or "---" without it.
void* fake_country_tag_find(void* countries, void* tag, const char* text, bool exact) {
    CHECK((countries == &g_countries_object && exact));
    char out[8] = {'-', '-', '-'};
    if (std::strcmp(text, "RUS") == 0 || std::strcmp(text, "SWE") == 0) {
        std::memcpy(out, text, 3);
        out[7] = 1;
    }
    std::memcpy(tag, out, sizeof out);
    return tag;
}
void fake_scripted_execute(void* effect, void* scope, int) {
    ++g_scripted[effect].executed;
    if (g_inside_scripted) g_inside_scripted(effect, scope);
}
void* fake_scripted_dtor(void* effect, unsigned flags) {
    ++g_scripted_dtors;
    g_scripted_dtor_flags.push_back(flags);
    return effect;
}

// eu4.exe's size and sections (Steam), reserved; pages are committed only
// where the symbols of anvil-script lie.
struct FakeEu4 {
    static constexpr uint32_t kSize = 0x25E0000;
    static constexpr uint32_t kVtable = 0x1C9E548;
    static constexpr uint32_t kDlcVtable = 0x1D172B0;
    static constexpr uint32_t kScriptedVtable = 0x1C9E700;  // a scripted effect's vtable
    static constexpr uint32_t kTemplateVtable = 0x1C9E800;  // a scripted effect template's
    static constexpr uint32_t kCountries = 0x1FB1000;       // the country database's instance pointer
    static constexpr uint32_t kRootVtable = 0x1C9E900;      // the root trigger's
    static constexpr uint32_t kPersistentVtable = 0x1C9EA00;  // its readable part's
    static constexpr uint32_t kFileVtable = 0x1C9EB00;      // the file in memory's
    static constexpr uint32_t kLexerVtable = 0x1C9EC00;     // the text lexer's
    uint8_t* base = nullptr;

    // `known_effect_vtable` false: the effect vtable's member reader slot is
    // not the hooked function, as on a build whose vtable this plugin does not know.
    // `known_block_reader` false: its block reader slot is not the function the
    // plugin knows. `known_slots` false: the effect vtable's execute slot and the
    // has_dlc vtable's evaluate slot are other functions.
    explicit FakeEu4(bool known_effect_vtable = true, bool known_block_reader = true, bool known_slots = true) {
        base = static_cast<uint8_t*>(VirtualAlloc(nullptr, kSize, MEM_RESERVE, PAGE_NOACCESS));
        commit(0x0, PAGE_READWRITE);
        for (uint32_t page :
             {0xC9000u, 0x5DE000u, 0x5E0000u, 0x5E4000u, 0x5ED000u, 0x5EF000u, 0x623000u, 0x758000u, 0x1703000u,
              0xBB4000u, 0xCC5000u, 0x756000u, 0x94000u, 0x286000u, 0xACB000u, 0xACC000u, 0xB9D000u, 0xDD3000u,
              0xDD4000u, 0x1706000u, 0x170A000u, 0x8B000u, 0xB98000u, 0x171E000u, 0x170D000u, 0x1709000u,
              0x6F7000u, 0x95000u, 0x43E000u, 0xCC6000u})
            commit(page, PAGE_EXECUTE_READWRITE);
        commit(0x1C9E000, PAGE_READWRITE);
        commit(0x1D17000, PAGE_READWRITE);
        commit(kCountries, PAGE_READWRITE);
        write_headers();
        // The functions the plugin hooks or runs: after their declared bytes (laid
        // out by tests/synthetic_symbols.hpp when the plugin is added), jumps to
        // the stand-ins above. The sites in between are only read.
        jump(0x5DEC50 + 18, &fake_read_member);
        jump(0x5DE770 + 20, &fake_ctor);
        jump(0x5DE8D0 + 24, &fake_dtor);
        jump(0xC9F10 + 25, &fake_append);
        jump(0x1703550 + 24, &fake_cstring);
        jump(0x758430 + 29, &fake_daily_tick);
        // Code for the slots the plugin keeps: an empty function. The slots it
        // replaces or calls are the functions its symbols name: the deleting
        // destructor (0), the base description getter (13) and the execute (15),
        // each a jump after its declared bytes.
        jump(0x5ED200, &fake_slot);
        jump(0x5DE890 + 25, &fake_slot);
        jump(0x43EAF0 + 26, &fake_base_get_desc);
        jump(0x5ED800 + 21, &fake_slot);
        for (int i = 0; i < 19; ++i) put_pointer(kVtable + 8 * i, address(0x5ED200));
        put_pointer(kVtable, address(0x5DE890));
        if (known_slots) put_pointer(kVtable + 8 * 15, address(0x5ED800));
        if (known_effect_vtable) put_pointer(kVtable + 8 * 4, address(0x5DEC50));
        // The game's block reader (slot 3) and its reader past a nested block.
        jump(0x17068B0 + 81, &fake_read_block);
        jump(0x170A4E0 + 22, &fake_skip_block);
        if (known_block_reader) put_pointer(kVtable + 8 * 3, address(0x17068B0));
        put_pointer(kVtable + 8 * 13, address(0x43EAF0));
        g_vtable_address = address(kVtable);
        jump(0xCC5BA0 + 28, &fake_has_dlc_assign);
        jump(0x756A30 + 22, &fake_set_session);
        // The has_dlc trigger's vtable: slot 6 evaluates (has_dlc_evaluate, a
        // jump after its declared bytes), slot 7 is has_dlc_assign.
        jump(0xCC6140 + 22, &fake_has_dlc_evaluate);
        for (int i = 0; i < 16; ++i) put_pointer(kDlcVtable + 8 * i, address(0x5ED200));
        if (known_slots) put_pointer(kDlcVtable + 8 * 6, address(0xCC6140));
        put_pointer(kDlcVtable + 8 * 7, address(0xCC5BA0));
        g_dlc_vtable_address = address(kDlcVtable);
        // What a run of a scripted effect calls, in its order: the templates, one
        // by name, the effect's constructor, an argument, the build, the
        // validation, a country's tag, and a scope made and destroyed.
        jump(0xACB870 + 25, &fake_templates);
        jump(0xACC3C0 + 170, &fake_scripted_find);
        jump(0xDD3BF0 + 93, &fake_scripted_ctor);
        jump(0xB9DE40 + 203, &fake_argument_append);
        jump(0xDD47B0 + 42, &fake_scripted_build);
        jump(0x5EDDD0 + 62, &fake_validate);
        jump(0x286120 + 53, &fake_country_tag_find);
        jump(0x94590 + 185, &fake_scope_ctor);
        jump(0x947F0 + 38, &fake_scope_dtor);
        // The scripted effect's vtable (slot 0 destroys, slot 15 executes) and its
        // template's (slot 8 says whether it is usable).
        jump(0x5ED300, &fake_scripted_dtor);
        jump(0x5ED400, &fake_scripted_execute);
        jump(0x5ED500, &fake_template_valid);
        for (int i = 0; i < 19; ++i) put_pointer(kScriptedVtable + 8 * i, address(0x5ED200));
        put_pointer(kScriptedVtable, address(0x5ED300));
        put_pointer(kScriptedVtable + 8 * 15, address(0x5ED400));
        g_scripted_vtable_address = address(kScriptedVtable);
        for (int i = 0; i < 16; ++i) put_pointer(kTemplateVtable + 8 * i, address(0x5ED200));
        put_pointer(kTemplateVtable + 8 * 8, address(0x5ED500));
        g_template = {reinterpret_cast<const void*>(address(kTemplateVtable)), true};
        g_null_template = {reinterpret_cast<const void*>(address(kTemplateVtable)), false};
        put_pointer(kCountries, reinterpret_cast<uintptr_t>(&g_countries_object));
        // What a trigger's compile and evaluation call: the file in memory, the
        // text lexer, the reader (its jump at its start: a value of the reader's
        // constructor would not decode as a NOP), the root trigger, its
        // validation and evaluation, a sub-scope, a string freed.
        jump(0x171EB30 + 63, &fake_memory_file_ctor);
        jump(0x170DED0 + 33, &fake_text_lexer_ctor);
        jump(0x1709570, &fake_reader_ctor);
        jump(0x1709950 + 97, &fake_reader_dtor);
        jump(0x8B0F0 + 56, &fake_trigger_root_ctor);
        jump(0xB98A50 + 82, &fake_root_validate);
        jump(0xB98200 + 19, &fake_and_evaluate);
        jump(0x6F7140 + 70, &fake_subscope_ctor);
        jump(0x95660 + 94, &fake_string_free);
        // The root trigger's vtable (slot 0 destroys, 6 evaluates, 13 validates),
        // its readable part's (slot 3 the block reader, 4 the member reader), and
        // the file's and the lexer's (slot 0 destroys).
        jump(0x5ED600, &fake_root_dtor);
        jump(0x5ED700, &fake_trigger_member);
        jump(0x5EDA00, &fake_file_dtor);
        jump(0x5ED900, &fake_lexer_dtor);
        for (int i = 0; i < 16; ++i) {
            put_pointer(kRootVtable + 8 * i, address(0x5ED200));
            put_pointer(kPersistentVtable + 8 * i, address(0x5ED200));
            put_pointer(kFileVtable + 8 * i, address(0x5ED200));
            put_pointer(kLexerVtable + 8 * i, address(0x5ED200));
        }
        put_pointer(kRootVtable, address(0x5ED600));
        put_pointer(kRootVtable + 8 * 6, address(0xB98200));
        put_pointer(kRootVtable + 8 * 13, address(0xB98A50));
        put_pointer(kPersistentVtable + 8 * 3, address(0x17068B0));
        put_pointer(kPersistentVtable + 8 * 4, address(0x5ED700));
        put_pointer(kFileVtable, address(0x5EDA00));
        put_pointer(kLexerVtable, address(0x5ED900));
        g_root_vtable_address = address(kRootVtable);
        g_persistent_vtable_address = address(kPersistentVtable);
        g_file_vtable_address = address(kFileVtable);
        g_lexer_vtable_address = address(kLexerVtable);
    }
    ~FakeEu4() { VirtualFree(base, 0, MEM_RELEASE); }

    void commit(uint32_t page, DWORD protect) { VirtualAlloc(base + page, 0x1000, MEM_COMMIT, protect); }
    uintptr_t address(uint32_t rva) const { return reinterpret_cast<uintptr_t>(base) + rva; }
    void put(uint32_t rva, std::initializer_list<uint8_t> bytes) {
        std::memcpy(base + rva, bytes.begin(), bytes.size());
        FlushInstructionCache(GetCurrentProcess(), base + rva, bytes.size());
    }
    void put_pointer(uint32_t rva, uintptr_t value) { std::memcpy(base + rva, &value, sizeof(value)); }
    // mov rax, target; jmp rax
    template <class F> void jump(uint32_t rva, F* target) {
        put(rva, {0x48, 0xB8});
        put_pointer(rva + 2, reinterpret_cast<uintptr_t>(target));
        put(rva + 10, {0xFF, 0xE0});
    }

    void write_headers() {
        IMAGE_DOS_HEADER dos{};
        dos.e_magic = IMAGE_DOS_SIGNATURE;
        dos.e_lfanew = 0x80;
        std::memcpy(base, &dos, sizeof(dos));
        IMAGE_NT_HEADERS64 nt{};
        nt.Signature = IMAGE_NT_SIGNATURE;
        nt.FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
        nt.FileHeader.NumberOfSections = 3;
        nt.FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
        nt.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
        nt.OptionalHeader.ImageBase = reinterpret_cast<uintptr_t>(base);
        nt.OptionalHeader.SectionAlignment = 0x1000;
        nt.OptionalHeader.FileAlignment = 0x200;
        nt.OptionalHeader.SizeOfImage = kSize;
        nt.OptionalHeader.SizeOfHeaders = 0x400;
        nt.OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
        std::memcpy(base + 0x80, &nt, sizeof(nt));
        struct Layout {
            const char* name;
            uint32_t rva, size, flags;
        };
        const Layout sections[] = {
            {".text", 0x1000, 0x1B64D78, IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ},
            {".rdata", 0x1B66000, 0x44999A, IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ},
            {".data", 0x1FB0000, 0x4B4FB4, IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE},
        };
        uint32_t at = 0x80 + sizeof(IMAGE_NT_HEADERS64);
        for (const auto& l : sections) {
            IMAGE_SECTION_HEADER s{};
            std::memcpy(s.Name, l.name, std::strlen(l.name));
            s.VirtualAddress = l.rva;
            s.Misc.VirtualSize = l.size;
            s.Characteristics = l.flags;
            std::memcpy(base + at, &s, sizeof(s));
            at += sizeof(s);
        }
    }
};

// The stand-in of anvil.control: who each plugin handle is.
struct FakePlugin {
    std::string id;
    bool affects_gameplay = true;
    bool early = true;
    bool suspended = false;
    bool loaded = true;
};
std::map<const AnvilPlugin*, FakePlugin> g_plugins;

void control_status(AnvilControlStatus* out) {
    AnvilControlStatus s{};
    s.size = sizeof(s);
    s.plugins = static_cast<std::uint32_t>(g_plugins.size());
    std::memcpy(out, &s, std::min<std::size_t>(out->size, sizeof(s)));
}

int control_plugin(std::uint32_t index, AnvilControlPlugin* out) {
    if (index >= g_plugins.size() || out == nullptr) return 0;
    auto it = g_plugins.begin();
    std::advance(it, index);
    AnvilControlPlugin full{};
    full.size = sizeof(full);
    full.id = it->second.id.c_str();
    full.state = it->second.loaded ? "loaded" : "failed";
    full.affects_gameplay = it->second.affects_gameplay ? 1 : 0;
    full.suspended = it->second.suspended ? 1 : 0;
    std::memcpy(out, &full, std::min<std::size_t>(out->size, sizeof(full)));
    return 1;
}

int control_plugin_of(const AnvilPlugin* plugin, AnvilControlPlugin* out) {
    const auto it = g_plugins.find(plugin);
    if (it == g_plugins.end() || out == nullptr) return 0;
    AnvilControlPlugin full{};
    full.size = sizeof(full);
    full.id = it->second.id.c_str();
    full.affects_gameplay = it->second.affects_gameplay ? 1 : 0;
    full.early = it->second.early ? 1 : 0;
    full.suspended = it->second.suspended ? 1 : 0;
    std::memcpy(out, &full, std::min<std::size_t>(out->size, sizeof(full)));
    return 1;
}

// A parent effect with room for its children, so Append never grows.
struct Parent {
    FakeEffect effect;
    void* storage[16] = {};
    Parent() {
        effect.begin = effect.end = storage;
        effect.cap = storage + 16;
    }
    std::size_t children() const { return static_cast<std::size_t>(effect.end - effect.begin); }
    FakeEffect* child(std::size_t i) const { return static_cast<FakeEffect*>(effect.begin[i]); }
};

using ReadMemberFn = void(void* effect, void* reader, int token);
using ExecuteFn = void(void* effect, void* scope, int value);
using DescribeFn = void*(void* effect, void* out, void* scope, void* prefix, int indent, bool flag);
using DeletingDtorFn = void*(void* effect, unsigned flags);

// A stand-in for anvil-game's world window (its world_window.h): how deep it
// is open, how often it was opened, and who claimed it.
int g_window_depth = 0, g_window_enters = 0;
bool g_window_main_thread = true;  // false: enter answers 0, as off the game's main thread
AnvilPlugin* g_window_claimer = nullptr;
uint32_t fake_window_enter() {
    if (!g_window_main_thread) return 0;
    ++g_window_depth;
    ++g_window_enters;
    return 1;
}
void fake_window_leave() { --g_window_depth; }
const AnvilGameWorldWindow kFakeWindow = {sizeof(AnvilGameWorldWindow), fake_window_enter, fake_window_leave};
AnvilResult fake_window_claim(AnvilPlugin* self, const AnvilGameWorldWindow** out) {
    g_window_claimer = self;
    *out = &kFakeWindow;
    return ANVIL_OK;
}

struct Recorded {
    std::string key, value, country;
    int province = 0;
    int window = 0;  // how deep the world window was open inside the callback
};
std::vector<Recorded> g_executed;
int g_described_window = -1;

struct DayCalled {
    std::string who;
    int year, month, day;
    std::uint32_t flags;
    int window;
};
std::string g_line = "Mountains ahead";
// A plugin that breaks the contract: its callbacks throw.
bool g_throw = false;
// What a test does from inside the consumer's callbacks.
std::function<void(const AnvilScriptCall*)> g_in_execute;
std::function<void()> g_in_describe;
std::function<void(const char* who)> g_in_day_end;

void consumer_execute(void* context, const AnvilScriptCall* call) {
    CHECK((context == &g_executed && call->size == sizeof(AnvilScriptCall)));
    g_executed.push_back({call->key, call->value, call->scope.country, call->scope.province, g_window_depth});
    if (g_in_execute) g_in_execute(call);
    if (g_throw) throw std::runtime_error("execute");
}
uint32_t consumer_describe(void*, const AnvilScriptCall* call, char* utf8, uint32_t capacity) {
    CHECK((std::string(call->value) == "mountains" && call->scope.province == 295));
    g_described_window = g_window_depth;
    if (g_in_describe) g_in_describe();
    if (g_throw) throw std::bad_alloc();
    std::snprintf(utf8, capacity, "%s", g_line.c_str());
    return static_cast<uint32_t>(g_line.size());
}

// A block effect's consumer: what it was called with, members included.
using MemberList = std::vector<std::pair<std::string, std::string>>;
struct BlockCalled {
    std::string key, value;
    bool has_members = false;  // call->members is not NULL
    MemberList members;
};
std::vector<BlockCalled> g_block_calls;
BlockCalled block_called(const AnvilScriptCall* call) {
    BlockCalled c{call->key, call->value, call->members != nullptr, {}};
    for (std::uint32_t i = 0; i < call->member_count; ++i) {
        c.members.emplace_back(call->members[i].name, call->members[i].value);
    }
    return c;
}
void block_execute(void*, const AnvilScriptCall* call) {
    CHECK(call->size == sizeof(AnvilScriptCall));
    g_block_calls.push_back(block_called(call));
}
uint32_t block_describe(void*, const AnvilScriptCall* call, char* utf8, uint32_t capacity) {
    g_block_calls.push_back(block_called(call));
    return static_cast<uint32_t>(std::snprintf(utf8, capacity, "%u member(s)", call->member_count));
}

// Game triggers (docs/adr/0020-game-triggers.md): the checks that need no game.
anvil_test::Sequence trigger_tests_sequence() {
    using anvil_script::TriggerScope;
    using anvil_script::TriggerTable;
    co_yield "triggers: a text is ASCII, at most 16 KiB, its braces balanced and its quotes closed";
    anvil_test::guarded([] {
        std::string why;
        CHECK(anvil_script::valid_trigger_text("owner = { is_core = ROOT } NOT = { owned_by = ROOT }", why));
        CHECK(anvil_script::valid_trigger_text("", why));
        CHECK(anvil_script::valid_trigger_text("# a comment with } and \" in it\n\tprovince_id = 1\r\n", why));
        CHECK(anvil_script::valid_trigger_text("has_country_flag = \"a } b # c\"", why));
        CHECK((!anvil_script::valid_trigger_text("owner = { is_core = ROOT } }", why) &&
              why == "a closing brace without its opening one"));
        CHECK((!anvil_script::valid_trigger_text("owner = { is_core = ROOT", why) &&
              why == "an opening brace without its closing one"));
        CHECK(!anvil_script::valid_trigger_text("} owner = {", why));
        CHECK((!anvil_script::valid_trigger_text("name = \"open", why) && why == "a quote that is not closed"));
        CHECK((!anvil_script::valid_trigger_text("culture = g\xC3\xB3ral", why) &&
              why == "the text holds a byte that is not printable ASCII, a tab or a line break"));
        CHECK(!anvil_script::valid_trigger_text(std::string("a\0b", 3), why));
        CHECK(anvil_script::valid_trigger_text(std::string(16384, ' '), why));
        CHECK((!anvil_script::valid_trigger_text(std::string(16385, ' '), why) &&
              why == "the text is longer than 16384 bytes"));
        CHECK((anvil_script::valid_trigger_source("map_modes/cores.txt") && anvil_script::valid_trigger_source("a b")));
        CHECK((!anvil_script::valid_trigger_source("") && !anvil_script::valid_trigger_source(std::string(256, 'a')) &&
              !anvil_script::valid_trigger_source("a\nb") && anvil_script::valid_trigger_source(std::string(255, 'a'))));
    });

    co_yield "triggers: a scope is one province or one country, with ROOT the scope or a country";
    anvil_test::guarded([] {
        TriggerScope out;
        const auto check = [&out](int province, const char* country, const char* root) {
            AnvilScriptTriggerScope s{};
            s.size = sizeof s;
            s.province = province;
            std::memcpy(s.country, country, std::min<std::size_t>(std::strlen(country), 4));
            std::memcpy(s.root, root, std::min<std::size_t>(std::strlen(root), 4));
            std::string why;
            return anvil_script::check_trigger_scope(s, out, why);
        };
        CHECK((check(295, "", "") == ANVIL_OK && out.province == 295 && out.country[0] == 0 && out.root[0] == 0));
        CHECK((check(295, "", "RUS") == ANVIL_OK && std::string(out.root) == "RUS"));
        CHECK((check(0, "RUS", "") == ANVIL_OK && std::string(out.country) == "RUS" && out.province == 0));
        CHECK((check(0, "RUS", "SWE") == ANVIL_OK && std::string(out.root) == "SWE"));
        CHECK(check(0, "", "") == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(check(295, "RUS", "") == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(check(-1, "", "") == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(check(0, "rus", "") == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(check(0, "RUSS", "") == ANVIL_ERROR_INVALID_ARGUMENT);  // four bytes, no NUL
        CHECK(check(295, "", "R") == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(check(295, "", "R-S") == ANVIL_ERROR_INVALID_ARGUMENT);
    });

    co_yield "triggers: each plugin holds its own; one released while evaluated goes when the evaluation ends";
    anvil_test::guarded([] {
        TriggerTable table(2);
        int chisel = 0, stats = 0;
        int a = 0, b = 0, c = 0;
        CHECK((table.add(&chisel, &a) && table.add(&chisel, &b) && !table.room_for(&chisel)));
        CHECK((!table.add(&chisel, &c) && table.count(&chisel) == 2));
        CHECK((table.room_for(&stats) && table.add(&stats, &c) && !table.add(&stats, &c)));  // the same object twice
        CHECK(table.acquire(&stats, &a) == nullptr);  // not its trigger
        CHECK(table.acquire(&chisel, &a) == &a);
        CHECK((table.release(&stats, &a) == nullptr && table.count(&chisel) == 2));
        // Released during the evaluation: the place is free at once, the object goes at the end.
        CHECK((table.release(&chisel, &a) == nullptr && table.count(&chisel) == 1 && table.room_for(&chisel)));
        CHECK((table.acquire(&chisel, &a) == nullptr && table.release(&chisel, &a) == nullptr));
        CHECK(table.size() == 2);
        CHECK((table.finish(&a) == &a && table.finish(&a) == nullptr));
        // Two evaluations at once: the last one's end destroys it.
        CHECK((table.acquire(&chisel, &b) == &b && table.acquire(&chisel, &b) == &b));
        CHECK((table.release(&chisel, &b) == nullptr && table.finish(&b) == nullptr && table.finish(&b) == &b));
        CHECK((table.count(&chisel) == 0 && table.size() == 1));
        // Not in use: released at once.
        CHECK((table.release(&stats, &c) == &c && table.release(&stats, &c) == nullptr && table.size() == 0));
    });
    co_return 0;
}

ANVIL_SEQUENCE(trigger_tests_steps, trigger_tests_sequence(),
    "triggers: a text is ASCII, at most 16 KiB, its braces balanced and its quotes closed",
    "triggers: a scope is one province or one country, with ROOT the scope or a country",
    "triggers: each plugin holds its own; one released while evaluated goes when the evaluation ends");
TEST_CASE("triggers: a text is ASCII, at most 16 KiB, its braces balanced and its quotes closed", "[script_tests]") { trigger_tests_steps.step("triggers: a text is ASCII, at most 16 KiB, its braces balanced and its quotes closed"); }
TEST_CASE("triggers: a scope is one province or one country, with ROOT the scope or a country", "[script_tests]") { trigger_tests_steps.step("triggers: a scope is one province or one country, with ROOT the scope or a country"); }
TEST_CASE("triggers: each plugin holds its own; one released while evaluated goes when the evaluation ends", "[script_tests]") { trigger_tests_steps.step("triggers: each plugin holds its own; one released while evaluated goes when the evaluation ends"); }


// A build whose effect vtable is not the one the plugin knows: the plugin still
// loads, without anvil-script.effects, and the Day end and has_dlc work. A
// process of its own, since the plugin's DLL loads once.
anvil_test::Sequence unknown_effect_vtable_tests_sequence(fs::path plugins_dir) {
    FakeEu4& image = *new FakeEu4(false);
    TestStart& start = *new TestStart(image.address(0), FakeEu4::kSize, kBuild);
    AnvilControlService& control = *new AnvilControlService{};
    control.size = sizeof(control);
    control.plugin_of = control_plugin_of;
    control.status = control_status;
    control.plugin = control_plugin;
    CHECK(start.bus.register_service("anvil", ANVIL_CONTROL_SERVICE, ANVIL_CONTROL_VERSION, &control) == ANVIL_OK);

    co_yield "script plugin: an effect vtable it does not know costs only the effects";
    anvil_test::guarded([&] {
        const auto dir = plugins_dir / "anvil-script";
        const std::filesystem::path laid_out = synthetic::synthetic_plugin(
            dir, image.base, FakeEu4::kSize, kBuild,
            {{"effect_vtable_site.vtable", FakeEu4::kVtable},
             {"has_dlc_make.dlc_vtable", FakeEu4::kDlcVtable},
             {"country_database_site.countries", FakeEu4::kCountries}});
        CHECK(!laid_out.empty());
        if (laid_out.empty()) return;
        CHECK(start.add(laid_out) != nullptr);
        start.add(plugin_toml("anvil-game"));
        start.make();
        AnvilPlugin* p = start.load("anvil-script");
        CHECK(p != nullptr);
        if (p == nullptr) return;
        // The Day end's hook, has_dlc's and set_session's; none on the member reader.
        CHECK(start.changes.count(p->owner) == 3);
        CHECK(contains(start.log, "anvil-script: the effect vtable is not the one this plugin knows: no "
                                  "anvil-script.effects"));
        CHECK(start.bus.get_service(ANVIL_SCRIPT_EFFECTS_SERVICE, ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION) == nullptr);

        const auto* day_end = static_cast<const AnvilScriptDayEndService*>(
            start.bus.get_service(ANVIL_SCRIPT_DAY_END_SERVICE, ANVIL_SCRIPT_DAY_END_SERVICE_VERSION));
        CHECK(day_end != nullptr);
        if (day_end == nullptr) return;
        auto* chisel = reinterpret_cast<AnvilPlugin*>(0x10);
        g_plugins[chisel] = {"chisel", true, true, false};
        static int days = 0;
        CHECK(day_end->subscribe(chisel, [](void*, const AnvilScriptDay*) { ++days; }, nullptr) == ANVIL_OK);
        FakeGameState& game_state = *new FakeGameState;
        game_state.date = hours_of(1444, 12, 31);
        reinterpret_cast<void (*)(void*)>(image.address(0x758430))(&game_state);
        CHECK(days == 1);

        // The game's member reader is not hooked: a member reaches it as it is.
        Reader& reader = *new Reader;
        std::snprintf(reader.lhs.text, sizeof reader.lhs.text, "%s", "chisel_set_terrain");
        Parent parent;
        g_read_keys.clear();
        reinterpret_cast<ReadMemberFn*>(image.address(0x5DEC50))(&parent.effect, &reader, 0xF);
        CHECK(((g_read_keys == std::vector<std::string>{"chisel_set_terrain"}) && parent.children() == 0));

        // has_dlc answers for a plugin's name.
        FakeDlcTrigger gate;
        gate.vtable = reinterpret_cast<const void*>(g_dlc_vtable_address);
        Token& token = *new Token;
        std::snprintf(token.text, sizeof token.text, "%s", "anvil:chisel");
        CHECK(reinterpret_cast<bool (*)(void*, const void*)>(image.address(0xCC5BA0))(&gate, &token));
        CHECK(gate.vtable != reinterpret_cast<const void*>(g_dlc_vtable_address));
        AnvilGameSession s{};
        s.size = sizeof(s);
        s.change = ANVIL_GAME_SESSION_STARTED;
        s.number = 1;
        CHECK(start.host.publish(start.handle("anvil-game"), ANVIL_GAME_EVENT_SESSION, &s) == ANVIL_OK);
        FakeScope scope{1, "RUS"};
        CHECK(reinterpret_cast<bool (* const*)(void*, void*)>(gate.vtable)[6](&gate, &scope));
    });

    if (g_failures) {
        for (const auto& l : start.log) std::printf("    log: %s\n", l.c_str());
    }
    co_return 0;
}

ANVIL_SEQUENCE(unknown_effect_vtable_tests_steps, unknown_effect_vtable_tests_sequence(std::filesystem::absolute(anvil_test::argv()[1])),
    "script plugin: an effect vtable it does not know costs only the effects");
TEST_CASE("script plugin: an effect vtable it does not know costs only the effects", "[.unknown-effect-vtable]") { unknown_effect_vtable_tests_steps.step("script plugin: an effect vtable it does not know costs only the effects"); }


// A build whose block reader is not the one the plugin knows (the effect
// vtable's slot 3 is another function): effects load as before, and version 2
// of the service refuses an effect that takes a block. A process of its own.
anvil_test::Sequence unknown_block_reader_tests_sequence(fs::path plugins_dir) {
    FakeEu4& image = *new FakeEu4(true, false);
    TestStart& start = *new TestStart(image.address(0), FakeEu4::kSize, kBuild);
    AnvilControlService& control = *new AnvilControlService{};
    control.size = sizeof(control);
    control.plugin_of = control_plugin_of;
    control.status = control_status;
    control.plugin = control_plugin;
    CHECK(start.bus.register_service("anvil", ANVIL_CONTROL_SERVICE, ANVIL_CONTROL_VERSION, &control) == ANVIL_OK);

    co_yield "script plugin: a block reader it does not know costs only the effects that take a block";
    anvil_test::guarded([&] {
        const std::filesystem::path laid_out = synthetic::synthetic_plugin(
            plugins_dir / "anvil-script", image.base, FakeEu4::kSize, kBuild,
            {{"effect_vtable_site.vtable", FakeEu4::kVtable},
             {"has_dlc_make.dlc_vtable", FakeEu4::kDlcVtable},
             {"country_database_site.countries", FakeEu4::kCountries}});
        CHECK(!laid_out.empty());
        if (laid_out.empty()) return;
        CHECK(start.add(laid_out) != nullptr);
        start.add(plugin_toml("anvil-game"));
        start.make();
        AnvilPlugin* p = start.load("anvil-script");
        CHECK(p != nullptr);
        if (p == nullptr) return;
        CHECK(start.changes.count(p->owner) == 4);
        CHECK(contains(start.log, "anvil-script: the game's block reader is not the one this plugin knows: no effects "
                                  "that take a block"));
        const auto* v1 = static_cast<const AnvilScriptEffectsService*>(
            start.bus.get_service(ANVIL_SCRIPT_EFFECTS_SERVICE, ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION));
        const auto* v2 = static_cast<const AnvilScriptEffectsService*>(
            start.bus.get_service(ANVIL_SCRIPT_EFFECTS_SERVICE, ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION_2));
        CHECK((v1 != nullptr && v2 != nullptr));
        if (v1 == nullptr || v2 == nullptr) return;
        auto* chisel = reinterpret_cast<AnvilPlugin*>(0x10);
        g_plugins[chisel] = {"chisel", true, true, false};
        const AnvilScriptEffect shape{sizeof(AnvilScriptEffect), ANVIL_SCRIPT_EFFECT_BLOCK, "chisel_shape", block_execute,
                                      nullptr, nullptr};
        CHECK(v2->register_effect(chisel, &shape) == ANVIL_ERROR_UNSUPPORTED);
        // Without the flag the same key registers, and a block on it is left to the game.
        AnvilScriptEffect plain = shape;
        plain.flags = 0;
        CHECK(v2->register_effect(chisel, &plain) == ANVIL_OK);
        Reader& reader = *new Reader;
        std::snprintf(reader.lhs.text, sizeof reader.lhs.text, "%s", "chisel_shape");
        std::snprintf(reader.rhs.text, sizeof reader.rhs.text, "%s", "{");
        reader.rhs.id = 3;
        Parent parent;
        g_read_keys.clear();
        g_block_reads = 0;
        reinterpret_cast<ReadMemberFn*>(image.address(0x5DEC50))(&parent.effect, &reader, 0xF);
        CHECK(((g_read_keys == std::vector<std::string>{"chisel_shape"}) && parent.children() == 0 && g_block_reads == 0));
    });

    if (g_failures) {
        for (const auto& l : start.log) std::printf("    log: %s\n", l.c_str());
    }
    co_return 0;
}

ANVIL_SEQUENCE(unknown_block_reader_tests_steps, unknown_block_reader_tests_sequence(std::filesystem::absolute(anvil_test::argv()[1])),
    "script plugin: a block reader it does not know costs only the effects that take a block");
TEST_CASE("script plugin: a block reader it does not know costs only the effects that take a block", "[.unknown-block-reader]") { unknown_block_reader_tests_steps.step("script plugin: a block reader it does not know costs only the effects that take a block"); }


// A build whose vtables keep the slots the plugin hooks but not the ones it
// replaces (the effect's execute, has_dlc's evaluate): it copies neither, says
// so in the log, and the Day end still loads. A process of its own.
anvil_test::Sequence unknown_slots_tests_sequence(fs::path plugins_dir) {
    FakeEu4& image = *new FakeEu4(true, true, false);
    TestStart& start = *new TestStart(image.address(0), FakeEu4::kSize, kBuild);
    AnvilControlService& control = *new AnvilControlService{};
    control.size = sizeof(control);
    control.plugin_of = control_plugin_of;
    control.status = control_status;
    control.plugin = control_plugin;
    CHECK(start.bus.register_service("anvil", ANVIL_CONTROL_SERVICE, ANVIL_CONTROL_VERSION, &control) == ANVIL_OK);

    co_yield "script plugin: vtables whose replaced slots are other functions cost the effects and has_dlc";
    anvil_test::guarded([&] {
        const std::filesystem::path laid_out = synthetic::synthetic_plugin(
            plugins_dir / "anvil-script", image.base, FakeEu4::kSize, kBuild,
            {{"effect_vtable_site.vtable", FakeEu4::kVtable},
             {"has_dlc_make.dlc_vtable", FakeEu4::kDlcVtable},
             {"country_database_site.countries", FakeEu4::kCountries}});
        CHECK(!laid_out.empty());
        if (laid_out.empty()) return;
        CHECK(start.add(laid_out) != nullptr);
        start.add(plugin_toml("anvil-game"));
        start.make();
        AnvilPlugin* p = start.load("anvil-script");
        CHECK(p != nullptr);
        if (p == nullptr) return;
        // Only the Day end's hook: none on the member reader, has_dlc or set_session.
        CHECK(start.changes.count(p->owner) == 1);
        CHECK(contains(start.log, "anvil-script: the effect vtable is not the one this plugin knows: no "
                                  "anvil-script.effects"));
        CHECK(contains(start.log, "anvil-script: the has_dlc trigger's vtable is not the one this plugin knows: no "
                                  "plugin names in has_dlc"));
        CHECK(start.bus.get_service(ANVIL_SCRIPT_EFFECTS_SERVICE, ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION) == nullptr);
        CHECK(start.bus.get_service(ANVIL_SCRIPT_DAY_END_SERVICE, ANVIL_SCRIPT_DAY_END_SERVICE_VERSION) != nullptr);

        // has_dlc is the game's: a plugin's name reaches the game's assign.
        FakeDlcTrigger gate;
        gate.vtable = reinterpret_cast<const void*>(g_dlc_vtable_address);
        Token& token = *new Token;
        std::snprintf(token.text, sizeof token.text, "%s", "anvil:chisel");
        g_dlc_names.clear();
        reinterpret_cast<bool (*)(void*, const void*)>(image.address(0xCC5BA0))(&gate, &token);
        CHECK(gate.vtable == reinterpret_cast<const void*>(g_dlc_vtable_address));
        CHECK((g_dlc_names == std::vector<std::string>{"anvil:chisel"}));
    });

    if (g_failures) {
        for (const auto& l : start.log) std::printf("    log: %s\n", l.c_str());
    }
    co_return 0;
}

ANVIL_SEQUENCE(unknown_slots_tests_steps, unknown_slots_tests_sequence(std::filesystem::absolute(anvil_test::argv()[1])),
    "script plugin: vtables whose replaced slots are other functions cost the effects and has_dlc");
TEST_CASE("script plugin: vtables whose replaced slots are other functions cost the effects and has_dlc", "[.unknown-slots]") { unknown_slots_tests_steps.step("script plugin: vtables whose replaced slots are other functions cost the effects and has_dlc"); }


}  // namespace

anvil_test::Sequence main_sequence(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: anvil_script_tests <plugins folder> [--unknown-effect-vtable | --unknown-block-reader | "
                    "--unknown-slots]\n");
        co_return 2;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // a crash in the game's stand-ins keeps what came before
    const fs::path plugins_dir = fs::absolute(argv[1]);

    // As in the game, the image and the host outlive the plugin.
    FakeEu4& image = *new FakeEu4;
    TestStart& start = *new TestStart(image.address(0), FakeEu4::kSize, kBuild);
    ChangeRegistry& changes = start.changes;
    ServiceBus& bus = start.bus;
    std::vector<std::string>& log = start.log;
    const AnvilHost& host = start.host;
    AnvilControlService& control = *new AnvilControlService{};
    control.size = sizeof(control);
    control.plugin_of = control_plugin_of;
    control.status = control_status;
    control.plugin = control_plugin;
    CHECK(bus.register_service("anvil", ANVIL_CONTROL_SERVICE, ANVIL_CONTROL_VERSION, &control) == ANVIL_OK);
    AnvilPlugin* plugin = nullptr;

    co_yield "script plugin: symbols verify, it hooks effect_read_member and daily_tick and registers its services";
    anvil_test::guarded([&] {
        const auto dir = plugins_dir / "anvil-script";
        const auto parsed = load_manifest(dir);
        CHECK((parsed.manifest && parsed.manifest->phase == Phase::Early && !parsed.manifest->affects_gameplay));
        if (!parsed.manifest) return;
        // The values that differ between builds: the effect's and the has_dlc
        // trigger's vtables and the country database's pointer, where the sites
        // point on Steam.
        const std::filesystem::path laid_out = synthetic::synthetic_plugin(
            dir, image.base, FakeEu4::kSize, kBuild,
            {{"effect_vtable_site.vtable", FakeEu4::kVtable},
             {"has_dlc_make.dlc_vtable", FakeEu4::kDlcVtable},
             {"country_database_site.countries", FakeEu4::kCountries}});
        CHECK(!laid_out.empty());
        if (laid_out.empty()) return;
        anvil::ResolvedPlugin* resolved = start.add(laid_out);
        CHECK((resolved != nullptr && resolved->symbols.size() == 43));
        if (resolved == nullptr) return;
        // After it, a stand-in for anvil-game: never loaded, it publishes the
        // session events through its handle below.
        start.add(plugin_toml("anvil-game"));
        start.make();
        AnvilPlugin* p = start.load("anvil-script");
        CHECK((p != nullptr && changes.count(p->owner) == 4));
        if (p == nullptr) return;
        plugin = p;
    });
    if (plugin == nullptr) {
        for (const auto& l : log) std::printf("    log: %s\n", l.c_str());
        co_return 1;
    }
    const auto* service = static_cast<const AnvilScriptEffectsService*>(
        bus.get_service(ANVIL_SCRIPT_EFFECTS_SERVICE, ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION));
    CHECK((service != nullptr && service->size == sizeof(AnvilScriptEffectsService)));
    if (service == nullptr) co_return 1;

    // anvil-game's session event, which the core hears first: it has suspended
    // and resumed by the time anvil-script asks who is suspended.
    AnvilPlugin& game_plugin = *start.handle("anvil-game");
    const auto session = [&](std::uint32_t change, std::uint32_t multiplayer) {
        AnvilGameSession s{};
        s.size = sizeof(s);
        s.change = change;
        s.multiplayer = multiplayer;
        s.number = 1;
        CHECK(host.publish(&game_plugin, ANVIL_GAME_EVENT_SESSION, &s) == ANVIL_OK);
    };

    auto* chisel = reinterpret_cast<AnvilPlugin*>(0x10);
    auto* reader_only = reinterpret_cast<AnvilPlugin*>(0x20);
    auto* late = reinterpret_cast<AnvilPlugin*>(0x30);
    g_plugins[chisel] = {"chisel", true, true, false};
    g_plugins[reader_only] = {"stats", false, true, false};
    g_plugins[late] = {"late", true, false, false};
    auto* read_member = reinterpret_cast<ReadMemberFn*>(image.address(0x5DEC50));

    co_yield "script plugin: only an early gameplay plugin registers, with its own prefix";
    anvil_test::guarded([&] {
        const AnvilScriptEffect set{sizeof(AnvilScriptEffect), 0, "chisel_set_terrain", consumer_execute, consumer_describe,
                                    &g_executed};
        const AnvilScriptEffect reset{sizeof(AnvilScriptEffect), 0, "chisel_reset_terrain", consumer_execute, nullptr,
                                      &g_executed};
        CHECK(service->register_effect(chisel, &set) == ANVIL_OK);
        CHECK(service->register_effect(chisel, &reset) == ANVIL_OK);
        CHECK(service->register_effect(chisel, &set) == ANVIL_ERROR_ALREADY_EXISTS);
        const AnvilScriptEffect stats{sizeof(AnvilScriptEffect), 0, "stats_x", consumer_execute, nullptr, nullptr};
        CHECK(service->register_effect(reader_only, &stats) == ANVIL_ERROR_WRONG_KIND);
        const AnvilScriptEffect main{sizeof(AnvilScriptEffect), 0, "late_x", consumer_execute, nullptr, nullptr};
        CHECK(service->register_effect(late, &main) == ANVIL_ERROR_WRONG_PHASE);
        CHECK(service->register_effect(reinterpret_cast<AnvilPlugin*>(0x40), &set) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(contains(log, "anvil-script: chisel registered chisel_set_terrain"));
        CHECK(contains(log, "anvil-script: stats: stats_x refused: the plugin has affects_gameplay = false; only gameplay "
                            "plugins add script effects"));
    });

    const auto* service_v2 = static_cast<const AnvilScriptEffectsService*>(
        bus.get_service(ANVIL_SCRIPT_EFFECTS_SERVICE, ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION_2));
    co_yield "script plugin: version 2 of the service takes an effect with a block; version 1 and an unknown flag do not";
    anvil_test::guarded([&] {
        CHECK((service_v2 != nullptr && service_v2 != service && service_v2->size == sizeof(AnvilScriptEffectsService)));
        if (service_v2 == nullptr) return;
        const AnvilScriptEffect shape{sizeof(AnvilScriptEffect), ANVIL_SCRIPT_EFFECT_BLOCK, "chisel_shape", block_execute,
                                      block_describe, nullptr};
        CHECK(service->register_effect(chisel, &shape) == ANVIL_ERROR_UNSUPPORTED);
        CHECK(contains(log, "anvil-script: chisel: chisel_shape refused: an effect that takes a block needs version 2 of "
                            "the service and a build of the game whose block reader anvil-script knows"));
        AnvilScriptEffect unknown = shape;
        unknown.flags = 0x2;
        CHECK(service_v2->register_effect(chisel, &unknown) == ANVIL_ERROR_UNSUPPORTED);
        CHECK(service_v2->register_effect(chisel, &shape) == ANVIL_OK);
        // Without a flag, version 2 is version 1.
        const AnvilScriptEffect plain{sizeof(AnvilScriptEffect), 0, "chisel_plain_v2", consumer_execute, nullptr,
                                      &g_executed};
        CHECK(service_v2->register_effect(chisel, &plain) == ANVIL_OK);
    });

    Reader& reader = *new Reader;
    const auto member = [&](Parent& parent, const char* key, const char* value, int token = 0xF) {
        std::snprintf(reader.lhs.text, sizeof reader.lhs.text, "%s", key);
        std::snprintf(reader.rhs.text, sizeof reader.rhs.text, "%s", value);
        reader.lhs.id = token;
        read_member(&parent.effect, &reader, token);
    };

    co_yield "script plugin: the game's own keys go to the game";
    anvil_test::guarded([&] {
        Parent parent;
        g_read_keys.clear();
        member(parent, "add_treasury", "50", 0x92);
        member(parent, "chisel_other", "x");
        CHECK(((g_read_keys == std::vector<std::string>{"add_treasury", "chisel_other"}) && parent.children() == 0));
    });

    Parent& parent = *new Parent;
    co_yield "script plugin: a registered key becomes an effect of its own in the parent";
    anvil_test::guarded([&] {
        g_read_keys.clear();
        g_ctors = 0;
        member(parent, "Chisel_Set_Terrain", "mountains");
        CHECK((g_read_keys.empty() && g_ctors == 1 && parent.children() == 1));
        if (parent.children() != 1) return;
        FakeEffect* e = parent.child(0);
        CHECK((e->token == 0xF && e->vtable != reinterpret_cast<const void*>(g_vtable_address)));
        auto* const* slots = static_cast<void* const*>(e->vtable);
        auto* const* game = reinterpret_cast<void* const*>(g_vtable_address);
        CHECK((slots[4] == game[4] && slots[1] == game[1] && slots[0] != game[0] && slots[15] != game[15]));
    });

    co_yield "script plugin: registration ends once the game parses";
    anvil_test::guarded([&] {
        const AnvilScriptEffect after{sizeof(AnvilScriptEffect), 0, "chisel_after", consumer_execute, nullptr, nullptr};
        CHECK(service->register_effect(chisel, &after) == ANVIL_ERROR_WRONG_PHASE);
    });

    co_yield "script plugin: a block, a long value and a word of the game are left to the game, logged once";
    anvil_test::guarded([&] {
        Parent other;
        g_read_keys.clear();
        member(other, "chisel_set_terrain", "{");
        member(other, "chisel_set_terrain", "{");
        member(other, "chisel_set_terrain", std::string(256, 'a').c_str());
        member(other, "chisel_reset_terrain", "yes", 0x1234);
        CHECK((g_read_keys.size() == 4 && other.children() == 0));
        const auto lines = std::count_if(log.begin(), log.end(), [](const std::string& l) {
            return l.rfind("anvil-script: chisel_set_terrain: a block value", 0) == 0;
        });
        CHECK(lines == 1);
        CHECK(contains(log, "anvil-script: chisel_reset_terrain: the key is a word of the game or of its data, so the "
                            "plugin's effect is not used; the game reads it as its own (an unknown effect is skipped "
                            "with a line in error.log)"));
        member(other, "chisel_set_terrain", std::string(255, 'a').c_str());
        CHECK(other.children() == 1);
    });

    // key = { ... }: the value's token is the lexer's opening brace, and the
    // game's block reader takes the members of `script` from there.
    const auto block = [&](Parent& into, const char* key, MemberList script) {
        g_block_script = std::move(script);
        std::snprintf(reader.lhs.text, sizeof reader.lhs.text, "%s", key);
        std::snprintf(reader.rhs.text, sizeof reader.rhs.text, "%s", "{");
        reader.lhs.id = 0xF;
        reader.rhs.id = 3;
        read_member(&into.effect, &reader, 0xF);
        reader.rhs.id = 0;
    };
    const auto slots_of = [](FakeEffect* e) { return static_cast<void* const*>(e->vtable); };
    const auto execute_all = [&](Parent& of) {
        FakeScope scope{295, "RUS"};
        g_block_calls.clear();
        for (std::size_t i = 0; i < of.children(); ++i) {
            reinterpret_cast<ExecuteFn*>(slots_of(of.child(i))[15])(of.child(i), &scope, 0);
        }
    };

    co_yield "script plugin: a block effect's members come from the game's block reader, in the file's order";
    anvil_test::guarded([&] {
        Parent shapes;
        g_read_keys.clear();
        g_block_reads = 0;
        const MemberList members{{"terrain", "mountains"}, {"province", "295"}, {"note", "the capital"}};
        block(shapes, "Chisel_Shape", members);
        CHECK((g_read_keys.empty() && g_block_reads == 1 && shapes.children() == 1));
        if (shapes.children() != 1) return;
        FakeEffect* e = shapes.child(0);
        // The game's block reader in slot 3, the plugin's reader of the block's members in slot 4.
        auto* const* game = reinterpret_cast<void* const*>(g_vtable_address);
        CHECK((e->token == 0xF && slots_of(e)[3] == game[3] && slots_of(e)[4] != game[4]));
        execute_all(shapes);
        CHECK(g_block_calls.size() == 1);
        if (g_block_calls.size() != 1) return;
        CHECK((g_block_calls[0].key == "chisel_shape" && g_block_calls[0].value.empty() &&
              g_block_calls[0].members == members));
        // The description gets the same members.
        FakeScope scope{295, "RUS"};
        GameString prefix{}, out{};
        g_strings.clear();
        reinterpret_cast<DescribeFn*>(slots_of(e)[13])(e, &out, &scope, &prefix, 0, false);
        CHECK((g_block_calls.size() == 2 && g_block_calls[1].members == members));
        CHECK((!g_strings.empty() && g_strings.back() == "3 member(s)\n"));
        // The game deletes it through slot 0, members and all.
        g_dtors = 0;
        reinterpret_cast<DeletingDtorFn*>(slots_of(e)[0])(e, 1);
        CHECK(g_dtors == 1);
    });

    co_yield "script plugin: the same key with a plain value has no members, and an empty block has none";
    anvil_test::guarded([&] {
        Parent shapes;
        g_read_keys.clear();
        member(shapes, "chisel_shape", "flat");
        block(shapes, "chisel_shape", {});
        CHECK((g_read_keys.empty() && shapes.children() == 2));
        if (shapes.children() != 2) return;
        execute_all(shapes);
        CHECK(g_block_calls.size() == 2);
        if (g_block_calls.size() != 2) return;
        CHECK((g_block_calls[0].value == "flat" && !g_block_calls[0].has_members && g_block_calls[0].members.empty()));
        CHECK((g_block_calls[1].value.empty() && g_block_calls[1].members.empty()));
        // A plain value's object keeps the game's member reader in slot 4.
        auto* const* game = reinterpret_cast<void* const*>(g_vtable_address);
        CHECK((slots_of(shapes.child(0))[4] == game[4] && slots_of(shapes.child(1))[4] != game[4]));
    });

    co_yield "script plugin: a nested block is read past and a member past a limit is left out, each logged once";
    anvil_test::guarded([&] {
        Parent shapes;
        g_block_skips = 0;
        block(shapes, "chisel_shape", {{"before", "1"}, {"inner", "{"}, {"after", "2"}});
        block(shapes, "chisel_shape", {{"inner", "{"}});
        MemberList many;
        for (int i = 0; i < 34; ++i) many.emplace_back("m" + std::to_string(i), std::to_string(i));
        block(shapes, "chisel_shape", many);
        block(shapes, "chisel_shape",
              {{std::string(64, 'n'), "a long name"},
               {std::string(63, 'n'), std::string(255, 'v')},
               {"long_value", std::string(256, 'v')}});
        CHECK((shapes.children() == 4 && g_block_skips == 2));
        if (shapes.children() != 4) return;
        execute_all(shapes);
        CHECK(g_block_calls.size() == 4);
        if (g_block_calls.size() != 4) return;
        CHECK(((g_block_calls[0].members == MemberList{{"before", "1"}, {"after", "2"}}) && g_block_calls[1].members.empty()));
        CHECK((g_block_calls[2].members.size() == 32 && g_block_calls[2].members.back().first == "m31"));
        CHECK((g_block_calls[3].members.size() == 1 && g_block_calls[3].members[0].first == std::string(63, 'n') &&
              g_block_calls[3].members[0].second == std::string(255, 'v')));
        const auto lines = [&](const char* start) {
            return std::count_if(log.begin(), log.end(), [&](const std::string& l) { return l.rfind(start, 0) == 0; });
        };
        CHECK(lines("anvil-script: chisel_shape: a member whose value is a block (name = { ... }) is not read; the "
                    "member is left out") == 1);
        CHECK(lines("anvil-script: chisel_shape: a block takes 32 members, each a name of 1 to 63 bytes and a value of "
                    "at most 255 bytes; the member is left out") == 1);
    });

    co_yield "script plugin: a block on a key registered without the flag is left to the game";
    anvil_test::guarded([&] {
        Parent other;
        g_read_keys.clear();
        g_block_reads = 0;
        block(other, "chisel_set_terrain", {{"terrain", "mountains"}});
        CHECK(((g_read_keys == std::vector<std::string>{"chisel_set_terrain"}) && g_block_reads == 0 &&
              other.children() == 0));
        const std::string line = "anvil-script: chisel_set_terrain: a block value (key = { ... }) on an effect that was "
                                 "not registered to take one; the game reads it as its own";
        CHECK(std::count_if(log.begin(), log.end(), [&](const std::string& l) { return l.rfind(line, 0) == 0; }) == 1);
        // A quoted "{" on a block effect's key is no opening brace (another
        // token id): it goes to the game too, and no block is read.
        g_read_keys.clear();
        std::snprintf(reader.lhs.text, sizeof reader.lhs.text, "%s", "chisel_shape");
        std::snprintf(reader.rhs.text, sizeof reader.rhs.text, "%s", "{");
        reader.lhs.id = 0xF;
        reader.rhs.id = 0xF;
        read_member(&other.effect, &reader, 0xF);
        reader.rhs.id = 0;
        CHECK(((g_read_keys == std::vector<std::string>{"chisel_shape"}) && g_block_reads == 0 && other.children() == 0));
    });

    if (parent.children() != 1) co_return 1;
    FakeEffect* effect = parent.child(0);
    auto* const* slots = static_cast<void* const*>(effect->vtable);

    co_yield "script plugin: Execute calls the plugin with the value and the scope";
    anvil_test::guarded([&] {
        FakeScope scope{295, "RUS"};
        g_executed.clear();
        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &scope, 0);
        CHECK(g_executed.size() == 1);
        if (g_executed.size() != 1) return;
        CHECK((g_executed[0].key == "chisel_set_terrain" && g_executed[0].value == "mountains" &&
              g_executed[0].province == 295 && g_executed[0].country == "RUS"));
        FakeScope country{0, "SWE"};
        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &country, 0);
        CHECK((g_executed.size() == 2 && g_executed[1].province == 0 && g_executed[1].country == "SWE"));
        FakeScope overridden{33, "RUS", "TUR"};
        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &overridden, 0);
        CHECK((g_executed.size() == 3 && g_executed[2].province == 33 && g_executed[2].country == "TUR"));
        FakeScope no_country{33, nullptr};
        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &no_country, 0);
        CHECK((g_executed.size() == 4 && g_executed[3].country.empty()));
    });

    co_yield "script plugin: a suspended owner's effect does nothing, as of the last session event";
    anvil_test::guarded([&] {
        FakeScope scope{295, "RUS"};
        GameString prefix{}, out{};
        g_executed.clear();
        g_plugins[chisel].suspended = true;
        // The core suspends when a session starts: until its event the answer stays.
        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &scope, 0);
        CHECK(g_executed.size() == 1);
        session(ANVIL_GAME_SESSION_STARTED, 0);
        g_executed.clear();
        g_strings.clear();
        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &scope, 0);
        reinterpret_cast<DescribeFn*>(slots[13])(effect, &out, &scope, &prefix, 0, false);
        CHECK((g_executed.empty() && g_strings.empty() && out.size == 0));
        g_plugins[chisel].suspended = false;
        session(ANVIL_GAME_SESSION_ENDED, 0);
        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &scope, 0);
        CHECK(g_executed.size() == 1);
        // A multiplayer lobby suspends outside a session (anvil#466): its event asks too.
        g_plugins[chisel].suspended = true;
        CHECK(host.publish(&game_plugin, "anvil-game.lobby", nullptr) == ANVIL_OK);
        g_executed.clear();
        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &scope, 0);
        CHECK(g_executed.empty());
        g_plugins[chisel].suspended = false;
        CHECK(host.publish(&game_plugin, "anvil-game.lobby", nullptr) == ANVIL_OK);
        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &scope, 0);
        CHECK(g_executed.size() == 1);
    });

    // A mod's scripted effects, run by a plugin from inside its own callbacks.
    const auto* scripted = static_cast<const AnvilScriptScriptedEffectsService*>(
        bus.get_service(ANVIL_SCRIPT_SCRIPTED_EFFECTS_SERVICE, ANVIL_SCRIPT_SCRIPTED_EFFECTS_SERVICE_VERSION));
    CHECK((scripted != nullptr && scripted->size == sizeof(AnvilScriptScriptedEffectsService)));
    if (scripted == nullptr) co_return 1;
    g_scripted_names = {"chisel_add", "chisel_plain", "chisel_nested"};
    const auto scripted_run = [&](AnvilPlugin* self, const char* name, const std::vector<AnvilScriptArgument>& arguments,
                                  int province, const char* country = "") {
        AnvilScriptRun request{};
        request.size = sizeof request;
        request.effect = name;
        request.arguments = arguments.empty() ? nullptr : arguments.data();
        request.argument_count = static_cast<std::uint32_t>(arguments.size());
        request.province = province;
        std::snprintf(request.country, sizeof request.country, "%s", country);
        return scripted->run(self, &request);
    };
    // The game executes chisel's effect on a province of Russia; `inside` runs in the plugin's execute.
    const auto in_execute = [&](std::function<void(const AnvilScriptCall*)> inside) {
        FakeScope scope{295, "RUS"};
        g_in_execute = std::move(inside);
        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &scope, 0);
        g_in_execute = nullptr;
    };
    const std::string refused = "anvil-script: chisel: run of the scripted effect ";

    co_yield "scripted effects: a run is the caller's own, inside its execute, and never in a description";
    anvil_test::guarded([&] {
        // Outside every callback: after a frame, in a plugin's load.
        CHECK(scripted_run(chisel, "chisel_plain", {}, 0, "RUS") == ANVIL_ERROR_WRONG_PHASE);
        CHECK(scripted_run(reader_only, "chisel_plain", {}, 0, "RUS") == ANVIL_ERROR_WRONG_KIND);
        CHECK(scripted_run(reinterpret_cast<AnvilPlugin*>(0x40), "chisel_plain", {}, 0, "RUS") ==
              ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(scripted->run(chisel, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
        AnvilResult another = ANVIL_OK, crowded = ANVIL_OK, closing = ANVIL_OK, described = ANVIL_OK;
        in_execute([&](const AnvilScriptCall*) {
            another = scripted_run(late, "chisel_plain", {}, 0, "RUS");  // not the plugin whose execute this is
            crowded = scripted_run(chisel, "chisel_plain", std::vector<AnvilScriptArgument>(17, {"A", "1"}), 0, "RUS");
            closing = scripted_run(chisel, "chisel_plain", {{"AMOUNT", "2 }"}}, 0, "RUS");
        });
        CHECK((another == ANVIL_ERROR_WRONG_PHASE && crowded == ANVIL_ERROR_LIMIT &&
              closing == ANVIL_ERROR_INVALID_ARGUMENT));
        // A tooltip is built on one client: nothing runs from it.
        FakeScope scope{295, "RUS"};
        GameString prefix{}, out{};
        g_in_describe = [&] { described = scripted_run(chisel, "chisel_plain", {}, 0, "RUS"); };
        reinterpret_cast<DescribeFn*>(slots[13])(effect, &out, &scope, &prefix, 0, false);
        g_in_describe = nullptr;
        CHECK(described == ANVIL_ERROR_WRONG_PHASE);
        CHECK((g_scripted_found.empty() && g_scopes.empty() && g_scripted_ctors == 0));  // nothing reached the game
        CHECK(contains(log, refused + "chisel_plain refused: a run is allowed only inside the plugin's own Day end "
                                      "callback or its own effect's execute (logged once per reason)"));
        CHECK(contains(log, "anvil-script: stats: run of the scripted effect chisel_plain refused: the plugin has "
                            "affects_gameplay = false; only gameplay plugins change the world (logged once per "
                            "reason)"));
    });

    co_yield "scripted effects: the game builds the effect once per set of arguments and executes it on a scope of its own";
    anvil_test::guarded([&] {
            AnvilResult province = ANVIL_OK, country = ANVIL_ERROR_INTERNAL, again = ANVIL_ERROR_INTERNAL,
                        other_value = ANVIL_ERROR_INTERNAL;
            in_execute([&](const AnvilScriptCall*) {
                // anvil-game.world is found at anvil-game.ready; until then nothing checks a province's ID.
                province = scripted_run(chisel, "chisel_add", {{"AMOUNT", "2"}}, 295);
                country = scripted_run(chisel, "chisel_add", {{"AMOUNT", "2"}, {"WHO", "ROOT"}}, 0, "RUS");
                again = scripted_run(chisel, "chisel_add", {{"AMOUNT", "2"}, {"WHO", "ROOT"}}, 0, "SWE");
                other_value = scripted_run(chisel, "chisel_add", {{"AMOUNT", "3"}, {"WHO", "ROOT"}}, 0, "RUS");
            });
            CHECK((province == ANVIL_ERROR_UNSUPPORTED && country == ANVIL_OK && again == ANVIL_OK &&
                  other_value == ANVIL_OK));
            CHECK(contains(log, refused + "chisel_add refused: a run on a province needs anvil-game.world, which checks "
                                          "the ID (logged once per reason)"));
            // Two sets of arguments: two objects of the game, each built and validated once. The first ran twice.
            CHECK((g_scripted.size() == 2 && g_scripted_ctors == 2 && g_scripted_dtors == 0));
            CHECK((g_scripted_found == std::vector<std::string>{"chisel_add", "chisel_add"}));
            int ran_twice = 0;
            for (const auto& [object, seen] : g_scripted) {
                CHECK((seen.name == "chisel_add" && seen.built == 1 && seen.validated == 1 && seen.arguments.size() == 2));
                if (seen.arguments.size() != 2) continue;
                CHECK((seen.arguments[0].first == "AMOUNT" && seen.arguments[1].first == "WHO" &&
                      seen.arguments[1].second == "ROOT"));
                if (seen.executed == 2) {
                    ++ran_twice;
                    CHECK(seen.arguments[0].second == "2");
                } else {
                    CHECK((seen.executed == 1 && seen.arguments[0].second == "3"));
                }
            }
            CHECK(ran_twice == 1);
            // Each run had a scope of its own, made by the game for that country and destroyed after the run.
            CHECK((g_scopes.size() == 3 && g_scope_dtors == 3));
            if (g_scopes.size() != 3) return;
            CHECK((g_scopes[0].tag == "RUS" && g_scopes[1].tag == "SWE" && g_scopes[2].tag == "RUS" &&
                  g_scopes[0].province == 0));
            // The seed is not negative and holds the run's place in the callback and its target.
            CHECK((g_scopes[0].seed >= 0 && g_scopes[1].seed >= 0 && g_scopes[2].seed >= 0 &&
                  g_scopes[0].seed != g_scopes[1].seed && g_scopes[0].seed != g_scopes[2].seed));
        });

    // anvil-game's world, as far as a run asks it: how many provinces the game has.
    static AnvilGameWorldService world{};
    world.size = sizeof world;
    world.province_limit = [] { return g_province_limit; };
    CHECK(bus.register_service("anvil-game", ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION, &world) ==
          ANVIL_OK);

    co_yield "script plugin: anvil-game's world window is open in execute and describe, once the game is ready";
    anvil_test::guarded([&] {
        FakeScope scope{295, "RUS"};
        GameString prefix{}, out{};
        g_executed.clear();
        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &scope, 0);
        CHECK((g_executed.size() == 1 && g_executed[0].window == 0 && g_window_enters == 0));  // none claimed yet

        // anvil-game may load after anvil-script: the window is claimed at its ready event.
        static AnvilGameWorldWindowService window_service = {sizeof(AnvilGameWorldWindowService), fake_window_claim};
        CHECK(bus.register_service("anvil-game", ANVIL_GAME_WORLD_WINDOW_SERVICE, ANVIL_GAME_WORLD_WINDOW_SERVICE_VERSION,
                                   &window_service) == ANVIL_OK);
        CHECK(host.publish(&game_plugin, "anvil-game.ready", nullptr) == ANVIL_OK);
        CHECK(g_window_claimer == plugin);
        CHECK(contains(log, "anvil-script: anvil-game.world answers at a Day end and in an effect's execute and "
                            "description"));

        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &scope, 0);
        CHECK((g_executed.size() == 2 && g_executed[1].window == 1 && g_window_depth == 0 && g_window_enters == 1));
        reinterpret_cast<DescribeFn*>(slots[13])(effect, &out, &scope, &prefix, 0, false);
        CHECK((g_described_window == 1 && g_window_depth == 0 && g_window_enters == 2));

        // A suspended owner's effect opens nothing.
        g_plugins[chisel].suspended = true;
        session(ANVIL_GAME_SESSION_STARTED, 0);
        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &scope, 0);
        reinterpret_cast<DescribeFn*>(slots[13])(effect, &out, &scope, &prefix, 0, false);
        CHECK((g_executed.size() == 2 && g_window_enters == 2));
        g_plugins[chisel].suspended = false;
        session(ANVIL_GAME_SESSION_ENDED, 0);

        // Off the game's main thread anvil-game opens nothing: the effect still runs, and nothing is closed.
        g_window_main_thread = false;
        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &scope, 0);
        g_window_main_thread = true;
        CHECK((g_executed.size() == 3 && g_executed[2].window == 0 && g_window_depth == 0 && g_window_enters == 2));
    });

    // anvil-script.triggers (docs/adr/0020-game-triggers.md): anvil-game's game
    // service as far as a compile asks it, registered in the first test.
    static AnvilGameService game_service{};
    game_service.size = sizeof game_service;
    game_service.ready = [] { return g_game_ready; };
    game_service.main_thread_id = [] {
        return static_cast<std::uint32_t>(GetCurrentThreadId()) + (g_off_main_thread ? 1u : 0u);
    };
    const auto* triggers = static_cast<const AnvilScriptTriggersService*>(
        bus.get_service(ANVIL_SCRIPT_TRIGGERS_SERVICE, ANVIL_SCRIPT_TRIGGERS_SERVICE_VERSION));
    const auto trigger_scope = [](int province, const char* country, const char* root) {
        AnvilScriptTriggerScope s{};
        s.size = sizeof s;
        s.province = province;
        std::memcpy(s.country, country, std::strlen(country));
        std::memcpy(s.root, root, std::strlen(root));
        return s;
    };
    const auto evaluate_on = [&](AnvilPlugin* self, AnvilScriptTrigger* t, int province, const char* country,
                                 const char* root) {
        const AnvilScriptTriggerScope s = trigger_scope(province, country, root);
        std::uint32_t answer = 7;
        const AnvilResult r = triggers->evaluate(self, t, &s, &answer);
        return r == ANVIL_OK ? static_cast<int>(answer) : -static_cast<int>(r);
    };
    const auto starts_with = [&](const std::string& prefix) {
        return std::any_of(log.begin(), log.end(), [&](const std::string& l) { return l.rfind(prefix, 0) == 0; });
    };

    co_yield "triggers: compile needs anvil-game.game, a game that is ready and its main thread, then a text as the "
        "header says";
    anvil_test::guarded([&] {
            CHECK((triggers != nullptr && triggers->size == sizeof(AnvilScriptTriggersService)));
            if (triggers == nullptr) return;
            AnvilScriptTrigger* t = reinterpret_cast<AnvilScriptTrigger*>(0x1);
            CHECK(triggers->compile(nullptr, "province = 1", nullptr, &t) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(contains(log, "anvil-script: an unknown plugin: a trigger's compile refused: NULL arguments, or a "
                                "caller the core does not know (logged once per reason)"));
            CHECK(triggers->compile(reader_only, nullptr, nullptr, &t) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(triggers->compile(reader_only, "province = 1", nullptr, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK((triggers->compile(reader_only, "province = 1", nullptr, &t) == ANVIL_ERROR_UNSUPPORTED && t == nullptr));
            CHECK(contains(log, "anvil-script: stats: a trigger's compile refused: anvil-game.game is not there (logged "
                                "once per reason)"));
            CHECK(bus.register_service("anvil-game", ANVIL_GAME_SERVICE, ANVIL_GAME_SERVICE_VERSION, &game_service) ==
                  ANVIL_OK);
            g_game_ready = 0;
            CHECK(triggers->compile(reader_only, "province = 1", nullptr, &t) == ANVIL_ERROR_WRONG_PHASE);
            g_game_ready = 1;
            g_off_main_thread = true;
            CHECK(triggers->compile(reader_only, "province = 1", nullptr, &t) == ANVIL_ERROR_WRONG_PHASE);
            g_off_main_thread = false;
            // The text and the source are checked before the game reads anything.
            const int roots = g_root_ctors;
            CHECK(triggers->compile(reader_only, "province = { 1", nullptr, &t) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(triggers->compile(reader_only, "province = 1 }", nullptr, &t) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(triggers->compile(reader_only, "province = 1", "two\nlines", &t) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(triggers->compile(reader_only, "province = 1", "", &t) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(triggers->compile(reader_only, std::string(16385, ' ').c_str(), nullptr, &t) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK((g_root_ctors == roots && t == nullptr));
        });

    co_yield "triggers: the game's reader parses the text once into a root trigger, and every object goes";
    anvil_test::guarded([&] {
        g_reader_names.clear();
        g_file_texts.clear();
        g_trigger_dtor_flags.clear();
        const int roots = g_root_ctors, root_dtors = g_root_dtors, files = g_file_dtors, lexers = g_lexer_dtors,
                  readers = g_reader_dtors, frees = g_string_frees;
        AnvilScriptTrigger* t = nullptr;
        CHECK((triggers->compile(reader_only, "province = 295\nroot = RUS", "map_modes/cores.txt", &t) == ANVIL_OK &&
              t != nullptr));
        void* root = t;
        CHECK(g_roots.count(root) == 1);
        if (g_roots.count(root) == 1) {
            CHECK((g_roots[root].children ==
                   std::vector<std::pair<std::string, std::string>>{{"province", "295"}, {"root", "RUS"}}));
        }
        // The name went to the reader and was freed; the file, the lexer and the
        // reader are destroyed (flags 0: our memory), the root is kept.
        CHECK((g_reader_names == std::vector<std::string>{"map_modes/cores.txt"}));
        // The file holds the text and a line break after it, so a keyword that
        // ends the text (ROOT) is read as one.
        CHECK((g_file_texts == std::vector<std::string>{"province = 295\nroot = RUS\n"}));
        CHECK((g_root_ctors == roots + 1 && g_root_dtors == root_dtors && g_reader_dtors == readers + 1 &&
              g_file_dtors == files + 1 && g_lexer_dtors == lexers + 1 && g_string_frees == frees + 1));
        CHECK((g_trigger_dtor_flags == std::vector<unsigned>{0, 0}));
        // A source left out names the caller in the reader's lines.
        AnvilScriptTrigger* empty = nullptr;
        CHECK((triggers->compile(reader_only, "", nullptr, &empty) == ANVIL_OK && empty != nullptr));
        CHECK((g_reader_names.size() == 2 && g_reader_names[1] == "stats"));
        triggers->release(reader_only, t);
        triggers->release(reader_only, empty);
        CHECK((g_root_dtors == root_dtors + 2 && g_roots.count(root) == 0));
        CHECK((g_trigger_dtor_flags == std::vector<unsigned>{0, 0, 0, 0, 0, 0}));
        triggers->release(reader_only, nullptr);
    });

    co_yield "triggers: any plugin evaluates on a province or a country, with ROOT the scope or a country";
    anvil_test::guarded([&] {
        AnvilScriptTrigger* core = nullptr;
        AnvilScriptTrigger* country = nullptr;
        CHECK(triggers->compile(reader_only, "province = 295 root = RUS", nullptr, &core) == ANVIL_OK);
        CHECK(triggers->compile(reader_only, "tag = RUS root = RUS", nullptr, &country) == ANVIL_OK);
        g_scopes.clear();
        const int dtors = g_scope_dtors, subscopes = g_subscopes, scripted = g_scripted_ctors;
        // A province with ROOT a country: ROOT's scope, then the game's sub-scope
        // of it with the province, as the game's highlight makes them.
        CHECK(evaluate_on(reader_only, core, 295, "", "RUS") == 1);
        CHECK((g_scopes.size() == 1 && g_subscopes == subscopes + 1 && g_scope_dtors == dtors + 2));
        if (g_scopes.size() == 1) CHECK((g_scopes[0].tag == "RUS" && g_scopes[0].province == 0 && g_scopes[0].seed == 0));
        CHECK(evaluate_on(reader_only, core, 296, "", "RUS") == 0);
        CHECK(evaluate_on(reader_only, core, 295, "", "SWE") == 0);
        // The province as its own ROOT: one scope, no country.
        g_scopes.clear();
        CHECK((evaluate_on(reader_only, core, 295, "", "") == 0 && g_subscopes == subscopes + 3));
        CHECK((g_scopes.size() == 1 && g_scopes[0].tag.empty() && g_scopes[0].province == 295));
        // A country, its own ROOT or another's.
        CHECK(evaluate_on(reader_only, country, 0, "RUS", "") == 1);
        CHECK(evaluate_on(reader_only, country, 0, "SWE", "") == 0);
        CHECK(evaluate_on(reader_only, country, 0, "RUS", "SWE") == 0);
        CHECK(evaluate_on(reader_only, country, 0, "RUS", "RUS") == 1);
        // Never a run: no scripted effect, no effect of a plugin.
        CHECK(g_scripted_ctors == scripted);
        triggers->release(reader_only, core);
        triggers->release(reader_only, country);
    });

    co_yield "triggers: evaluate checks the trigger's owner, the world and the scope, in the header's order";
    anvil_test::guarded([&] {
        AnvilScriptTrigger* t = nullptr;
        CHECK(triggers->compile(reader_only, "province = 1", nullptr, &t) == ANVIL_OK);
        const AnvilScriptTriggerScope s = trigger_scope(1, "", "");
        std::uint32_t answer = 7;
        CHECK(triggers->evaluate(reader_only, nullptr, &s, &answer) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(triggers->evaluate(reader_only, t, nullptr, &answer) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(triggers->evaluate(reader_only, t, &s, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
        AnvilScriptTriggerScope small = s;
        small.size = offsetof(AnvilScriptTriggerScope, root);
        CHECK(triggers->evaluate(reader_only, t, &small, &answer) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(evaluate_on(chisel, t, 1, "", "") == -ANVIL_ERROR_INVALID_ARGUMENT);  // not chisel's
        // Where anvil-game.world does not answer (0), and off the main thread.
        g_province_limit = 0;
        CHECK(evaluate_on(reader_only, t, 1, "", "") == -ANVIL_ERROR_WRONG_PHASE);
        CHECK(evaluate_on(reader_only, t, 0, "", "") == -ANVIL_ERROR_WRONG_PHASE);  // the phase before the scope
        g_province_limit = 5000;
        g_off_main_thread = true;
        CHECK(evaluate_on(reader_only, t, 1, "", "") == -ANVIL_ERROR_WRONG_PHASE);
        g_off_main_thread = false;
        CHECK(evaluate_on(reader_only, t, 0, "", "") == -ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(evaluate_on(reader_only, t, 1, "RUS", "") == -ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(evaluate_on(reader_only, t, 0, "rus", "") == -ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(evaluate_on(reader_only, t, 5000, "", "") == -ANVIL_ERROR_NOT_FOUND);
        CHECK(evaluate_on(reader_only, t, 0, "FRA", "") == -ANVIL_ERROR_NOT_FOUND);
        CHECK(evaluate_on(reader_only, t, 1, "", "FRA") == -ANVIL_ERROR_NOT_FOUND);
        CHECK(evaluate_on(reader_only, t, 1, "", "") == 1);
        // Another plugin's release does nothing; the owner's ends it.
        triggers->release(chisel, t);
        CHECK(evaluate_on(reader_only, t, 1, "", "") == 1);
        triggers->release(reader_only, t);
        CHECK(evaluate_on(reader_only, t, 1, "", "") == -ANVIL_ERROR_INVALID_ARGUMENT);
        // A session's evaluations, in one line at its end.
        session(ANVIL_GAME_SESSION_ENDED, 0);
        CHECK(starts_with("anvil-script: triggers in session 1: "));
    });

    co_yield "triggers: a fault the game's reader reports, or a trigger the game refuses, is refused with its source";
    anvil_test::guarded([&] {
        const std::size_t live = g_roots.size();
        const int roots = g_root_ctors, root_dtors = g_root_dtors;
        AnvilScriptTrigger* t = nullptr;
        CHECK((triggers->compile(reader_only, "province 295", "map_modes/broken.txt", &t) ==
                  ANVIL_ERROR_INVALID_ARGUMENT &&
              t == nullptr));
        CHECK(contains(log, "anvil-script: stats: trigger map_modes/broken.txt refused: the game's reader reported a "
                            "fault in the text; its lines are in error.log (at most 20 such lines)"));
        CHECK(triggers->compile(reader_only, "refuse = yes", "x.txt", &t) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(contains(log, "anvil-script: stats: trigger x.txt refused: the game refused the trigger it read (at most "
                            "20 such lines)"));
        CHECK((g_roots.size() == live && g_root_ctors == roots + 2 && g_root_dtors == root_dtors + 2));
    });

    co_yield "triggers: a plugin holds at most 1024 compiled triggers; a release frees a place";
    anvil_test::guarded([&] {
        std::vector<AnvilScriptTrigger*> held;
        AnvilScriptTrigger* t = nullptr;
        for (int i = 0; i < 1024; ++i) {
            t = nullptr;
            if (triggers->compile(chisel, "province = 1", nullptr, &t) != ANVIL_OK) break;
            held.push_back(t);
        }
        CHECK(held.size() == 1024);
        CHECK(triggers->compile(chisel, "province = 1", nullptr, &t) == ANVIL_ERROR_LIMIT);
        CHECK(triggers->compile(reader_only, "province = 1", nullptr, &t) == ANVIL_OK);  // another plugin's own
        triggers->release(reader_only, t);
        triggers->release(chisel, held.back());
        held.pop_back();
        CHECK(triggers->compile(chisel, "province = 1", nullptr, &t) == ANVIL_OK);
        held.push_back(t);
        for (AnvilScriptTrigger* h : held) triggers->release(chisel, h);
        CHECK(g_roots.empty());
    });

    co_yield "triggers: on a build whose root trigger this plugin does not know, compile answers UNSUPPORTED";
    anvil_test::guarded([&] {
        image.put_pointer(FakeEu4::kRootVtable + 8 * 6, image.address(0x5ED200));
        CHECK(host.publish(&game_plugin, "anvil-game.ready", nullptr) == ANVIL_OK);
        CHECK(contains(log, "anvil-script: the root trigger's vtable is not the one this plugin knows: "
                            "anvil-script.triggers answers ANVIL_ERROR_UNSUPPORTED"));
        AnvilScriptTrigger* t = nullptr;
        CHECK((triggers->compile(reader_only, "province = 1", nullptr, &t) == ANVIL_ERROR_UNSUPPORTED && t == nullptr));
        image.put_pointer(FakeEu4::kRootVtable + 8 * 6, image.address(0xB98200));
        CHECK(host.publish(&game_plugin, "anvil-game.ready", nullptr) == ANVIL_OK);
        CHECK(triggers->compile(reader_only, "province = 1", nullptr, &t) == ANVIL_OK);
        triggers->release(reader_only, t);
    });

    co_yield "script plugin: the description slot frees the prefix through the base and builds the game's string";
    anvil_test::guarded([&] {
        FakeScope scope{295, "RUS"};
        GameString prefix{};
        GameString out{};
        g_strings.clear();
        g_base_descs = 0;
        reinterpret_cast<DescribeFn*>(slots[13])(effect, &out, &scope, &prefix, 0, false);
        CHECK((g_base_descs == 1 && prefix.size == 0xDEAD && out.text() == "Mountains ahead\n" &&
              (g_strings == std::vector<std::string>{"Mountains ahead\n"})));
        // Without Mei's UTF-8: Windows-1252, literal as in anvil-map ('$' stays, the
        // colour sign becomes '?'), cut at a bad byte, one line; a line break ends it.
        g_line = "Teren: g\xC3\xB3ry \xC2\xA7Y$x$ \xE4\xB8\x80";
        g_strings.clear();
        reinterpret_cast<DescribeFn*>(slots[13])(effect, &out, &scope, &prefix, 0, false);
        CHECK((g_strings == std::vector<std::string>{"Teren: g\xF3ry ?Y$x$ ?\n"}));
        g_line = "two\nlines\r and a bad byte \xFF here";
        g_strings.clear();
        reinterpret_cast<DescribeFn*>(slots[13])(effect, &out, &scope, &prefix, 0, false);
        CHECK((g_strings == std::vector<std::string>{"twolines and a bad byte \n"}));
        g_line = "Mountains ahead";
    });

    co_yield "script plugin: a callback that throws is skipped, logged once per key";
    anvil_test::guarded([&] {
        FakeScope scope{295, "RUS"};
        g_executed.clear();
        g_throw = true;
        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &scope, 0);
        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &scope, 0);
        GameString prefix{}, out{};
        g_strings.clear();
        g_base_descs = 0;
        reinterpret_cast<DescribeFn*>(slots[13])(effect, &out, &scope, &prefix, 0, false);
        g_throw = false;
        CHECK((g_executed.size() == 2 && g_base_descs == 1 && g_strings.empty() && out.size == 0));
        const auto lines = std::count_if(log.begin(), log.end(), [](const std::string& l) {
            return l.rfind("anvil-script: chisel_set_terrain: the plugin's execute threw a C++ exception", 0) == 0;
        });
        CHECK(lines == 1);
        CHECK(contains(log, "anvil-script: chisel_set_terrain: the plugin's describe threw a C++ exception; the game "
                            "goes on without it (logged once)"));
        // A callback that throws leaves the world window closed behind it.
        CHECK(g_window_depth == 0);
        // The effect still works once the plugin stops throwing.
        reinterpret_cast<ExecuteFn*>(slots[15])(effect, &scope, 0);
        CHECK(g_executed.size() == 3);
    });

    co_yield "script plugin: an effect without describe has the base's empty line";
    anvil_test::guarded([&] {
        Parent p;
        member(p, "chisel_reset_terrain", "yes");
        if (p.children() != 1) {
            CHECK(false);
            return;
        }
        FakeScope scope{295, "RUS"};
        GameString prefix{}, out{};
        g_strings.clear();
        auto* const* s = static_cast<void* const*>(p.child(0)->vtable);
        reinterpret_cast<DescribeFn*>(s[13])(p.child(0), &out, &scope, &prefix, 0, false);
        CHECK((g_strings.empty() && out.size == 0));
    });

    co_yield "scripted effects: a province, and a name, a tag and an ID the game does not have";
    anvil_test::guarded([&] {
        g_scopes.clear();
        g_scripted_found.clear();
        const int built = g_scripted_ctors;
        AnvilResult province = ANVIL_ERROR_INTERNAL, no_effect = ANVIL_OK, no_country = ANVIL_OK, no_province = ANVIL_OK,
                    last = ANVIL_ERROR_INTERNAL;
        in_execute([&](const AnvilScriptCall*) {
            province = scripted_run(chisel, "chisel_add", {{"AMOUNT", "2"}}, 295);
            no_effect = scripted_run(chisel, "chisel_missing", {}, 295);
            no_country = scripted_run(chisel, "chisel_plain", {}, 0, "XXZ");
            no_province = scripted_run(chisel, "chisel_plain", {}, 5000);
            last = scripted_run(chisel, "chisel_plain", {}, 4999);
        });
        CHECK((province == ANVIL_OK && no_effect == ANVIL_ERROR_NOT_FOUND && no_country == ANVIL_ERROR_NOT_FOUND &&
              no_province == ANVIL_ERROR_NOT_FOUND && last == ANVIL_OK));
        // A province's scope has no country of its own.
        CHECK(g_scopes.size() == 2);
        if (g_scopes.size() == 2) {
            CHECK((g_scopes[0].province == 295 && g_scopes[0].tag.empty() && g_scopes[1].province == 4999));
        }
        // The unknown name built nothing; the unknown tag and ID were refused before the game was asked for the effect.
        CHECK(g_scripted_ctors == built + 2);
        CHECK((g_scripted_found == std::vector<std::string>{"chisel_add", "chisel_missing", "chisel_plain"}));
        CHECK(contains(log, refused + "chisel_missing refused: the game has no scripted effect of that name (logged "
                                      "once per reason)"));
    });

    co_yield "scripted effects: a plugin's effect inside a run may run another, four deep";
    anvil_test::guarded([&] {
        // The scripted effect chisel_nested uses the plugin's own effect, so the game
        // executes that from inside the run, on the run's scope; and it runs chisel_nested again.
        g_inside_scripted = [&](void* object, void* scope) {
            if (g_scripted[object].name == "chisel_nested") reinterpret_cast<ExecuteFn*>(slots[15])(effect, scope, 0);
        };
        std::vector<int> provinces;
        std::vector<AnvilResult> results;
        in_execute([&](const AnvilScriptCall* call) {
            provinces.push_back(call->scope.province);
            results.push_back(scripted_run(chisel, "chisel_nested", {}, 33));
        });
        g_inside_scripted = nullptr;
        // The fifth run, from inside four, is refused; the four around it ran.
        CHECK((provinces == std::vector<int>{295, 33, 33, 33, 33}));
        CHECK((results == std::vector<AnvilResult>{ANVIL_ERROR_LIMIT, ANVIL_OK, ANVIL_OK, ANVIL_OK, ANVIL_OK}));
        // One object of the game, built once and executed while it was already running.
        int nested = 0;
        for (const auto& [object, seen] : g_scripted) {
            if (seen.name != "chisel_nested") continue;
            ++nested;
            CHECK((seen.built == 1 && seen.executed == 4));
        }
        CHECK(nested == 1);
    });

    co_yield "scripted effects: 256 built effects are kept; the game destroys the one unused longest";
    anvil_test::guarded([&] {
        g_scripted_dtor_flags.clear();
        const int built = g_scripted_ctors;
        int failed = 0;
        in_execute([&](const AnvilScriptCall*) {
            for (int i = 0; i < 300; ++i) {
                const std::string value = std::to_string(1000 + i);
                if (scripted_run(chisel, "chisel_add", {{"AMOUNT", value.c_str()}}, 295) != ANVIL_OK) ++failed;
            }
        });
        CHECK((failed == 0 && g_scripted_ctors == built + 300));
        CHECK(g_scripted_ctors - g_scripted_dtors == 256);
        // Through the object's own slot 0 with flags 0: the game destroys, and the memory is the plugin's to free.
        CHECK((!g_scripted_dtor_flags.empty() &&
              std::all_of(g_scripted_dtor_flags.begin(), g_scripted_dtor_flags.end(), [](unsigned f) { return f == 0; })));
    });

    co_yield "script plugin: the game deletes it through slot 0";
    anvil_test::guarded([&] {
        g_dtors = 0;
        reinterpret_cast<DeletingDtorFn*>(slots[0])(effect, 1);
        CHECK(g_dtors == 1);
    });

    const auto* day_end = static_cast<const AnvilScriptDayEndService*>(
        bus.get_service(ANVIL_SCRIPT_DAY_END_SERVICE, ANVIL_SCRIPT_DAY_END_SERVICE_VERSION));
    CHECK((day_end != nullptr && day_end->size == sizeof(AnvilScriptDayEndService)));
    if (day_end == nullptr) co_return 1;
    auto* daily_tick = reinterpret_cast<void (*)(void*)>(image.address(0x758430));
    FakeGameState& game_state = *new FakeGameState;
    static std::vector<DayCalled> called;
    const auto record = [](void* context, const AnvilScriptDay* d) {
        CHECK(d->size == sizeof(AnvilScriptDay));
        called.push_back({static_cast<const char*>(context), d->year, d->month, d->day, d->flags, g_window_depth});
        if (g_in_day_end) g_in_day_end(static_cast<const char*>(context));
        if (g_throw && std::string(static_cast<const char*>(context)) == "chisel") throw std::runtime_error("day");
    };
    static char chisel_name[] = "chisel", late_name[] = "late", chisel2_name[] = "chisel2";

    co_yield "day end: gameplay plugins of any phase subscribe, in order";
    anvil_test::guarded([&] {
        CHECK(day_end->subscribe(reader_only, record, chisel_name) == ANVIL_ERROR_WRONG_KIND);
        CHECK(day_end->subscribe(reinterpret_cast<AnvilPlugin*>(0x40), record, chisel_name) ==
              ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(day_end->subscribe(chisel, nullptr, chisel_name) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(day_end->subscribe(chisel, record, chisel_name) == ANVIL_OK);
        CHECK(day_end->subscribe(late, record, late_name) == ANVIL_OK);  // a main plugin
        CHECK(day_end->subscribe(chisel, record, chisel2_name) == ANVIL_OK);
        CHECK(contains(log, "anvil-script: chisel subscribed to the day end"));
        CHECK(contains(log, "anvil-script: stats: day end refused: the plugin has affects_gameplay = false; only "
                            "gameplay plugins run at the day end (anvil-game.day is for the others)"));
    });

    co_yield "day end: after the game's day, once, with the date it moved to and the flags";
    anvil_test::guarded([&] {
        game_state.date = hours_of(1444, 12, 31);
        called.clear();
        g_days_run = 0;
        AnvilResult inside = ANVIL_OK;
        g_inside_day = [&] {
            inside = day_end->subscribe(chisel, record, chisel_name);
            CHECK(called.empty());  // the subscribers come after the game's day
        };
        daily_tick(&game_state);
        g_inside_day = nullptr;
        CHECK((g_days_run == 1 && inside == ANVIL_ERROR_WRONG_PHASE));
        CHECK(called.size() == 3);
        if (called.size() != 3) return;
        CHECK((called[0].who == "chisel" && called[1].who == "late" && called[2].who == "chisel2"));
        CHECK((called[0].year == 1445 && called[0].month == 1 && called[0].day == 1 &&
              called[0].flags == (ANVIL_SCRIPT_DAY_NEW_MONTH | ANVIL_SCRIPT_DAY_NEW_YEAR)));
        // The world window is open for the subscribers and closed after them.
        CHECK((called[0].window == 1 && called[1].window == 1 && called[2].window == 1 && g_window_depth == 0));
    });

    co_yield "day end: an ordinary day, a month's first day, a suspended owner skipped";
    anvil_test::guarded([&] {
        called.clear();
        daily_tick(&game_state);
        CHECK((called.size() == 3 && called[0].day == 2 && called[0].flags == 0));
        game_state.date = hours_of(1445, 1, 31);
        g_plugins[late].suspended = true;
        session(ANVIL_GAME_SESSION_STARTED, 0);
        called.clear();
        daily_tick(&game_state);
        g_plugins[late].suspended = false;
        session(ANVIL_GAME_SESSION_ENDED, 0);
        CHECK((called.size() == 2 && called[0].who == "chisel" && called[1].who == "chisel2"));
        if (called.size() == 2) {
            CHECK((called[0].month == 2 && called[0].day == 1 && called[0].flags == ANVIL_SCRIPT_DAY_NEW_MONTH));
        }
    });

    co_yield "day end: a subscriber that throws does not stop the others";
    anvil_test::guarded([&] {
        called.clear();
        g_throw = true;
        daily_tick(&game_state);
        daily_tick(&game_state);
        g_throw = false;
        CHECK((called.size() == 6 && called[1].who == "late" && called[2].who == "chisel2"));
        const auto lines = std::count_if(log.begin(), log.end(), [](const std::string& l) {
            return l.rfind("anvil-script: day end: a subscriber of chisel threw a C++ exception", 0) == 0;
        });
        CHECK(lines == 1);
    });

    co_yield "scripted effects: a run at the Day end takes its seed from the day and the subscriber";
    anvil_test::guarded([&] {
        std::vector<AnvilResult> results;
        g_in_day_end = [&](const char* who) {
            AnvilPlugin* self = std::string(who) == "late" ? late : chisel;
            results.push_back(scripted_run(self, "chisel_plain", {}, 0, "RUS"));
            results.push_back(scripted_run(self, "chisel_plain", {}, 0, "RUS"));
            // Not the plugin whose callback this is.
            results.push_back(scripted_run(self == late ? chisel : late, "chisel_plain", {}, 0, "RUS"));
        };
        const auto seeds_of_day = [&](std::int32_t date) {
            g_scopes.clear();
            game_state.date = date;
            daily_tick(&game_state);
            std::vector<int> seeds;
            for (const ScopeMade& made : g_scopes) seeds.push_back(made.seed);
            return seeds;
        };
        const std::vector<int> day = seeds_of_day(hours_of(1500, 6, 1));
        const std::vector<int> same_day = seeds_of_day(hours_of(1500, 6, 1));
        const std::vector<int> next_day = seeds_of_day(hours_of(1500, 6, 2));
        g_in_day_end = nullptr;
        // Three subscribers on three days: two runs each, and one refused.
        CHECK(results.size() == 27);
        for (std::size_t i = 0; i < results.size(); ++i) {
            CHECK(results[i] == (i % 3 == 2 ? ANVIL_ERROR_WRONG_PHASE : ANVIL_OK));
        }
        // Six runs a day, each with its own seed. The same day gives every machine the same six; the next day others.
        CHECK((day.size() == 6 && std::set<int>(day.begin(), day.end()).size() == 6));
        CHECK((day == same_day && day != next_day));
    });

    co_yield "day end: no subscription once a day has ended";
    anvil_test::guarded([&] {
        CHECK(day_end->subscribe(chisel, record, chisel_name) == ANVIL_ERROR_WRONG_PHASE);
        CHECK(contains(log, "anvil-script: chisel: day end refused: the game has already ended a day; subscribe in "
                            "the plugin's load"));
    });

    // has_dlc: anvil-game's session event decides; the game's own names stay the game's.
    auto* assign = reinterpret_cast<bool (*)(void*, const void*)>(image.address(0xCC5BA0));
    const auto evaluate = [](FakeDlcTrigger& t) {
        using EvaluateFn = bool(void*, void*);
        FakeScope scope{1, "RUS"};
        return reinterpret_cast<EvaluateFn* const*>(t.vtable)[6](&t, &scope);
    };
    Token& token = *new Token;
    const auto parse = [&](FakeDlcTrigger& t, const char* name) {
        t.vtable = reinterpret_cast<const void*>(g_dlc_vtable_address);
        std::snprintf(token.text, sizeof token.text, "%s", name);
        return assign(&t, &token);
    };

    AnvilPlugin* const chisel_handle = chisel;
    AnvilPlugin* const late_handle = late;
    co_yield "has_dlc: a plugin's name is Anvil's, every other name the game's";
    anvil_test::guarded([&] {
        FakeDlcTrigger aow, chisel, unknown, stats;
        g_dlc_names.clear();
        CHECK((parse(aow, "Art of War") && parse(chisel, "anvil:chisel") && parse(unknown, "anvil:Chisel") &&
              parse(stats, "anvil:stats")));
        CHECK((g_dlc_names == std::vector<std::string>{"Art of War", "anvil:Chisel"}));
        CHECK((aow.vtable == reinterpret_cast<const void*>(g_dlc_vtable_address) &&
              chisel.vtable != aow.vtable && chisel.bits == 0 && chisel.padding == 0 && stats.padding == 1));
        // The plugin's copy keeps the game's slots but the evaluate slot (6).
        const auto* ours = static_cast<void* const*>(chisel.vtable);
        const auto* game = reinterpret_cast<void* const*>(g_dlc_vtable_address);
        CHECK((ours[0] == game[0] && ours[7] == game[7] && ours[9] == game[9] && ours[6] != game[6]));
        // Before any session: false; the game's own DLC is the game's answer.
        CHECK((!evaluate(chisel) && !evaluate(unknown) && evaluate(aow)));
        session(ANVIL_GAME_SESSION_STARTED, 0);
        CHECK((evaluate(chisel) && evaluate(stats) && !evaluate(unknown) && evaluate(aow)));
        CHECK(contains(log, "anvil-script: has_dlc for this session: chisel yes, stats yes"));
        // A suspended plugin and one that failed to load are not there.
        g_plugins[chisel_handle].suspended = true;
        session(ANVIL_GAME_SESSION_STARTED, 0);
        CHECK((!evaluate(chisel) && evaluate(stats)));
        g_plugins[chisel_handle].suspended = false;
        // Multiplayer: false for every plugin; the menu: false.
        session(ANVIL_GAME_SESSION_STARTED, 1);
        CHECK((!evaluate(chisel) && !evaluate(stats) && evaluate(aow)));
        CHECK(contains(log, "anvil-script: has_dlc for this multiplayer session: chisel no, stats no"));
        session(ANVIL_GAME_SESSION_ENDED, 0);
        CHECK(!evaluate(chisel));
        session(ANVIL_GAME_SESSION_STARTED, 0);
        FakeDlcTrigger later;
        CHECK((parse(later, "anvil:late") && evaluate(later)));  // first seen in a session
        g_plugins[late_handle].loaded = false;
        session(ANVIL_GAME_SESSION_STARTED, 0);
        CHECK((!evaluate(later) && evaluate(chisel)));
    });

    auto* set_session = reinterpret_cast<void (*)(void*, void*)>(image.address(0x756A30));
    co_yield "has_dlc: a save loading from a session answers no until the new session's event (G5, #545)";
    anvil_test::guarded([&] {
        FakeDlcTrigger chisel;
        CHECK(parse(chisel, "anvil:chisel"));
        session(ANVIL_GAME_SESSION_STARTED, 0);
        CHECK(evaluate(chisel));
        // The load puts the session into the root: the game's setter runs, and from
        // there to the event its triggers (the load's, its first frame's) read no.
        std::vector<std::uint8_t> root(0x1E08);
        int session_object = 0;
        g_set_session_calls = 0;
        set_session(root.data(), &session_object);
        void* stored = nullptr;
        std::memcpy(&stored, root.data() + 0x1E00, sizeof stored);
        CHECK((g_set_session_calls == 1 && stored == &session_object));
        CHECK((!evaluate(chisel) && !evaluate(chisel)));
        // The new session is ironman and Chisel is suspended in it: still no after the event.
        g_plugins[chisel_handle].suspended = true;
        session(ANVIL_GAME_SESSION_ENDED, 0);
        session(ANVIL_GAME_SESSION_STARTED, 0);
        CHECK(!evaluate(chisel));
        CHECK(contains(log, "anvil-script: has_dlc while the session loaded: 2 answer(s), all no"));
        g_plugins[chisel_handle].suspended = false;
        // A load into a session where it acts: no while loading, then yes.
        set_session(root.data(), &session_object);
        CHECK(!evaluate(chisel));
        session(ANVIL_GAME_SESSION_STARTED, 0);
        CHECK(evaluate(chisel));
    });

    if (g_failures) {
        for (const auto& l : log) std::printf("    log: %s\n", l.c_str());
    }
    co_return 0;
}

ANVIL_SEQUENCE(main_steps, main_sequence(anvil_test::argc(), anvil_test::argv()),
    "script plugin: symbols verify, it hooks effect_read_member and daily_tick and registers its services",
    "script plugin: only an early gameplay plugin registers, with its own prefix",
    "script plugin: version 2 of the service takes an effect with a block; version 1 and an unknown flag do not",
    "script plugin: the game's own keys go to the game",
    "script plugin: a registered key becomes an effect of its own in the parent",
    "script plugin: registration ends once the game parses",
    "script plugin: a block, a long value and a word of the game are left to the game, logged once",
    "script plugin: a block effect's members come from the game's block reader, in the file's order",
    "script plugin: the same key with a plain value has no members, and an empty block has none",
    "script plugin: a nested block is read past and a member past a limit is left out, each logged once",
    "script plugin: a block on a key registered without the flag is left to the game",
    "script plugin: Execute calls the plugin with the value and the scope",
    "script plugin: a suspended owner's effect does nothing, as of the last session event",
    "scripted effects: a run is the caller's own, inside its execute, and never in a description",
    "scripted effects: the game builds the effect once per set of arguments and executes it on a scope of its own",
    "script plugin: anvil-game's world window is open in execute and describe, once the game is ready",
    "triggers: compile needs anvil-game.game, a game that is ready and its main thread, then a text as the "
        "header says",
    "triggers: the game's reader parses the text once into a root trigger, and every object goes",
    "triggers: any plugin evaluates on a province or a country, with ROOT the scope or a country",
    "triggers: evaluate checks the trigger's owner, the world and the scope, in the header's order",
    "triggers: a fault the game's reader reports, or a trigger the game refuses, is refused with its source",
    "triggers: a plugin holds at most 1024 compiled triggers; a release frees a place",
    "triggers: on a build whose root trigger this plugin does not know, compile answers UNSUPPORTED",
    "script plugin: the description slot frees the prefix through the base and builds the game's string",
    "script plugin: a callback that throws is skipped, logged once per key",
    "script plugin: an effect without describe has the base's empty line",
    "scripted effects: a province, and a name, a tag and an ID the game does not have",
    "scripted effects: a plugin's effect inside a run may run another, four deep",
    "scripted effects: 256 built effects are kept; the game destroys the one unused longest",
    "script plugin: the game deletes it through slot 0",
    "day end: gameplay plugins of any phase subscribe, in order",
    "day end: after the game's day, once, with the date it moved to and the flags",
    "day end: an ordinary day, a month's first day, a suspended owner skipped",
    "day end: a subscriber that throws does not stop the others",
    "scripted effects: a run at the Day end takes its seed from the day and the subscriber",
    "day end: no subscription once a day has ended",
    "has_dlc: a plugin's name is Anvil's, every other name the game's",
    "has_dlc: a save loading from a session answers no until the new session's event (G5, #545)");
TEST_CASE("script plugin: symbols verify, it hooks effect_read_member and daily_tick and registers its services", "[script_tests]") { main_steps.step("script plugin: symbols verify, it hooks effect_read_member and daily_tick and registers its services"); }
TEST_CASE("script plugin: only an early gameplay plugin registers, with its own prefix", "[script_tests]") { main_steps.step("script plugin: only an early gameplay plugin registers, with its own prefix"); }
TEST_CASE("script plugin: version 2 of the service takes an effect with a block; version 1 and an unknown flag do not", "[script_tests]") { main_steps.step("script plugin: version 2 of the service takes an effect with a block; version 1 and an unknown flag do not"); }
TEST_CASE("script plugin: the game's own keys go to the game", "[script_tests]") { main_steps.step("script plugin: the game's own keys go to the game"); }
TEST_CASE("script plugin: a registered key becomes an effect of its own in the parent", "[script_tests]") { main_steps.step("script plugin: a registered key becomes an effect of its own in the parent"); }
TEST_CASE("script plugin: registration ends once the game parses", "[script_tests]") { main_steps.step("script plugin: registration ends once the game parses"); }
TEST_CASE("script plugin: a block, a long value and a word of the game are left to the game, logged once", "[script_tests]") { main_steps.step("script plugin: a block, a long value and a word of the game are left to the game, logged once"); }
TEST_CASE("script plugin: a block effect's members come from the game's block reader, in the file's order", "[script_tests]") { main_steps.step("script plugin: a block effect's members come from the game's block reader, in the file's order"); }
TEST_CASE("script plugin: the same key with a plain value has no members, and an empty block has none", "[script_tests]") { main_steps.step("script plugin: the same key with a plain value has no members, and an empty block has none"); }
TEST_CASE("script plugin: a nested block is read past and a member past a limit is left out, each logged once", "[script_tests]") { main_steps.step("script plugin: a nested block is read past and a member past a limit is left out, each logged once"); }
TEST_CASE("script plugin: a block on a key registered without the flag is left to the game", "[script_tests]") { main_steps.step("script plugin: a block on a key registered without the flag is left to the game"); }
TEST_CASE("script plugin: Execute calls the plugin with the value and the scope", "[script_tests]") { main_steps.step("script plugin: Execute calls the plugin with the value and the scope"); }
TEST_CASE("script plugin: a suspended owner's effect does nothing, as of the last session event", "[script_tests]") { main_steps.step("script plugin: a suspended owner's effect does nothing, as of the last session event"); }
TEST_CASE("scripted effects: a run is the caller's own, inside its execute, and never in a description", "[script_tests]") { main_steps.step("scripted effects: a run is the caller's own, inside its execute, and never in a description"); }
TEST_CASE("scripted effects: the game builds the effect once per set of arguments and executes it on a scope of its own", "[script_tests]") { main_steps.step("scripted effects: the game builds the effect once per set of arguments and executes it on a scope of its own"); }
TEST_CASE("script plugin: anvil-game's world window is open in execute and describe, once the game is ready", "[script_tests]") { main_steps.step("script plugin: anvil-game's world window is open in execute and describe, once the game is ready"); }
TEST_CASE("triggers: compile needs anvil-game.game, a game that is ready and its main thread, then a text as the "
        "header says", "[script_tests]") { main_steps.step("triggers: compile needs anvil-game.game, a game that is ready and its main thread, then a text as the "
        "header says"); }
TEST_CASE("triggers: the game's reader parses the text once into a root trigger, and every object goes", "[script_tests]") { main_steps.step("triggers: the game's reader parses the text once into a root trigger, and every object goes"); }
TEST_CASE("triggers: any plugin evaluates on a province or a country, with ROOT the scope or a country", "[script_tests]") { main_steps.step("triggers: any plugin evaluates on a province or a country, with ROOT the scope or a country"); }
TEST_CASE("triggers: evaluate checks the trigger's owner, the world and the scope, in the header's order", "[script_tests]") { main_steps.step("triggers: evaluate checks the trigger's owner, the world and the scope, in the header's order"); }
TEST_CASE("triggers: a fault the game's reader reports, or a trigger the game refuses, is refused with its source", "[script_tests]") { main_steps.step("triggers: a fault the game's reader reports, or a trigger the game refuses, is refused with its source"); }
TEST_CASE("triggers: a plugin holds at most 1024 compiled triggers; a release frees a place", "[script_tests]") { main_steps.step("triggers: a plugin holds at most 1024 compiled triggers; a release frees a place"); }
TEST_CASE("triggers: on a build whose root trigger this plugin does not know, compile answers UNSUPPORTED", "[script_tests]") { main_steps.step("triggers: on a build whose root trigger this plugin does not know, compile answers UNSUPPORTED"); }
TEST_CASE("script plugin: the description slot frees the prefix through the base and builds the game's string", "[script_tests]") { main_steps.step("script plugin: the description slot frees the prefix through the base and builds the game's string"); }
TEST_CASE("script plugin: a callback that throws is skipped, logged once per key", "[script_tests]") { main_steps.step("script plugin: a callback that throws is skipped, logged once per key"); }
TEST_CASE("script plugin: an effect without describe has the base's empty line", "[script_tests]") { main_steps.step("script plugin: an effect without describe has the base's empty line"); }
TEST_CASE("scripted effects: a province, and a name, a tag and an ID the game does not have", "[script_tests]") { main_steps.step("scripted effects: a province, and a name, a tag and an ID the game does not have"); }
TEST_CASE("scripted effects: a plugin's effect inside a run may run another, four deep", "[script_tests]") { main_steps.step("scripted effects: a plugin's effect inside a run may run another, four deep"); }
TEST_CASE("scripted effects: 256 built effects are kept; the game destroys the one unused longest", "[script_tests]") { main_steps.step("scripted effects: 256 built effects are kept; the game destroys the one unused longest"); }
TEST_CASE("script plugin: the game deletes it through slot 0", "[script_tests]") { main_steps.step("script plugin: the game deletes it through slot 0"); }
TEST_CASE("day end: gameplay plugins of any phase subscribe, in order", "[script_tests]") { main_steps.step("day end: gameplay plugins of any phase subscribe, in order"); }
TEST_CASE("day end: after the game's day, once, with the date it moved to and the flags", "[script_tests]") { main_steps.step("day end: after the game's day, once, with the date it moved to and the flags"); }
TEST_CASE("day end: an ordinary day, a month's first day, a suspended owner skipped", "[script_tests]") { main_steps.step("day end: an ordinary day, a month's first day, a suspended owner skipped"); }
TEST_CASE("day end: a subscriber that throws does not stop the others", "[script_tests]") { main_steps.step("day end: a subscriber that throws does not stop the others"); }
TEST_CASE("scripted effects: a run at the Day end takes its seed from the day and the subscriber", "[script_tests]") { main_steps.step("scripted effects: a run at the Day end takes its seed from the day and the subscriber"); }
TEST_CASE("day end: no subscription once a day has ended", "[script_tests]") { main_steps.step("day end: no subscription once a day has ended"); }
TEST_CASE("has_dlc: a plugin's name is Anvil's, every other name the game's", "[script_tests]") { main_steps.step("has_dlc: a plugin's name is Anvil's, every other name the game's"); }
TEST_CASE("has_dlc: a save loading from a session answers no until the new session's event (G5, #545)", "[script_tests]") { main_steps.step("has_dlc: a save loading from a session answers no until the new session's event (G5, #545)"); }

