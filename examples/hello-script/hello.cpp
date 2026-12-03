// Example: a gameplay plugin that reads the world and changes it at the points
// where every machine of a game does the same thing (anvil_script.h).
//
// 1. A script effect of its own that takes a block (ADR 0008). A mod writes, in
//    an event option or a decision:
//
//      capital_scope = { hello_script_develop = { amount = 2 note = "the capital" } }
//
//    The game runs `execute` with the block's members and the scope, on its
//    own thread, inside the command that runs the option. The plugin reads the
//    province through anvil-game.world (ADR 0017), raises its base tax by
//    running the mod's scripted effect hello_script_add_base_tax through
//    anvil-script.scripted_effects (ADR 0018), reads the province again and
//    logs both values. `describe` builds the option's tooltip line from the
//    same read. Without the plugin the game logs
//    `Unknown effect type. Key: hello_script_develop` and skips only that member.
//
// 2. The older effect with a plain value, which only logs:
//
//      hello_script_log = "the capital"
//
// 3. The Day end (ADR 0009): once a day, after the game's day, on the main
//    thread. On the first day of each year the plugin reads who owns province 1
//    (Stockholm in the base game) and runs the mod's scripted effect
//    hello_script_new_year on that country: one prestige and a country flag,
//    which a mod's trigger can test (had_country_flag).
//
// The plugin writes nothing to the game itself: every change is a scripted
// effect of the mod in mod/, which the game runs and its checksum covers. The
// plugin has no symbols.toml: anvil-script and anvil-game know the game.
#include <anvil/anvil.hpp>
#include <anvil/anvil_game.h>
#include <anvil/anvil_script.h>

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

AnvilPlugin* g_self = nullptr;
const AnvilGameWorldService* g_world = nullptr;
const AnvilScriptScriptedEffectsService* g_scripted = nullptr;

// A member of the effect's block by its name; nullptr when the block has none.
const char* member(const AnvilScriptCall* call, const char* name) {
    // A call from an anvil-script older than the block effects has no members.
    if (call->size < offsetof(AnvilScriptCall, member_count) + sizeof(call->member_count)) return nullptr;
    for (uint32_t i = 0; i < call->member_count; ++i) {
        if (std::strcmp(call->members[i].name, name) == 0) return call->members[i].value;
    }
    return nullptr;
}

// `amount = N` of the block, 1 to 10; 1 without it.
int amount_of(const AnvilScriptCall* call) {
    const char* text = member(call, "amount");
    const int amount = text != nullptr ? std::atoi(text) : 1;
    return amount < 1 ? 1 : amount > 10 ? 10 : amount;
}

// The province's base tax as the game shows it; -1 when it cannot be read.
int base_tax(int32_t province) {
    AnvilGameProvince p{};
    p.size = sizeof p;
    if (g_world == nullptr || g_world->province(province, &p) != ANVIL_OK) return -1;
    return p.base_tax / 1000;
}

// The country's prestige as the game shows it (-100 to 100); -1000 when it cannot be read.
int prestige(const char* tag) {
    AnvilGameCountry c{};
    c.size = sizeof c;
    if (g_world == nullptr || g_world->country(tag, &c) != ANVIL_OK) return -1000;
    return c.prestige / 1000;
}

// Runs a scripted effect of the mod with AMOUNT = amount, on a province or on a country.
AnvilResult run(const char* effect, int amount, int32_t province, const char* country) {
    if (g_scripted == nullptr) return ANVIL_ERROR_UNSUPPORTED;
    char value[16];
    std::snprintf(value, sizeof value, "%d", amount);
    const AnvilScriptArgument arguments[] = {{"AMOUNT", value}};
    AnvilScriptRun request{};
    request.size = sizeof request;
    request.effect = effect;
    request.arguments = arguments;
    request.argument_count = 1;
    request.province = province;
    if (country != nullptr) std::snprintf(request.country, sizeof request.country, "%s", country);
    return g_scripted->run(g_self, &request);
}

// hello_script_develop = { amount = N note = "..." } in a province scope.
void develop(void*, const AnvilScriptCall* call) noexcept {
    try {
        const anvil::Host host{};
        const int32_t province = call->scope.province;
        const int before = province > 0 ? base_tax(province) : -1;
        if (before < 0) {
            host.warn("{}: needs a province scope and anvil-game.world (province {})", call->key, province);
            return;
        }
        const int amount = amount_of(call);
        const AnvilResult result = run("hello_script_add_base_tax", amount, province, nullptr);
        const char* note = member(call, "note");
        host.info("{}: province {}: base tax {} -> {} (amount {}, result {}{}{})", call->key, province, before,
                  base_tax(province), amount, static_cast<int>(result), note != nullptr ? ", note: " : "",
                  note != nullptr ? note : "");
    } catch (...) {  // a callback must not throw into the game
    }
}

// The tooltip line the game shows for the effect, e.g. in the option's tooltip.
uint32_t describe_develop(void*, const AnvilScriptCall* call, char* utf8, uint32_t capacity) noexcept {
    const int before = call->scope.province > 0 ? base_tax(call->scope.province) : -1;
    const int amount = amount_of(call);
    const int n = before < 0 ? std::snprintf(utf8, capacity, "Base tax +%d", amount)
                             : std::snprintf(utf8, capacity, "Base tax %d -> %d (hello-script)", before, before + amount);
    return n > 0 ? static_cast<uint32_t>(n) : 0;
}

