# Workshop FAQ entry on Anvil updates (proposal)

A proposal, not yet on the Workshop. Anvil has no Workshop item of its own; its players meet
it through the Workshop descriptions of the team's plugins. After the Anvil release that ships
the updates setting (1.29, [ADR 0026](adr/0026-versioned-install-and-updates.md)), each of
those plugins adds the entry below to the FAQ of its `workshop/description.md` with its own
next release, before "Something's wrong. Where do I ask?". The Workshop page changes only
through the plugin's `workshop-publish.yml`; nothing here is uploaded by hand.

| Plugin | File | Note |
| --- | --- | --- |
| Bellows | `workshop/description.md` | |
| Tongs | `workshop/description.md` | |
| Hamweard | `workshop/description.md` | |
| Mei | `workshop/description.md`, `description.schinese.md`, `description.tchinese.md` | the two Chinese entries come from Mei's translation process, not from this file |

Delete this file once the four plugins carry the entry.

## The entry

```markdown
### How do I keep Anvil up to date?
From Anvil 1.29 it does that itself, once you say how: Anvil asks the first time, and with **Only tell me** the game shows a new version with **Update now** and **Not now**. Nothing is downloaded until you choose. With **Update automatically**, Anvil downloads a release the Anvil team signed by itself and uses it from the next start. The version before stays on disk, and if a new one fails to start twice, Anvil goes back to it by itself; **Go back to…** on the Installation card of Anvil Manager does it by hand. On Anvil 1.28 or older, run the newest Anvil Manager once. A good dwarf keeps the old pick by the door.
```

## Why each sentence is there

- "once you say how": the `updates` setting starts at `ask`, and the first question offers
  Update automatically, Only tell me and Never check; Update automatically appears only in a build
  that knows the team's signing key ([spec](spec/versioned-install-v1.md) §9, design §15).
- "Nothing is downloaded until you choose": the check reads one pinned file
  (`catalog/anvil.json`); the package is fetched only after **Update now** (ADR 0026, design §19).
  The entry says it for Only tell me. "With Update automatically": from 1.29.0 the build knows the
  team's signing key, and `auto` stages a release whose signed pin verifies (ADR 0026 step U5). The same
  check reads the catalog's plugin pins (`catalog/plugins.json`), and a catalog plugin's zip is
  fetched only after **Update at the next start** in the game (ADR 0006's amendment).
- "fails to start twice": the loader's rollback after two failed starts of a new version
  (ADR 0026, [spec](spec/versioned-install-v1.md) §3).
- "Go back to…": the Manager's Installation card (design §15).
- "On Anvil 1.28 or older": those versions have no updater; the newer Manager moves them to
  the versioned layout.
