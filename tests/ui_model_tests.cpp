// The Plugins tab's view model (src/ui/plugin_model.hpp; ADR 0013, point 9;
// docs/ui-guidelines.md §5), on made-up snapshots.
#include "ui/list_origin.hpp"
#include "ui/plugin_facts.hpp"
#include "ui/plugin_model.hpp"
#include "ui/line_breaks.hpp"
#include "ui/team_list.hpp"

#include "test_support.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace anvil::ui;

namespace {

PluginSnap plugin(const std::string& id, std::vector<std::string> requires_ids = {}) {
    PluginSnap p;
    p.id = id;
    p.name = id + " name";
    p.version = "1.0.0";
    p.requires_ids = std::move(requires_ids);
    p.next.loads = true;  // the plan's verdict: loads at the next start
    p.runs = true;        // in the overlay's game: it loaded at this start
    return p;
}

// The plan's verdict that the plugin does not load at the next start.
LoadState not_loading(LoadState::Why why, const std::string& missing = "", std::vector<std::string> through = {}) {
    LoadState l;
    l.why = why;
    l.missing = missing;
    l.through = std::move(through);
    return l;
}

ModuleSnap module(const std::string& id, bool on = true, const std::string& group = "") {
    ModuleSnap m;
    m.id = id;
    m.name = id + " module";
    m.group = group;
    m.default_on = true;
    m.saved.on = on;
    m.in_effect.on = on;
    m.own = !on;  // as a source without a profile says it: a switch that is not the default is the player's
    m.underneath_on = true;
    return m;
}

SettingSnap setting(const std::string& name, const std::string& value, const std::string& def,
                    const std::string& module = "") {
    SettingSnap s;
    s.name = name;
    s.label = name + " label";
    s.description = "About " + name;
    s.module = module;
    s.default_value = def;
    s.saved = value;
    s.in_effect = value;
    s.own = value != def;  // as a source without a profile says it
    s.underneath = def;
    return s;
}

// Mei <- Anvil Map <- Tongs: Mei is off, so Anvil Map and Tongs do not load,
// as the start plan says it.
Snapshot chain_snapshot() {
    Snapshot s;
    PluginSnap mei = plugin("mei");
    mei.name = "Mei";
    mei.saved.on = false;
    mei.in_effect.on = false;
    mei.next = not_loading(LoadState::Why::Off);
    PluginSnap map = plugin("anvil-map", {"mei"});
    map.name = "Anvil Map";
    map.next = not_loading(LoadState::Why::NeedsPlugin, "mei");
    PluginSnap tongs = plugin("tongs", {"anvil-map"});
    tongs.name = "Tongs";
    tongs.next = not_loading(LoadState::Why::NeedsPlugin, "mei", {"anvil-map"});
    s.plugins = {mei, map, tongs};
    return s;
}

// What loads and why not is the start plan's (ADR 0014; tested in
// start_plan_tests.cpp): the model shows the verdict it is given.
TEST_CASE("a plugin that loads", "[ui_model_tests]") {
    Snapshot s;
    s.plugins = {plugin("a"), plugin("b", {"a"})};
    CHECK(view(s, s.plugins[1]).load.loads);
    CHECK(view(s, s.plugins[1]).glyph == Glyph::On);
    CHECK(view(s, s.plugins[1]).line.kind == EntryLine::Kind::Summary);
}
TEST_CASE("a dependency that is off names the path to it", "[ui_model_tests]") {
    const Snapshot s = chain_snapshot();
    const PluginView v = view(s, s.plugins[2]);
    CHECK(!v.load.loads);
    CHECK(v.glyph == Glyph::Attention);
    CHECK(v.line.kind == EntryLine::Kind::NeedsPlugin);
    CHECK(v.line.name == "Mei");
    CHECK(v.needs_attention);
}
TEST_CASE("a plugin that is off says so, not its dependency", "[ui_model_tests]") {
    Snapshot s = chain_snapshot();
    s.plugins[1].saved.on = false;
    s.plugins[1].next = not_loading(LoadState::Why::Off);
    const PluginView v = view(s, s.plugins[1]);
    CHECK(v.load.why == LoadState::Why::Off);
    CHECK(v.glyph == Glyph::Off);
    CHECK(!v.needs_attention);
    CHECK((passes(s, s.plugins[1], "", ChipOff) && !passes(s, s.plugins[2], "", ChipOff)));
}
TEST_CASE("a required plugin that is not installed", "[ui_model_tests]") {
    Snapshot s;
    s.plugins = {plugin("b", {"gone"})};
    s.plugins[0].next = not_loading(LoadState::Why::NotInstalled, "gone");
    CHECK(view(s, s.plugins[0]).line.kind == EntryLine::Kind::NotInstalled);
    CHECK(view(s, s.plugins[0]).line.name == "gone");
}
TEST_CASE("a plugin that cannot load, one that waits for approval", "[ui_model_tests]") {
    Snapshot s;
    PluginSnap bad = plugin("bad");
    bad.saved.on = false;
    bad.next = not_loading(LoadState::Why::CannotLoad);
    bad.next.reason = "symbols.toml is for another build";
    PluginSnap mod = plugin("mod");
    mod.origin = Origin::FromMod;
    mod.next = not_loading(LoadState::Why::WaitsForApproval);
    s.plugins = {bad, mod};
    CHECK(view(s, s.plugins[0]).glyph == Glyph::CannotLoad);
    CHECK(view(s, s.plugins[0]).line.kind == EntryLine::Kind::CannotLoad);
    CHECK(view(s, s.plugins[1]).glyph == Glyph::Attention);
    CHECK(view(s, s.plugins[1]).line.kind == EntryLine::Kind::WaitsForApproval);
    CHECK((waits_for_approval(s.plugins[1]) && to_approve(s) == 1));
    // Approved for the next start: the plan of that start loads it.
    s.plugins[1].approved = true;
    s.plugins[1].next = LoadState{};
    s.plugins[1].next.loads = true;
    CHECK((!waits_for_approval(s.plugins[1]) && view(s, s.plugins[1]).load.loads));
    CHECK(pending_count(s.plugins[1]) == 1);
}
TEST_CASE("in the game: what runs now, what failed, and the next start apart", "[ui_model_tests]") {
    Snapshot s;
    s.game = Game::Normal;
    PluginSnap runs = plugin("runs");
    runs.runs = true;
    runs.next = not_loading(LoadState::Why::Off);  // turned off for the next start
    PluginSnap failed = plugin("failed");
    failed.runs = false;
    failed.failed = true;
    failed.failed_reason = "the approved copy cannot be made";
    PluginSnap later = plugin("later");  // installed or approved now: loads from the next start
    later.runs = false;
    s.plugins = {runs, failed, later};
    CHECK((view(s, s.plugins[0]).in_this_game && view(s, s.plugins[0]).load.why == LoadState::Why::Off));
    CHECK((!view(s, s.plugins[1]).in_this_game && view(s, s.plugins[1]).line.kind == EntryLine::Kind::Failed));
    CHECK(view(s, s.plugins[1]).glyph == Glyph::CannotLoad);
    CHECK((!view(s, s.plugins[2]).in_this_game && view(s, s.plugins[2]).load.loads));
}
TEST_CASE("an update waiting for approval keeps the approved copy running", "[ui_model_tests]") {
    Snapshot s;
    PluginSnap mod = plugin("mod");
    mod.origin = Origin::FromMod;
    mod.approved = mod.approved_in_effect = true;
    mod.update_waits = "1.1.0";
    s.plugins = {mod};
    const PluginView v = view(s, s.plugins[0]);
    CHECK(v.load.loads);
    CHECK(v.glyph == Glyph::Attention);
    CHECK(v.line.kind == EntryLine::Kind::UpdateWaits);
    CHECK(v.line.name == "1.1.0");
    CHECK(to_approve(s) == 1);
}
TEST_CASE("needed by lists the plugins that are on and require it", "[ui_model_tests]") {
    Snapshot s = chain_snapshot();
    CHECK(view(s, s.plugins[1]).needed_by == std::vector<std::string>{"tongs"});
    CHECK(view(s, s.plugins[0]).needed_by == std::vector<std::string>{"anvil-map"});
    s.plugins[1].saved.on = false;
    CHECK(view(s, s.plugins[0]).needed_by.empty());
}


TEST_CASE("kept out of an ironman game", "[ui_model_tests]") {
    Snapshot s;
    s.game = Game::Ironman;
    PluginSnap p = plugin("lodestone");
    p.changes_game = true;
    s.plugins = {p};
    const PluginView v = view(s, s.plugins[0]);
    CHECK(!v.in_this_game);
    CHECK(v.line.kind == EntryLine::Kind::KeptOutOfIronman);
    CHECK(v.glyph == Glyph::Off);
    s.plugins[0].in_effect.allow_ironman = true;
    CHECK(view(s, s.plugins[0]).in_this_game);
}
TEST_CASE("a plugin with modules leaves the opt-ins to them", "[ui_model_tests]") {
    Snapshot s;
    s.game = Game::Multiplayer;
    PluginSnap p = plugin("smithy");
    p.changes_game = true;
    p.modules = {module("drill")};
    s.plugins = {p};
    CHECK(view(s, s.plugins[0]).in_this_game);
}
TEST_CASE("a module in this game: runs, off, kept out, off with its plugin", "[ui_model_tests]") {
    Snapshot s;
    s.game = Game::Ironman;
    PluginSnap p = plugin("smithy");
    p.changes_game = true;
    ModuleSnap drill = module("drill");
    drill.changes_game = true;
    ModuleSnap keys = module("keys");
    ModuleSnap merge = module("merge", false);
    p.modules = {drill, keys, merge};
    s.plugins = {p};
    const PluginSnap& sp = s.plugins[0];
    CHECK(module_in_game(s, sp, sp.modules[0]) == InGame::KeptOutOfIronman);
    CHECK(module_in_game(s, sp, sp.modules[1]) == InGame::Runs);
    CHECK(module_in_game(s, sp, sp.modules[2]) == InGame::Off);
    s.plugins[0].modules[0].in_effect.allow_ironman = true;
    CHECK(module_in_game(s, s.plugins[0], s.plugins[0].modules[0]) == InGame::Runs);
    // Saved off, still on in this game: the switch waits for the next start.
    s.plugins[0].saved.on = false;
    CHECK(module_in_game(s, s.plugins[0], s.plugins[0].modules[1]) == InGame::Runs);
    s.plugins[0].in_effect.on = false;
    s.plugins[0].runs = false;  // off at this start: it did not load
    CHECK(module_in_game(s, s.plugins[0], s.plugins[0].modules[1]) == InGame::OffWithPlugin);
}


TEST_CASE("pending counts where the change was made", "[ui_model_tests]") {
    PluginSnap p = plugin("p");
    p.modules = {module("a"), module("b")};
    p.settings = {setting("x", "1", "1")};
    CHECK(pending_count(p) == 0);
    p.saved.on = false;  // the plugin off: one change, not one per module
    CHECK(pending_count(p) == 1);
    p.modules[0].saved.allow_ironman = true;
    p.settings[0].saved = "2";
    CHECK(pending_count(p) == 3);
    CHECK(setting_pending(p.settings[0]));
    // "changed" is the source's word (the player's own entry), not a comparison with the default.
    CHECK(!setting_changed(p.settings[0]));
    p.settings[0].own = true;
    CHECK(setting_changed(p.settings[0]));
}
TEST_CASE("undo restores what is in effect, not approvals", "[ui_model_tests]") {
    PluginSnap p = plugin("p");
    p.origin = Origin::FromMod;
    p.approved = true;
    p.modules = {module("a")};
    p.modules[0].saved.on = false;
    p.settings = {setting("x", "1", "1")};
    p.settings[0].saved = "5";
    const std::vector<Edit> edits = undo_pending(p);
    CHECK(edits.size() == 2);
    CHECK((edits[0].kind == Edit::Kind::Switch && edits[0].key() == "p.a" && edits[0].which == Which::On && edits[0].on));
    CHECK((edits[1].kind == Edit::Kind::Setting && edits[1].value == "1" && edits[1].old_value == "5"));
}
TEST_CASE("undo has nothing to take back when only an approval or a locked setting waits", "[ui_model_tests]") {
    PluginSnap p = plugin("p");
    p.origin = Origin::FromMod;
    p.approved = true;  // approved for the next start
    CHECK((pending_count(p) == 1 && undo_pending(p).empty()));
    p.settings = {setting("x", "1", "1")};
    p.settings[0].saved = "5";
    p.settings[0].locked = true;  // in a multiplayer game
    CHECK((pending_count(p) == 2 && undo_pending(p).empty()));
    p.settings[0].locked = false;
    CHECK(undo_pending(p).size() == 1);
}


TEST_CASE("entries of one id: told apart in the list, counted once", "[ui_model_tests]") {
    Snapshot s;
    PluginSnap local = plugin("lode");
    local.settings = {setting("x", "1", "1")};
    local.settings[0].saved = "5";  // waits for the next start, in data/lode/settings.toml
    PluginSnap shadowed = local;    // the copy in a mod: the same player's file
    shadowed.origin = Origin::FromMod;
    PluginSnap other = plugin("tongs");
    s.plugins = {local, other, shadowed};
    CHECK((entry_key(s, 0) == "lode" && entry_key(s, 1) == "tongs" && entry_key(s, 2) == "lode|2"));
    CHECK(entry_key(s, 3).empty());
    CHECK((index_of_entry(s, "lode") == 0 && index_of_entry(s, "lode|2") == 2 && index_of_entry(s, "tongs") == 1));
    CHECK((index_of_entry(s, "lode|3") == SIZE_MAX && index_of_entry(s, "tongs|2") == SIZE_MAX));
    CHECK((first_of_id(s, 0) && first_of_id(s, 1) && !first_of_id(s, 2)));
    CHECK((pending_count(s) == 1 && undo_pending(s).size() == 1));
}
TEST_CASE("entries of one id: the first one's settings are changed, the others' shown", "[ui_model_tests]") {
    Snapshot s;
    PluginSnap local = plugin("lode");
    local.settings = {setting("x", "1", "1")};
    PluginSnap shadowed = local;
    shadowed.origin = Origin::FromMod;
    shadowed.settings = {setting("y", "2", "2")};  // another schema, the same player's file
    s.plugins = {local, plugin("tongs"), shadowed};
    CHECK((!settings_read_only(s, 0) && !settings_read_only(s, 1) && settings_read_only(s, 2)));
    CHECK(!settings_read_only(s, 3));  // no entry
}
TEST_CASE("entries of one id: each one's approval waits apart", "[ui_model_tests]") {
    Snapshot s;
    PluginSnap first = plugin("trade");
    first.origin = Origin::FromMod;
    first.approved = first.approved_in_effect = true;
    first.settings = {setting("x", "1", "1")};
    first.settings[0].saved = "5";  // waits, counted once
    PluginSnap second = first;      // the same id in another mod, in conflict
    second.approved = true;         // approved now: waits for the next start
    second.approved_in_effect = false;
    s.plugins = {first, second};
    CHECK(pending_count(s) == 2);
    s.plugins[1].approved = false;  // and nothing waits of its own
    CHECK(pending_count(s) == 1);
    // Undo does not take an approval back.
    s.plugins[1].approved = true;
    CHECK(undo_pending(s).size() == 1);
}


TEST_CASE("where it runs, both ways", "[ui_model_tests]") {
    CHECK(where(Switches{false, true, true}) == Where::Off);
    CHECK(where(Switches{true, false, false}) == Where::Normal);
    CHECK(where(Switches{true, true, false}) == Where::PlusIronman);
    CHECK(where(Switches{true, false, true}) == Where::PlusMultiplayer);
    CHECK(where(Switches{true, true, true}) == Where::Everywhere);
    for (const Where w : {Where::Normal, Where::PlusIronman, Where::PlusMultiplayer, Where::Everywhere}) {
        CHECK(where(with_where(Switches{}, w)) == w);
    }
}
TEST_CASE("a module that is off names the opt-ins its toggle brings back", "[ui_model_tests]") {
    ModuleSnap m = module("drill", false);
    m.changes_game = true;
    m.saved.allow_multiplayer = true;  // kept while it is off
    CHECK((!kept_opt_ins(m).ironman && kept_opt_ins(m).multiplayer && kept_opt_ins(m).any()));
    m.saved.allow_ironman = true;
    CHECK((kept_opt_ins(m).ironman && kept_opt_ins(m).multiplayer));
    m.offers.ironman = false;  // its author keeps it out of ironman: that opt-in does nothing
    CHECK((!kept_opt_ins(m).ironman && kept_opt_ins(m).multiplayer));
    m.saved.on = true;  // on: its choice of games says them
    CHECK(!kept_opt_ins(m).any());
    m.saved.on = false;
    m.changes_game = false;  // opt-ins mean nothing for it
    CHECK(!kept_opt_ins(m).any());
    CHECK(!kept_opt_ins(module("plain", false)).any());
}
TEST_CASE("off keeps the opt-ins", "[ui_model_tests]") {
    const Switches s = with_where(Switches{true, true, false}, Where::Off);
    CHECK((!s.on && s.allow_ironman && !s.allow_multiplayer));
}
TEST_CASE("a choice the author does not offer", "[ui_model_tests]") {
    const Offers no_ironman{false, true};
    CHECK(where_offered(no_ironman, Where::Normal));
    CHECK(where_offered(no_ironman, Where::PlusMultiplayer));
    CHECK(!where_offered(no_ironman, Where::PlusIronman));
    CHECK(!where_offered(no_ironman, Where::Everywhere));
}
TEST_CASE("set_where writes only what changes", "[ui_model_tests]") {
    PluginSnap p = plugin("p");
    p.modules = {module("m")};
    const std::vector<Edit> edits = set_where(p, "m", Where::Everywhere);
    CHECK(edits.size() == 2);
    CHECK((edits[0].which == Which::Ironman && edits[0].on && edits[0].key() == "p.m"));
    CHECK((edits[1].which == Which::Multiplayer && edits[1].on));
    CHECK(set_where(p, "m", Where::Normal).empty());
    CHECK(set_where(p, "nope", Where::Off).empty());
    CHECK(set_switch(p, "", Which::On, false).size() == 1);
    CHECK(set_switch(p, "", Which::On, true).empty());
}
TEST_CASE("set_setting carries the old value", "[ui_model_tests]") {
    PluginSnap p = plugin("p");
    p.settings = {setting("x", "1", "1")};
    const std::vector<Edit> edits = set_setting(p, "x", "3");
    CHECK((edits.size() == 1 && edits[0].value == "3" && edits[0].old_value == "1"));
    CHECK(set_setting(p, "x", "1").empty());
}


TEST_CASE("turning on names the chain, dependencies first", "[ui_model_tests]") {
    const Snapshot s = chain_snapshot();
    Snapshot off = s;
    off.plugins[1].saved.on = false;
    off.plugins[2].saved.on = false;
    const Chain c = turn_on_chain(off, "tongs");
    CHECK(c.steps.size() == 3);
    CHECK((c.steps[0].id == "mei" && c.steps[0].needed_by == "anvil-map"));
    CHECK((c.steps[1].id == "anvil-map" && c.steps[1].needed_by == "tongs"));
    CHECK((c.steps[2].id == "tongs" && c.steps[2].needed_by.empty()));
    CHECK(c.missing.empty());
    const std::vector<Edit> edits = edits_of(off, c);
    CHECK((edits.size() == 3 && edits[0].key() == "mei" && edits[0].on));
}
TEST_CASE("a plugin that is on is not in the chain; a missing one is named", "[ui_model_tests]") {
    Snapshot s;
    PluginSnap a = plugin("a", {"gone", "b"});
    a.saved.on = false;
    s.plugins = {a, plugin("b")};
    const Chain c = turn_on_chain(s, "a");
    CHECK((c.steps.size() == 1 && c.steps[0].id == "a"));
    CHECK(c.missing == std::vector<std::string>{"gone"});
}
TEST_CASE("a refused edit stops a chain; a reset or an Undo goes on", "[ui_model_tests]") {
    Snapshot off = chain_snapshot();
    off.plugins[1].saved.on = false;
    off.plugins[2].saved.on = false;
    const std::vector<Edit> chain = edits_of(off, turn_on_chain(off, "tongs"));
    CHECK(chain.size() == 3);
    std::vector<std::string> written;
    // Mei is refused: Anvil Map and Tongs, which need it, are not turned on.
    const auto refuse_mei = [&](const Edit& e) -> std::string {
        if (e.plugin == "mei") return "refused";
        written.push_back(e.key());
        return {};
    };
    CHECK(apply_in_order(chain, OnRefusal::Stop, refuse_mei) == "refused");
    CHECK(written.empty());
    // A reset of three values with the first and the last refused: the middle one is written,
    // and the first refusal is the one reported.
    PluginSnap p = plugin("p");
    p.settings = {setting("x", "2", "1"), setting("y", "a", "b"), setting("z", "3", "1")};
    const std::vector<Edit> reset = reset_plugin(p);
    CHECK(reset.size() == 3);
    written.clear();
    const std::string first = apply_in_order(reset, OnRefusal::GoOn, [&](const Edit& e) -> std::string {
        if (e.setting != "y") return "no " + e.setting;
        written.push_back(e.setting);
        return {};
    });
    CHECK(first == "no x");
    CHECK(written == std::vector<std::string>{"y"});
    // Nothing refused: everything is written, in order, and nothing reported.
    written.clear();
    CHECK(apply_in_order(chain, OnRefusal::Stop, [&](const Edit& e) -> std::string {
              written.push_back(e.key());
              return {};
          }).empty());
    CHECK((written == std::vector<std::string>{"mei", "anvil-map", "tongs"}));
}


TEST_CASE("reset of one setting, a module's and a plugin's", "[ui_model_tests]") {
    PluginSnap p = plugin("p");
    p.modules = {module("m"), module("n", false)};
    p.modules[0].saved.allow_multiplayer = true;
    p.saved.on = false;
    p.saved.allow_ironman = true;
    p.settings = {setting("x", "2", "1"), setting("y", "a", "b", "m"), setting("z", "1", "1", "m")};
    CHECK(reset_setting(p, "x").size() == 1);
    CHECK(reset_setting(p, "z").empty());
    const std::vector<Edit> module_reset = reset_module_settings(p, "m");
    CHECK((module_reset.size() == 1 && module_reset[0].setting == "y" && module_reset[0].value == "b"));
    const std::vector<Edit> all = reset_plugin(p);
    // x, y; m's multiplayer; n back on; the plugin's ironman. Never its own switch.
    CHECK(all.size() == 5);
    bool own_switch = false;
    for (const Edit& e : all) {
        own_switch = own_switch || (e.kind == Edit::Kind::Switch && e.key() == "p" && e.which == Which::On);
    }
    CHECK(!own_switch);
}
TEST_CASE("resets leave settings locked in a multiplayer game alone", "[ui_model_tests]") {
    PluginSnap p = plugin("p");
    p.modules = {module("m")};
    p.settings = {setting("x", "2", "1"), setting("y", "a", "b", "m"), setting("z", "3", "1", "m")};
    p.settings[0].locked = true;
    p.settings[1].locked = true;
    const std::vector<Edit> module_reset = reset_module_settings(p, "m");
    CHECK((module_reset.size() == 1 && module_reset[0].setting == "z"));
    // The module's row still counts the locked one, as its setting rows mark it changed.
    CHECK((changed_module_settings(p, "m") == 2 && changed_module_settings(p, "n") == 0));
    const std::vector<Edit> all = reset_plugin(p);
    CHECK((all.size() == 1 && all[0].setting == "z"));
}
TEST_CASE("a repository is offered to open only at an https:// address", "[ui_model_tests]") {
    CHECK(repository_link("https://github.com/x/y") == "https://github.com/x/y");
    CHECK((repository_link("http://example.com/x").empty() && repository_link("github.com/x/y").empty() &&
          repository_link("file:///C:/x").empty() && repository_link("").empty()));
}


anvil_test::Sequence find_tests_sequence() {
    Snapshot s;
    PluginSnap p = plugin("bellows");
    p.name = "Bellows";
    p.modules = {module("pacing")};
    p.modules[0].name = "Frame pacing at speed 5";
    p.settings = {setting("cache", "1", "1")};
    p.settings[0].description = "Keeps the Trade cache warm";
    p.changes_game = true;
    s.plugins = {p, plugin("other")};
    co_yield "search by name, module and setting, ignoring case";
    anvil_test::guarded([&] {
        CHECK(find(s.plugins[0], "BELL").where == Match::Where::Name);
        const Match m = find(s.plugins[0], "speed 5");
        CHECK((m.where == Match::Where::Module && m.what == "Frame pacing at speed 5"));
        CHECK(m.modules == std::vector<std::string>{"pacing"});
        const Match t = find(s.plugins[0], "trade");
        CHECK((t.where == Match::Where::Setting && t.settings == std::vector<std::string>{"cache"}));
        CHECK(find(s.plugins[0], "zzz").where == Match::Where::None);
        CHECK(find(s.plugins[0], "").where == Match::Where::Name);
    });
    co_yield "chips combine with each other and the search";
    anvil_test::guarded([&] {
        CHECK(passes(s, s.plugins[0], "", ChipChangesGame));
        CHECK(!passes(s, s.plugins[1], "", ChipChangesGame));
        CHECK(!passes(s, s.plugins[0], "", ChipChangesGame | ChipChanged));
        CHECK(!passes(s, s.plugins[0], "zzz", ChipNone));
        CHECK(chip_count(s, ChipChangesGame) == 1);
        CHECK(chip_count(s, ChipOff) == 0);
    });
    co_return 0;
}

ANVIL_SEQUENCE(find_tests_steps, find_tests_sequence(),
    "search by name, module and setting, ignoring case",
    "chips combine with each other and the search");
TEST_CASE("search by name, module and setting, ignoring case", "[ui_model_tests]") { find_tests_steps.step("search by name, module and setting, ignoring case"); }
TEST_CASE("chips combine with each other and the search", "[ui_model_tests]") { find_tests_steps.step("chips combine with each other and the search"); }


TEST_CASE("a yes/no label leaves its first line to the notes while it keeps its room", "[ui_model_tests]") {
    CHECK(label_reserve(400.0f, 150.0f, 200.0f) == 150.0f);  // the notes stay beside the label
    CHECK(label_reserve(400.0f, 200.0f, 200.0f) == 200.0f);  // exactly the room the label needs
    CHECK(label_reserve(400.0f, 250.0f, 200.0f) == 0.0f);    // too narrow: the notes wrap under it
    CHECK(label_reserve(400.0f, 0.0f, 200.0f) == 0.0f);      // nothing follows the label
}
TEST_CASE("sections count what needs a look", "[ui_model_tests]") {
    Snapshot s;
    PluginSnap mod = plugin("m1");
    mod.origin = Origin::FromMod;
    mod.next = not_loading(LoadState::Why::WaitsForApproval);
    PluginSnap bad = plugin("m2");
    bad.origin = Origin::FromMod;
    bad.next = not_loading(LoadState::Why::CannotLoad);
    PluginSnap ok = plugin("m3");
    ok.origin = Origin::FromMod;
    s.plugins = {plugin("own"), mod, bad, ok};
    const SectionCounts c = section_counts(s, Origin::FromMod);
    CHECK((c.plugins == 3 && c.attention == 1 && c.cannot_load == 1 && c.waits_for_approval == 1));
    CHECK(section_counts(s, Origin::Own).plugins == 1);
}
TEST_CASE("settings under their module, advanced apart, groups once", "[ui_model_tests]") {
    PluginSnap p = plugin("p");
    p.settings = {setting("a", "", ""), setting("b", "", "", "m"), setting("c", "", ""), setting("d", "", "")};
    p.settings[0].group = "G";
    p.settings[2].advanced = true;
    const SettingsLayout plugin_level = settings_layout(p, "");
    CHECK(plugin_level.shown == (std::vector<std::size_t>{3, 0}));  // no group first
    CHECK(plugin_level.advanced == std::vector<std::size_t>{2});
    CHECK(settings_layout(p, "m").shown == std::vector<std::size_t>{1});
}
TEST_CASE("module groups in the order of their first module, ungrouped first", "[ui_model_tests]") {
    PluginSnap p = plugin("p");
    p.modules = {module("a", true, "Trade"), module("b", false), module("c", false, "Trade"), module("d", true, "War")};
    const std::vector<ModuleGroup> g = module_groups(p);
    CHECK(g.size() == 3);
    CHECK((g[0].name.empty() && g[0].modules == std::vector<std::size_t>{1} && g[0].on == 0));
    CHECK((g[1].name == "Trade" && g[1].modules == (std::vector<std::size_t>{0, 2}) && g[1].on == 1));
    CHECK(g[2].name == "War");
}


// CJK line breaks (src/ui/line_breaks.hpp), every character one unit wide.
std::vector<std::string> wrap(std::string_view text, float width) {
    const std::vector<size_t> starts = wrap_starts(text, width, [](const char*, const char*) { return 1.0f; });
    std::vector<std::string> lines;
    for (size_t k = 0; k < starts.size(); ++k) {
        size_t end = k + 1 < starts.size() ? starts[k + 1] : text.size();
        while (end > starts[k] && (text[end - 1] == ' ' || text[end - 1] == '\n')) --end;
        lines.emplace_back(text.substr(starts[k], end - starts[k]));
    }
    return lines;
}

TEST_CASE("Japanese breaks between any two characters, not only at its punctuation", "[ui_model_tests]") {
    CHECK(wrap("ゲームの起動を速くします", 5) == (std::vector<std::string>{"ゲームの起", "動を速くし", "ます"}));
}
TEST_CASE("kinsoku: no line starts with 。 or ー, none ends with 「", "[ui_model_tests]") {
    // 。 would start the second line: the break moves one character back.
    CHECK(wrap("あいうえ。かき", 4) == (std::vector<std::string>{"あいう", "え。かき"}));
    CHECK(wrap("あいうー", 3) == (std::vector<std::string>{"あい", "うー"}));
    CHECK(wrap("あいう「え」", 4) == (std::vector<std::string>{"あいう", "「え」"}));
}
TEST_CASE("Latin words keep breaking at spaces, also next to CJK text", "[ui_model_tests]") {
    CHECK(wrap("one two three", 7) == (std::vector<std::string>{"one two", "three"}));
    CHECK(wrap("Steam ワークショップ", 8) == (std::vector<std::string>{"Steam ワー", "クショップ"}));
    CHECK(wrap("anvil/plugins に入ります", 13) == (std::vector<std::string>{"anvil/plugins", "に入ります"}));
}
TEST_CASE("Korean breaks at spaces only", "[ui_model_tests]") {
    CHECK(wrap("새 릴리스 확인", 5) == (std::vector<std::string>{"새 릴리스", "확인"}));
    CHECK((!has_cjk_breaks("새 릴리스 확인") && has_cjk_breaks("ゲーム") && !has_cjk_breaks("plain text")));
}
TEST_CASE("a path breaks after a separator, not inside a folder's name", "[ui_model_tests]") {
    CHECK(wrap("C:\\Games\\fixture\\game", 12) == (std::vector<std::string>{"C:\\Games\\", "fixture\\game"}));
    CHECK((needs_own_breaks("C:\\Games") && !needs_own_breaks("anvil/plugins")));
}
TEST_CASE("a word longer than the line breaks where it overflows; newlines stay", "[ui_model_tests]") {
    CHECK(wrap("abcdefgh", 3) == (std::vector<std::string>{"abc", "def", "gh"}));
    CHECK(wrap("あい\nうえ", 9) == (std::vector<std::string>{"あい", "うえ"}));
}


// ADR 0015, ADR 0023: a plugin with a profile selector `profile` under
// Automatic (profile "default"), two modules the profile names and a setting x
// whose value the profile gives (2; the default is 1). With `own_x` the player
// has a value of their own for x, and the selector reads Custom.
PluginSnap profiled(const std::string& own_x = "") {
    const bool own = !own_x.empty();
    PluginSnap p = plugin("p");
    p.modules = {module("m"), module("n", false)};
    for (ModuleSnap& m : p.modules) {
        m.by_profile = true;
        m.own = false;
        m.underneath_on = m.saved.on;
    }
    SettingSnap selector = setting("profile", own ? "\"custom\"" : "\"auto\"", "\"auto\"");
    selector.selector = true;
    SettingSnap x = setting("x", own ? own_x : std::string("2"), "1", "m");
    x.own = own;
    x.by_profile = !own;
    x.underneath = "2";
    p.settings = {selector, x};
    p.profile.setting = "profile";
    p.profile.automatic = "default";
    p.profile.automatic_label = "Default";
    p.profile.base = "\"auto\"";
    p.profile.base_in_effect = "\"auto\"";
    p.profile.underneath = "default";
    p.profile.underneath_label = "Default";
    p.profile.own = own ? 1 : 0;
    p.profile.differs = own ? 1 : 0;
    p.profile.has_custom_set = own;
    return p;
}

TEST_CASE("profiles: the words for the player's own choices over a profile (ADR 0023, Forge 2)", "[ui_model_tests]") {
    // Under Automatic with nothing of the player's own: why, and what a change does.
    PluginSnap p = profiled();
    p.profile.reason = "No profile matches.";
    CHECK(profile_base_label(p) == "Automatic (Default)");
    CHECK(profile_line(p) == "No profile matches. A change of your own makes it Custom; the rest keeps following the profile.");
    // A value the profile gives over the default names the profile; the selector on Automatic says nothing.
    CHECK(setting_source_note(p, p.settings[1], "1", "2") == "set by Default \xC2\xB7 default: 1");
    CHECK(setting_source_note(p, p.settings[0], "Automatic (Default)", "Automatic (Default)").empty());
    // A module the profile set against the plugin's default says so; one at its default says nothing.
    CHECK((module_source_fact(p, p.modules[0]).empty() && module_source_fact(p, p.modules[1]) == "off by Default"));
    p.modules[1].default_on = false;
    p.modules[1].saved.on = true;
    CHECK(module_source_fact(p, p.modules[1]) == "on by Default");

    // One value of the player's own: Custom, counted against the profile underneath.
    PluginSnap own = profiled("5");
    CHECK(profile_line(own) == "Custom: your own choices. They differ from Automatic (Default) in 1 place.");
    own.profile.own = 3;
    own.profile.differs = 3;
    CHECK(profile_line(own) == "Custom: your own choices. They differ from Automatic (Default) in 3 places.");
    own.profile.differs = 0;
    CHECK(profile_line(own) == "Custom: your own choices. They match Automatic (Default) now.");
    // A Reset goes back to the profile's value, so the note names it; over the default it says "default".
    CHECK(setting_source_note(own, own.settings[1], "1", "2") == "changed by you \xC2\xB7 Default: 2");
    own.settings[1].underneath = "1";
    CHECK(setting_source_note(own, own.settings[1], "1", "1") == "changed by you \xC2\xB7 default: 1");
    CHECK(setting_source_note(own, own.settings[0], "Automatic (Default)", "Automatic (Default)") ==
          "changed by you \xC2\xB7 default: Automatic (Default)");
    own.modules[0].own = true;
    CHECK(module_source_fact(own, own.modules[0]) == "changed by you");
    // Over a profile the player named, the line counts against that profile.
    own.profile.differs = 2;
    own.profile.base = "\"big\"";
    own.profile.underneath = "big";
    own.profile.underneath_label = "Big mods";
    CHECK(profile_base_label(own) == "Big mods");
    CHECK(profile_line(own) == "Custom: your own choices. They differ from Big mods in 2 places.");
    // A source that does not say which profile is underneath (a core before 1.29): Automatic's.
    own.profile.base.clear();
    own.profile.underneath_label.clear();
    CHECK(profile_base_label(own) == "Automatic (Default)");

    // Without a profile: the player's own value against the default, and nothing for a module at its default.
    PluginSnap plain = plugin("q");
    plain.settings = {setting("x", "5", "1")};
    plain.modules = {module("m"), module("n", false)};
    CHECK(setting_source_note(plain, plain.settings[0], "1", "1") == "changed by you \xC2\xB7 default: 1");
    CHECK((module_source_fact(plain, plain.modules[0]).empty() && module_source_fact(plain, plain.modules[1]) == "changed by you"));
}
TEST_CASE("profiles: a profile's value is set by profile, not changed, and has no reset", "[ui_model_tests]") {
    const PluginSnap p = profiled();
    CHECK((profile_selector(p) == &p.settings[0] && profile_selector(plugin("q")) == nullptr));
    CHECK((!setting_changed(p.settings[0]) && !setting_changed(p.settings[1])));
    CHECK((reset_setting(p, "x").empty() && reset_module_settings(p, "m").empty()));
    CHECK(changed_module_settings(p, "m") == 0);
}
TEST_CASE("profiles: a change under a profile is one edit, which the source keeps as the player's own", "[ui_model_tests]") {
    const PluginSnap p = profiled();
    const std::vector<Edit> edits = set_setting(p, "x", "5");
    CHECK((edits.size() == 1 && edits[0].kind == Edit::Kind::Setting && edits[0].setting == "x" && edits[0].value == "5"));
    const std::vector<Edit> on = set_switch(p, "n", Which::On, true);
    CHECK((on.size() == 1 && on[0].kind == Edit::Kind::Switch && on[0].key() == "p.n" && on[0].on));
    const std::vector<Edit> ironman = set_switch(p, "m", Which::Ironman, true);
    CHECK((ironman.size() == 1 && ironman[0].which == Which::Ironman));
}
TEST_CASE("profiles: a reset goes back to what is underneath, the profile's value and not the default", "[ui_model_tests]") {
    const PluginSnap p = profiled("5");
    CHECK((setting_changed(p.settings[0]) && setting_changed(p.settings[1]) && changed_module_settings(p, "m") == 1));
    const std::vector<Edit> reset = reset_setting(p, "x");
    CHECK((reset.size() == 1 && reset[0].value == "2" && reset[0].old_value == "5"));
    const std::vector<Edit> module_reset = reset_module_settings(p, "m");
    CHECK((module_reset.size() == 1 && module_reset[0].setting == "x" && module_reset[0].value == "2"));
    // The selector's reset chooses Automatic.
    const std::vector<Edit> automatic = reset_setting(p, "profile");
    CHECK((automatic.size() == 1 && automatic[0].value == std::string_view("\"auto\"")));
}
TEST_CASE("profiles: choosing a profile or Automatic is one edit, and Custom only brings back what waits for it", "[ui_model_tests]") {
    PluginSnap p = profiled();
    const std::vector<Edit> to_profile = set_setting(p, "profile", "\"mt3\"");
    CHECK((to_profile.size() == 1 && to_profile[0].setting == "profile"));
    // Nothing of the player's own and nothing set aside: Custom has nothing to bring back.
    CHECK(set_setting(p, "profile", std::string("\"custom\"")).empty());
    p.profile.has_custom_set = true;  // choices were set aside when the player chose a profile
    const std::vector<Edit> back = set_setting(p, "profile", std::string("\"custom\""));
    CHECK((back.size() == 1 && back[0].kind == Edit::Kind::Setting && back[0].value == std::string_view("\"custom\"")));
}
TEST_CASE("profiles: a reset of the plugin takes the player's own back first, then goes to Automatic", "[ui_model_tests]") {
    PluginSnap p = profiled("5");
    p.modules[1].saved.on = true;  // n turned on over the profile, which has it off
    p.modules[1].own = true;
    p.modules[1].by_profile = false;
    p.profile.base = "\"mt3\"";  // on a profile the player chose
    const std::vector<Edit> all = reset_plugin(p);
    CHECK(all.size() == 3);
    CHECK((all[0].setting == "x" && all[0].value == "2"));
    CHECK((all[1].kind == Edit::Kind::Switch && all[1].key() == "p.n" && !all[1].on));
    CHECK((all[2].setting == "profile" && all[2].value == std::string_view("\"auto\"")));
    // Under Automatic already, the selector is left alone: it follows the entries that went.
    p.profile.base = "\"auto\"";
    CHECK(reset_plugin(p).size() == 2);
}
TEST_CASE("profiles: undo over the same profile takes back the edits and leaves the selector to follow", "[ui_model_tests]") {
    PluginSnap p = profiled("5");  // x changed since the start, which read the profile's 2
    p.settings[1].in_effect = "2";
    const std::vector<Edit> undo = undo_pending(p);
    CHECK((undo.size() == 1 && undo[0].setting == "x" && undo[0].value == "2"));
}
TEST_CASE("profiles: undo after another profile was chosen clears the layer, goes back, and sets each value as it was", "[ui_model_tests]") {
    PluginSnap p = profiled("5");
    p.profile.base = "\"mt3\"";  // chosen since the start, which was on Automatic with choices of the player's own
    p.settings[0].in_effect = "\"custom\"";
    p.settings[1].in_effect = "7";
    p.modules[1].in_effect.on = true;
    const std::vector<Edit> undo = undo_pending(p);
    CHECK(undo.size() == 5);
    // The own entry of now goes, so that going back sets nothing aside over what was.
    CHECK((undo[0].setting == "x" && undo[0].value == "2"));
    CHECK((undo[1].setting == "profile" && undo[1].value == std::string_view("\"auto\"")));
    CHECK((undo[2].key() == "p.m" && undo[2].on && undo[3].key() == "p.n" && undo[3].on));
    CHECK((undo[4].setting == "x" && undo[4].value == "7"));
    // A source that does not know that start's profile leaves the selector alone.
    p.profile.base_in_effect.clear();
    CHECK(undo_pending(p).size() == 2);
}


// The origin card's facts (ADR 0016) as the list's reader will fill them, made up here.
OriginFacts listed_origin() {
    OriginFacts o;
    o.level = SourceLevel::Verified;
    o.repository = "https://github.com/example/fixture-plugin";
    o.commit = "3f9c2a71d04be5c8a6e1f0b2d9c7e4a5b6c8d0e1";
    return o;
}

OriginFacts withdrawn_origin(WithdrawalKind kind, bool kept = false) {
    OriginFacts o = listed_origin();
    o.withdrawn = Withdrawal{"2026-12-05", kind, "Crashes on load.", kept};
    return o;
}

OriginFacts blocked_origin() {
    OriginFacts o;
    o.blocked = Blocked{"2026-12-07", "Sends files away."};
    return o;
}

TEST_CASE("origin: what plugin.toml alone tells", "[ui_model_tests]") {
    const OriginFacts declared = declared_origin("https://github.com/example/fixture-plugin");
    CHECK((declared.level == SourceLevel::Declared && origin_case(declared) == OriginCase::Declared));
    CHECK((declared.commit.empty() && !declared.withdrawn && !declared.blocked));
    // Only an https:// address is a declared source; anything else is none.
    CHECK(origin_case(declared_origin("")) == OriginCase::NoSource);
    CHECK(origin_case(declared_origin("http://example.com/plugin")) == OriginCase::NoSource);
    CHECK(origin_case(declared_origin("javascript:alert(1)")) == OriginCase::NoSource);
    CHECK(origin_case(declared_origin("", true)) == OriginCase::Standard);
    CHECK(origin_case(declared_origin("https://github.com/happy-dwarf-team/anvil", true)) == OriginCase::Standard);
}
TEST_CASE("origin: each case of the card, the most serious first", "[ui_model_tests]") {
    CHECK(origin_case(listed_origin()) == OriginCase::Listed);
    OriginFacts baseline = listed_origin();
    baseline.basis = ListBasis::Baseline;
    CHECK(origin_case(baseline) == OriginCase::Listed);
    CHECK(origin_case(withdrawn_origin(WithdrawalKind::Security)) == OriginCase::Withdrawn);
    CHECK(origin_case(withdrawn_origin(WithdrawalKind::Crash, true)) == OriginCase::WithdrawnKept);
    CHECK(origin_case(blocked_origin()) == OriginCase::Blocked);
    OriginFacts update = declared_origin("https://github.com/example/fixture-plugin");
    update.update_not_listed = "2.2.0";
    update.keeps_running = "2.1.0";
    CHECK(origin_case(update) == OriginCase::UpdateNotListed);
    // A blocked hash wins over everything; a withdrawal over standard and listed.
    OriginFacts both = withdrawn_origin(WithdrawalKind::Other);
    both.blocked = Blocked{"2026-12-07", ""};
    CHECK(origin_case(both) == OriginCase::Blocked);
    OriginFacts standard_withdrawn = withdrawn_origin(WithdrawalKind::Gameplay);
    standard_withdrawn.standard = true;
    CHECK(origin_case(standard_withdrawn) == OriginCase::Withdrawn);
    // A declared level without a usable address shows no source.
    OriginFacts bad;
    bad.level = SourceLevel::Declared;
    bad.repository = "ftp://example.com";
    CHECK(origin_case(bad) == OriginCase::NoSource);
}
TEST_CASE("origin: the team advises against withdrawn and harmful versions only", "[ui_model_tests]") {
    CHECK(!advises_against(listed_origin()));
    CHECK(!advises_against(declared_origin("")));
    CHECK(advises_against(withdrawn_origin(WithdrawalKind::Crash)));
    CHECK(advises_against(withdrawn_origin(WithdrawalKind::Crash, true)));
    CHECK(advises_against(blocked_origin()));
}
TEST_CASE("origin: a repository's short name and a commit's", "[ui_model_tests]") {
    CHECK(repository_name("https://github.com/example/fixture-plugin") == "example/fixture-plugin");
    CHECK(repository_name("https://github.com/example/fixture-plugin.git") == "example/fixture-plugin");
    CHECK(repository_name("https://github.com/example/fixture-plugin/") == "example/fixture-plugin");
    CHECK(repository_name("https://github.com/example/fixture-plugin/tree/main") == "example/fixture-plugin");
    CHECK(repository_name("https://www.github.com/example/x") == "example/x");
    CHECK(repository_name("https://codeberg.org/example/x/") == "codeberg.org/example/x");
    CHECK(short_commit("3f9c2a71d04be5c8a6e1f0b2d9c7e4a5b6c8d0e1") == "3f9c2a7");
    CHECK(short_commit("abc") == "abc");
}
TEST_CASE("needs a look: harmful, withdrawn for security, withdrawn, then what waits", "[ui_model_tests]") {
    Snapshot s;
    PluginSnap waits = plugin("waits");
    waits.origin = Origin::FromMod;
    waits.next = not_loading(LoadState::Why::WaitsForApproval);
    PluginSnap update = plugin("update");
    update.origin = Origin::FromMod;
    update.update_waits = "1.1.0";
    PluginSnap crash = plugin("crash");
    crash.source = withdrawn_origin(WithdrawalKind::Crash);
    PluginSnap kept = plugin("kept");
    kept.source = withdrawn_origin(WithdrawalKind::Security, true);
    PluginSnap security = plugin("security");
    security.source = withdrawn_origin(WithdrawalKind::Security);
    PluginSnap harmful = plugin("harmful");
    harmful.origin = Origin::FromMod;
    harmful.next = not_loading(LoadState::Why::WaitsForApproval);  // at its most serious, once
    harmful.source = blocked_origin();
    s.plugins = {plugin("fine"), waits, update, crash, kept, security, harmful};
    const std::vector<LookItem> items = needs_look(s);
    CHECK(items.size() == 5);
    if (items.size() != 5) return;
    CHECK((items[0].why == LookItem::Why::Harmful && s.plugins[items[0].index].id == "harmful"));
    CHECK((items[1].why == LookItem::Why::WithdrawnSecurity && s.plugins[items[1].index].id == "security"));
    CHECK((items[2].why == LookItem::Why::Withdrawn && s.plugins[items[2].index].id == "crash"));
    // Within a kind, the list's order; an update names the version that waits.
    CHECK((items[3].why == LookItem::Why::Waits && s.plugins[items[3].index].id == "waits" && items[3].version == "1.0.0"));
    CHECK((items[4].why == LookItem::Why::Waits && s.plugins[items[4].index].id == "update" && items[4].version == "1.1.0"));
    Snapshot calm;
    calm.plugins = {plugin("fine"), kept};
    CHECK(needs_look(calm).empty());
}
TEST_CASE("the team's list's offer: waiting versions it would approve (#661)", "[ui_model_tests]") {
    CHECK(list_would_approve(listed_origin()));
    CHECK(!list_would_approve(withdrawn_origin(WithdrawalKind::Crash)));
    CHECK(!list_would_approve(blocked_origin()));
    CHECK(!list_would_approve(OriginFacts{}));
    OriginFacts standard = listed_origin();
    standard.standard = true;
    CHECK(!list_would_approve(standard));
    Snapshot s;
    PluginSnap listed = plugin("listed");
    listed.origin = Origin::FromMod;
    listed.next = not_loading(LoadState::Why::WaitsForApproval);
    listed.source = listed_origin();
    PluginSnap update = plugin("update");
    update.origin = Origin::FromMod;
    update.approved = true;
    update.update_waits = "1.1.0";
    update.source = listed_origin();  // the card of an update speaks of the files that wait
    PluginSnap unlisted = listed;
    unlisted.id = "unlisted";
    unlisted.source = {};
    PluginSnap withdrawn = listed;
    withdrawn.id = "withdrawn";
    withdrawn.source = withdrawn_origin(WithdrawalKind::Gameplay);
    PluginSnap approved = plugin("approved");  // loads: nothing waits
    approved.origin = Origin::FromMod;
    approved.approved = true;
    approved.source = listed_origin();
    s.plugins = {plugin("own"), listed, unlisted, withdrawn, update, approved};
    const std::vector<LookItem> items = listed_waiting(s);
    CHECK(items.size() == 2);
    if (items.size() != 2) return;
    CHECK((s.plugins[items[0].index].id == "listed" && items[0].version == "1.0.0"));
    CHECK((s.plugins[items[1].index].id == "update" && items[1].version == "1.1.0"));
}


// The team's warnings (#660): who is warned, the counts, the rows, and the
// list's facts as the model's.
TEST_CASE("warnings: the copy that loads at the next start or runs now", "[ui_model_tests]") {
    PluginSnap local = plugin("local");
    local.saved.on = true;
    local.source = withdrawn_origin(WithdrawalKind::Crash);
    CHECK(warned_origin(local) == &local.source);
    local.saved.on = false;  // Disable resolves it
    CHECK(warned_origin(local) == nullptr);

    PluginSnap mod = plugin("mod");
    mod.origin = Origin::FromMod;
    mod.approved = mod.approved_in_effect = true;
    mod.source = blocked_origin();
    CHECK(warned_origin(mod) == &mod.source);
    mod.approved = false;  // revoked in this run: Revoke resolves it
    CHECK(warned_origin(mod) == nullptr);

    // A first approval that waits is named by its warning, not invited.
    PluginSnap first = plugin("first");
    first.origin = Origin::FromMod;
    first.next = not_loading(LoadState::Why::WaitsForApproval);
    first.source = withdrawn_origin(WithdrawalKind::Security);
    CHECK(warned_origin(first) == &first.source);

    // An update waits: the approved copy loads, so its facts warn.
    PluginSnap update = plugin("update");
    update.origin = Origin::FromMod;
    update.approved = update.approved_in_effect = true;
    update.update_waits = "1.1.0";
    update.source = listed_origin();
    CHECK(warned_origin(update) == nullptr);
    update.approved_source = withdrawn_origin(WithdrawalKind::Gameplay);
    CHECK(warned_origin(update) == &*update.approved_source);
}
TEST_CASE("warnings: the sidebar's count and its colour", "[ui_model_tests]") {
    Snapshot s;
    PluginSnap waits = plugin("waits");
    waits.origin = Origin::FromMod;
    waits.next = not_loading(LoadState::Why::WaitsForApproval);
    PluginSnap crash = plugin("crash");
    crash.source = withdrawn_origin(WithdrawalKind::Crash);
    PluginSnap kept = plugin("kept");
    kept.source = withdrawn_origin(WithdrawalKind::Security, true);
    s.plugins = {waits, crash, kept};
    LookCounts c = look_counts(s);
    CHECK((c.waits == 1 && c.warned == 1 && !c.bad && c.total() == 2));
    PluginSnap security = plugin("security");
    security.source = withdrawn_origin(WithdrawalKind::Security);
    s.plugins.push_back(security);
    c = look_counts(s);
    CHECK((c.warned == 2 && c.bad));
}
TEST_CASE("warnings: the list entry's second line and glyph", "[ui_model_tests]") {
    Snapshot s;
    PluginSnap crash = plugin("crash");
    crash.source = withdrawn_origin(WithdrawalKind::Crash);
    PluginSnap security = plugin("security");
    security.source = withdrawn_origin(WithdrawalKind::Security);
    PluginSnap kept = plugin("kept");
    kept.source = withdrawn_origin(WithdrawalKind::Gameplay, true);
    PluginSnap harmful = plugin("harmful");
    harmful.source = blocked_origin();
    s.plugins = {crash, security, kept, harmful};
    const PluginView a = view(s, s.plugins[0]);
    CHECK((a.line.kind == EntryLine::Kind::Withdrawn && a.line.withdrawal == WithdrawalKind::Crash && a.glyph == Glyph::Withdrawn));
    const PluginView b = view(s, s.plugins[1]);
    CHECK((b.line.kind == EntryLine::Kind::Withdrawn && b.glyph == Glyph::WithdrawnSecurity));
    const PluginView c = view(s, s.plugins[2]);
    CHECK((c.line.kind == EntryLine::Kind::WithdrawnKept && c.glyph == Glyph::Kept));
    const PluginView d = view(s, s.plugins[3]);
    CHECK((d.line.kind == EntryLine::Kind::Harmful && d.glyph == Glyph::Harmful));
    const SectionCounts counts = section_counts(s, Origin::Own);
    CHECK((counts.withdrawn == 2 && counts.harmful == 1));
}
TEST_CASE("warnings: the team's list as the model's facts", "[ui_model_tests]") {
    const std::string fixed(64, 'a'), withdrawn(64, 'b'), blocked(64, 'c');
    anvil::trusted::List list;
    anvil::trusted::ListedPlugin demo;
    demo.game = "eu4";
    demo.id = "demo";
    demo.repository = "https://github.com/example/demo";
    anvil::trusted::ListedVersion v11{"1.1.0", fixed, std::string(40, 'b'), "", "", "2026-12-02", anvil::trusted::Basis::Reviewed, {}};
    anvil::trusted::ListedVersion v10{"1.0.0", withdrawn, std::string(40, 'a'), "", "", "2026-11-20", anvil::trusted::Basis::Baseline,
                                      anvil::trusted::Withdrawal{"2026-12-01", anvil::trusted::WithdrawalKind::Crash, "Crashes."}};
    demo.versions = {v11, v10};
    // A plugin the list names with a listed version only, nothing withdrawn.
    anvil::trusted::ListedPlugin clean;
    clean.game = "eu4";
    clean.id = "clean";
    clean.repository = "https://github.com/example/clean";
    clean.versions = {anvil::trusted::ListedVersion{"2.0.0", std::string(64, 'd'), std::string(40, 'c'), "", "", "2026-12-02",
                                                    anvil::trusted::Basis::Baseline, {}}};
    list.plugins = {demo, clean};
    list.blocked = {anvil::trusted::BlockedHash{"eu4", "bad", blocked, "", "2026-12-03", "Sends files away."}};

    const OriginFacts listed = origin_of(anvil::trusted::facts_of(fixed, "", list), fixed, {});
    CHECK((listed.level == SourceLevel::Verified && listed.hash == fixed && !advises_against(listed)));
    const OriginFacts w = origin_of(anvil::trusted::facts_of(withdrawn, "", list), withdrawn, {});
    CHECK((w.withdrawn && w.withdrawn->kind == WithdrawalKind::Crash && !w.withdrawn->kept && w.basis == ListBasis::Baseline));
    const OriginFacts kept = origin_of(anvil::trusted::facts_of(withdrawn, "", list), withdrawn, KeptHashes{withdrawn});
    CHECK((kept.withdrawn && kept.withdrawn->kept && origin_case(kept) == OriginCase::WithdrawnKept));
    const OriginFacts harmful = origin_of(anvil::trusted::facts_of(blocked, "", list), blocked, {});
    CHECK((harmful.blocked && origin_case(harmful) == OriginCase::Blocked));

    // The overlay hashes every local plugin the list names, a listed one too,
    // so that its card says "On the Anvil team's list" rather than the declared source.
    CHECK((list_names_id(list, "demo") && list_names_id(list, "bad") && list_names_id(list, "clean") &&
           !list_names_id(list, "other")));
    CHECK((newer_listed(list, "demo", "1.0.0") == "1.1.0" && newer_listed(list, "demo", "1.1.0").empty()));
    CHECK(newer_listed(list, "other", "1.0.0").empty());
    CHECK(newest_date(list) == "2026-12-03");
    CHECK(newest_date(anvil::trusted::List{}).empty());
}
TEST_CASE("warnings: a plugin from a mod that presents itself as a listed plugin from another Workshop item", "[ui_model_tests]") {
    const std::string listed_hash(64, 'a'), other_hash(64, 'd');
    anvil::trusted::List list;
    anvil::trusted::ListedPlugin bellows;
    bellows.game = "eu4";
    bellows.id = "bellows";
    bellows.repository = "https://github.com/happy-dwarf-team/bellows";
    bellows.workshop = "3823747170";
    bellows.versions = {anvil::trusted::ListedVersion{"1.2.0", listed_hash, std::string(40, 'b'), "", "", "2026-12-02",
                                                      anvil::trusted::Basis::Reviewed, {}}};
    anvil::trusted::ListedPlugin nowhere;  // an entry that names no Workshop item
    nowhere.game = "eu4";
    nowhere.id = "zip-only";
    nowhere.repository = "https://github.com/example/zip-only";
    anvil::trusted::ListedPlugin elsewhere = bellows;  // another game's entry
    elsewhere.game = "ck3";
    elsewhere.id = "other-game";
    elsewhere.repository = "https://github.com/example/other-game";
    list.plugins = {bellows, nowhere, elsewhere};
    const auto claims = [&](std::string_view id, std::string_view repository, std::string_view item, std::string_view hash) {
        const anvil::trusted::ListedPlugin* p = imitated_listed(list, id, repository, item, hash);
        return p != nullptr ? p->id : std::string();
    };
    // The listed plugin's own Workshop item, with a version the list does not have yet: no claim to doubt.
    CHECK(claims("bellows", "https://github.com/happy-dwarf-team/bellows", "3823747170", other_hash).empty());
    // Its id from another item, from a local mod, or under another id with its repository.
    CHECK(claims("bellows", "", "111", other_hash) == "bellows");
    CHECK(claims("bellows", "", "", other_hash) == "bellows");
    CHECK(claims("faster-game", "https://github.com/Happy-Dwarf-Team/bellows.git/", "111", other_hash) == "bellows");
    CHECK(claims("faster-game", "https://github.com/happy-dwarf-team/bellows", "111", "") == "bellows");
    // The listed bytes are the plugin, whatever mod holds them (ADR 0016 point 19).
    CHECK(claims("bellows", "https://github.com/happy-dwarf-team/bellows", "111", listed_hash).empty());
    // Nothing of the list in it; an entry without a Workshop item; another game's entry.
    CHECK(claims("faster-game", "https://example.com/bellows", "111", other_hash).empty());
    CHECK(claims("faster-game", "", "", other_hash).empty());
    CHECK(claims("zip-only", "https://github.com/example/zip-only", "111", other_hash).empty());
    CHECK(claims("other-game", "", "111", other_hash).empty());
    CHECK((claims("bellows", "", "111", other_hash) == "bellows" && imitated_listed(anvil::trusted::List{}, "bellows", "", "111", "") == nullptr));
}


// The one builder of the snapshot (ui/plugin_facts.hpp): the rules both apps'
// entries follow, whatever the source of the facts.
PluginFacts facts(const std::string& id) {
    PluginFacts f;
    f.id = id;
    f.name = id + " name";
    f.version = "1.0.0";
    return f;
}

SettingFacts setting_facts(const std::string& name, const std::string& saved, const std::string& in_effect, bool restart) {
    SettingFacts s;
    s.name = name;
    s.default_value = saved;
    s.saved = saved;
    s.in_effect = in_effect;
    s.restart = restart;
    return s;
}

ModFacts mod_facts(ModState state, const std::string& version, const std::string& approved_version) {
    ModFacts m;
    m.state = state;
    m.version = version;
    m.approved_version = approved_version;
    m.approval = !approved_version.empty();
    return m;
}

TEST_CASE("builder: an id stands in for a missing name, and a setting's name for its label", "[ui_model_tests]") {
    PluginFacts f = facts("p");
    f.name.clear();
    ModuleFacts named;
    named.id = "m";
    named.name = "Module";
    ModuleFacts bare;
    bare.id = "n";
    f.modules = {named, bare};
    SettingFacts labelled = setting_facts("x", "1", "1", false);
    labelled.label = "X";
    f.settings = {labelled, setting_facts("y", "1", "1", false)};
    const PluginSnap p = plugin_snap(f);
    CHECK((p.id == "p" && p.name == "p" && p.version == "1.0.0"));
    CHECK((p.modules.size() == 2 && p.modules[0].name == "Module" && p.modules[1].name == "n" && p.modules[1].id == "n"));
    CHECK((p.settings.size() == 2 && p.settings[0].label == "X" && p.settings[1].label == "y" && p.settings[1].name == "y"));
}
TEST_CASE("builder: a plugin changes the game when it or one of its modules does", "[ui_model_tests]") {
    PluginFacts f = facts("p");
    CHECK(!plugin_snap(f).changes_game);
    ModuleFacts m;
    m.id = "m";
    m.changes_game = true;
    f.modules = {m};
    const PluginSnap p = plugin_snap(f);
    CHECK((p.changes_game && p.modules[0].changes_game));
    PluginFacts own = facts("q");
    own.changes_game = true;
    CHECK(plugin_snap(own).changes_game);
}
TEST_CASE("builder: the required plugins are the non-optional ones, each once", "[ui_model_tests]") {
    PluginFacts f = facts("p");
    f.required = {{"a", false}, {"b", true}, {"a", false}, {"anvil-game", false}};
    CHECK(plugin_snap(f).requires_ids == std::vector<std::string>({"a", "anvil-game"}));
}
TEST_CASE("builder: only the running game has an overridden setting", "[ui_model_tests]") {
    PluginFacts f = facts("p");
    f.settings = {setting_facts("live", "1", "2", false), setting_facts("restart", "1", "2", true)};
    // With the game closed both wait for the next start.
    const PluginSnap closed = plugin_snap(f);
    CHECK((closed.settings[0].overridden.empty() && closed.settings[0].in_effect == "2" && closed.settings[0].saved == "1"));
    CHECK((closed.settings[1].overridden.empty() && closed.settings[1].in_effect == "2"));
    // In the game a setting that applies at once differs only by an override, which waits for nothing.
    f.in_game = true;
    const PluginSnap running = plugin_snap(f);
    CHECK((running.settings[0].overridden == "2" && running.settings[0].in_effect == "1" && running.settings[0].saved == "1"));
    CHECK((running.settings[1].overridden.empty() && running.settings[1].in_effect == "2"));
}
TEST_CASE("builder: a profile marks the selector and carries the player's layer as the source counts it", "[ui_model_tests]") {
    PluginFacts f = facts("p");
    ModuleFacts m;
    m.id = "m";
    m.by_profile = true;
    f.modules = {m};
    SettingFacts x = setting_facts("x", "1", "1", false);
    x.by_profile = true;
    f.settings = {setting_facts("profile", "\"auto\"", "\"auto\"", true), x};
    ProfileFacts profile;
    profile.setting = "profile";
    profile.automatic = "mt3";
    profile.mod_name = "Meiou";
    profile.mod_version = "3.0";
    profile.base = "\"auto\"";
    profile.underneath = "mt3";
    f.profile = profile;
    const PluginSnap p = plugin_snap(f);
    CHECK((p.profile.active() && p.profile.setting == "profile" && p.profile.automatic == "mt3" && !p.profile.has_custom_set));
    CHECK((p.profile.automatic_label == "mt3" && p.profile.underneath_label == "mt3"));  // the id stands in for a missing label
    CHECK(p.profile.reason == "Automatic chose it for the mod Meiou 3.0.");
    // The selector is never "set by profile"; under Automatic it is not changed, and its reset is Automatic.
    CHECK((p.settings[0].selector && !p.settings[0].by_profile && !p.settings[0].own));
    CHECK(p.settings[0].underneath == std::string_view("\"auto\""));
    CHECK((!p.settings[1].selector && p.settings[1].by_profile && !p.settings[1].own && p.settings[1].underneath == "1"));
    CHECK((p.modules[0].by_profile && !p.modules[0].own));
    CHECK((p.profile.own == 0 && p.profile.base == std::string_view("\"auto\"") && p.profile.underneath == "mt3"));

    // The player changed x: the source says which value is theirs, and the selector reads Custom.
    f.settings[0].saved = "\"custom\"";
    f.settings[1].saved = "5";
    f.settings[1].own = true;
    f.settings[1].by_profile = false;
    f.settings[1].underneath = "3";
    f.profile->own = 1;
    f.profile->differs = 1;
    f.profile->has_custom_set = true;
    f.profile->automatic_label = "M&T 3";
    f.profile->underneath_label = "M&T 3";
    f.profile->mod_name.clear();
    const PluginSnap custom = plugin_snap(f);
    CHECK((custom.settings[0].selector && custom.settings[0].own && custom.settings[1].own && !custom.settings[1].by_profile));
    CHECK((custom.settings[1].underneath == "3" && custom.modules[0].by_profile));
    CHECK((custom.profile.own == 1 && custom.profile.differs == 1 && custom.profile.has_custom_set));
    CHECK((custom.profile.automatic_label == "M&T 3" && custom.profile.underneath_label == "M&T 3"));
    CHECK(custom.profile.reason == "No profile matches the enabled mods, so Automatic uses the default.");
    CHECK(!plugin_snap(facts("q")).profile.active());
}
TEST_CASE("builder: a module's switch without the player's own is its default unless the source says otherwise", "[ui_model_tests]") {
    PluginFacts f = facts("p");
    ModuleFacts plain;  // on by default
    plain.id = "m";
    ModuleFacts by_profile;
    by_profile.id = "n";
    by_profile.underneath_on = false;  // on by default; the profile has it off
    f.modules = {plain, by_profile};
    const PluginSnap p = plugin_snap(f);
    CHECK((p.modules[0].underneath_on && !p.modules[1].underneath_on));
    f.modules[0].default_on = false;
    CHECK(!plugin_snap(f).modules[0].underneath_on);
}
TEST_CASE("builder: a profile's Automatic and Custom are compared in the app's own value form", "[ui_model_tests]") {
    PluginFacts f = facts("p");
    f.settings = {setting_facts("profile", "custom", "custom", true), setting_facts("x", "1", "1", false)};
    ProfileFacts profile;
    profile.setting = "profile";
    profile.auto_value = "auto";
    profile.custom_value = "custom";
    f.profile = profile;
    const PluginSnap custom = plugin_snap(f);
    CHECK((custom.profile.auto_value == "auto" && custom.profile.custom_value == "custom"));
    CHECK((custom.settings[0].own && custom.settings[0].underneath == "auto"));
    f.settings[0].saved = "auto";
    CHECK(!plugin_snap(f).settings[0].own);
}
TEST_CASE("builder: a plugin from a mod shows the version that runs and the update that waits", "[ui_model_tests]") {
    PluginFacts f = facts("p");
    f.origin = Origin::FromMod;
    f.mod = mod_facts(ModState::Approved, "1.1.0", "1.1.0");
    const PluginSnap approved = plugin_snap(f);
    CHECK((approved.version == "1.1.0" && approved.approved && approved.approved_in_effect && approved.update_waits.empty()));
    CHECK(!approved.approved_by_list);

    f.mod = mod_facts(ModState::UpdatePending, "1.2.0", "1.1.0");
    const PluginSnap update = plugin_snap(f);
    CHECK((update.version == "1.1.0" && update.update_waits == "1.2.0" && update.approved && update.approved_in_effect));
    // Approved in this game: nothing waits for the player any more.
    f.mod->approved_next = true;
    f.mod->approved_next_by_list = true;
    const PluginSnap taken = plugin_snap(f);
    CHECK((taken.update_waits.empty() && taken.approved && taken.approved_by_list));
}
TEST_CASE("builder: an approval for another mod leaves a plugin pending, and a revoked one is not approved", "[ui_model_tests]") {
    PluginFacts f = facts("p");
    f.origin = Origin::FromMod;
    f.mod = mod_facts(ModState::Pending, "1.0.0", "1.0.0");
    const PluginSnap other = plugin_snap(f);
    CHECK((!other.approved && !other.approved_in_effect && other.version == "1.0.0"));
    f.mod->approved_next = true;
    const PluginSnap now = plugin_snap(f);
    CHECK((now.approved && !now.approved_in_effect && !now.approved_by_list));

    f.mod = mod_facts(ModState::Approved, "1.0.0", "1.0.0");
    f.mod->approval_by_list = true;
    CHECK(plugin_snap(f).approved_by_list);
    f.mod->revoked_next = true;
    const PluginSnap revoked = plugin_snap(f);
    CHECK((!revoked.approved && revoked.approved_in_effect && !revoked.approved_by_list));
}
TEST_CASE("builder: an update the list does not have yet, of a listed version, says which copy keeps running", "[ui_model_tests]") {
    PluginFacts f = facts("p");
    f.origin = Origin::FromMod;
    f.mod = mod_facts(ModState::UpdatePending, "1.2.0", "1.1.0");
    OriginFacts listed;
    listed.level = SourceLevel::Verified;
    f.mod->approved_source = listed;
    const PluginSnap p = plugin_snap(f);
    CHECK((p.approved_source && p.approved_source->level == SourceLevel::Verified));
    CHECK((p.source.update_not_listed == "1.2.0" && p.source.keeps_running == "1.1.0"));
    // A listed update needs no such note, and without an update the approved copy's facts are not shown.
    f.source.level = SourceLevel::Verified;
    CHECK(plugin_snap(f).source.update_not_listed.empty());
    f.source = OriginFacts{};
    f.mod->state = ModState::Approved;
    CHECK(!plugin_snap(f).approved_source);
}
TEST_CASE("builder: the core's names of a mod plugin's state", "[ui_model_tests]") {
    CHECK((mod_state_named("approved") == ModState::Approved && mod_state_named("update-pending") == ModState::UpdatePending));
    CHECK((mod_state_named("pending") == ModState::Pending && mod_state_named("conflict") == ModState::Conflict));
    CHECK((mod_state_named("shadowed") == ModState::Shadowed && mod_state_named("invalid") == ModState::Invalid));
    CHECK(mod_state_named("something new") == ModState::Invalid);
}
TEST_CASE("builder: the plan's verdict by its code, with a reason only when the plugin cannot load", "[ui_model_tests]") {
    const anvil::i18n::Message reason("needs a newer Anvil");
    const LoadState loads = load_state(true, "", "", {}, reason);
    CHECK((loads.loads && loads.why == LoadState::Why::None && loads.reason.empty()));
    CHECK(load_state(false, "off", "", {}, reason).why == LoadState::Why::Off);
    const LoadState needs = load_state(false, "needs", "b", {"a"}, reason);
    CHECK((needs.why == LoadState::Why::NeedsPlugin && needs.missing == "b" && needs.through == std::vector<std::string>({"a"})));
    CHECK((needs.reason.empty() && !needs.loads));
    CHECK(load_state(false, "not-installed", "b", {}, reason).why == LoadState::Why::NotInstalled);
    CHECK(load_state(false, "approval", "", {}, reason).why == LoadState::Why::WaitsForApproval);
    const LoadState cannot = load_state(false, "cannot-load", "", {}, reason);
    CHECK((cannot.why == LoadState::Why::CannotLoad && cannot.reason == "needs a newer Anvil"));
    // A code this Anvil does not know, of a plugin that does not load.
    const LoadState unknown = load_state(false, "quarantined", "", {}, reason);
    CHECK((unknown.why == LoadState::Why::CannotLoad && unknown.reason == "needs a newer Anvil"));
    const LoadState own = cannot_load("Another plugin has this id.");
    CHECK((!own.loads && own.why == LoadState::Why::CannotLoad && own.reason == "Another plugin has this id."));
}
TEST_CASE("builder: a reason of a plugin from a mod leaves the mod's name to the detail", "[ui_model_tests]") {
    const anvil::i18n::Message inner("needs a newer Anvil");
    const anvil::i18n::Message wrapped("from_mod", {anvil::i18n::Message("Some Mod"), anvil::i18n::Message("workshop"), inner});
    CHECK(reason_text(wrapped) == "needs a newer Anvil");
    CHECK(reason_text(inner) == "needs a newer Anvil");
    CHECK(load_state(false, "cannot-load", "", {}, wrapped).reason == "needs a newer Anvil");
}
TEST_CASE("builder: the entry carries the source's outcome of this start and its origin", "[ui_model_tests]") {
    PluginFacts f = facts("p");
    f.description = "About p";
    f.origin = Origin::WithAnvil;
    f.offers = {true, false};
    f.saved = {false, true, false};
    f.in_effect = {true, false, false};
    f.next = load_state(false, "off", "", {}, {});
    f.runs = true;
    f.failed = true;
    f.failed_reason = "init failed";
    f.needed_here = true;
    f.source.standard = true;
    const PluginSnap p = plugin_snap(f);
    CHECK((p.description == "About p" && p.origin == Origin::WithAnvil && p.offers.ironman && !p.offers.multiplayer));
    CHECK((!p.saved.on && p.saved.allow_ironman && p.in_effect.on && !p.in_effect.allow_ironman));
    CHECK((p.next.why == LoadState::Why::Off && p.runs && p.failed && p.failed_reason == "init failed" && p.needed_here));
    CHECK((p.source.standard && !p.approved && !p.approved_source));
}


// The request for the team's list as both apps make it (src/ui/team_list.hpp).
anvil_test::Sequence team_list_tests_sequence() {
    using namespace anvil;
    using namespace anvil::ui;
    const auto contains = [](const std::string& text, const char* part) { return text.find(part) != std::string::npos; };
    std::string fixture;
    {
        std::ifstream in(std::string(ANVIL_SOURCE_DIR) + "/tests/fixtures/catalog/trusted.json", std::ios::binary);
        std::ostringstream all;
        all << in.rdbuf();
        fixture = all.str();
        std::erase(fixture, '\r');
    }
    TeamListFetch good;
    good.body = fixture;
    TeamListFetch offline;
    offline.error = "nie można połączyć z GitHub (błąd 12007)";
    offline.english_error = "cannot reach GitHub (error 12007)";
    const LocalTime at{2026, 12, 3, 18, 2};
    const LocalTime later{2026, 12, 3, 19, 30};

    co_yield "team's list: one request at a time, and the consent it rides on";
    anvil_test::guarded([&] {
        trusted::Copies copies{trusted::List{}};
        TeamListRequests requests;
        CHECK(!requests.busy());
        CHECK((requests.begin(TeamListConsent::TurnOn) && requests.busy()));
        CHECK(!requests.begin(TeamListConsent::OptIn));  // no second request while one is out
        const TeamListTaken taken = requests.finish(good, copies, at);
        CHECK((!requests.busy() && taken.replaced && !taken.approved_nothing && taken.level == ANVIL_LOG_INFO));
        // The line names the consent the request began with, in both apps' words.
        CHECK((contains(taken.log, "(Approve from the team's list, turned on) -> 200, ") && contains(taken.log, "it approves listed versions")));
        CHECK((copies.approving() != nullptr && requests.optin_error.empty()));
        CHECK(requests.begin(TeamListConsent::OptIn));
    });

    co_yield "team's list: a request under the opt-in that brings no list approved nothing, and says why";
    anvil_test::guarded([&] {
        trusted::Copies copies{trusted::List{}};
        TeamListRequests requests;
        requests.begin(TeamListConsent::OptIn);
        TeamListTaken taken = requests.finish(offline, copies, at);
        CHECK((!taken.replaced && taken.approved_nothing && taken.level == ANVIL_LOG_WARNING));
        CHECK(taken.log == "team's list: GET " + trusted::catalog_fetch_url(trusted::CatalogFile::Trusted) +
                               " (Approve from the team's list) -> no list (cannot reach GitHub (error 12007)); the copy in use stays");
        // The page's words are the player's language; the From mods line warns.
        CHECK((requests.optin_error == offline.error && requests.state.error == offline.error && !requests.state.fetched_at));
        TeamListLine line = team_list_line(requests.state, later, "1.29.0");
        CHECK((line.warning && contains(line.text, offline.error.c_str()) && contains(line.text, "Anvil 1.29.0")));
        // A reply that does not validate is refused alike.
        TeamListFetch bad;
        bad.body = "{\"schema\": 1}";
        requests.begin(TeamListConsent::OptIn);
        taken = requests.finish(bad, copies, at);
        CHECK((taken.approved_nothing && !requests.optin_error.empty() && contains(taken.log, "-> 200, refused: ")));
        CHECK(copies.approving() == nullptr);
        // The next one validates: the failure is gone and the line names the time.
        requests.begin(TeamListConsent::TurnOn);
        taken = requests.finish(good, copies, at);
        CHECK((taken.replaced && !taken.approved_nothing && requests.optin_error.empty() && requests.state.error.empty()));
        line = team_list_line(requests.state, later, "1.29.0");
        CHECK((!line.warning && line.text == "The team's list: from GitHub, today 18:02."));
        CHECK(team_list_line(requests.state, LocalTime{2026, 12, 4, 9, 0}, "1.29.0").text == "The team's list: from GitHub, 2026-12-03 18:02.");
    });

    co_yield "team's list: a failed request leaves the list this run fetched under the opt-in approving";
    anvil_test::guarded([&] {
        trusted::Copies copies{trusted::List{}};
        TeamListRequests requests;
        requests.begin(TeamListConsent::OptIn);
        requests.finish(good, copies, at);
        requests.begin(TeamListConsent::TurnOn);
        const TeamListTaken taken = requests.finish(offline, copies, later);
        // ADR 0016 point 18: the copy fetched in this run stays and approves.
        CHECK((!taken.replaced && !taken.approved_nothing && copies.approving() != nullptr && requests.optin_error.empty()));
        CHECK((requests.state.error == offline.error && requests.state.fetched_at.has_value()));
        CHECK(team_list_line(requests.state, later, "1.29.0").text == "The team's list: from GitHub, today 18:02.");
    });

    co_yield "team's list: a list that came with the catalog shows and warns, and leaves the opt-in's state";
    anvil_test::guarded([&] {
        trusted::Copies copies{trusted::List{}};
        TeamListRequests requests;
        requests.begin(TeamListConsent::OptIn);
        requests.finish(offline, copies, at);
        CHECK(!requests.optin_error.empty());
        // The Manager's catalog request carries a list while no request of the opt-in is out.
        const TeamListTaken taken = requests.take(good, TeamListConsent::ReleaseCheck, copies, later);
        CHECK((taken.replaced && !taken.approved_nothing && copies.approving() == nullptr));
        CHECK((contains(taken.log, "(release check) -> 200, ") && contains(taken.log, "it shows and warns, approves nothing")));
        CHECK((!requests.optin_error.empty() && requests.state.error.empty() && requests.state.fetched_at.has_value()));
        // With the opt-in on, that request is the opt-in's too: one answer, which approves.
        const TeamListTaken own = requests.take(good, TeamListConsent::OptIn, copies, later);
        CHECK((own.replaced && !own.approved_nothing && copies.approving() != nullptr && requests.optin_error.empty()));
        CHECK((approves(TeamListConsent::OptIn) && approves(TeamListConsent::TurnOn)));
        CHECK((!approves(TeamListConsent::ReleaseCheck) && !approves(TeamListConsent::GetCurrentList)));
        CHECK(std::wstring(kTeamListHost) == trusted::kCatalogFetchHost);
    });

    co_yield "team's list: a list the signature check refuses approves nothing, and the line is the last request's";
    anvil_test::guarded([&] {
        // With a signing key, a plain list is refused by the signature check (ADR 0021 point 5).
        trusted::PublicKey key;
        key.id = "0123456789abcdef";
        trusted::Copies copies{trusted::List{}, {key}};
        TeamListRequests requests;
        requests.begin(TeamListConsent::OptIn);
        TeamListTaken taken = requests.finish(good, copies, at, 0);
        CHECK((!taken.replaced && taken.signature_refused && taken.sequence == 0 && taken.approved_nothing));
        CHECK((contains(taken.log, "-> 200, refused by the signature check, ") && contains(taken.log, "; the copy in use stays")));
        CHECK((requests.state.signature_refused && !requests.optin_error.empty() && copies.approving() == nullptr));
        TeamListLine line = team_list_line(requests.state, later, "1.29.0");
        CHECK((line.warning && line.text == "The team's list didn't pass Anvil's signature check, so it approved nothing."));
        // A later request that brings no list: the line says that, in both apps.
        requests.begin(TeamListConsent::TurnOn);
        taken = requests.finish(offline, copies, later, 0);
        CHECK((!taken.signature_refused && !requests.state.signature_refused));
        line = team_list_line(requests.state, later, "1.29.0");
        CHECK((line.warning && contains(line.text, offline.error.c_str())));
    });
    co_return 0;
}

ANVIL_SEQUENCE(team_list_tests_steps, team_list_tests_sequence(),
    "team's list: one request at a time, and the consent it rides on",
    "team's list: a request under the opt-in that brings no list approved nothing, and says why",
    "team's list: a failed request leaves the list this run fetched under the opt-in approving",
    "team's list: a list that came with the catalog shows and warns, and leaves the opt-in's state",
    "team's list: a list the signature check refuses approves nothing, and the line is the last request's");
TEST_CASE("team's list: one request at a time, and the consent it rides on", "[ui_model_tests]") { team_list_tests_steps.step("team's list: one request at a time, and the consent it rides on"); }
TEST_CASE("team's list: a request under the opt-in that brings no list approved nothing, and says why", "[ui_model_tests]") { team_list_tests_steps.step("team's list: a request under the opt-in that brings no list approved nothing, and says why"); }
TEST_CASE("team's list: a failed request leaves the list this run fetched under the opt-in approving", "[ui_model_tests]") { team_list_tests_steps.step("team's list: a failed request leaves the list this run fetched under the opt-in approving"); }
TEST_CASE("team's list: a list that came with the catalog shows and warns, and leaves the opt-in's state", "[ui_model_tests]") { team_list_tests_steps.step("team's list: a list that came with the catalog shows and warns, and leaves the opt-in's state"); }
TEST_CASE("team's list: a list the signature check refuses approves nothing, and the line is the last request's", "[ui_model_tests]") { team_list_tests_steps.step("team's list: a list the signature check refuses approves nothing, and the line is the last request's"); }


}  // namespace
