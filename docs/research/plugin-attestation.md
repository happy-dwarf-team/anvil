# GitHub artifact attestations as proof of a plugin DLL's source

Research note for [issue #636](https://github.com/happy-dwarf-team/anvil/issues/636), a
ticket of the map [#635](https://github.com/happy-dwarf-team/anvil/issues/635) (trusted
plugin list and source attestation). Researched 2026-12-01. The game was not run.

The question: Anvil wants to show a player that a plugin DLL with a given SHA-256 was
built from repository X at commit Y, and to warn when it cannot. What does GitHub's
artifact attestation (Sigstore build provenance) give for that, and who can check it
where?

Sections: **short answer**, **verified facts** (each with its source; "observed" means
run here on 2026-12-01), **inferences** (reasoning from the facts, not observed),
**open questions and experiments**.

Experiments used Anvil 1.28.0's own release: `AnvilManager.exe` (SHA-256
`d5aa2476…d311ba86`), its attestation bundle from the API, `gh` 2.100.0 on Windows 11,
and a small Rust probe built on `sigstore-verify` 0.17.0. The `gh` source quoted below
is tag v2.106.0, the latest release on that day.

## Short answer

- **What it proves.** A verified attestation binds a SHA-256 to a short-lived
  certificate whose fields come from GitHub's OIDC token: the source repository (URL
  and numeric id), the commit, the ref, the workflow file and its commit, the trigger,
  the run, and whether the runner was GitHub-hosted or self-hosted. The workflow cannot
  forge those fields. It does **not** prove that the source is benign, that the
  workflow compiled the DLL from that source (a workflow can attest any bytes it holds),
  or anything about a self-hosted runner. GitHub's own words: attestations "do not
  certify that an artifact is secure".
- **Today's team releases attest the zip, not the DLL or the folder.** A Workshop
  folder is the zip's folder unpacked, so the DLL's own SHA-256 is no subject of any
  attestation yet. The release workflows would have to attest the files of the plugin
  folder (up to 1024 subjects per attestation) for a DLL in a mod to be checkable.
- **Offline verification works.** The bundle is one 11 KB JSON file that carries the
  certificate, the DSSE-signed statement, the Rekor entry with its inclusion proof and
  checkpoint, and a signed entry timestamp. It can travel inside a plugin folder and be
  verified with no network, given a **trusted root** (35 KB). The trusted root is the
  hard part: Sigstore rotates keys "a few times per year", a stale root rejects
  attestations signed after a rotation, and a root shipped offline cannot learn of a
  revocation.
- **A native verifier is still a lot of security-critical code.** There is no C or C++
  Sigstore client. A complete check needs X.509 chain validation, SCT verification,
  ECDSA P-256/P-384, DSSE, RFC 8785 canonical JSON for the SET, RFC 6962 Merkle proofs,
  signed-note checkpoints (Ed25519 for the new Rekor v2 log, which Windows CNG does not
  offer) and RFC 3161 timestamps for Rekor v2 bundles. ADR 0002's judgement holds for
  code we would write. A **maintained library** changes the picture: the Sigstore
  organisation's `sigstore-verify` crate verified the Anvil bundle offline in a 1.7 MB
  size-optimised executable (182 crates). `sigstore-rs` is not usable: its bundle
  verifier skips the inclusion proof and the SET. There is no safe "smaller subset":
  every skipped step lets a forged bundle through.
- **The REST API by digest.** `GET /repos/{owner}/{repo}/attestations/sha256:{digest}`
  answers without a token for a public repository (observed; 60 requests per hour per
  IP) and returns the bundle inline. The `/orgs/…` and `/users/…` lookups need a token
  (observed: 401). A lookup tells GitHub the player's IP address and the exact digest,
  that is which version of which plugin the player has. It is a network request, so
  under §19 it needs the player's consent, and its answer still has to be verified.
- **Our CI can verify any public repository.** `gh attestation verify <file> --repo
  <owner>/<repo> --signer-workflow <owner>/<repo>/.github/workflows/<file>
  --deny-self-hosted-runners --format json` checks the signature chain and the identity,
  and its JSON gives the commit, ref, repository id and run to record in the trusted
  list. This needs no Sigstore code in Anvil: the Manager compares a folder hash with
  the list.
