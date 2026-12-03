// The start plan (ADR 0014) on plugin inventories built in memory: what a
// start would load, in which order and with which modules on, what it skips
// and why, and what it writes first. plan_start reads and writes nothing, so
// nothing here touches the disk. Part of anvil_tests.
#include "core/log.hpp"
#include "core/start_plan.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <string>
#include <vector>

using namespace anvil;
namespace fs = std::filesystem;

namespace {

const fs::path kAnvil = L"C:\\game\\anvil";

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

std::string requires_plugin(const std::string& id) { return "\n[[dependencies]]\nid = \"" + id + "\"\nversion = \"*\"\n"; }

// A folder of anvil/plugins whose check passed (or failed with `skip`).
InventoryPlugin local(const std::string& id, const std::string& extra = "", i18n::Message skip = {}) {
    InventoryPlugin p;
    p.id = id;
    p.folder = kAnvil / "plugins" / widen(id);
    p.check.manifest = parse_manifest_text(plugin_toml(id, extra), p.folder);
    p.check.skip = std::move(skip);
    if (!p.check.manifest.manifest) std::printf("  manifest error: %s\n", p.check.manifest.error.c_str());
    return p;
}

// A plugin in mod `mod` (descriptor mod/<mod>.mod) with the hash `hash`.
InventoryModPlugin in_mod(const std::string& mod, const std::string& id, const std::string& hash) {
    InventoryModPlugin p;
    p.found.id = id;
    p.found.mod.descriptor = "mod/" + mod + ".mod";
    p.found.mod.name = mod;
    p.found.mod.folder = fs::path(L"C:\\user\\mod") / widen(mod);
    p.found.folder = p.found.mod.folder / "anvil" / widen(id);
    p.found.hash = hash;
    p.check.manifest = parse_manifest_text(plugin_toml(id), p.found.folder);
    p.found.manifest = p.check.manifest.manifest;
    return p;
}

TrustEntry approval(const std::string& mod, const std::string& id, const std::string& hash) {
    TrustEntry e;
    e.id = id;
    e.version = "1.0.0";
    e.mod = "mod/" + mod + ".mod";
    e.mod_name = mod;
    e.hash = hash;
    e.approved = "2026-11-15T10:00:00Z";
    return e;
}

PluginInventory inventory(std::vector<InventoryPlugin> plugins) {
    PluginInventory i;
    i.anvil_dir = kAnvil;
    i.plugins_dir = kAnvil / "plugins";
    i.local = std::move(plugins);
    return i;
}

std::string loaded(const StartPlan& plan) {
    std::string out;
    for (const PlannedPlugin& p : plan.load) out += (out.empty() ? "" : ",") + p.id;
    return out;
}

const PlannedPlugin& entry(const StartPlan& plan, const std::string& id) {
    static const PlannedPlugin none;
    const PlannedPlugin* p = plan.find(id);
    if (p == nullptr) std::printf("  no plan entry for %s\n", id.c_str());
    return p != nullptr ? *p : none;
}

// lode: a plugin with the module flows, whose settings.toml retires
// flows_mode for the module's switch (ADR 0013, point 4).
InventoryPlugin lode() {
    InventoryPlugin p = local("lode", "\n[[modules]]\nid = \"flows\"\nname = \"Flows\"\naffects_gameplay = false\n");
    p.check.settings = parse_settings_text("[retired.flows_mode]\nmodule = \"flows\"\noff = [\"off\"]\n").file;
    p.check.settings_fit = p.check.settings.has_value();
    return p;
}

}  // namespace

