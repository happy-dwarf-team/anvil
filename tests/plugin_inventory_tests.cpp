// The plugin inventory (ADR 0014) on folders laid out on disk: what
// take_inventory reads and checks, and what a start plan made from it loads.
// Part of anvil_tests.
#include "core/log.hpp"
#include "core/mod_plugins.hpp"
#include "core/plugin_hash.hpp"
#include "core/plugin_inventory.hpp"
#include "core/start_plan.hpp"
#include "core/trust.hpp"
#include "test_support.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

using namespace anvil;
namespace fs = std::filesystem;

namespace {

void write(const fs::path& file, std::string_view text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

// One folder per process: a second run of these tests at the same time does not share it.
fs::path fresh(const char* name) {
    const fs::path dir = fs::temp_directory_path() / (std::string(name) + "-" + std::to_string(GetCurrentProcessId()));
    std::error_code ignored;
    fs::remove_all(dir, ignored);
    fs::create_directories(dir);
    return dir;
}

// A mod `name` in user/mod with the plugin `id` of `version`; returns the plugin's folder.
fs::path mod_plugin(const fs::path& user, const std::string& name, const std::string& id, const std::string& version) {
    const fs::path folder = user / "mod" / widen(name) / "anvil" / widen(id);
    write(folder / "plugin.toml", plugin_toml(id, "", version));
    write(folder / (id + ".dll"), "MZ");
    write(user / "mod" / widen(name + ".mod"), "name=\"" + name + "\"\npath=\"mod/" + name + "\"\n");
    return folder;
}

void enable_mods(const fs::path& user, const std::vector<std::string>& names) {
    std::string list;
    for (const std::string& n : names) list += (list.empty() ? "\"mod/" : ",\"mod/") + n + ".mod\"";
    write(user / "dlc_load.json", "{\"enabled_mods\":[" + list + "]}");
}

TrustEntry approval(const std::string& mod, const std::string& id, const std::string& version, const std::string& hash) {
    TrustEntry e;
    e.id = id;
    e.version = version;
    e.mod = "mod/" + mod + ".mod";
    e.mod_name = mod;
    e.hash = hash;
    e.approved = "2026-11-15T10:00:00Z";
    return e;
}

void copy_folder(const fs::path& from, const fs::path& to) {
    fs::create_directories(to);
    fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::overwrite_existing);
}

}  // namespace

