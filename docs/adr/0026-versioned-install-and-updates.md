# Anvil installs each version in a folder of its own and updates itself, opt-in, at the next start

Status: **accepted** (2026-12-06). On 2026-12-06 the maintainer chose the direction:
- Anvil updates itself, for the players who opt in.
- Nobody downloads a new Manager for each version.
- A rebuild is acceptable as long as it does not hurt players.
- The update does not come through the Steam Workshop, because players would need one more subscription.
- The update is not attached to the crash helper.

The maintainer wants it in 1.29 and chose option (a) of "Order": 1.29 waits until all of it is done and tried.
The maintainer answered the open decisions (b)–(g) on 2026-12-06
([recorded on #828](https://github.com/happy-dwarf-team/anvil/pull/828#issuecomment-7458518329)), and points 10, 13,
15, 17 and "Order" carry the answers. One question raised by answer (f) stays *Open* (point 17).

Supersedes:
- the line "Updating Anvil means running a newer Manager" in design §15 (Manager);
- in [ADR 0005](0005-release-check-in-the-game.md), the rejected option "Download and install the update from the
  game" and the rule that the check downloads nothing.

The formats are in [the versioned install spec](../spec/versioned-install-v1.md).

Builds on:
- [ADR 0002](0002-manager-plugin-catalog.md), the pinned zip;
- [ADR 0021](0021-signed-catalog-and-checked-mirror.md), the signed envelopes;
- design §10, the start journal.

How to read the evidence:
- **[code]** was read on `main` at ff10d2b;
- **[docs]** was read in this repository's design or ADRs;
- **[hypothesis]** has not been checked yet and is tried on a copy of the game before the step that needs it.

## Context

- **One DLL holds everything.** The game loads `<EU4>/version.dll`, a DLL that holds the proxy exports, the loader
  and the core: `version_dll` links `anvil_core` and `anvil_loader` statically [code: `CMakeLists.txt`]. The standard
  plugins live in `anvil/plugins/<id>/` next to the player's own [docs: §10].
- **Updating means a newer Manager.** The Manager carries the whole package as its resource `ANVIL_PACKAGE`, so to
  update, the player downloads and runs a newer `AnvilManager.exe` [docs: §15].
- **The release check only links.** It asks GitHub once per start, opt-in, and shows a link [docs: ADR 0005].
  - Most players start the game far more often than the Manager, so many stay on an old Anvil.
  - Every Anvil release asks each of them to download an exe by hand.
- **Files in use.** While the game runs, Windows holds `version.dll` and every plugin DLL open. That is why ADR 0005
  ruled out installing from the game.
- **A common pattern elsewhere.** A loader can be split into a stable proxy and a versioned core, with the core
  updated without replacing the proxy each time. That is the pattern taken here. Its delivery through a Workshop
  item is not taken: GOG players get nothing, and each player needs one more subscription.

## Decision

### Layout

1. **A thin loader and one folder per version.**

   ```
   <EU4>/version.dll                     the loader
   <EU4>/anvil/versions/1.30.0/          anvil_core.dll, anvil-crash.exe, the standard plugins, docs, manifest.txt
   <EU4>/anvil/versions/current.toml     current = "1.30.0", previous = "1.29.0", pending, pending_starts
   <EU4>/anvil/plugins/                  the player's plugins and catalog plugins, as today
   <EU4>/anvil/anvil.toml, data/, crashes/   shared by every version, as today
   ```

2. **What the loader does.** The loader (`version.dll`) does five things only:
   - forwards the `version.dll` exports, as `src/proxy` does today;
   - reads `current.toml`;
   - checks the chosen folder against its `manifest.txt`: every listed file is present with its size, and the
     SHA-256 of `anvil_core.dll` matches (through `bcrypt.dll`). The full hash check runs at staging, because whoever
     can write the version folder can write `version.dll` too;
   - loads `versions/<v>/anvil_core.dll` from that folder by full path;
   - calls the core's single export, `anvil_core_start(const anvil_loader_info*)`.

   It has no network code, no UI and no plugin logic. It keeps the version resource that names Anvil, so the
   Manager's foreign-proxy check (§15) still recognises it. If the check fails, or no version is usable, the loader
   writes `anvil.log`, falls back to `previous`, and otherwise starts the game without Anvil. It never stops the game.

3. **The ABI between loader and core.** `anvil_loader_info` is a versioned C struct (spec §4):
   - `size`;
   - `loader_abi`;
   - the loader's version;
   - the game folder and the version folder;
   - the version, whether it is still pending, and whether this start rolled back (and from which version);
   - what the loader decided, for `anvil.log`.

   The loader restores the entry point before it calls the core, and it alone decides rollbacks, so the struct
   carries neither the hook nor a switch call.

   The core declares `core_min_loader_abi`. A loader older than that skips the core and falls back to `previous`;
   point 9 updates the loader before a core that needs it. The struct only grows, like the plugin API.

4. **Standard plugins move into the version folder.** The core takes its plugin inventory (§10 step 5) from
   `versions/<v>/plugins/` for the standard plugins and from `anvil/plugins/` for the rest. The rules stay the same:
   - a standard plugin's id cannot be shadowed;
   - a same-id folder left in `anvil/plugins/` from before is ignored, with a log line.

   `anvil check`, the Manager's plan and "What will load" read the same two places.

### Switching versions

5. **Staging side by side.** A new version is unpacked into `versions/<v>.staging/`, its manifest is verified (every file's size and SHA-256, no unlisted file), and
   the folder is renamed to `versions/<v>/`. No file of the running version is touched.
6. **The switch is one atomic write.** The updater writes `current.toml.tmp` with `current = <new>` and
   `previous = <old>`, then replaces `current.toml` with `MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`.
   - The running game keeps its old folder mapped. The next start loads the new one.
   - A switch never happens in the middle of a session, and the game does not have to exit for it.
7. **Rollback through the start journal.**
   - The switch sets `pending = true` and `pending_starts = 0`. Each start of the pending version counts one more
     in `pending_starts` before the core loads (spec §3).
   - When a start reaches `menu` (`anvil-game.ready`, §10), the core clears `pending`.
   - Two failed starts in a row of a pending version: the loader switches `current` back to `previous`, at the
     third start and before §10's safe start would decide anything. The overlay then shows the notice "Anvil <new>
     did not start twice; you are back on <old>", with the crash reports and "Try <new> again".
   - The rolled-back version is not offered again automatically until a newer one is pinned.
8. **What is kept.** The current version and the previous one stay on disk. Any other folder in `versions/` is removed
   at a start that uses neither (no junctions followed, as uninstall today). A folder still mapped by another game
   process is left for a later start.
9. **Updating the loader.** A package whose loader differs from the installed one:
   - stages `versions/<v>/version.dll`;
   - renames the installed `<EU4>/version.dll` to `versions/<old>/version.dll.retired`. Windows allows renaming a
     mapped image, but not deleting it [hypothesis: tried on a copy of the game in step U1];
   - moves the new loader into place, and the next start uses it.

   If the rename is refused, the loader update waits for the next try. A core whose `core_min_loader_abi` the
   installed loader still meets is switched to all the same; one that needs the new loader is staged and not switched.
10. **Catalog plugins.** An update of a plugin the player installed from the catalog is staged into
    `anvil/plugins/.staged/<id>/` (the zip checks of ADR 0002 and §15 still apply). At the next start, the core swaps
    staged folders in before it takes the inventory, the swap today's install already ends with. Plugins from mods
    keep updating through Steam and their approval (ADR 0016).

    `auto` does not stage catalog plugins (answer (c)): a plugin that changes the game, such as Bellows, must not
    change in the middle of a campaign or a multiplayer group. A catalog plugin's update gets the notice and one
    click, "Update at the next start", in every mode but `off`. `auto` for catalog plugins would be a decision of its
    own.

### Where updates come from, and trust

11. **A pinned Anvil release in the catalog.** `catalog/anvil.json`, in an ADR 0021 envelope
    (`catalog/anvil.signed.json`), lists the stable release:
    - `version`;
    - `url`, under `dl.happydwarf.dev/anvil/<version>/` with the GitHub release asset as `fallback_url`;
    - `size` and `sha256` of the release's `anvil-windows-x64.zip`, which in this layout holds `version.dll` and the
      version folder with its `manifest.txt`, and the same for `AnvilManager.exe`;
    - `min_loader_abi`;
    - `notes`, the player-facing lines for "What's new".

    `update.py` writes the pin from a published release. Its CI check downloads the zip, compares size and SHA-256,
    and runs `gh attestation verify` as it does for plugin pins. A pin moves only through a pull request, and its
    signed envelope is the maintainer's go-ahead for automatic updates. "Latest" is never what updates players.
12. **One library, two callers.** `anvil_update` (a static library next to `anvil_net`) does the whole chain:
    1. read and verify the envelope;
    2. compare versions;
    3. download, with the limits of anvil#540;
    4. check size and SHA-256;
    5. unpack with today's zip checks;
    6. verify the manifest;
    7. stage;
    8. switch.

    Two callers use it:
    - **The standard plugin `anvil-update`**, in the game, on its own thread after `anvil-game.ready`, as ADR 0005's
      check runs today. The release check moves from `anvil-overlay` into it, and the overlay shows its notices.
    - **The Manager**: its "Update Anvil" button, and its own update (point 14).

    The loader and the core get no network code.
13. **What the envelope's verification needs.**
    - The automatic mode (point 15, `auto`) needs a verified signature by a key in `catalog/keys.json`. It is
      unavailable while that file lists no key.
    - `auto` does not depend on the team's list (ADR 0016, answer (b)): a player who has not turned the list on gets
      `auto` too. The signature on the pin guards Anvil's own update; the list is about third-party plugins.
    - "Update now" on a click and the Manager's button accept the pin under the rules plugin installs follow today:
      the pin from `main`, size and SHA-256 over HTTPS. This lets them ship before the key ceremony.
14. **The Manager updates itself from the same pin.**
    - The package carries the new `AnvilManager.exe`. The running Manager renames itself to `AnvilManager.old.exe`,
      writes the new one, starts it with `--updated-from <old version>`, and exits. The new one removes the old copy.
    - The Manager's built-in `ANVIL_PACKAGE` stays, for an offline first install.

### What the player sees and decides

15. **One setting for both tools:** `updates`, with the values `ask` (default), `off`, `notify` and `auto`. It
    replaces the overlay's `release_check` and the Manager's `check_releases`. `on` reads as `notify`, `off` as
    `off`, and an earlier answer is kept.
    - **`ask`:** one question in the main menu, as ADR 0005 asks, now with three answers: "Update automatically",
      "Only tell me", "Never check". The Manager's answer counts for the game and the game's for the Manager.
    - **`notify`:** today's notice, with **Update now**. A click downloads and stages in the background and says
      "Anvil <v> will be used from the next start".
    - **`auto`:** download and stage without a click. At the next start the overlay shows "What's new in <v>" from
      the pin's `notes`, shipped in the package so it works offline. `auto` covers Anvil and its standard plugins,
      which live in the version folder, and nothing else (answer (c), point 10).
    - **Offering `auto`.** The new-version notice also lets the player turn on automatic updates, and a player in
      `notify` gets a gentle suggestion to switch (a maintainer's requirement of 2026-12-06). The offer appears only
      while `auto` is available (point 13). It writes `updates = auto` through the same setting path as the other
      answers, from the overlay and from the Manager alike.
    - **Look.** The update screens are built on Forge 2 ([`docs/ui-forge-2.md`](../ui-forge-2.md)), for the prototype and the implementation alike (answer
      (g)). The Manager draws the `updates` choice as a list, with a sentence under each option. The game's
      new-version notice sits at the right, in Forge 2's notice stack.
    - **`off`:** nothing goes to the network for updates. The catalog's own reads keep their consents (ADR 0006,
      ADR 0016).
16. **Never in a session, never silently elevated.**
    - Staging runs in the background, and the switch takes effect only at a start.
    - When Windows refuses a write in the game folder (error 5, e.g. a game under `Program Files`), nothing is
      switched. The notice offers the Manager's "Retry as administrator" (§15), which applies the staged version.
17. **Multiplayer.** All players change version at their next start, never during a lobby or a game. The update
    notice says that players of one multiplayer game need the same Anvil and plugins. The multiplayer plugin handshake,
    planned separately, names a mismatch. `auto` holds nothing back (answer (f)): it stages a version as soon as its
    signed pin is on `main`.

    With no hold, the signed pin is the only gate before every `auto` player stages a version. Point 7 rolls back a
    version that fails to start twice, but not one that starts and misbehaves in the game, and pinning an older
    version again takes nobody back, since an update only moves forward. Recovery is then a newer fixed release,
    pinned quickly.

    **Withdrawal** (decided 2026-12-09 for 1.29.0, the maintainer's option A): `anvil.json` may list released versions
    in a top-level `withdrawn` (`catalog/update.py --anvil-withdraw <version>`; the pinned version itself cannot be
    listed). Readers honour the list only from a verified envelope, never from the plain file. A listed version is
    never offered or staged, `auto` included and even when the player asks. A listed version that is staged but has
    not started yet (current.toml names it, pending, no start counted) is dropped: current goes back to its
    `previous`, as before the switch, and the version is recorded as declined. The Manager drops it when it reads the
    pin at its start, before the game can start it; the game's updater drops it at a later check in the same start
    (the check that staged it ran once already).

    Option B, for 1.29.0 too (decided 2026-12-10, #879): a listed version that has started gives way to its
    `previous` at the next start. The updater and the Manager keep the verified list in
    `anvil/data/anvil/anvil-withdrawn.txt` with its sequence, and the loader, which has no network, reads it there.
    It goes back as after two failed starts, when `previous` passes the start's check and is not listed itself;
    otherwise `current` keeps running, and the way out is a newer fixed pin. In a folder only an administrator can
    write, it chooses `previous` for that start only. The notice and the Manager's card say that the team withdrew
    the version, and nothing offers to try it again or to go back to it.
18. **Benchmarks and the lab.** A start with `ANVIL_BENCHMARK` set never checks or stages. The lab's measurement
    copies set `updates = off`, and its series scripts refuse a game folder with `auto`, so a series never changes
    Anvil under its runs.

### Migration

19. **One classic update moves every install.** The first release with this layout is installed the way releases are
    installed today: with its Manager, or with `notify`'s Update now from the release before it (point 20). The
    install plan:
    1. writes `versions/<v>/`;
    2. moves the standard plugins out of `anvil/plugins/`;
    3. writes `current.toml`;
    4. replaces `version.dll` with the loader, last, as today.

    The player's plugins, `anvil.toml`, `data/` and `crashes/` do not move. Uninstall removes `version.dll` first and
    `versions/` with the rest; "remove everything" stays as it is.
20. **The bridge in the release before the layout.** The release before the layout ships "Update now" in
    `notify` mode, limited to one thing. It downloads the pinned Manager of the new release (the pin's
    `manager.url`, size and SHA-256), verifies it, and starts it with `--game <game folder>` (the Manager's
    own option for the folder it opens on; `--update` is its screenshot option), so the Manager shows its
    usual plan for the player to confirm. That one jump is the last time a player is asked to run a new
    Manager, and even then they do not download it themselves.

## Considered options

- **Apply after the game exits, from the crash helper.** Rejected by the maintainer: an update should not depend on
  the crash helper, and with side-by-side folders it needs no exit at all.
- **The core through the Steam Workshop.** Rejected:
  - players need one more subscription;
  - GOG players get nothing;
  - the game would load code from a folder that whoever controls the uploading Steam account can change.
- **One folder, with files swapped at the next start before anything loads.** It works for plugins, but not for the
  `version.dll` that does the swapping. An interrupted swap would leave a mixed install, and a rollback would need a
  copy anyway.
- **Install "latest" from the release API.** Rejected again for the reasons of ADR 0002: a release published a minute
  ago, before anyone looked.
- **A Windows service or scheduled task as the updater.** Rejected: it needs administrator rights at install, runs
  when the game does not, and is more than a game mod should leave on a computer.
- **The loader downloads.** Rejected: the loader runs before the game and has no UI, and keeping network code out of
  it keeps it small and rarely changed.

## Consequences

- **Design changes in the implementing PRs.** §10 gets the loader stage and the version folders. §15 gets the
  `updates` setting, "Update now", "What's new" and the Manager's self-update. §19 gets what goes to the network and
  when.
- **Website and team copies.** The website's install, update and troubleshooting pages change, and the touchpoints
  table lists the copies (lab `docs/team-touchpoints.md`).
- **Paths change.** Tools that look for a standard plugin under `anvil/plugins/<id>` change with step U1: the lab's
  scripts, Tongs' docs, the website.
- **Plugin authors see no change**: the plugin API, `plugin.toml` and `anvil/plugins/` stay as they are.
- **Two new terms** go into GLOSSARY.md: **loader** (the `version.dll` that chooses a version) and **version folder**.
- **New security surface.** A new path downloads code that loads into the game. Its trust is the ADR 0021 signature
  in `auto`, and the reviewed pin plus HTTPS in `notify` and in the Manager.

## Order

| Step | What | Size |
| --- | --- | --- |
| U0 | This ADR; `catalog/anvil.json` and its CI check; `manifest.txt` in the package; the mirror carries the zip too | S |
| U1 | Loader/core split (`version.dll` + `anvil_core.dll`), `anvil_loader_info`, `versions/` layout, standard plugins in the version folder, the Manager's migration plan and `anvil check`; tried on a copy of the game (start, safe mode, a mapped-DLL rename) | L |
| U2 | `anvil_update`; the Manager's "Update Anvil" and self-update (point 14) | M |
| U3 | `anvil-update` plugin: `updates` setting, `notify` with Update now, "What's new" | M |
| U4 | Rollback (point 7), retention (point 8), staged catalog plugins (point 10) | M |
| U5 | `auto`, once `catalog/keys.json` holds the maintainer's key (ADR 0021) | S |

**For 1.29.** The maintainer chose to delay 1.29 (planned for the evening of 2026-12-06) until U0–U5 are done and
tried on a copy of the game, so that 1.29 is the release that brings the layout. U5's `auto` still waits for the
maintainer's key: without it, 1.29 offers `notify` and the Manager's update, and `auto` turns on once
`catalog/keys.json` lists a key.

On 2026-12-09 the maintainer put U5 into 1.29.0 ("we build this mode so we can give it to players right away"): the
key ceremony and anvil#759 merge before the release, so 1.29.0 is built with the keys and `auto` works from it. What
U5 does: a check in `auto` reads `anvil.signed.json` (ADR 0021) even where the build would read the plain file; a
newer version whose envelope a built-in key verifies is downloaded and staged without a click, effective at the next
start, where "What's new" shows its notes. A pin that does not verify fails the check and stages nothing; in a build
without a key, `auto` stays an offer as in `notify`. A declined or rolled-back version stays unoffered in `auto` too.
The new-version notice in `notify`, and the Manager's update card, offer **Update automatically from now on** while a
signed pin and a built-in key make it work (point 15).

- **The key ceremony** of ADR 0021 happens during the delay, right after U2 lands (answer (d)), so that U5 is tried
  on a real signed pin. The maintainer generates the key offline.
- **Forge 2 comes first for U3.** The update card is Forge 2's step 4, which needs its steps 1–3 (colours, type and
  components; the window; Overview). The in-game notice is part of its step 8 (notices). U3 therefore waits for
  those steps, or its PRs build the Forge 2 parts they need first (answer (g)).
