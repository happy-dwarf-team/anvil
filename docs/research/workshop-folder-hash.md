# Workshop folder hashes against the release zips

Research note for [issue #638](https://github.com/happy-dwarf-team/anvil/issues/638), on the
map [#635](https://github.com/happy-dwarf-team/anvil/issues/635) (a trusted plugin list and
source attestation). Researched 2026-12-01 against the team's four plugins on the Steam
Workshop: Bellows 2.2.0, Tongs 0.37.0, Hamweard 1.7.1 and Mei 0.9.1, the versions
`catalog/plugins.json` pins and the Workshop serves on that date. The game was not run and
no file in the Workshop or game folders was changed.

The note keeps three kinds of statement apart: **verified** (observed, with its source),
**inferred** (reasoning from what was observed) and **open** (only a test or a decision
settles it).

## Short answer

- **Same folder, same hash (verified).** For all four plugins the folder hash of
  `<mod>/anvil/<id>/` in the installed Workshop item equals the folder hash of the `<id>/`
  folder in the release zip, computed by the rules of design §14.1. Anvil's own
  implementation (`anvil check --game`) gives the same four hashes. The Workshop upload
  adds `descriptor.mod` and `thumbnail.png` at the mod root, and Mei's font atlases under
  `gfx/fonts/mei/`; all of those are outside `anvil/<id>/` and so outside the hash. The
  zips' own top-level `SHA256SUMS.txt` stays out of the mod.
- **CI can compute it from the zip alone (verified for these zips).** The plugin folder is
  the folder of the shallowest `plugin.toml`, which `catalog/update.py` already finds. Its
  file entries give paths, sizes and bytes; zip directory entries are empty folders, which
  do not count. A script needs to apply §14.1's ASCII-only lower-casing, byte order sort,
  case-collision check and limits, and should refuse what the zip could hold but a folder
  could not (backslashes, links, non-UTF-8 names), plus names that the Workshop upload
  leaves out (`.git*`, `*.vdf`, `workshop.toml`).
- **Timing (verified).** Since 10 November 2026 every one of the 28 releases reached the
  Workshop through CI, a median of 1.5 minutes and at most 24 minutes after the GitHub
  release was published. The gap is the approval of the `steam-workshop` environment.
  Earlier gaps were up to 11.7 hours, and one release (Mei 0.5.0) never reached the
  Workshop.
- **A Workshop item can hold a version that no release has (verified).** The CI path cannot
  produce one, because it uploads the release's own zip. But the item's owner can upload
  any folder from a PC (`pdx-ws init` or `pdx-ws publish --mode client`), and that has
  happened: Hamweard's item was created as "Version 0.0.0" (no such release), Mei's first
  upload came before its first release, Mei 0.2.0 and 0.3.0 reached the Workshop while
  their CI runs were cancelled, and on 15 November 2026 Mei's item got new content nine
  minutes after a CI run that changed nothing. The current content of all four items
  matches a release.

## Method

1. Read the release and Workshop workflows of the four plugins and the published-copy rules
   of `paradox-workshop-publish` (sources below).
2. Downloaded the release assets of the four pinned versions with `gh release download`
   into an empty scratch folder. The zip sizes match `catalog/plugins.json` (Bellows
   1410324, Tongs 810542, Hamweard 246018 bytes).
3. Hashed, with a short Python script that follows §14.1 (appendix), the `<id>/` folder in
   each zip and `anvil/<id>/` in each installed Workshop item (Steam's
   `workshop/content/236850/<item>/`, read only).
4. Cross-checked the Workshop side with Anvil's own code: `anvil check --game` (Anvil
   1.23.0) on a scratch game folder, with a scratch user folder whose `dlc_load.json`
   enables the four Workshop items. It reports each mod plugin's `hash` (from
   `hash_plugin_folder`, `src/core/plugin_hash.cpp`). The hash rule has not changed since
   (`src/core/plugin_hash.cpp` line 166 on `main` builds the same line).
5. Took release times from `gh release list`, Workshop publish runs from `gh run list
   --workflow workshop-publish.yml`, and Workshop update times from Steam's public
   `ISteamRemoteStorage/GetPublishedFileDetails` (`time_updated`) and each item's public
   change history page (one entry per content change, with its Unix time).

## 1. Does the Workshop item carry exactly the zip's plugin folder?

### Verified: the hashes

