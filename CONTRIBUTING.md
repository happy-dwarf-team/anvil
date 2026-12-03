# Contributing to Anvil

## Pull requests

Every change goes to `main` through a pull request; nobody pushes to `main`
directly. A pull request needs the `build` check (build, tests, package) and the
`pr-title` check to pass, and is **squash-merged**: the pull request title
becomes the single commit on `main` and, through it, the changelog entry. Keep
one topic per pull request; split unrelated changes.

## The design and the test journal

A change to what Anvil does is written into the design in the same pull request.
The design is one file per area in [docs/design/](docs/design/).
[docs/design.md](docs/design.md) is its index: a table of the files, and every
section's heading with the file that holds it. Edit the file of the section the
change belongs to. A new section gets its heading in the index, and a new file
its line in the table.

What the change was tried on in the game goes to
[docs/design/test-journal.md](docs/design/test-journal.md), not into the
specification. The entry has the form it always had,
`Tried in the game (lab run, <date>, <builds>): ... Not tried: ...`, and goes
under the heading of the item it is about, after the entries already there. An
item's first entry adds that heading with its `Specification:` line, and under
the item in the specification the one line that links the heading. Copy both
from an item that has them.

## Commit and pull request titles

Titles follow [Conventional Commits](https://www.conventionalcommits.org/):

```
<type>(<optional scope>): <summary in the imperative, lowercase, no period>
```

| Type       | Use for                                             | Release   | Changelog     |
| ---------- | --------------------------------------------------- | --------- | ------------- |
| `feat`     | new capability for players or plugin authors        | minor     | Features      |
| `fix`      | bug fix                                             | patch     | Bug Fixes     |
| `perf`     | faster or lighter, same behaviour                   | patch     | Performance   |
| `revert`   | reverting an earlier change                         | patch     | Reverts       |
| `build`    | CMake, dependencies, packaging, version resource    | patch     | Build         |
| `docs`     | documentation only                                  | none      | hidden        |
| `refactor` | code change without behaviour change                | none      | hidden        |
| `test`     | tests only                                          | none      | hidden        |
| `ci`       | GitHub Actions, Dependabot                          | none      | hidden        |
| `chore`    | anything else (release pull requests use it)        | none      | hidden        |

release-please proposes a release only when the changelog would get a visible
entry, so commits of hidden types alone never start one; they ship with the
next release.

Scopes in use: `api` (plugin SDK / `AnvilHost`), `manifest`, `core` (loader,
resolver, change registry), `proxy` (`version.dll` exports, entry hook), `log`,
`cli` (`anvil.exe`), `bench-receiver` (the start-up benchmark receiver in
`services/bench-receiver/`), `manager` (`AnvilManager.exe`), `catalog` (the
Manager's plugin catalog, `catalog/plugins.json`).
A scope is optional; leave it out when a change spans several.

release-please ships nothing from `services/`: a change there alone uses a
hidden type (`chore(bench-receiver): …`), unless it comes with the Manager
change it belongs to.

Breaking changes: add `!` after the type or scope (`feat(api)!: …`) and a
`BREAKING CHANGE: <what breaks and how to migrate>` paragraph in the pull
request description. Before 1.0.0 a breaking change bumps the minor version.

The plugin API is a separate contract from the Anvil version, and it covers
everything a plugin can see:

- Within plugin API 2, host functions and fields are only **appended** after
  the "end of API 2.0" line of `anvil_plugin.h` (plugins detect them with
  `ANVIL_HOST_HAS`) and manifest keys only added. That is a
  `feat`, and plugins that need it declare `anvil = ">=x.y.z"`. Unknown
  manifest keys are errors, so an older Anvil skips a plugin that uses a newer
  key.
- Removing or changing anything a plugin can see increments
  `ANVIL_API_VERSION` and is a breaking change (`feat(api)!`).
- A service, Anvil's or a plugin's, is a name and a major version. Its
  table starts with `uint32_t size` and only grows at the end within that
  version; a breaking change is a new version, which the publisher may
  register next to the old one.
- **How a service grows** ([ADR 0024](docs/adr/0024-how-a-service-grows.md)):
  a new function is appended and found by `size` (`ANVIL_<SERVICE>_HAS`,
  `anvil::Table::has`). A new value of an existing function (a command type,
  a flag taken or given, an enum value, a row kind, an event) is a
  capability: a number `ANVIL_<SERVICE>_CAN_<NAME>` in the header, appended
  and never reused, that the table's `supports(capability)` answers for this
  provider on this game build (`ANVIL_<SERVICE>_SUPPORTS`,
  `anvil::Table::supports`, the Rust `Table::supports`). A service without
  `supports` appends it with its first new value, numbering the values it
  already had that came after their function, and its header says once what
  a provider without it has. A service version changes only with documented
  behaviour, never to announce a function or a value, and every version a
  provider registered stays registered.
- Nothing is unloaded in API 2: plugins, services, callbacks and every
  pointer the host or a service returns stay valid until the process ends.
- Behaviour a header documents (threads, event order, result codes) is part
  of the contract like the layout; changing it needs a new version.
- `anvil.hpp`, `anvil_symbols.hpp`, `anvil gen` output and `anvil-sys` keep
  source compatibility within an Anvil major version. The safe Rust crate
  `anvil-sdk` joins this at its 1.0; before that it has its own `0.x` version,
  which the pull request that changes the crate bumps in
  `sdk/rust/anvil-sdk/Cargo.toml` (a breaking change bumps the minor version).
- **Rust parity:** a new service of Anvil's, or a function appended to one, gets
  its wrapper in `anvil-sdk` in the same pull request as its C header (and its
  bindings, below).
- An API 3 comes only with a new Anvil major version, which still loads
  `api = 2` plugins. The reasons are in
  [ADR 0001](docs/adr/0001-plugin-api-2-compatibility.md).
- `sdk/rust/anvil-sys/src/bindings.rs` is generated from `anvil_plugin.h` and
  the service headers `anvil_game.h`, `anvil_panel.h`, `anvil_input.h`, `anvil_benchmark.h`,
  `anvil_map.h`, `anvil_script.h`, `anvil_log_throttle.h` and `anvil_modset.h` (`sdk/rust/bindings.h`), and committed. After a change to one of them run
  `sdk/rust/regen-bindings.ps1` (bindgen and libclang, see the script) and
  commit the result; CI fails when the file differs from what the headers give.
  Without libclang, see [Rust bindings](#rust-bindings).

## Rust bindings

`sdk/rust/regen-bindings.ps1` needs bindgen-cli at the version the script pins
and libclang from LLVM (`winget install LLVM.LLVM`; set `LIBCLANG_PATH` to the
folder with `libclang.dll` when bindgen does not find it). bindgen writes to a
temporary file, and `bindings.rs` is replaced only when it succeeds; without
bindgen or libclang the script says what is missing, leaves `bindings.rs` as
it is and exits 2.

Without libclang, the build workflow's step "Rust bindings match the header"
is the judge. Push the header change; when the step fails, it uploads
bindgen's file and the difference as the artifact `anvil-sys-bindings`, and
its log prints the command that fetches it. From the repository root:

```powershell
gh run download <run-id> -R happy-dwarf-team/anvil -n anvil-sys-bindings
Move-Item -Force bindings.generated.rs sdk/rust/anvil-sys/src/bindings.rs
```

Prefer that file to editing `bindings.rs` by hand. A header change applied by
hand passes the check only if it copies bindgen's form exactly:

- the `#define` constants (`pub const`) in header order at the top of the
  file; an enum's values instead stand where the enum is, followed by its
  `pub type`;
- the new struct right after the struct that precedes it in the headers,
  followed by its `const _: () = { … }` block of layout asserts (size,
  alignment, then the offset of each field);
- prettyplease keeps an assert on one line when the joined line, with its
  four spaces of indent, is 89 characters or fewer:

  ```rust
      ["Size of X"][::core::mem::size_of::<X>() - 20usize];
  ```

  and otherwise splits it into `[`, the message, and `][…];`:

  ```rust
      [
          "Offset of field: AnvilGameInfo::size",
      ][::core::mem::offset_of!(AnvilGameInfo, size) - 0usize];
  ```

## Game code and names

**Game code and names.** This repository holds no code of eu4.exe and no names from its debug symbols.
`symbols.toml` verifies each address with `sha256` and `size`, not with the game's bytes; write `bytes` while you
work, or only `rva` and `size`, and run `anvil check --fill --exe <eu4.exe>` before you commit.
Name the game's functions, classes and fields by their address and what they do, unless eu4.exe itself shows the name (its RTTI or its own log and
assert texts). Our own symbol keys, addresses, offsets and signatures are fine.

This covers code comments, `anvil.log` lines, test names, documents and pull
request texts alike; [ADR 0003](docs/adr/0003-symbol-digests.md) has the
digest form.

## Adding a value read to anvil-game

A value read is a number anvil-game takes from a country or a province with one 4-byte read of a fixed point
(x 1000) at an offset that a getter's bytes give, such as `treasury` or `devastation`. They come from one table,
`plugins/anvil-game/values.toml`. `tools/game-values.py` writes from it the bits and the struct fields of
`include/anvil/anvil_game.h`, the Rust SDK's fields of `Country` and `Province` and the lines that fill them
(`sdk/rust/anvil-sdk/src/world.rs`), and `plugins/anvil-game/src/values.inc`, which the plugin's layout, symbol
mapping and readers expand when they are built. The CTest `anvil_game_values` fails when any of the three differs
from the table. A new value takes:

1. its getter in `plugins/anvil-game/symbols.toml`: `[symbol.<symbol>]` with
   `values.<name> = { at = …, size = 4, is = <offset> }` (the offset the same in every build) and the getter's
   `rva` and `size` for each build, then `anvil check --fill --exe <eu4.exe>` once per build ("Game code and
   names" above);
2. a row appended to `values.toml` with `name`, `bit`, `symbol`, `c_doc` and `rust_doc`. Append it, never insert
   it: its place is its bit, and the structs only grow (API 2). The tool refuses a row that moved;
3. `python -X utf8 -I tools/game-values.py --write`. It adds the bit, the C field and the Rust field with its
   fill, and aligns the struct's comments again when the name is the longest;
4. the Rust bindings of the new bit and field ("Rust bindings" above);
5. a check of the value in the game, which the pull request reports as for any read of game memory. The tests
   need nothing new: `anvil_game_plugin_tests` reads every row of `values.inc` at its offset in the fake world.

A value with more to it than one read (local autonomy, kept within its bounds) has that part written by hand in
`world.cpp`. Lists, texts and values read through another object stay written by hand.

## The plugin catalog

`catalog/plugins.json` pins one release of each team plugin for the Manager's
Catalog tab ([ADR 0002](docs/adr/0002-manager-plugin-catalog.md)). After a
plugin release, pin it in a pull request titled
`chore(catalog): <id> <version>`:

```powershell
python catalog/update.py <id>          # the latest release; --tag vX.Y.Z for another
python catalog/update.py --check --all # every pin (and every listed version)
```

The script downloads the zip, writes its size and SHA-256 and copies the
version, the Anvil range, `affects_gameplay` and the builds from its
`plugin.toml` and `symbols.toml`; the check also runs
`gh attestation verify --repo happy-dwarf-team/<repo>`. A name, summary, note
or link changes by hand. Players get the new list with "Get the current list";
the copy inside the Manager follows with the next Anvil release. Once the
plugin is on the trusted list, the same command also lists the release there
(below), and the pull request changes both files.

### The trusted list

`catalog/trusted.json` lists the plugin versions the team reviewed, by folder
hash ([ADR 0016](docs/adr/0016-team-reviewed-plugin-list.md); the format in
[design §14.2](docs/design/14.2-team-list.md#142-the-teams-list), the review in
[catalog/REVIEW.md](catalog/REVIEW.md)). Its pull requests are
`chore(catalog)`, so no Anvil release starts.

**Only the maintainer merges a pull request that changes `trusted.json`**, a
withdrawal or a block included (`.github/CODEOWNERS`). An agent prepares it,
marks it ready when its checks pass and never merges it; the maintainer merges
it by hand after reading the source diff. CI compares with the base as it was
when it ran: when another change to `trusted.json` reached `main` since, update
the branch and let CI run again before merging.

The commands that write the list each print the pull request's title and write
its body to `--pr-body <file>` (or a file in the temporary folder):

```powershell
python catalog/update.py <id> [--tag vX.Y.Z]
python catalog/update.py --withdraw <id> <version> --kind crash --reason "Crashes when a save loads."
python catalog/update.py --block <folder> [--workshop <item>] --reason "Uploads the player's saves."
python catalog/update.py --clear <hash> --reason "The report was about another plugin."
python catalog/update.py --check --all --report $env:TEMP\trusted-report.md
```

- `update.py <id>` takes a published release only (the latest, or `--tag`),
  pins it in `plugins.json` and, for a plugin on the list, adds it as a
  `reviewed` version: the tag's commit, the zip's URL and SHA-256, its folder
  hash and today's date. It keeps the newest 10 versions that are not
  withdrawn (withdrawn versions stay) and verifies the new version as CI does
  (checks 1–5 and 8) before it writes anything. A release older than the pin
  leaves the pin alone. The body has the version, the diff from the nearest
  older listed version (or, without one, the source for a full read), the
  author's "Files outside the plugin folder" and the checklist of
  [catalog/REVIEW.md](catalog/REVIEW.md) ("The bar" and "The review"). A
  plugin's first entry, its `repository`, `repository_id` and `workflow`, is
  written by hand. When a withdrawal removed the plugin's pin (every listed
  version is withdrawn), the pin comes back with its name, summary, note and
  translations from the newest entry in the Git history of `plugins.json`,
  which needs a clone with its history; a pin the team removed by hand stays
  out.
- `--withdraw` adds `withdrawn` (today, `--kind` `security`, `crash`,
  `gameplay` or `other`, `--reason` one line of English for players). When the
  catalog pins that version, the pin moves to the newest listed version that
  is not withdrawn, or is removed when none is left. `--harmful`, only with
  `--kind security`, marks malice with evidence (ADR 0016 A1); the body leaves
  a place for the evidence.
- `--block` hashes a plugin folder on disk as `anvil check --game` does (links
  refused, never followed) and adds it to `blocked` with its `plugin.toml`'s
  id (only that file is read). A hash on the list is withdrawn instead, and
  the hash of a pinned zip needs the pin moved first. The body leaves a place
  for the evidence of malice, which a block needs.
- `--clear` adds `cleared` (today, `--reason`) to the withdrawal or the block
  of a folder hash the team got wrong (ADR 0016 A5). The mark stays, and a
  cleared one is final: CI refuses changing or removing it.
- `--check --all` downloads and verifies every listed version that is not
  withdrawn and every pin, each `reviewed` version as an immutable release,
  and looks each plugin's
  repository up by its id; `--report` also writes the output as Markdown. It
  does not compare with a base, so finality and the `basis` rules need
  `--base`.

The `Catalog` step of the `windows` job runs `update.py --check --base <file>`,
where the file is `trusted.json` of the checked-out commit's first parent (the
base branch in a pull request), or empty when that commit has none. Until the
list exists the step only checks the pins. Run it locally against `main`:

```powershell
git show origin/main:catalog/trusted.json > $env:TEMP\trusted-base.json   # or an empty file before the list exists
python catalog/update.py --check --base $env:TEMP\trusted-base.json
```

Every run checks the whole file, without downloads:

- the schema strictly: an unknown key, a key twice in one object, a missing
  one or a value of the wrong form fails (`schema` 1, `game` from `eu4`, a plugin id, `https://github.com/<owner>/<name>`,
  a numeric `repository_id`, `.github/workflows/<name>.yml`, SemVer versions,
  64 lower-case hex digits for hashes, 40 for commits, a release asset URL
  ending in `.zip`, UTC dates, `basis` `reviewed` or `baseline`, `withdrawn.kind`
  `security`, `crash`, `gameplay` or `other`, a reason of one line and at most
  500 characters, a withdrawal dated no earlier than the listing);
- the order: plugins by `game`, then `id`; versions newest first by SemVer
  precedence; `blocked` by `game`, `id`, then `hash`;
- uniqueness: `game` + `id`, a version within a plugin, and a hash across all
  versions and `blocked`;
- retention: at most 10 versions per plugin that are not withdrawn;
- the catalog: a version `plugins.json` pins has the same zip `sha256` in both
  files, and the pin is never a withdrawn version. Each pin's downloaded zip is
  also hashed, and a pin whose folder hash is withdrawn or blocked fails.

Against the base:

- **finality:** a `blocked` entry, a withdrawn version or its `withdrawn` is
  never removed, and a withdrawn version keeps its hash; removing the file
  fails too; a listed version is withdrawn, never moved to `blocked`;
- **a listed version never changes** except by gaining `withdrawn`: a new
  build is a new version;
- **`basis`:** never changes; a version added as `baseline` passes only in the
  pull request that creates `trusted.json`, only for a `happy-dwarf-team`
  repository and only for the version `plugins.json` pins;
- **a new repository:** when a plugin's `repository_id` changes, its older
  versions that are not withdrawn are removed in the same pull request;
- **a rename or transfer:** a new `repository` with the same `repository_id`
  must be where GitHub has that id now (`gh api repositories/<id>`);
- **a new signer:** when `workflow` changes, the versions that stay and are not
  withdrawn are verified again with it (checks 1–5).

Each version added is downloaded and verified:

1. `zip.url` is a release asset of the plugin's `repository` and has
   `zip.sha256` (a version verified again after a rename keeps its old URL,
   which GitHub redirects);
2. `gh attestation verify <zip> --repo <owner/name> --signer-workflow <owner/name>/<workflow> --deny-self-hosted-runners --source-digest <commit> --format json`
   passes, and every attestation names `repository_id`, `commit`, a
   GitHub-hosted runner and exactly that workflow as its signer;
3. the release tag in the URL points to `commit`;
4. the zip's top level holds `<id>/` and at most `SHA256SUMS.txt`; no entry has
   a backslash, an empty, `.` or `..` part, a name Windows cannot hold (a
   device name included), a name not marked as UTF-8, or a name the Workshop
   upload drops (`.git*`, `*.vdf`, `workshop.toml`); no link, no two files that
   differ only in case (in any script, as NTFS folds them), at most
   4096 files and 256 MB; the folder hash of `<id>/` (design §14.1) is `hash`;
   `plugin.toml` has the entry's `id` and `version`, and, for an added version,
   its `repository` (older versions keep their URL after a rename);
5. every build in the folder's `symbols.toml` starts with `<game>-`;
6. (the whole-file pin check above);
7. (the `basis` rules above);
8. a version added as `reviewed` has an immutable release:
   `gh release verify <tag> -R <owner/name>` passes. `baseline` versions are
   exempt.

Unchanged versions are not downloaded, so a release zip that disappeared never
blocks an unrelated pull request, and a pull request that only withdraws
versions, adds `blocked` entries or removes versions passes without downloads.
`tests/tools/catalog_update_tests.py` (in `ctest`) covers each refusal without
the network.

### The signatures

`catalog/trusted.signed.json`, `catalog/plugins.signed.json` and
`catalog/anvil.signed.json` carry their files' exact bytes with ECDSA P-256 signatures by the maintainer's offline keys
([ADR 0021](docs/adr/0021-signed-catalog-and-checked-mirror.md));
`catalog/keys.json` lists the public keys that a release's readers know. No
private key is in a repository, a secret, a runner or an agent's environment:
an agent prepares a catalog pull request, and the maintainer signs it as its
last commit before merging it.

Both keys have been listed since 2026-12-10, so the Manager and the overlay
check the signatures from 1.29.0 on; 1.28 and older read the plain files. A
build whose `keys.json` lists no key also reads the plain files and says so in
`anvil.log`.

```powershell
$env:ANVIL_CATALOG_SIGNER = 'python -X utf8 -I catalog/yubikey_signer.py'   # slot 9c of the plugged-in YubiKey
python -X utf8 -I catalog/update.py --sign                  # every envelope, the next sequence
python -X utf8 -I catalog/update.py --add-key <pem> --role primary   # a public key, for keys.json
```

`--sign` fetches `origin/main` and takes the highest sequence of its
envelopes plus one, so all three envelopes carry one number. It runs the signer once
per file with the message of ADR 0021 point 1 on standard input, reads a DER
ECDSA signature from its standard output (`catalog/yubikey_signer.py` for
either YubiKey: a PIN and a touch per file), and verifies it
against `keys.json` before it writes anything; it never reads a key, a PIN or a
passphrase. A signature by another key over the same message stays, so a key
rotation signs with both keys in two runs. `--key <id>` names the key the
signature must verify with. A second catalog pull request in flight is rebased
after the first merges and signed again.

CI (`--check`, with `--base-signed`: the base commit's copies of the files)
checks with the runner's openssl:

1. `keys.json` validates: each `id` is the first 16 hex digits of the SHA-256
   of its point, each `p256` an uncompressed point on P-256, each `role`
   `primary` or `recovery`, each id once;
2. once it holds a key, the three envelopes exist with `schema` 1, their `file`, one
   positive `sequence` for all and their file's exact bytes, and every
   signature is by a key in `keys.json` and verifies;
3. when `trusted.json`, `plugins.json` or `anvil.json` changed against the base, the sequence
   is above the base's, and no envelope's goes below it;
4. a key that signs the base's envelopes is not removed.

While `keys.json` holds no key, the envelopes are not required and must not
exist (ADR 0021, "Order"); a release, though, requires them: `--release`
(run by `release.yml`, step 3 of "Versions and releases") passes only when
`keys.json` lists a `primary` and a `recovery` key and every envelope passes the
checks above. The catalog's JSON files keep LF line ends on every
checkout (`.gitattributes`), since a payload is compared with its file byte for
byte. `tests/tools/catalog_update_tests.py` makes its own keys with openssl and
covers each refusal; `anvil_catalog_signature_tests` checks the readers' side
with CNG.

### The Anvil pin

`catalog/anvil.json` pins the stable Anvil release that Anvil's updater and the
Manager's "Update Anvil" install
([ADR 0026](docs/adr/0026-versioned-install-and-updates.md) point 11; the
format in [the versioned install spec](docs/spec/versioned-install-v1.md) §5).
Until the first release in the versioned layout it is
`{"schema": 1, "anvil": null}`: nothing is pinned, and nothing updates. A
release becomes what players update to only when the maintainer moves the pin;
"latest" never does. **Only the maintainer merges a pull request that changes
`anvil.json`** (`.github/CODEOWNERS`), and once `keys.json` lists a key its
signed envelope, `catalog/anvil.signed.json`, is the go-ahead for automatic
updates (`updates = auto`).

**A pin may go back.** Pinning a lower version withdraws a bad release: updaters
stop offering the newer one, and an install already on it stays on it, since an
updater never downgrades an install by itself. Players who want the older
version back install it with its Manager. Neither `--anvil-pin` nor CI refuses
a lower version; the pull request body says that the pin goes back.

The maintainer's steps, after a release is published and `mirror.yml` has
copied it (its run in the release workflow passed):

1. On a branch from `main`, pin it:

   ```powershell
   python -X utf8 -I catalog/update.py --anvil-pin 1.29.0 [--notes notes.json]
   ```

   It reads the release's assets with `gh`, downloads `anvil-windows-x64.zip`
   and `AnvilManager.exe`, writes their mirror `url`
   (`https://dl.happydwarf.dev/anvil/<version>/`), GitHub `fallback_url`,
   `size` and SHA-256, `min_loader_abi` from the package's `manifest.txt`
   (`core_min_loader_abi`), `published` from the release, and `notes`. The
   notes are what players read in "What's new", by language:
   `{"en": [...], "de": [...]}`, with `"en"` required and the other codes
   those of `src/i18n/translations/` (`fr`, `de`, `es`, `zh-Hans`, `zh-Hant`,
   `ja`, `ko`, `pl`); a missing language shows English. They come from the
   entry for the version in `plugins/anvil-overlay/whats-new.json` at the
   release's tag, so they are written once: its `notes` become `"en"` and its
   `translations.<code>` the other languages. Without such an entry (a release
   from before the file) it writes `"en"` only, from the release's
   `CHANGELOG.md` section without its links. `--notes` overrides both with a
   JSON file of that object. It verifies the pin as CI
   does before it writes anything, and refuses a pre-release or build
   metadata, the version already pinned and a package without the versioned
   layout.
2. Read the notes in the body it writes, open the pull request titled
   `chore(catalog): pin Anvil <version>` with that body, and let CI pass.
3. Once `keys.json` lists a key, sign it (`update.py --sign`, above) as the
   last commit; until then there is no envelope, and only "Update now" and
   the Manager's button use the pin (ADR 0026 point 13).
4. Merge it. Players' updaters read the pin from `main`.

The `Catalog` step (`update.py --check`) checks the form on every run, and
downloads the files only when `anvil.json` or `anvil.signed.json` differs from
the base, so that a mirror outage does not fail unrelated pull requests; the
weekly check (`--check --all`) always downloads them:

- the form, strictly: `schema` 1; `anvil` `null` or an object with `version`
  (SemVer, without a pre-release or build metadata), `tag` (`v<version>`),
  `package` and `manager` (each `url` exactly
  `https://dl.happydwarf.dev/anvil/<version>/<file>`, `fallback_url` exactly
  `https://github.com/happy-dwarf-team/anvil/releases/download/<tag>/<file>`,
  `size` from 1 byte to 256 MB, `sha256` of 64 lower-case hex digits),
  `min_loader_abi` (a positive whole number), `notes` (an object of
  languages, `"en"` required, an unknown code refused, each at most 20 lines of
  1 to 300 characters without a C0 or C1 control, DEL, U+2028 or U+2029) and
  `published` (a date); an unknown key fails;
- with a release pinned, both files are downloaded from the mirror and from
  GitHub and have the pin's size and SHA-256;
- the GitHub copies pass
  `gh attestation verify <file> --repo happy-dwarf-team/anvil --signer-workflow happy-dwarf-team/anvil/.github/workflows/release.yml --deny-self-hosted-runners --source-digest <the tag's commit> --format json`,
  and every attestation names Anvil's repository id, that commit, a
  GitHub-hosted runner and `release.yml` as its signer;
- the package holds `version.dll` and `anvil/versions/<version>/manifest.txt`
  (spec §2), whose `version` is the pin's, whose `core_min_loader_abi` is
  `min_loader_abi` and at most its `loader_abi`, and whose files are exactly
  the version folder's, sorted, with their sizes and SHA-256, `anvil_core.dll`
  among them; besides the version folder it holds only `version.dll`,
  `anvil/anvil.toml` and `anvil/plugins/README.txt` (spec §6), so no
  `anvil/versions/current.toml` and no second version folder; paths compare
  without case, as Windows unpacks them; the zip passes the plugin zip's name
  checks, at most 4096 entries and 256 MB.

`anvil.json` is signed with `trusted.json` and `plugins.json`: `--sign` writes
the three envelopes with one sequence, and a change to any of the three needs
a sequence above the base's.

### The weekly check

`.github/workflows/catalog-check.yml` runs `catalog/weekly.py` every Monday
(and on `workflow_dispatch`) with the workflow token and no secret:

- `update.py --check --all`: every pin and every listed version that is not
  withdrawn, so a repository, commit, tag or release zip that vanished or
  changed fails (the entry stays; the maintainer decides whether to withdraw,
  [catalog/REVIEW.md](catalog/REVIEW.md#withdrawals-and-blocks));
- the Workshop: for each team plugin with a Workshop item (`workshop` in
  `trusted.json`, or the link of its catalog entry), Steam's public
  `GetPublishedFileDetails` (no key, no download) gives the content id
  `hcontent_file` and `time_updated`. An update made while a successful
  `workshop-publish.yml` run of the plugin's repository was running passes.
  Without such a run, the same content id as the previous run recorded is a
  texts-only edit and passes; another content id, or no record (the first
  run), fails. A deleted, hidden or banned item fails too.

A failure comments on the open issue labelled `catalog-check`, or opens one
(and the label); a run that passes again says so there once, and the
maintainer closes the issue. The run's summary has the report. The content ids
go from run to run in the `catalog-check-state` artifact (90 days), which is
why the job reads `actions`. Run it locally without touching the issue:

```powershell
python catalog/weekly.py --state-out $env:TEMP\workshop.json --issue --dry-run
```

`tests/tools/catalog_weekly_tests.py` (in `ctest`) covers it without the
network.

## Versions and releases

Releases are automated with
[release-please](https://github.com/googleapis/release-please):

1. Each push to `main` updates a pull request titled
   `chore(main): release x.y.z`. It bumps `version.txt` and adds the
   `CHANGELOG.md` section, both computed from the Conventional Commits since
   the last release.
2. Merging that pull request tags `vX.Y.Z` and creates a **draft** GitHub
   release with the changelog section as release notes.
3. The release workflow first runs `catalog/update.py --release` on the
   released commit: `catalog/keys.json` lists a `primary` and a `recovery` key
   and every envelope verifies ("The signatures" above, ADR 0021 "Order"), since
   the release's Manager and overlay require the signed files. When one does not
   verify, no release is built and the draft stays without files.
   It then builds the tagged commit, attaches
   `anvil-windows-x64.zip`, `AnvilManager.exe`, `anvil-sdk-windows-x64.zip` and
   `SHA256SUMS.txt` with a build provenance attestation to the draft, and
   publishes it: the release is never public without its files, and nobody has
   to click. It also publishes the `anvil-sys` crate to crates.io, and
   `anvil-sdk` when its version is not there yet (only when the
   `CARGO_REGISTRY_TOKEN` repository secret exists; otherwise it warns), and asks
   anvil.happydwarf.dev and happydwarf.dev to rebuild once the release is public
   (`website.yml`, which can also be run by hand). If the build or the upload
   fails, the draft stays a draft: rerun the failed jobs, or publish it by hand
   once its files are attached.
4. Once the release is public, `mirror.yml` copies `AnvilManager.exe`,
   `anvil-windows-x64.zip` and `SHA256SUMS.txt` from it to the download mirror
   on Cloudflare R2, `https://dl.happydwarf.dev/anvil/<x.y.z>/` and
   `…/anvil/latest/` (the zip only to the version folder, where the Anvil pin
   points), for players who cannot reach GitHub Releases. It downloads the copies back
   through `dl.happydwarf.dev` and fails unless their SHA-256 matches the
   release. It needs the `R2_ACCESS_KEY_ID` and `R2_SECRET_ACCESS_KEY`
   repository secrets (an R2 token with Object Read & Write on the
   `happydwarf-dl` bucket only) and warns without them. Run it by hand with a
   tag to mirror an earlier release; `latest/` moves only for the latest one.
   A version already on the mirror is compared and never written again: the
   same bytes are left as they are, other bytes fail the job (the bucket's
   lock rules keep the version paths write-once, ADR 0021 point 10). Every
   Monday its `check` job downloads the files of every mirrored release and
   of `latest/` through `dl.happydwarf.dev` and compares them with the GitHub
   release, not with the mirror's own `SHA256SUMS.txt` (a version mirrored
   before the zip was has no zip there, which passes); a difference comments
   on the open issue labelled `mirror-check`, or opens one. It reads public
   URLs only and needs no secret.

The first version of `anvil-sdk` is published by hand, after a game test of
the Rust examples and the maintainer's explicit approval; until it is on
crates.io the workflow leaves the crate out with a warning. It depends on the
`anvil-sys` of the same release, so it goes out with or after that release:

```powershell
cargo publish -p anvil-sys -p anvil-sdk --dry-run   # what CI runs
cargo publish -p anvil-sdk                          # at the release tag, once anvil-sys is out
```

After that, the token needs `publish-update` for `anvil-sdk` too.

**What's new.** The overlay tells players what changed after an update from
`plugins/anvil-overlay/whats-new.json` (design §15), which ships in the
package. Before the release pull request is merged, a commit on `main` adds
the release's entry under the version that pull request names, newest first:
the release notes for players, at most 20 lines of at most 300 characters, and
their translations as drafts for the eight languages (`anvil_i18n_tests` checks
that the CJK fonts have their characters; `tools/i18n/cjk-fonts.py` writes the
fonts again when they do not). The same lines are the pin's `notes`
(`catalog/anvil.json`, ADR 0026). A release without an entry still shows its
notice, with a link to the release page.

`version.txt` is the only place the version is written by hand. CMake, the
`anvil.log` line and the DLL version resource all read it, and release-please
copies it to `sdk/rust/anvil-sys/Cargo.toml` and to the `anvil-sys` dependency
of `sdk/rust/anvil-sdk/Cargo.toml`. Do not edit `version.txt` or
`CHANGELOG.md` by hand; to force a specific next version, put
`Release-As: x.y.z` in the body of a commit on `main`.

## Building and testing

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Configure fetches toml++ 3.5.1 and SafetyHook 0.7.0 with Zydis 4.1.1 (and Dear ImGui and
miniz for the overlay and the Manager); see [Fetched dependencies](#fetched-dependencies). The Rust crates
(`sdk/rust/anvil-sys`, `sdk/rust/anvil-sdk`) and the Rust examples are a Cargo workspace at
the root ([design §9](docs/design/09-plugin-api.md#9-plugin-api-2)). They need Rust 1.82 or newer (CI uses
1.99.1) and the `anvil.exe` built above, which the examples' `build.rs` runs:

```powershell
$env:ANVIL = "$PWD\build\Release\anvil.exe"
cargo build --workspace
cargo test --workspace
```

[docs/design.md §16](docs/design/16-tooling.md#16-tooling-for-authors) describes `anvil.exe`'s checks,
the instruction-boundary rule and the `symbols.lock` format.

A change that touches game memory or the loader should also be tried on a copy
of the game; say in the pull request what was and was not tested.

### Writing a test

The unit tests use [Catch2](https://github.com/catchorg/Catch2) 3, fetched for the
test programs only (`anvil_catch_test` in `CMakeLists.txt`). A case is a
`TEST_CASE("what it shows", "[program]")` with `CHECK` (a failure is reported and
the case goes on) and `REQUIRE` (the case stops); `SKIP("why")` marks a case this
machine cannot run, and `ctest` shows its program as skipped (`SKIP_RETURN_CODE 4`).
`tests/catch_main.cpp` is every program's `main`: the paths a CMake test passes come
first (`anvil_test::argv()`), Catch2's options and test names after them, after `--`
when a name comes next:

```powershell
build/Release/anvil_tests.exe build/Release/version.dll -- "manifest v2: all keys"
```

Cases that share what one function builds (a plugin loaded into a fake game, a
started session) are a sequence (`tests/sequence.hpp`): a coroutine that runs its
setup and its cases once, in their written order, and stops at each case's
`co_yield "name"`; each case is a `TEST_CASE` that steps it. A new case on a loaded
plugin goes into its sequence; a case that needs nothing shared is a plain
`TEST_CASE`. The anvil-game tests are split by area in `tests/anvil_game/`, with
the stand-ins of eu4.exe in its headers.

`anvil_parser_fuzz` (in `ctest`) feeds generated and mutated modder files to the
readers that take them: anvil-map's map mode files, the loader's `.mod`
descriptors and `dlc_load.json` against what the generator wrote, and the
`anvil.toml` list edits read back. It prints each failing input. A change to one of those readers
also runs it longer, on other seeds:
`$env:ANVIL_FUZZ_ITERATIONS = 50000; $env:ANVIL_FUZZ_SEED = 7; build/Release/anvil_parser_fuzz.exe`.

A change to stubs, chains or the core start-up also runs the microbenchmarks
(design §17). CI runs them and fails when a case is more than 20% slower than
`bench/baseline-ci.json` on the same runner CPU:

```powershell
build/Release/anvil_bench.exe --out bench-1.json
bench/check-regression.ps1 -Result bench-1.json
```

Binding numbers come from the lab machine: `bench/run-lab.ps1`.

A change that adds memory per change or to the core start-up also measures the
memory budgets (design §17). CI only runs this; it does not gate on the bytes:

```powershell
build/Release/anvil_bench.exe --memory --out bench-memory.json
bench/run-lab.ps1 -Memory   # exit 1 over a budget
```

### Fetched dependencies

Each `FetchContent_Declare` that clones a repository pins a commit, with its release tag in a
comment (`GIT_TAG <40 hex digits> # v3.4.0`), since what it builds ends up in the attested
`version.dll`; Zydis is declared in the root `CMakeLists.txt` before SafetyHook, so its pin
wins over SafetyHook's tag. Dependabot does not read CMake files:
`.github/workflows/deps-check.yml` runs `tools/deps-check.py` monthly, fails when a tag no
longer points to its pin, and comments on the open issue labelled `deps-check` (or opens one)
when a newer release exists. An update is a `build` pull request that moves the commit and the
comment together. Locally:

```powershell
python tools/deps-check.py   # exit 1: a pin failed, 2: an update is available
```

## Texts for players and translations

The overlay and the Manager show their texts in the player's language (design
§15). A text the player reads goes through `tr("…")`, or `trf("… {0} …", {arg})`
when it has arguments (`src/i18n/translate.hpp`); a count goes through
`trn("{0} setting|{0} settings", n)`, whose translation holds as many forms as
the language has (three in Polish, one in Chinese, Japanese and Korean); a
text picked from several (a ternary, a table) is marked with `N_("…")` where
it is written. Build
sentences whole, with placeholders, rather than from pieces, since word order
differs between languages. `anvil.log`, `anvil check` and the benchmark
reports stay English.

A reason the core gives (why a plugin is skipped or failed) is a message by
code: add the code and its English words to `src/i18n/message.cpp` and build
it with `i18n::Message("code", {args})`.

A pull request that adds or changes a text changes only the English, in the
source. Until a language has the new words, the player reads them in English:
the overlay and the Manager fall back to the English text at run time, so a
feature never waits for its translations.

The translations are data, one file per language in `src/i18n/translations/`
(`fr`, `de`, `es`, `zh-Hans`, `zh-Hant`, `ja`, `ko`, `pl`), in the format of a
plugin translation with a review status per entry:

```toml
status = "draft"                                   # the status of every plain entry
[text]
"Cancel" = "Annuler"                               # a draft, like the file
"Close" = { text = "Fermer", status = "checked" }  # a native speaker checked it
```

The key is the English text exactly as the source marks it; a changed English
text is a new key, and the old entry becomes stale. At build time
`anvil_i18n_gen` compiles each file into a table of `anvil_i18n`, so the
binaries carry their translations and read no file. A file that does not parse
stops the build at its line. `anvil_i18n_tests` (in `ctest`) lists per
language the texts that are missing and the entries no source uses any more
(stale), without failing; it fails on a translation whose placeholders or
plural forms differ, on a character the fonts do not have, and on a Chinese,
Japanese or Korean catalog that leaves out a text French, German, Spanish and
Polish all translate (so a translation is not left out to dodge the fonts).
`build/Release/anvil_i18n_tests.exe --report` prints the same per language as
Markdown (CI puts it in the job summary), and `--keys` prints every text a
catalog needs.

Translating goes with the feature or in a later pull request of its own: add
the missing entries, remove the stale ones, and write a new
or changed entry as a draft (in a `checked` file, with `status = "draft"` of
its own). A native speaker who reviews entries marks them `checked`; the
pull request lists the Polish entries for the maintainer's review. A Chinese,
Japanese or Korean character that is new to its file also needs the fonts
written again (`src/i18n/fonts/README.md`). To see a language without changing
EU4's settings, start the game or the Manager with `ANVIL_LANGUAGE` set to
`en`, `fr`, `de`, `es`, `zh-Hans`, `zh-Hant`, `ja`, `ko` or `pl`.

The standard plugins' own texts (the `description` in `plugin.toml` and the
setting texts in `settings.toml`) are not in those catalogs: each plugin has
its plugin translations, `plugins/<id>/translations/<code>.toml` (design
§5.4, ADR 0010), and the catalog's `summary` and `note` have `translations`
in `catalog/plugins.json`. A pull request that adds or changes such a text
changes all eight files, or all eight languages of the entry, in the same
commit: `anvil check plugins/<id> --complete-translations` (in `ctest`) and
`python catalog/update.py --check` name what is missing or no longer matches.
The agent drafts them; the pull request lists the new Polish texts for the
maintainer's review, and a file of another language that was `checked` goes
back to `status = "draft"` when its entries change. These texts, and the words
of the panels (`plugins/<id>/src/texts.cpp`), are drawn with the same fonts:
`anvil_i18n_tests` fails on a character of theirs that the fonts do not have,
and on a plugin with a `src/texts.cpp` that the test does not link.

## Benchmark receiver

`services/bench-receiver/` is the Cloudflare Worker that takes the start-up
benchmark reports (spec section 9). Its README covers the code, deployment and
reading reports. CI runs its tests in the `bench-receiver` workflow, without a
Cloudflare secret; locally, with Node.js 22 or newer:

```powershell
cd services/bench-receiver
npm ci
npm test
npm run check
```

The report format's JSON Schema in `services/bench-receiver/schemas/` is the
contract between the Manager and the receiver: one pull request changes both,
and the Manager's tests validate their reports against it.

### A release that changes the report format

A release whose Manager sends a new report format, or the release that first
sends format 1 (Anvil 1.5), is merged only after these steps:

1. The pull request that changes the Manager's report also adds the format's
   schema, example, checks, views and tests to `services/bench-receiver/`
   (its README, "Report formats"), and is merged on `main`.
2. A maintainer applies the new migrations and deploys the receiver from
   `main` (README, "Deployment").
3. A test report of the new format is sent to
   `https://bench.happydwarf.dev/reports` and answered 201, then deleted by
   hand.
4. `docs/benchmark-privacy.md` says what the new format adds, its copy on
   the website (the Manager's privacy link,
   `https://anvil.happydwarf.dev/docs/benchmark-privacy/`, from
   `anvil-website`) says the same, and `privacy@happydwarf.dev` still
   forwards mail.
5. The release pull request is merged.

Old formats stay accepted; retiring one is a change of its own.