void plugin_inventory_tests() {
    run("plugin inventory: an update waits while another mod has the approved hash: the copy loads with that check", [] {
        const fs::path dir = fresh("anvil-inventory-update-other-mod");
        const fs::path anvil = dir / "anvil";
        const fs::path user = dir / "user";
        // One updated x to 2.0.0; Two still ships the 1.0.0 the player approved from One.
        mod_plugin(user, "One", "x", "2.0.0");
        const fs::path old = mod_plugin(user, "Two", "x", "1.0.0");
        enable_mods(user, {"One", "Two"});
        const std::string h1 = hash_plugin_folder(old).sha256;
        copy_folder(old, approved_copy(anvil, "x", h1));
        std::string error;
        CHECK(write_trust(anvil / "trust.toml", {approval("One", "x", "1.0.0", h1)}, error));

        const PluginInventory inventory = take_inventory(anvil, user, GameImage{});
        const StartPlan plan = plan_start(inventory, read_player_choices(inventory), {});
        CHECK(plan.mods.size() == 2 && plan.mods[0].state == ModPluginState::UpdatePending &&
              plan.mods[1].state == ModPluginState::Conflict);
        const PlannedPlugin* x = plan.find("x");
        CHECK(x != nullptr && x->not_loading == NotLoading::None && x->folder == approved_copy(anvil, "x", h1));
        // The copy's plugin.toml, not the update's: the DLL that loads is 1.0.0's.
        CHECK(x != nullptr && x->manifest && x->manifest->version.to_string() == "1.0.0");
        const PluginCheck* check = x != nullptr ? check_of(inventory, plan, *x) : nullptr;
        CHECK(check != nullptr && check->manifest.manifest && check->manifest.manifest->version.to_string() == "1.0.0");
        fs::remove_all(dir);
    });

    run("plugin inventory: an approved copy of a hash trust.toml no longer names is not checked", [] {
        const fs::path dir = fresh("anvil-inventory-stale-copy");
        const fs::path anvil = dir / "anvil";
        const fs::path user = dir / "user";
        const fs::path now = mod_plugin(user, "One", "x", "2.0.0");
        enable_mods(user, {"One"});
        const std::string h2 = hash_plugin_folder(now).sha256;
        // The copy of 1.0.0, from before the player approved the update.
        const fs::path source = dir / "x-1.0.0";
        write(source / "plugin.toml", plugin_toml("x", "", "1.0.0"));
        write(source / "x.dll", "MZ");
        const std::string h1 = hash_plugin_folder(source).sha256;
        const fs::path stale = approved_copy(anvil, "x", h1);
        copy_folder(source, stale);
        std::string error;
        CHECK(write_trust(anvil / "trust.toml", {approval("One", "x", "2.0.0", h2)}, error));

        const PluginInventory inventory = take_inventory(anvil, user, GameImage{});
        CHECK(inventory.copies.size() == 1 && inventory.copies[0].folder == stale && !inventory.copies[0].check);
        const StartPlan plan = plan_start(inventory, read_player_choices(inventory), {});
        CHECK(plan.writes.remove.size() == 1 && plan.writes.remove[0] == stale);
        // The copy trust.toml names while the mod has another hash is checked.
        CHECK(write_trust(anvil / "trust.toml", {approval("One", "x", "1.0.0", h1)}, error));
        const PluginInventory waits = take_inventory(anvil, user, GameImage{});
        CHECK(waits.copies.size() == 1 && waits.copies[0].check.has_value() && !waits.copies[0].damaged);
        fs::remove_all(dir);
    });

    run("plugin inventory: a damaged approved copy is made again from an unchanged mod, else waits for approval (T4, #543)", [] {
        const fs::path dir = fresh("anvil-inventory-damaged-copy");
        const fs::path anvil = dir / "anvil";
        const fs::path user = dir / "user";
        const fs::path in_mod = mod_plugin(user, "One", "x", "1.0.0");
        enable_mods(user, {"One"});
        const std::string h1 = hash_plugin_folder(in_mod).sha256;
        const fs::path copy = approved_copy(anvil, "x", h1);
        copy_folder(in_mod, copy);
        std::string error;
        CHECK(write_trust(anvil / "trust.toml", {approval("One", "x", "1.0.0", h1)}, error));
        const auto plan_of = [&] {
            const PluginInventory inventory = take_inventory(anvil, user, GameImage{});
            return std::make_pair(inventory.copies.size() == 1 && inventory.copies[0].damaged,
                                  plan_start(inventory, read_player_choices(inventory), {}));
        };
        {
            const auto [damaged, plan] = plan_of();
            CHECK(!damaged && plan.mods.size() == 1 && !plan.mods[0].copy_missing && plan.writes.copies.empty());
        }
        // A file of the copy changed (a disk error, a tool): the plan makes it again from the mod.
        write(copy / "x.dll", "MZ damaged");
        {
            const auto [damaged, plan] = plan_of();
            CHECK(damaged && plan.mods.size() == 1 && plan.mods[0].state == ModPluginState::Approved);
            CHECK(plan.mods[0].copy_missing && plan.writes.copies.size() == 1 && plan.writes.copies[0].hash == h1);
            const PlannedPlugin* x = plan.find("x");
            CHECK(x != nullptr && x->not_loading == NotLoading::None && x->makes_copy);
        }
        // The mod changed too: nothing has the approved files, so it waits for approval (Approve shows).
        write(in_mod / "README.txt", "2.0");
        {
            const auto [damaged, plan] = plan_of();
            CHECK(damaged && plan.mods.size() == 1 && plan.mods[0].state == ModPluginState::Pending);
            const PlannedPlugin* x = plan.find("x");
            CHECK(x != nullptr && x->not_loading == NotLoading::WaitsForApproval && x->reason.awaiting_approval);
            CHECK(plan.writes.copies.empty());
        }
        fs::remove_all(dir);
    });

    run("plugin inventory: a symbols.toml that cannot be read leaves settings.toml checked and its retired values read", [] {
        // symbols.toml is there (plugin.toml parses) but another program holds it open without
        // sharing it (an antivirus scan, an editor): it cannot be read.
        const fs::path dir = fresh("anvil-inventory-unreadable-symbols");
        const fs::path anvil = dir / "anvil";
        const fs::path lode = anvil / "plugins" / "lode";
        write(lode / "plugin.toml", plugin_toml("lode", "symbols = \"symbols.toml\"\nsettings = \"settings.toml\"\n\n"
                                                        "[[modules]]\nid = \"flows\"\nname = \"Flows\"\naffects_gameplay = false\n"));
        write(lode / "lode.dll", "MZ");
        write(lode / "settings.toml", "[retired.flows_mode]\nmodule = \"flows\"\noff = [\"off\"]\n");
        write(anvil / "data" / "lode" / "settings.toml", "flows_mode = \"off\"\n");
        write(lode / "symbols.toml", "");
        const HANDLE held = CreateFileW((lode / "symbols.toml").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(held != INVALID_HANDLE_VALUE);

        const PluginInventory inventory = take_inventory(anvil, dir / "user", GameImage{});
        CHECK(inventory.local.size() == 1);
        const PluginCheck& check = inventory.local[0].check;
        CHECK(check.unreadable == "symbols.toml" && check.skip.code == "cannot_read" && !check.loadable());
        CHECK(check.settings.has_value() && check.settings_fit);
        const StartPlan plan = plan_start(inventory, read_player_choices(inventory), {});
        // The retired value is the player's own switch of the module (ADR 0023), and the start writes the file in format 2.
        CHECK(plan.load.empty() && plan.writes.player_files.size() == 1 && plan.writes.player_files[0].plugin == "lode");
        const PlannedPlugin* planned = plan.find("lode");
        CHECK(planned != nullptr && planned->modules_on == std::vector<bool>{false} && plan.lists.disabled_modules.empty());
        CloseHandle(held);
        fs::remove_all(dir);
    });

    run("plugin inventory: the first start of 1.29 writes the files a 1.28 player has in format 2, once (ADR 0023, point 13)", [] {
        const fs::path dir = fresh("anvil-inventory-first-start");
        const fs::path anvil = dir / "anvil";
        const fs::path user = dir / "user";
        const auto plugin = [&](const std::string& id, const std::string& manifest_extra, const std::string& settings) {
            const fs::path folder = anvil / "plugins" / widen(id);
            write(folder / "plugin.toml", plugin_toml(id, "settings = \"settings.toml\"\n" + manifest_extra));
            write(folder / (id + ".dll"), "MZ");
            write(folder / "settings.toml", settings);
        };
        const auto player = [&](const std::string& id) { return anvil / "data" / widen(id) / "settings.toml"; };
        const auto text_of = [](const fs::path& file) {
            std::ifstream in(file, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        };
        // What differs is printed, so a changed line of a file reads off the test's output.
        const auto same = [](const std::string& actual, const std::string& expected) {
            if (actual != expected) std::printf("  got:\n%s<<<\n", actual.c_str());
            return actual == expected;
        };
        const std::string level = "[setting.level]\ntype = \"int\"\ndefault = 1\nmin = 0\nmax = 9\nlabel = \"Level\"\n";
        // bellows: a selector with a profile for Big Mod; its player made a Custom under 1.28, which
        // copied the profile into the file and the module lists, then changed one value. A newer
        // copy of the plugin left a name this one does not know.
        plugin("bellows",
               "\n[[modules]]\nid = \"fast\"\nname = \"Fast\"\naffects_gameplay = false\n"
               "\n[[modules]]\nid = \"big\"\nname = \"Big\"\naffects_gameplay = false\ndefault = false\n",
               "[setting.profile]\ntype = \"profile\"\nlabel = \"Settings profile\"\n\n[profile.default]\nlabel = \"Default\"\n\n"
               "[profile.bigmod]\nlabel = \"Big Mod\"\nmatch = [{ name = \"Big Mod\" }]\nmodules = { big = true, fast = false }\n"
               "values = { budget_mb = 2048 }\n\n"
               "[setting.budget_mb]\ntype = \"int\"\ndefault = 1024\nmin = 64\nmax = 8192\nlabel = \"Budget\"\n\n"
               "[setting.interval_ms]\ntype = \"int\"\ndefault = 100\nmin = 0\nmax = 1000\nlabel = \"Interval\"\n");
        const std::string bellows_before = "# The player's values\nprofile = \"custom\"\nbudget_mb = 2048\ninterval_ms = 5\nfuture_knob = 3\n";
        write(player("bellows"), bellows_before);
        // lode: a retired setting that turned its module off, and an entry of anvil.toml for the same module.
        plugin("lode", "\n[[modules]]\nid = \"flows\"\nname = \"Flows\"\naffects_gameplay = true\nallow_multiplayer = \"opt-in\"\n",
               "[retired.flows_mode]\nmodule = \"flows\"\noff = [\"off\"]\n\n[retired.flows_mp]\nmodule = \"flows\"\nmultiplayer = [true]\n");
        write(player("lode"), "flows_mode = \"off\"\nflows_mp = true\n");
        // prior: a retired value a start before 1.29 moved while it could not write the player's file.
        plugin("prior", "\n[[modules]]\nid = \"m\"\nname = \"M\"\naffects_gameplay = false\n",
               "[retired.old_mode]\nmodule = \"m\"\noff = [\"off\"]\n");
        write(player("prior"), "old_mode = \"off\"\n");
        const std::string record_before = "format = 1\n\n[moved.prior]\nold_mode = \"\\\"off\\\"\"\n";
        write(anvil / "data" / "anvil" / "retired-moved.toml", record_before);
        // plain: one value. broken: a file that does not parse. quiet: no file. off: turned off by the player.
        plugin("plain", "", level);
        write(player("plain"), "level = 7\n");
        plugin("broken", "", level);
        write(player("broken"), "level = \n");
        plugin("quiet", "", level);
        plugin("off", "", level);
        write(player("off"), "level = 3\n");
        const std::string toml_before = "# my notes\nenabled = true\ndisabled_plugins = [\"off\"]\n"
                                        "enabled_modules = [\"bellows.big\", \"lode.flows\"]\n"
                                        "disabled_modules = [\"bellows.fast\"]  # too fast\nallow_ironman = [\"other\"]\n";
        write(anvil / "anvil.toml", toml_before);
        write(user / "mod" / "bigmod.mod", "name=\"Big Mod\"\npath=\"mod/bigmod\"\nversion=\"1.0\"\n");
        fs::create_directories(user / "mod" / "bigmod");
        enable_mods(user, {"bigmod"});

        const PluginInventory inventory = take_inventory(anvil, user, GameImage{});
        const PlayerChoices choices = read_player_choices(inventory);
        const StartPlan plan = plan_start(inventory, choices, {});
        // Every plugin has a plan entry, loading or not: the files of a local plugin that is off are written too.
        CHECK(plan.load.size() + plan.skipped.size() == 7 && plan.find("off") != nullptr && !plan.find("off")->loads());
        std::vector<std::string> planned;
        for (const PlannedPlayerFile& f : plan.writes.player_files) planned.push_back(f.plugin);
        std::sort(planned.begin(), planned.end());
        CHECK((planned == std::vector<std::string>{"bellows", "lode", "off", "plain", "prior"}));
        // The plan has this start's choices before any file is written.
        const PlannedPlugin* bellows = plan.find("bellows");
        CHECK(bellows != nullptr && bellows->effective && bellows->effective->underneath == "bigmod" && bellows->effective->own == 1 &&
              bellows->profile->custom() && (bellows->modules_on == std::vector<bool>{false, true}));
        CHECK(plan.lists.enabled_modules.empty() && plan.lists.disabled_modules.empty() &&
              plan.lists.allow_multiplayer == std::vector<std::string>{"lode.flows"});

        const PlayerFilesOutcome done = carry_out_player_files(plan, choices, anvil);
        const std::string head = ": your own choices. Anvil Manager and the overlay write this file.\nanvil-format = 2\n";
        CHECK(same(text_of(player("bellows")), "# bellows" + head + "interval_ms = 5\nfuture_knob = 3\n"));
        CHECK(same(text_of(player("lode")), "# lode" + head + "module-switch.flows = false\n"));
        CHECK(same(text_of(player("prior")), "# prior" + head));
        CHECK(same(text_of(player("plain")), "# plain" + head + "level = 7\n"));
        CHECK(same(text_of(player("off")), "# off" + head + "level = 3\n"));
        CHECK(text_of(player("broken")) == "level = \n" && !fs::exists(player("quiet")));
        CHECK(same(text_of(anvil / "anvil.toml"), "# my notes\nenabled = true\ndisabled_plugins = [\"off\"]\nenabled_modules = []\n"
                                                  "disabled_modules = []  # too fast\nallow_ironman = [\"other\"]\n"
                                                  "allow_multiplayer = [\"lode.flows\"]\n"));
        CHECK(!fs::exists(anvil / "data" / "anvil" / "retired-moved.toml"));
        // One backup folder holds every file as it was, byte for byte.
        std::vector<fs::path> backups;
        for (const auto& e : fs::directory_iterator(anvil / "data" / "anvil" / "backup")) backups.push_back(e.path());
        CHECK(backups.size() == 1);
        if (backups.size() == 1) {
            CHECK(text_of(backups[0] / "bellows" / "settings.toml") == bellows_before && text_of(backups[0] / "anvil.toml") == toml_before);
            CHECK(text_of(backups[0] / "lode" / "settings.toml") == "flows_mode = \"off\"\nflows_mp = true\n" &&
                  text_of(backups[0] / "plain" / "settings.toml") == "level = 7\n" &&
                  text_of(backups[0] / "retired-moved.toml") == record_before && !fs::exists(backups[0] / "broken"));
        }
        // anvil.log says what was done, in each plugin's name.
        const auto said = [&](const std::string& id, const std::string& part) {
            return std::any_of(done.notes.begin(), done.notes.end(), [&](const PlayerFilesOutcome::Note& n) {
                return n.plugin == id && n.message.find(part) != std::string::npos;
            });
        };
        CHECK(said("bellows", "settings.toml is now format 2: Custom was 1 own choice on Automatic 'bigmod'; 2 entries left anvil.toml; "
                              "backup in data/anvil/backup/20"));
        CHECK(said("lode", "retired setting flows_mp = true: lode.flows is allowed in multiplayer (anvil.toml)"));
        CHECK(said("lode", "settings.toml is now format 2: 1 own choice; 1 entry left anvil.toml") &&
              said("plain", "settings.toml is now format 2: 1 own choice; backup in data/anvil/backup/20") &&
              said("prior", "settings.toml is now format 2: 0 own choices"));
        CHECK(said("anvil", "data/anvil/retired-moved.toml is removed"));
        CHECK(std::none_of(done.notes.begin(), done.notes.end(), [](const PlayerFilesOutcome::Note& n) { return n.level != ANVIL_LOG_INFO; }));
        if (done.notes.size() != 7) {
            for (const PlayerFilesOutcome::Note& n : done.notes) std::printf("  note %s: %s\n", n.plugin.c_str(), n.message.c_str());
        }
        CHECK(done.states.size() == 5 && done.states.contains("bellows") && !done.states.at("bellows").needs_write());

        // The next start reads the same choices and has nothing to write: no file changes, no second backup.
        const std::string bellows_after = text_of(player("bellows"));
        const std::string toml_after = text_of(anvil / "anvil.toml");
        const PluginInventory again = take_inventory(anvil, user, GameImage{});
        const PlayerChoices choices_again = read_player_choices(again);
        const StartPlan second = plan_start(again, choices_again, {});
        CHECK(second.writes.empty() && second.writes.forget_moved.empty());
        const PlannedPlugin* bellows_again = second.find("bellows");
        CHECK(bellows_again != nullptr && bellows_again->effective && bellows_again->effective->values == bellows->effective->values &&
              bellows_again->modules_on == bellows->modules_on && bellows_again->effective->own == 1);
        const PlannedPlugin* lode_again = second.find("lode");
        CHECK(lode_again != nullptr && lode_again->modules_on == std::vector<bool>{false});
        const PlayerFilesOutcome nothing = carry_out_player_files(second, choices_again, anvil);
        CHECK(nothing.notes.empty() && nothing.states.empty());
        CHECK(text_of(player("bellows")) == bellows_after && text_of(anvil / "anvil.toml") == toml_after);
        size_t folders = 0;
        for (const auto& e : fs::directory_iterator(anvil / "data" / "anvil" / "backup")) folders += e.is_directory() ? 1 : 0;
        CHECK(folders == 1);
        // Without the mod, Automatic follows the mod set under the same one choice of the player's.
        enable_mods(user, {});
        const PluginInventory bare = take_inventory(anvil, user, GameImage{});
        const StartPlan third = plan_start(bare, read_player_choices(bare), {});
        const PlannedPlugin* bellows_bare = third.find("bellows");
        CHECK(bellows_bare != nullptr && bellows_bare->effective && bellows_bare->effective->underneath == "default" &&
              bellows_bare->effective->own == 1 && (bellows_bare->modules_on == std::vector<bool>{true, false}) && third.writes.empty());
        fs::remove_all(dir);
    });

    run("plugin inventory: a selector the plugin did not have at the last start leaves the player's choices in effect (#773)", [] {
        const fs::path dir = fresh("anvil-inventory-new-selector");
        const fs::path anvil = dir / "anvil";
        const fs::path user = dir / "user";
        const fs::path folder = anvil / "plugins" / "bellows";
        // The version of the plugin that adds a settings profile, over the player's files of the version before:
        // one value, and the module 'fast' switched off.
        write(folder / "plugin.toml", plugin_toml("bellows", "settings = \"settings.toml\"\n"
                                                             "\n[[modules]]\nid = \"fast\"\nname = \"Fast\"\naffects_gameplay = false\n"));
        write(folder / "bellows.dll", "MZ");
        write(folder / "settings.toml",
              "[setting.profile]\ntype = \"profile\"\nlabel = \"Settings profile\"\n\n[profile.default]\nlabel = \"Default\"\n\n"
              "[setting.budget_mb]\ntype = \"int\"\ndefault = 1024\nmin = 64\nmax = 8192\nlabel = \"Budget\"\n");
        const fs::path player = anvil / "data" / "bellows" / "settings.toml";
        const fs::path record = anvil / "data" / "anvil" / "last-start.toml";
        const std::string toml_before = "enabled = true\ndisabled_modules = [\"bellows.fast\"]\n";
        write(player, "budget_mb = 4096\n");
        write(anvil / "anvil.toml", toml_before);
        fs::create_directories(user / "mod");
        enable_mods(user, {});
        const auto text_of = [](const fs::path& file) {
            std::ifstream in(file, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        };
        const auto last_start = [](const std::string& anvil_version, const std::string& id, const std::string& more) {
            return "format = 1\nanvil = \"" + anvil_version + "\"\n[profiles]\n\"" + id + "\" = { selected = \"auto\", resolved = \"default\"" +
                   more + " }\n";
        };
        // What the next start gives: 'fast' on or off, the budget, and whether the player's values wait for Custom.
        const auto start_gives = [&](bool fast_on, int64_t budget, bool waits) {
            const PluginInventory inventory = take_inventory(anvil, user, GameImage{});
            const PlayerChoices choices = read_player_choices(inventory);
            const StartPlan plan = plan_start(inventory, choices, {});
            const PlannedPlugin* p = plan.find("bellows");
            if (p == nullptr || !p->effective || !p->profile) return false;
            return p->modules_on == std::vector<bool>{fast_on} && p->effective->values.back().integer == budget &&
                   p->effective->has_set_aside == waits && p->profile->custom() == !waits &&
                   choices.earlier_selectors.contains("bellows") == waits;
        };
        // No record of a last start: as far as Anvil knows the plugin had no selector.
        CHECK(start_gives(false, 4096, false));
        // 1.28's record without the plugin in [profiles]: it had no selector at that start.
        write(record, last_start("1.28.0", "other", ""));
        CHECK(start_gives(false, 4096, false));
        // With the plugin there, 1.28 held the value and the entry for Custom (ADR 0023, point 12).
        write(record, last_start("1.28.0", "bellows", ""));
        CHECK(start_gives(true, 1024, true));
        // A record of 1.29 comes from a start that read the file as it is (a benchmark start writes no file,
        // a write can fail): the next start does not take the values away.
        write(record, last_start("1.29.0", "bellows", ", base = \"auto\""));
        CHECK(start_gives(false, 4096, false));

        // The first start writes the file in format 2 and leaves the entry of anvil.toml, a pin, where it is.
        write(record, last_start("1.28.0", "other", ""));
        const PluginInventory inventory = take_inventory(anvil, user, GameImage{});
        const PlayerChoices choices = read_player_choices(inventory);
        const StartPlan plan = plan_start(inventory, choices, {});
        const PlayerFilesOutcome done = carry_out_player_files(plan, choices, anvil);
        CHECK(text_of(player) == "# bellows: your own choices. Anvil Manager and the overlay write this file.\nanvil-format = 2\n"
                                 "budget_mb = 4096\n");
        CHECK(text_of(anvil / "anvil.toml") == toml_before);
        CHECK(done.notes.size() == 1 && done.notes[0].plugin == "bellows" &&
              done.notes[0].message.find("settings.toml is now format 2: 2 own choices on Automatic 'default', in effect as before "
                                         "(the plugin had no settings profile at the last start); backup in data/anvil/backup/20") !=
                  std::string::npos);
        // From then on the file says it, whatever the record has.
        write(record, last_start("1.28.0", "bellows", ""));
        const PluginInventory again = take_inventory(anvil, user, GameImage{});
        const StartPlan second = plan_start(again, read_player_choices(again), {});
        const PlannedPlugin* bellows = second.find("bellows");
        CHECK(second.writes.empty() && bellows != nullptr && bellows->effective && bellows->effective->own == 2 &&
              bellows->modules_on == std::vector<bool>{false} && bellows->effective->values.back().integer == 4096);
        fs::remove_all(dir);
    });

    run("plugin inventory: entry, symbols and settings names outside the ANSI code page are read as UTF-8", [] {
        // Japanese names fit no Western or Central European code page: read through it,
        // the entry was not found and generic_string() threw out of the whole start-up.
        const std::string entry = "\xE3\x83\x97\xE3\x83\xA9\xE3\x82\xB0.dll";      // プラグ.dll
        const std::string settings = "\xE8\xA8\xAD\xE5\xAE\x9A.toml";               // 設定.toml
        const std::string symbols = "\xE8\xA8\x98\xE5\x8F\xB7.toml";                // 記号.toml
        const fs::path dir = fresh("anvil-inventory-utf8-names");
        const fs::path anvil = dir / "anvil";
        const fs::path ja = anvil / "plugins" / "ja";
        const auto u8 = [](const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); };
        write(ja / "plugin.toml", "id = \"ja\"\nname = \"ja\"\nversion = \"1.0.0\"\napi = 2\nentry = \"" + entry +
                                      "\"\nphase = \"main\"\naffects_gameplay = false\nsettings = \"" + settings +
                                      "\"\nsymbols = \"" + symbols + "\"\n");
        write(ja / u8(entry), "MZ");
        write(ja / u8(settings), "[setting.speed]\ntype = \"int\"\ndefault = 3\nlabel = \"Speed\"\n");
        write(ja / u8(symbols), "builds = [\"eu4-1.37.5-steam-win64\"]\n");

        const PluginInventory inventory = take_inventory(anvil, dir / "user", GameImage{});
        CHECK(inventory.local.size() == 1);
        if (inventory.local.size() == 1) {
            const PluginCheck& check = inventory.local[0].check;
            CHECK(check.manifest.manifest.has_value());
            CHECK(check.entry_missing.empty());
            CHECK(check.unreadable.empty());
            CHECK(check.settings.has_value() && check.settings->settings.size() == 1);
            CHECK(check.symbols.has_value());
        }
        fs::remove_all(dir);
    });

    run("plugin inventory: a file name that is not valid Unicode refuses its plugin, not the start", [] {
        // NTFS allows a lone surrogate in a name; generic_u8string() throws on it, and
        // nothing above the inventory caught it: no plugin loaded at all.
        const std::wstring bad = L"a\xD800.txt";
        const fs::path dir = fresh("anvil-inventory-lone-surrogate");
        const fs::path anvil = dir / "anvil";
        const fs::path user = dir / "user";
        const fs::path ok = anvil / "plugins" / "ok";
        write(ok / "plugin.toml", plugin_toml("ok"));
        write(ok / "ok.dll", "MZ");
        write(ok / "translations" / bad, "x");  // read by the translation check
        const fs::path y = mod_plugin(user, "One", "y", "1.0.0");
        write(y / bad, "x");  // hashed with the mod's plugin
        enable_mods(user, {"One"});
        CHECK(fs::exists(y / bad));

        bool threw = false;
        PluginInventory inventory;
        try {
            inventory = take_inventory(anvil, user, GameImage{});
        } catch (const std::exception& e) {
            std::printf("  threw: %s\n", e.what());
            threw = true;
        }
        CHECK(!threw);
        CHECK(inventory.local.size() == 1);
        if (inventory.local.size() == 1) CHECK(inventory.local[0].check.manifest.manifest.has_value());
        CHECK(inventory.mods.size() == 1);
        if (inventory.mods.size() == 1) {
            const ModPlugin& m = inventory.mods[0].found;
            CHECK(m.hash.empty());
            CHECK(m.problem.find("not valid Unicode") != std::string::npos);
        }
        const FolderHash hash = hash_plugin_folder(y);
        CHECK(hash.sha256.empty() && hash.error.find("not valid Unicode") != std::string::npos);
        fs::remove_all(dir);
    });

    run("held folder: its hashed files cannot change, reads give the hashed bytes, a later file is missing (T3, #545)", [] {
        const fs::path dir = fresh("anvil-held-folder");
        const fs::path x = dir / "x";
        write(x / "plugin.toml", plugin_toml("x", "", "1.0.0"));
        write(x / "x.dll", "MZ");
        write(x / "Sub" / "Data.TOML", "a = 1\n");
        auto held_owner = std::make_unique<HeldFolder>(x);
        const HeldFolder& held = *held_owner;
        CHECK(held.ok() && held.hash().sha256 == hash_plugin_folder(x).sha256 && held.hash().files.size() == 3);
        // A Workshop update (or anything else) cannot write, replace, rename or delete them meanwhile.
        const HANDLE w = CreateFileW((x / "plugin.toml").c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE |
                                     FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(w == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION);
        if (w != INVALID_HANDLE_VALUE) CloseHandle(w);
        CHECK(!DeleteFileW((x / "x.dll").c_str()));
        CHECK(!MoveFileExW((x / "plugin.toml").c_str(), (dir / "moved.toml").c_str(), 0));
        CHECK(!MoveFileExW(x.c_str(), (dir / "x-moved").c_str(), 0));
        std::string text;
        CHECK(held.read("plugin.toml", 1 << 20, text) == HeldFolder::Read::ok && text == plugin_toml("x", "", "1.0.0"));
        CHECK(held.read("sub/data.toml", 1 << 20, text) == HeldFolder::Read::ok && text == "a = 1\n");  // as the hash names it
        CHECK(held.read("SUB\\DATA.toml", 1 << 20, text) == HeldFolder::Read::ok && text == "a = 1\n");
        CHECK(held.read("plugin.toml", 4, text) == HeldFolder::Read::too_large);
        CHECK(held.read("../x/plugin.toml", 1 << 20, text) == HeldFolder::Read::missing);
        // A file that came after the hash is not one an approval of it names.
        write(x / "settings.toml", "[setting.speed]\ntype = \"int\"\ndefault = 3\nlabel = \"Speed\"\n");
        CHECK(fs::exists(x / "settings.toml") && !held.contains("settings.toml"));
        CHECK(held.read("settings.toml", 1 << 20, text) == HeldFolder::Read::missing);
        held_owner.reset();  // let the files go
        fs::remove_all(dir);
    });

    run("plugin inventory: a mod's anvil/map_modes is anvil-map's files, not a plugin; other bad folder names still are (#577)", [] {
        const fs::path dir = fresh("anvil-inventory-data-folder");
        const fs::path user = dir / "user";
        const fs::path x = mod_plugin(user, "One", "x", "1.0.0");
        write(x.parent_path() / "map_modes" / "modes.txt", "m = { label = M }\n");
        write(x.parent_path() / "Bad_Name" / "plugin.toml", "");
        enable_mods(user, {"One"});
        const ModDiscovery found = find_mod_plugins(user);
        CHECK(found.plugins.size() == 2);
        if (found.plugins.size() == 2) {
            CHECK(found.plugins[0].id == "Bad_Name" && !found.plugins[0].problem.empty());
            CHECK(found.plugins[1].id == "x" && found.plugins[1].problem.empty());
        }
        CHECK(is_mod_data_folder("map_modes") && !is_mod_data_folder("map-modes") && !is_mod_data_folder("Map_Modes"));
    });

    run("plugin inventory: a mod's plugin is checked from the bytes its hash covered, not the folder later (T3, #545)", [] {
        const fs::path dir = fresh("anvil-inventory-hashed-bytes");
        const fs::path user = dir / "user";
        const fs::path x = mod_plugin(user, "One", "x", "1.0.0");
        write(x / "plugin.toml", plugin_toml("x", "settings = \"settings.toml\"\nsymbols = \"Symbols.toml\"\n", "1.0.0"));
        write(x / "symbols.toml", "builds = [\"eu4-1.37.5-steam-win64\"]\n");
        enable_mods(user, {"One"});
        // settings.toml, which plugin.toml names, comes only after the hash: an update
        // in the middle of the start. Read from the folder it would count; from the hash it cannot.
        size_t held_calls = 0;
        const ModDiscovery found = find_mod_plugins(user, [&](const ModPlugin& p, const HeldFolder& held) {
            ++held_calls;
            CHECK(held.ok() && held.hash().sha256 == p.hash);
            const HANDLE w = CreateFileW((x / "plugin.toml").c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                         OPEN_EXISTING, 0, nullptr);
            CHECK(w == INVALID_HANDLE_VALUE);
            if (w != INVALID_HANDLE_VALUE) CloseHandle(w);
            write(x / "settings.toml", "[setting.speed]\ntype = \"int\"\ndefault = 3\nlabel = \"Speed\"\n");
            const PluginCheck from_hash = check_plugin_folder(held, GameImage{});
            CHECK(!from_hash.manifest.manifest &&
                  from_hash.manifest.error.find("settings file 'settings.toml' not found") != std::string::npos);
            const PluginCheck from_disk = check_plugin_folder(x, GameImage{});
            CHECK(from_disk.manifest.manifest && from_disk.settings && from_disk.symbols);  // what the old check read
        });
        CHECK(held_calls == 1 && found.plugins.size() == 1);
        // Its plugin.toml was the hashed one, read before the late file: no manifest.
        CHECK(found.plugins.size() == 1 && !found.plugins[0].manifest && !found.plugins[0].problem.empty());
        // The plugin hashed again with settings.toml: plugin.toml, symbols (named in
        // another case) and settings, and the entry, all from the held bytes.
        auto again_owner = std::make_unique<HeldFolder>(x);
        const HeldFolder& again = *again_owner;
        const PluginCheck check = check_plugin_folder(again, GameImage{});
        CHECK(check.manifest.manifest && check.entry_missing.empty() && check.unreadable.empty());
        CHECK(check.settings && check.settings->settings.size() == 1 && check.symbols);
        // The inventory uses this check for the mod's plugin.
        const PluginInventory inventory = take_inventory(dir / "anvil", user, GameImage{});
        CHECK(inventory.mods.size() == 1 && inventory.mods[0].check.settings && inventory.mods[0].check.symbols &&
              inventory.mods[0].found.hash == again.hash().sha256);
        again_owner.reset();  // let the files go
        fs::remove_all(dir);
    });

    run("plugin inventory: an entry DLL that is not among the hashed files is missing (T3, #545)", [] {
        const fs::path dir = fresh("anvil-inventory-hashed-entry");
        const fs::path x = dir / "x";
        write(x / "plugin.toml", plugin_toml("x", "", "1.0.0"));
        auto held_owner = std::make_unique<HeldFolder>(x);
        const HeldFolder& held = *held_owner;
        write(x / "x.dll", "MZ");
        const PluginCheck check = check_plugin_folder(held, GameImage{});
        CHECK(check.manifest.manifest && check.entry_missing.code == "entry_missing" && !check.loadable());
        CHECK(check_plugin_folder(x, GameImage{}).entry_missing.empty());
        held_owner.reset();  // let the files go
        fs::remove_all(dir);
    });
}