| Plugin | Version | Files | Bytes | Folder hash (zip `<id>/` = Workshop `anvil/<id>/`) |
| --- | --- | ---: | ---: | --- |
| Bellows | 2.2.0 | 22 | 5023412 | `25d1a96b25596990b241053a27cef9dff48d05fd35b3abbd491979b1cc637950` |
| Tongs | 0.37.0 | 15 | 1878328 | `642ba0506ced9c19ea37d5b9df63e4346e0f0a7f344a729c8b2f460a7526d865` |
| Hamweard | 1.7.1 | 12 | 555697 | `b1f5eb76e2a18cfed5c178355f6f00d763c58cfc8a2111e6dd927c44bac65de5` |
| Mei | 0.9.1 | 15 | 3096652 | `2ecafd0c1245ebc0cf116ed5c590a9cd346a47c6b91c7ebdc75317b1d38f3a60` |

- In each row the script gave the same hash for the zip and for the Workshop folder, and
  `anvil check --game` gave the same hash for the Workshop folder (state `pending`, since
  the scratch install had no approvals).
- The same files, sizes and bytes: the hashed lines are equal, so every relative path, size
  and file SHA-256 is. Translations, `LICENSE`, the `third-party/` notices, Bellows'
  `profiles/`, Tongs' `include/` headers and `settings.toml` are all in both.
- Hamweard also attaches `hamweard-workshop.zip` (a ready mod folder); its
  `hamweard/anvil/hamweard/` has the same folder hash.
- Mei's `gfx/fonts/mei/` on the Workshop (11 files, 75531409 bytes) equals the contents of
  `mei-fonts.zip` file for file. It is not part of the folder hash (below).

### Verified: what the upload adds, drops or changes

How the Workshop copy is built (all four repositories, `.github/workflows/`):

- `release.yml` builds the zip in `build.yml` and uploads it with `SHA256SUMS.txt` to the
  release (Bellows `release.yml` line 86, Tongs line 88, Hamweard line 94, Mei line 96).
- `workshop-publish.yml` runs on `release: published` (Bellows line 24, Tongs 26, Hamweard
  27, Mei 26), downloads that release's zip (Bellows line 70, Tongs 72, Hamweard 76, Mei
  71), verifies its build attestation with `gh attestation verify --signer-workflow
  .../release.yml`, replaces `workshop/anvil/` and puts the zip's `<id>/` folder at
  `workshop/anvil/<id>/` (Bellows lines 83–87, Tongs 85–89, Mei 86–89; Hamweard unzips the
  whole zip into `workshop/anvil/`, line 90, and its zip holds only `hamweard/`). It then
  calls `happy-dwarf-team/paradox-workshop-publish` v1.0.0 in `steamcmd` mode.
- `paradox-workshop-publish` uploads a temporary copy of `workshop/` that leaves out
  `.git*`, `.github/`, `workshop.toml` and `*.vdf` at any depth plus the configured
  `exclude` globs, and changes only `descriptor.mod` (drops `path`, `archive`, `user_dir`,
  adds `remote_file_id`) (`paradox-workshop-publish` `docs/spec/v1.md` §6, line 147;
  `docs/guide/workshop-toml.md`, "The published copy"). Each plugin's `workshop.toml`
  excludes only `description.md` at the mod root (Mei also `description.*.md`).

So, against the zip's plugin folder:

| Item | Effect on `anvil/<id>/` |
| --- | --- |
| `SHA256SUMS.txt` inside the zip (Bellows, Tongs, Mei: top level, next to `<id>/`) | Left out of the mod (`workshop-publish.yml` comment, e.g. Bellows lines 81–82). Never in `<id>/`, so never in either hash. |
| `descriptor.mod`, `thumbnail.png` | Mod root, outside `anvil/<id>/`. `descriptor.mod` changes on upload; the folder hash does not see it. |
| Mei's fonts (`mei-fonts.zip`) | Unpacked to `gfx/fonts/mei/` (Mei `workshop-publish.yml` line 91), outside `anvil/mei/`. |
| Translations, licences, headers, profiles | In `<id>/` in the zip and unchanged on the Workshop. |
| Built-in excludes `.git*`, `*.vdf`, `workshop.toml` | Would drop such a file from `anvil/<id>/` on the Workshop only. No team plugin has one today. |

