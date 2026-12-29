# Versioned install, version 1: files and formats

The formats [ADR 0026](../adr/0026-versioned-install-and-updates.md) relies on. The loader, the core, `anvil_update`,
the Manager, `anvil check`, the release workflow and `catalog/update.py` all read and write them as this page says.
Paths are relative to the game folder `<EU4>`. Text files are UTF-8 without a BOM, with LF or CRLF line ends.

## 1. Layout

| Path | What | Written by |
| --- | --- | --- |
| `version.dll` | The loader | The install plan; the updater (§6) |
| `anvil/versions/<v>/` | One version folder: `anvil_core.dll`, `anvil-crash.exe`, `plugins/<id>/` for each standard plugin, `docs/`, `manifest.txt` | The install plan; the updater |
| `anvil/versions/current.toml` | Which version starts (§3) | The install plan; the updater; the loader (rollback); the core (clearing `pending`) |
| `anvil/versions/<v>.staging/` | A version being unpacked; never loaded | The updater |
| `anvil/plugins/` | The player's plugins and catalog plugins, as before | Unchanged |
| `anvil/plugins/.staged/<id>/` | A catalog plugin's update, swapped in at the next start (§7) | The updater |
| `anvil/anvil.toml`, `anvil/data/`, `anvil/crashes/`, `anvil/anvil.log` | Shared by every version, as before | Unchanged |

`<v>` is the release's SemVer as in `version.txt` (`1.29.0`, `1.29.0-rc.1`). It never contains `/`, `\`, `..` or a
character outside `[0-9A-Za-z.+-]`. A folder name outside that set is ignored.

## 2. `manifest.txt` (in each version folder)

The release build writes it when it installs the `anvil` component. Lines, in this order:

```
anvil-manifest 1
version 1.29.0
loader_abi 1
core_min_loader_abi 1
file <sha256, 64 lower-case hex> <size in bytes> <path relative to the version folder, forward slashes>
file ...
```

- Every file of the version folder except `manifest.txt` is listed once. Paths are sorted bytewise and contain no `..`,
  no leading `/` and no drive.
- `version` equals the folder's name.
- **At staging** (§6) the updater checks every file's size and SHA-256, refuses a folder with a file that is not
  listed, and only then renames `<v>.staging` to `<v>`.
- **At every start** the loader checks that each listed file exists with its listed size, and that the SHA-256 of
  `anvil_core.dll` matches. Hashing everything at each start is not done: whoever can write the version folder can
  write `version.dll` too, so a full hash adds start-up time without protection. The staging check is the one that
  catches a broken download or unpack.

## 3. `current.toml`

```toml
schema = 1
current = "1.29.0"
previous = "1.28.3"      # optional: the version to roll back to
pending = true           # optional, default false: `current` has not reached the main menu yet
pending_starts = 0       # starts of `current` begun while pending
rolled_back_from = ""    # optional: set by a rollback, kept until a newer version or "Try again"
```

- Only these keys, each on one line as `key = value`, values a quoted string, `true`/`false` or a decimal integer.
  `#` starts a comment. The loader reads it with a parser of its own (no TOML library in the loader). A file with an
  unknown `schema`, a missing `current`, or a line it cannot read counts as missing.
- **Written atomically.** The new text goes to `current.toml.tmp` in the same folder, then
  `MoveFileExW(tmp, current.toml, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`.
- **A switch** (install or update) writes `current = <new>`, `previous = <old>` (when there was one),
  `pending = true`, `pending_starts = 0`.
- **The loader**, at a start of a pending version:
  1. adds 1 to `pending_starts` before loading the core;
  2. when the result would exceed 2 (two starts began and neither reached the menu) and `previous` is a usable
     version, writes `current = <previous>`, removes `previous`, `pending = false`, `pending_starts = 0`,
     `rolled_back_from = <the failed version>`, and loads `previous`.