void start_plan_tests() {
    run("plugin inventory: release_symbols frees the parsed symbols and keeps what the next plan reads", [] {
        const auto symbols = parse_symbols_text("build = \"b\"\n[symbol.f]\nexport = \"F\"\n");
        CHECK(symbols.file.has_value());
        InventoryPlugin plugin = lode();
        plugin.check.symbols = symbols.file;
        plugin.check.verified = true;
        plugin.check.verification.symbols.resize(1);
        plugin.check.verification.problems = {"f: bytes differ"};
        InventoryModPlugin of_mod = in_mod("m", "of-mod", "h1");
        of_mod.check.symbols = symbols.file;
        InventoryCopy copy;
        copy.id = "of-mod";
        copy.name = "h0";
        copy.check = PluginCheck{};
        copy.check->symbols = symbols.file;
        PluginInventory inv = inventory({plugin});
        inv.mods.push_back(of_mod);
        inv.copies.push_back(copy);
        const StartPlan before = plan_start(inv, {}, {});

        release_symbols(inv);
        CHECK(!inv.local[0].check.symbols && inv.local[0].check.verification.symbols.empty());
        CHECK(inv.local[0].check.verification.problems.empty() && inv.local[0].check.verified);
        CHECK(!inv.mods[0].check.symbols && inv.copies[0].check && !inv.copies[0].check->symbols);
        // What the next start's plan reads is still there, and it plans the same.
        CHECK(inv.local[0].check.manifest.manifest && inv.local[0].check.settings_fit);
        const StartPlan after = plan_start(inv, {}, {});
        CHECK(loaded(after) == loaded(before) && after.skipped.size() == before.skipped.size());
        CHECK(after.writes.player_files.size() == before.writes.player_files.size());
    });
    run("start plan: the load order, and dependencies that do not load as the player reads them", [] {
        PluginInventory inv = inventory({local("anvil-map", requires_plugin("mei")), local("mei"),
                                         local("tongs", requires_plugin("anvil-map")), local("orphan", requires_plugin("gone")),
                                         local("k-one", "load_after = [\"k-two\"]\n"), local("k-two", "load_after = [\"k-one\"]\n"),
                                         local("plain")});
        PlayerChoices choices;
        choices.anvil_toml.disabled_plugins = {"mei"};
        StartPlan plan = plan_start(inv, choices, {});
        CHECK(plan.enabled && !plan.safe_mode && loaded(plan) == "plain");
        CHECK(entry(plan, "mei").not_loading == NotLoading::Off && entry(plan, "mei").reason.disabled);
        CHECK(entry(plan, "anvil-map").not_loading == NotLoading::NeedsPlugin && entry(plan, "anvil-map").missing == "mei");
        CHECK(entry(plan, "anvil-map").through.empty());
        // The path to the plugin that is off: Tongs needs Anvil Map, which needs Mei.
        CHECK(entry(plan, "tongs").not_loading == NotLoading::NeedsPlugin && entry(plan, "tongs").missing == "mei");
        CHECK(entry(plan, "tongs").through == std::vector<std::string>{"anvil-map"});
        CHECK(entry(plan, "orphan").not_loading == NotLoading::NotInstalled && entry(plan, "orphan").missing == "gone");
        // A cycle is the plugins' own fault, and planning it does not hang.
        CHECK(entry(plan, "k-one").not_loading == NotLoading::CannotLoad && entry(plan, "k-two").not_loading == NotLoading::CannotLoad);
        CHECK(entry(plan, "tongs").local == 2 && plan.of_local(2) == &entry(plan, "tongs"));

        // The nearest plugin that is off is the one named.
        choices.anvil_toml.disabled_plugins = {"mei", "anvil-map"};
        plan = plan_start(inv, choices, {});
        CHECK(entry(plan, "anvil-map").not_loading == NotLoading::Off);
        CHECK(entry(plan, "tongs").missing == "anvil-map" && entry(plan, "tongs").through.empty());

        // Early plugins first, then main, each by id; implied dependencies are in the plan's manifest.
        inv = inventory({local("b"), local("anvil-game"), local("a", "", {})});
        inv.local[1].check.manifest.manifest->phase = Phase::Early;
        inv.local[0].check.manifest.manifest->affects_gameplay = true;
        plan = plan_start(inv, {}, {});
        CHECK(loaded(plan) == "anvil-game,a,b");
        const auto& deps = entry(plan, "b").manifest->dependencies;
        CHECK(std::any_of(deps.begin(), deps.end(), [](const Dependency& d) { return d.id == "anvil-game" && d.implied; }));
    });

    run("start plan: a failed check cannot load, unless the player turned the plugin off", [] {
        const PluginInventory inv = inventory({local("bad", "", i18n::Message("bytes differ")),
                                               local("bad-off", "", i18n::Message("bytes differ")),
                                               local("needs-bad", requires_plugin("bad"))});
        PlayerChoices choices;
        choices.anvil_toml.disabled_plugins = {"bad-off"};
        const StartPlan plan = plan_start(inv, choices, {});
        CHECK(loaded(plan).empty());
        CHECK(entry(plan, "bad").not_loading == NotLoading::CannotLoad && entry(plan, "bad").reason.english() == "bytes differ");
        CHECK(entry(plan, "bad-off").not_loading == NotLoading::Off && entry(plan, "bad-off").reason.english() == "disabled in anvil.toml");
        CHECK(entry(plan, "needs-bad").not_loading == NotLoading::NeedsPlugin && entry(plan, "needs-bad").missing == "bad");

        // A plugin.toml that does not parse, and a missing entry DLL: skipped as discovered.
        PluginInventory broken = inventory({local("ok")});
        InventoryPlugin unparsed;
        unparsed.id = "unparsed";
        unparsed.folder = kAnvil / "plugins" / "unparsed";
        unparsed.check.manifest.error = "bogus";
        unparsed.check.skip = i18n::Message("bogus");
        broken.local.push_back(unparsed);
        broken.local.push_back(local("no-entry"));
        broken.local.back().check.entry_missing = i18n::Message("entry no-entry.dll not found");
        const StartPlan b = plan_start(broken, {}, {});
        CHECK(loaded(b) == "ok" && entry(b, "unparsed").not_loading == NotLoading::CannotLoad && !entry(b, "unparsed").manifest);
        CHECK(entry(b, "no-entry").not_loading == NotLoading::CannotLoad && entry(b, "no-entry").reason.english() == "entry no-entry.dll not found");
    });

    run("start plan: off with enabled = false or ANVIL_DISABLE=1 marks every plugin off and writes nothing", [] {
        PluginInventory inv = inventory({local("a"), lode()});
        inv.copy_ids = {kAnvil / "data" / "anvil" / "approved" / "revoked"};
        PlayerChoices choices;
        choices.settings_files["lode"] = "flows_mode = \"off\"\n";
        for (int how = 0; how < 2; ++how) {
            PlayerChoices c = choices;
            StartConditions conditions;
            if (how == 0) c.anvil_toml.enabled = false;
            if (how == 1) conditions.anvil_disabled = true;
            const StartPlan plan = plan_start(inv, c, conditions);
            CHECK(!plan.enabled && plan.load.empty() && plan.skipped.size() == 2 && plan.writes.empty());
            CHECK(std::all_of(plan.skipped.begin(), plan.skipped.end(), [](const PlannedPlugin& p) {
                return p.not_loading == NotLoading::Off && p.reason.disabled && p.reason.why().code == "all_disabled";
            }));
        }
        // On, the same folder writes: the revoked copy goes, the player's file is written in format 2.
        const StartPlan on = plan_start(inv, choices, {});
        CHECK(on.writes.remove.size() == 1 && on.writes.player_files.size() == 1);
    });

    run("start plan: safe mode loads only the standard plugins, and leaves out one a crash was in", [] {
        const PluginInventory inv = inventory({local("anvil-game"), local("anvil-overlay"), local("bellows")});
        StartConditions conditions;
        conditions.safe_mode = true;
        StartPlan plan = plan_start(inv, {}, conditions);
        CHECK(plan.safe_mode && loaded(plan) == "anvil-game,anvil-overlay");
        CHECK(entry(plan, "bellows").reason.kind == SkipKind::safe_mode && entry(plan, "bellows").not_loading == NotLoading::CannotLoad);
        CrashSummary crash;
        crash.name = "2026-11-15_10-00-00";
        crash.level = "in_plugin_code";
        crash.plugins = {"anvil-overlay"};
        conditions.crashes = {crash};
        plan = plan_start(inv, {}, conditions);
        CHECK(loaded(plan) == "anvil-game" && entry(plan, "anvil-overlay").reason.kind == SkipKind::safe_mode);
    });

    run("start plan: a safe start with plugins off leaves out only the plugins a crash was in", [] {
        PluginInventory inv = inventory({local("anvil-game"), local("anvil-overlay"), local("bellows"), local("tongs")});
        inv.mods = {in_mod("One", "m-crash", "h1"), in_mod("One", "m-ok", "h2")};
        PlayerChoices choices;
        choices.trust.entries = {approval("One", "m-crash", "h1"), approval("One", "m-ok", "h2")};
        CrashSummary crash;
        crash.name = "2026-12-03_10-00-00";
        crash.level = "in_plugin_code";
        crash.summary = "in plugin bellows's code";
        crash.plugins = {"bellows"};
        CrashSummary in_change = crash;
        in_change.level = "in_plugin_change";
        in_change.plugins = {"m-crash"};
        CrashSummary on_stack = crash;
        on_stack.level = "plugin_on_stack";
        on_stack.plugins = {"tongs"};
        StartConditions conditions;
        conditions.plugins_off = true;
        conditions.crashes = {crash, in_change, on_stack};
        const StartPlan plan = plan_start(inv, choices, conditions);
        CHECK(!plan.safe_mode && loaded(plan) == "anvil-game,anvil-overlay,m-ok,tongs");
        CHECK(entry(plan, "bellows").reason.kind == SkipKind::safe_mode && entry(plan, "bellows").reason.why().code == "safe_mode_crash");
        CHECK(anvil::i18n::english(entry(plan, "bellows").reason.why()) ==
              "safe mode; the crash before it was in plugin bellows's code (report 2026-12-03_10-00-00)");
        CHECK(entry(plan, "m-crash").reason.kind == SkipKind::safe_mode);
        // Without the condition the same reports leave nothing out.
        conditions.plugins_off = false;
        CHECK(loaded(plan_start(inv, choices, conditions)) == "anvil-game,anvil-overlay,bellows,m-crash,m-ok,tongs");
    });

    run("start plan: the benchmark arm without:<id> leaves the compared plugin out", [] {
        const PluginInventory inv = inventory({local("anvil-game"), local("bellows"), local("needs-bellows", requires_plugin("bellows"))});
        StartConditions without;
        without.benchmark = BenchmarkArm{false, "bellows"};
        StartPlan plan = plan_start(inv, {}, without);
        CHECK(loaded(plan) == "anvil-game" && entry(plan, "bellows").reason.benchmark_arm && entry(plan, "bellows").reason.disabled);
        CHECK(entry(plan, "needs-bellows").not_loading == NotLoading::NeedsPlugin);
        StartConditions with;
        with.benchmark = BenchmarkArm{true, "bellows"};
        CHECK(loaded(plan_start(inv, {}, with)) == "anvil-game,bellows,needs-bellows");
    });

    run("start plan: plugins from mods wait for approval, load from their approved copy, and the copy is planned", [] {
        PluginInventory inv = inventory({local("a-local")});
        inv.mods = {in_mod("One", "m-ok", "h1"), in_mod("One", "m-new", "h2"), in_mod("One", "a-local", "h3")};
        inv.copy_ids = {kAnvil / "data" / "anvil" / "approved" / "m-ok", kAnvil / "data" / "anvil" / "approved" / "gone"};
        InventoryCopy old;
        old.id = "m-ok";
        old.name = "h0";
        old.folder = approved_copy(kAnvil, "m-ok", "h0");
        inv.copies = {old};
        PlayerChoices choices;
        choices.trust.entries = {approval("One", "m-ok", "h1")};
        StartPlan plan = plan_start(inv, choices, {});
        CHECK(loaded(plan) == "a-local,m-ok");
        CHECK(plan.mods.size() == 3 && plan.mods[0].state == ModPluginState::Approved && plan.mods[0].copy_missing);
        CHECK(plan.mods[2].state == ModPluginState::Shadowed && plan.of_mod(2) == nullptr);
        const PlannedPlugin& ok = entry(plan, "m-ok");
        CHECK(ok.mod == 0 && ok.mod_name == "One" && ok.makes_copy && ok.approved_hash == "h1");
        CHECK(ok.folder == approved_copy(kAnvil, "m-ok", "h1") && ok.manifest->folder == ok.folder);
        const PlannedPlugin& waits = entry(plan, "m-new");
        CHECK(waits.not_loading == NotLoading::WaitsForApproval && waits.reason.awaiting_approval && waits.reason.why().code == "from_mod");
        CHECK(plan.writes.copies.size() == 1 && plan.writes.copies[0].to == ok.folder && plan.writes.copies[0].from == inv.mods[0].found.folder);
        // The copy of an older hash and the copies of an id trust.toml no longer names go first.
        CHECK(plan.writes.remove.size() == 2 && plan.writes.remove[0] == old.folder && plan.writes.remove[1] == inv.copy_ids[1]);

        // The copy exists: nothing to make. Approved now in the overlay: the next plan loads it.
        InventoryCopy made;
        made.id = "m-ok";
        made.name = "h1";
        made.folder = ok.folder;
        inv.copies.push_back(made);
        choices.trust.entries.push_back(approval("One", "m-new", "h2"));
        plan = plan_start(inv, choices, {});
        CHECK(plan.writes.copies.size() == 1 && plan.writes.copies[0].id == "m-new" && !entry(plan, "m-ok").makes_copy);
        CHECK(loaded(plan) == "a-local,m-new,m-ok");

        // In safe mode a mod's plugin does not load; a trust.toml that does not parse approves nothing and prunes nothing.
        StartConditions safe;
        safe.safe_mode = true;
        CHECK(entry(plan_start(inv, choices, safe), "m-ok").reason.kind == SkipKind::safe_mode);
        choices.trust = TrustFile{};  // read_trust approves nothing from a file that does not parse
        choices.trust.error = "line 1: broken";
        plan = plan_start(inv, choices, {});
        CHECK(loaded(plan) == "a-local" && plan.writes.remove.empty() && plan.writes.copies.empty() && plan.warnings.size() == 1);
    });

    run("start plan: two mods with one id load neither until the player approves one", [] {
        PluginInventory inv = inventory({});
        inv.mods = {in_mod("Mod A", "probe", "ha"), in_mod("Mod B", "probe", "hb")};
        PlayerChoices choices;
        StartPlan plan = plan_start(inv, choices, {});
        CHECK(plan.load.empty() && plan.skipped.size() == 2);
        for (const PlannedPlugin& p : plan.skipped) {
            CHECK(p.reason.kind == SkipKind::conflict && p.reason.awaiting_approval && p.not_loading == NotLoading::CannotLoad);
            CHECK(contains(i18n::english(p.reason.why()), "2 enabled mods have a plugin 'probe'"));
        }
        // Approved from Mod B: it loads, and Mod A's says why not.
        choices.trust.entries = {approval("Mod B", "probe", "hb")};
        InventoryCopy copy;
        copy.id = "probe";
        copy.name = "hb";
        copy.folder = approved_copy(kAnvil, "probe", "hb");
        inv.copies = {copy};
        plan = plan_start(inv, choices, {});
        CHECK(loaded(plan) == "probe" && plan.load[0].mod == 1 && plan.load[0].folder == copy.folder);
        CHECK(plan.skipped.size() == 1 && plan.skipped[0].mod == 0 &&
              contains(i18n::english(plan.skipped[0].reason.why()), "mod 'Mod B' has this plugin too"));
    });

    run("start plan: a hold in trust.toml keeps the plugin with its hash from loading unless overruled (ADR 0016 A2, A4)", [] {
        PluginInventory inv = inventory({local("l-held"), local("l-needs", requires_plugin("l-held")), local("l-other")});
        inv.mods = {in_mod("One", "m-held", "h1")};
        PlayerChoices choices;
        choices.trust.entries = {approval("One", "m-held", "h1")};
        const std::string held_hash(64, 'a');
        const std::string since = "2026-12-07T18:05:11Z";
        // read_player_choices hashes the local plugins a hold names by id; l-other's hash is no hold's.
        choices.held_local_hashes[inv.local[0].folder] = held_hash;
        choices.held_local_hashes[inv.local[2].folder] = std::string(64, 'c');
        choices.trust.holds = {Hold{"l-held", held_hash, since, "blocked", ""}, Hold{"m-held", "h1", since, "withdrawn", ""}};
        StartPlan plan = plan_start(inv, choices, {});
        CHECK(loaded(plan) == "l-other");
        const PlannedPlugin& held = entry(plan, "l-held");
        CHECK(held.not_loading == NotLoading::Held && !held.reason.disabled && held.reason.why().code == "held" && held.hold &&
              held.hold->why == "blocked" && std::string(not_loading_name(held.not_loading)) == "held");
        CHECK(held.reason.english() == "the Anvil team's list marks this version as harmful (held since 2026-12-07)");
        // A plugin that needs it says so; a mod's plugin is held by its approved hash and makes no copy.
        const PlannedPlugin& needs = entry(plan, "l-needs");
        CHECK(needs.not_loading == NotLoading::NeedsPlugin && needs.missing == "l-held");
        const PlannedPlugin& mod = entry(plan, "m-held");
        CHECK(mod.not_loading == NotLoading::Held && mod.reason.why().code == "from_mod" && mod.reason.why().args.size() == 3 &&
              mod.reason.why().args[2].code == "held" && mod.hold && mod.hold->why == "withdrawn");
        CHECK(mod.reason.english() == "from mod 'One' (local mod): the Anvil team's list marks this version as harmful (held since 2026-12-07)");
        CHECK(!mod.makes_copy && plan.writes.copies.empty() && plan.mods[0].copy_missing);

        // Overruled in the Manager: they load, and keep the hold for the log.
        for (Hold& h : choices.trust.holds) h.overruled = "2026-12-08T09:12:40Z";
        plan = plan_start(inv, choices, {});
        CHECK(plan.load.size() == 4 && plan.skipped.empty());
        CHECK(entry(plan, "l-held").loads() && entry(plan, "l-held").hold && entry(plan, "l-held").hold->overruled == "2026-12-08T09:12:40Z");
        CHECK(entry(plan, "m-held").loads() && entry(plan, "m-held").hold && entry(plan, "m-held").makes_copy);
        CHECK(!entry(plan, "l-other").hold && !entry(plan, "l-needs").hold);

        // A hold of another hash holds nothing; neither does one whose local plugin was not hashed.
        choices.trust.holds = {Hold{"m-held", "h0", since, "blocked", ""}, Hold{"l-held", std::string(64, 'd'), since, "blocked", ""}};
        plan = plan_start(inv, choices, {});
        CHECK(plan.load.size() == 4 && !entry(plan, "m-held").hold && !entry(plan, "l-held").hold);
        choices.held_local_hashes.clear();
        choices.trust.holds = {Hold{"l-held", held_hash, since, "blocked", ""}};
        CHECK(plan_start(inv, choices, {}).load.size() == 4);
    });

    run("start plan: a retired setting turns its module off in the plan, as the player's own switch (ADR 0023)", [] {
        const PluginInventory inv = inventory({lode()});
        PlayerChoices choices;
        choices.settings_files["lode"] = "flows_mode = \"off\"\n";
        StartPlan plan = plan_start(inv, choices, {});
        // What the Manager and anvil check --game show before that start, and what the start does: the same.
        // The switch is the player's own entry of the plugin's file, so no list of anvil.toml names the module.
        CHECK(plan.lists.disabled_modules.empty() && choices.anvil_toml.disabled_modules.empty());
        CHECK(entry(plan, "lode").modules_on == std::vector<bool>{false});
        CHECK(entry(plan, "lode").effective && entry(plan, "lode").effective->module_from[0] == ChoiceFrom::Own);
        CHECK(plan.writes.player_files.size() == 1 && plan.writes.player_files[0].plugin == "lode" &&
              plan.writes.player_files[0].player_file == kAnvil / "data" / "lode" / "settings.toml" &&
              plan.writes.player_files[0].state.own.modules[0] == std::optional<bool>(false));
        // An entry of anvil.toml for that module does not count any more, and leaves it with the write.
        choices.anvil_toml.enabled_modules = {"lode.flows"};
        plan = plan_start(inv, choices, {});
        CHECK(entry(plan, "lode").modules_on == std::vector<bool>{false} && plan.lists.enabled_modules.empty());
        CHECK(plan.writes.player_files.size() == 1 &&
              plan.writes.player_files[0].state.dropped_pins == std::vector<std::string>{"flows"});
        choices.anvil_toml.enabled_modules.clear();
        // A value not in `off` keeps the module on; the file is still written in format 2, without the value.
        choices.settings_files["lode"] = "flows_mode = \"on\"\n";
        plan = plan_start(inv, choices, {});
        CHECK(entry(plan, "lode").modules_on == std::vector<bool>{true} && plan.writes.player_files.size() == 1 &&
              !plan.writes.player_files[0].state.own.modules[0]);
        // A value the record of moved retired settings holds (a release before 1.29 could not write the
        // file after anvil.toml): anvil.toml decides the module, and the write takes the plugin off the record.
        choices.settings_files["lode"] = "flows_mode = \"off\"\n";
        choices.moved_retired["lode"] = {{"flows_mode", "\"off\""}};
        plan = plan_start(inv, choices, {});
        CHECK(entry(plan, "lode").modules_on == std::vector<bool>{true} && plan.lists.disabled_modules.empty());
        CHECK(plan.writes.player_files.size() == 1 && !plan.writes.player_files[0].state.own.modules[0] &&
              plan.writes.forget_moved.empty());
        // A recorded plugin whose file holds no retired value any more leaves the record.
        choices.settings_files["lode"] = std::nullopt;
        plan = plan_start(inv, choices, {});
        CHECK(plan.writes.player_files.empty() && plan.writes.forget_moved == std::vector<std::string>{"lode"});
        choices.moved_retired.clear();
        // A benchmark start: the earlier shape is read in memory, and nothing is written (benchmark-v1.md §2).
        choices.settings_files["lode"] = "flows_mode = \"off\"\n";
        StartConditions bench;
        bench.benchmark = BenchmarkArm{true, "lode"};
        plan = plan_start(inv, choices, bench);
        CHECK(entry(plan, "lode").modules_on == std::vector<bool>{false} && plan.writes.empty());
        CHECK(plan.notes.size() == 1 && plan.notes[0].first == "lode" &&
              plan.notes[0].second.message.find("stay for the next start") != std::string::npos);
        // A second folder with the same id writes nothing: data/<id> is the first one's, read by its rules,
        // which know no retired setting (the name is kept in the file as one this copy cannot use).
        InventoryPlugin winner = local("lode", "\n[[modules]]\nid = \"flows\"\nname = \"Flows\"\naffects_gameplay = false\n");
        InventoryPlugin second = lode();
        second.folder = kAnvil / "plugins" / "lode-copy";
        if (second.check.manifest.manifest) second.check.manifest.manifest->folder = second.folder;
        plan = plan_start(inventory({winner, second}), choices, {});
        CHECK(entry(plan, "lode").modules_on == std::vector<bool>{true});
        CHECK(plan.writes.player_files.size() == 1 && !plan.writes.player_files[0].state.own.modules[0] &&
              plan.writes.player_files[0].state.own.kept_values.size() == 1);
        CHECK(plan.skipped.size() == 1 && plan.skipped[0].reason.why().code == "duplicate_id");
        // The first folder of the id fails another check and a later one loads: the first one's
        // retired rules leave the loaded one's data/<id> alone too.
        InventoryPlugin failing = lode();
        failing.check.skip = i18n::Message("needs a newer Anvil");
        winner.folder = kAnvil / "plugins" / "lode-new";
        if (winner.check.manifest.manifest) winner.check.manifest.manifest->folder = winner.folder;
        plan = plan_start(inventory({failing, winner}), choices, {});
        CHECK(loaded(plan) == "lode" && entry(plan, "lode").folder == winner.folder);
        CHECK(entry(plan, "lode").modules_on == std::vector<bool>{true});
        CHECK(plan.writes.player_files.size() == 1 && !plan.writes.player_files[0].state.own.modules[0]);
        // Neither folder loads: the first one's rules write the file, once.
        failing.check.skip = i18n::Message("needs a newer Anvil");
        InventoryPlugin failing_too = lode();
        failing_too.folder = kAnvil / "plugins" / "lode-old";
        failing_too.check.skip = i18n::Message("needs a newer Anvil");
        plan = plan_start(inventory({failing, failing_too}), choices, {});
        CHECK(plan.load.empty() && plan.writes.player_files.size() == 1 &&
              plan.writes.player_files[0].state.own.modules[0] == std::optional<bool>(false));
        // No player's file: nothing to write.
        choices.settings_files["lode"] = std::nullopt;
        plan = plan_start(inv, choices, {});
        CHECK(plan.writes.empty() && entry(plan, "lode").modules_on == std::vector<bool>{true});
        // A player's file that does not parse is never written over (anvil#694): the plugin's own
        // warning names it, the layers underneath apply.
        choices.settings_files["lode"] = "flows_mode = \n";
        plan = plan_start(inv, choices, {});
        CHECK(plan.writes.empty() && plan.notes.empty() && entry(plan, "lode").modules_on == std::vector<bool>{true});
        CHECK(entry(plan, "lode").choices && !entry(plan, "lode").choices->usable &&
              entry(plan, "lode").choices->warnings.size() == 1);
        // So is a file that exists and cannot be read.
        choices.settings_files["lode"] = PlayerFileText(std::nullopt, true);
        plan = plan_start(inv, choices, {});
        CHECK(plan.writes.empty() && entry(plan, "lode").choices && !entry(plan, "lode").choices->usable);
    });
}