Steam itself did not change a byte of any of the 64 plugin files and 11 font files compared,
which agrees with experiment E2 of design §14 ("delivered the DLL byte-identical").

### Inferred

- **Mei's fonts are not approved.** The prompt's hash covers `anvil/mei/` only. The atlases
  in `gfx/fonts/mei/` are game data the game reads, not native code, and the folder hash
  never claimed to cover a mod's other folders. A trusted list keyed on folder hashes
  therefore trusts the native part of a mod, not the mod. Worth one sentence in the spec.
- **Steam's update is incremental** (the installed files keep older modification times
  where a file did not change), yet the installed folders held exactly the release's file
  set, with no file left over from an earlier version. One observation per item, not a
  guarantee.

## 2. Can CI compute the folder hash from the release zip alone?

### Verified

- §14.1 (design.md lines 677–680) needs, for every file below the plugin folder, its
  relative path, size and SHA-256. A zip entry gives all three without unpacking.
- The plugin folder in the zip is the folder of the shallowest `plugin.toml`; the Manager
  finds it that way (`tools/manager/src/plugin_zip.cpp`, `check_plugin_zip`) and so does
  `catalog/update.py` (`manifest_of`, line 71, `root = …`). In the four zips it is `<id>/`,
  the folder the Workshop workflows move to `anvil/<id>/`.
- Entry names in all four zips use `/` (built by `Compress-Archive` in PowerShell 7 for
  Bellows, Tongs and Mei, `build.yml` lines 123 / 119 / 136, and by .NET
  `ZipFile.CreateFromDirectory` for Hamweard, `build.yml` line 80). All names are ASCII.
  No entry is a link (all were written by Windows, `create_system` 0).
- Tongs' zip has a directory entry `tongs/include/`; directory entries carry no file and
  §14.1 ignores empty folders, so skipping them gives the Workshop's hash.
- Case: `LICENSE` hashes as `license` on both sides (`plugin_hash.cpp` lines 56–58 lower
  only `A`–`Z`).
- The script in the appendix, run on the zips, gave the same hashes as Anvil on the
  installed folders (section 1).

### What a CI script must do to match Anvil