- **The loader, when the team withdrew `current`** (§8, `anvil-withdrawn.txt`): when `previous` is not withdrawn and
  passes the start's check, it goes back to it as after two failed starts (step 2 above), pending or not, and logs
  why. Otherwise `current` stays and the log says why. Where it cannot write `current.toml` (a folder only an
  administrator can write), `previous` starts for that start only, and the next start chooses it again.
- **A failed start, here,** is a start that began and did not reach the main menu, whatever the reason: a crash, a
  hang ended from outside, or the player closing the game before the menu. This rule is coarser than the start
  journal's (design §10), because the loader decides before the core and its journal are loaded.
- **The core** writes `pending = false` and `pending_starts = 0` when the start reaches `menu` (`anvil-game.ready`).
- **A withdrawn version** is not tried again ("Try again") and not gone back to by hand: `anvil_update` refuses both
  while `anvil-withdrawn.txt` lists it, and the overlay and the Manager do not offer them.
- **`rolled_back_from`** stays until a switch installs a newer version than it (§6), or until "Try again"
  (`anvil-update`'s `retry_rolled_back`) names it as `current` again, which writes the file without it. Until
  then retention keeps that folder and "Try again" stays possible. The overlay's notice of the rollback reads
  it and keeps its own record that it was shown; nothing clears it for the notice.
- **Going back by hand** (the Manager's "Go back to <previous>", `anvil_update`'s `go_back`) writes
  `current = <previous>`, `previous = <the version left>`, `pending = false` (that version started here before),
  `pending_starts = 0`, without `rolled_back_from`, and records the version left as `declined` (§8).
- **No `current.toml`.** The loader falls back to the highest usable version folder; failing that, it writes
  `anvil.log` and the game starts without Anvil.

## 4. The loader ABI

```c
#define ANVIL_LOADER_ABI 1
typedef struct anvil_loader_info {
    uint32_t size;                 /* sizeof(anvil_loader_info) as the loader knows it */
    uint32_t loader_abi;           /* ANVIL_LOADER_ABI of the loader */
    const char* loader_version;    /* the loader's own version, "1.29.0" */
    const wchar_t* game_dir;       /* <EU4>, no trailing separator */
    const wchar_t* version_dir;    /* <EU4>\anvil\versions\<v> */
    const char* version;           /* <v> */
    uint32_t pending;              /* 1: this is a pending version's start (§3) */
    uint32_t rolled_back;          /* 1: the loader rolled back at this start */
    const char* rolled_back_from;  /* the failed version, or "" */
    const char* loader_log;        /* what the loader decided, lines separated by '\n'; "" when nothing */
} anvil_loader_info;

/* Exported by anvil_core.dll. Called once, on the game's main thread at its entry point, outside the loader lock.
   Returns 0 when it started; anything else and the loader leaves the core loaded but inert. */
int __cdecl anvil_core_start(const anvil_loader_info* info);
```

- The struct only grows; the core reads a field only when `size` covers it.
- The loader writes no log of its own while a core starts: the core writes `loader_log`'s lines to `anvil.log`
  at its start, each prefixed `loader: `.
- `anvil_core.dll` exports `anvil_core_min_loader_abi` (a `uint32_t`). The loader reads it with `GetProcAddress`
  before calling `anvil_core_start` and refuses the core when its own ABI is lower.
- The core's `DllMain` handles thread attach, the thread guarantee and process detach, which `version.dll`'s
  `DllMain` handles today.

## 5. The pin, `catalog/anvil.json`

```json
{
  "schema": 1,
  "anvil": {
    "version": "1.29.0",
    "tag": "v1.29.0",
    "package": {
      "url": "https://dl.happydwarf.dev/anvil/1.29.0/anvil-windows-x64.zip",
      "fallback_url": "https://github.com/happy-dwarf-team/anvil/releases/download/v1.29.0/anvil-windows-x64.zip",
      "size": 12345678,
      "sha256": "…64 lower-case hex…"
    },
    "manager": {
      "url": "https://dl.happydwarf.dev/anvil/1.29.0/AnvilManager.exe",
      "fallback_url": "https://github.com/happy-dwarf-team/anvil/releases/download/v1.29.0/AnvilManager.exe",
      "size": 23456789,
      "sha256": "…"
    },
    "min_loader_abi": 1,
    "notes": {"en": ["One line for players.", "Another."], "de": ["Eine Zeile für Spieler."]},
    "published": "2026-12-08"
  }
}
```

- **Stable only.** `version` is a stable release: no pre-release and no build metadata.
- **No pin.** `"anvil": null` pins nothing: no update is offered. It is the file's state until the first release in
  this layout.
- **Hosts.** `url` is exactly `https://dl.happydwarf.dev/anvil/<version>/<file>`, and `fallback_url` exactly
  `https://github.com/happy-dwarf-team/anvil/releases/download/<tag>/<file>`, with `<file>` the release asset's name
  (`anvil-windows-x64.zip`, `AnvilManager.exe`). Anything else does not validate.
- **Sizes.** At least 1 byte, at most 256 MB. `sha256` is 64 lower-case hex digits.
- **Notes.** An object keyed by language code: `en` is required, the others are optional and are the codes of
  `src/i18n/translations/` (`fr`, `de`, `es`, `zh-Hans`, `zh-Hant`, `ja`, `ko`, `pl`). Each holds at most 20
  entries, each one line of 1 to 300 characters with no control or line-separator character; a list may be empty.
  A reader shows the player's language and falls back to `en`. `catalog/update.py` fills the map from
  `plugins/anvil-overlay/whats-new.json`'s entry for the pinned version, read at the release tag (its `notes` become `en`, its
  `translations.<code>` the other keys), so the notes are written once.
