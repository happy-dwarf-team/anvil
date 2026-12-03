#pragma once

#include "manifest.hpp"
#include "player_state.hpp"
#include "profiles.hpp"
#include "settings.hpp"

#include "i18n/message.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace anvil {

struct ResolveInput {
    std::vector<Manifest> manifests;  // in discovery order
    unsigned host_api = 0;
    std::optional<Version> host_version;  // Anvil version, checked against each plugin's "anvil" range
    std::vector<std::string> disabled;  // ids disabled in anvil.toml
    // A benchmark start without the compared plugin (ANVIL_BENCHMARK=
    // without:<id>): that id is disabled at the same point, without anvil.toml.
    std::string benchmark_without;
    // By manifest: why the plugin's check against the game failed (its
    // symbols.toml or settings.toml; PluginCheck::skip), empty when it passed
    // or for a manifest beyond the end. Counted after the API and Anvil
    // version checks.
    std::vector<i18n::Message> check_failures;
};

// Why a plugin is skipped, in words the start-up benchmark's record may carry
// (docs/spec/benchmark-v1.md §6); the reason text never leaves the computer.
enum class SkipKind { other, safe_mode, conflict, dependency, verification, approval };

const char* skip_kind_name(SkipKind kind);  // "other", "safe_mode", ...

struct Skipped {
    std::string id;     // may be a folder name when the manifest is broken
    std::string reason;  // the English words of `why`
    std::filesystem::path folder;  // the plugin folder
    bool disabled = false;         // disabled by the player in anvil.toml, or by the benchmark arm; not a fault
    bool benchmark_arm = false;    // disabled by the arm of a benchmark start (ResolveInput::benchmark_without)
    std::string mod;               // the mod's name for a plugin from a mod (design §14)
    bool awaiting_approval = false;  // a plugin from a mod that waits for the player's approval
    SkipKind kind = SkipKind::other;   // not used while `disabled`
    i18n::Message why;                 // the reason by code, for the player's language (#158)
    // A local plugin whose plugin.toml parses (ADR 0013): its manifest, with
    // the implied dependency, and its settings.toml when that parses and fits
    // plugin.toml, so anvil.control shows its modules and settings while it
    // is off. The runtime fills them after resolve; data_dir is
    // anvil/data/<id>, whose settings.toml holds the player's values.
    std::optional<Manifest> manifest;
    std::optional<SettingsFile> settings;
    std::optional<ProfileResolution> profile;  // ADR 0015: the start plan's
    // ADR 0023: the player's choices as the files hold them after the start's
    // writes, and what they give at this start; nullopt: read from the files.
    std::optional<PlayerState> choices;
    std::optional<EffectiveChoices> effective;
    std::filesystem::path data_dir;
};

// A skipped plugin whose `reason` holds the English words of `why`.
Skipped skipped_for(std::string id, i18n::Message why, std::filesystem::path folder, SkipKind kind = SkipKind::other,
                    bool disabled = false);

struct ResolveResult {
    std::vector<Manifest> order;  // load order: all early plugins first, then main
    std::vector<Skipped> skipped;
};

// Validates plugins against the host (and, through `check_failures`, the game), skips
// plugins that declare a `conflicts` entry matching another loaded plugin,
// resolves required and optional dependencies (SemVer ranges) and load_after,
// and orders them topologically (ties broken by id). A plugin with
// affects_gameplay = true depends on anvil-game (any version) without
// declaring it (design §13): the resolver adds that dependency, `implied`. Plugins that cannot be
// loaded are listed in `skipped` with a human-readable reason; anything
// depending on them is skipped too. Conflict edge cases: docs/design.md §10.
ResolveResult resolve(const ResolveInput& input);

// The dependency on anvil-game the resolver adds to a plugin that affects
// gameplay, itself or in a module, without declaring it (`implied`).
void add_implied_dependencies(Manifest& manifest);

}  // namespace anvil
