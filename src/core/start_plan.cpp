#include "start_plan.hpp"

#include "profiles.hpp"

#include "crash_history.hpp"
#include "last_start.hpp"
#include "log.hpp"
#include "player_save.hpp"
#include "plugin_hash.hpp"
#include "semver.hpp"

#include <algorithm>
#include <functional>
#include <set>

namespace anvil {

namespace fs = std::filesystem;

namespace {

fs::path data_dir(const fs::path& anvil_dir, const std::string& id) { return anvil_dir / "data" / widen(id); }

bool listed(const std::vector<std::string>& list, const std::string& id) {
    return std::find(list.begin(), list.end(), id) != list.end();
}

// The settings a plugin's choices are read against (ADR 0023): its
// settings.toml, or none for a plugin that declares no settings file. nullptr
// without a plugin.toml that parses, and while its settings.toml does not
// parse or fit plugin.toml: the choices wait until it does.
const SettingsFile* choices_schema(const PluginCheck& check) {
    static const SettingsFile none;
    if (!check.manifest.manifest) return nullptr;
    if (check.settings_fit && check.settings) return &*check.settings;
    return check.manifest.manifest->settings.empty() ? &none : nullptr;
}

// Whether a player's file can hold anything for the plugin: it declares a
// setting, a retired setting or a module.
bool has_choices(const PluginCheck& check) {
    const SettingsFile* schema = choices_schema(check);
    return schema != nullptr &&
           (!schema->settings.empty() || !schema->retired.empty() || !check.manifest.manifest->modules.empty());
}

// One of the plugin's modules is in a module list of anvil.toml.
bool has_list_entries(const AnvilSettings& lists, const Manifest& manifest) {
    return std::any_of(manifest.modules.begin(), manifest.modules.end(), [&](const Module& m) {
        const std::string key = module_key(manifest, m);
        return listed(lists.enabled_modules, key) || listed(lists.disabled_modules, key);
    });
}

// The first Anvil whose start reads the player's layers (ADR 0023).
const Version kLayersSince{1, 29, 0, {}};

// The check a mod's plugin loads with: its approved copy's when that is not
// the mod's folder (an update waits), else the folder's. The copy's check is
// that of another mod's folder with its hash when one has it, never the
// waiting update's: those are not the files that load.
const PluginCheck* load_check(const PluginInventory& inventory, const ModPlugin& decided, size_t index) {
    if (decided.state == ModPluginState::UpdatePending && decided.approval) {
        return inventory.copy_check(decided.id, decided.approval->hash);
    }
    return &inventory.mods[index].check;
}

// A plugin that does not load, from what decides it.
void set_skip(PlannedPlugin& p, i18n::Message why, SkipKind kind, bool disabled) {
    p.reason = LoadReason(std::move(why), kind, disabled);
    p.not_loading = disabled ? NotLoading::Off : NotLoading::CannotLoad;
}

// The hold that names the folder hash of the local plugin in `folder`
// (ADR 0016 A2); nullptr for none.
const Hold* local_hold(const PlayerChoices& choices, const fs::path& folder) {
    const auto it = choices.held_local_hashes.find(folder);
    return it == choices.held_local_hashes.end() ? nullptr : choices.trust.hold(it->second);
}

i18n::Message held_message(const Hold& hold) { return i18n::Message("held", {hold.since.substr(0, 10)}); }

// A candidate of the resolver: its manifest and why its check failed.
struct Candidate {
    PlannedPlugin plugin;
    Manifest manifest;
    i18n::Message check_failure;
};

}  // namespace

const char* not_loading_name(NotLoading why) {
    switch (why) {
    case NotLoading::None: return "";
    case NotLoading::Off: return "off";
    case NotLoading::NeedsPlugin: return "needs";
    case NotLoading::NotInstalled: return "not-installed";
    case NotLoading::WaitsForApproval: return "approval";
    case NotLoading::CannotLoad: return "cannot-load";
    case NotLoading::Held: return "held";
    }
    return "";
}

PlayerChoices read_player_choices(const PluginInventory& inventory) {
    return read_player_choices(inventory, read_anvil_settings(inventory.anvil_dir / "anvil.toml"));
}

PlayerChoices read_player_choices(const PluginInventory& inventory, AnvilSettings anvil_toml) {
    PlayerChoices choices;
    choices.anvil_toml = std::move(anvil_toml);
    choices.trust = read_trust(inventory.anvil_dir / "trust.toml");
    choices.moved_retired = read_moved_retired(moved_retired_file(inventory.anvil_dir));
    // A local plugin is hashed only when a hold names its id (ADR 0016 A2):
    // the hash decides, and a folder that cannot be hashed is not held.
    for (const InventoryPlugin& p : inventory.local) {
        if (!choices.trust.holds_id(p.id)) continue;
        const FolderHash hash = hash_plugin_folder(p.folder);
        if (hash.error.empty()) choices.held_local_hashes.emplace(p.folder, hash.sha256);
    }
    // What 1.28 could have held as a custom set that was not in use: the file's
    // values and the entries in the module lists of a plugin with a selector.
    // Only for such a plugin does the last start matter (ADR 0023, point 12
    // and its amendment): the Anvil that made it, and whether the plugin had
    // its selector then.
    bool ask_last_start = false;
    const auto settings_file = [&](const std::string& id, const PluginCheck& check) {
        if (!has_choices(check)) return;
        auto [entry, added] = choices.settings_files.try_emplace(id);
        if (added) entry->second = read_player_file_text(data_dir(inventory.anvil_dir, id) / "settings.toml");
        const PlayerFileText& file = entry->second;
        if (!file.unreadable && check.settings_fit && check.settings->selector() != nullptr &&
            (file.text || has_list_entries(choices.anvil_toml, *check.manifest.manifest))) {
            ask_last_start = true;
        }
    };
    for (const InventoryPlugin& p : inventory.local) settings_file(p.id, p.check);
    for (const InventoryModPlugin& p : inventory.mods) settings_file(p.found.id, p.check);
    for (const InventoryCopy& c : inventory.copies) {
        if (c.check) settings_file(c.id, *c.check);
    }
    if (ask_last_start) {
        if (const auto last = read_last_start(inventory.anvil_dir / "data" / "anvil" / "last-start.toml")) {
            // A record of 1.29 or later was written by a start that read
            // layers: a format 1 file that start left (a write that failed, a
            // benchmark start) is not read as 1.28 held it a second time.
            const std::optional<Version> version = Version::parse(last->anvil_version);
            if (version && *version < kLayersSince) {
                for (const auto& entry : last->profiles) choices.earlier_selectors.insert(entry.first);
            }
        }
    }
    return choices;
}

const PlannedPlugin* StartPlan::of_local(size_t index) const {
    for (const auto* list : {&load, &skipped}) {
        for (const PlannedPlugin& p : *list) {
            if (p.local == static_cast<int>(index)) return &p;
        }
    }
    return nullptr;
}

const PlannedPlugin* StartPlan::of_mod(size_t index) const {
    for (const auto* list : {&load, &skipped}) {
        for (const PlannedPlugin& p : *list) {
            if (p.mod == static_cast<int>(index)) return &p;
        }
    }
    return nullptr;
}

const PlannedPlugin* StartPlan::find(std::string_view id) const {
    for (const auto* list : {&load, &skipped}) {
        for (const PlannedPlugin& p : *list) {
            if (p.id == id) return &p;
        }
    }
    return nullptr;
}

const PluginCheck* check_of(const PluginInventory& inventory, const StartPlan& plan, const PlannedPlugin& plugin) {
    if (plugin.local >= 0) return &inventory.local[static_cast<size_t>(plugin.local)].check;
    if (plugin.mod >= 0) {
        const size_t i = static_cast<size_t>(plugin.mod);
        return load_check(inventory, plan.mods[i], i);
    }
    return nullptr;
}

bool reads_list_approvals(const Version& anvil) {
    // From 1.29.0 too: trust.toml's `by` and `[[held]]` came with the layers.
    return reads_player_layers(anvil);
}

bool reads_player_layers(const Version& anvil) {
    if (!(anvil < kLayersSince)) return true;
    // A build between two releases carries the version of the last one: an
    // Anvil of this build's own version reads them as this build does.
    const std::optional<Version> own = Version::parse(ANVIL_VERSION);
    return own && !(anvil < *own) && !(*own < anvil);
}

PlayerState player_state_of(const SettingsFile& schema, const Manifest& manifest, std::string_view id,
                            const PlayerChoices& choices, const std::vector<PlaysetMod>& mods) {
    static const PlayerFileText no_file;
    const auto text = choices.settings_files.find(std::string(id));
    const PlayerFileText& file = text != choices.settings_files.end() ? text->second : no_file;
    PlayerInputs inputs;
    inputs.lists = &choices.anvil_toml;
    if (const auto recorded = choices.moved_retired.find(std::string(id)); recorded != choices.moved_retired.end()) {
        inputs.recorded = &recorded->second;
    }
    inputs.earlier_selector = choices.earlier_selectors.contains(std::string(id));
    inputs.mods = &mods;
    return read_player_state(schema, manifest, player_file_of(schema, manifest, file), inputs);
}

StartPlan plan_start(const PluginInventory& inventory, const PlayerChoices& choices, const StartConditions& conditions) {
    StartPlan plan;
    // A broken anvil.toml loads nothing (K3, #537): its lists are unknown.
    const bool broken = !choices.anvil_toml.error.empty();
    plan.enabled = choices.anvil_toml.enabled && !broken && !conditions.anvil_disabled;
    plan.safe_mode = plan.enabled && conditions.safe_mode;
    plan.lists = choices.anvil_toml;
    const bool writes = plan.enabled;  // a start that loads nothing writes nothing

    // The playset's plugins, decided against trust.toml (design §14).
    for (const InventoryModPlugin& m : inventory.mods) plan.mods.push_back(m.found);
    decide_mod_plugins(plan.mods, choices.trust, inventory.local_ids(), inventory.anvil_dir,
                       [&](const std::string& id, const std::string& hash) { return inventory.copy_exists(id, hash); });
    if (const std::string warning = trust_warning(choices.trust); !warning.empty()) plan.warnings.push_back(warning);

    // The approved copies trust.toml no longer names.
    if (writes && choices.trust.error.empty()) {
        for (const fs::path& id_dir : inventory.copy_ids) {
            const std::string id = narrow(id_dir.filename().wstring());
            const TrustEntry* e = choices.trust.find(id);
            if (e == nullptr) {
                plan.writes.remove.push_back(id_dir);
                continue;
            }
            for (const InventoryCopy& c : inventory.copies) {
                if (c.id == id && c.name != e->hash) plan.writes.remove.push_back(c.folder);
            }
        }
    }

    // Discovery: what skips a plugin before the player's choices count.
    std::vector<Candidate> candidates;
    for (size_t i = 0; i < inventory.local.size(); ++i) {
        const InventoryPlugin& local = inventory.local[i];
        PlannedPlugin p;
        p.id = local.id;
        p.folder = local.folder;
        p.local = static_cast<int>(i);
        const auto& parsed = local.check.manifest.manifest;
        if (parsed) {
            p.manifest = *parsed;
            add_implied_dependencies(*p.manifest);
        }
        const bool off = !plan.enabled || listed(plan.lists.disabled_plugins, p.id);
        if (const Hold* hold = parsed ? local_hold(choices, local.folder) : nullptr) p.hold = *hold;
        if (!parsed) {
            set_skip(p, local.check.skip, SkipKind::other, !plan.enabled);
            p.not_loading = NotLoading::CannotLoad;  // nothing the player can switch on
        } else if (!local.check.entry_missing.empty()) {
            set_skip(p, local.check.entry_missing, SkipKind::other, off);
        } else if (p.hold && p.hold->holds()) {
            set_skip(p, held_message(*p.hold), SkipKind::other, false);
            p.not_loading = NotLoading::Held;
        } else if (plan.safe_mode && !loads_in_safe_mode(p.id)) {
            set_skip(p, i18n::Message("safe_mode", {}), SkipKind::safe_mode, false);
        } else if (i18n::Message why = plan.safe_mode || (plan.enabled && conditions.plugins_off)
                                           ? safe_mode_exclusion(p.id, conditions.crashes)
                                           : i18n::Message();
                   !why.empty()) {
            set_skip(p, std::move(why), SkipKind::safe_mode, false);
        } else {
            candidates.push_back({p, *parsed, local.check.skip});
            continue;
        }
        plan.skipped.push_back(std::move(p));
    }
    for (size_t i = 0; i < plan.mods.size(); ++i) {
        const ModPlugin& m = plan.mods[i];
        if (m.state == ModPluginState::Shadowed) continue;
        PlannedPlugin p;
        p.id = m.id;
        p.folder = m.folder;
        p.mod = static_cast<int>(i);
        p.mod_name = m.mod.name;
        const i18n::Message source =
            m.mod.workshop_id.empty() ? i18n::Message("local_mod", {}) : i18n::Message("workshop_item", {m.mod.workshop_id});
        const auto skip = [&](const i18n::Message& reason, SkipKind kind) {
            set_skip(p, i18n::Message("from_mod", {m.mod.name, source, reason}), kind, false);
            p.reason.awaiting_approval = !m.loads() && (m.state == ModPluginState::Pending || m.state == ModPluginState::Conflict);
            plan.skipped.push_back(p);
        };
        // No check of the copy that would load: trust.toml changed after the
        // inventory was taken (the next start's plan during a game). Nothing
        // loads on a check of other files.
        static const PluginCheck unchecked = [] {
            PluginCheck c;
            c.skip = i18n::Message("the approved copy was not checked; restart the game");
            return c;
        }();
        const PluginCheck* checked = load_check(inventory, m, i);
        const PluginCheck& check = checked != nullptr ? *checked : unchecked;
        if (check.manifest.manifest) {
            p.manifest = *check.manifest.manifest;
            add_implied_dependencies(*p.manifest);
        } else if (m.manifest) {
            p.manifest = *m.manifest;
            add_implied_dependencies(*p.manifest);
        }
        if (!m.loads()) {
            skip(m.why, m.state == ModPluginState::Pending    ? SkipKind::approval
                        : m.state == ModPluginState::Conflict ? SkipKind::conflict
                                                               : SkipKind::other);
            if (m.state == ModPluginState::Pending) plan.skipped.back().not_loading = NotLoading::WaitsForApproval;
            continue;
        }
        // The hash that loads is the approved one (ADR 0016 A2).
        if (const Hold* hold = choices.trust.hold(m.approval->hash)) {
            p.hold = *hold;
            if (hold->holds()) {
                skip(held_message(*hold), SkipKind::other);
                plan.skipped.back().not_loading = NotLoading::Held;
                continue;
            }
        }
        if (plan.safe_mode) {
            skip(i18n::Message("safe_mode", {}), SkipKind::safe_mode);
            continue;
        }
        if (plan.enabled && conditions.plugins_off) {
            if (i18n::Message why = safe_mode_exclusion(m.id, conditions.crashes); !why.empty()) {
                skip(why, SkipKind::safe_mode);
                continue;
            }
        }
        p.folder = m.load_folder;
        if (p.manifest) p.manifest->folder = m.load_folder;
        p.approved_hash = m.approval->hash;
        if (m.copy_missing && writes) {
            p.makes_copy = true;
            plan.writes.copies.push_back({m.id, static_cast<int>(i), m.folder, m.load_folder, m.approval->hash});
        }
        if (!check.manifest.manifest) {
            skip(i18n::Message("copy_broken", {check.skip}), SkipKind::other);
            continue;
        }
        if (!check.entry_missing.empty()) {
            skip(i18n::Message("copy_broken", {check.entry_missing}), SkipKind::other);
            continue;
        }
        candidates.push_back({p, *p.manifest, check.skip});
    }

    // The resolver: the player's switch, the arm, the host, the check, conflicts, dependencies.
    std::map<fs::path, size_t> by_folder;
    for (size_t i = 0; i < candidates.size(); ++i) by_folder.emplace(candidates[i].manifest.folder, i);
    if (!plan.enabled) {
        for (Candidate& c : candidates) {
            set_skip(c.plugin,
                     broken ? i18n::Message("anvil_toml_broken", {std::to_string(choices.anvil_toml.line)})
                            : i18n::Message("all_disabled", {}),
                     SkipKind::other, true);
            plan.skipped.push_back(std::move(c.plugin));
        }
    } else {
        ResolveInput input;
        input.host_api = conditions.host_api;
        input.host_version = conditions.host_version;
        input.disabled = plan.lists.disabled_plugins;
        if (conditions.benchmark && !conditions.benchmark->with) input.benchmark_without = conditions.benchmark->plugin;
        for (const Candidate& c : candidates) {
            input.manifests.push_back(c.manifest);
            input.check_failures.push_back(c.check_failure);
        }
        ResolveResult resolved = resolve(input);
        for (Manifest& m : resolved.order) {
            PlannedPlugin p = candidates[by_folder.at(m.folder)].plugin;
            p.manifest = std::move(m);
            plan.load.push_back(std::move(p));
        }
        for (Skipped& s : resolved.skipped) {
            const auto it = by_folder.find(s.folder);
            PlannedPlugin p = it != by_folder.end() ? candidates[it->second].plugin : PlannedPlugin{};
            if (it == by_folder.end()) {
                p.id = s.id;
                p.folder = s.folder;
            }
            p.not_loading = s.reason.disabled ? NotLoading::Off : NotLoading::CannotLoad;
            p.reason = std::move(s.reason);
            plan.skipped.push_back(std::move(p));
        }
    }

    // Why a plugin skipped for a dependency does not load, as the player
    // reads it: the first required plugin that does not load, and the path to
    // the one that is missing (the Plugins tab's line, ui-guidelines §5).
    std::set<std::string> loading;
    for (const PlannedPlugin& p : plan.load) loading.insert(p.id);
    std::function<void(PlannedPlugin&, std::vector<std::string>&)> classify = [&](PlannedPlugin& p,
                                                                                   std::vector<std::string>& visiting) {
        if (p.reason.why().code != "requires_missing" && p.reason.why().code != "needs_anvil_game") return;
        p.not_loading = NotLoading::CannotLoad;
        if (!p.manifest) return;
        visiting.push_back(p.id);
        for (const Dependency& d : p.manifest->dependencies) {
            if (d.optional || loading.contains(d.id)) continue;
            if (std::find(visiting.begin(), visiting.end(), d.id) != visiting.end()) continue;
            PlannedPlugin* dep = nullptr;
            for (PlannedPlugin& other : plan.skipped) {
                if (other.id == d.id) {
                    dep = &other;
                    break;
                }
            }
            if (dep == nullptr) {
                if (inventory.installed(d.id)) continue;  // shadowed: the local plugin decides
                p.not_loading = NotLoading::NotInstalled;
                p.missing = d.id;
                break;
            }
            classify(*dep, visiting);
            if (dep->not_loading == NotLoading::NeedsPlugin || dep->not_loading == NotLoading::NotInstalled) {
                p.not_loading = dep->not_loading;
                p.missing = dep->missing;
                p.through = {d.id};
                p.through.insert(p.through.end(), dep->through.begin(), dep->through.end());
            } else {
                p.not_loading = NotLoading::NeedsPlugin;
                p.missing = d.id;
            }
            break;
        }
        visiting.pop_back();
    };
    for (PlannedPlugin& p : plan.skipped) {
        if (!p.reason.disabled && p.not_loading == NotLoading::CannotLoad && p.missing.empty()) {
            std::vector<std::string> visiting;
            classify(p, visiting);
        }
    }

    // The player's choices (ADR 0023): for every plugin whose files parse, the
    // layers its files hold (the player's file, the pins of anvil.toml) and what
    // they give at this start over the settings profile and the plugin's
    // defaults: each module on or off, and the profile in effect. A file in an
    // earlier shape is read as the Anvil that wrote it meant it, and the start
    // writes it in format 2 (point 13): of every local plugin, loading or not,
    // and of the mods' plugins that load; not in a benchmark start, which writes
    // no file (docs/spec/benchmark-v1.md §2) and reads the earlier shape in memory.
    std::set<std::string> applied;  // by id: the first plugin's choices reach plan.lists and the writes
    for (auto* list : {&plan.load, &plan.skipped}) {
        for (PlannedPlugin& p : *list) {
            if (!p.manifest) continue;
            const PluginCheck* check = check_of(inventory, plan, p);
            const SettingsFile* schema = check != nullptr ? choices_schema(*check) : nullptr;
            if (schema == nullptr) {
                // Its settings.toml does not parse: the lists alone say its modules, and nothing of it is written.
                for (const Module& mod : p.manifest->modules) {
                    p.modules_on.push_back(module_enabled(choices.anvil_toml, module_key(*p.manifest, mod), mod.enabled_by_default));
                }
                continue;
            }
            p.choices = player_state_of(*schema, *p.manifest, p.id, choices, inventory.playset.mods);
            const auto variable = conditions.profiles.find(p.id);
            p.effective = effective_choices(*schema, *p.manifest, *p.choices,
                                            variable != conditions.profiles.end() ? std::optional<std::string>(variable->second)
                                                                                  : std::nullopt);
            p.modules_on = p.effective->modules_on;
            p.profile = p.effective->profile;

            // Of an id, one folder's choices count for the files: not a second folder with the id
            // of another (its data/<id> is the other's), and of an id that loads only the folder
            // that loads. A mod's plugin that does not load leaves its files as they are.
            if (!writes) continue;
            // The plugins that load come first here, so `applied` gives the id to the folder that loads.
            const bool duplicate = p.mod < 0 && p.reason.why().code == "duplicate_id";
            if (duplicate || (p.mod >= 0 && !p.loads()) || !applied.insert(p.id).second) continue;
            const PlayerState& state = *p.choices;
            // The lists as they apply at this start, whether or not the files follow.
            for (const std::string& module : state.dropped_pins) {
                const std::string key = p.id + "." + module;
                std::erase(plan.lists.enabled_modules, key);
                std::erase(plan.lists.disabled_modules, key);
            }
            for (const RetiredGrant& g : state.grants) {
                const std::string key = p.id + "." + g.module;
                if (g.ironman && !listed(plan.lists.allow_ironman, key)) plan.lists.allow_ironman.push_back(key);
                if (g.multiplayer && !listed(plan.lists.allow_multiplayer, key)) plan.lists.allow_multiplayer.push_back(key);
            }
            if (!state.needs_write()) {
                if (state.usable && !conditions.benchmark && choices.moved_retired.contains(p.id)) {
                    plan.writes.forget_moved.push_back(p.id);
                }
                continue;
            }
            if (conditions.benchmark) {
                plan.notes.emplace_back(p.id, RetiredMoveNote{ANVIL_LOG_INFO,
                                                              "a benchmark start writes neither anvil.toml nor settings.toml: "
                                                              "the player's choices are read from the files as they are, "
                                                              "which stay for the next start to rewrite"});
                continue;
            }
            const auto text = choices.settings_files.find(p.id);
            plan.writes.player_files.push_back({p.id, data_dir(inventory.anvil_dir, p.id) / "settings.toml",
                                                text != choices.settings_files.end() ? text->second : PlayerFileText(),
                                                *p.manifest, *schema, state});
        }
    }
    return plan;
}

PlayerFilesOutcome carry_out_player_files(const StartPlan& plan, const PlayerChoices& choices, const fs::path& anvil_dir) {
    PlayerFilesOutcome out;
    const PlayerBackup backup = new_player_backup(anvil_dir);
    const fs::path anvil_toml = anvil_dir / "anvil.toml";
    MovedRetiredRecord record = choices.moved_retired;
    for (const PlannedPlayerFile& planned : plan.writes.player_files) {
        PlayerState state = planned.state;
        PlayerSaveTarget target;
        target.player_file = planned.player_file;
        target.anvil_toml = anvil_toml;
        target.backup = &backup;
        target.read_as = &planned.read_as.text;
        const PlayerSave saved = save_player_state(planned.schema, planned.manifest, state, target);
        for (const PlayerSave::Note& note : saved.notes) out.notes.push_back({planned.plugin, note.level, note.message});
        if (!saved.saved) {
            out.notes.push_back({planned.plugin, ANVIL_LOG_WARNING, saved.error + "; the next start tries again"});
            continue;
        }
        // The file holds no retired value any more, so nothing of the plugin is left to remember as moved.
        record.erase(planned.plugin);
        out.states.emplace(planned.plugin, std::move(state));
    }
    for (const std::string& id : plan.writes.forget_moved) record.erase(id);
    if (moved_retired_text(record) != moved_retired_text(choices.moved_retired)) {
        const fs::path file = moved_retired_file(anvil_dir);
        std::string error;
        if (!backup_file(backup, file, "retired-moved.toml", error) || !write_moved_retired(file, record, error)) {
            out.notes.push_back({"anvil", ANVIL_LOG_WARNING, "data/anvil/retired-moved.toml is left as it is: " + error});
        } else if (record.empty()) {
            out.notes.push_back({"anvil", ANVIL_LOG_INFO,
                                 "data/anvil/retired-moved.toml is removed: no player's file holds a value it recorded; backup in " +
                                     backup.shown()});
        }
    }
    std::error_code ec;
    if (fs::exists(backup.dir(), ec)) prune_player_backups(anvil_dir);
    return out;
}

NextStart read_next_start(const fs::path& anvil_dir) {
    NextStart next;
    next.record = read_start_record(anvil_dir);
    next.conditions.safe_mode = next.record.safe_mode;
    next.conditions.plugins_off = next.record.plugins_off;
    if (next.record.safe() != SafeStart::none) next.conditions.crashes = next.record.crashes;
    return next;
}

}  // namespace anvil