- **Going back.** A pin may name a lower version than before (a withdrawn release). Updaters never downgrade an
  install on their own: a lower pin only stops offering the version above it.
- **`published`** is the release's date, `YYYY-MM-DD`.
- **`min_loader_abi`** equals the package manifest's `core_min_loader_abi` (§2).
- **`withdrawn`** (optional, top level, beside `anvil`): released versions the team withdrew (ADR 0026 point 17), at
  most 32 stable versions, each once, never the pinned version. Readers honour it only from a verified envelope: a
  listed version is never offered or staged, and a staged one that has not started is dropped (§8). A started one
  gives way to `previous` at the next start (§3). `catalog/update.py --anvil-withdraw <version>` adds one, and
  `--anvil-pin` carries the list over.
- **Unknown keys** are ignored by readers; the catalog's CI refuses them, so the file stays as this section says.
- **The signed envelope** is `catalog/anvil.signed.json`, as for the other catalog files (ADR 0021 point 1), with
  `"file": "anvil.json"`. Readers fetch it from `main` on `raw.githubusercontent.com`.

## 6. The update package and staging

- **The package** is the release asset `anvil-windows-x64.zip`. Since this layout it holds:
  - `version.dll`;
  - `anvil/versions/<v>/…` with `manifest.txt`;
  - `anvil/anvil.toml`, the defaults, installed only when missing;
  - `anvil/plugins/README.txt`;
  - `AnvilManager.exe` and `SHA256SUMS.txt`, for a player who unpacks it by hand: staging leaves them out.

  The Manager's `ANVIL_PACKAGE` is the same zip.
- **Staging** (`anvil_update`, also the Manager's install plan):
  1. Check the zip as plugin zips are checked (no name leaving the folder, no aliasing, at most 4096 entries and
     256 MB).
  2. Unpack `anvil/versions/<v>/` into `anvil/versions/<v>.staging/`, after removing a leftover `.staging` of the same
     name.
  3. Check it against its `manifest.txt` (§2): every file listed, sizes and hashes equal, no extra file.
  4. Rename `<v>.staging` to `<v>`. If `<v>` exists already with a valid manifest, keep it and drop the staging
     folder.
  5. **Loader.** If the package's `version.dll` differs from the installed one, write it as
     `anvil/versions/<v>/version.dll.next`. Then rename the installed `version.dll` to
     `anvil/versions/<old>/version.dll.retired`, removing an older `.retired` first, and rename `.next` to
     `<EU4>/version.dll`. If either rename fails, put the old one back when it moved, keep `.next` for the next try,
     and record `loader_waiting = "<v>"` in the update state (§8). An installed `version.dll` that is a
     DLL but not Anvil's by its version resource (EU4 Harmony's, after the player switched to it, design §2) stays
     too, and `.next` waits.
  6. **Switch** `current.toml` (§3), unless the package's `core_min_loader_abi` exceeds the loader ABI that is now
     installed.
  7. Write `anvil/anvil.toml` only when it is missing.
