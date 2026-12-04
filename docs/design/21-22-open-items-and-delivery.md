# Anvil design: open items and delivery

Part of the [Anvil design](../design.md), whose index lists every file and section. Words in **bold** at first use are defined in [GLOSSARY.md](../../GLOSSARY.md).

## 21. Open items and fog

The fog of the map ([#12](https://github.com/happy-dwarf-team/anvil/issues/12)) was reviewed on 2026-10-26. Each item ended as a decision, an issue, or not planned.

**Decided**
- The ABI stability policy for API 2: [ADR 0001](../adr/0001-plugin-api-2-compatibility.md), summarized in §9 and in `CONTRIBUTING.md`.
- How a service grows, 2026-12-03: functions by `size`, values as capabilities through `supports`, versions for documented behaviour only ([ADR 0024](../adr/0024-how-a-service-grows.md)).
- Modules for one mod, 2026-12-03: a module names the mods it is for, and the start plan has it on only with one of them enabled ([ADR 0025](../adr/0025-modules-for-mods.md), §11).
- The safe Rust crate ([#159](https://github.com/happy-dwarf-team/anvil/issues/159)), 2026-11-09: built now as `anvil-sdk` (§9), without waiting for an outside Rust author. Its 1.0 and a Rust variant of `anvil-plugin-template` wait for the first real Rust plugin.
- Code signing ([#157](https://github.com/happy-dwarf-team/anvil/issues/157)), 2026-11-02: not planned. Releases keep SHA-256 sums and the build attestation (§19), and the README says how to check them and how to report an antivirus false positive.

**Issues**
- Localization of player messages in the overlay and the Manager: [#158](https://github.com/happy-dwarf-team/anvil/issues/158). Decided on 2026-11-02: the language follows EU4's own language setting; English, French, German and Spanish come first; Chinese, Japanese and Korean come with the Unicode Patch port ([#104](https://github.com/happy-dwarf-team/anvil/issues/104)), which brings the fonts they need. English, French, German and Spanish are in (§15), and since 1.9 Simplified and Traditional Chinese, Japanese and Korean with Mei (§15); every catalog but English waits for a native speaker's check, and who checks them is still open.
- Other storefront builds ([#36](https://github.com/happy-dwarf-team/anvil/issues/36)): GOG 1.37.5.2 and 1.37.5.0 are known and `anvil-game` declares them ([#160](https://github.com/happy-dwarf-team/anvil/issues/160), [#187](https://github.com/happy-dwarf-team/anvil/issues/187), §5.2, §6); each plugin declares them in its own release.
- Call counts of text hooks (a lighter context): a step of the Unicode Patch port, [#104](https://github.com/happy-dwarf-team/anvil/issues/104#issuecomment-6407336807).

**Not planned**
- Hot reload: nothing is unloaded in API 2 ([ADR 0001](../adr/0001-plugin-api-2-compatibility.md)), so a publisher of services never disappears under its consumers; a restart and `anvil check` without the game are the authoring loop.
- A shared address library: the builds Anvil supports no longer change, and every plugin verifies its own bytes, so plugins share knowledge of the game through the services of library plugins (`anvil-game` today) instead of shared addresses. With the GOG build, each plugin's `symbols.toml` lists its own per-build addresses (§5.2); the question comes back if several plugins need the same tables ([#160](https://github.com/happy-dwarf-team/anvil/issues/160)).
- A vcpkg port: the SDK is headers and a host tool that `FetchContent` with a hash already delivers, and a port would build `anvil.exe` from source instead of the attested release binary (research on `research/vcpkg-port`, now in the team's private archive). It comes back as an issue when an author asks.
- OpenGL in the overlay: Direct3D 9 is EU4's default renderer on Windows, and everything the overlay shows is also in the Manager.
- Setting profiles per save: `restart = false` settings change in the overlay while the game runs, and profiles by mod set ([ADR 0015](../adr/0015-settings-profiles-by-mod-set.md), §11) cover the case players asked about.
- Automatic exchange of the gameplay plugin-set hash between multiplayer peers: gameplay plugins are suspended in multiplayer unless the player opts in, the hash compared by hand covers that, and a channel in the game's netcode risks desyncs.
- The Microsoft Store and Epic builds: the Store's `eu4.exe` is encrypted on disk, so its bytes cannot be verified, and nothing is known about Epic's.
- The Paradox forum's Workshop rules (E3): read, and recorded in §14 with the conflict between their rule 4 and open-source license notices.

## 22. Delivery

Decided in [Rewrite or evolve, and the pull request sequence to Anvil 2](https://github.com/happy-dwarf-team/anvil/issues/28).

### 22.1 Evolve, not rewrite

- **Kept:** the proxy and entry-point hook, log, semver, resolver, services and events, build identity, CI and release-please.
- **Rewritten:** the change layer (`PatchRegistry` → a change registry with chains) and the public header.
- **Replaced:** `[[expect]]`, by `symbols.toml` verification.

### 22.2 Versions, repositories, releases

- **Versions:** the first release with plugin API 2 is **Anvil 1.0.0**. The Anvil version and the plugin API version are separate numbers.
- **Repositories:** `plugins/anvil-game`, `plugins/anvil-overlay` and `tools/manager` live in this repository (one CI, one release archive). `anvil-plugin-template`, Bellows and Tongs have their own repositories.
- **Releases:**
  - **1.0:** core with API 2, `anvil.exe`, SDK, template, `anvil-game`, settings, crash capture with safe mode, `anvil-sys`, and the migrated Bellows and Tongs.
  - **1.1:** `anvil-overlay` with the settings panel.
  - **1.2:** the Manager.
  - **1.3:** Workshop discovery and trust.
- **API 1:** no compatibility layer. Anvil 1.0 skips `api = 1` plugins with "plugin API 1: update the plugin". Bellows and Tongs migrate before 1.0 and release with it.

### 22.3 Pull-request sequence

One PR per line, Conventional Commits, squash-merged. Implementation issues and milestones track them.

**1.0**
- **A. Foundations**
  1. Split the core into a library shared by the loader and a CLI target.
  2. Manifest v2.
  3. `symbols.toml` parsing and verification.
  4. `anvil.exe gen` and `check` (`symbols.lock`, `--format json|github`).
- **B. Changes** (after A)
  5. Change registry with chains, staging and handles: function hook, call redirect, byte patch, import replacement, `*_at`.
  6. Mid hooks and block replacement.
  7. Pointer swap.
  8. Suspend and resume of a plugin's changes.
  9. The API 2 header, the C++ wrapper, and hello examples in C and C++.
  10. Microbenchmarks with a CI regression gate.
- **C. Around the plugins** (after B; independent of each other)
  11. Settings.
  12. Crash capture and attribution with safe mode.
  13. `conflicts` in the resolver.
  14. `anvil check --game`.
  15. Call counters.
  16. SDK archive and CMake package.
- **D**
  17. `plugins/anvil-game` with the gameplay policy.
  18. `anvil-sys` with `anvil gen --lang rust`.
- **E. Elsewhere:** the `anvil-plugin-template` repository; the Bellows migration; the Tongs migration.
- **F:** lab measurements against §17, then the release-please PR.

**1.1:** `plugins/anvil-overlay`. **1.2:** `tools/manager`. **1.3:** Workshop discovery, `trust.toml`, approved copies, and the approval UI in the overlay and the Manager.
