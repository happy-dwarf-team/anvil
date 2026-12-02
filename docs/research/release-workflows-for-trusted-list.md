# Release workflows, the plugin template and `catalog/update.py` for the trusted list

Research note for [issue #651](https://github.com/happy-dwarf-team/anvil/issues/651), on the
map [#635](https://github.com/happy-dwarf-team/anvil/issues/635) (a trusted plugin list and
source attestation). Researched 2026-12-02 against `main` of Bellows, Tongs, Hamweard, Mei,
`anvil-plugin-template` and Anvil, and against the releases `catalog/plugins.json` pins on
that date: Bellows 2.2.0, Tongs 0.37.0, Hamweard 1.7.1 and Mei 0.9.1. Nothing was changed in
any repository, release or setting.

The conditions come from [#640](https://github.com/happy-dwarf-team/anvil/issues/640) (with
its amendments), [#638](https://github.com/happy-dwarf-team/anvil/issues/638),
[#643](https://github.com/happy-dwarf-team/anvil/issues/643) and
[#644](https://github.com/happy-dwarf-team/anvil/issues/644). The note keeps **verified**
(observed, with its source), **inferred** (reasoning from what was observed) and **open**
(needs a decision or a test) apart.

## Short answer

- **The four pinned versions can be listed as they are (verified).** Each release zip passes
  `gh attestation verify --repo happy-dwarf-team/<repo> --signer-workflow
  happy-dwarf-team/<repo>/.github/workflows/release.yml --deny-self-hosted-runners`; the
  attestation's repository id and commit are the repository's id and the commit the release
  tag points to; the plugin folder is `<id>/` at the top of the zip with none of #638's
  refusals; `plugin.toml` has the id, the version of the tag and `repository =
  "https://github.com/happy-dwarf-team/<repo>"`; every build in `symbols.toml` starts with
  `eu4-`; the folder hashes equal #638's. No workflow needs a change before the first
  `trusted.json`.
- **Four small changes harden the workflows (recommended, not required).** (1) A guard in
  `release.yml` that refuses to attest when release-please released another commit than the
  one the run started from, the race of etch#286: the attestation would name the run's
  commit while the tag names another, so the version could never be listed. (2) A
  release-time check that `plugin.toml`'s version, id and `repository` match the tag and the
  repository (Hamweard and the template check only the version, Bellows, Tongs and Mei
  nothing). (3) Immutable releases, off in all five repositories, so `--clobber` cannot
  replace a listed zip. (4) In the template's README: a `v*` tag ruleset, as the team's
  repositories have. The zips need no change: the top-level `SHA256SUMS.txt` of Bellows,
  Tongs and Mei is harmless if the list's CI allows exactly `<id>/` and `SHA256SUMS.txt` at
  the top.
- **`catalog/update.py` needs most of the work (inferred from the code).** Today it pins a
  zip and checks only `--repo`. It needs a §14.1 hash of the zip's plugin folder with #638's
  refusals, the full attestation pin (`--signer-workflow`, `--deny-self-hosted-runners`,
  `--source-digest <commit>`, the repository id from `--format json`), a tag → commit
  lookup, a base copy of `trusted.json` to tell added versions from unchanged ones and to
  keep withdrawals and blocks final, and four new commands (`<id>` writing both files,
  `--withdraw`, `--block`, `--check --all`).
- **The weekly workflow is small (inferred).** A `schedule` + `workflow_dispatch` workflow
  in Anvil with `contents: read` and `issues: write`, running `update.py --check --all` and
  opening one issue under a dedicated label (commenting when one is open). It needs no
  secret; the label does not exist yet.
- **An author who copies the template gets a listable release for free (verified for the
  workflows, inferred for a copy):** the same `release.yml` path, a GitHub-hosted runner,
  an attested `<id>-windows-x64.zip` with only `<id>/` at its root, a version check. They
  must make the repository public, set `repository` in `plugin.toml`, and set up by hand
  what "Use this template" does not copy (rulesets, immutable releases, secrets,
  environments).

## Method

1. Read `.github/workflows/release.yml`, `build.yml` and `workshop-publish.yml` of the four
   plugins and the template on `main` (fetched 2026-12-02), and diffed each `release.yml`
   against Bellows'.
2. Downloaded every asset of the four pinned releases with `gh release download` into an
   empty scratch folder, and ran `gh attestation verify` on each plugin zip with the flags of
   #640 and `--format json`, then on Bellows' zip with single flags changed (wrong workflow,
   wrong commit, `--source-ref`, `--cert-identity`) to see which pins bite (gh 2.100.0).
3. Resolved each tag with `gh api repos/happy-dwarf-team/<repo>/commits/<tag>` and each
   repository id with `gh api repos/happy-dwarf-team/<repo>`.
4. Checked each zip with a read-only Python script (the hash of #638's appendix plus the
   refusals it lists): top-level entries, the plugin root, `plugin.toml`'s `id`, `version`
   and `repository`, `symbols.toml`'s builds, backslashes, symbolic links, non-UTF-8 names,
   names the Workshop upload drops (`.git*`, `*.vdf`, `workshop.toml`), case collisions,
   limits, and the folder hash.
5. Read the repository settings that bear on a listed zip: `immutable-releases` and the
   rulesets of the five repositories.
6. Read `catalog/update.py`, `catalog/plugins.json`, the `Catalog` step of Anvil's
   `build.yml` and the Manager's catalog parser (`tools/manager/src/catalog.cpp`).

## 1. Do the release workflows meet the conditions?

### Verified: how the four plugins release

All four `release.yml` files have the same shape (Tongs, Hamweard and Mei add a final
"Publish the release" step; Bellows leaves the draft for the maintainer to publish):

- `release-please` (on `push` to `main`) tags `vX.Y.Z` and creates a draft release.
- `build` calls the reusable `build.yml` with `ref:` the commit release-please released.
  `build.yml` runs on `windows-2022`, uses no cache for a release build, and packages the
  plugin.
- `publish` runs on `ubuntu-24.04` with `attestations: write`, `contents: write` and
  `id-token: write`, downloads the build artifact, writes `SHA256SUMS.txt`, attests with
  `actions/attest-build-provenance` v4.2.2 (skipped in a private repository) and uploads with
  `gh release upload … --clobber`.

Because the attestation step is in `release.yml`'s own `publish` job, the signer workflow is
`.github/workflows/release.yml` even though the plugin is compiled in `build.yml`; pinning
`build.yml` as the signer fails (observed). Moving the attestation into `build.yml` would
change the signer, and with it the entry's plugin-level `workflow`.

| Condition (#640) | Bellows 2.2.0 | Tongs 0.37.0 | Hamweard 1.7.1 | Mei 0.9.1 |
| --- | --- | --- | --- | --- |
| Attested subjects | `bellows-windows-x64.zip` | `tongs-windows-x64.zip` | `hamweard-windows-x64.zip`, `hamweard-workshop.zip` (one attestation, `dist/*.zip`) | `mei-windows-x64.zip`, `mei-fonts.zip` |
| Signer workflow (`buildSignerURI`) | `release.yml@refs/heads/main` | same | same | same |
| Runner (`runnerEnvironment`) | `github-hosted` | same | same | same |
| Repository id (= `gh api repos/…` `.id`) | 1419958199 | 1422428256 | 1442453928 | 1442454138 |
| Attested commit = the tag's commit | `477090a` = `v2.2.0` | `b549c52` = `v0.37.0` | `70adba6` = `v1.7.1` | `2c1cba1` = `v0.9.1` |
| Top level of the zip | `bellows/`, `SHA256SUMS.txt` | `tongs/`, `SHA256SUMS.txt` | `hamweard/` | `mei/`, `SHA256SUMS.txt` |
| Plugin root = `<id>/` | yes | yes | yes | yes |
| #638 refusals | none | none | none | none |
| `plugin.toml` `version` = tag | yes | yes | yes | yes |
| `plugin.toml` `repository` | `https://github.com/happy-dwarf-team/bellows` | `…/tongs` | `…/hamweard` | `…/mei` |
| `symbols.toml` builds start with `eu4-` | yes (3 builds) | yes (3) | yes (3) | yes (3) |
| Folder hash = #638's table | yes | yes | yes | yes |

Each attestation's `sourceRepositoryRef` is `refs/heads/main`, its `buildTrigger` `push`,
and its `buildSignerDigest` equals its `sourceRepositoryDigest`. Each zip has exactly one
attestation.

Repository settings (read 2026-12-02):

- `immutable-releases`: `enabled: false` in all four plugins and the template.
- Rulesets: the four plugins and Anvil have `main` and `release tags` (`refs/tags/v*`:
  deletion, update and non-fast-forward blocked, no bypass), so a release tag cannot be
  moved once it exists. The template has only `main`.

### Verified: which pins `gh attestation verify` enforces

On Bellows 2.2.0's zip, always with `--repo` and `--deny-self-hosted-runners`:

| Extra flags | Result |
| --- | --- |
| `--signer-workflow …/release.yml --source-ref refs/heads/main --source-digest 477090a…` | passes |
| `--signer-workflow …/build.yml` | fails |
| `--signer-workflow …/release.yml --source-ref refs/tags/v2.2.0` | fails |
| `--signer-workflow …/release.yml --source-digest 0000…` | fails |
| `--cert-identity https://github.com/happy-dwarf-team/bellows/.github/workflows/release.yml@refs/heads/main` | passes |
| `--signer-workflow` together with `--cert-identity` | fails (the flags exclude each other) |

So `--source-digest <commit>` makes the commit comparison of #640's check 2 part of the
verification itself, and `--signer-workflow` pins the file but not the ref it ran from.

### Inferred: what changes, per repository

Nothing is required for the four pinned versions, or for future releases while the workflows
stay as they are. These changes close the gaps found:

1. **Refuse to attest a commit that is not the released one (all four and the template).**
   `publish` attests in the run release-please ran in; the certificate's commit is that run's
   `github.sha`, while the zip is built from, and the tag points to,
   `needs.release-please.outputs.sha`. When two pushes land close together, release-please
   can release the later commit in the earlier push's run ([etch#286](https://github.com/happy-dwarf-team/etch/pull/286)
   hit exactly that). The attestation would then name a commit the zip was not built from
   and the tag does not point to: the list's CI fails checks 2 and 3 and the version can
   never be listed. That fails safe, but silently. A first step in `publish` that fails when
   the two differ makes it a red run; the remedy is then a `workflow_dispatch` run on the
   tag, as Etch has, whose attestation carries `sourceRepositoryRef: refs/tags/vX.Y.Z`, or
   the next release. The list's CI must therefore accept `refs/tags/<this tag>` as well as
   `refs/heads/main` if it checks the ref at all (section 2).
2. **Check the manifest at release time (Bellows, Tongs, Mei; extend in Hamweard and the
   template).** In "Prepare release assets", fail when the zip's `plugin.toml` has another
   `version` than the tag, another `id` than the plugin root, or a `repository` other than
   `$GITHUB_SERVER_URL/$GITHUB_REPOSITORY`. Hamweard reads the version from `plugin.toml`,
   the template from the zip names; neither checks `id` or `repository`. These are checks
   the list's CI will run; failing them at release time keeps an unlistable release from
   being published. In the template it also turns the `repository` left from the template
   (today only a build warning, "Names left from the template") into an error at release.
3. **Turn on immutable releases (all five; a setting, not a workflow).** Every workflow
   attaches its assets to the draft before the draft is published, which immutable releases
   allow. With it on, a re-run with `--clobber` cannot replace a listed zip, and the tag is
   locked too; GitHub then also attests the release itself (`gh release verify-asset`),
   which the list does not need. The cost: a release published with a wrong or missing asset
   is fixed by a new version, not by a re-upload. Without it, a replaced zip shows up as a
   `zip.sha256` mismatch in `--check --all`, and the folder hash still pins the bytes a
   player approves.
4. **Template README: a `release tags` ruleset.** The team's repositories have one; "Use this
   template" copies no settings, so a copy has none, and the README's settings list does not
   ask for it. Without it, a tag can be moved after listing, which the list's CI catches only
   when a version is added and in the weekly check.

No change is needed for:

- **The top-level `SHA256SUMS.txt`** in Bellows', Tongs' and Mei's zips: it lies outside
  `<id>/`, so outside the hash, and the Workshop workflows leave it out (#638). The list's
  CI should state #640's "the zip's root is `<id>/`" as: the top level holds `<id>/` and at
  most a file `SHA256SUMS.txt`, nothing else. That fits all four plugins and the template.
- **Mei's `mei-fonts.zip`** and Hamweard's and the template's Workshop zips: attested too,
  but an entry pins only the plugin zip. Mei's fonts stay outside an approval (#638).
- **The Workshop workflows:** they already verify the release zip's attestation with
  `--signer-workflow …/release.yml` before uploading it (Bellows `workshop-publish.yml`
  lines 76–77, likewise in the others).
- **The runners:** `publish` runs on `ubuntu-24.04`, which `--deny-self-hosted-runners`
  accepts.

## 2. `catalog/update.py` and the `Catalog` step

### Verified: today

- `update.py <id> [--tag]` takes the latest published release (or the tag), picks the asset
  named like the current pin, writes `version`, `anvil`, `affects_gameplay`, `builds` and
  `zip {url, size, sha256}` into `plugins.json`, and writes the file only if `verify()`
  passes.
- `update.py --check` (the `Catalog` step of the required `windows` job in `build.yml`:
  `python -I catalog/update.py --check`, `GH_TOKEN: github.token`, `contents: read`)
  downloads every pinned zip, compares size and SHA-256, runs `gh attestation verify <zip>
  --repo happy-dwarf-team/<repo>` (no signer, runner or commit pin), compares the manifest
  with the entry and checks translations.
- `manifest_of()` already finds the shallowest `plugin.toml` and refuses two at that depth,
  as the Manager does.
- The Manager requires `zip` in every catalog entry (`tools/manager/src/catalog.cpp`, line
  116) and accepts only `github.com/happy-dwarf-team/` URLs.

### Inferred: what it needs

Shared pieces:

- **`folder_hash_of_zip(data)`:** #638's appendix plus its refusals: backslashes,
  symbolic-link entries, non-ASCII names without the UTF-8 flag, `.git*`, `*.vdf` and
  `workshop.toml` anywhere under `<id>/`, case collisions after ASCII lower-casing, 4096
  files, 256 MB; the top level holds `<id>/` (the `id` of its `plugin.toml`) and at most
  `SHA256SUMS.txt`. It returns the hash and the parsed `plugin.toml` and `symbols.toml`.
- **`folder_hash_of_dir(path)`** for `--block`: the same lines from a folder on disk,
  refusing links and junctions (`os.lstat`, `Path.is_junction()` from Python 3.12) and never
  following them, since the folder may be hostile.
- **`attest(zip, plugin, commit)`:** `gh attestation verify <zip> --repo <owner/name>
  --signer-workflow <owner/name>/<workflow> --deny-self-hosted-runners --source-digest
  <commit> --format json`, then compare `sourceRepositoryIdentifier` with `repository_id`.
  When `update.py <id>` does not know the commit yet, it verifies without
  `--source-digest`, takes `sourceRepositoryDigest` and compares it with the tag's commit.
  Optionally require `sourceRepositoryRef` to be `refs/heads/<default branch>` or
  `refs/tags/<the URL's tag>`: a sanity check, not a security one, since the reviewer reads
  the source at `commit` wherever it ran. No `--cert-identity` (it excludes
  `--signer-workflow`).
- **`tag_commit(owner/name, tag)`:** `gh api repos/<owner/name>/commits/<tag> --jq .sha`,
  which resolves lightweight and annotated tags alike. The tag comes from the zip URL
  (`…/releases/download/<tag>/<asset>`).
- **A base copy of `trusted.json`** (`--base <file>`): the base branch's versions decide
  what is added or changed (downloaded and fully checked) and what is unchanged (not
  downloaded); the base also carries the finality checks (no `withdrawn` removed, no
  withdrawn version or `blocked` entry removed) and check 7 (`baseline` only in the pull
  request that creates the file, never changed). The workflow writes it with `git show
  <base>:catalog/trusted.json` (`github.event.pull_request.base.sha` in a pull request,
  `github.event.before` on a push), after `git fetch --depth=1 origin <base>`, since the
  checkout is shallow. A base without the file means the creating pull request.

Commands:

- **`update.py <id> [--tag]`:** as today for the pin, plus, for the same zip: the folder hash,
  the attestation (which gives `commit`, checked against the tag), and a new first version in
  `trusted.json` (`version`, `hash`, `commit`, `zip {url, sha256}`, `listed` = today's UTC
  date, `basis: "reviewed"`), pruning to the newest 10 non-withdrawn versions. It refuses a
  plugin with no `trusted.json` entry (the first one is written by hand, with
  `repository_id` from `gh api repos/<owner/name> --jq .id`), a version already listed, and a
  hash already in `versions` or `blocked`. It writes both files only when both verify. It
  works only on a published release: a draft has no tag yet (Bellows `release.yml`, comment
  on `build`), so check 3 cannot pass before publication.
- **`update.py --withdraw <id> <version> --kind <kind> --reason "…"`:** adds `withdrawn
  {date, kind, reason}`, no download. When `plugins.json` pins that version, it moves the pin
  to the newest listed version that is not withdrawn; `trusted.json` has that version's `url`
  and `sha256` but not the catalog's `size`, `anvil`, `affects_gameplay` or `builds`, so the
  move downloads that zip and derives them as `pin()` does. With no such version, the pin can
  only go by removing the plugin's whole catalog entry (see Open).
- **`update.py --block <folder> --reason "…" [--workshop <item>]`:** hashes the folder,
  reads `id` from its `plugin.toml` (refusing a folder without one), refuses a hash already
  in `versions` (that is a withdrawal) or in `blocked`, and adds `{game, id, hash, workshop,
  date, reason}`.
- **`update.py --check`** (CI, every run): #640's whole-file checks on `trusted.json`; the
  full checks for versions added or changed against `--base`; the fast path when only
  `withdrawn`, `blocked` or removals changed; today's pin checks; #640's check 6 and #644's
  rule against `plugins.json` (the same version has the same zip `sha256`; the pin's folder
  hash, computed from the zip it already downloads, is neither withdrawn nor blocked).
- **`update.py --check --all`:** every version of every plugin, withdrawn ones included,
  without a base: `gh api repositories/<repository_id>` still answers and its `html_url`
  equals `repository` (a rename or transfer is reported, a 404 is a vanished repository),
  `commit` still exists, the tag still points to it, the zip still has `sha256`, the
  attestation still verifies, the folder hash still matches. It writes a Markdown report
  (`--report <file>`) for the issue. Per #640's amendment, `plugin.toml`'s `repository` is
  not compared again for older versions.

The `Catalog` step itself needs only the base-file lines above: it already has `gh`,
`GH_TOKEN` and Python 3.13 on `windows-2022`. With 4 plugins of at most 10 versions,
`--check` downloads only the pins and the added versions.

## 3. The weekly workflow

Inferred, as a sketch for the implementation (no file was added):

```yaml
name: catalog-check
on:
  schedule:
    - cron: "41 5 * * 1"
  workflow_dispatch:
permissions: {}
jobs:
  check:
    runs-on: ubuntu-24.04
    permissions:
      contents: read
      issues: write
    env:
      GH_TOKEN: ${{ github.token }}
      GH_REPO: ${{ github.repository }}
    steps:
      - uses: actions/checkout@<pinned sha>
        with:
          persist-credentials: false
      - id: check
        run: python3 -I catalog/update.py --check --all --report "$RUNNER_TEMP/report.md"
        continue-on-error: true
      - if: steps.check.outcome == 'failure'
        run: |
          open=$(gh issue list --label catalog-check --state open --json number --jq '.[0].number')
          if [ -n "$open" ]; then gh issue comment "$open" --body-file "$RUNNER_TEMP/report.md"
          else gh issue create --title "Catalog check: a listed version changed" --label catalog-check --body-file "$RUNNER_TEMP/report.md"; fi
          exit 1
```

- **Permissions:** `contents: read` for the checkout, `issues: write` for the issue. The
  attestation and release lookups of public repositories work with the workflow token (the
  `Catalog` step does the same today with `contents: read`). No secret.
- **The label** `catalog-check` does not exist in Anvil (labels read 2026-12-02), and `gh
  issue create --label` fails on a missing label, so it is created once with the workflow.
- **One issue, not one a week:** the run comments on the open one; the maintainer closes it
  after deciding whether to withdraw (#643).
- **Schedules run on the default branch only**, and GitHub turns a public repository's
  schedules off after 60 days without activity; Anvil is far from that, and
  `workflow_dispatch` lets the maintainer run it by hand.
- **Rate:** about 40 versions, each one download, one attestation lookup and two or three API
  calls, well inside the workflow token's hourly limit.

## 4. An author who copies the template

### Gets for free (verified in the template's workflows)

- `release.yml` at `.github/workflows/release.yml`, the same signer path as the team's.
- The attestation step in `publish` on `ubuntu-24.04` (GitHub-hosted), with `dist/*.zip`
  as subjects: `<id>-<version>.zip`, `<id>-windows-x64.zip` (the same bytes under the name
  to pin) and `<id>-<version>-workshop.zip`.
- A plugin zip with only `<id>/` at its top (`ZipFile.CreateFromDirectory` with the base
  directory), built from the released commit without caches.
- A release-time check that the zips carry the tag's version, `anvil check` in every build,
  and a Workshop workflow that verifies the attestation before uploading.
- Release-please tags `vX.Y.Z` on the released commit, which check 3 compares.

### Must set up (inferred from the conditions; a copy does none of it)

- **A public repository** on GitHub: the attestation step is skipped in a private one, and
  #642's bar requires public source anyway.
- **`plugin.toml`'s `repository`** set to the repository's own URL (the template's names the
  template; the build only warns). Check 4 refuses any other.
- **Keep the workflow file and the `publish` job** where they are, on a GitHub-hosted
  runner; renaming `release.yml` or moving the attestation changes the entry's `workflow`,
  a plugin-level field.
- **Settings the template cannot carry:** the `main` ruleset (in the README), a `v*` tag
  ruleset and immutable releases (both recommended above, neither in the README), the
  optional `RELEASE_PLEASE_TOKEN`, and the `steam-workshop` environment and its secrets for
  Workshop publishing.
- **No hand uploads of plugin content to the Workshop** (`pdx-ws init` or client mode with a
  local build): such content has a hash on no list, so players get the prompt (#638).
- **Apply for listing** by #642's issue form; the maintainer writes the plugin's first
  `trusted.json` entry by hand, with `repository_id`, and `update.py <id>` adds later
  versions.

## Changes by repository

| Repository | Required for listing | Recommended |
| --- | --- | --- |
| Bellows, Tongs, Mei | none | the commit guard; the manifest check (version, id, `repository`); immutable releases |
| Hamweard | none | the commit guard; id and `repository` added to the version check; immutable releases |
| anvil-plugin-template | none | the commit guard; id and `repository` check; README: tag ruleset and immutable releases |
| Anvil | `catalog/trusted.json`, `update.py` (section 2), the base copy in the `Catalog` step, the weekly workflow and its label, plus #640's `CODEOWNERS` and merge rule | the ref sanity check |

## Open

- **Removing a pin.** #644's amendment lets `update.py --withdraw` remove a pin when no
  listed version is left, but `plugins.json` schema 1 has no entry without `zip` (the
  Manager refuses one), so removing the pin removes the plugin from the Catalog tab with its
  summary and translations. Whether that is acceptable, or the catalog needs an entry state
  without a pin (a schema bump), is a decision for the implementation of #644.
- **Whether #642's bar asks other authors for immutable releases and a tag ruleset.** The list
  works without them (the folder hash pins the bytes; CI checks the tag when a version is
  added and weekly), so this note recommends them and does not require them.
- **Reproducibility of a re-run.** A full re-run of a release run rebuilds the zip; whether
  MSVC gives the same DLL bytes (and so the same folder hash) was not tested. With immutable
  releases the question does not arise.

## Sources

- Bellows, Tongs, Hamweard, Mei, anvil-plugin-template (`main`, fetched 2026-12-02):
  `.github/workflows/release.yml`, `build.yml`, `workshop-publish.yml`; the template's
  `README.md` (CI and releases, Publish to the Steam Workshop) and `plugin.toml`.
- Anvil (`main`, `c353506`): `catalog/update.py`, `catalog/plugins.json`,
  `.github/workflows/build.yml` (`Catalog` step), `tools/manager/src/catalog.cpp`,
  `docs/adr/0002-manager-plugin-catalog.md`, `docs/design.md` §14.1.
- GitHub releases bellows v2.2.0, tongs v0.37.0, hamweard v1.7.1 and mei v0.9.1 (assets
  downloaded 2026-12-02) and their attestations (`gh attestation verify`, gh 2.100.0).
- GitHub API, read 2026-12-02: `repos/<repo>` (`id`), `repos/<repo>/commits/<tag>`,
  `repos/<repo>/immutable-releases`, `repos/<repo>/rulesets` and their rules, Anvil's labels.
- [etch#286](https://github.com/happy-dwarf-team/etch/pull/286): release-please releasing a
  later commit than the run's.
- Research notes of #636 (branch `research/plugin-attestation`) and #638 (branch
  `research/workshop-folder-hash`).