| §14.1 rule | Folder on disk (`plugin_hash.cpp`) | Zip in CI |
| --- | --- | --- |
| Which files | Every file below `<mod>/anvil/<id>/` (lines 70–100) | Every non-directory entry whose name starts with the plugin root (the shallowest `plugin.toml`'s folder) |
| Path | Relative, `/`, UTF-8 (line 56) | Entry name minus the root. Refuse `\` in a name, and a non-ASCII name without the zip's UTF-8 flag (Python decodes such names as CP437, an unzip tool may not). |
| Case | `A`–`Z` lowered, nothing else (line 58) | The same: not `str.lower()`, which also lowers non-ASCII letters |
| Order | Byte order of the lowered UTF-8 paths (`std::sort` on `std::string`, line 122) | Sort by the UTF-8 bytes |
| Two paths equal after lowering | Error (line 126) | Error |
| Size | Bytes read (decimal) | Length of the entry's uncompressed data (not the header's claim) |
| Empty folders | Not seen | Directory entries skipped |
| Links | Error (lines 84, 114) | Refuse entries with a Unix symlink mode |
| Limits | 4096 files, 256 MB (`plugin_hash.hpp` lines 13–14) | The same, or the entry fails to load anyway |
| Line | `path \0 size \0 sha256 \n` (line 166) | The same |

Two things a zip-based hash cannot see by itself:

- **The Workshop's built-in excludes.** A file named `.gitattributes`, `foo.vdf` or
  `workshop.toml` inside `<id>/` would be in the zip's hash but not on the Workshop. CI
  should refuse such names in a plugin folder rather than imitate the exclude list.
- **A zip whose plugin folder is not `<id>/` at the top.** The Workshop workflows of
  Bellows, Tongs and Mei hard-code `<id>/`; Hamweard unzips everything into `anvil/`. A zip
  with the plugin deeper would install under another path. Requiring the root to be
  exactly `<id>/` (the `id` of its `plugin.toml`) keeps the two in step.

### Inferred

- `catalog/update.py pin` already downloads the zip and finds the root (lines 146–159). It
  can add the folder hash to the same entry, and `--check` can recompute it, with no
  download beyond today's. Whether it lives in `plugins.json` or in the planned
  `catalog/trusted.json` is the map's decision.
- **Untested:** zero-byte files and non-ASCII names through Steam. No team plugin has
  either; a test upload would settle whether Steam keeps them.

## 3. How far apart do a GitHub release and its Workshop update land?

### Verified: the pipeline

- Tongs, Hamweard and Mei publish the draft release from `release.yml` as soon as the zip is
  attached; Bellows leaves the draft for the maintainer to publish
  (Bellows `release.yml` lines 3–8; Tongs lines 7–9).
- Publishing the release starts `workshop-publish.yml`, which waits for the
  `steam-workshop` environment. In all four repositories that environment has required
  reviewers and allows only the branch `main` and tags `v*` (GitHub API
  `repos/<repo>/environments/steam-workshop`, read 2026-12-01).
- Steam's `time_updated` of each item is within seconds of the end of the release's
  publish run (for example Bellows 2.2.0: run ended 15:07:22 UTC, `time_updated` 15:07:18
  UTC on 22 November 2026).

### Verified: measured gaps (release published → Workshop run finished)

| Window | Releases published by CI | Median | Largest |
| --- | ---: | ---: | --- |
| Since 2026-11-10 | 28 | 1.5 min | 24 min (Mei 0.9.0); then 16 min (Tongs 0.36.0), 13 min (Tongs 0.37.0) |
| All CI publishes (from 2026-10-21) | 76 | 1.8 min | 703 min (Tongs 0.25.1); 236 min (Bellows 1.5.0, Tongs 0.28.0); 135 min (Tongs 0.18.0) |

Releases that never reached the Workshop through CI:

- Bellows up to 0.8.0 and Tongs up to 0.15.0: released before their items existed.
- Mei 0.1.0, 0.2.0, 0.3.0: runs cancelled; 0.5.0: run failed (`Failed to update workshop
  item (Access Denied)`, run 42685218012). Mei's next Workshop change note, for 0.7.0, says
  that on the Workshop it follows 0.4.0. There is no Mei 0.6.0 release.

A player's Steam client downloads an update on its own schedule; that last step is not
measured here.

### Verified: Workshop content that no release made

Steam records a change-history entry only when the item's content changes (a publish with
unchanged content logs "No content change detected" and records no note;
`paradox-workshop-publish` `docs/spec/v1.md` line 223). Entries that no CI run explains:

| Item | Entry (UTC) | What the history and runs show |
| --- | --- | --- |
| Bellows | 2026-10-20 23:07 "Version 0.8.0" | Item creation, 21 h after release 0.8.0, before the Workshop workflow existed. |
| Bellows | 2026-10-21 00:16, 01:06, 02:26, 03:36 "Workshop page: …" | No matching run (the only run that night, 0.9.0, ended 03:35). |
| Tongs | 2026-10-25 03:15 "First Workshop release of Tongs 0.15.0" | Item creation; release 0.15.0 had no publish run. |
| Hamweard | 2026-11-02 22:14 "Version 0.0.0" | Item creation. There is no release 0.0.0; 1.0.0 was published at 22:25. |
| Mei | 2026-11-02 23:30 "First upload of Mei 0.1.0 before its release" | Item creation; release 0.1.0 was created at 23:40 and published 01:15 the next day. |
| Mei | 2026-11-03 03:37 (0.2.0), 2026-11-04 16:49 (0.3.0) | The release runs were cancelled (03:35:14, 16:52:38). |
| Mei | 2026-11-15 13:05 "Updated the Workshop page." | The CI run of that morning ended 12:56 with "No content change detected" (run 43706589089). New content came from outside CI nine minutes later. |

`pdx-ws init` and `pdx-ws publish --mode client` set the item's content from the local
mod folder (`paradox-workshop-publish` `docs/spec/v1.md` §10, lines 234–237), and items
are created that way (§5, line 56). Mei needs client mode for its Chinese titles and
descriptions (Mei `README.md`, "Steam Workshop"; `workshop.toml`). In a maintainer's
checkout on 2026-12-01, the git-ignored `workshop/anvil/mei/` (what a client-mode publish
would upload) held 7 files with a folder hash other than release 0.9.1's.

### Inferred

- Through CI, a Workshop update can only carry a released, attested zip's plugin folder:
  the workflow takes nothing else and checks the descriptor's version against the tag
  (e.g. Bellows `workshop-publish.yml` lines 60–66). A `workflow_dispatch` run re-publishes
  an existing release with `main`'s `workshop/` page files; the plugin folder is still the
  release's.
- Outside CI, nothing binds an upload to a release. The current content of all four items
  matches a release, but content between 2026-10-20 and 2026-11-16 (Mei) cannot be
  checked any more: Steam serves only the current manifest.
- **For the trusted list:** a hash written from the release zip will match every CI
  publish. A hand upload gets a hash that is on no list, so players see the normal prompt:
  the list fails safe. Mei's skipped 0.5.0 only leaves an entry nobody meets.
- **Ordering:** the Workshop update lands minutes after the release, while a list entry
  lands only after a `chore(catalog)` pull request is merged on `main`. Between the two,
  players get the prompt. The `steam-workshop` approval is a natural point to merge the
  catalog pull request first. (`gh release view` sees a draft by its tag, so the entry
  could even be written from the draft; `update.py` today pins the latest published
  release.)
- **Release assets are mutable.** `release.yml` uploads with `--clobber`, and none of the
  four repositories has immutable releases enabled (`repos/<repo>/immutable-releases`:
  `enabled: false`). A re-run could replace a zip after its hash was listed; the catalog's
  zip SHA-256 already detects that, and the folder hash pins the content regardless.

## Open

- Whether the team stops hand uploads of content (client mode only for the item's texts
  and tags, from a folder rebuilt from the release), or accepts that they produce unlisted
  hashes.
- Whether the spec says that a folder hash covers `anvil/<id>/` only, so a listed plugin's
  mod can still change its other folders (Mei's fonts) without a new approval.
- Zero-byte files and non-ASCII file names through a Steam upload (untested).

## Appendix: §14.1 from a zip, in Python

```python
import hashlib, zipfile

def lower_ascii(s: str) -> str:
    return "".join(chr(ord(c) + 32) if "A" <= c <= "Z" else c for c in s)

def folder_hash_from_zip(path: str, root: str) -> str:
    """root: the plugin folder in the zip, with a trailing '/', e.g. 'bellows/'."""
    lines = []
    with zipfile.ZipFile(path) as z:
        for info in z.infolist():
            if "\\" in info.filename:
                raise ValueError(f"backslash in {info.filename!r}")
            if info.is_dir() or not info.filename.startswith(root):
                continue
            data = z.read(info)
            lines.append((lower_ascii(info.filename[len(root):]), len(data),
                          hashlib.sha256(data).hexdigest()))
    lines.sort(key=lambda line: line[0].encode("utf-8"))
    for a, b in zip(lines, lines[1:]):
        if a[0] == b[0]:
            raise ValueError(f"two files differ only in case: {a[0]}")
    h = hashlib.sha256()
    for rel, size, sha in lines:
        h.update(rel.encode("utf-8") + b"\0" + str(size).encode() + b"\0" + sha.encode() + b"\n")
    return h.hexdigest()
```

A production version adds the 4096-file and 256 MB limits, refuses symlink entries,
non-UTF-8 non-ASCII names and the Workshop's excluded names, and checks that `root` is
`<id>/` for the `id` in its `plugin.toml`.

## Sources

- Anvil (`main`, 2026-12-01): `docs/design.md` §14 and §14.1 (lines 640–680);
  `src/core/plugin_hash.cpp`; `src/core/plugin_hash.hpp`; `catalog/update.py`;
  `catalog/plugins.json`; `tools/manager/src/plugin_zip.cpp`.
- Bellows, Tongs, Hamweard, Mei (`main`, 2026-12-01): `.github/workflows/build.yml`,
  `release.yml`, `workshop-publish.yml`; `workshop.toml`; Mei `README.md`, "Steam Workshop".
- paradox-workshop-publish (`main`, 2026-12-01): `docs/spec/v1.md` §5, §6, §9, §10;
  `docs/guide/workshop-toml.md`; `action.yml`.
- GitHub releases: bellows v2.2.0, tongs v0.37.0, hamweard v1.7.1, mei v0.9.1 (assets
  downloaded 2026-12-01), and the release lists of all four repositories.
- GitHub Actions: `workshop-publish.yml` run lists of all four repositories; Mei runs
  42685218012 and 43706589089.
- Steam: `ISteamRemoteStorage/GetPublishedFileDetails` for items 3823747170, 3826695093,
  3832650792 and 3832685486, and their public change-history pages, read 2026-12-01.
