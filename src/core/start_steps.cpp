#include "start_steps.hpp"

#include "settings.hpp"

namespace anvil {

StartConditions start_conditions(const StartRecord& record, const std::optional<BenchmarkArm>& arm,
                                 const PluginInventory& inventory, const EnvironmentLookup& environment) {
    StartConditions conditions;
    conditions.safe_mode = record.safe_mode;
    conditions.plugins_off = record.plugins_off;
    conditions.crashes = record.crashes;
    conditions.benchmark = arm;
    conditions.host_version = Version::parse(ANVIL_VERSION);
    // ADR 0015: ANVIL_<ID>_<NAME> of a profile selector chooses the profile for this start.
    const auto choose = [&](const std::string& id, const PluginCheck& check) {
        if (!check.settings_fit || !check.settings) return;
        if (const Setting* selector = check.settings->selector()) {
            if (auto value = environment(setting_environment_name(id, selector->name))) {
                conditions.profiles.emplace(id, std::move(*value));
            }
        }
    };
    for (const InventoryPlugin& p : inventory.local) choose(p.id, p.check);
    for (const InventoryModPlugin& p : inventory.mods) choose(p.found.id, p.check);
    return conditions;
}

PluginSetInput plugin_set_input(const PluginInventory& inventory, const StartPlan& plan,
                                const std::filesystem::path& anvil_dir, uintptr_t image_base,
                                const CopyErrors& copy_errors, const SavedChoices& saved) {
    // The choices as the files hold them now: the saved state, else the plan's.
    const auto choices_now = [&](const PlannedPlugin& p) -> std::optional<PlayerState> {
        if (!p.choices) return std::nullopt;
        const auto written = saved.find(p.id);
        return written != saved.end() ? written->second : *p.choices;
    };
    PluginSetInput input;
    input.load.reserve(plan.load.size());
    for (const PlannedPlugin& p : plan.load) {
        ResolvedPlugin r;
        const PluginCheck* check = check_of(inventory, plan, p);
        if (check != nullptr && check->symbols && check->verified) {
            SymbolFile declared = *check->symbols;
            adopt_verified_bytes(declared, check->verification);
            r.symbols = PluginSymbols(declared, check->verification, image_base);
            input.verified.emplace_back(p.id, check->verification.symbols.size());
        }
        if (check != nullptr && check->settings_fit) r.settings = check->settings;
        r.approved_hash = p.approved_hash;
        r.data_dir = anvil_dir / "data" / p.id;
        r.modules_on = p.modules_on;
        r.profile = p.profile;
        r.choices = choices_now(p);
        r.effective = p.effective;
        if (const auto failed = copy_errors.find(p.mod); failed != copy_errors.end()) {
            r.cannot_load = i18n::Message("copy_failed", {failed->second});
        }
        r.manifest = *p.manifest;
        input.load.push_back(std::move(r));
    }
    input.skipped.reserve(plan.skipped.size());
    for (const PlannedPlugin& p : plan.skipped) {
        Skipped s;
        s.id = p.id;
        s.reason = p.reason;
        s.folder = p.folder;
        s.mod = p.mod_name;
        if (p.local >= 0 && p.manifest) {
            s.manifest = p.manifest;
            s.data_dir = anvil_dir / "data" / p.id;
            const PluginCheck& check = inventory.local[static_cast<size_t>(p.local)].check;
            if (check.settings_fit) s.settings = check.settings;
            s.profile = p.profile;
            s.choices = choices_now(p);
            s.effective = p.effective;
        }
        input.skipped.push_back(std::move(s));
    }
    return input;
}

LastStart last_start_of(const StartPlan& plan, const TrustFile& trust, bool safe_mode, const PluginSet& plugins,
                        std::string anvil_version, std::string written) {
    LastStart last;
    last.anvil_version = std::move(anvil_version);
    last.written = std::move(written);
    last.safe_mode = safe_mode;
    last.disabled_plugins = plan.lists.disabled_plugins;
    last.allow_ironman = plan.lists.allow_ironman;
    last.allow_multiplayer = plan.lists.allow_multiplayer;
    last.enabled_modules = plan.lists.enabled_modules;
    last.disabled_modules = plan.lists.disabled_modules;
    for (const TrustEntry& e : trust.entries) last.approvals.push_back({e.id, e.mod, e.version, e.hash});
    for (size_t i = 0; i < plugins.resolved_count(); ++i) {
        const PluginRecord& p = plugins.at(i);
        const PluginSettings& values = p.settings();
        if (!values.has_choices()) continue;
        if (values.size() != 0) {
            auto& out = last.settings[p.id()];
            for (const Setting& s : values.schema().settings) {
                if (const auto v = values.saved(s.id)) out[s.name] = setting_toml(s, *v);
            }
        }
        const EffectiveChoices& start = values.start();
        if (const auto& profile = values.profile()) {
            last.profiles[p.id()] = {profile->selected, profile->resolved, start.base};
        }
        const std::vector<Module>& modules = p.manifest().modules;
        for (size_t m = 0; m < modules.size() && m < start.modules_on.size(); ++m) {
            last.modules[p.id()][modules[m].id] = start.modules_on[m];
        }
    }
    return last;
}

std::string mod_plugin_label(const ModPlugin& p) {
    return p.id + " from mod '" + p.mod.name + "' (" +
           (p.mod.workshop_id.empty() ? std::string("local mod") : "Workshop " + p.mod.workshop_id) + ")";
}

}  // namespace anvil
