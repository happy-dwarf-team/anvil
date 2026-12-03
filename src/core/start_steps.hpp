#pragma once

// The steps of a start that decide something without acting on the game
// (design §10): the start's conditions, the plugin set's input from the start
// plan, and the record of what the start used. The loader's start-up
// (runtime.cpp) runs them in its order; the tests run each on its own.

#include "benchmark.hpp"
#include "last_start.hpp"
#include "plugin_inventory.hpp"
#include "plugin_set.hpp"
#include "safe_mode.hpp"
#include "start_plan.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace anvil {

// An environment variable's value; nullopt when it is not set.
using EnvironmentLookup = std::function<std::optional<std::string>(const std::string& name)>;

// The conditions of this start that are not the player's choices: the safe
// start the journal decided, the benchmark arm, this Anvil's version, and the
// settings profile ANVIL_<ID>_<NAME> chooses for each plugin with a profile
// selector (ADR 0015).
StartConditions start_conditions(const StartRecord& record, const std::optional<BenchmarkArm>& arm,
                                 const PluginInventory& inventory, const EnvironmentLookup& environment);

// The approved copies a start could not make, by index of StartPlan::mods:
// the error.
using CopyErrors = std::map<int, std::string>;

// By plugin id: the choices of a plugin whose files this start wrote, as the
// files hold them now (PlayerFilesOutcome::states; ADR 0023, point 13).
using SavedChoices = std::map<std::string, PlayerState>;

// What the plugin set is made of: the plan's plugins in load order with their
// verified symbols, settings, choices and modules, then the skipped ones.
struct PluginSetInput {
    std::vector<ResolvedPlugin> load;
    std::vector<Skipped> skipped;
    // Of each plugin to load whose symbols were verified, in load order: its
    // id and how many symbols (the log's "N symbol(s) verified").
    std::vector<std::pair<std::string, size_t>> verified;
};

// The plugin set's input from the plan: a plugin whose approved copy could
// not be made (copy_errors) fails at its load with the error. A plugin's
// choices are those the start's writes saved (saved), else the plan's. A local
// plugin that is off keeps its plugin.toml, settings.toml and choices, so
// anvil.control shows its modules, settings and dependencies (ADR 0013).
PluginSetInput plugin_set_input(const PluginInventory& inventory, const StartPlan& plan,
                                const std::filesystem::path& anvil_dir, uintptr_t image_base,
                                const CopyErrors& copy_errors, const SavedChoices& saved);

// What this start used (ADR 0013, point 8; ADR 0023, point 14), once the
// players' files were written and the plugin set read every plugin's choices:
// data/anvil/last-start.toml.
LastStart last_start_of(const StartPlan& plan, const TrustFile& trust, bool safe_mode, const PluginSet& plugins,
                        std::string anvil_version, std::string written);

// "<id> from mod '<name>' (local mod)" or "(Workshop <id>)": how the log names
// a mod's plugin.
std::string mod_plugin_label(const ModPlugin& plugin);

}  // namespace anvil
