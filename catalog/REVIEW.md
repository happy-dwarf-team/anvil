# Review checklist for the trusted list

A plugin version enters the trusted list, `catalog/trusted.json` (players read "the team's list"), only after a
review against this checklist. The reviewer, an agent or a team member, ticks every item in the version's pull
request; the maintainer decides by merging it. The reasons for each rule are in
[ADR 0016](../docs/adr/0016-team-reviewed-plugin-list.md), cited below by point; the terms are in
[GLOSSARY.md](../GLOSSARY.md), "The team's list".

`catalog/update.py` writes the pull requests: `update.py <id>` a listed version, whose body carries "The bar" and
"The review" below as its checklist; `--withdraw` and `--block` the others ([CONTRIBUTING.md](../CONTRIBUTING.md),
"The trusted list"). A plugin's first application is the issue form
[Apply for the trusted list](https://github.com/happy-dwarf-team/anvil/issues/new?template=trusted-list.yml)
(`.github/ISSUE_TEMPLATE/trusted-list.yml`).

## What an entry promises

An entry says that **this exact version** (one folder hash) was checked for malice and for doing what it declares,
and that it was built from its source by GitHub Actions (ADR 0016 point 10).

- It is not a recommendation, and not a mark of quality or fair play. The rule that a plugin showing hidden
  information in multiplayer stays out is a rule of the catalog, not of this list.
- It is not a safety guarantee. A plugin runs with the game's access to the computer, and a review can miss what is
  hidden well.
- It covers the plugin's own folder, `<mod>/anvil/<id>/`, and never the rest of the mod: game script, interface,
  graphics and fonts, the descriptor and thumbnail, `anvil/map_modes/` files, or the mod's other plugins, each of
  which is an entry of its own (point 12).
- It trusts no author and no plugin: every version is reviewed and listed by its bytes.

## Who reviews and who decides

- [ ] The reviewer is not the plugin's author. An author never reviews their own entry (point 13).
- [ ] The review is recorded in the pull request: the ticked checklist and the review report (below).
- [ ] The maintainer reads the report and, in person, the parts named in
  [What the maintainer reads](#what-the-maintainer-reads), and merges. An agent prepares a pull request
  that changes `trusted.json` and never merges it (point 8).

No response time is promised. Until a version is listed, players approve it by hand.

## The bar

One bar for every entry, the team's plugins included; the only exception is [`baseline`](#baseline) (point 11).

### Build

- [ ] Every PE file (DLL, EXE) in `<id>/` is compiled in an attested GitHub Actions run on a GitHub-hosted runner,
  by the workflow the entry names as `workflow`.
- [ ] The repository holds no prebuilt binaries that end up in the plugin folder. Look for committed DLLs, EXEs,
  static libraries and object files, and for workflow steps that download a binary into the package.
- [ ] Every file in `<id>/` that is not a PE file (TOML, data, fonts, images) is reviewed as data: it is what it
  claims to be and holds no code the plugin runs.

Not accepted: another CI, a self-hosted runner, a local build, or a reproducible build checked by hand.

### Source and licence

- [ ] A public GitHub repository, and the release is made from a tag at the entry's `commit`.
- [ ] The release is immutable (GitHub's immutable releases were on when it was published), so the zip's URL can
  never serve other bytes ([#648](https://github.com/happy-dwarf-team/anvil/issues/648) decision 7). The list's CI checks it for
  every `reviewed` version.
- [ ] An OSI-approved licence, which lets the team and players read and build the code and the team keep a copy.
- [ ] The author keeps a channel for security reports (GitHub private vulnerability reporting or a `SECURITY.md`)
  and open issues.

### Code

- [ ] No obfuscation: no packed or encrypted code, no strings or logic hidden from a reader.
- [ ] No code downloaded and run, and no self-update.
- [ ] Network use only with the player's consent, and disclosed in the README. This is the rule Anvil keeps for
  itself (design §19). No hard-coded IP endpoints, and TLS is never weakened (no disabled certificate checks).
- [ ] No access to secrets or to data outside the game: tokens, browsers, the user's files, other programs.
- [ ] `affects_gameplay` and the plugin's modules are declared truthfully.
- [ ] `anvil check` passes for the supported game builds.

### Everything the plugin executes is in its folder

The code rule of [#649](https://github.com/happy-dwarf-team/anvil/issues/649) (ADR 0016 point 12).

- [ ] The plugin loads or runs no code from outside `<id>/`: no PE file from its mod, its data folder (`data_dir`)
  or anywhere else, whether through `LoadLibrary*`, `CreateProcess*`, `ShellExecute*` or a changed DLL search path
  (`*DllDirectory`).
- [ ] It reads no interpreted code (scripts, bytecode) from outside the folder.
- [ ] It never writes code to its data folder to load it later. This also closes the self-update rule.
- [ ] Allowed exceptions only: DLLs of the system, of the game and of Steam, and other plugins through `depends`.

### Data from outside the folder is declared and untrusted

The data rule of [#649](https://github.com/happy-dwarf-team/anvil/issues/649) (ADR 0016 point 12).

- [ ] Reads outside the folder are limited to the game's and the mods' files (directly or through the game's file
  system), the game's user folder and the plugin's own data folder.
- [ ] Each such read is declared in the field [Files outside the plugin folder](#files-outside-the-plugin-folder).
- [ ] The plugin treats what it reads there as untrusted input, and such a file can never widen what it does: it
  never names a DLL to load, an address or bytes to patch, a URL or a command. Patches and symbols come only from
  the folder's `symbols.toml`.

Reading outside the folder is allowed on purpose: plugins that read the game's logs and saves or prefetch its files
need it.

### Dependencies

- [ ] Every dependency is pinned: a submodule commit, `Cargo.lock`, a vcpkg baseline or the like.
- [ ] A changed pin (in a later version) is reviewed by its changelog and its known advisories, not by reading the
  library.
- [ ] A dependency on another plugin (`depends`) is noted in the review. It may be a plugin that is not listed: the
  list approves only this version, and the dependency still waits for the player's approval.

### The Workshop

- [ ] If the plugin is on the Workshop, its `anvil/<id>/` there is the release zip's `<id>/` unchanged, best
  uploaded by CI (for example with the `paradox-workshop-publish` action). For other authors this is asked of them
  and not checked; a reviewer subscribed to the item may compare its hash with `anvil check --game`. For team
  plugins the weekly check of the list compares it (point 3).

## The review

### First version: a full read

- [ ] The whole source of the plugin at `commit`.
- [ ] The build workflow that attests the release, and every workflow it calls.
- [ ] The list of dependencies and their pins.

### Later versions: a diff review

- [ ] The diff from the last listed version's `commit` to this version's, the workflows and dependency pins
  included. A team plugin's first `reviewed` version is diffed against its `baseline`.
- [ ] Changed pins as in [Dependencies](#dependencies).

### The review report

The report goes in the pull request, next to the ticked checklist, and lists
([#649](https://github.com/happy-dwarf-team/anvil/issues/649) decision 6):

- [ ] every code-loading import and call: `LoadLibrary*`, `CreateProcess*`, `ShellExecute*` and `*DllDirectory`,
  each with its file and line, or "none";
- [ ] every change of memory protection outside Anvil's patch registry, or "none";
- [ ] every path the plugin opens outside `plugin_dir`, with what it does with the file, or "none";
- [ ] network use: hosts, when it happens, and the consent and README text that cover it, or "none";
- [ ] new processes and threads the plugin starts;
- [ ] what changed in the build workflow and in the dependency pins (later versions);
- [ ] anything the reviewer could not check, and why.

Do not take an import table as proof: dynamic resolution and system calls do not show in it, so a clean import list
says little on its own (ADR 0016, Considered options). Read the code.

### What the maintainer reads

An agent's report alone is not enough (point 13). The maintainer reads the report and, in person, the parts of the
source or the diff that touch:

- [ ] the network;
- [ ] files outside the game;
- [ ] processes and threads;
- [ ] code loading (`LoadLibrary*` and the like, memory protection outside the patch registry);
- [ ] the build workflow.

### Files outside the plugin folder

The application form and every version's pull request carry this field, filled by the author and checked by the
reviewer ([#649](https://github.com/happy-dwarf-team/anvil/issues/649) decision 6):

> **Files outside the plugin folder:** what, why, how parsed.

- [ ] The field is filled. "None" is a valid answer and is still checked against the code.
- [ ] Every read found in the review is in the field, and the field names nothing the code does not do.
- [ ] Code that points the game at paths outside the folder is noted too. Example: Mei redirects the game's font
  loading to fonts in its mod, which the game reads from the live mod; those fonts are mod content the list does
  not cover.

## A plugin's first listing

On top of the bar and the full read:

- [ ] The application issue form is filled: the plugin, repository, workflow, licence, security channel, network and
  data use, `affects_gameplay`, the Workshop item and how it is uploaded, and files outside the plugin folder
  (point 15): [Apply for the trusted list](https://github.com/happy-dwarf-team/anvil/issues/new?template=trusted-list.yml).
- [ ] The author accepts that the team may withdraw a version with a stated reason.
- [ ] The team creates an archive fork of the repository in the `happy-dwarf-team` organisation, holding the
  reviewed commit, and keeps it updated with every later listed version (point 16).
- [ ] Being listed does not put the plugin in the Manager's Catalog tab, which stays the team's
  ([ADR 0002](../docs/adr/0002-manager-plugin-catalog.md)); say so if the author asks.

## `baseline`

The versions that `catalog/plugins.json` pins when the first `trusted.json` is created, one per team plugin, enter
with `basis: "baseline"`: accepted by the team without a separate review (point 14).

- [ ] Only in the pull request that creates `trusted.json`, only for a `happy-dwarf-team` repository, and only for
  the version the catalog pins. The list's CI enforces it.
- [ ] Never for another author's plugin, and never for a later team version.
- [ ] A `baseline` version is exempt from the immutable-release item: it was published before the setting.
- [ ] A basis never changes once written. Player texts say "one of the team's own plugins", not that the team read
  the code.

Every other version is `basis: "reviewed"` and passes this whole checklist.

## Withdrawals and blocks

A withdrawal takes a listed version off automatic approval. It names its date, a `kind` and a reason in English
(point 16). The reasons are wider than the promise of an entry, because the list approves without the player:

| `kind` | When |
| --- | --- |
| `security` | malice, or a vulnerability in the affected versions |
| `crash` | it crashes the game for everyone |
| `gameplay` | it breaks the game |
| `other` | any other reason that makes automatic approval harmful, stated in the reason |

The cases:

- **Malice.** Withdraw every listed version of every plugin of that author at once, with `kind` `security` and
  `"harmful": true` (`update.py --withdraw <id> <version> --kind security --harmful`), the evidence in the pull
  request as for a block, and accept no new application from them. The list keeps no block list of authors. A
  security withdrawal may gain `harmful` later, never lose it; a vulnerability, a crash or a broken game never gets it.
- **A vulnerability.** Withdraw the affected versions, with a reason. A reported vulnerability left without the
  author's answer for 30 days gets the affected versions withdrawn.
- **A known-harmful version that was never listed.** Add its folder hash to `blocked`, with the evidence in the pull
  request (the Workshop item or the sample, how it was hashed, what it does). Malice with evidence only, never an
  ordinary bug, a crash or a gameplay problem. A listed version that turns out malicious is withdrawn, not blocked.
- **The author goes silent.** Nothing happens: entries do not expire while nothing bad is known of them.
- **The source disappears** (the repository is deleted or made private, a tag moves). The entry stays, since the
  reviewed bytes are pinned and the archive fork keeps the source; no new version of the plugin is accepted until
  the source is back. The weekly check of the list opens an issue for it, and the maintainer decides whether to
  withdraw.

The procedure:

- [ ] **Fast path:** a pull request that only withdraws versions or adds `blocked` entries skips the full review, and
  CI runs the whole-file checks without downloads. The maintainer still merges it by hand, never an agent.
- [ ] **Final:** a withdrawal or a block is never removed. CI refuses a pull request that removes `withdrawn`, removes
  a withdrawn version, removes a `blocked` entry or removes `harmful`.
- [ ] **A mistake is cleared:** `update.py --clear <hash> --reason "..."` adds `"cleared": {date, reason}` to the
  withdrawal or the block, on the fast path and by the maintainer's merge, with why the mark was wrong in the pull
  request. A cleared mark is final too: CI refuses changing or removing it, so the hash is never withdrawn or blocked
  again. Anvil warns about a cleared withdrawal no more and may approve the version again; a cleared block's hash
  stays unlisted. The next release's notes name every mark cleared since the last one.
- [ ] **The catalog pin:** when the withdrawn version is the one `catalog/plugins.json` pins, the same pull request
  moves the pin to the newest listed version that is not withdrawn, or removes it; without a pin the plugin leaves
  the Catalog tab until a fixed release (point 7).
- [ ] **Words:** the reason is short, factual English that a player can read in a warning.

Anvil never revokes anything by itself: it warns the players who run, installed or would approve the version and
offers them to revoke or disable it (point 21). The one exception is a harmful hash, a block or a withdrawal marked
`harmful`: ADR 0016's amendment of 2026-12-03 holds it, so the loader does not load it until the player overrules
the hold in the Manager. The list's fields for it are read since anvil#{PR}; the holds come in their own changes.
