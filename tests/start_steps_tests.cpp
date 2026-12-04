// The steps of a start that decide something without acting on the game
// (src/core/start_steps.hpp), each on its own: the start's conditions, the
// plugin set's input from a start plan, and the record of what the start
// used. Plans come from inventories built in memory, as in
// start_plan_tests.cpp. Part of anvil_tests.
#include "core/start_steps.hpp"
#include "plugin_set_fixture.hpp"

#include <map>
#include <string>
#include <vector>

using namespace anvil;
namespace fs = std::filesystem;

namespace {

const fs::path kAnvil = L"C:\\game\\anvil";

constexpr const char* kSelector = R"toml(
[setting.profile]
type = "profile"
label = "Settings profile"

[setting.budget_mb]
type = "int"
default = 1024
min = 64
max = 8192
label = "Budget (MB)"

[profile.default]
label = "Default"

[profile.big]
label = "Big"
match = [{ name = "Big Mod" }]
values = { budget_mb = 4096 }
)toml";

InventoryPlugin local(const std::string& id, const std::string& settings = "") {
    InventoryPlugin p;
    p.id = id;
    p.folder = kAnvil / "plugins" / widen(id);
    p.check.manifest = parse_manifest_text(plugin_toml(id), p.folder);
    if (!settings.empty()) {
        SettingsFileResult parsed = parse_settings_text(settings);
        if (!parsed.file) std::printf("  settings error: %s\n", parsed.error.c_str());
        p.check.settings = parsed.file;
        p.check.settings_fit = parsed.file.has_value();
    }
    return p;
}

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

const Skipped* skipped(const PluginSetInput& input, const std::string& id) {
    for (const Skipped& s : input.skipped) {
        if (s.id == id) return &s;
    }
    return nullptr;
}

}  // namespace

