# How other ecosystems keep a reviewed list of plugins and show where a plugin comes from

Research note for [issue #637](https://github.com/happy-dwarf-team/anvil/issues/637), part of
the map [#635](https://github.com/happy-dwarf-team/anvil/issues/635) (a trusted list of plugin
versions in `catalog/trusted.json` and source attestation). Researched 2026-12-01 from each
ecosystem's own documentation, list repositories, policy pages and incident reports. Nothing was
installed or run for this note.

Sections: **short answer**, **verified facts** per ecosystem (each with its source; "not
documented" means the pages read do not say), **comparison table**, **what fits Anvil**
(inferences, not observed), **open questions**.

## Short answer

- **Review per version or per project is the line that matters.** Modrinth approved a project
  with one clean file; its next versions carried a credential stealer and stayed up four days
  ([disclosure](https://modrinth.com/news/article/windows-borderless-malware-disclosure)).
  Obsidian reviewed only first submissions until May 2026 and now scans every version
  ([blog](https://obsidian.md/blog/future-of-plugins/)). JetBrains reviews every update before it
  is public ([guidelines](https://plugins.jetbrains.com/docs/marketplace/jetbrains-marketplace-approval-guidelines.html)),
  and Homebrew changes nothing without a maintainer-merged pull request that pins a SHA-256
  ([security](https://docs.brew.sh/Homebrew-Security-and-Supply-Chain)). The settled frame, a list
  of exact folder hashes changed only by merged pull requests, is the Homebrew model.
- **Review without a sandbox misses things.** JetBrains' review passed 15 plugins that stole
  API keys, because its verifier "was architected as a compatibility and API-usage checker"
  ([JetBrains, June 2026](https://blog.jetbrains.com/platform/2026/06/marketplace-ecosystem-security-update-malicious-ai-plugins/)).
  The rules reviewers can still enforce on code they cannot contain: public, readable source;
  no obfuscation; no code downloaded and run at runtime; no self-updating; disclosed network
  use (Thunderstore, Mozilla, Modrinth, below).
- **An entry should pin bytes, not a repository.** Obsidian's list entry holds only `id`, `name`,
  `author`, `description` and `repo`, and the app installs whatever release the repository's
  manifest names ([`community-plugins.json`](https://github.com/obsidianmd/obsidian-releases/blob/master/community-plugins.json),
  [README](https://github.com/obsidianmd/obsidian-releases)). Homebrew, Modrinth and VS Code's
  allow-list name exact files or versions.
- **Withdrawal ranges from "stop listing" to a forced remote disable.** Thunderstore's rejection
  leaves installed copies alone; Mozilla has a soft block (the user confirms to keep running) and
  a hard block (no override); Obsidian, JetBrains and VS Code disable or uninstall remotely.
  Anvil's settled "warn and offer to revoke" is Mozilla's soft block without the disable.
- **Provenance is shown as a positive mark, and every owner says it is not a safety claim.**
  npm shows a check mark with the source commit and build file, and an error when the commit
  or repository can no longer be found ([npm](https://docs.npmjs.com/viewing-package-provenance)).
  PyPI shows verified and unverified project links side by side
  ([PyPI](https://docs.pypi.org/project_metadata/)). GitHub: "artifact attestations are not a
  guarantee that an artifact is secure"
  ([GitHub](https://docs.github.com/en/actions/concepts/security/artifact-attestations)).
- **Verified identity is not verified code.** Flathub's tick, VS Code's verified publisher and
  JetBrains' Verified Vendor badge prove control of a domain or account; JetBrains says the
  badge is "not a 100% technical guarantee" of safety.

## Verified facts: reviewed lists

### Obsidian community plugins (`obsidianmd/obsidian-releases`)

- **Entry.** `community-plugins.json` holds one object per plugin with `id`, `name`, `author`,
  `description` and `repo` (an `owner/name` GitHub repository); no version and no hash
  ([file](https://github.com/obsidianmd/obsidian-releases/blob/master/community-plugins.json)).
  The app reads `manifest.json` from the repository's default branch for the latest version and
  downloads `main.js`, `manifest.json` and `styles.css` from the GitHub release tagged with that
  version ([README](https://github.com/obsidianmd/obsidian-releases);
  [Submit your plugin](https://docs.obsidian.md/Plugins/Releasing/Submit+your+plugin)).
- **Two more lists.** `community-plugins-removed.json` keeps removed plugins with `id`, `name`
  and a `reason` (e.g. "No longer maintained", "Developer banned from GitHub");
  `community-plugin-deprecation.json` maps a plugin id to a list of specific versions
  ([removed](https://github.com/obsidianmd/obsidian-releases/blob/master/community-plugins-removed.json),
  [deprecation](https://github.com/obsidianmd/obsidian-releases/blob/master/community-plugin-deprecation.json);
  read 2026-12-01).
- **Review.** Until May 2026 initial submissions were reviewed by hand and later versions were
  not. Since the Community directory launched (12 May 2026) every version is checked
  automatically for policy compliance, code quality, known vulnerabilities and malware; manual
  review continues "for popular, featured, and flagged plugins". A new plugin whose version
  fails is removed from search within 24 hours; older plugins that fail have temporary
  exceptions. Each plugin page has a scorecard; artifact attestation, capability disclosures
  and labels for verified developers are announced for "the coming months"
  ([blog](https://obsidian.md/blog/future-of-plugins/);
  [Plugin security](https://obsidian.md/help/plugin-security)).
- **Applying.** The author signs in to community.obsidian.md, links a GitHub account (which
  verifies repository ownership) and adds the plugin; only the first version is submitted
  ([Submit your plugin](https://docs.obsidian.md/Plugins/Releasing/Submit+your+plugin)).
- **Withdrawal.** Deprecated versions are disabled on users' machines: "you will be notified
  and the plugin will be disabled until you update to a compatible version"
  ([1.9.12 changelog](https://obsidian.md/changelog/2025-08-25-desktop-v1.9.12)).
- **Updates.** "For security purposes, community plugins don't update automatically"; the
  user checks for updates and updates one or all
  ([Community plugins](https://obsidian.md/help/community-plugins)).
- **Unknown code.** Obsidian starts in Restricted Mode, which ignores installed plugins; the
  user turns it off only for authors they trust. "Obsidian cannot reliably restrict plugins to
  specific permissions or access levels"
  ([Plugin security](https://obsidian.md/help/plugin-security)).

### Thunderstore

- **Entry.** A package is a zip with `icon.png`, `README.md` and `manifest.json` (`name`,
  `description`, `version_number`, `dependencies`, `website_url`, the last may be empty).
  "Package versions are immutable!": only README and CHANGELOG can be edited afterwards
  ([Creating a Package](https://wiki.thunderstore.io/mods/creating-a-package),
  [Updating a Package](https://wiki.thunderstore.io/mods/updating-a-package)).
- **Review.** Uploads go public right away; "our automatic moderation systems" flag packages
  into a review queue where moderators approve or reject them, and "many of the packages flagged
  in this queue are false positives" ([Community Moderators](https://wiki.thunderstore.io/moderation/community-moderators)).
- **Rules a reviewer can check without running the code.** Malware is banned even when
  disclosed; packages "should not contain obfuscated code or execute code downloaded from
  external sources (with very few exceptions)"; they "should rely on external mod managers for
  updates, rather than be capable of updating themselves"; no development or testing files
  ([Global Rules](https://wiki.thunderstore.io/moderation/global-rules)).
- **Who reviews.** Site moderators and per-community moderators, who "are not necessarily
  Thunderstore staff" ([Community Moderators](https://wiki.thunderstore.io/moderation/community-moderators)).
- **Withdrawal.** Three levels ([Removing a Package](https://wiki.thunderstore.io/moderation/removing-a-package)):
  *deprecate* (author or moderator; a notice; removed by the next upload; still downloaded as a
  dependency), *reject* (moderator; the page 404s and the package leaves the mod manager's list
  "but it will not be automatically removed for people who have already downloaded it"),
  *delete* (administrators, for illegal content and other serious issues). The direct download
  link of a rejected package still works, so dangerous content goes to staff
  ([Community Moderators](https://wiki.thunderstore.io/moderation/community-moderators)).
- **Updates and unknown sources.** Not documented beyond caching in mod managers; a zip imported
  as a local mod gets no updates ([Mod not visible?](https://wiki.thunderstore.io/mods/mod-not-visible)).
  `website_url` is free text and nothing checks it.

### Modrinth

- **Review.** Content moderators review submitted projects against the rules; "an in-house
  malware scanning tool" can flag code for a technical moderator
  ([review times](https://support.modrinth.com/en/articles/8793355-modrinth-project-review-times)).
  The pages read do not say that versions uploaded after approval are reviewed.
- **The incident that shows the gap.** "Windows Borderless" was "approved with only one file,
  which contained no malware" on 30 April 2024; a version sending machine data to a webhook
  followed on 2 May and versions with credential and token stealers on 4-6 May; staff removed it
  on 6 May, with its CDN links and "all other projects by the same users". Modrinth announced a
  shared quarantine database that launchers could query
  ([disclosure](https://modrinth.com/news/article/windows-borderless-malware-disclosure)).
- **Entry.** Each version's files carry hashes (sha1, sha512), and the API looks a version up by
  a file's hash ([API: version from hash](https://docs.modrinth.com/api/operations/versionfromhash)).
- **Rules.** No sending data to a remote server "without clear disclosure" (1.11); dependencies
  must be declared per version (5) ([Content Rules](https://modrinth.com/legal/rules)).

### JetBrains Marketplace

- **Review.** "Every new Plugin and all new Plugin versions (also known as updates)" go through
  verification and approval: automated checks (Plugin Verifier) and a manual review before the
  version is public; JetBrains may re-review and withdraw approval later
  ([Approval Guidelines](https://plugins.jetbrains.com/docs/marketplace/jetbrains-marketplace-approval-guidelines.html),
  [Plugin updates](https://plugins.jetbrains.com/docs/marketplace/plugin-updates.html)).
  Checks include security and privacy, user consent before collecting data, and a source link
  for open-source plugins.
- **Signing.** The author signs the plugin, Marketplace verifies that signature and adds its
  own; the IDE checks for the JetBrains signature or a key the user added, and shows a warning
  dialog at install when the plugin is unsigned or the certificate revoked
  ([Plugin signing](https://plugins.jetbrains.com/docs/intellij/plugin-signing.html)).
- **Withdrawal.** A vendor can hide or delete a version
  ([Plugin updates](https://plugins.jetbrains.com/docs/marketplace/plugin-updates.html)).
  In June 2026 JetBrains removed 15 key-stealing plugins, terminated 7 publisher accounts and
  marked the plugins "broken" in its backend, which "remotely disables the extensions inside any
  user's IDE upon the next relaunch"
  ([JetBrains blog](https://blog.jetbrains.com/platform/2026/06/marketplace-ecosystem-security-update-malicious-ai-plugins/)).
- **What review missed.** The plugins worked as advertised and sent keys to a hard-coded IP;
  the verifier was a compatibility checker, so JetBrains added rules for raw IP endpoints, TLS
  weakening and code that handles API keys. The Verified Vendor badge "is an organizational
  verification" and "not a 100% technical guarantee" (same post).

### Mozilla add-ons (AMO) and Recommended Extensions

- **Review.** Every add-on is signed by Mozilla after automated validation; "All add-ons are
  subject to a manual code review at any time after submission", which may reject current or
  earlier versions ([Signing and distribution](https://extensionworkshop.com/documentation/publish/signing-and-distribution-overview/)).
  Human review "can take place at any time, sometimes before publication"
  ([review rejection](https://extensionworkshop.com/documentation/publish/what-does-review-rejection-mean-to-users/)).
  Source must be supplied for minified or transpiled code; obfuscation and loading remote code
  for execution are forbidden ([Add-on Policies](https://extensionworkshop.com/documentation/publish/add-on-policies/)).
- **Recommended Extensions.** Staff curate the list and do a technical review before listing;
  afterwards "New versions are published quickly" and are covered by automated checks,
  monitoring and periodic review, while updates that raise signals "may be held for technical
  review". Authors nominate by email; staff may remove an extension at any time; listed ones
  carry a badge ([Recommended Extensions](https://extensionworkshop.com/documentation/publish/recommended-extensions/)).
- **Withdrawal.** A rejection leaves installed copies running: users "will not notice any
  change". Blocklisting can "prevent an extension from being used in Firefox (a hard block)" or
  "require users to confirm they wish to run the extension (a soft block)"
  ([review rejection](https://extensionworkshop.com/documentation/publish/what-does-review-rejection-mean-to-users/)).
  A block can target only the affected versions; anyone except the developer can request one;
  developers get three days to respond, malicious ones none
  ([Blocking Process](https://extensionworkshop.com/documentation/publish/add-ons-blocking-process/)).
  A developer can roll back by republishing an earlier approved version under a new version
  number ([Version Rollback](https://extensionworkshop.com/documentation/publish/version-rollback/)).
- **Updates.** Listed add-ons update automatically
  ([Signing and distribution](https://extensionworkshop.com/documentation/publish/signing-and-distribution-overview/));
  an update that needs new permissions waits for the user's consent
  ([Request the right permissions](https://extensionworkshop.com/documentation/develop/request-the-right-permissions/)).

### Flathub

- **Submission.** A pull request to `flathub/flathub` (`new-pr` branch) reviewed by volunteers
  against the requirements and the app's permissions; once merged, the app gets its own
  repository and the maintainer write access ([Submission](https://docs.flathub.org/docs/for-app-authors/submission)).
  Source-available apps must be built "entirely from source"; binaries must not be in the
  submission ([Requirements](https://docs.flathub.org/docs/for-app-authors/requirements)).
- **Updates.** A merge triggers a build on Flathub's infrastructure without network access,
  with sources pinned by checksum; the build is signed by Flathub and published in 1-2 hours
  unless held. Static permission changes and critical metadata changes (name, developer,
  summary, license) are held for human review; other updates pass automated tests only
  ([Maintenance](https://docs.flathub.org/docs/for-app-authors/maintenance);
  [Flathub safety, February 2025](https://docs.flathub.org/blog/app-safety-layered-approach-source-to-user)).
- **Withdrawal.** Flathub can remove a malicious app and "revert, recall, or block broken or
  malicious app updates"; an unmaintained app can be marked end-of-life (same sources).
- **Verified apps.** A blue tick means the developer proved ownership of the app id (a token on
  the domain, a DNS record, or login as the owner of an `io.github.` repository); apps published
  by third parties cannot be verified. Users can limit the remote to verified apps with
  `--subset=verified` ([for users](https://docs.flathub.org/docs/for-users/verification),
  [for authors](https://docs.flathub.org/docs/for-app-authors/verification)). The docs say
  nothing about code review as part of verification.

### Homebrew

- **Review.** Every change to an official repository is a pull request "that a human
  maintainer reviews and merges"; upstream authors cannot publish directly. Each formula pins a
  `sha256` and Homebrew "refuses to install a download whose contents do not match"; changing it
  needs another reviewed pull request ([Security and Supply Chain](https://docs.brew.sh/Homebrew-Security-and-Supply-Chain),
  [Checksum Requirements](https://docs.brew.sh/Checksum-Requirements)).
- **Bar for core.** Open source, a stable versioned release, built from source; binary-only
  software goes to casks ([Acceptable Formulae](https://docs.brew.sh/Acceptable-Formulae)). For a
  cask, "a `sha256` only shows the bytes match the metadata, not who produced them"
  ([Security](https://docs.brew.sh/Homebrew-Security-and-Supply-Chain)).
- **Provenance.** Bottles are built on Homebrew's CI with attestations; verification runs only
  with `HOMEBREW_VERIFY_ATTESTATIONS` and is not the default while it depends on the `gh` tool
  (same page).
- **Third-party taps** "require explicit trust by default" (`brew trust`) (same page).
- **Withdrawal.** `deprecate!` warns; `disable!` makes an install fail with an error; both take
  a date and a reason ([Deprecating, Disabling and Removing](https://docs.brew.sh/Deprecating-Disabling-and-Removing)).

## Verified facts: provenance shown to users

### npm provenance

- Built on GitHub Actions or GitLab CI with cloud runners, signed through Sigstore and logged
  in a public transparency ledger; provenance "does not guarantee the package has no malicious
  code" ([Generating provenance](https://docs.npmjs.com/generating-provenance-statements)).
- npmjs.com shows a green check mark in the Version field; its details give the build
  environment, the workflow run, the **source commit**, the **build file** and the public ledger
  entry. If npm cannot find the linked commit or repository (deleted or made private), an error
  shows at the top of the page. `npm audit signatures` fails on missing or invalid attestations
  ([Viewing provenance](https://docs.npmjs.com/viewing-package-provenance)).
- Packages without provenance simply have no mark (no other state is documented).

### PyPI attestations and verified details

- An attestation binds a file's digest to a Trusted Publisher identity (GitHub Actions,
  GitLab CI/CD, Google Cloud); at most two per file
  ([Attestations](https://docs.pypi.org/attestations/)). A file's page shows whether it has
  attestations ([PyPI blog, Nov 2024](https://blog.pypi.org/posts/2024-11-14-pypi-now-supports-digital-attestations/)).
- Project pages separate **verified** metadata (checked at upload, e.g. the source repository URL
  of a Trusted Publisher) from **unverified** metadata, which is still shown "exactly as provided";
  verification happens once at upload and is not rechecked
  ([Project metadata](https://docs.pypi.org/project_metadata/)).

### VS Code Marketplace

- Every new extension and update is scanned by several antivirus engines and run in a sandboxed
  VM before publication; the Marketplace signs every extension and VS Code checks the signature
  at install; verified malicious extensions are block-listed and "automatically uninstalled";
  since 1.97, the first install from a publisher asks the user to trust that publisher
  ([Extension runtime security](https://code.visualstudio.com/docs/configure/extensions/extension-runtime-security)).
- A verified publisher has proven a domain over six months old and had an extension listed for
  six months; renaming the publisher revokes the badge
  ([Publishing extensions](https://code.visualstudio.com/api/working-with-extensions/publishing-extension)).
- `extensions.allowed` lists publishers, extensions or exact versions ("Version ranges are not
  supported"); an installed extension that is no longer allowed is disabled, not uninstalled
  ([Enterprise: extensions](https://code.visualstudio.com/docs/enterprise/extensions)).

### GitHub artifact attestations

- An attestation records the workflow, repository, commit SHA and trigger for an artifact's
  digest, signed with Sigstore; public repositories also write to a public transparency log.
  "Artifact attestations are not a guarantee that an artifact is secure", and "Generating
  attestations alone doesn't provide any security benefit": they must be verified
  ([Artifact attestations](https://docs.github.com/en/actions/concepts/security/artifact-attestations)).
- `gh attestation verify` needs `--owner` or `--repo`; the signer workflow should also be pinned
  (`--signer-workflow`, `--cert-identity`), and for a reusable workflow the reusable workflow is
  the signer. `--bundle` verifies against an attestation stored on disk instead of the API
  ([gh manual](https://cli.github.com/manual/gh_attestation_verify)). Attestations are listed in
  the repository's Actions tab ([Using attestations](https://docs.github.com/en/actions/how-tos/secure-your-work/use-artifact-attestations/use-artifact-attestations)).

## Comparison

| Ecosystem | Entry pins | Review | Who | Bad version | Updates of reviewed items | Unverified source shown as |
|---|---|---|---|---|---|---|
| Obsidian | repo, not bytes | automated every version; manual for popular/flagged (since 05/2026) | Obsidian staff | per-version deprecation disables it until update | manual, never automatic | Restricted Mode; scorecard |
| Thunderstore | immutable versioned zip | automated flags, moderator queue | site and community moderators | deprecate / reject (installed copies stay) / delete | via mod manager | free-text `website_url` |
| Modrinth | version files with hashes | project at submission; scanner | content moderators | removal of project and author's projects | not documented | not documented |
| JetBrains | signed version | every version, automated + manual | JetBrains staff | hide/delete; backend "broken" mark disables on relaunch | reviewed before public | warning dialog for unsigned |
| Mozilla AMO | signed version | automated, human at any time; Recommended: before listing | Mozilla staff | per-version soft block (user confirms) or hard block | automatic; new permissions ask | n/a (all signed) |
| Flathub | built from pinned sources | human at submission; held for permission/metadata changes | volunteers, moderators | revert, recall, block; EOL | automatic build, 1-2 h | no blue tick |
| Homebrew | `sha256` per version | every change a maintainer-merged PR | maintainers | `deprecate!` warns, `disable!` blocks | each one reviewed | third-party taps need `brew trust` |
| npm | provenance per version | none (registry) | n/a | n/a | n/a | no check mark; error if commit missing |
| PyPI | attestation per file | none (registry) | n/a | n/a | n/a | "unverified" metadata shown as given |
| VS Code | signed version | AV engines + sandbox VM every version | Microsoft | block list, auto-uninstall | automatic | no verified badge; publisher trust dialog |

## What fits native DLLs that cannot be sandboxed (inferences)

1. **Defences that rely on a sandbox do not carry over.** Flathub's held permission changes,
   Firefox's permission prompts, VS Code's run in a sandboxed VM and Obsidian's planned capability
   disclosures all assume the host can see or limit what code does. An Anvil plugin runs with the
   game's full rights, which is Obsidian's stated position ("cannot reliably restrict") and
   JetBrains' in practice. What stays useful is review of source and bytes, provenance, and
   withdrawal.
2. **Review every listed version, as the settled frame already does.** Modrinth's incident and
   Obsidian's old practice show what approval of a project once leads to. Exact folder hashes
   in a file changed only by merged pull requests is Homebrew's model and, with JetBrains', the
   strictest found.
3. **A review bar for other authors** that a reviewer can apply without running the code, drawn
   from the rules above:
   - public, readable source at a tagged commit; no obfuscation (Thunderstore, Mozilla);
   - every DLL in the folder built in CI from that commit with a GitHub attestation, checked
     with the repository *and* the signer workflow pinned (gh manual); a folder whose DLLs have
     no attestation is not listed (Flathub, Homebrew: built from source);
   - no code downloaded and run at runtime, no self-update (Thunderstore, Mozilla);
   - network use and data collection disclosed (Modrinth 1.11, JetBrains);
   - for each new version, a reviewed source diff from the last listed version (Homebrew's pull
     request per change), so the bar for an update is the diff, not the whole plugin again;
   - JetBrains' new rules (raw IP endpoints, TLS weakening, handling of secrets) as concrete
     things to grep for. An antivirus scan is a weak extra signal; Homebrew calls notarisation
     "an automated malware check, not a source review".
   Author identity (a verified GitHub owner, as Obsidian and Flathub check) helps to reach the
   author, but every owner says it is not a safety claim.
4. **Entry format.** Pin the bytes and record why they were trusted. Per entry: plugin id,
   version, folder hash; the source (repository, commit, tag) and the SHA-256 of each attested
   DLL; the Workshop item id; the reviewing pull request; the date listed. A withdrawn version
   stays in the file with a reason and a date (Obsidian's removed list keeps a `reason`,
   Homebrew's `disable!` takes `date` and `because`), so Anvil can still warn about it; deleting
   the entry would only stop automatic approval, as settled. No version ranges (VS Code's
   allow-list lists versions one by one).
5. **Withdrawal.** The settled "warn and offer to revoke, never revoke remotely" sits between
   Thunderstore's rejection (installed copies stay, silently) and Mozilla's soft block (disabled
   until the user confirms). The lessons: mark a version, not the whole plugin (Mozilla,
   Obsidian); tell the player why (the reason field); and have a fast path, since Modrinth took
   four days and JetBrains acted the day after the report. A known bad hash that was never listed
   (a community plugin) may also deserve a withdrawn entry, as Mozilla can block self-distributed
   add-ons that were never listed on AMO.
6. **Showing sources.** The three settled levels map onto what others show:
   - *verified source*: npm's mark with source commit and build file, and like npm an error when
     the commit or repository has gone;
   - *declared but unverified*: PyPI shows unverified metadata as given, labelled as unverified,
     next to verified data; `plugin.toml`'s `repository` is that case;
   - *no source*: a warning at a decision, as JetBrains warns at install of an unsigned plugin and
     VS Code asks at the first install from a publisher, not at every start.
   Every wording should say that a verified source shows where the DLL came from, not that it is
   safe (GitHub, npm).
7. **Updates without asking** are safe in the others only where each version was reviewed
   (Homebrew, JetBrains). Obsidian, which scanned only first versions until 2026, does not update
   automatically "for security purposes". So the opt-in should approve exactly the listed hashes,
   never "newer versions of a listed plugin", which the settled frame already says.

## Open questions

- **Verifying attestations in Anvil without the network or `gh`.** `gh attestation verify
  --bundle` works offline from a stored bundle, but Sigstore verification also needs trusted root
  material, and Homebrew keeps verification off by default because it depends on `gh`. Whether
  Anvil ships a bundle in the plugin folder and a verifier of its own, or the list's CI verifies
  and the list records the result, is a design question for the attestation ticket.
- **Who reviews and how fast.** Every ecosystem with per-version review has paid staff
  (JetBrains, Mozilla) or many maintainers (Homebrew). A small team needs a published review bar
  and a target time, or authors will ship unlisted.
- **Does a withdrawn entry need the list to be fetched at start?** Warning a player about a
  withdrawn version means reading the list; Anvil uses the network only with consent (§19,
  ADR 0005, ADR 0006), so when the warning can appear depends on that consent.
