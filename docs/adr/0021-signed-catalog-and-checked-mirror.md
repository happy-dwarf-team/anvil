# The catalog files are signed with an offline key, and the download mirror is checked against GitHub

Status: **accepted** (2026-12-03) by the maintainer (anvil#731), who chose to sign `plugins.json` too, to keep the sequence floor per game folder and to keep the primary key on a hardware token. Built: the envelopes, `update.py --add-key`, `--sign` and `--check` and the core's check (anvil#752), the weekly mirror check (anvil#755), and the readers in the Manager and the overlay with `catalog-seen.toml` (anvil#757). Amended (2026-12-10) by the maintainer: the recovery key is on a second hardware token (point 3). Both keys were made that day and `catalog/keys.json` lists them. `release.yml`'s refusal of a release without verifying envelopes (anvil#759) follows. The steps left are in "The maintainer's steps".

The team's list (`catalog/trusted.json`, [ADR 0016](0016-team-reviewed-plugin-list.md)) decides what Anvil approves for every player who turned on **Approve from the team's list**, and the catalog (`catalog/plugins.json`, [ADR 0002](0002-manager-plugin-catalog.md)) decides which zip the Manager installs into `anvil/plugins`, where a plugin loads without an approval. Both are read from `main` over HTTPS, and nothing but the repository's own rules stands between a commit on `main` and what players run. The download mirror `dl.happydwarf.dev` serves `AnvilManager.exe` to players who reach GitHub badly, and after the upload nothing checks it. This ADR decides a signature on the two catalog files that a merge alone cannot produce, and checks of the mirror that do not trust the mirror.

How to read the evidence. **[code]**: read in this repository on `main` at e669235. **[docs]**: read in a provider's documentation. **[hypothesis]**: not checked.

## What is verified today

| What | Checked against | When, and by whom | What it leaves open |
| --- | --- | --- | --- |
| Release files (`anvil-windows-x64.zip`, `AnvilManager.exe`, the SDK zip) | `SHA256SUMS.txt` of the same release, and a build provenance attestation (`actions/attest-build-provenance` in `release.yml`) [code] | Only when a person runs `gh attestation verify` or compares the sums; Anvil checks none of its own files, and they are not code-signed ([#157](https://github.com/happy-dwarf-team/anvil/issues/157)) | The sums sit next to the files they describe |
| The mirror `dl.happydwarf.dev/anvil/<version>/` and `…/latest/` (R2 bucket `happydwarf-dl`) | The GitHub release: `mirror.yml` copies `AnvilManager.exe` and `SHA256SUMS.txt` from the published release and downloads them back through the public domain, failing unless the SHA-256 equals the release's [code] | Once, right after the upload | Afterwards nothing; the `SHA256SUMS.txt` beside the mirrored exe comes from the same bucket, so whoever can write the bucket can change both; the attestation check the website offers needs GitHub, which the mirror's players reach badly (the reason for the mirror) |
| A catalog zip the Manager downloads | The pin in `plugins.json`: URL on `github.com/happy-dwarf-team/<repo>/releases/download/`, size and SHA-256; the pin changed only through a pull request whose CI ran `gh attestation verify` with the repository, signer workflow, runner and commit pinned (`catalog/update.py`) [code] | At every download, by the Manager | The pins are only as good as the copy of `plugins.json` the Manager read |
| `plugins.json` and `trusted.json` themselves | Their schema; HTTPS to `raw.githubusercontent.com` with WinHTTP's default certificate checks (`src/net/https.cpp`, no pinning) [code] | At every fetch; the built-in copies are part of the release's bytes | Anyone who can put a commit on `main` changes them: an owner's token, a session or a workflow working with it, a compromised account, a merge by mistake. CODEOWNERS and ADR 0016 point 8 are rules, not checks, and the list's CI accepts a well-formed entry for any attested release. Also anything that can answer for the host: a TLS-intercepting proxy whose root the player installed |
| What loads | `trust.toml`'s folder hashes against the mod folder and the approved copy [code] | At every start, by the loader | The loader never reads the list or the catalog (ADR 0016 point 17) |

## Decision

1. **Both catalog files get a signed envelope next to them.** `catalog/trusted.signed.json` and `catalog/plugins.signed.json` carry the file's exact bytes and the signatures over them:

   ```json
   {
     "schema": 1,
     "file": "trusted.json",
     "sequence": 17,
     "payload": "…base64 of trusted.json's bytes…",
     "signatures": [
       {"key": "3f9a0c2d7b61e845", "signature": "…base64 of 64 bytes, r then s…"}
     ]
   }
   ```

   A signature covers the message `anvil-catalog-signature-v1\nfile <file>\nsequence <n>\nsha256 <64 lower-case hex of the payload>\n`, so it names its file and its sequence and cannot be moved to the other file or another number. The plain files stay on `main` unchanged: readers up to 1.29 read them, reviewers diff them, and CI checks that each envelope's payload equals its file byte for byte. One envelope is one request, so a reader never pairs a signature and a file from two commits, which GitHub's cache of `raw.githubusercontent.com` (minutes) would otherwise allow right after a merge.

2. **ECDSA P-256 with SHA-256, verified by Windows.** The Manager and `anvil_trusted` (which the overlay links) verify with CNG (`BCryptImportKeyPair`, `BCryptVerifySignature`), from `bcrypt.dll`, which `anvil_core` already links for SHA-256. Anvil carries no signature code of its own, which keeps ADR 0016 point 4's rule against a hand-written verifier, and P-256 keys can live on common hardware tokens. Wine implements CNG's ECDSA [hypothesis: to be checked under Proton before building].

3. **Two keys, both offline, both public keys in every release.**
   - **Primary:** generated on a hardware token (a PIV slot), so it never exists as a file; the token asks for its PIN and a touch at every signature.
   - **Recovery:** generated the same way on a second hardware token, kept in another place than the first and used only when the primary is lost or compromised (amended 2026-12-10; it was an encrypted file made on a computer without a network). It never exists as a file either, so it has no copy.
   - `catalog/keys.json` lists the public keys: `{"keys": [{"id": "…16 hex…", "p256": "04…130 hex…", "role": "primary" | "recovery", "added": "YYYY-MM-DD"}]}`. A key's `id` is the first 16 hex digits of the SHA-256 of its 65-byte uncompressed point. The build compiles the list into `anvil_trusted`, as it compiles the built-in copy of the list.
   - No private key ever goes into a repository secret, a CI runner, a file in a repository, or the environment of an agent or a workflow. CI only verifies.

4. **What a reader accepts.** A fetched envelope replaces the copy in use only when all of these hold: it parses and has `schema` 1 and the expected `file`; at least one signature is by a key the reader knows and verifies (signatures by unknown keys are passed by); the payload validates as today (ADR 0016 point 5, ADR 0002); and its `sequence` is not lower than the built-in envelope's, the highest this program accepted in this run, or the highest recorded for this game folder in `anvil/data/anvil/catalog-seen.toml` (written by the Manager and the overlay under ADR 0013's one-writer rule, like the other files of design §14.2).

5. **A missing or bad signature approves nothing and changes nothing.** A 404, an envelope that does not parse, no verifying signature, a payload that differs from what was signed or an older `sequence` are handled as a list that does not validate is today (ADR 0016 point 18): the fetched copy replaces nothing, nothing is approved automatically, warnings come from the copy in use, and the Catalog tab keeps the catalog in use. `anvil.log` names which check failed; the From mods line says "The team's list didn't pass Anvil's signature check, so it approved nothing." and the Catalog tab "The list from GitHub didn't pass Anvil's signature check, so it wasn't used." (amended when built: the tab calls the catalog "the list", and its status line already names the list in use, which is not the built-in one after an earlier fetch in the same run passed). There is no fallback to the plain file and no retry. The built-in envelopes are not verified at run time: `release.yml` refuses to build a release whose envelopes do not verify, so they are as good as the release's bytes.

6. **Requests stay as they are, one file each.** Readers from the release that verifies fetch `…/main/catalog/trusted.signed.json` and, in the Manager, `…/main/catalog/plugins.signed.json`, in place of the plain files, from the same host, at the same moments, under the same consents (ADR 0016 point 27, [ADR 0006](0006-catalog-check-at-start.md)). GitHub learns nothing new.

7. **How `catalog/update.py` signs.** The maintainer runs `python -X utf8 -I catalog/update.py --sign` as the last commit of a `chore(catalog)` pull request, before merging it:
   - it takes the next `sequence` (the higher of the two envelopes on `origin/main`, plus one) and builds both envelopes from the files as they are, so the two always carry the same number;
   - it runs the command named by the maintainer's own environment variable `ANVIL_CATALOG_SIGNER` once per envelope, with the message on standard input, and reads a DER ECDSA signature from standard output (`catalog/yubikey_signer.py` for a YubiKey, the primary's or the recovery one). `update.py` never reads a key, a PIN or a passphrase;
   - it converts each signature to `r || s`, verifies it against `keys.json` before writing anything, and writes the envelopes. `--sign --key <id>` picks the key when the signer holds several.
   - Two list pull requests in flight: the second is rebased after the first merges and signed again, which `--sign` does.

8. **How CI checks it.** `update.py --check` (the list's required check) verifies with the runner's `openssl`: each envelope's payload equals its file; each signature is by a key in `keys.json` and verifies; when either file changed against the base, both envelopes carry a `sequence` above the base's. A pull request that changes `trusted.json` or `plugins.json` without new valid envelopes fails, so only the holder of a key can make a change that clients accept, and a merge that bypassed CI is still refused by every reader. `keys.json` changes only on the maintainer's merge (CODEOWNERS covers `catalog/`); CI refuses removing a key that signs the envelopes on the base.

9. **Rotation and compromise.**
   - **A new key** reaches readers in a release whose `keys.json` holds it. While releases without it are still supported, `--sign` signs with the old and the new key; once the oldest supported release knows the new key, the old one signs no more and a later release drops it.
   - **A lost token:** the recovery key signs, and the next release adds a new primary.
   - **A compromised key:** the other key signs, and a release without the compromised key follows at once, outside the usual bundle pace. Releases that still know it accept its signatures until the player updates; to use it, an attacker also needs to serve the file, from `main` or the host. The release notes say so.

10. **The mirror is checked against GitHub, not against itself.**
    - **Periodically.** `mirror.yml` gets a weekly schedule, next to `catalog/weekly.py`, that downloads `AnvilManager.exe` and `SHA256SUMS.txt` of every mirrored release and of `latest/` through `dl.happydwarf.dev` and compares them with the GitHub release; a difference opens an issue, as the list's weekly check does. It reads only public URLs and needs no R2 secret.
    - **Where the player downloads.** The install page that links the mirror (anvil-website, `zh-cn/install`) shows the SHA-256 of `AnvilManager.exe` taken from the GitHub release when the site is built, never from the mirror, with the command that computes it (`Get-FileHash .\AnvilManager.exe`), and links the versioned path `anvil/<version>/AnvilManager.exe` rather than `latest/`. The page is served by GitHub Pages, which the mirror's credentials cannot change.
    - **Write-once versions.** R2 bucket lock rules with indefinite retention on the version prefixes (`anvil/0` to `anvil/9`) make a mirrored version impossible to overwrite or delete, while `anvil/latest/` stays writable [docs: R2 "Bucket locks"; a blocked write fails with HTTP 409 and the object is not modified]. The R2 token of `mirror.yml` (Object Read & Write on that bucket) cannot change lock rules. A re-run of `mirror.yml` for a version already mirrored compares before it uploads and skips identical bytes, so a 409 means different bytes, which fails the job.
    - The mirror is not signed with the catalog key, and Anvil does not check its own downloads: a player cannot check an ECDSA signature by hand, Authenticode stays decided against (#157), and the Manager as an updater is out of scope.

11. **What does not change.** The loader, `version.dll` and `anvil-game` read neither file. `anvil check` reads its built-in copies only. Plugins get no API. ADR 0016's rules on what the list approves, its retention and its finality stand.

## The maintainer's steps

Each needs the maintainer's own accounts and devices. Steps 1 and 2 were done on 2026-12-10, and 3 and 4 are the pull request that records it; 5 and 6 are left.

1. **The primary key.** On a PIV hardware token that supports ECC P-256, change the default PIN, PUK and management key, then generate the key on the device, for example `ykman piv keys generate --algorithm ECCP256 --pin-policy ALWAYS --touch-policy ALWAYS 9c primary.pub.pem`. The signing tool needs no certificate in the slot.
2. **The recovery key.** The same on a second token (`recovery.pub.pem`), kept in another place than the first.
3. **The public keys** (`primary.pub.pem`, `recovery.pub.pem`; public, safe to share) go to a pull request that adds them to `catalog/keys.json` (`update.py --add-key <pem>`), which the maintainer merges.
4. **The signer.** Install `yubico-piv-tool`, set `ANVIL_CATALOG_SIGNER` to `python -X utf8 -I catalog/yubikey_signer.py` in their own shell, run `update.py --sign` and merge the first envelopes together with the keys: once `keys.json` lists a key, CI requires the envelopes.
5. **Cloudflare.** In the dashboard or with their own `wrangler` login: bucket lock rules on `happydwarf-dl` for the prefixes `anvil/0` … `anvil/9` with indefinite retention; check that the R2 token in the repository's secrets still has Object Read & Write on that bucket only. No DNS record changes, and no repository secret is added or changed.
6. **The release** whose Manager and overlay require the envelopes is approved like any other bundled release.

## Order

1. `keys.json`, the envelopes, `update.py --sign` and the CI check: readers are unchanged, and every catalog change from then on is signed.
2. A release whose Manager and overlay fetch and verify the envelopes, and whose `release.yml` refuses unsigned built-in copies.
3. The mirror's weekly check and the lock rules (independent of 1 and 2).
4. The install page's hash line and versioned link, in anvil-website, with the safety page there that describes the mirror.

Until `catalog/keys.json` holds the maintainer's keys, step 1's CI check does not require envelopes, and a build whose `keys.json` holds no key reads the plain files as 1.29's readers do and says so in `anvil.log`. `release.yml` refuses to build a release whose `keys.json` lacks a primary and a recovery key or whose envelopes do not verify, so no release ships that way: the release that brings step 2 waits for the maintainer's steps 1 to 4.

## Compatibility

- **Readers up to 1.29** read the plain files as before and are not protected; the release notes of the release that verifies recommend updating.
- **ADR 0016** is amended where it names the request (point 27: the envelope's URL), the copies (point 18: a fetched copy also needs its signature) and point 4 (Anvil verifies a signature with the system's CNG; it still carries no Sigstore code). **ADR 0002**: a fetched catalog needs its signature.
- **Formats:** the envelopes and `keys.json` are new files; `trusted.json` and `plugins.json` do not change, so their `schema` stays.
- **A downgrade** to a release without verification reads the plain files, as today.

## Considered options

- *Sign with CI's identity (Sigstore, keyless).* Rejected: CI signs whatever is merged, so it adds nothing against a bad merge, and Sigstore verification in Anvil stays deferred (ADR 0016 point 4).
- *A key in a repository secret, used by a workflow.* Rejected: anyone who can merge to `main` can make the workflow sign.
- *Ed25519 (minisign, SSH signatures) or OpenPGP.* Rejected: CNG verifies neither, so Anvil would carry a verifier library.
- *A detached signature file fetched separately.* Rejected: two requests can see two commits through GitHub's cache, and a correct list would fail after each merge.
- *A signature field inside `trusted.json`.* Rejected: it needs a canonical JSON form that every writer and reader agrees on.
- *An expiry in the envelope, re-signed on a schedule.* Deferred: it detects a reader kept on an old list, but needs a person with the token every few weeks, or an online key; see Limits.
- *Pinning GitHub's TLS certificate.* Rejected: GitHub rotates certificates, and a pin would break readers without warning.
- *Serving the list from the mirror.* Still rejected for the player's privacy (ADR 0016, "A mirror of the list on the team's own server"); signatures would make it safe, not private.

## Consequences

- Every catalog change needs the maintainer with the token, which point 8 of ADR 0016 already asks for by rule; agents prepare the pull request and cannot finish it.
- A reader that sees a forged or tampered list approves nothing and installs nothing new, and says why.
- Losing both tokens stops all catalog changes for readers until a release with a new key. Neither key can be copied, so when one token is lost the next release adds a key on a new one.

## Limits

- A reader kept on an old signed list (a freeze) is not detected beyond its sequence floor; it needs control of GitHub's host or the player's TLS.
- Releases that know a compromised key accept it until updated.
- A signature proves that the key's holder released the list, not that its review was right.
- The mirror's `latest/` stays writable by the mirror's token; the weekly check finds a change within a week, and the install page's hash shows it at once.
- Nothing here protects a player who downloads from somewhere else than GitHub or the mirror.