- **Authors without GitHub Actions.** Sigstore's Fulcio also issues certificates for
  GitLab, Buildkite, CircleCI, Codefresh and Buddy pipelines, so other hosted CI can
  produce the same kind of proof, but `gh` and a "GitHub repo + commit" display assume
  GitHub's issuer. A local build has no workload identity and cannot prove its source;
  at most a person signs it. A reproducible build can be rebuilt and attested by a CI
  that does have the identity; whether MSVC plugin DLLs reproduce bit for bit is not
  established.

## Verified facts

### 1. What a verified attestation contains and proves

1. **Observed: the bundle of Anvil 1.28.0.** `gh attestation download AnvilManager.exe
   -R happy-dwarf-team/anvil` wrote one bundle, media type
   `application/vnd.dev.sigstore.bundle.v0.3+json`, with `verificationMaterial`
   (`certificate`, `tlogEntries`, `timestampVerificationData`) and a `dsseEnvelope`.
   The envelope's payload is an in-toto Statement v1 with predicate type
   `https://slsa.dev/provenance/v1` and **three subjects**: `anvil-windows-x64.zip`,
   `AnvilManager.exe` and `anvil-sdk-windows-x64.zip`, each by SHA-256. One attestation
   covers every file the release workflow named
   ([`release.yml`](../../.github/workflows/release.yml), step "Attest build provenance").