void start_steps_tests() {
    run("start steps: the conditions take the journal's safe start, the arm and a profile from the environment", [] {
        PluginInventory inv = inventory({local("chooser", kSelector), local("plain")});
        StartRecord record;
        record.unfinished = 2;
        record.plugins_off = true;
        record.crashes.resize(1);
        BenchmarkArm arm;
        arm.with = false;
        arm.plugin = "plain";
        std::vector<std::string> asked;
        const EnvironmentLookup environment = [&](const std::string& name) -> std::optional<std::string> {
            asked.push_back(name);
            if (name == setting_environment_name("chooser", "profile")) return std::string("big");
            return std::nullopt;
        };
        const StartConditions c = start_conditions(record, arm, inv, environment);
        CHECK(!c.safe_mode && c.plugins_off && c.crashes.size() == 1 && !c.anvil_disabled);
        CHECK(c.benchmark && !c.benchmark->with && c.benchmark->plugin == "plain");
        CHECK(c.host_version == Version::parse(ANVIL_VERSION));
        CHECK(c.profiles.size() == 1 && c.profiles.count("chooser") == 1 && c.profiles.at("chooser") == "big");
        // Only a plugin with a profile selector asks the environment.
        CHECK(asked.size() == 1 && asked[0] == setting_environment_name("chooser", "profile"));

        // Nothing set: the plan resolves the profile itself.
        record = StartRecord{};
        record.safe_mode = true;
        const StartConditions none = start_conditions(record, std::nullopt, inv, [](const std::string&) {
            return std::optional<std::string>();
        });
        CHECK(none.safe_mode && !none.plugins_off && none.profiles.empty() && !none.benchmark);
    });

    run("start steps: the plugin set's input carries the plan, and a copy that could not be made fails the load", [] {
        PluginInventory inv = inventory({local("a-local", kSelector), local("off", kSelector)});
        inv.mods = {in_mod("One", "m-ok", "h1"), in_mod("Two", "m-waits", "h2")};
        PlayerChoices choices;
        choices.anvil_toml.disabled_plugins = {"off"};
        choices.trust.entries = {approval("One", "m-ok", "h1")};
        const StartPlan plan = plan_start(inv, choices, {});
        CHECK(plan.load.size() == 2 && plan.skipped.size() == 2);

        const PluginSetInput input = plugin_set_input(inv, plan, kAnvil, 0x140000000, {{0, "disk full"}}, {});
        CHECK(input.load.size() == 2 && input.skipped.size() == 2 && input.verified.empty());
        for (const ResolvedPlugin& r : input.load) {
            CHECK(r.data_dir == kAnvil / "data" / widen(r.manifest.id));
            if (r.manifest.id == "m-ok") {
                CHECK(r.approved_hash == "h1" && r.cannot_load.code == "copy_failed" &&
                      i18n::english(r.cannot_load) == "cannot make its approved copy: disk full");
                CHECK(r.manifest.folder == approved_copy(kAnvil, "m-ok", "h1"));
            } else {
                CHECK(r.manifest.id == "a-local" && r.approved_hash.empty() && r.cannot_load.empty());
                CHECK(r.settings.has_value() && r.profile.has_value());
                // Its choices are the plan's: no file, so nothing of the player's own (ADR 0023).
                CHECK(r.choices && !r.choices->on_disk && !r.choices->has_own());
                CHECK(r.effective && r.effective->base == kProfileAuto);
            }
        }
        // A local plugin that is off keeps its plugin.toml and settings (ADR 0013).
        const Skipped* off = skipped(input, "off");
        CHECK(off != nullptr && off->reason.disabled && off->reason.english() == "disabled in anvil.toml" && off->reason.why().code == "disabled");
        CHECK(off != nullptr && off->manifest && off->settings && off->profile && off->data_dir == kAnvil / "data" / "off");
        CHECK(off != nullptr && off->choices && off->effective);
        // A mod's plugin keeps its mod and its wait, but no plugin.toml.
        const Skipped* waits = skipped(input, "m-waits");
        CHECK(waits != nullptr && waits->mod == "Two" && waits->reason.awaiting_approval && waits->reason.kind == SkipKind::approval);
        CHECK(waits != nullptr && !waits->manifest && !waits->settings && waits->reason.why().code == "from_mod");

        // Without a copy error, the approved copy loads.
        const PluginSetInput fine = plugin_set_input(inv, plan, kAnvil, 0x140000000, {}, {});
        for (const ResolvedPlugin& r : fine.load) CHECK(r.cannot_load.empty());

        // The choices the start's writes saved replace the plan's, for a plugin that loads and for one that is off.
        SavedChoices saved;
        for (const char* id : {"a-local", "off"}) {
            PlayerState written;
            written.has_selector = true;
            written.on_disk = true;
            written.base = kProfileAuto;
            saved[id] = written;
        }
        const PluginSetInput after = plugin_set_input(inv, plan, kAnvil, 0x140000000, {}, saved);
        for (const ResolvedPlugin& r : after.load) {
            // A mod's plugin has no saved state here and keeps the plan's.
            CHECK(r.choices && r.choices->on_disk == (r.manifest.id == "a-local"));
        }
        const Skipped* off_after = skipped(after, "off");
        CHECK(off_after != nullptr && off_after->choices && off_after->choices->on_disk);
    });

    run("start steps: the last start records the lists, the approvals and each loading plugin's settings", [] {
        PluginInventory inv = inventory({local("chooser", kSelector), local("off")});
        PlayerChoices choices;
        choices.anvil_toml.disabled_plugins = {"off"};
        choices.anvil_toml.allow_ironman = {"chooser"};
        choices.trust.entries = {approval("One", "m-ok", "h1")};
        const StartPlan plan = plan_start(inv, choices, {});

        TestStart start;
        const PlannedPlugin& p = plan.load.at(0);
        ResolvedPlugin r;
        r.manifest = *p.manifest;
        r.settings = inv.local[0].check.settings;
        r.profile = p.profile;
        r.choices = p.choices;
        r.effective = p.effective;
        start.add(std::move(r));
        start.make();
        const LastStart last = last_start_of(plan, choices.trust, true, start.set(), "9.9.9", "2026-12-03T10:00:00Z");
        CHECK(last.anvil_version == "9.9.9" && last.written == "2026-12-03T10:00:00Z" && last.safe_mode);
        CHECK(last.disabled_plugins == std::vector<std::string>{"off"});
        CHECK(last.allow_ironman == std::vector<std::string>{"chooser"});
        CHECK(last.approvals.size() == 1 && last.approvals[0].id == "m-ok" && last.approvals[0].hash == "h1");
        CHECK(last.settings.count("chooser") == 1 && last.settings.at("chooser").at("budget_mb") == "1024");
        CHECK(last.profiles.count("chooser") == 1 && last.profiles.at("chooser").selected == kProfileAuto);
        // The profile underneath (ADR 0023, point 14): Automatic, with nothing of the player's own over it.
        CHECK(last.profiles.at("chooser").base == kProfileAuto);
    });

    run("start steps: the log's label of a mod's plugin", [] {
        ModPlugin p;
        p.id = "probe";
        p.mod.name = "Probe Mod";
        CHECK(mod_plugin_label(p) == "probe from mod 'Probe Mod' (local mod)");
        p.mod.workshop_id = "123";
        CHECK(mod_plugin_label(p) == "probe from mod 'Probe Mod' (Workshop 123)");
    });
}
