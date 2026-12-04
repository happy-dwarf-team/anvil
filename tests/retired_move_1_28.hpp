// What Anvil 1.28 did with a plugin's retired settings at a start (ADR 0013,
// point 4): the reference the migration tests of the player's file compare
// with (player_state_tests.cpp). The releases before 1.29 ran this in the
// core, where no start and no app has called it since ADR 0023; the body is
// the core's, unchanged, so it stays what those releases gave for a file.
//
// For every value of the player's file named as a [retired.<name>] of
// `schema`: a value in its `off` or `on` sets the switch of
// "<plugin>.<module>" by the rule of module_switch_edits, so the module is
// never in both lists; when values of one module disagree (one in an `off`,
// another in an `on`), off wins whatever their order in the file; one in its
// `ironman` or `multiplayer` adds the key to allow_ironman or
// allow_multiplayer. `lists` gets the edits as they applied at that start.
#pragma once

#include "core/anvil_toml_edit.hpp"
#include "core/discovery.hpp"
#include "core/manifest.hpp"
#include "core/retired_move.hpp"
#include "core/settings.hpp"

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace anvil {

struct RetiredMovePlan {
    std::vector<ListEdit> edits;       // into anvil.toml, in one write; empty: nothing to write there
    bool writes_player_file = false;   // the player's file loses the moved values
    std::string player_text;           // its text after the move; "" removes the file
    std::string removed;               // "name = value, ..." of the values it loses
    // What each half of the move did, or why the move waits (then nothing is written).
    std::vector<RetiredMoveNote> notes;
    // The values whose move anvil.toml has once the plan is written (each in
    // an `off`, `on`, `ironman` or `multiplayer` list): what the record of
    // moved retired settings kept for the plugin when its file could not be
    // written.
    std::vector<MovedRetired> moved;
    // The record has values of the plugin that its file no longer holds
    // (the file is gone, or holds no retired value): they leave the record.
    bool forget_recorded = false;
    bool writes() const { return !edits.empty() || writes_player_file; }
};

namespace retired_move_1_28 {

inline std::vector<std::string>* list_of(AnvilSettings& lists, const std::string& key) {
    if (key == "enabled_modules") return &lists.enabled_modules;
    if (key == "disabled_modules") return &lists.disabled_modules;
    if (key == "allow_ironman") return &lists.allow_ironman;
    if (key == "allow_multiplayer") return &lists.allow_multiplayer;
    return nullptr;
}

inline bool listed(const std::vector<std::string>& list, const std::string& id) {
    return std::find(list.begin(), list.end(), id) != list.end();
}

inline bool moves_something(const RetiredMove::Item& item) {
    return item.turns_off || item.turns_on || item.allows_ironman || item.allows_multiplayer;
}

}  // namespace retired_move_1_28

// `player_text` is the player's file (nullopt: there is none). With
// `write_files` false (a benchmark start) the edits apply to `lists` and the
// plan writes nothing; its notes say so. `recorded`: the plugin's entries of
// the record of moved retired settings; such a value was only removed from
// the player's file, and anvil.toml's switch stayed as it was.
inline RetiredMovePlan plan_retired_settings(const Manifest& manifest, const SettingsFile& schema,
                                             const std::optional<std::string>& player_text, AnvilSettings& lists,
                                             bool write_files = true, const std::vector<MovedRetired>& recorded = {}) {
    using namespace retired_move_1_28;
    RetiredMovePlan plan;
    if (schema.retired.empty()) return plan;
    if (!player_text) {  // no player's file: nothing to move
        plan.forget_recorded = write_files && !recorded.empty();
        return plan;
    }
    std::string_view text = *player_text;
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);  // saved by Notepad
    std::string error;
    const std::optional<RetiredMove> move = plan_retired_move(schema, text, error);
    if (!move) {
        plan.notes.push_back({ANVIL_LOG_WARNING, "retired settings not moved from settings.toml: " + error});
        return plan;
    }
    if (move->items.empty()) {
        plan.forget_recorded = write_files && !recorded.empty();
        return plan;
    }
    // Moved before, while its file could not be written: anvil.toml has the move, and
    // the player may have switched the module since. Only its removal is left.
    const auto moved_before = [&](const RetiredMove::Item& item) {
        return moves_something(item) &&
               std::find(recorded.begin(), recorded.end(), MovedRetired{item.name, item.value}) != recorded.end();
    };
    // Two values of one module that disagree (one in an `off` list, another
    // in an `on` list): `off` wins, whatever their order in the file. Of the
    // values that move at this start: one moved before does not move again.
    std::set<std::string> turned_off;
    for (const RetiredMove::Item& item : move->items) {
        if (item.turns_off && !moved_before(item)) turned_off.insert(item.module);
    }
    // Every edit of every value, in file order, against this start's lists,
    // so a later value sees what an earlier one did.
    for (const RetiredMove::Item& item : move->items) {
        const std::string key = manifest.id + "." + item.module;
        const std::string what = "retired setting " + item.name + " = " + item.value + " (settings.toml line " +
                                 std::to_string(item.line) + ")";
        if (moved_before(item)) {
            plan.notes.push_back({ANVIL_LOG_INFO, what + " was moved into anvil.toml before, when settings.toml could "
                                                         "not be written: module " + key +
                                                         " stays as anvil.toml has it"});
            continue;
        }
        const auto declared = std::find_if(manifest.modules.begin(), manifest.modules.end(),
                                           [&](const Module& m) { return m.id == item.module; });
        const bool on_by_default = declared == manifest.modules.end() || declared->enabled_by_default;
        std::vector<std::pair<std::string, std::vector<ListEdit>>> meant;  // what, its edits
        if (item.turns_off) meant.push_back({"off", module_switch_edits(key, false, on_by_default)});
        if (item.turns_on && turned_off.contains(item.module)) {
            plan.notes.push_back({ANVIL_LOG_INFO, what + (write_files ? " meant" : " means") + " module " + key +
                                                      " on, but another retired setting of the module" +
                                                      (write_files ? " meant" : " means") + " off, which wins"});
        } else if (item.turns_on) {
            meant.push_back({"on", module_switch_edits(key, true, on_by_default)});
        }
        if (item.allows_ironman) meant.push_back({"allowed in ironman", {ListEdit{"allow_ironman", key, true}}});
        if (item.allows_multiplayer) meant.push_back({"allowed in multiplayer", {ListEdit{"allow_multiplayer", key, true}}});
        for (const auto& [state, list] : meant) {
            std::string changes;
            for (const ListEdit& e : list) {
                std::vector<std::string>* l = list_of(lists, e.key);
                if (l == nullptr || listed(*l, e.id) == e.listed) continue;
                if (e.listed) {
                    l->push_back(e.id);
                } else {
                    l->erase(std::remove(l->begin(), l->end(), e.id), l->end());
                }
                plan.edits.push_back(e);
                changes += (changes.empty() ? "" : " and ") + std::string(e.listed ? "added it to " : "took it out of ") + e.key;
            }
            if (!write_files) {
                plan.notes.push_back({ANVIL_LOG_INFO, changes.empty()
                                                          ? what + " means module " + key + " " + state + "; anvil.toml has it so already"
                                                          : what + " means module " + key + " " + state +
                                                                " at this benchmark start; anvil.toml is not written"});
                continue;
            }
            plan.notes.push_back({ANVIL_LOG_INFO,
                                  changes.empty() ? what + " meant module " + key + " " + state + "; anvil.toml has it so already"
                                                  : what + " meant module " + key + " " + state + ": " + changes +
                                                        " in anvil.toml, " + state + " from this start"});
        }
    }
    if (!write_files) {
        // A benchmark start: this start's lists only, nothing to write.
        plan.edits.clear();
        plan.notes.push_back({ANVIL_LOG_INFO, "a benchmark start writes neither anvil.toml nor settings.toml: the retired "
                                              "setting(s) stay for the next start"});
        return plan;
    }
    plan.writes_player_file = true;
    plan.player_text = move->text;
    for (const RetiredMove::Item& item : move->items) {
        plan.removed += (plan.removed.empty() ? "" : ", ") + item.name + " = " + item.value;
        if (moves_something(item)) plan.moved.push_back({item.name, item.value});
    }
    return plan;
}

}  // namespace anvil
