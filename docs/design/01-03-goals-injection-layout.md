# Anvil design: goals, injection and folder layout

Part of the [Anvil design](../design.md), whose index lists every file and section. Words in **bold** at first use are defined in [GLOSSARY.md](../../GLOSSARY.md).

## 1. Goals

For players:
- Native plugins load into EU4 1.37.5 (Windows, 64-bit) **without modifying `eu4.exe` or any game file**. Removing Anvil returns the game to vanilla.
- An unknown game build, a broken plugin or a crash never prevents the game from starting, and the player is told what happened and why.
- Plugins that change the simulation never act in ironman or multiplayer unless both the author and the player allow it.

For plugin authors:
- A modder who already writes hooks ports one hook in an evening. Every game address is declared once, verified before load and typed in code. The author writes no register-save assembly, no byte profiles and no own proxy DLL.
- Mistakes surface early: a signature mismatch fails to compile, and `anvil check` finds byte, memory and conflict problems without starting the game.

For both:
- Anvil's own cost stays within published budgets (§17), and everything Anvil does is visible in its log.

Non-goals: Linux/macOS, 32-bit, other Paradox games, game builds other than 1.37.5, loading EU4DLL-style `plugins/*.dll` (EU4DLL is treated as legacy), a scripting layer for modders without C/C++.

## 2. Injection: proxy `version.dll` (unchanged)

`eu4.exe` imports `VERSION.dll`, which is not in `KnownDLLs`. Anvil ships as `version.dll` next to `eu4.exe`:
- it forwards the 17 exports to `%SystemRoot%\System32\version.dll`;
- `DllMain` checks that the process is `eu4.exe` and overwrites the executable's entry point with a jump to Anvil;
- at the entry point Anvil restores those bytes, runs the `early` phase and continues into the game.

This is verified for direct starts and through the Paradox launcher (EU4 engine lab, `docs/anvil-real-folder.md`).

Since ADR 0026 `version.dll` is the **loader** and holds only the steps above. At the entry point it reads
`anvil/versions/current.toml`, chooses the **version folder** to start (rollback and the fallbacks in
[the versioned install spec](../spec/versioned-install-v1.md) §4), checks the folder's `manifest.txt` (the sizes of
its files, the SHA-256 of `anvil_core.dll`), loads that folder's `anvil_core.dll` and calls its `anvil_core_start`
with an `anvil_loader_info` (loader ABI 1). The core then runs the `early` phase as before. When no core starts, the
loader writes `anvil.log` itself and the game runs without Anvil. The development layout of a test copy has no
`anvil/versions` and `anvil_core.dll` next to `version.dll` (a build's `Release` folder as it is): the loader
starts that core in the layout before, with the standard plugins in `anvil/plugins`. The Manager never installs it.

### Anvil and EU4 Harmony

EU4 Harmony loads through a `version.dll` of its own, so one game folder runs one of the two at a time. Since 1.29:

- **Neither takes the other's place without the player asking.** The in-game updater leaves a `version.dll` that is
  not Anvil's where it is, and its new loader waits (spec §6 step 5).
- **Set aside, not deleted.** The one that takes over renames the other's `version.dll`, in the game folder, to
  `version.dll.harmony` or `version.dll.anvil` (**set aside**), so the way back is a rename.
- **Whose a file is** comes from `ProductName` in its version resource: `Anvil` or `Harmony` (Harmony since 1.3.5).
  A file that names neither, an older Harmony's included, is another mod's, as before. A file set aside earlier by the
  same loader is replaced; any other file at one of the two names is never touched, and the switch is refused.
- **Both are installed** when the other's file is set aside under its name and says it is its own. Anvil tells the
  player once, in the main menu, and keeps the switch in the panel and the Manager (§15).
- **The switch** (`src/core/loader_files.hpp`, under the game folder's mutex, spec §6): `version.dll` to its set-aside
  name, then the other's to `version.dll`; if the second fails, the first goes back. Windows lets a running game's
  `version.dll` be renamed, so the game can do it and restart. In the game it is offered only in the main menu.
- **Uninstalling** removes Anvil's own file, active or set aside, and leaves Harmony's.

<a id="tried-anvil-and-eu4-harmony"></a>Tried in the game: see [Anvil and EU4 Harmony](test-journal.md#anvil-and-eu4-harmony) in the test journal.

## 3. Folder layout

```
<EU4>/eu4.exe
<EU4>/version.dll                      the loader (§2, ADR 0026)
<EU4>/version.dll.anvil, .harmony      the loader that is set aside, when EU4 Harmony is installed too (§2)
<EU4>/AnvilManager.exe                 player tool, also the installer (§15)
<EU4>/anvil/
    anvil.toml                         enabled, disabled_plugins, profile, log_level, allow_ironman/allow_multiplayer (§13)
    anvil.log, anvil.prev.log
    versions/current.toml              the version that starts, the one before, whether it is still pending (ADR 0026)
    versions/<version>/                a version folder: Anvil's own files, which the player never edits
        anvil_core.dll                 the core: everything Anvil does after the loader
        anvil-crash.exe                the crash helper process: minidumps, how a start ended (§12, ADR 0022)
        plugins/<standard plugin>/     the standard plugins of that version
        docs/                          licenses
        manifest.txt                   every file of the folder with its size and SHA-256
    trust.toml                         approvals of plugins from mods (§14)
    crashes/<time>.json|.txt|.dmp      last 10 crash reports with minidumps (§12)
    plugins/<plugin-id>/               local plugins: trusted by placement
        plugin.toml  symbols.toml  settings.toml  translations/<code>.toml  <entry>.dll  (+ read-only files)
    data/<plugin-id>/                  writable per plugin; settings.toml holds the player's own choices (§11)
    data/anvil/approved/<id>/<hash>/   the approved copy a plugin from a mod loads from (§14)
    data/anvil/start-journal.txt       the last starts: how far each came and how it ended (§10)
    data/anvil/crash-shown.txt         the last crash report the overlay announced (§15)
    data/anvil/catalog-seen.toml       the highest signed sequence of each catalog file accepted here (§14.2)
    data/anvil/last-start.toml         what the last start used: anvil.toml's lists, approvals, settings, modules (§11)
    data/anvil/backup/<UTC time>/      the files Anvil replaced when it wrote them in a newer format; the five newest stay (§11)
<mod folder of an enabled mod>/anvil/<plugin-id>/   plugins from mods, Workshop or local (§14)
```