2. **Observed: the verified certificate fields.** `gh attestation verify … --format json`
   printed, among others: `sourceRepositoryURI`
   `https://github.com/happy-dwarf-team/anvil`, `sourceRepositoryIdentifier` (the numeric
   repository id), `sourceRepositoryDigest` (the commit `c353506b…`),
   `sourceRepositoryRef` `refs/heads/main`, `buildSignerURI` and
   `subjectAlternativeName` (the workflow file at a ref),
   `buildSignerDigest` (the workflow's commit), `buildTrigger` `push`,
   `runInvocationURI` (the run and attempt), `runnerEnvironment` `github-hosted`,
   `sourceRepositoryVisibilityAtSigning` `public`, and issuer
   `https://token.actions.githubusercontent.com`. The leaf certificate was valid for
   ten minutes (`notBefore` 03:12:25, `notAfter` 03:22:25 UTC), with a P-256 key,
   issued by `sigstore-intermediate` with ECDSA-SHA384.
3. **These fields come from the OIDC token, the predicate does not.** Fulcio's OID
   directory maps each extension (Build Signer URI and Digest, Runner Environment,
   Source Repository URI, Digest, Ref, Identifier, Owner, Build Trigger, Run Invocation
   URI, Visibility At Signing) to a claim of the CI provider's OIDC token
   ([Fulcio `docs/oid-info.md`](https://github.com/sigstore/fulcio/blob/main/docs/oid-info.md)).
   `gh attestation verify --help` says that "only the `signature.certificate` and the
   `verifiedTimestamps` properties contain values that cannot be manipulated by the
   workflow", and that if an attacker gains access to the workflow's execution context
   "they could then falsify the contents of the `statement.predicate`" (`gh` 2.100.0,
   [`verify` command source](https://github.com/cli/cli/tree/v2.106.0/pkg/cmd/attestation/verify)).
4. **GitHub's statement of limits.** "Artifact attestations do not certify that an
   artifact is secure"; they link it to its source code and build instructions, and the
   consumer defines the policy. Attestations alone give SLSA v1.0 Build Level 2; Build
   Level 3 needs the build in a reusable workflow that isolates it from the caller
   ([GitHub: Artifact attestations](https://docs.github.com/en/actions/concepts/security/artifact-attestations)).
5. **Self-hosted runners verify by default.** `gh attestation verify` has
   `--deny-self-hosted-runners` to "fail verification for attestations generated on
   self-hosted runners"; without it, the `runnerEnvironment` field is not matched
   (`gh` [`policy.go`](https://github.com/cli/cli/blob/v2.106.0/pkg/cmd/attestation/verify/policy.go)).
6. **Which Sigstore instance.** Public repositories sign with the Sigstore Public Good
   Instance and the bundle is "written to a publicly readable, immutable transparency
   log"; private repositories use GitHub's own instance, which has no transparency log
   ([GitHub: Artifact attestations](https://docs.github.com/en/actions/concepts/security/artifact-attestations)).
   Attestations are available for public repositories on every current plan; private
   ones need GitHub Enterprise Cloud
   ([`actions/attest-build-provenance`](https://github.com/actions/attest-build-provenance)).
7. **Renames.** Offline verification checks `-R` only against names in the certificate,
   so "the command can't detect whether the repository or owner has since been
   renamed", and a new repository reusing an old name cannot be told apart without
   comparing `sourceRepositoryIdentifier` with the id the API gives for the name
   ([GitHub: Verifying attestations offline](https://docs.github.com/en/actions/how-tos/security-for-github-actions/using-artifact-attestations/verifying-attestations-offline)).

### 2. What the team attests today

8. Bellows, Tongs and the plugin template attest only their release zip:
   `subject-path: dist/bellows-windows-x64.zip`, `dist/tongs-windows-x64.zip`,
   `dist/*.zip` (their `release.yml`, read through the GitHub API).
9. Bellows' `workshop-publish.yml` downloads the release zip, runs `gh attestation
   verify` on it with `--signer-workflow …/release.yml`, unzips it and moves its
   `bellows/` folder to `workshop/anvil/bellows` before uploading. The Workshop folder's
   files are therefore the zip's files, but no attestation names them one by one.
10. `actions/attest` (which `attest-build-provenance` v4 wraps) takes `subject-path`
    ("may contain a glob pattern or list of paths"), or `subject-digest` in the form
    `sha256:hex_digest` with a `subject-name`, or a `subject-checksums` file; "No more
    than 1024 subjects can be attested at the same time". It needs the permissions
    `id-token: write`, `attestations: write` and `artifact-metadata: write`, and uploads
    the attestation to the GitHub attestations API
    ([`actions/attest` README](https://github.com/actions/attest)).
11. An in-toto DigestSet maps an algorithm name to a digest; besides the standard hashes
    it defines `dirHash1`, a hash over a file tree (sorted `sha256sum` lines). Anvil's
    folder hash (design §14.1) is a different function: it adds sizes and NUL
    separators and lower-cases paths
    ([in-toto `digest_set.md`](https://github.com/in-toto/attestation/blob/main/spec/v1/digest_set.md)).

### 3. Offline verification of a bundle that travels with the plugin

12. **Observed: offline verification.** With the downloaded bundle and
    `gh attestation trusted-root > trusted_root.jsonl`,
    `gh attestation verify AnvilManager.exe -R happy-dwarf-team/anvil --bundle <bundle>
    --custom-trusted-root trusted_root.jsonl --signer-workflow
    happy-dwarf-team/anvil/.github/workflows/release.yml --source-ref refs/heads/main
    --deny-self-hosted-runners` exited 0. A truncated copy of the file and
    `-R happy-dwarf-team/bellows` both failed. GitHub documents the same three-step
    procedure: download the bundle and the trusted root online, verify offline
    ([GitHub: Verifying attestations offline](https://docs.github.com/en/actions/how-tos/security-for-github-actions/using-artifact-attestations/verifying-attestations-offline)).
13. **Observed: sizes.** The bundle is 11,284 bytes. Its Rekor entry has an inclusion
    proof of 24 hashes for a tree of about 4.07 billion entries, a checkpoint signed by
    `rekor.sigstore.dev`, and an `inclusionPromise` (signed entry timestamp). The trusted
    root is 34,634 bytes in two JSON lines: the Public Good Instance and GitHub's
    instance.
14. **Observed: the trusted root's contents.** Public Good: two Fulcio CAs (one ended
    2022-12-31), two CT logs, two Rekor logs (`rekor.sigstore.dev`, ECDSA P-256, from
    2021-01-12; `log2025-1.rekor.sigstore.dev`, **Ed25519**, from 2025-09-23) and a
    timestamp authority from 2025-07-04. GitHub's instance: six successive Fulcio CAs
    and six timestamp authorities with overlapping validity windows of five to eight months
    each (2023-10-27 to 2024-05-25, … , from 2026-06-12, open).
15. **Rotation and revocation.** GitHub: generate a new trusted root whenever you import
    new signed material; the key material "has no built-in expiration", so artifacts
    signed before the file was made keep verifying, and artifacts signed after it verify
    "until the Sigstore instance rotates its keys", which "typically happens a few times
    per year". "You will not know if key material has been revoked since you last
    generated the trusted root file"
    ([GitHub: Verifying attestations offline](https://docs.github.com/en/actions/how-tos/security-for-github-actions/using-artifact-attestations/verifying-attestations-offline)).
    `gh attestation trusted-root` fetches the root through TUF, with `--tuf-root` for a
    root.json "securely obtained out-of-band" (`gh attestation trusted-root --help`).
16. **Rekor v2 changes the bundle.** For the tile-based Rekor v2, "Rekor will no longer
    return SignedEntryTimestamps"; `integrated_time` "will always be `0`. It MUST be
    ignored and clients MUST use an RFC3161 timestamp"
    ([rekor-tiles `CLIENTS.md`](https://github.com/sigstore/rekor-tiles/blob/main/CLIENTS.md)).
    A verifier written for today's v1 bundles needs RFC 3161 (CMS) timestamp
    verification and Ed25519 checkpoints for v2 bundles.
17. **What `gh` requires.** For the Public Good Instance with a custom trusted root, `gh`
    builds its sigstore-go verifier with `WithSignedCertificateTimestamps(1)`,
    `WithTransparencyLog(1)` and `WithObserverTimestamps(1)`; for GitHub's instance with
    `WithSignedTimestamps(1)`
    ([`sigstore.go`](https://github.com/cli/cli/blob/v2.106.0/pkg/cmd/attestation/verification/sigstore.go)).
    So a complete verifier checks an SCT, a log entry and a verified time, not only the
    signature.

### 4. Native verifier libraries

18. **No C or C++ client.** Sigstore lists clients for Go, Java, JavaScript, Python,
    Ruby and Rust ([Sigstore language clients](https://docs.sigstore.dev/language_clients/language_client_overview/));
    a search found no C++ client.
19. **sigstore-go** (v1.4.1, 2026-11-22) "is considered stable and ready for production
    use" and passes the sigstore-conformance suite; it supports custom trusted roots and
    TUF ([README](https://github.com/sigstore/sigstore-go)). `gh` verifies with it. Its
    verification packages (`pkg/verify`, `root`, `bundle`, `tlog`, `fulcio`) are about
    210 KB of Go source over some 20 direct dependencies (measured from the v1.4.1 tree
    and `go.mod`). Go would reach the Manager only as a separate executable or a
    `c-shared` DLL with its own runtime. The `gh` executable on this machine is 43 MB,
    for the whole CLI.
20. **sigstore-rs** (v0.15.1, 2026-11-22): the README says it "is under active
    development and will not be considered stable until the 1.0 release" and "does not
    handle verification of attestations yet". Its bundle verifier at `main` has the
    steps "Verify the inclusion proof" and "Verify the Signed Entry Timestamp" as
    `TODO(tnytown) … sigstore-rs#285`, and checks the certificate's lifetime against the
    log entry's `integrated_time` without verifying it
    ([`verifier.rs` at 7aea22a](https://github.com/sigstore/sigstore-rs/blob/7aea22aa7bfab5d4fa0c910871d3d4297e9c677a/src/bundle/verify/verifier.rs)).
21. **sigstore-rust** (the Sigstore organisation, repository created 2025-11-20) is a
    newer Rust workspace. Its `sigstore-verify` 0.17.0 lists "X.509 chain validation
    against Fulcio CA", SCTs, "Checkpoint signatures, inclusion proofs, SETs" and "RFC
    3161 timestamp validation". Its default build "has no HTTP client or Tokio runtime"
    and "always uses the supplied trusted root and never fetches artifacts or keys"; TUF
    refresh is an optional feature. It uses aws-lc-rs by default, with a pluggable
    `CryptoProvider` ([`sigstore-verify` README](https://github.com/sigstore/sigstore-rust/tree/main/crates/sigstore-verify),
    [workspace README](https://github.com/sigstore/sigstore-rust)). `sigstore-trust-root`
    can embed a trusted root (`TrustedRoot::from_embedded`). No stability statement.
22. **Observed: the Rust probe.** A 25-line program on `sigstore-verify` 0.17.0 read the
    Public Good line of `trusted_root.jsonl`, the bundle and a SHA-256, required the
    workflow identity and GitHub's issuer, and printed `tlog_verified=true
    sct_verified=true` for `AnvilManager.exe` and for the zip (another subject of the
    same statement). It refused an all-zero digest ("artifact hash does not match any
    subject") and Bellows' workflow identity ("identity mismatch"). Release build with
    `opt-level = "z"`, LTO, `panic = "abort"`, stripped: **1,705,472 bytes**, 182 crates
    in the normal dependency tree, about a minute to build. Its policy matched the
    identity (SAN) and issuer; the source repository id and commit would be read from the
    certificate in the result.
23. **Windows CNG** has ECDSA P-256/P-384/P-521, SHA-256/384/512 and RSA, and no EdDSA or
    Ed25519 algorithm identifier
    ([CNG algorithm identifiers](https://learn.microsoft.com/en-us/windows/win32/seccng/cng-algorithm-identifiers)).

### 5. The REST API by digest

24. **Repository endpoint.** `GET /repos/{owner}/{repo}/attestations/{subject_digest}`
    takes `sha256:HEX`, `predicate_type`, `per_page` (max 100) and cursors, and returns
    `attestations[]` with `repository_id`, `bundle_url` and `initiator`; the docs say
    "the authenticated user making the request must have read access", and fine-grained
    tokens need `attestations:read`. `POST /repos/{owner}/{repo}/attestations` stores a
    Sigstore bundle and needs write permission
    ([REST: Repository attestations](https://docs.github.com/en/rest/repos/attestations)).
25. **Observed: no token is needed for a public repository.** An anonymous request for
    `AnvilManager.exe`'s digest on `happy-dwarf-team/anvil` answered 200 with one
    attestation that carried `bundle` inline as well as `bundle_url` (a signed URL on
    Azure blob storage, another host), and `X-RateLimit-Limit: 60`,
    `X-RateLimit-Resource: core`.
26. **Observed: `/orgs/{org}/attestations/{digest}` and
    `/users/{username}/attestations/{digest}` answered 401 "Requires authentication"**
    without a token. The docs describe the user endpoints as filtered: attestations of a
    repository the caller cannot read are left out
    ([REST: User attestations](https://docs.github.com/en/rest/users/attestations)).
27. **Rate limits.** "The primary rate limit for unauthenticated requests is 60 requests
    per hour", per originating IP; with a personal token, 5,000 per hour
    ([REST rate limits](https://docs.github.com/en/rest/using-the-rest-api/rate-limits-for-the-rest-api)).
28. The GitHub docs say bundles for offline use "should come from the attestation API";
    a bundle from elsewhere needs the repository-id comparison (fact 7).

### 6. `gh attestation verify` for a repository outside the organisation

29. From `gh attestation verify --help` and
    [`policy.go`](https://github.com/cli/cli/blob/v2.106.0/pkg/cmd/attestation/verify/policy.go):
    - `--repo owner/repo` requires the certificate's `SourceRepositoryURI` to equal
      `https://github.com/owner/repo` and, unless another identity flag is given, the
      SAN (the signer workflow) to lie in that repository. `--owner` checks only the
      owner.
    - `--signer-workflow owner/repo/path/to/workflow.yml` anchors the SAN to that
      workflow, with an optional `@ref`; a reusable workflow must be named with
      `--signer-workflow` or `--signer-repo`.
    - `--cert-identity` matches the SAN exactly, `--cert-identity-regex` by regex;
      `--cert-oidc-issuer` defaults to GitHub Actions' issuer.
    - `--source-ref`, `--source-digest` (the commit), `--signer-digest` and
      `--deny-self-hosted-runners` pin the rest; `--predicate-type` defaults to SLSA
      provenance v1.
    - `--format json` returns the verified certificate fields, the verified timestamps
      and the statement, for a policy engine.
30. The catalog's CI already runs `gh attestation verify <zip> --repo
    happy-dwarf-team/<repo>` on every pinned zip
    ([`catalog/update.py`](../../catalog/update.py); ADR 0002).

### 7. Builds outside GitHub Actions

31. Fulcio maps OIDC claims of GitHub, GitLab, Buildkite, Codefresh, CircleCI and Buddy
    to the same certificate extensions; the issuer, the Build Signer URI and the Runner
    Environment are MUST claims, the source repository fields SHOULD claims
    ([Fulcio `docs/oid-info.md`](https://github.com/sigstore/fulcio/blob/main/docs/oid-info.md)).
32. GitHub's own instance "federates only with GitHub Actions"
    ([GitHub: Artifact attestations](https://docs.github.com/en/actions/concepts/security/artifact-attestations)).
    `POST /repos/{owner}/{repo}/attestations` accepts a bundle from anyone with write
    access and says attestations "are meant to be created using the attest action"; it
    states no check of the bundle's issuer (fact 24).

## Inferences

These follow from the facts above; none was tested beyond what the facts say.

### What a "verified source" can honestly mean

- A passing check means: **a GitHub Actions run of workflow W at commit C in repository
  R (id N), on a GitHub-hosted runner, signed a statement naming this SHA-256.** It does
  not mean the DLL was compiled from C: W could download a binary and attest it. The
  player-facing text should say "built by the workflow of R at commit C", link the run,
  and not suggest the code was reviewed.
- The workflow identity matters as much as the repository. With `--repo` alone, any
  workflow in R (including one added by a contributor with write access on a branch)
  can attest. Pinning the workflow path, and preferring a release ref or tag, narrows
  it. A list entry should record the workflow, ref, commit, repository id and runner.
- Self-hosted runners should be refused: their machine is the author's, so the
  certificate tells nothing about what ran on it (fact 5).

### Subjects: the DLL alone is not enough

- The folder hash covers `plugin.toml`, `symbols.toml`, settings and translations as
  well as the DLL, and those files change what the DLL does. Proving the source of the
  DLL alone would leave the rest unproven. The cleanest form is one attestation whose
  subjects are **every file of the plugin folder** (`subject-path:
  dist/package/<id>/**`, well below 1024). A verifier then checks that each file of the
  folder is a subject of the same verified statement, which fits the folder hash's own
  per-file SHA-256s.
- Attesting the folder hash itself as `subject-digest: sha256:<folder hash>` would work
  mechanically but labels a non-SHA-256 value `sha256` and cannot be checked by `gh`,
  which hashes a file. Per-file subjects avoid both.
- This is a change of the team's release workflows and the template (one line of
  `subject-path`). Old releases stay zip-only; the catalog's CI can still verify them
  through the zip and compare the unzipped folder, because the CI holds the zip.

### Where verification should happen

Three placements, from least to most code in Anvil:

1. **CI only (the trusted list).** The list's CI runs `gh attestation verify` on each
   file of a submitted plugin folder (or on the release zip and the files in it) with
   pinned identity flags, and writes the verified repository, repository id, commit,
   workflow and run into `catalog/trusted.json` next to the folder hash. Anvil compares
   a folder hash with the list and shows the recorded source: no Sigstore code, no
   trusted root, no network beyond reading the list. This is ADR 0002's model and
   covers every listed plugin, including other authors'.
2. **Offline in Anvil with a library**, for plugins not on the list. The bundle ships in
   the plugin folder (11 KB); Anvil verifies it against a trusted root it carries. The
   proven candidate is `sigstore-verify` behind a small C ABI, about 1.7 MB added to the
   Manager and the loader that uses it. The costs: a Rust dependency of 182 crates in
   the C++ core's security path (Anvil builds Rust crates today only for the SDK); a
   young crate without a stability promise; and the trusted root. An embedded root goes
   stale at each rotation (fact 15), after which **new** plugins show "unverified"
   until Anvil ships a new root; refreshing it over TUF is a network request and needs
   consent. A false "unverified" is a nuisance; a false "verified" is impossible as long
   as the root's keys are not compromised.
3. **Online lookup by digest**, on the player's consent: ask
   `/repos/{owner}/{repo}/attestations/sha256:{dll}` for the repository that
   `plugin.toml` declares. The answer must still be verified as in 2, so this adds the
   network to 2 rather than replacing it. It only helps a plugin whose folder carries no
   bundle. It reveals the player's IP and which plugin version they have to GitHub, and
   the anonymous limit of 60 per hour per IP is shared with the release check.

Writing a verifier ourselves in C++ on CNG remains what ADR 0002 rejected, and the list
has grown since: Rekor v2 needs Ed25519 (not in CNG) and RFC 3161 parsing (fact 16).
There is **no safe subset**: dropping the log or SCT check accepts certificates nobody
can audit; dropping the time check accepts a stolen key after its ten minutes; dropping
the chain check accepts anything. "Trust the API's answer over TLS without verifying the
bundle" would make GitHub's storage, not Sigstore, the root of trust, and the API
accepts bundles from anyone with write access to a repository (fact 32).

So the cheapest honest design is placement 1 for the three levels the map settled:
**verified source** = on the trusted list with a CI-verified source, or (if placement 2
is adopted later) a bundle in the folder that verifies; **declared source** =
`plugin.toml`'s `repository` and nothing verified; **no source** = neither.
Placement 2 can come later without changing the list's format, because the bundle and
the list record the same fields.

### Authors who do not build on GitHub Actions

- **Other hosted CI** (GitLab, Buildkite, CircleCI and others): they can sign with
  Sigstore through their own OIDC identity (fact 31), but "GitHub repository + commit"
  would become "repository on host H + commit", each issuer needs its own identity
  policy, and their source fields are only SHOULD claims. Supporting them is a policy
  decision per issuer, not a free extension; the list's CI could verify such bundles
  with `gh attestation verify --cert-oidc-issuer …` or cosign, but the format should
  name the issuer.
- **Local builds:** no workload identity, so no proof of source. A personal Sigstore or
  key signature proves who published, not what was built. Such a plugin is "declared
  source" at best.
- **Reproducible builds:** if the DLL reproduces from the commit, any trusted CI (the
  author's GitHub Actions, or a job of the list's own repository) can rebuild it,
  compare the SHA-256 and attest the rebuilt bytes. Whether MSVC builds of plugins are
  bit-for-bit reproducible (timestamps, PDB paths, `/Brepro`-style options) is not
  established here. The practical advice is the template: building releases on GitHub
  Actions with the template's workflow gives the attestation for free.

## Open questions and experiments

- **Subjects per file:** add `subject-path: dist/package/<id>/**` to one team plugin's
  release workflow and check that `gh attestation verify` passes for each file of the
  Workshop folder and that one bundle holds all subjects.
- **Rekor v2 bundles:** when GitHub's attest action writes to the v2 log, download one
  and run the same `gh` and `sigstore-verify` checks offline.
- **Probe in the C++ build:** build `sigstore-verify` as a `staticlib` with a C ABI under
  MSVC and the static CRT, link it into a test executable, and measure the size added
  and whether aws-lc-sys builds in Anvil's CI without extra tools.
- **Trusted root lifetime:** record when GitHub's and the Public Good instance's keys
  rotate, to size how long an embedded root stays useful for new plugins.
- **MSVC reproducibility:** build one plugin twice from a clean checkout on two runners
  and compare the DLL bytes.
- Whether `POST /repos/{owner}/{repo}/attestations` validates the uploaded bundle's
  repository against the target repository is not documented; it does not matter if
  Anvil always verifies the certificate's repository and id.
