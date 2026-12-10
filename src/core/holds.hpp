#pragma once

#include "core/trust.hpp"
#include "core/trusted_list.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Writing holds (ADR 0016 A2 and A5): what a copy of the team's list that may
// hold (trusted::Copies::holding) makes of trust.toml's [[held]] tables. The
// Manager writes them at its start and after a fetch, while the game of the
// folder does not run; the loader only reads them (start_plan.cpp) and never
// the list.
namespace anvil {

// A plugin folder a writer of holds knows of.
struct HoldablePlugin {
    std::string id;
    std::string version;  // for the log line; "" when unknown
    std::string hash;     // the folder hash; "" when it cannot be hashed
    std::string mod_name; // "" for a plugin of anvil/plugins
};

// What a copy that may hold says of a folder hash: its mark in force, and
// whether the team took a mark back.
struct HoldMarks {
    std::function<std::optional<trusted::HarmfulMark>(std::string_view hash)> harmful;
    std::function<std::optional<trusted::Cleared>(std::string_view hash)> cleared;
};
HoldMarks marks_of(const trusted::List& list);

// The marks of a copy as trusted::hash_marks lists them: what the overlay
// hands the core (anvil.control update_holds), which holds no copy of the list.
HoldMarks marks_of(std::vector<trusted::HashMark> marks);

struct HoldChange {
    Hold hold;
    std::string version;   // the plugin's, for the log line
    std::string mod_name;  // "" for a plugin of anvil/plugins
    std::optional<trusted::HarmfulMark> mark;  // an added hold: the mark that holds it
    std::optional<trusted::Cleared> cleared;   // a lifted hold: the team took back its mark (A5)
};

struct HoldsPlan {
    std::vector<Hold> holds;         // what [[held]] holds after the write
    std::vector<HoldChange> added;   // a mark holds an approved hash or a local plugin
    std::vector<HoldChange> lifted;  // the team cleared the mark, overruled holds included (A5)
    std::vector<Hold> dropped;       // no approval and no local plugin has the hash any more
    bool changed() const { return !added.empty() || !lifted.empty() || !dropped.empty(); }
};

// The holds after a copy that may hold had its say (A2, A5):
//  - `holding` (the hashes trust.toml approves for an enabled mod, and the
//    local plugins of anvil/plugins) gets a hold for each hash the copy marks
//    harmful that no hold names yet, `since` = `now`; not a folder whose name
//    stands for an id and is none (its plugin.toml does not parse, so it never
//    loads), which trust.toml cannot name;
//  - a hold the copy clears goes, overruled or not;
//  - a hold whose hash neither `kept` (every hash trust.toml approves, for any
//    mod) nor `holding` has goes, unless a plugin of `holding` with its id
//    could not be hashed;
//  - every other hold stays as it is: another copy set it, or the player
//    overruled it.
HoldsPlan plan_holds(const std::vector<Hold>& holds, const std::vector<HoldablePlugin>& holding,
                     const std::vector<std::string>& kept, const HoldMarks& marks, std::string_view now);

// plan_holds against trust.toml as it is on disk (`kept`: its approvals), and
// the write when the plan changed anything. False with `error` when the file
// does not parse (it is never overwritten then) or cannot be written; `plan`
// says what changed either way.
bool update_holds(const std::filesystem::path& trust_file, const std::vector<HoldablePlugin>& holding,
                  const HoldMarks& marks, HoldsPlan& plan, std::string& error);

// Load it anyway (A4): sets `overruled` = now on the hold of `hash`, adding the
// hold first when there is none (an approval by hand of a harmful hash writes
// both), or with `overrule` false removes it (Stop loading it). True also
// when nothing changed.
struct Overrule {
    std::string id;
    std::string hash;
    std::string why;  // "blocked" or "withdrawn", for a hold that is added
    bool overrule = true;
};
bool set_overruled(const std::filesystem::path& trust_file, const Overrule& overrule, std::string& error);

// The anvil.log lines of a plan (English), e.g. "team's list: free-ducats 1.0.2
// from mod 'Free Ducats' is held from the next start: blocked on 2026-12-05 (it
// sends the save to a server)".
std::string hold_added_line(const HoldChange& change);
std::string hold_lifted_line(const HoldChange& change);
std::string hold_dropped_line(const Hold& hold);

}  // namespace anvil