- **Retention.** At each start the core removes version folders other than `current`, `previous` and
  `rolled_back_from` (kept until a newer version is installed, ADR 0026 point 7), along with `.staging` folders older
  than a day. It also keeps the versions `update-state.toml` names as `staged` or `loader_waiting` (§8): a version
  whose `version.dll.next` still waits for its place is not current yet. It follows no junction. It deletes a
  folder's `anvil_core.dll` first and keeps the folder whole when that fails: a game that runs the version has the
  core mapped.
- **One writer at a time.** The Manager and the in-game updater hold the game folder's named mutex
  (`Local\anvil-update-<hash of the folder's path>`) while they write `anvil/versions`, `version.dll`,
  `current.toml` or `update-state.toml`. The loader's write of `current.toml`, the core's mark of a version that
  reached the menu and the retention take it without waiting. When another writer holds it, they write nothing and
  log why: that start goes uncounted, the version stays pending or the old folders stay, and a later start does it.
- **The loader's own files.** `version.dll.next` and `version.dll.retired` at the root of a version folder belong to
  the updater (step 5): the full check (§2) and the Manager's repair do not count them as extra files.

## 7. Staged catalog plugins

`anvil/plugins/.staged/<id>/` holds a plugin folder that passed the catalog checks (ADR 0002) and the zip check. At
start, before the inventory, the core:
1. writes `.staged/<id>.installed` (a swap that cannot write it does not start);
2. moves `anvil/plugins/<id>` to `anvil/data/anvil/replaced/<id>-<old version>/`, replacing every older copy of that
   plugin there (`replaced/` keeps one per plugin);
3. moves `.staged/<id>` to `anvil/plugins/<id>`;
4. removes the mark and logs both moves.

A move that fails leaves both folders as they were and logs why. `.staged` is never part of the inventory.

**Staging an update** (`stage_plugin_update` in `src/update/plugin_update.hpp`) takes the catalog entry of an
installed plugin and:
1. downloads its pinned zip to `anvil/data/anvil/update/<id>-<version>.zip`, which must end with the pin's size and
   SHA-256 (as `download` does for the package, §6);
2. opens it with the zip checks and takes the folder of its shallowest `plugin.toml`, as the Manager's install does
   (a zip with none, or with two at the same depth, is refused);
3. unpacks that folder to `anvil/data/anvil/update/<id>.staging/`, outside `anvil/plugins`, and refuses it unless
   its `plugin.toml` names the pinned id and version;
4. removes an update staged before for that id and moves the folder to `anvil/plugins/.staged/<id>`; the zip goes.

An id with no folder in `anvil/plugins` is not staged: an update never installs a plugin. The catalog's updates for a
game folder (`plugin_updates`) are the Manager's (ADR 0006): a plugin of `anvil/plugins` at an older version than the
pin, which the game's build and the installed Anvil can run; one whose pinned version waits in `.staged` is marked as
staged.

- **Only an installed plugin is updated.** A staged folder whose `plugin.toml` `id` is not its folder's name is left
  as it is. A staged update for an id with no `anvil/plugins/<id>` (the player removed the plugin after the update was
  staged) is removed: an update never installs a plugin.
- **Only a newer version.** A staged folder whose version is not newer than the installed copy's (the Manager or the
  player installed that version or a later one since) is removed, and the installed copy stays. When either version
  cannot be read, the swap goes on as before.