// hello_script_log = <text>: the effect with a plain value.
void log_value(void*, const AnvilScriptCall* call) noexcept {
    try {
        anvil::Host{}.info("{} = {} in province {} of '{}'", call->key, call->value, call->scope.province,
                           call->scope.country);
    } catch (...) {
    }
}

uint32_t describe_log(void*, const AnvilScriptCall* call, char* utf8, uint32_t capacity) noexcept {
    const int n = std::snprintf(utf8, capacity, "Writes \"%s\" to anvil.log", call->value);
    return n > 0 ? static_cast<uint32_t>(n) : 0;
}

// The Day end: the game has finished the day (and the year, on 1 January).
void day_end(void*, const AnvilScriptDay* day) noexcept {
    if ((day->flags & ANVIL_SCRIPT_DAY_NEW_YEAR) == 0) return;
    try {
        const anvil::Host host{};
        AnvilGameProvince first{};
        first.size = sizeof first;
        if (g_world == nullptr || g_world->province(1, &first) != ANVIL_OK || first.owner.text[0] == '\0') {
            host.info("day end {}-01-01: province 1 has no owner to read", day->year);
            return;
        }
        const char* owner = first.owner.text;
        const int before = prestige(owner);
        const AnvilResult result = run("hello_script_new_year", 1, 0, owner);
        host.info("day end {}-01-01: {} owns province 1: prestige {} -> {} (result {})", day->year, owner, before,
                  prestige(owner), static_cast<int>(result));
    } catch (...) {
    }
}

struct HelloScript : anvil::Plugin {
    void load(anvil::Host& host) override {
        g_self = host.self();
        // The reads and the runs came with Anvil 1.29: optional here, so the
        // example still loads on an older Anvil and says what is missing.
        // A plugin that reads the world inside an effect or at the Day end asks
        // for version 2 of anvil-game.world. An Anvil before 1.29 has only
        // version 1, whose reads answer WRONG_PHASE there.
        g_world = host.service<AnvilGameWorldService>(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION_2);
        g_scripted = host.service<AnvilScriptScriptedEffectsService>(ANVIL_SCRIPT_SCRIPTED_EFFECTS_SERVICE,
                                                                     ANVIL_SCRIPT_SCRIPTED_EFFECTS_SERVICE_VERSION);
        if (g_world == nullptr) host.info("no version 2 of anvil-game.world on this Anvil: the example reads nothing");
        if (g_scripted == nullptr) host.info("no anvil-script.scripted_effects on this Anvil or build: the example changes nothing");

        const auto* script =
            host.service<AnvilScriptEffectsService>(ANVIL_SCRIPT_EFFECTS_SERVICE, ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION);
        if (script == nullptr) throw anvil::Error(ANVIL_ERROR_NOT_FOUND, "no anvil-script.effects service");
        static const AnvilScriptEffect log{sizeof(AnvilScriptEffect), 0, "hello_script_log", log_value, describe_log, nullptr};
        if (const AnvilResult r = script->register_effect(host.self(), &log); r != ANVIL_OK) {
            throw anvil::Error(r, "register_effect hello_script_log");
        }
        // An effect that takes a block needs version 2 of the service.
        const auto* blocks =
            host.service<AnvilScriptEffectsService>(ANVIL_SCRIPT_EFFECTS_SERVICE, ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION_2);
        static const AnvilScriptEffect develop_effect{sizeof(AnvilScriptEffect), ANVIL_SCRIPT_EFFECT_BLOCK,
                                                      "hello_script_develop", develop, describe_develop, nullptr};
        bool develops = false;
        if (blocks == nullptr) {
            host.info("no version 2 of anvil-script.effects on this Anvil: no hello_script_develop");
        } else if (const AnvilResult r = blocks->register_effect(host.self(), &develop_effect); r != ANVIL_OK) {
            // UNSUPPORTED on a build of the game whose block reader anvil-script does not know.
            host.warn("hello_script_develop is not registered (result {})", static_cast<int>(r));
        } else {
            develops = true;
        }
        if (develops) {
            host.info("hello_script_log and hello_script_develop are script effects now");
        } else {
            host.info("hello_script_log is a script effect now");
        }

        // The Day end's work is a read and a run: without either there is none.
        const auto* days =
            host.service<AnvilScriptDayEndService>(ANVIL_SCRIPT_DAY_END_SERVICE, ANVIL_SCRIPT_DAY_END_SERVICE_VERSION);
        if (days == nullptr || g_world == nullptr || g_scripted == nullptr) {
            host.info("nothing to do at the Day end on this Anvil or build");
        } else if (const AnvilResult d = days->subscribe(host.self(), day_end, nullptr); d != ANVIL_OK) {
            throw anvil::Error(d, "subscribe to the day end");
        }
    }
};

}  // namespace

ANVIL_PLUGIN(HelloScript)