- **Not a held version.** A staged folder whose hash `trust.toml` holds (blocked, or withdrawn as harmful, ADR 0016
  A2; not overruled by the player) is removed, and the installed copy stays: the start plan would skip the held
  version, and the player would have no working copy in `anvil/plugins`.
- **Not in a benchmark start.** A start with `ANVIL_BENCHMARK` set swaps nothing (ADR 0026 point 18); the staged
  folders wait for the next start without it.
- **When the old folder cannot go back.** If the new copy cannot move in and the old one then cannot move back, the
  plugin is missing for this start. The log names it and the old copy's folder in `replaced/`. The mark stays, so the
  next start moves the staged copy in rather than taking the plugin for removed. The mark does the same for a start
  that ends between the two moves; a mark whose `.staged/<id>` is gone (a start that ended after both) is removed.
- **A folder it cannot read** (any error other than "not found" on `anvil/plugins/<id>`) is not a removal: the staged
  update stays for the next start.
- **No rollback of a plugin.** A staged version that turns out broken is not brought back by the core (ADR 0026
  point 7 covers Anvil's own versions only). Its old copy stays in `replaced/` until the next update of that plugin.

## 8. The update state, `anvil/data/anvil/update-state.toml`

The updater's own record, read by the overlay and the Manager:

```toml
schema = 1
last_check = "2026-12-08T18:00:00Z"
latest = "1.29.0"            # the pinned version seen at the last check
staged = "1.29.0"            # switched to, effective at the next start; "" when none or rolled back from
loader_waiting = ""          # a loader that could not be put in place yet
error = ""                   # the last failure, in the log's words
declined = ""                # a version the player rolled back from, or kept the old one over ("Keep <old>")
previous_before_switch = ""  # `previous` as it was before the last switch, for unswitch
```

- **`declined`** only stops `notify` and `auto` from offering that version again. A check the player starts (the
  Manager's card, the overlay's "Check now") still offers it, so declining never leaves the player without a way
  forward. A newer pin clears it.
- **A withdrawn `staged`** (§5 `withdrawn`, from a verified envelope) that has not started is dropped as unswitch
  does: current.toml goes back to its `previous`, `staged` is cleared and the version goes into `declined`. The
  Manager does it when it reads the pin at its start (not while EU4 runs from the folder), and the game's updater at
  its next check.
- **The withdrawn versions** stay in `anvil/data/anvil/anvil-withdrawn.txt`, where the loader reads them at the next
  start: the line `anvil-withdrawn 1`, then `sequence <n>` (the verified envelope's), then `version <v>` per listed
  version. The game's updater writes it at each check with a verified envelope, the Manager when it drops a withdrawn
  version. A list of a lower sequence than the file's changes nothing, and a file that does not parse lists nothing.
- **"What's new" seen** is not here: the overlay keeps it in `anvil/data/anvil-overlay/whats-new-seen.json`, which only
  the overlay writes.
- **Writes** go through a flushed temporary file and `MoveFileExW` with `REPLACE_EXISTING | WRITE_THROUGH`, as
  `current.toml`'s do; a reader accepts a UTF-8 BOM.

## 9. The setting

- **`updates`** in the overlay's settings (`anvil/data/anvil-overlay/settings.toml`, ADR 0005) and in the Manager's
  `%LOCALAPPDATA%\Anvil\manager.toml`. Values: `ask` (default), `off`, `notify`, `auto`. The overlay's file
  spells `auto` as `automatic`, since its settings become C++ names (`anvil gen`) and `auto` is a keyword; a tool
  that reads the other's file takes either spelling.
- **`ask`** follows the other tool's choice; with none, the tool asks. The overlay asks with a notice when the game
  is ready ("How should Anvil update?": "Update automatically" only while `auto` can work, "Only tell me", "Never
  check"); its answer becomes its setting.
- **Older settings** are read once and kept: `release_check = "on"` and `check_releases = true` read as `notify`;
  `release_check = "off"` and `check_releases = false` after the question read as `off`.
- **Each tool's explicit choice wins over the other's,** as in ADR 0005.
