"""Write and check catalog/plugins.json, the Manager's plugin catalog (ADR 0002), and
catalog/trusted.json, the team's trusted list (ADR 0016, design §14.2).

    python catalog/update.py <id> [--tag vX.Y.Z]
        pin the latest (or that) release of a plugin and, when the plugin is on the
        trusted list, list it as a `reviewed` version; one pull request for both
    python catalog/update.py --withdraw <id> <version> --kind K --reason "..."
        withdraw a listed version; a pin of it moves to the newest version left
    python catalog/update.py --block <folder> [--workshop N] --reason "..."
        block the folder hash of a harmful plugin version that was never listed
    python catalog/update.py --withdraw <id> <version> --kind security --harmful --reason "..."
        withdraw a listed version that is malicious: Anvil holds it (ADR 0016 A1, A2)
    python catalog/update.py --clear <hash> --reason "..."
        take back a withdrawal or a block the team got wrong (ADR 0016 A5)
    python catalog/update.py --check --base F
        verify every pin and the trusted list against the base commit's, as CI does
    python catalog/update.py --check --all [--report F]
        download and verify every listed version and pin (the periodic check)
    python catalog/update.py --sign [--key ID]
        sign catalog/trusted.json and plugins.json into their envelopes with the maintainer's
        signer (ANVIL_CATALOG_SIGNER), the last commit of a catalog pull request (ADR 0021)
    python catalog/update.py --add-key <public key PEM> --role primary|recovery
        add a public signing key to catalog/keys.json
    python catalog/update.py --anvil-pin <version> [--notes F]
        pin a published Anvil release in catalog/anvil.json, the release that Anvil's
        updater installs (ADR 0026 point 11, the versioned install spec §5)
    python catalog/update.py --anvil-withdraw <version>
        list a release in anvil.json's withdrawn: updaters drop it while it is staged
        and unused, and automatic updates never stage it (ADR 0026 point 17)
    python catalog/update.py --release
        whether a release may be built from this commit: keys.json lists a primary and a
        recovery key, and every envelope verifies (release.yml, ADR 0021 "Order")

The commands that write print the pull request's title and write its body
(`--pr-body`, or a file in the temporary folder). A pull request that changes
trusted.json is merged by the maintainer only (ADR 0016 point 8).

The pins: download the pinned zip, compare its size and SHA-256, verify its build
provenance with `gh attestation verify --repo happy-dwarf-team/<repo>`, and
compare plugin.toml and symbols.toml in the zip with the entry. Each entry's
summary and note need `translations` in every language the Manager shows
(design §15, ADR 0010); the check names what is missing. A pin whose folder
hash the trusted list withdraws or blocks is refused.

The trusted list: the whole file is checked on every run (strict schema, sort
order, unique entries and hashes, at most 10 versions per plugin that are not
withdrawn). The versions added or changed against `--base` (a copy of
trusted.json from the base commit; an empty file when the base has none) are
downloaded and verified: the release asset and its SHA-256, the attestation with
the repository id, signer workflow, GitHub-hosted runner and commit pinned, the
tag's commit, the zip's layout and folder hash, plugin.toml and symbols.toml,
the `basis` rules and, for a `reviewed` version, an immutable release. A
withdrawal, a withdrawn version or a blocked entry can never be removed; neither can
`harmful` (only on a `security` withdrawal) or `cleared`, and a cleared mark never
changes again (ADR 0016 A1, A5).
`--all` verifies every version that is not withdrawn (a reviewed one as an
immutable release) and looks each
plugin's repository up by its id; the rules that compare with the base need
`--base`. CONTRIBUTING.md ("The plugin catalog") lists the checks.

The signatures (ADR 0021): catalog/keys.json validates (each id is its point's, each point
on P-256); once it holds a key, the envelopes exist, carry their file's exact bytes and one
sequence, and every signature is by a key in keys.json and verifies (with openssl). With
`--base-signed` (a folder with the base commit's copies): a change to any signed file needs a
sequence above the base's, no envelope goes below it, and a key that signs the base's
envelopes stays. While keys.json holds no key, envelopes are not required. The signed files
are trusted.json, plugins.json and anvil.json, and their envelopes always carry one sequence.

The Anvil pin (ADR 0026): catalog/anvil.json validates strictly (`"anvil": null` while no
release is pinned); a pin's package and Manager are downloaded from the mirror and from the
GitHub release, compared with their size and SHA-256, the GitHub copies verified with `gh
attestation verify` (repository, release.yml, a GitHub-hosted runner and the tag's commit
pinned), and the package's manifest.txt checked against the zip's version folder. With
`--base-signed` the files are downloaded only when anvil.json or its envelope changed; --all
always downloads them.

They need the GitHub CLI (`gh`), signed in or with GH_TOKEN set, and Python
3.11 or newer.
"""

from __future__ import annotations

import argparse
import base64
import contextlib
import copy
import dataclasses
import datetime
import hashlib
import io
import json
import os
import pathlib
import re
import shutil
import stat
import string
import subprocess
import sys
import tempfile
import textwrap
import tomllib
import urllib.error
import urllib.parse
import urllib.request
import zipfile
import zlib

CATALOG = pathlib.Path(__file__).with_name("plugins.json")
WHATS_NEW = "plugins/anvil-overlay/whats-new.json"  # the overlay's "What's new", by release (anvil#833)
TRUSTED = pathlib.Path(__file__).with_name("trusted.json")
OWNER = "happy-dwarf-team"
DOWNLOAD_PREFIX = f"https://github.com/{OWNER}/"
MAX_ZIP_BYTES = 256 << 20  # the Manager's limit for a plugin zip
# The languages of the Manager besides English, as ANVIL_LANGUAGE writes them.
LANGUAGES = ["fr", "de", "es", "zh-Hans", "zh-Hant", "ja", "ko", "pl"]

# The trusted list (design §14.2).
TRUSTED_SCHEMA = 1
GAMES = ("eu4",)
BASES = ("reviewed", "baseline")
KINDS = ("security", "crash", "gameplay", "other")
MAX_LISTED = 10  # versions per plugin that are not withdrawn
MAX_REASON = 500
# The folder hash's limits (design §14.1, src/core/plugin_hash.hpp).
MAX_PLUGIN_FILES = 4096
MAX_PLUGIN_BYTES = 256 << 20
SUMS_FILE = "SHA256SUMS.txt"  # the one file a release zip may hold beside <id>/ (#651)

HEX64 = re.compile(r"[0-9a-f]{64}")
HEX40 = re.compile(r"[0-9a-f]{40}")
DATE = re.compile(r"\d{4}-\d{2}-\d{2}")
WORKSHOP = re.compile(r"[1-9][0-9]{0,19}")
WORKFLOW = re.compile(r"\.github/workflows/[A-Za-z0-9._-]+\.ya?ml")
REPOSITORY = re.compile(r"https://github\.com/([A-Za-z0-9](?:[A-Za-z0-9-]*[A-Za-z0-9])?)/([A-Za-z0-9._-]+)")
RELEASE_ASSET = re.compile(r"(https://github\.com/[^/]+/[^/]+)/releases/download/([^/]+)/([^/]+\.zip)")
SEMVER = re.compile(
    r"(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)"
    r"(?:-((?:0|[1-9]\d*|\d*[A-Za-z-][0-9A-Za-z-]*)(?:\.(?:0|[1-9]\d*|\d*[A-Za-z-][0-9A-Za-z-]*))*))?"
    r"(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?")
ASCII_LOWER = str.maketrans(string.ascii_uppercase, string.ascii_lowercase)
WINDOWS_INVALID = set('<>:"|?*')
DEVICE_NAMES = {"con", "prn", "aux", "nul"} | {f"{d}{n}" for d in ("com", "lpt") for n in range(1, 10)}


class Problem(Exception):
    """A reason to refuse; the message is printed as it is."""


# --- Requests (the tests replace these) ---------------------------------------------------------------------------


def gh(*args: str) -> str:
    return subprocess.run(["gh", *args], check=True, capture_output=True, text=True).stdout


def download(url: str, limit: int) -> bytes:
    request = urllib.request.Request(url, headers={"User-Agent": "anvil-catalog-check"})
    try:
        with urllib.request.urlopen(request, timeout=120) as reply:
            data = reply.read(limit + 1)
    except (OSError, urllib.error.URLError) as error:
        raise Problem(f"cannot download {url}: {error}") from None
    if len(data) > limit:
        raise Problem(f"{url}: more than {limit} bytes")
    return data


def provenance(zip_file: pathlib.Path, repo: str) -> None:
    """A catalog pin's check: any build provenance of the repository."""
    result = subprocess.run(["gh", "attestation", "verify", str(zip_file), "--repo", repo],
                            capture_output=True, text=True)
    if result.returncode != 0:
        raise Problem(f"no build provenance of {repo}: {(result.stderr or result.stdout).strip()}")


def attestations(zip_file: pathlib.Path, repo: str, workflow: str, commit: str) -> list[dict]:
    """`gh attestation verify` with the repository, signer workflow, runner and commit pinned."""
    result = subprocess.run(
        ["gh", "attestation", "verify", str(zip_file), "--repo", repo, "--signer-workflow", f"{repo}/{workflow}",
         "--deny-self-hosted-runners", "--source-digest", commit, "--format", "json"],
        capture_output=True, text=True)
    if result.returncode != 0:
        raise Problem(f"gh attestation verify fails: {(result.stderr or result.stdout).strip()}")
    try:
        return json.loads(result.stdout)
    except json.JSONDecodeError as error:
        raise Problem(f"gh attestation verify printed no JSON: {error}") from None


def tag_commit(repo: str, tag: str) -> str:
    """The commit a tag points to (an annotated tag is followed; a branch of that name is not)."""
    result = subprocess.run(["gh", "api", f"repos/{repo}/commits/tags/{urllib.parse.quote(tag, safe='')}",
                             "--jq", ".sha"], capture_output=True, text=True)
    if result.returncode != 0:
        raise Problem(f"tag {tag} of {repo}: {(result.stderr or result.stdout).strip()}")
    return result.stdout.strip()


def release_of(repo: str, tag: str | None) -> dict:
    """A published release (the latest without `tag`): its tag, page and assets."""
    try:
        release = json.loads(gh("release", "view", *([tag] if tag else []), "-R", repo,
                                "--json", "tagName,url,assets,isDraft,publishedAt"))
    except subprocess.CalledProcessError as error:
        raise SystemExit(f"{repo}: no release {tag or '(latest)'}: {error.stderr.strip()}") from None
    except FileNotFoundError:
        raise SystemExit("the GitHub CLI (gh) is not installed") from None
    if release.get("isDraft"):
        raise SystemExit(f"{repo} {release['tagName']}: a draft; only a published release is listed")
    return release


def repository_url(repository_id: int) -> str:
    """The repository's current URL by its numeric id; a renamed or transferred one answers its new URL."""
    result = subprocess.run(["gh", "api", f"repositories/{repository_id}", "--jq", ".html_url"],
                            capture_output=True, text=True)
    if result.returncode != 0:
        raise Problem(f"the repository with id {repository_id} cannot be read (deleted or private?): "
                      f"{(result.stderr or result.stdout).strip()}")
    return result.stdout.strip()


def historic_entry(plugin_id: str, catalog: pathlib.Path) -> tuple[dict, int] | None:
    """The newest catalog entry of a plugin in the file's Git history, and its place, for a pin that a
    withdrawal removed (#652 point 8): its name, summary, note and translations come back with the pin."""
    folder = catalog.resolve().parent
    try:
        log = subprocess.run(["git", "-C", str(folder), "log", "--format=%H", "--", catalog.name],
                             capture_output=True, text=True)
    except FileNotFoundError:
        raise SystemExit("git is not installed; it is needed to restore a catalog entry from history") from None
    if log.returncode != 0:
        raise SystemExit(f"cannot read the Git history of {catalog}: {log.stderr.strip()}")
    if subprocess.run(["git", "-C", str(folder), "rev-parse", "--is-shallow-repository"],
                      capture_output=True, text=True).stdout.strip() == "true":
        raise SystemExit(f"{catalog} is in a shallow clone; fetch its history (git fetch --unshallow) first")
    for commit in log.stdout.split():
        shown = subprocess.run(["git", "-C", str(folder), "show", f"{commit}:./{catalog.name}"],
                               capture_output=True, text=True, encoding="utf-8")
        try:
            entries = json.loads(shown.stdout)["plugins"]
        except (json.JSONDecodeError, KeyError, TypeError):
            continue
        for index, entry in enumerate(entries):
            if isinstance(entry, dict) and entry.get("id") == plugin_id:
                return entry, index
    return None


def changelog_at(repo: str, tag: str) -> str:
    """CHANGELOG.md of the repository at a tag."""
    result = subprocess.run(["gh", "api", "-H", "Accept: application/vnd.github.raw",
                             f"repos/{repo}/contents/CHANGELOG.md?ref={urllib.parse.quote(tag, safe='/')}"],
                            capture_output=True, text=True, encoding="utf-8")
    if result.returncode != 0:
        raise Problem(f"CHANGELOG.md of {repo} at {tag}: {(result.stderr or result.stdout).strip()}")
    return result.stdout


def whats_new_at(repo: str, tag: str) -> str | None:
    """plugins/anvil-overlay/whats-new.json of the repository at a tag; None when the tag has none."""
    result = subprocess.run(["gh", "api", "-H", "Accept: application/vnd.github.raw",
                             f"repos/{repo}/contents/{WHATS_NEW}?ref={urllib.parse.quote(tag, safe='/')}"],
                            capture_output=True, text=True, encoding="utf-8")
    if result.returncode != 0:
        if "HTTP 404" in result.stderr:
            return None
        raise Problem(f"{WHATS_NEW} of {repo} at {tag}: {(result.stderr or result.stdout).strip()}")
    return result.stdout


def release_verify(repo: str, tag: str) -> None:
    """`gh release verify`: it passes only for an immutable release, which has a release attestation."""
    result = subprocess.run(["gh", "release", "verify", tag, "-R", repo], capture_output=True, text=True)
    if result.returncode != 0:
        raise Problem(f"the release {tag} is not immutable (gh release verify: "
                      f"{(result.stderr or result.stdout).strip()})")


# --- The plugin folder in a zip (design §14.1) ---------------------------------------------------------------------


@dataclasses.dataclass
class PluginZip:
    root: str                 # the plugin folder in the zip, with its "/"
    files: dict[str, bytes]   # by the hashed path: relative to root, ASCII letters in lower case
    hash: str                 # the §14.1 folder hash
    manifest: dict
    symbols: dict | None


def name_problem(name: str) -> str | None:
    """Why a path in the zip cannot be part of a listed plugin folder; None when it can."""
    if "\\" in name:
        return "has a backslash"
    if "\0" in name:
        return "has a NUL character"
    if name.startswith("/"):
        return "is absolute"
    for part in name.rstrip("/").split("/"):
        if part in ("", ".", ".."):
            return "has an empty, '.' or '..' part"
        if (any(c in WINDOWS_INVALID or ord(c) < 32 for c in part) or part[-1] in ". "
                or part.split(".")[0].lower() in DEVICE_NAMES):
            return "is not a name Windows can hold"
        lower = part.lower()
        # paradox-workshop-publish leaves these out of an upload (BUILT_IN_EXCLUDES), so the
        # Workshop folder would differ from the zip's (#638).
        if lower.startswith(".git") or lower.endswith(".vdf") or lower == "workshop.toml":
            return "is a name the Workshop upload drops (.git*, *.vdf, workshop.toml)"
    return None


def read_plugin_zip(data: bytes, plugin_id: str | None = None) -> PluginZip:
    """The plugin folder of a release zip, its folder hash, plugin.toml and symbols.toml.

    With `plugin_id`, the trusted list's rules (#638, #651): the zip's top level holds `<id>/` and at most
    SHA256SUMS.txt, and every entry passes `name_problem`. Without it, as the Manager finds a plugin (a catalog
    pin): the folder of the shallowest plugin.toml (tools/manager/src/plugin_zip.cpp), whose entries pass
    `name_problem`. Links, case collisions and the limits are refused in both.
    """
    try:
        archive = zipfile.ZipFile(io.BytesIO(data))
        infos = archive.infolist()
    except (zipfile.BadZipFile, UnicodeDecodeError, ValueError) as error:
        raise Problem(f"not a zip that can be read: {error}") from None
    with archive:
        files = [i for i in infos if not i.filename.endswith("/")]
        if plugin_id is not None:
            root = plugin_id + "/"
            for info in infos:
                entry = info.orig_filename
                if not (entry == SUMS_FILE or entry.startswith(root)):
                    raise Problem(f"the zip's top level holds {entry.split('/')[0]!r}; only {root} "
                                  f"and {SUMS_FILE} may be there")
        else:
            manifests = sorted((i.filename for i in files if i.filename.rsplit("/", 1)[-1] == "plugin.toml"),
                               key=lambda n: n.count("/"))
            if not manifests:
                raise Problem("the zip has no plugin.toml")
            if len(manifests) > 1 and manifests[1].count("/") == manifests[0].count("/"):
                raise Problem(f"the zip holds more than one plugin ({manifests[0]}, {manifests[1]}); "
                              "the Manager refuses it")
            root = manifests[0][: -len("plugin.toml")]
        checked = infos if plugin_id is not None else [i for i in infos if i.filename.startswith(root)]
        for info in checked:
            problem = name_problem(info.orig_filename)
            if problem:
                raise Problem(f"{info.orig_filename!r} {problem}")
            if not info.flag_bits & 0x800 and not info.orig_filename.isascii():
                raise Problem(f"{info.filename!r} has a name that is not marked as UTF-8")
            if (info.external_attr >> 16) & 0o170000 == 0o120000:
                raise Problem(f"{info.filename} is a link; a plugin folder may not have one")
        folder = [i for i in files if i.filename.startswith(root)]
        if len(folder) > MAX_PLUGIN_FILES:
            raise Problem(f"the plugin folder has more than {MAX_PLUGIN_FILES} files")
        if sum(i.file_size for i in folder) > MAX_PLUGIN_BYTES:
            raise Problem(f"the plugin folder has more than {MAX_PLUGIN_BYTES >> 20} MB")
        hashed: dict[str, bytes] = {}
        folded: set[str] = set()
        for info in folder:
            relative = info.filename[len(root):].translate(ASCII_LOWER)
            # NTFS folds case beyond ASCII too: such names would become one file in the extracted folder.
            if relative in hashed or relative.lower() in folded:
                raise Problem(f"two files differ only in case (or are the same): {root}{relative}")
            folded.add(relative.lower())
            try:
                hashed[relative] = archive.read(info)
            except (zipfile.BadZipFile, NotImplementedError, RuntimeError, OSError, EOFError,
                    zlib.error) as error:
                raise Problem(f"cannot read {info.filename}: {error}") from None
        for relative in hashed:
            parts = relative.split("/")
            for depth in range(1, len(parts)):
                if "/".join(parts[:depth]) in hashed:
                    raise Problem(f"{root}{'/'.join(parts[:depth])} is both a file and a folder")
    return plugin_folder(root, hashed)


def plugin_folder(root: str, hashed: dict[str, bytes], with_symbols: bool = True) -> PluginZip:
    """The folder hash of the files (by hashed path), plugin.toml and (`with_symbols`) symbols.toml."""
    if "plugin.toml" not in hashed:
        raise Problem(f"{root}plugin.toml is missing")
    lines = hashlib.sha256()
    for relative in sorted(hashed, key=lambda r: r.encode("utf-8")):
        content = hashed[relative]
        lines.update(f"{relative}\0{len(content)}\0{hashlib.sha256(content).hexdigest()}\n".encode("utf-8"))
    manifest = parse_toml(hashed, "plugin.toml", root)
    symbols = None
    if with_symbols and "symbols" in manifest:
        if not isinstance(manifest["symbols"], str):
            raise Problem(f"{root}plugin.toml: symbols is not a path")
        symbols = parse_toml(hashed, manifest["symbols"].replace("\\", "/").translate(ASCII_LOWER), root)
    return PluginZip(root, hashed, lines.hexdigest(), manifest, symbols)


def is_link(path: pathlib.Path) -> bool:
    """A symbolic link or a junction (any reparse point), as plugin_hash.cpp refuses them."""
    if path.is_symlink():
        return True
    attributes = getattr(os.lstat(path), "st_file_attributes", 0)
    return bool(attributes & getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400))


def read_plugin_folder(folder: pathlib.Path) -> PluginZip:
    """The §14.1 folder hash of a plugin folder on disk, as `anvil check --game` computes it; links are refused,
    never followed. Only plugin.toml is parsed: a harmful folder is hashed whatever its symbols file holds."""
    if not folder.is_dir() or is_link(folder):
        raise Problem(f"{folder} is not a folder, or is a link")
    root = folder.name + "/"
    hashed: dict[str, bytes] = {}
    total = 0

    def walk(directory: pathlib.Path) -> None:
        nonlocal total
        for item in sorted(directory.iterdir()):
            relative = item.relative_to(folder).as_posix()
            if is_link(item):
                raise Problem(f"{root}{relative} is a link (junction or symbolic link)")
            if item.is_dir():
                walk(item)
                continue
            try:
                relative.encode("utf-8")
            except UnicodeEncodeError:
                raise Problem(f"{root}{relative!r} has a name that is not valid Unicode") from None
            key = relative.translate(ASCII_LOWER)
            if key in hashed:
                raise Problem(f"two files differ only in case: {root}{key}")
            if len(hashed) >= MAX_PLUGIN_FILES:
                raise Problem(f"the plugin folder has more than {MAX_PLUGIN_FILES} files")
            try:
                hashed[key] = item.read_bytes()
            except OSError as error:
                raise Problem(f"{root}{relative} cannot be read: {error}") from None
            total += len(hashed[key])
            if total > MAX_PLUGIN_BYTES:
                raise Problem(f"the plugin folder has more than {MAX_PLUGIN_BYTES >> 20} MB")

    walk(folder)
    return plugin_folder(root, hashed, with_symbols=False)


def parse_toml(files: dict[str, bytes], relative: str, root: str) -> dict:
    if relative not in files:
        raise Problem(f"{root}{relative} is missing")
    try:
        return tomllib.loads(files[relative].decode("utf-8").removeprefix("\ufeff"))  # Anvil skips a BOM
    except (UnicodeDecodeError, tomllib.TOMLDecodeError) as error:
        raise Problem(f"{root}{relative} does not parse: {error}") from None


def builds_of(symbols: dict | None) -> list[str]:
    if symbols is None:
        return []  # no symbols: every build
    builds = symbols["builds"] if "builds" in symbols else [symbols["build"]] if "build" in symbols else []
    if not isinstance(builds, list) or not all(isinstance(b, str) for b in builds):
        raise Problem("symbols.toml: build or builds is not a build name or a list of them")
    return builds


# --- The catalog ---------------------------------------------------------------------------------------------------


def repo_of(entry: dict) -> str:
    url = entry["zip"]["url"]
    if not url.startswith(DOWNLOAD_PREFIX) or "/releases/download/" not in url:
        raise SystemExit(f"{entry['id']}: the zip is not a release asset of {OWNER}: {url}")
    return url[len(DOWNLOAD_PREFIX):].split("/", 1)[0]


def translation_problems(entry: dict) -> list[str]:
    """What the entry's `translations` lack: every language needs the summary and, with one, the note."""
    problems: list[str] = []
    translations = entry.get("translations", {})
    if not isinstance(translations, dict):
        return ["translations is not an object of languages"]
    for code in translations:
        if code not in LANGUAGES:
            problems.append(f"translations.{code}: not a language of the Manager ({', '.join(LANGUAGES)})")
    for code in LANGUAGES:
        words = translations.get(code)
        if not isinstance(words, dict):
            problems.append(f"translations.{code} is missing")
            continue
        for key in words:
            if key not in ("summary", "note"):
                problems.append(f"translations.{code}.{key}: only summary and note are translated")
        for key in ("summary", "note"):
            if entry.get(key) and not (isinstance(words.get(key), str) and words[key].strip()):
                problems.append(f"translations.{code}.{key} is missing")
            if not entry.get(key) and key in words:
                problems.append(f"translations.{code}.{key}: the entry has no {key}")
    return problems


def verify(entry: dict, refused: dict[str, str] | None = None) -> list[str]:
    """What is wrong with one pin; empty when it holds. `refused` maps the trusted list's withdrawn and
    blocked folder hashes to which they are: the catalog never pins one (ADR 0016 point 7)."""
    problems: list[str] = []
    repo = repo_of(entry)
    pin = entry["zip"]
    if not 0 < pin["size"] <= MAX_ZIP_BYTES:
        return [f"size {pin['size']} is not between 1 and {MAX_ZIP_BYTES}"]
    try:
        data = download(pin["url"], pin["size"])
    except Problem as problem:
        return [str(problem)]
    if len(data) != pin["size"]:
        problems.append(f"size is {len(data)}, the pin says {pin['size']}")
    digest = hashlib.sha256(data).hexdigest()
    if digest != pin["sha256"]:
        problems.append(f"SHA-256 is {digest}, the pin says {pin['sha256']}")
        return problems
    with tempfile.TemporaryDirectory() as temp:
        file = pathlib.Path(temp) / pin["url"].rsplit("/", 1)[-1]
        file.write_bytes(data)
        try:
            provenance(file, f"{OWNER}/{repo}")
        except Problem as problem:
            problems.append(str(problem))
    try:
        plugin = read_plugin_zip(data)
        builds = builds_of(plugin.symbols)
    except Problem as problem:
        return problems + [str(problem)]
    expected = {
        "id": plugin.manifest.get("id"),
        "version": plugin.manifest.get("version"),
        "anvil": plugin.manifest.get("anvil", ""),
        "affects_gameplay": plugin.manifest.get("affects_gameplay", False),
        "builds": builds,
    }
    for key, value in expected.items():
        if entry.get(key) != value:
            problems.append(f"{key} is {entry.get(key)!r}, the zip's manifest says {value!r}")
    if refused and plugin.hash in refused:
        problems.append(f"its folder hash {plugin.hash} is {refused[plugin.hash]} in trusted.json; "
                        "the catalog never pins it")
    return problems


def fill_pin(entry: dict, url: str, data: bytes) -> None:
    """Pin the catalog entry to a release zip: its URL, size and SHA-256, and what its manifest says."""
    plugin = read_plugin_zip(data)
    if not isinstance(plugin.manifest.get("version"), str):
        raise Problem(f"{url}: plugin.toml has no version")
    entry["version"] = plugin.manifest["version"]
    entry["anvil"] = plugin.manifest.get("anvil", "")
    entry["affects_gameplay"] = plugin.manifest.get("affects_gameplay", False)
    entry["builds"] = builds_of(plugin.symbols)
    entry["zip"] = {"url": url, "size": len(data), "sha256": hashlib.sha256(data).hexdigest()}


# --- The trusted list: the whole file -------------------------------------------------------------------------------


def version_key(text: object) -> tuple | None:
    """SemVer 2.0 precedence (build metadata ignored), as src/core/semver.cpp compares; None when not SemVer."""
    match = SEMVER.fullmatch(text) if isinstance(text, str) else None
    if not match:
        return None
    pre = match.group(4)
    rank = (1,) if pre is None else (0, tuple((0, int(p), "") if p.isdigit() else (1, 0, p) for p in pre.split(".")))
    return int(match.group(1)), int(match.group(2)), int(match.group(3)), rank


def valid_plugin_id(text: object) -> bool:
    """src/core/manifest.cpp, is_valid_plugin_id."""
    if not isinstance(text, str) or not 0 < len(text) <= 64 or text[0] == "-" or text[-1] == "-":
        return False
    if any(not (c.isascii() and (c.islower() or c.isdigit() or c == "-")) for c in text):
        return False
    if text in ("con", "prn", "aux", "nul"):
        return False
    return not (len(text) == 4 and text[:3] in ("com", "lpt") and text[3].isdigit())


def valid_date(text: object) -> bool:
    if not isinstance(text, str) or not DATE.fullmatch(text):
        return False
    try:
        datetime.date.fromisoformat(text)
    except ValueError:
        return False
    return True


def valid_reason(text: object) -> bool:
    return (isinstance(text, str) and text.strip() == text and 0 < len(text) <= MAX_REASON
            and not any(ord(c) < 32 for c in text))


def keys_problems(obj: object, where: str, required: tuple, optional: tuple = ()) -> list[str]:
    if not isinstance(obj, dict):
        return [f"{where}: not an object"]
    problems = [f"{where}: {key} is missing" for key in required if key not in obj]
    problems += [f"{where}: unknown key {key!r}" for key in obj if key not in required + optional]
    return problems


def fullmatch(pattern: re.Pattern, value: object) -> bool:
    return isinstance(value, str) and pattern.fullmatch(value) is not None


def version_problems(version: object, where: str) -> list[str]:
    problems = keys_problems(version, where, ("version", "hash", "commit", "zip", "listed", "basis"), ("withdrawn",))
    if problems:
        return problems
    if version_key(version["version"]) is None:
        problems.append(f"{where}: version {version['version']!r} is not a SemVer version")
    if not fullmatch(HEX64, version["hash"]):
        problems.append(f"{where}: hash is not 64 lower-case hex digits")
    if not fullmatch(HEX40, version["commit"]):
        problems.append(f"{where}: commit is not 40 lower-case hex digits")
    zip_problems = keys_problems(version["zip"], f"{where}.zip", ("url", "sha256"))
    if not zip_problems:
        if not fullmatch(RELEASE_ASSET, version["zip"]["url"]):
            zip_problems.append(f"{where}.zip: url is not a GitHub release asset ending in .zip")
        if not fullmatch(HEX64, version["zip"]["sha256"]):
            zip_problems.append(f"{where}.zip: sha256 is not 64 lower-case hex digits")
    problems += zip_problems
    if not valid_date(version["listed"]):
        problems.append(f"{where}: listed is not a date (YYYY-MM-DD)")
    if version["basis"] not in BASES:
        problems.append(f"{where}: basis is not one of {', '.join(BASES)}")
    if "withdrawn" in version:
        withdrawn = version["withdrawn"]
        sub = keys_problems(withdrawn, f"{where}.withdrawn", ("date", "kind", "reason"), ("harmful", "cleared"))
        if not sub:
            if "harmful" in withdrawn and withdrawn["harmful"] is not True:
                sub.append(f"{where}.withdrawn: harmful is true or absent")
            elif "harmful" in withdrawn and withdrawn["kind"] != "security":
                sub.append(f"{where}.withdrawn: harmful goes only with kind security (malice with evidence, "
                           "ADR 0016 A1)")
            if "cleared" in withdrawn:
                sub += cleared_problems(withdrawn["cleared"], f"{where}.withdrawn.cleared", withdrawn["date"])
            if not valid_date(withdrawn["date"]):
                sub.append(f"{where}.withdrawn: date is not a date (YYYY-MM-DD)")
            elif valid_date(version["listed"]) and withdrawn["date"] < version["listed"]:
                sub.append(f"{where}.withdrawn: date is before listed")
            if withdrawn["kind"] not in KINDS:
                sub.append(f"{where}.withdrawn: kind is not one of {', '.join(KINDS)}")
            if not valid_reason(withdrawn["reason"]):
                sub.append(f"{where}.withdrawn: reason is not one line of 1 to {MAX_REASON} characters")
        problems += sub
    return problems


def cleared_problems(cleared: object, where: str, marked: object) -> list[str]:
    """ADR 0016 A5: {"date", "reason"} on a withdrawal or a block, the date not before the mark's."""
    problems = keys_problems(cleared, where, ("date", "reason"))
    if problems:
        return problems
    if not valid_date(cleared["date"]):
        problems.append(f"{where}: date is not a date (YYYY-MM-DD)")
    elif valid_date(marked) and cleared["date"] < marked:
        problems.append(f"{where}: date is before the mark's")
    if not valid_reason(cleared["reason"]):
        problems.append(f"{where}: reason is not one line of 1 to {MAX_REASON} characters")
    return problems


def in_force(mark: dict) -> bool:
    """A withdrawal or a block the team has not cleared (ADR 0016 A5)."""
    return "cleared" not in mark


def withdrawn_now(version: dict) -> bool:
    """Withdrawn, and not cleared: a cleared withdrawal warns about nothing, and the list may approve the version."""
    return "withdrawn" in version and in_force(version["withdrawn"])


def plugin_problems(plugin: object, where: str) -> list[str]:
    problems = keys_problems(plugin, where, ("game", "id", "repository", "repository_id", "workflow", "versions"),
                             ("workshop",))
    if problems:
        return problems
    if plugin["game"] not in GAMES:
        problems.append(f"{where}: game is not one of {', '.join(GAMES)}")
    if not valid_plugin_id(plugin["id"]):
        problems.append(f"{where}: id {plugin['id']!r} is not a plugin id")
    if not fullmatch(REPOSITORY, plugin["repository"]):
        problems.append(f"{where}: repository is not https://github.com/<owner>/<name>")
    if type(plugin["repository_id"]) is not int or plugin["repository_id"] <= 0:
        problems.append(f"{where}: repository_id is not a positive number")
    if not fullmatch(WORKFLOW, plugin["workflow"]):
        problems.append(f"{where}: workflow is not .github/workflows/<name>.yml")
    if "workshop" in plugin and not fullmatch(WORKSHOP, plugin["workshop"]):
        problems.append(f"{where}: workshop is not a Workshop item id")
    versions = plugin["versions"]
    if not isinstance(versions, list) or not versions:
        return problems + [f"{where}: versions is not a list with at least one version"]
    for index, version in enumerate(versions):
        problems += version_problems(version, f"{where}.versions[{index}]")
    return problems


def blocked_problems(entry: object, where: str) -> list[str]:
    problems = keys_problems(entry, where, ("game", "id", "hash", "date", "reason"), ("workshop", "cleared"))
    if problems:
        return problems
    if entry["game"] not in GAMES:
        problems.append(f"{where}: game is not one of {', '.join(GAMES)}")
    if not valid_plugin_id(entry["id"]):
        problems.append(f"{where}: id {entry['id']!r} is not a plugin id")
    if not fullmatch(HEX64, entry["hash"]):
        problems.append(f"{where}: hash is not 64 lower-case hex digits")
    if "workshop" in entry and not fullmatch(WORKSHOP, entry["workshop"]):
        problems.append(f"{where}: workshop is not a Workshop item id")
    if not valid_date(entry["date"]):
        problems.append(f"{where}: date is not a date (YYYY-MM-DD)")
    if not valid_reason(entry["reason"]):
        problems.append(f"{where}: reason is not one line of 1 to {MAX_REASON} characters")
    if "cleared" in entry:
        problems += cleared_problems(entry["cleared"], f"{where}.cleared", entry["date"])
    return problems


def name(plugin: dict) -> str:
    return f"{plugin['game']}/{plugin['id']}"


def schema_problems(trusted: object) -> list[str]:
    """The strict schema: every key known and present, every value of its form."""
    problems = keys_problems(trusted, "trusted.json", ("schema", "plugins", "blocked"))
    if problems:
        return problems
    if type(trusted["schema"]) is not int or trusted["schema"] != TRUSTED_SCHEMA:
        return [f"trusted.json: schema is not {TRUSTED_SCHEMA}"]
    if not isinstance(trusted["plugins"], list) or not isinstance(trusted["blocked"], list):
        return ["trusted.json: plugins and blocked are not lists"]
    for index, plugin in enumerate(trusted["plugins"]):
        problems += plugin_problems(plugin, f"plugins[{index}]")
    for index, entry in enumerate(trusted["blocked"]):
        problems += blocked_problems(entry, f"blocked[{index}]")
    return problems


def whole_file_problems(trusted: object, catalog: dict | None) -> list[str]:
    """The checks of every run, without downloads: the schema, order, uniqueness, retention, and the
    catalog's pins against the listed versions (the same zip, never a withdrawn version)."""
    problems = schema_problems(trusted)
    if problems:
        return problems  # the rest needs well-formed entries

    plugins = trusted["plugins"]
    order = [(p["game"], p["id"]) for p in plugins]
    if len(set(order)) != len(order):
        problems.append("a plugin (game and id) is there twice")
    elif order != sorted(order):
        problems.append("plugins are not sorted by game, then id")
    blocked_order = [(b["game"], b["id"], b["hash"]) for b in trusted["blocked"]]
    if blocked_order != sorted(blocked_order):
        problems.append("blocked is not sorted by game, then id, then hash")

    seen: dict[str, str] = {}
    for plugin in plugins:
        texts = [v["version"] for v in plugin["versions"]]
        keys = [version_key(t) for t in texts]
        if len(set(texts)) != len(texts):
            problems.append(f"{name(plugin)}: a version is there twice")
        elif any(a <= b for a, b in zip(keys, keys[1:])):
            problems.append(f"{name(plugin)}: versions are not sorted newest first (SemVer precedence), "
                            "or two have the same precedence")
        listed = [v for v in plugin["versions"] if "withdrawn" not in v]
        if len(listed) > MAX_LISTED:
            problems.append(f"{name(plugin)}: {len(listed)} versions are not withdrawn; at most {MAX_LISTED} stay")
        for version in plugin["versions"]:
            where = f"{name(plugin)} {version['version']}"
            if version["hash"] in seen:
                problems.append(f"{where}: its hash is also {seen[version['hash']]}'s")
            seen[version["hash"]] = where
    for entry in trusted["blocked"]:
        where = f"blocked {entry['game']}/{entry['id']}"
        if entry["hash"] in seen:
            problems.append(f"{where}: its hash {entry['hash']} is also {seen[entry['hash']]}'s")
        seen[entry["hash"]] = where

    for entry in (catalog or {}).get("plugins", []):
        for plugin in plugins:
            if (plugin["game"], plugin["id"]) != ("eu4", entry.get("id")):
                continue
            for version in plugin["versions"]:
                if version["version"] != entry.get("version"):
                    continue
                if version["zip"]["sha256"] != entry.get("zip", {}).get("sha256"):
                    problems.append(f"{name(plugin)} {version['version']}: zip.sha256 differs from the pin in "
                                    "plugins.json")
                if withdrawn_now(version):
                    problems.append(f"plugins.json pins {entry['id']} {version['version']}, which trusted.json "
                                    "withdraws; move the pin to the newest version that is not withdrawn, or "
                                    "remove it")
    return problems


def refused_hashes(trusted: dict | None) -> dict[str, str]:
    """The folder hashes the catalog never pins: withdrawn versions and blocked entries, unless cleared."""
    if not trusted:
        return {}
    refused = {v["hash"]: "withdrawn" for p in trusted["plugins"] for v in p["versions"] if withdrawn_now(v)}
    refused.update({b["hash"]: "blocked" for b in trusted["blocked"] if in_force(b)})
    return refused


# --- The trusted list: against the base -----------------------------------------------------------------------------


@dataclasses.dataclass
class ToVerify:
    plugin: dict
    version: dict
    added: bool  # new in this change; otherwise changed in more than its withdrawal


def base_problems(trusted: dict, base: dict | None, catalog: dict | None,
                  created: bool) -> tuple[list[str], list[ToVerify], list[dict]]:
    """Finality, the `basis` rules and a new repository against the base; which versions to download, and the
    plugins whose `repository` changed under the same `repository_id` (a rename to look up by id).

    `base` is the base commit's trusted.json; None with `created` when the base has none, None without
    `created` when it is not known (no --base): then every version is verified and nothing is compared.
    """
    problems: list[str] = []
    head_plugins = {(p["game"], p["id"]): p for p in trusted["plugins"]}
    base_plugins = {(p["game"], p["id"]): p for p in (base or {}).get("plugins", [])}

    # Withdrawals and blocks are final (ADR 0016 point 7).
    head_blocked = {b["hash"] for b in trusted["blocked"]}
    head_blocks = {b["hash"]: b for b in trusted["blocked"]}
    for entry in (base or {}).get("blocked", []):
        if entry["hash"] not in head_blocked:
            problems.append(f"blocked {entry['game']}/{entry['id']} {entry['hash']} is removed; a block is final")
        elif "cleared" in entry and head_blocks[entry["hash"]] != entry:
            problems.append(f"blocked {entry['game']}/{entry['id']} {entry['hash']}: it is cleared, and a cleared "
                            "block never changes (ADR 0016 A5)")
    base_hashes = {v["hash"]: f"{name(p)} {v['version']}" for p in (base or {}).get("plugins", [])
                   for v in p["versions"]}
    base_blocked = {b["hash"] for b in (base or {}).get("blocked", [])}
    for entry in trusted["blocked"]:
        if entry["hash"] in base_hashes and entry["hash"] not in base_blocked:
            problems.append(f"blocked {entry['game']}/{entry['id']}: {entry['hash']} is {base_hashes[entry['hash']]}, "
                            "a listed version; a listed version that turns out malicious is withdrawn, not blocked")
    for key, old in base_plugins.items():
        new_versions = {v["version"]: v for v in head_plugins.get(key, {}).get("versions", [])}
        for version in old["versions"]:
            if "withdrawn" not in version:
                continue
            where = f"{name(old)} {version['version']}"
            new = new_versions.get(version["version"])
            if new is None:
                problems.append(f"{where} is withdrawn and removed; a withdrawn version stays for good")
            elif "withdrawn" not in new:
                problems.append(f"{where}: its withdrawal is removed; a withdrawal is final")
            elif new["hash"] != version["hash"]:
                problems.append(f"{where}: the hash of a withdrawn version changed")
            elif "cleared" in version["withdrawn"] and new["withdrawn"] != version["withdrawn"]:
                problems.append(f"{where}: its withdrawal is cleared, and a cleared withdrawal never changes "
                                "(ADR 0016 A5)")
            elif version["withdrawn"].get("harmful") and not new["withdrawn"].get("harmful"):
                problems.append(f"{where}: harmful is removed; a security withdrawal may gain it, never lose it "
                                "(a mistake is cleared: --clear)")

    to_verify: list[ToVerify] = []
    renamed: list[dict] = []
    pins = {e.get("id"): e for e in (catalog or {}).get("plugins", [])}
    for key, plugin in head_plugins.items():
        old = base_plugins.get(key)
        old_versions = {v["version"]: v for v in (old or {}).get("versions", [])}
        new_repository = old is not None and old["repository_id"] != plugin["repository_id"]
        new_workflow = old is not None and old["workflow"] != plugin["workflow"]
        if old is not None and not new_repository and old["repository"] != plugin["repository"]:
            renamed.append(plugin)
        for version in plugin["versions"]:
            where = f"{name(plugin)} {version['version']}"
            previous = old_versions.get(version["version"])
            if base is None and not created:
                to_verify.append(ToVerify(plugin, version, True))
                continue
            if previous is None:
                to_verify.append(ToVerify(plugin, version, True))
                # Check 7: baseline only when the list is created, for a team plugin's pinned version.
                if version["basis"] == "baseline":
                    match = REPOSITORY.fullmatch(plugin["repository"])
                    pinned = pins.get(plugin["id"]) if plugin["game"] == "eu4" else None
                    if not created:
                        problems.append(f"{where}: basis baseline is accepted only in the pull request that "
                                        "creates trusted.json; a new version is reviewed")
                    elif match.group(1) != OWNER:
                        problems.append(f"{where}: basis baseline is only for a repository of {OWNER}")
                    elif not pinned or pinned.get("version") != version["version"]:
                        problems.append(f"{where}: basis baseline is only for the version plugins.json pins")
                continue
            if previous["basis"] != version["basis"]:
                problems.append(f"{where}: basis changed from {previous['basis']}; a basis never changes")
            if new_repository and "withdrawn" not in version:
                problems.append(f"{where}: the plugin's repository_id changed, so its older versions that are not "
                                "withdrawn must be removed")
            changed = sorted(k for k in set(version) | set(previous)
                             if k not in ("withdrawn", "basis") and version.get(k) != previous.get(k))
            if changed:
                problems.append(f"{where}: its {', '.join(changed)} changed; a listed version never changes except "
                                "for its withdrawal (list a new version instead)")
            elif new_workflow and not new_repository and not withdrawn_now(version):
                # A new signer workflow: the versions that stay must be attested by it too.
                to_verify.append(ToVerify(plugin, version, False))
    return problems, to_verify, renamed


# --- The trusted list: one version (checks 1-5 and 8) ---------------------------------------------------------------


def certificate_problems(results: list[dict], repo: str, workflow: str, repository_id: int,
                         commit: str) -> list[str]:
    """What `gh attestation verify`'s JSON says against the pins: every attestation names the repository id, the
    commit, a GitHub-hosted runner and exactly that workflow as its signer."""
    if not results:
        return ["gh attestation verify returned no attestation"]
    problems: list[str] = []
    for result in results:
        try:
            certificate = result["verificationResult"]["signature"]["certificate"]
        except (KeyError, TypeError):
            problems.append("an attestation has no certificate in gh's JSON")
            continue
        if certificate.get("sourceRepositoryIdentifier") != str(repository_id):
            problems.append(f"the attestation's repository id is {certificate.get('sourceRepositoryIdentifier')}, "
                            f"the entry says {repository_id}")
        if certificate.get("sourceRepositoryDigest") != commit:
            problems.append(f"the attestation's commit is {certificate.get('sourceRepositoryDigest')}, "
                            f"the entry says {commit}")
        if certificate.get("runnerEnvironment") != "github-hosted":
            problems.append(f"the attestation's runner is {certificate.get('runnerEnvironment')!r}, not github-hosted")
        signer = f"https://github.com/{repo}/{workflow}@"
        if not str(certificate.get("buildSignerURI", "")).lower().startswith(signer.lower()):
            problems.append(f"the attestation's signer is {certificate.get('buildSignerURI')!r}, not {signer}…")
    return problems


def verify_version(plugin: dict, version: dict, added: bool, immutable: bool | None = None) -> list[str]:
    """Download one listed version and verify it; empty when it holds. `immutable` (default: `added`) asks for
    the immutable release of a reviewed version."""
    problems: list[str] = []
    asset = RELEASE_ASSET.fullmatch(version["zip"]["url"])
    tag = urllib.parse.unquote(asset.group(2))
    # 1. A release asset of the repository, with its SHA-256. A version listed before a rename keeps the old
    # name in its URL, which GitHub redirects; the attested repository id still has to match.
    if added and asset.group(1) != plugin["repository"]:
        return [f"the zip is not a release asset of {plugin['repository']}"]
    repo = asset.group(1).removeprefix("https://github.com/")
    try:
        data = download(version["zip"]["url"], MAX_ZIP_BYTES)
    except Problem as problem:
        return [str(problem)]
    digest = hashlib.sha256(data).hexdigest()
    if digest != version["zip"]["sha256"]:
        return [f"the zip's SHA-256 is {digest}, the entry says {version['zip']['sha256']}"]
    # 2. The attestation: repository, signer workflow, GitHub-hosted runner, commit, repository id.
    results: list[dict] = []
    with tempfile.TemporaryDirectory() as temp:
        file = pathlib.Path(temp) / asset.group(3)
        file.write_bytes(data)
        try:
            results = attestations(file, repo, plugin["workflow"], version["commit"])
        except Problem as problem:
            problems.append(str(problem))
    if not problems:
        problems += certificate_problems(results, repo, plugin["workflow"], plugin["repository_id"],
                                         version["commit"])
    # 3. The tag points to the commit.
    try:
        commit = tag_commit(repo, tag)
        if commit != version["commit"]:
            problems.append(f"the tag {tag} points to {commit}, the entry says {version['commit']}")
    except Problem as problem:
        problems.append(str(problem))
    # 4. The zip's layout, the folder hash and plugin.toml.
    try:
        folder = read_plugin_zip(data, plugin["id"])
    except Problem as problem:
        return problems + [str(problem)]
    if folder.hash != version["hash"]:
        problems.append(f"the folder hash of {folder.root} is {folder.hash}, the entry says {version['hash']}")
    if folder.manifest.get("id") != plugin["id"]:
        problems.append(f"plugin.toml's id is {folder.manifest.get('id')!r}, the entry says {plugin['id']!r}")
    if folder.manifest.get("version") != version["version"]:
        problems.append(f"plugin.toml's version is {folder.manifest.get('version')!r}, "
                        f"the entry says {version['version']!r}")
    if added and folder.manifest.get("repository") != plugin["repository"]:
        # Only for an added version: after a rename, older versions keep the old URL (#640).
        problems.append(f"plugin.toml's repository is {folder.manifest.get('repository')!r}, "
                        f"the entry says {plugin['repository']!r}")
    # 5. Every build belongs to the entry's game.
    try:
        builds = builds_of(folder.symbols)
    except Problem as problem:
        return problems + [str(problem)]
    for build in builds:
        if not isinstance(build, str) or not build.startswith(plugin["game"] + "-"):
            problems.append(f"symbols.toml names the build {build!r}, which is not {plugin['game']}'s")
    # 8. An immutable release for a reviewed version (#648); baseline versions predate the setting.
    if (added if immutable is None else immutable) and version["basis"] == "reviewed":
        try:
            release_verify(repo, tag)
        except Problem as problem:
            problems.append(str(problem))
    return problems


# --- Writing the list: <id>, --withdraw and --block -----------------------------------------------------------------


REVIEW = pathlib.Path(__file__).with_name("REVIEW.md")
MAIN_BLOB = f"https://github.com/{OWNER}/anvil/blob/main/"
MERGE_RULE = ("**Only the maintainer merges this pull request** ([ADR 0016](" + MAIN_BLOB +
              "docs/adr/0016-team-reviewed-plugin-list.md) point 8, `.github/CODEOWNERS`): an agent prepares it "
              "and never merges it.")


def today() -> str:
    return datetime.datetime.now(datetime.timezone.utc).date().isoformat()


def write_json(path: pathlib.Path, data: dict) -> None:
    path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")


def find_plugin(trusted: dict | None, plugin_id: str, game: str = "eu4") -> dict | None:
    for plugin in (trusted or {}).get("plugins", []):
        if (plugin["game"], plugin["id"]) == (game, plugin_id):
            return plugin
    return None


def repo_name(repository: str) -> str:
    match = REPOSITORY.fullmatch(repository.rstrip("/"))
    if not match:
        raise SystemExit(f"{repository} is not https://github.com/<owner>/<name>")
    return f"{match.group(1)}/{match.group(2)}"


def add_version(plugin: dict, version: dict) -> list[dict]:
    """Insert a version, newest first, and prune to the newest MAX_LISTED that are not withdrawn (withdrawn
    versions stay for good); the pruned versions."""
    versions = sorted(plugin["versions"] + [version], key=lambda v: version_key(v["version"]), reverse=True)
    pruned = [v for v in versions if "withdrawn" not in v][MAX_LISTED:]
    plugin["versions"] = [v for v in versions if all(v is not p for p in pruned)]
    return pruned


def review_checklist() -> str:
    """"The bar" and "The review" of catalog/REVIEW.md for a listing pull request: headings one level down,
    links absolute."""
    text = REVIEW.read_text(encoding="utf-8")
    parts = []
    for heading in ("## The bar", "## The review"):
        start = text.index(f"\n{heading}\n") + 1
        end = text.find("\n## ", start + len(heading))
        parts.append(text[start:end if end >= 0 else len(text)].rstrip())
    body = re.sub(r"^(#{2,5}) ", r"#\1 ", "\n\n".join(parts), flags=re.M)
    return body.replace("](../", f"]({MAIN_BLOB}").replace("](#", f"]({MAIN_BLOB}catalog/REVIEW.md#")


def table(rows: list[tuple[str, str]]) -> str:
    cells = [(key, value.replace("|", "\\|")) for key, value in rows]  # a | in a reason ends no cell
    return "| | |\n| --- | --- |\n" + "\n".join(f"| {key} | {value} |" for key, value in cells)


def listing_body(plugin: dict, version: dict, release: dict, previous: dict | None, pruned: list[dict],
                 pin_note: str) -> str:
    repository, commit = plugin["repository"], version["commit"]
    if previous:
        withdrawn = ", withdrawn" if "withdrawn" in previous else ""
        review = (f"A diff review from the nearest older listed version, {previous['version']} (`basis` "
                  f"{previous['basis']}{withdrawn}): [{previous['commit'][:12]}...{commit[:12]}]"
                  f"({repository}/compare/{previous['commit']}...{commit}).")
    elif len(plugin["versions"]) > 1:
        review = (f"No listed version is older than this release, so there is no diff to review: a full read of "
                  f"[its source]({repository}/tree/{commit}).")
    else:
        review = f"The plugin's first listed version: a full read of [its source]({repository}/tree/{commit})."
    rows = [
        ("Plugin", f"`{plugin['id']}` ({plugin['game']}), [{repo_name(repository)}]({repository}), "
                   f"repository id {plugin['repository_id']}"),
        ("Release", f"[{release['tagName']}]({release['url']})"),
        ("Commit", f"[`{commit}`]({repository}/tree/{commit})"),
        ("Zip", f"{version['zip']['url']}<br>SHA-256 `{version['zip']['sha256']}`"),
        ("Folder hash", f"`{version['hash']}`"),
        ("Basis", "`reviewed`"),
        ("Catalog pin", pin_note),
        ("Pruned", ", ".join(v["version"] for v in pruned) or "none (at most 10 listed versions that are not "
                                                             "withdrawn stay)"),
    ]
    return f"""`catalog/update.py {plugin['id']}` lists {plugin['id']} {version['version']} on the team's list (`catalog/trusted.json`).

{MERGE_RULE}

## The version

{table(rows)}

## The review

{review} The reviewer, an agent or a team member but never the plugin's author, ticks the checklist below and writes
the report; the maintainer reads the report and, in person, the parts under "What the maintainer reads", and decides
by merging. The author fills in "Files outside the plugin folder" below (or writes "none").

{review_checklist()}

## Evidence

`update.py` verified the version before writing it: the release asset and its SHA-256; `gh attestation verify` with
the repository, `{plugin['workflow']}`, a GitHub-hosted runner and the commit pinned, and the attested repository id;
the tag pointing to the commit; the zip's layout, the folder hash and `plugin.toml`; the builds; and an immutable
release. The `Catalog` step repeats these checks against the base branch.
"""


def list_release(args: argparse.Namespace, catalog: dict, trusted: dict | None) -> int:
    """`update.py <id>`: the catalog's pin and the listed version of one published release, in one pull request."""
    plugin_id = args.id
    entries = [e for e in catalog["plugins"] if e["id"] == plugin_id]
    plugin = find_plugin(trusted, plugin_id)
    restored = False
    lost = ""  # why a pin that a withdrawal removed does not come back
    if not entries and plugin is not None and plugin["versions"] and \
            all("withdrawn" in v for v in plugin["versions"]):
        # A withdrawal removed the pin (no listed version was left that is not withdrawn): it comes back with the
        # entry's fields. A plugin the team took out of the Catalog tab while versions were listed stays out.
        found = historic_entry(plugin_id, args.catalog)
        if found:
            entries = [copy.deepcopy(found[0])]
            catalog["plugins"].insert(min(found[1], len(catalog["plugins"])), entries[0])
            restored = True
        else:
            lost = f"; the Git history of {args.catalog.name} has no entry of it, so it is added by hand"
    if not entries and plugin is None:
        raise SystemExit(f"{plugin_id} is neither in the catalog nor on the trusted list")
    repo = repo_name(plugin["repository"] if plugin else entries[0]["repo"])
    asset_name = (entries[0]["zip"]["url"] if entries else plugin["versions"][0]["zip"]["url"]).rsplit("/", 1)[-1]
    release = release_of(repo, args.tag)
    assets = [a for a in release["assets"] if a["name"] == asset_name]
    if len(assets) != 1:
        raise SystemExit(f"{repo} {release['tagName']}: no asset named {asset_name}")
    url = assets[0]["url"]
    data = download(url, MAX_ZIP_BYTES)
    problems: list[str] = []
    old_pin = entries[0].get("version") if entries and not restored else None
    released = read_plugin_zip(data).manifest.get("version")
    # A listed release older than the pin leaves the pin alone: the Manager never offers an older version.
    keep_pin = (plugin is not None and old_pin is not None and version_key(released) is not None
                and version_key(old_pin) is not None and version_key(released) < version_key(old_pin))
    if entries and not keep_pin:
        fill_pin(entries[0], url, data)
        problems += [f"pin: {p}" for p in translation_problems(entries[0])]
    version = previous = None
    pruned: list[dict] = []
    if plugin is not None:
        folder = read_plugin_zip(data, plugin_id)
        text = folder.manifest.get("version")
        if version_key(text) is None:
            raise SystemExit(f"{repo} {release['tagName']}: plugin.toml's version {text!r} is not SemVer")
        if any(v["version"] == text for v in plugin["versions"]):
            raise SystemExit(f"{plugin_id} {text} is already on the trusted list")
        # The diff is reviewed from the nearest older listed version; without one the source is read in full.
        older = [v for v in plugin["versions"] if version_key(v["version"]) < version_key(text)]
        previous = older[0] if older else None
        version = {"version": text, "hash": folder.hash, "commit": tag_commit(repo, release["tagName"]),
                   "zip": {"url": url, "sha256": hashlib.sha256(data).hexdigest()}, "listed": today(),
                   "basis": "reviewed"}
        pruned = add_version(plugin, version)
        if any(v is version for v in pruned):
            raise SystemExit(f"{plugin_id} {text} is older than the newest {MAX_LISTED} listed versions")
        problems += [f"{name(plugin)} {text}: {p}" for p in verify_version(plugin, version, True)]
        problems += whole_file_problems(trusted, catalog)
    if entries and not keep_pin:
        problems += [f"pin: {p}" for p in verify(entries[0], refused_hashes(trusted))]
    new = entries[0]["version"] if entries else version["version"]
    if problems:
        print(f"{plugin_id} {version['version'] if version else new}: FAIL, nothing is written")
        for problem in problems:
            print(f"  {problem}")
        return 1
    if entries and not keep_pin:
        write_json(args.catalog, catalog)
        print(f"{plugin_id}: pinned {new}" + (" (the entry restored from Git history)" if restored else ""))
    elif keep_pin:
        print(f"{plugin_id}: the pin stays at {old_pin}, which is newer")
    if plugin is None:
        print(f"{plugin_id}: not on the trusted list" + ("" if trusted else " (trusted.json does not exist yet)")
              + "; a plugin's first entry is written by hand")
        return 0
    write_json(args.trusted, trusted)
    print(f"{plugin_id}: listed {version['version']} (reviewed)"
          + (f", pruned {', '.join(v['version'] for v in pruned)}" if pruned else ""))
    if not entries:
        pin_note = "none: the plugin is not in the catalog (the Catalog tab is the team's, ADR 0002)" + lost
    elif keep_pin:
        pin_note = f"{old_pin} (unchanged: this release is older, and the Manager never offers an older version)"
    elif restored:
        pin_note = (f"{new}, restored with the entry's name, summary, note and translations from Git history "
                    "(a withdrawal had removed the pin)")
    else:
        pin_note = f"{old_pin} → {new}" if old_pin != new else f"{new} (unchanged)"
    write_pr(args, f"chore(catalog): {plugin_id} {version['version']}",
             listing_body(plugin, version, release, previous, pruned, pin_note))
    return 0


def withdraw(args: argparse.Namespace, catalog: dict, trusted: dict | None) -> int:
    """`--withdraw <id> <version>`: withdraw a listed version; a pin of it moves to the newest listed version that is
    not withdrawn, or goes (ADR 0016 point 7)."""
    plugin_id, text = args.withdraw
    plugin = find_plugin(trusted, plugin_id)
    if plugin is None:
        raise SystemExit(f"{plugin_id} is not on the trusted list")
    version = next((v for v in plugin["versions"] if v["version"] == text), None)
    if version is None:
        raise SystemExit(f"{plugin_id} {text} is not listed; only a listed version can be withdrawn "
                         "(a harmful version that was never listed is blocked: --block)")
    if "withdrawn" in version:
        raise SystemExit(f"{plugin_id} {text} is already withdrawn")
    version["withdrawn"] = {"date": today(), "kind": args.kind, "reason": args.reason}
    if args.harmful:
        version["withdrawn"]["harmful"] = True
    entries = [e for e in catalog["plugins"] if e["id"] == plugin_id]
    problems: list[str] = []
    if not entries:
        pin_note = "none: the plugin is not in the catalog"
    elif entries[0].get("version") != text:
        pin_note = f"{entries[0].get('version')} (unchanged)"
    else:
        remaining = [v for v in plugin["versions"] if not withdrawn_now(v)]
        if remaining:
            target = remaining[0]
            fill_pin(entries[0], target["zip"]["url"], download(target["zip"]["url"], MAX_ZIP_BYTES))
            problems += [f"pin: {p}" for p in verify(entries[0], refused_hashes(trusted))]
            pin_note = f"{text} → {target['version']}, the newest listed version that is not withdrawn"
            if version_key(target["version"]) < version_key(text):
                pin_note += ("; players who have the withdrawn version are warned, and the Manager does not offer "
                             "the older version as an update")
        else:
            catalog["plugins"].remove(entries[0])
            pin_note = (f"removed: no listed version of {plugin_id} is left that is not withdrawn, so it leaves the "
                        f"Catalog tab until a fixed release; `update.py {plugin_id}` then restores the entry")
    problems += whole_file_problems(trusted, catalog)
    if problems:
        print(f"withdraw {plugin_id} {text}: FAIL, nothing is written")
        for problem in problems:
            print(f"  {problem}")
        return 1
    write_json(args.catalog, catalog)
    write_json(args.trusted, trusted)
    harmful = ", harmful" if args.harmful else ""
    print(f"{plugin_id} {text}: withdrawn ({args.kind}{harmful}); catalog pin: {pin_note}")
    rows = [("Version", f"{plugin_id} {text}, folder hash `{version['hash']}`, listed {version['listed']} "
                        f"(`basis` {version['basis']})"),
            ("Kind", f"`{args.kind}`" + (", `harmful`: Anvil holds it, so it does not load until the player "
                                          "overrules the hold in the Manager (ADR 0016 A2)" if args.harmful else "")),
            ("Reason", args.reason), ("Date", version["withdrawn"]["date"]), ("Catalog pin", pin_note)]
    malice = ("\n**Of malice** (required for `harmful`, [catalog/REVIEW.md]"
              f"({MAIN_BLOB}catalog/REVIEW.md#withdrawals-and-blocks)): _the sample, how it was obtained, what it "
              "does._\n" if args.harmful else "")
    write_pr(args, f"chore(catalog): withdraw {plugin_id} {text}", f"""`catalog/update.py --withdraw` withdraws {plugin_id} {text} from the team's list.

{MERGE_RULE}

{table(rows)}

A withdrawal is final: CI refuses a later pull request that removes it, and a mistake is cleared (`--clear`).
{"Anvil holds this version: the loader does not load it, and the player can overrule the hold in the Manager only." if args.harmful else "Anvil warns the players who run, installed or would approve this version and never revokes anything by itself."}

## Evidence
{malice}
The `Catalog` step takes the fast path for the withdrawal: the whole-file checks, finality against the base branch,
and no download of the listed versions{"; the moved pin is downloaded and verified like every pin" if "→" in pin_note else ""}.
`update.py` ran the whole-file checks before writing.
""")
    return 0


def block(args: argparse.Namespace, catalog: dict, trusted: dict | None) -> int:
    """`--block <folder>`: add the folder hash of a harmful plugin version that was never listed to `blocked`."""
    if trusted is None:
        raise SystemExit("catalog/trusted.json does not exist yet")
    folder = read_plugin_folder(pathlib.Path(args.block))
    plugin_id = folder.manifest.get("id")
    if not valid_plugin_id(plugin_id):
        raise SystemExit(f"{args.block}: plugin.toml's id {plugin_id!r} is not a plugin id")
    for plugin in trusted["plugins"]:
        for version in plugin["versions"]:
            if version["hash"] == folder.hash:
                raise SystemExit(f"{folder.hash} is {name(plugin)} {version['version']}, a listed version: "
                                 "withdraw it (--withdraw) instead")
    if any(b["hash"] == folder.hash for b in trusted["blocked"]):
        raise SystemExit(f"{folder.hash} is already blocked")
    for pin in catalog["plugins"]:
        if pin["id"] == plugin_id and read_plugin_zip(download(pin["zip"]["url"], MAX_ZIP_BYTES)).hash == folder.hash:
            raise SystemExit(f"{folder.hash} is the zip plugins.json pins for {plugin_id} {pin['version']}: move or "
                             "remove the pin first")
    entry = {"game": "eu4", "id": plugin_id, "hash": folder.hash}
    if args.workshop:
        entry["workshop"] = args.workshop
    entry.update(date=today(), reason=args.reason)
    trusted["blocked"].append(entry)
    trusted["blocked"].sort(key=lambda b: (b["game"], b["id"], b["hash"]))
    problems = whole_file_problems(trusted, None)
    if problems:
        print(f"block {plugin_id}: FAIL, nothing is written")
        for problem in problems:
            print(f"  {problem}")
        return 1
    write_json(args.trusted, trusted)
    print(f"{plugin_id}: blocked {folder.hash}")
    size = sum(len(c) for c in folder.files.values())
    rows = [("Id", f"`{plugin_id}` (its `plugin.toml`)"), ("Folder hash", f"`{folder.hash}`"),
            ("Workshop", args.workshop or "none given"), ("Date", entry["date"]), ("Reason", args.reason)]
    write_pr(args, f"chore(catalog): block {plugin_id} {folder.hash[:8]}", f"""`catalog/update.py --block` adds a plugin version that was never listed and is known to be harmful to `blocked` in the team's list.

{MERGE_RULE}

{table(rows)}

A block is final (CI refuses a pull request that removes it) and is for malice with evidence only, never for an
ordinary bug.

## Evidence

**Of malice** (required, [catalog/REVIEW.md]({MAIN_BLOB}catalog/REVIEW.md#withdrawals-and-blocks)): _the Workshop
item or the sample, how it was obtained, what it does._

**Of the hash:** `update.py --block` hashed the folder `{folder.root}` as design §14.1 does ({len(folder.files)}
files, {size} bytes; links refused, never followed). The `Catalog` step runs the whole-file checks without downloads.
""")
    return 0


def clear(args: argparse.Namespace, trusted: dict | None) -> int:
    """`--clear <hash>`: take back a withdrawal or a block the team got wrong (ADR 0016 A5). The mark stays in the
    file with `cleared`, for good; Anvil lifts the holds it set and warns about the version no more."""
    if trusted is None:
        raise SystemExit("catalog/trusted.json does not exist yet")
    target = args.clear.lower()
    if not fullmatch(HEX64, target):
        raise SystemExit(f"{args.clear} is not a folder hash (64 hex digits)")
    mark, what = None, ""
    for plugin in trusted["plugins"]:
        for version in plugin["versions"]:
            if version["hash"] == target:
                if "withdrawn" not in version:
                    raise SystemExit(f"{target} is {name(plugin)} {version['version']}, which is not withdrawn")
                mark, what = version["withdrawn"], f"the withdrawal of {name(plugin)} {version['version']}"
    for entry in trusted["blocked"]:
        if entry["hash"] == target:
            mark, what = entry, f"the block of {entry['game']}/{entry['id']}"
    if mark is None:
        raise SystemExit(f"{target} is neither withdrawn nor blocked in the team's list")
    if "cleared" in mark:
        raise SystemExit(f"{what} is already cleared, which is final")
    mark["cleared"] = {"date": today(), "reason": args.reason}
    problems = whole_file_problems(trusted, None)
    if problems:
        print(f"clear {target}: FAIL, nothing is written")
        for problem in problems:
            print(f"  {problem}")
        return 1
    write_json(args.trusted, trusted)
    print(f"cleared {what} ({target})")
    rows = [("Mark", what), ("Folder hash", f"`{target}`"), ("Marked", mark["date"]), ("Cleared", mark["cleared"]["date"]),
            ("Reason", args.reason)]
    write_pr(args, f"chore(catalog): clear {target[:8]}", f"""`catalog/update.py --clear` takes back {what} in the team's list (ADR 0016 A5).

{MERGE_RULE}

{table(rows)}

The mark stays in the file with `cleared`, and a cleared mark is final: no later withdrawal or block of this hash.
Anvil lifts the holds it set for this hash at its next signed fetch (or with the next release), warns about it no
more, and says once "The Anvil team took back its mark". A cleared block's hash stays unlisted. Name the mark in the
next release's notes.

## Evidence

**Of the mistake** (required): _why the mark was wrong._

The `Catalog` step takes the fast path: the whole-file checks and finality against the base branch, no download.
""")
    return 0


def write_pr(args: argparse.Namespace, title: str, body: str) -> None:
    """Print the pull request's title and write its body for `gh pr create --body-file`."""
    path = args.pr_body or pathlib.Path(tempfile.gettempdir()) / (re.sub(r"[^a-z0-9.]+", "-", title.lower()) + ".md")
    path.write_text(body, encoding="utf-8", newline="\n")
    print(f"pull request title: {title}")
    print(f"pull request body: {path}")


# --- The Anvil pin (ADR 0026) ---------------------------------------------------------------------------------------
#
# catalog/anvil.json pins the stable Anvil release that the updater installs (ADR 0026 point 11, the versioned
# install spec §5). It moves only through a pull request; its signed envelope is the maintainer's go-ahead for
# automatic updates. "Latest" is never what updates players.

ANVIL_PIN = pathlib.Path(__file__).with_name("anvil.json")
ANVIL_PIN_SCHEMA = 1
ANVIL_REPO = f"{OWNER}/anvil"
ANVIL_REPOSITORY_ID = 1419958150  # gh api repos/happy-dwarf-team/anvil --jq .id
ANVIL_WORKFLOW = ".github/workflows/release.yml"  # the workflow that attests the release files
ANVIL_MIRROR = "https://dl.happydwarf.dev/anvil/"
ANVIL_ASSETS = {"package": "anvil-windows-x64.zip", "manager": "AnvilManager.exe"}
MAX_ANVIL_BYTES = 256 << 20
MAX_WITHDRAWN = 32  # anvil.json's withdrawn versions
MAX_NOTES = 20
MAX_NOTE = 300
MAX_PACKAGE_ENTRIES = 4096  # the zip check of the spec's §6
MANIFEST_FILE = re.compile(r"file ([0-9a-f]{64}) (0|[1-9][0-9]*) (.+)")
# What a package holds besides its version folder (spec §6), in lower case, and the folder entries around them.
# AnvilManager.exe and SHA256SUMS.txt are for a player who unpacks the zip by hand; the updater leaves them out.
PACKAGE_OUTSIDE = {"version.dll", "anvil/anvil.toml", "anvil/plugins/readme.txt", "anvilmanager.exe", "sha256sums.txt"}
PACKAGE_FOLDERS = {"anvil/", "anvil/versions/", "anvil/plugins/"}


def anvil_urls(version: str, tag: str, asset: str) -> tuple[str, str]:
    """The mirror's URL and the GitHub release's of a release file (spec §5, "Hosts")."""
    return (f"{ANVIL_MIRROR}{version}/{asset}",
            f"https://github.com/{ANVIL_REPO}/releases/download/{urllib.parse.quote(tag, safe='')}/{asset}")


NOTE_LANGUAGES = ["en", *LANGUAGES]  # "en" required; the others are src/i18n/translations/


def breaks_a_line(c: str) -> bool:
    """A C0 or C1 control, DEL, or a Unicode line or paragraph separator: a note is one line."""
    return ord(c) < 0x20 or 0x7F <= ord(c) <= 0x9F or c in "  "


def valid_note(text: object) -> bool:
    return (isinstance(text, str) and text.strip() == text and 0 < len(text) <= MAX_NOTE
            and not any(breaks_a_line(c) for c in text))


def notes_problems(notes: object, where: str = "anvil.json: notes") -> list[str]:
    """`notes`: {"en": [...], "<code>": [...]}, "en" required, the other codes the overlay's languages; each list
    at most MAX_NOTES lines of 1 to MAX_NOTE characters."""
    if not isinstance(notes, dict):
        return [f"{where} is not an object of languages ({', '.join(NOTE_LANGUAGES)})"]
    problems = [] if "en" in notes else [f"{where}.en is missing; English is required"]
    for code, lines in notes.items():
        if code not in NOTE_LANGUAGES:
            problems.append(f"{where}.{code}: not a language of Anvil ({', '.join(NOTE_LANGUAGES)})")
        elif not isinstance(lines, list) or len(lines) > MAX_NOTES:
            problems.append(f"{where}.{code} is not a list of at most {MAX_NOTES} lines")
        else:
            for n, note in enumerate(lines, 1):
                if not valid_note(note):
                    problems.append(f"{where}.{code}: note {n} is not one line of 1 to {MAX_NOTE} characters")
    return problems


def withdrawn_problems(withdrawn: object) -> list[str]:
    """anvil.json's `withdrawn` (ADR 0026 point 17): stable SemVer versions, each once, at most MAX_WITHDRAWN."""
    if not isinstance(withdrawn, list):
        return ["anvil.json: withdrawn is not a list"]
    problems = []
    if len(withdrawn) > MAX_WITHDRAWN:
        problems.append(f"anvil.json: withdrawn lists more than {MAX_WITHDRAWN} versions")
    for version in withdrawn:
        if not isinstance(version, str) or version_key(version) is None or "-" in version or "+" in version:
            problems.append(f"anvil.json: withdrawn {version!r} is not a stable SemVer version")
    if len(set(map(str, withdrawn))) != len(withdrawn):
        problems.append("anvil.json: withdrawn lists a version twice")
    return problems


def anvil_pin_problems(document: object) -> list[str]:
    """catalog/anvil.json as CI requires it: {"schema": 1, "anvil": null} or a pin in the form of spec §5. Unknown
    keys are refused here, so that a misspelt key never reaches readers, which ignore unknown keys."""
    problems = keys_problems(document, "anvil.json", ("schema", "anvil"), ("withdrawn",))
    if problems:
        return problems
    if type(document["schema"]) is not int or document["schema"] != ANVIL_PIN_SCHEMA:
        return [f"anvil.json: schema is not {ANVIL_PIN_SCHEMA}"]
    problems = withdrawn_problems(document.get("withdrawn", []))
    pin = document["anvil"]
    if pin is None:
        return problems
    if isinstance(pin, dict) and pin.get("version") in document.get("withdrawn", []):
        problems.append(f"anvil.json: the pinned version {pin['version']} is withdrawn")
    if problems:
        return problems
    problems = keys_problems(pin, "anvil.json: anvil",
                             ("version", "tag", "package", "manager", "min_loader_abi", "notes", "published"))
    if problems:
        return problems
    version, tag = pin["version"], pin["tag"]
    if version_key(version) is None:
        return [f"anvil.json: version {version!r} is not a SemVer version"]
    if "-" in version or "+" in version:
        return [f"anvil.json: version {version} is a pre-release or has build metadata; the pin is a stable "
                "release (ADR 0026 point 11)"]
    if tag != f"v{version}":
        problems.append(f"anvil.json: tag is {tag!r}, not 'v{version}'")
        tag = f"v{version}"
    for key, asset in ANVIL_ASSETS.items():
        where = f"anvil.json: anvil.{key}"
        file = pin[key]
        found = keys_problems(file, where, ("url", "fallback_url", "size", "sha256"))
        if found:
            problems += found
            continue
        url, fallback = anvil_urls(version, tag, asset)
        if file["url"] != url:
            problems.append(f"{where}: url is not {url}")
        if file["fallback_url"] != fallback:
            problems.append(f"{where}: fallback_url is not {fallback}")
        if type(file["size"]) is not int or not 0 < file["size"] <= MAX_ANVIL_BYTES:
            problems.append(f"{where}: size is not a whole number from 1 to {MAX_ANVIL_BYTES} (256 MB)")
        if not fullmatch(HEX64, file["sha256"]):
            problems.append(f"{where}: sha256 is not 64 lower-case hex digits")
    if type(pin["min_loader_abi"]) is not int or pin["min_loader_abi"] < 1:
        problems.append("anvil.json: min_loader_abi is not a positive whole number")
    problems += notes_problems(pin["notes"])
    if not valid_date(pin["published"]):
        problems.append("anvil.json: published is not a date (YYYY-MM-DD)")
    return problems


def manifest_problems(text: str, files: dict[str, bytes], version: str) -> tuple[list[str], int | None]:
    """A version folder's manifest.txt (spec §2) against the folder's files (relative path in lower case -> bytes);
    paths compare without case, as on Windows. (problems, core_min_loader_abi)."""
    lines = text.replace("\r\n", "\n").removesuffix("\n").split("\n")
    head = [("anvil-manifest", "1"), ("version", version)]
    problems: list[str] = []
    for n, (key, value) in enumerate(head):
        if n >= len(lines) or lines[n] != f"{key} {value}":
            problems.append(f"manifest.txt: line {n + 1} is not '{key} {value}'")
    numbers: dict[str, int] = {}
    for n, key in enumerate(("loader_abi", "core_min_loader_abi"), len(head)):
        match = re.fullmatch(rf"{key} ([1-9][0-9]{{0,8}})", lines[n]) if n < len(lines) else None
        if not match:
            problems.append(f"manifest.txt: line {n + 1} is not '{key} <a positive whole number>'")
        else:
            numbers[key] = int(match.group(1))
    if problems:
        return problems, None
    if numbers["core_min_loader_abi"] > numbers["loader_abi"]:
        problems.append(f"manifest.txt: core_min_loader_abi {numbers['core_min_loader_abi']} is above the package's "
                        f"own loader_abi {numbers['loader_abi']}")
    listed: list[str] = []
    lowered: set[str] = set()
    for n, line in enumerate(lines[4:], 5):
        match = MANIFEST_FILE.fullmatch(line)
        if not match:
            problems.append(f"manifest.txt: line {n} is not 'file <sha256> <size> <path>'")
            continue
        digest, size, path = match.group(1), int(match.group(2)), match.group(3)
        if (path.startswith("/") or "\\" in path or ":" in path
                or any(part in ("", ".", "..") for part in path.split("/"))):
            problems.append(f"manifest.txt: line {n}: {path!r} is not a relative path with forward slashes")
            continue
        key = path.lower()
        if key == "manifest.txt" or key in lowered:
            what = "twice (or in two cases)" if key in lowered else "in itself"
            problems.append(f"manifest.txt: {path} is listed {what}")
            continue
        listed.append(path)
        lowered.add(key)
        if key not in files:
            problems.append(f"manifest.txt lists {path}, which the version folder does not hold")
        elif len(files[key]) != size or hashlib.sha256(files[key]).hexdigest() != digest:
            problems.append(f"manifest.txt: {path} has another size or SHA-256 in the version folder")
    if listed != sorted(listed, key=lambda p: p.encode("utf-8")):
        problems.append("manifest.txt: the paths are not sorted bytewise")
    for path in sorted(set(files) - lowered - {"manifest.txt"}):
        problems.append(f"the version folder holds {path}, which manifest.txt does not list")
    if "anvil_core.dll" not in lowered:
        problems.append("manifest.txt does not list anvil_core.dll, which the loader hashes at every start")
    return problems, numbers["core_min_loader_abi"]


def package_problems(data: bytes, version: str) -> tuple[list[str], int | None]:
    """The release's anvil-windows-x64.zip in the versioned layout (spec §6): the zip check, only the entries §6
    lists, the loader at the top, and anvil/versions/<version>/ against its manifest.txt. Paths compare without case,
    as Windows unpacks them. (problems, the manifest's core_min_loader_abi)."""
    try:
        archive = zipfile.ZipFile(io.BytesIO(data))
        infos = archive.infolist()
    except (zipfile.BadZipFile, UnicodeDecodeError, ValueError) as error:
        return [f"the package is not a zip that can be read: {error}"], None
    folder = f"anvil/versions/{version}/".lower()
    files: dict[str, bytes] = {}  # by the path relative to the version folder, in lower case
    problems: list[str] = []
    with archive:
        if len(infos) > MAX_PACKAGE_ENTRIES:
            return [f"the package has more than {MAX_PACKAGE_ENTRIES} entries"], None
        if sum(i.file_size for i in infos) > MAX_ANVIL_BYTES:
            return [f"the package unpacks to more than {MAX_ANVIL_BYTES >> 20} MB"], None
        names: set[str] = set()
        for info in infos:
            problem = name_problem(info.orig_filename)
            if problem:
                return [f"the package's {info.orig_filename!r} {problem}"], None
            if (info.external_attr >> 16) & 0o170000 == 0o120000:
                return [f"the package's {info.filename} is a link"], None
            lower = info.filename.lower()
            if lower in names:
                return [f"the package holds {info.filename} twice (or in two cases)"], None
            names.add(lower)
            if lower.startswith(folder):
                if lower.endswith("/"):
                    continue
                try:
                    files[lower[len(folder):]] = archive.read(info)
                except (zipfile.BadZipFile, NotImplementedError, RuntimeError, OSError, EOFError,
                        zlib.error) as error:
                    return [f"cannot read the package's {info.filename}: {error}"], None
            elif lower not in PACKAGE_OUTSIDE and lower not in PACKAGE_FOLDERS:
                problems.append(f"the package holds {info.filename}, outside version.dll, {folder}, "
                                "anvil/anvil.toml, anvil/plugins/README.txt, AnvilManager.exe and SHA256SUMS.txt "
                                "(spec §6)")
    if "version.dll" not in names:
        problems.append("the package has no version.dll (the loader) at its top level")
    if "manifest.txt" not in files:
        return problems + [f"the package has no {folder}manifest.txt: it is not in the versioned layout "
                           "(ADR 0026), so the updater cannot install it"], None
    try:
        text = files["manifest.txt"].decode("utf-8")
    except UnicodeDecodeError:
        return problems + ["manifest.txt is not UTF-8"], None
    found, minimum = manifest_problems(text, files, version)
    return problems + found, minimum


def verify_anvil_pin(pin: dict) -> list[str]:
    """Download a pin's files from the mirror and from the GitHub release: each has the pin's size and SHA-256, the
    GitHub copies the build provenance of release.yml at the tag's commit, and the package its manifest."""
    problems: list[str] = []
    try:
        commit = tag_commit(ANVIL_REPO, pin["tag"])
    except Problem as problem:
        return [str(problem)]
    for key, asset in ANVIL_ASSETS.items():
        file = pin[key]
        github = None
        for which in ("fallback_url", "url"):
            try:
                data = download(file[which], file["size"])
            except Problem as problem:
                problems.append(f"{key}: {problem}")
                continue
            digest = hashlib.sha256(data).hexdigest()
            if len(data) != file["size"] or digest != file["sha256"]:
                problems.append(f"{key}: {file[which]} has {len(data)} bytes and SHA-256 {digest}; the pin says "
                                f"{file['size']} and {file['sha256']}")
            elif which == "fallback_url":
                github = data
        if github is None:
            continue
        with tempfile.TemporaryDirectory() as temp:
            path = pathlib.Path(temp) / asset
            path.write_bytes(github)
            try:
                results = attestations(path, ANVIL_REPO, ANVIL_WORKFLOW, commit)
            except Problem as problem:
                problems.append(f"{key}: {problem}")
            else:
                problems += [f"{key}: {p}" for p in certificate_problems(results, ANVIL_REPO, ANVIL_WORKFLOW,
                                                                         ANVIL_REPOSITORY_ID, commit)]
        if key == "package":
            found, minimum = package_problems(github, pin["version"])
            problems += [f"package: {p}" for p in found]
            if minimum is not None and minimum != pin["min_loader_abi"]:
                problems.append(f"min_loader_abi is {pin['min_loader_abi']}, the package's manifest.txt says "
                                f"core_min_loader_abi {minimum}")
    return problems


def anvil_pin_changed(path: pathlib.Path, base: pathlib.Path | None) -> bool:
    """Whether anvil.json or its envelope differs from the base's copies (`--base-signed`); True without a base."""
    if base is None:
        return True
    envelope = path.with_name(envelope_name(path.name))
    return any(read_optional(base, file.name) != (file.read_bytes() if file.exists() else None)
               for file in (path, envelope))


def check_anvil_pin(path: pathlib.Path, download_files: bool = True) -> bool:
    """--check: catalog/anvil.json's form and, with a pin and `download_files`, its files. The pull request check
    downloads them only when the pin or its envelope changed; the weekly check (--all) always does."""
    if not path.exists():
        print("anvil.json: FAIL\n  it is missing; it is {\"schema\": 1, \"anvil\": null} while no release is pinned")
        return False
    try:
        document = load_json(path, "anvil.json")
    except SystemExit as error:
        print(f"anvil.json: FAIL\n  {error}")
        return False
    problems = anvil_pin_problems(document)
    pinned = ""
    if not problems:
        pin = document["anvil"]
        pinned = f" (Anvil {pin['version']})" if pin else " (no release pinned)"
        if pin and download_files:
            problems = verify_anvil_pin(pin)
        elif pin:
            pinned = (f" (Anvil {pin['version']}, unchanged against the base: its files are not downloaded here; the "
                      "weekly check downloads them)")
    print(f"anvil.json{pinned}: {'ok' if not problems else 'FAIL'}")
    for problem in problems:
        print(f"  {problem}")
    return not problems


CHANGELOG_LINKS = re.compile(r"\s*\((?:\[[^\]]*\]\([^)]*\)(?:,\s*)?)+\)")
CHANGELOG_CLOSES = re.compile(r",?\s*closes\s+(?:\[[^\]]*\]\([^)]*\)(?:,?\s*)?)+", re.I)


def notes_from_changelog(text: str, version: str) -> list[str]:
    """The entries of a version's section of CHANGELOG.md as players' lines: without the issue and commit links,
    the bold of a scope and code marks."""
    lines = text.replace("\r\n", "\n").split("\n")
    heading = re.compile(rf"##\s+\[?{re.escape(version)}\]?(?:\(|\s|$)")
    start = next((n for n, line in enumerate(lines) if heading.match(line)), None)
    if start is None:
        raise Problem(f"CHANGELOG.md has no section for {version}")
    notes: list[str] = []
    for line in lines[start + 1:]:
        if line.startswith("## "):
            break
        if not line.startswith(("* ", "- ")):
            continue
        note = CHANGELOG_CLOSES.sub("", CHANGELOG_LINKS.sub("", line[2:]))
        note = re.sub(r"\*\*([^*]+)\*\*", r"\1", note)
        note = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", note).replace("`", "")
        notes.append(" ".join(note.split()))
    return notes


def notes_from_whats_new(text: str, version: str) -> dict | None:
    """The pin's `notes` from whats-new.json's entry for the version: its `notes` as "en", its `translations.<code>`
    as "<code>"; None when the file has no entry for it. The pin's own check then validates the map."""
    try:
        document = json.loads(text, object_pairs_hook=unique_keys)
    except ValueError as error:
        raise Problem(f"{WHATS_NEW} does not parse: {error}") from None
    releases = document.get("releases") if isinstance(document, dict) else None
    if not isinstance(releases, list):
        raise Problem(f"{WHATS_NEW} has no list of releases")
    entries = [r for r in releases if isinstance(r, dict) and r.get("version") == version]
    if not entries:
        return None
    if len(entries) > 1:
        raise Problem(f"{WHATS_NEW} has {version} twice")
    entry = entries[0]
    translations = entry.get("translations", {})
    if not isinstance(translations, dict):
        raise Problem(f"{WHATS_NEW}: the translations of {version} are not an object of languages")
    return {"en": entry.get("notes"), **translations}


def anvil_withdraw(args: argparse.Namespace) -> int:
    """--anvil-withdraw <version>: list a released Anvil version in anvil.json's `withdrawn` (ADR 0026 point 17).
    Updaters drop it while it is staged and unused, and `auto` never stages it; pin a fixed release as well."""
    version = args.anvil_withdraw.removeprefix("v")
    document = load_json(args.anvil, "anvil.json")
    if anvil_pin_problems(document):
        raise SystemExit("anvil.json does not validate; run --check")
    withdrawn = list(document.get("withdrawn", []))
    if version in withdrawn:
        raise SystemExit(f"--anvil-withdraw: {version} is withdrawn already")
    withdrawn.append(version)
    withdrawn.sort(key=version_key)
    document["withdrawn"] = withdrawn
    problems = withdrawn_problems(withdrawn)
    if document["anvil"] is not None and document["anvil"]["version"] == version:
        problems.append(f"{version} is the pinned version: pin a fixed release (--anvil-pin) first")
    if problems:
        print(f"Anvil {version}: FAIL, nothing is written")
        for problem in problems:
            print(f"  {problem}")
        return 1
    write_json(args.anvil, document)
    print(f"anvil.json: Anvil {version} withdrawn; sign the catalog (--sign) so updaters act on it")
    return 0


def anvil_pin(args: argparse.Namespace) -> int:
    """--anvil-pin <version>: pin a published Anvil release in catalog/anvil.json."""
    version = args.anvil_pin.removeprefix("v")
    key = version_key(version)
    if key is None:
        raise SystemExit(f"--anvil-pin: {args.anvil_pin} is not a SemVer version")
    if "-" in version or "+" in version:
        raise SystemExit(f"--anvil-pin: {version} is a pre-release or has build metadata; the pin is a stable "
                         "release (ADR 0026)")
    tag = f"v{version}"
    current = load_json(args.anvil, "anvil.json") if args.anvil.exists() else {"schema": ANVIL_PIN_SCHEMA,
                                                                              "anvil": None}
    if anvil_pin_problems(current):
        raise SystemExit("anvil.json does not validate; run --check")
    old = current["anvil"]["version"] if current["anvil"] else None
    if old == version:
        raise SystemExit(f"--anvil-pin: {version} is pinned already")
    withdrawn = current.get("withdrawn", [])
    if version in withdrawn:
        raise SystemExit(f"--anvil-pin: {version} is withdrawn (anvil.json's withdrawn); pin a fixed release")
    # A lower version withdraws a bad release: updaters stop offering the newer one and never downgrade by themselves.
    backwards = old is not None and version_key(old) > key
    release = release_of(ANVIL_REPO, tag)
    pin: dict = {"version": version, "tag": tag}
    for name_, asset in ANVIL_ASSETS.items():
        url, fallback = anvil_urls(version, tag, asset)
        found = [a for a in release["assets"] if a["name"] == asset]
        if len(found) != 1 or found[0]["url"] != fallback:
            raise SystemExit(f"{ANVIL_REPO} {tag}: no asset {asset} at {fallback}")
        data = download(fallback, MAX_ANVIL_BYTES)
        pin[name_] = {"url": url, "fallback_url": fallback, "size": len(data),
                      "sha256": hashlib.sha256(data).hexdigest()}
        if name_ == "package":
            problems, minimum = package_problems(data, version)
            if problems:
                print(f"Anvil {version}: FAIL, nothing is written")
                for problem in problems:
                    print(f"  package: {problem}")
                return 1
            pin["min_loader_abi"] = minimum
    if args.notes:
        notes = load_json(args.notes, "--notes")
        source = f"`{args.notes.name}`, written for players"
    else:
        whats_new = whats_new_at(ANVIL_REPO, tag)
        notes = notes_from_whats_new(whats_new, version) if whats_new is not None else None
        if notes is not None:
            source = f"the {version} entry of `{WHATS_NEW}` at {tag}"
        else:
            notes = {"en": notes_from_changelog(changelog_at(ANVIL_REPO, tag), version)}
            source = (f"the {version} section of CHANGELOG.md, without its links (English only: `{WHATS_NEW}` at "
                      f"{tag} has no entry for {version})")
    pin["notes"] = notes
    pin["published"] = str(release.get("publishedAt") or today())[:10]
    document = {"schema": ANVIL_PIN_SCHEMA, "anvil": pin}
    if withdrawn:
        document["withdrawn"] = withdrawn
    problems = anvil_pin_problems(document)
    if any("anvil.json: notes" in p for p in problems):
        problems.append(f"the notes come from {source}; write a JSON object of languages ({', '.join(NOTE_LANGUAGES)}"
                        f", \"en\" required), each at most {MAX_NOTES} lines of at most {MAX_NOTE} characters for "
                        "players, to a file and pass it with --notes")
    if not problems:
        problems = verify_anvil_pin(pin)
    if problems:
        print(f"Anvil {version}: FAIL, nothing is written")
        for problem in problems:
            print(f"  {problem}")
        return 1
    write_json(args.anvil, document)
    print(f"anvil.json: pinned Anvil {version}" + (f" (was {old}{', going back' if backwards else ''})" if old else ""))
    change = f"{old} → {version}" if old else f"none → {version}"
    if backwards:
        change += (f" (**going back**: updaters stop offering {old}; an install on {old} stays on it, since an "
                   "updater never downgrades by itself)")
    rows = [("Release", f"[{tag}]({release['url']}), published {pin['published']}"), ("Pin", change)]
    for name_ in ANVIL_ASSETS:
        file = pin[name_]
        rows.append((name_.capitalize(), f"{file['url']}<br>{file['fallback_url']}<br>{file['size']} bytes, "
                                         f"SHA-256 `{file['sha256']}`"))
    languages = ", ".join(f"{code} ({len(lines)})" for code, lines in notes.items())
    rows += [("min_loader_abi", str(pin["min_loader_abi"])), ("Notes", f"{languages}, from {source}")]
    note_list = "\n\n".join(f"**{code}**\n\n" + ("\n".join(f"- {note}" for note in lines) or "_none_")
                            for code, lines in notes.items())
    write_pr(args, f"chore(catalog): pin Anvil {version}", f"""`catalog/update.py --anvil-pin {version}` pins Anvil {version} in `catalog/anvil.json`, the release Anvil's updater installs ([ADR 0026]({MAIN_BLOB}docs/adr/0026-versioned-install-and-updates.md) point 11).

**Only the maintainer merges this pull request** (`.github/CODEOWNERS`): it changes the Anvil every player who updates gets. Once `catalog/keys.json` lists a key, the maintainer signs it (`update.py --sign`) as its last commit; the signed envelope is the go-ahead for automatic updates.

{table(rows)}

## What players read in "What's new"

{note_list}

## Evidence

`update.py` verified the pin before writing it: both files from the mirror and from the GitHub release, with their
size and SHA-256; `gh attestation verify` of the GitHub copies with `{ANVIL_REPO}`, `{ANVIL_WORKFLOW}`, a
GitHub-hosted runner and the tag's commit pinned, and the attested repository id; and the package's `manifest.txt`
against its version folder. The `Catalog` step repeats these checks.
""")
    return 0


# --- Signatures (ADR 0021) ------------------------------------------------------------------------------------------
#
# catalog/trusted.signed.json and catalog/plugins.signed.json carry the plain files' exact bytes and ECDSA P-256
# signatures over a message that names the file, the sequence and the payload's SHA-256. The maintainer signs with
# an offline key through a command of their own (ANVIL_CATALOG_SIGNER); this script never reads a key, a PIN or a
# passphrase, and CI only verifies, with openssl. catalog/keys.json lists the public keys that readers know.

KEYS = pathlib.Path(__file__).with_name("keys.json")
ENVELOPE_SCHEMA = 1
SIGNED_FILES = ("trusted.json", "plugins.json", "anvil.json")
SIGNER_VARIABLE = "ANVIL_CATALOG_SIGNER"
ROLES = ("primary", "recovery")
HEX16 = re.compile(r"[0-9a-f]{16}")
POINT = re.compile(r"04[0-9a-f]{128}")
# A P-256 public key's DER SubjectPublicKeyInfo up to its 65-byte point (id-ecPublicKey, prime256v1).
P256_SPKI_PREFIX = bytes.fromhex("3059301306072a8648ce3d020106082a8648ce3d030107034200")
# The curve's prime, its b and the group's order (SEC 2, secp256r1).
P256_P = 0xFFFFFFFF00000001000000000000000000000000FFFFFFFFFFFFFFFFFFFFFFFF
P256_B = 0x5AC635D8AA3A93E7B3EBBD55769886BC651D06B0CC53B0F63BCE3C3E27D2604B
P256_N = 0xFFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551


def envelope_name(file: str) -> str:
    """trusted.json -> trusted.signed.json."""
    return file.removesuffix(".json") + ".signed.json"


def signed_message(file: str, sequence: int, payload: bytes) -> bytes:
    return (f"anvil-catalog-signature-v1\nfile {file}\nsequence {sequence}\n"
            f"sha256 {hashlib.sha256(payload).hexdigest()}\n").encode("ascii")


def key_id(point: bytes) -> str:
    return hashlib.sha256(point).hexdigest()[:16]


def on_curve(point: bytes) -> bool:
    """An uncompressed point on P-256: y^2 = x^3 - 3x + b (mod p), both coordinates below p."""
    if len(point) != 65 or point[0] != 4:
        return False
    x, y = int.from_bytes(point[1:33], "big"), int.from_bytes(point[33:], "big")
    return x < P256_P and y < P256_P and (y * y - (x * x * x - 3 * x + P256_B)) % P256_P == 0


def b64decode(text: object) -> bytes | None:
    """Base64 with padding and without line breaks, in its one encoding; None for anything else."""
    if not isinstance(text, str) or not text.isascii():
        return None
    try:
        data = base64.b64decode(text, validate=True)
    except ValueError:
        return None
    return data if base64.b64encode(data).decode("ascii") == text else None


def b64encode(data: bytes) -> str:
    return base64.b64encode(data).decode("ascii")


def _der_integer(der: bytes, at: int) -> tuple[int, int]:
    if at + 2 > len(der) or der[at] != 0x02:
        raise Problem("not a DER ECDSA signature: an INTEGER is missing")
    size = der[at + 1]
    body = der[at + 2:at + 2 + size]
    if size == 0 or size > 33 or len(body) != size or body[0] & 0x80 or (size > 1 and body[0] == 0
                                                                          and not body[1] & 0x80):
        raise Problem("not a DER ECDSA signature: an INTEGER is not minimal and positive")
    return int.from_bytes(body, "big"), at + 2 + size


def signature_from_der(der: bytes) -> bytes:
    """A DER ECDSA signature, SEQUENCE { r, s }, as 64 bytes: r, then s."""
    if len(der) < 8 or der[0] != 0x30 or der[1] != len(der) - 2:
        raise Problem(f"not a DER ECDSA signature ({len(der)} bytes)")
    r, at = _der_integer(der, 2)
    s, at = _der_integer(der, at)
    if at != len(der) or not (0 < r < P256_N and 0 < s < P256_N):
        raise Problem("not a P-256 ECDSA signature")
    return r.to_bytes(32, "big") + s.to_bytes(32, "big")


def signature_to_der(raw: bytes) -> bytes:
    def integer(value: int) -> bytes:
        body = value.to_bytes(32, "big").lstrip(b"\0") or b"\0"
        if body[0] & 0x80:
            body = b"\0" + body  # a positive INTEGER
        return bytes([2, len(body)]) + body
    body = integer(int.from_bytes(raw[:32], "big")) + integer(int.from_bytes(raw[32:], "big"))
    return bytes([0x30, len(body)]) + body


def openssl_path() -> str:
    """openssl from PATH, or the one Git for Windows carries; the checks verify with it (ADR 0021 point 8)."""
    found = shutil.which("openssl")
    if found:
        return found
    candidates = []
    git = shutil.which("git")
    if git:
        root = pathlib.Path(git).resolve().parents[1]
        candidates += [root / "usr" / "bin" / "openssl.exe", root / "mingw64" / "bin" / "openssl.exe"]
    candidates.append(pathlib.Path(r"C:\Program Files\Git\usr\bin\openssl.exe"))
    for candidate in candidates:
        if candidate.is_file():
            return str(candidate)
    raise Problem("openssl is not on PATH, and Git for Windows' copy is not found: the signatures cannot be checked")


def verify_signature(point: bytes, message: bytes, raw: bytes) -> bool:
    """ECDSA P-256 with SHA-256, checked by openssl: `raw` is r then s."""
    if len(raw) != 64 or not on_curve(point):
        return False
    r, s = int.from_bytes(raw[:32], "big"), int.from_bytes(raw[32:], "big")
    if not (0 < r < P256_N and 0 < s < P256_N):
        return False
    with tempfile.TemporaryDirectory() as temporary:
        folder = pathlib.Path(temporary)
        pem = "\n".join(textwrap.wrap(b64encode(P256_SPKI_PREFIX + point), 64))
        (folder / "key.pem").write_text(f"-----BEGIN PUBLIC KEY-----\n{pem}\n-----END PUBLIC KEY-----\n",
                                        encoding="ascii")
        (folder / "signature.der").write_bytes(signature_to_der(raw))
        (folder / "message").write_bytes(message)
        result = subprocess.run([openssl_path(), "dgst", "-sha256", "-verify", str(folder / "key.pem"),
                                 "-signature", str(folder / "signature.der"), str(folder / "message")],
                                capture_output=True)
    return result.returncode == 0


def point_of_pem(text: str) -> bytes:
    """The 65-byte point of a P-256 public key in PEM (`openssl pkey -pubout`, `ykman piv keys generate`)."""
    match = re.search(r"-----BEGIN PUBLIC KEY-----(.*?)-----END PUBLIC KEY-----", text, re.S)
    if not match:
        raise Problem("not a PEM public key (-----BEGIN PUBLIC KEY-----)")
    try:
        der = base64.b64decode("".join(match.group(1).split()), validate=True)
    except ValueError:
        raise Problem("the PEM public key is not base64") from None
    if not der.startswith(P256_SPKI_PREFIX) or len(der) != len(P256_SPKI_PREFIX) + 65:
        raise Problem("not an uncompressed P-256 (prime256v1) public key")
    point = der[len(P256_SPKI_PREFIX):]
    if not on_curve(point):
        raise Problem("the public key's point is not on the P-256 curve")
    return point


def signing_keys_problems(document: object) -> list[str]:
    """catalog/keys.json: {"keys": [{"id", "p256", "role", "added"}]}, each id its point's, ids unique."""
    problems = keys_problems(document, "keys.json", ("keys",))
    if problems:
        return problems
    if not isinstance(document["keys"], list):
        return ["keys.json: keys is not an array"]
    seen = set()
    for n, key in enumerate(document["keys"], 1):
        where = f"keys.json: key {n}"
        found = keys_problems(key, where, ("id", "p256", "role", "added"))
        if found:
            problems += found
            continue
        if not fullmatch(POINT, key["p256"]) or not on_curve(bytes.fromhex(key["p256"])):
            problems.append(f"{where}: p256 is not 130 lower-case hex digits of a point on the P-256 curve")
        elif key["id"] != key_id(bytes.fromhex(key["p256"])):
            problems.append(f"{where}: id is not the first 16 hex digits of the point's SHA-256 "
                            f"({key_id(bytes.fromhex(key['p256']))})")
        if key["role"] not in ROLES:
            problems.append(f"{where}: role is not one of {', '.join(ROLES)}")
        if not valid_date(key["added"]):
            problems.append(f"{where}: added is not a date (YYYY-MM-DD)")
        if key["id"] in seen:
            problems.append(f"{where}: the id {key['id']} is listed twice")
        seen.add(key["id"])
    return problems


def known_keys(document: dict) -> dict[str, bytes]:
    return {key["id"]: bytes.fromhex(key["p256"]) for key in document["keys"]}


def envelope_problems(envelope: object, file: str, payload: bytes,
                      keys: dict[str, bytes]) -> tuple[list[str], int | None, list[str]]:
    """An envelope as CI requires it: schema 1, its file, a positive sequence, the file's exact bytes, and
    every signature by a key in keys.json and verifying. (problems, sequence, the ids that signed)."""
    where = envelope_name(file)
    problems = keys_problems(envelope, where, ("schema", "file", "sequence", "payload", "signatures"))
    if problems:
        return problems, None, []
    sequence = envelope["sequence"]
    if type(envelope["schema"]) is not int or envelope["schema"] != ENVELOPE_SCHEMA:
        problems.append(f"{where}: schema is not {ENVELOPE_SCHEMA}")
    if envelope["file"] != file:
        problems.append(f"{where}: file is {envelope['file']!r}, not {file!r}")
    if type(sequence) is not int or sequence < 1:
        problems.append(f"{where}: sequence is not a positive whole number")
        sequence = None
    signed = b64decode(envelope["payload"])
    if signed is None:
        problems.append(f"{where}: payload is not base64")
    elif signed != payload:
        problems.append(f"{where}: the payload is not {file}'s bytes; sign again with --sign")
    signers: list[str] = []
    if not isinstance(envelope["signatures"], list) or not envelope["signatures"]:
        problems.append(f"{where}: signatures is not a list of one or more")
        return problems, sequence, signers
    for n, item in enumerate(envelope["signatures"], 1):
        at = f"{where}: signature {n}"
        found = keys_problems(item, at, ("key", "signature"))
        if found:
            problems += found
            continue
        raw = b64decode(item["signature"])
        if item["key"] not in keys:
            problems.append(f"{at}: the key {item['key']!r} is not in keys.json")
        elif item["key"] in signers:
            problems.append(f"{at}: the key {item['key']} signs twice")
        elif raw is None or len(raw) != 64:
            problems.append(f"{at}: the signature is not base64 of 64 bytes (r, then s)")
        elif sequence is not None and signed is not None and not verify_signature(
                keys[item["key"]], signed_message(file, sequence, signed), raw):
            problems.append(f"{at}: the signature by {item['key']} does not verify")
        else:
            signers.append(item["key"])
    return problems, sequence, signers


def read_optional(folder: pathlib.Path | None, name: str) -> bytes | None:
    if folder is None:
        return None
    path = folder / name
    return path.read_bytes() if path.exists() else None


def check_signatures(files: dict[str, pathlib.Path], keys_path: pathlib.Path, base: pathlib.Path | None) -> bool:
    """The envelopes and keys.json (ADR 0021 point 8). `files` maps the signed files (SIGNED_FILES) to their paths;
    each envelope sits next to its file. `base` is a folder with the base commit's copies of these files (those
    it has); without it the rules that compare with the base are not checked."""
    problems: list[str] = []
    if not keys_path.exists():
        print("keys.json: FAIL\n  it is missing; it lists the catalog's signing keys (ADR 0021)")
        return False
    document = load_json(keys_path, "keys.json")
    problems += signing_keys_problems(document)
    if problems:
        print("signatures: FAIL")
        for problem in problems:
            print(f"  {problem}")
        return False
    keys = known_keys(document)
    envelopes = {file: path.with_name(envelope_name(file)) for file, path in files.items()}
    base_sequence = 0
    base_signers: set[str] = set()
    base_changed = False
    for file in files:
        base_envelope = read_optional(base, envelope_name(file))
        if base_envelope is not None:
            try:
                parsed = json.loads(base_envelope)
                base_sequence = max(base_sequence, int(parsed.get("sequence", 0)))
                base_signers |= {item.get("key") for item in parsed.get("signatures", []) if isinstance(item, dict)}
            except (ValueError, TypeError, AttributeError):
                problems.append(f"{envelope_name(file)}: the base's envelope does not parse")
        if base is not None and files[file].exists() and read_optional(base, file) != files[file].read_bytes():
            base_changed = True
    for removed in sorted(base_signers - set(keys) - {None}):
        problems.append(f"keys.json: the key {removed} signs the base's envelopes and cannot be removed here")
    if not keys:
        present = [envelope_name(file) for file, path in envelopes.items() if path.exists()]
        if present:
            problems.append(f"{', '.join(present)}: an envelope, but keys.json holds no key")
        print(f"signatures: {'FAIL' if problems else 'ok'}")
        if not problems:
            print("  keys.json holds no key yet: the catalog files are not signed (ADR 0021, Order)")
        for problem in problems:
            print(f"  {problem}")
        return not problems
    sequences = {}
    for file, path in files.items():
        if not path.exists():
            if envelopes[file].exists():
                problems.append(f"{envelope_name(file)}: there is no {file} to sign")
            continue
        if not envelopes[file].exists():
            problems.append(f"{envelope_name(file)}: missing; every change to {file} is signed (update.py --sign)")
            continue
        envelope = load_json(envelopes[file], envelope_name(file))
        found, sequence, signers = envelope_problems(envelope, file, path.read_bytes(), keys)
        problems += found
        if sequence is not None:
            sequences[file] = sequence
        if not found:
            print(f"{envelope_name(file)}: sequence {sequence}, signed by {', '.join(signers)}")
    if len(set(sequences.values())) > 1:
        problems.append("the envelopes carry different sequences; --sign writes them all with one")
    for file, sequence in sequences.items():
        if base_changed and sequence <= base_sequence:
            problems.append(f"{envelope_name(file)}: the catalog files changed, so the sequence must be above the "
                            f"base's {base_sequence}; sign again with --sign")
        elif sequence < base_sequence:
            problems.append(f"{envelope_name(file)}: sequence {sequence} is below the base's {base_sequence}")
    print(f"signatures: {'ok' if not problems else 'FAIL'}")
    for problem in problems:
        print(f"  {problem}")
    return not problems


def signed_paths(args: argparse.Namespace) -> dict[str, pathlib.Path]:
    """The signed files by name (SIGNED_FILES), at the paths the arguments give."""
    return {"trusted.json": args.trusted, "plugins.json": args.catalog, "anvil.json": args.anvil}


def release_ready(files: dict[str, pathlib.Path], keys_path: pathlib.Path) -> bool:
    """`--release` (ADR 0021, "Order"): a release's readers require the envelopes, so its keys.json lists a
    primary and a recovery key and the envelopes it builds in verify, with what --check requires of them."""
    problems: list[str] = []
    if keys_path.exists():
        document = load_json(keys_path, "keys.json")
        if not signing_keys_problems(document):
            roles = {key["role"] for key in document["keys"]}
            problems += [f"keys.json: no {role} key; the maintainer adds it (ADR 0021, \"The maintainer's steps\")"
                         for role in ROLES if role not in roles]
    ok = check_signatures(files, keys_path, None)
    print(f"release: {'ok' if ok and not problems else 'FAIL'}")
    for problem in problems:
        print(f"  {problem}")
    if not ok:
        print("  the signatures above do not pass, so no release is built from this commit")
    return ok and not problems


def origin_main_sequence() -> int:
    """The highest sequence of the envelopes on origin/main, after fetching it; 0 when it has none."""
    root = pathlib.Path(__file__).resolve().parent
    subprocess.run(["git", "fetch", "--quiet", "origin", "main"], cwd=root, check=True)
    highest = 0
    for file in SIGNED_FILES:
        shown = subprocess.run(["git", "show", f"origin/main:catalog/{envelope_name(file)}"], cwd=root,
                               capture_output=True)
        if shown.returncode == 0:
            highest = max(highest, int(json.loads(shown.stdout)["sequence"]))
    return highest


def run_signer(command: str, message: bytes) -> bytes:
    """The maintainer's signer: the message on standard input, a DER ECDSA signature on standard output."""
    result = subprocess.run(command, shell=True, input=message, capture_output=True)
    if result.returncode != 0:
        error = result.stderr.decode("utf-8", "replace").strip().splitlines()
        raise Problem(f"the signer ({SIGNER_VARIABLE}) failed with {result.returncode}"
                      f"{': ' + error[-1] if error else ''}")
    return result.stdout


def sign(args: argparse.Namespace) -> int:
    """--sign: every envelope from the files as they are, with the next sequence (ADR 0021 point 7)."""
    command = os.environ.get(SIGNER_VARIABLE, "").strip()
    if not command:
        raise SystemExit(f"--sign: set {SIGNER_VARIABLE} to the command that signs standard input and writes a DER "
                         "ECDSA signature, for example `openssl dgst -sha256 -sign <key file>` for the recovery key")
    document = load_json(args.keys, "keys.json")
    if signing_keys_problems(document):
        raise SystemExit("keys.json does not validate; run --check")
    keys = known_keys(document)
    if not keys:
        raise SystemExit("keys.json holds no key yet: add the public keys with --add-key first")
    if args.key and args.key not in keys:
        raise SystemExit(f"--key: {args.key} is not in keys.json")
    sequence = origin_main_sequence() + 1
    files = signed_paths(args)
    written: dict[pathlib.Path, dict] = {}
    signer_id = None
    for file, path in files.items():
        if not path.exists():
            continue
        payload = path.read_bytes()
        message = signed_message(file, sequence, payload)
        raw = signature_from_der(run_signer(command, message))
        candidates = [args.key] if args.key else list(keys)
        verified = [key for key in candidates if verify_signature(keys[key], message, raw)]
        if not verified:
            raise Problem(f"the signature over {file} verifies with no key in keys.json"
                          f"{' (--key ' + args.key + ')' if args.key else ''}")
        signer_id = verified[0]
        # Another key's signature over this very message stays: rotation signs with two keys, one run each.
        kept = []
        envelope_path = path.with_name(envelope_name(file))
        if envelope_path.exists():
            old = load_json(envelope_path, envelope_name(file))
            for item in old.get("signatures", []) if isinstance(old, dict) else []:
                old_raw = b64decode(item.get("signature")) if isinstance(item, dict) else None
                if (isinstance(item, dict) and item.get("key") in keys and item.get("key") != signer_id
                        and old_raw is not None and verify_signature(keys[item["key"]], message, old_raw)):
                    kept.append(item)
        written[envelope_path] = {
            "schema": ENVELOPE_SCHEMA, "file": file, "sequence": sequence, "payload": b64encode(payload),
            "signatures": kept + [{"key": signer_id, "signature": b64encode(raw)}],
        }
    for envelope_path, envelope in written.items():
        write_json(envelope_path, envelope)
        print(f"{envelope_path.name}: sequence {sequence}, signed by "
              f"{', '.join(item['key'] for item in envelope['signatures'])}")
    print("Commit the envelopes as the last commit of the pull request; CI checks them.")
    return 0


def add_key(args: argparse.Namespace) -> int:
    """--add-key: a public key (PEM) into keys.json, for a pull request the maintainer merges."""
    point = point_of_pem(args.add_key.read_text(encoding="ascii", errors="replace"))
    document = load_json(args.keys, "keys.json") if args.keys.exists() else {"keys": []}
    if signing_keys_problems(document):
        raise SystemExit("keys.json does not validate; run --check")
    identifier = key_id(point)
    if identifier in known_keys(document):
        raise Problem(f"the key {identifier} is in keys.json already")
    document["keys"].append({"id": identifier, "p256": point.hex(), "role": args.role, "added": today()})
    write_json(args.keys, document)
    print(f"keys.json: added the {args.role} key {identifier}")
    write_pr(args, f"chore(catalog): add the {args.role} catalog signing key {identifier}",
             f"Adds the {args.role} public key `{identifier}` to `catalog/keys.json` (ADR 0021 point 3). Readers "
             "of the release that carries it accept catalog envelopes signed with it.\n\n"
             f"The id is the first 16 hex digits of the SHA-256 of the key's 65-byte point; `update.py --check` "
             "verifies it and that the point is on the P-256 curve.\n\n" + MERGE_RULE + "\n")
    return 0


# --- Running the checks ---------------------------------------------------------------------------------------------


def unique_keys(pairs: list[tuple[str, object]]) -> dict:
    """A JSON object whose keys are each there once: a reader that kept the first of two would see another
    entry than the one CI verified."""
    keys = [key for key, _ in pairs]
    twice = sorted({key for key in keys if keys.count(key) > 1})
    if twice:
        raise ValueError(f"the key {twice[0]!r} is there twice in one object")
    return dict(pairs)


def load_json(path: pathlib.Path, what: str) -> object:
    try:
        return json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=unique_keys)
    except (OSError, UnicodeDecodeError, ValueError) as error:
        raise SystemExit(f"{what}: cannot read {path}: {error}") from None


def check_trusted(trusted_path: pathlib.Path, catalog: dict,
                  base_path: pathlib.Path | None) -> tuple[bool, dict | None]:
    """Check the trusted list; (ok, the list when it validates). Without `base_path` (--all) every version is
    downloaded and verified, and each plugin's repository is looked up by its id."""
    created = False
    base = None
    if base_path is not None:
        if base_path.stat().st_size == 0:
            created = True  # the base commit has no trusted.json
        else:
            base = load_json(base_path, "--base")
            if schema_problems(base):
                raise SystemExit("--base: the base's trusted.json does not validate")
    if not trusted_path.exists():
        if base is not None:
            print("trusted.json: FAIL\n  it is removed; withdrawals and blocks are final")
            return False, None
        print("trusted.json: not created yet")
        return True, None
    trusted = load_json(trusted_path, "trusted.json")
    problems = schema_problems(trusted)
    if problems:
        print("trusted.json: FAIL")
        for problem in problems:
            print(f"  {problem}")
        return False, None
    everything = base_path is None
    problems = whole_file_problems(trusted, catalog)
    compared, to_verify, renamed = base_problems(trusted, base, catalog, created)
    problems += compared
    for plugin in trusted["plugins"] if everything else renamed:
        # A rename or transfer keeps repository_id; the new URL must be where that id lives now.
        try:
            current = repository_url(plugin["repository_id"])
            if current != plugin["repository"]:
                problems.append(f"{name(plugin)}: the repository is {plugin['repository']} in the list, but the "
                                f"repository with id {plugin['repository_id']} is {current}")
        except Problem as problem:
            problems.append(f"{name(plugin)}: {problem}")
    print(f"trusted.json: {'ok' if not problems else 'FAIL'}")
    for problem in problems:
        print(f"  {problem}")
    if everything:
        print("  --all: every listed version that is not withdrawn is verified; finality and the basis rules need "
              "--base")
    ok = not problems
    total = sum(len(p["versions"]) for p in trusted["plugins"])
    if everything:
        withdrawn = [item for item in to_verify if withdrawn_now(item.version)]
        to_verify = [item for item in to_verify if not withdrawn_now(item.version)]
        for item in withdrawn:
            # Nobody installs a withdrawn version through the list; after a new repository its old attestation
            # no longer matches, and a removed release is no reason to fail.
            print(f"{name(item.plugin)} {item.version['version']} (withdrawn): not verified")
    for item in to_verify:
        if everything:
            # plugin.toml's repository is not compared: older versions keep their URL after a rename (#640).
            found = verify_version(item.plugin, item.version, False, immutable=True)
            label = "listed"
        else:
            found = verify_version(item.plugin, item.version, item.added)
            label = "added" if item.added else "re-verified"
        print(f"{name(item.plugin)} {item.version['version']} ({label}): {'ok' if not found else 'FAIL'}")
        for problem in found:
            print(f"  {problem}")
        ok &= not found
    if len(to_verify) < total and not everything:
        print(f"trusted.json: {total - len(to_verify)} versions not downloaded (unchanged, or only withdrawn)")
    return ok, trusted


def check(args: argparse.Namespace, catalog: dict) -> int:
    """`--check`: the trusted list, then every pin of the catalog, then the Anvil pin, then the signatures."""
    ok, trusted = check_trusted(args.trusted, catalog, args.base)
    refused = refused_hashes(trusted)
    for entry in catalog["plugins"]:
        problems = translation_problems(entry) + verify(entry, refused)
        print(f"{entry['id']} {entry['version']}: {'ok' if not problems else 'FAIL'}")
        for problem in problems:
            print(f"  {problem}")
        ok &= not problems
    ok &= check_anvil_pin(args.anvil, anvil_pin_changed(args.anvil, args.base_signed))
    try:
        ok &= check_signatures(signed_paths(args), args.keys, args.base_signed)
    except Problem as problem:
        print(f"signatures: FAIL\n  {problem}")
        ok = False
    return 0 if ok else 1


class Tee(io.TextIOBase):
    """Prints and keeps what was printed, for --report."""

    def __init__(self, stream: io.TextIOBase):
        self.stream = stream
        self.kept = io.StringIO()

    def write(self, text: str) -> int:
        self.kept.write(text)
        return self.stream.write(text)

    def flush(self) -> None:
        self.stream.flush()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("id", nargs="?", help="list and pin a plugin's latest published release (or --tag's)")
    parser.add_argument("--tag", help="with <id>: the release (default: the latest)")
    parser.add_argument("--check", action="store_true", help="verify the trusted list and every pin")
    parser.add_argument("--base", type=pathlib.Path,
                        help="with --check: trusted.json of the base commit, or an empty file when it has none")
    parser.add_argument("--all", action="store_true",
                        help="with --check: download and verify every listed version (the default without --base)")
    parser.add_argument("--report", type=pathlib.Path, help="with --check: also write the output as Markdown")
    parser.add_argument("--withdraw", nargs=2, metavar=("ID", "VERSION"), help="withdraw a listed version")
    parser.add_argument("--kind", choices=KINDS, help="with --withdraw: why")
    parser.add_argument("--harmful", action="store_true",
                        help="with --withdraw --kind security: malice with evidence; Anvil holds it (ADR 0016 A1)")
    parser.add_argument("--clear", metavar="HASH", help="take back a withdrawal or a block (ADR 0016 A5)")
    parser.add_argument("--block", metavar="FOLDER", help="block the folder hash of a harmful plugin folder")
    parser.add_argument("--workshop", help="with --block: the Workshop item it came from")
    parser.add_argument("--reason", help="with --withdraw, --block or --clear: one line of English for players")
    parser.add_argument("--base-signed", type=pathlib.Path,
                        help="with --check: a folder with the base commit's keys.json, trusted.json, plugins.json, "
                             "anvil.json and envelopes (those it has)")
    parser.add_argument("--sign", action="store_true",
                        help=f"sign the catalog files with the command in {SIGNER_VARIABLE} (ADR 0021)")
    parser.add_argument("--key", help="with --sign: the id of the key the signer signs with")
    parser.add_argument("--add-key", type=pathlib.Path, metavar="PEM", help="add a public signing key to keys.json")
    parser.add_argument("--role", choices=ROLES, help="with --add-key: the key's role")
    parser.add_argument("--anvil-pin", metavar="VERSION",
                        help="pin a published Anvil release in catalog/anvil.json (ADR 0026)")
    parser.add_argument("--notes", type=pathlib.Path,
                        help="with --anvil-pin: a JSON object of the players' notes by language (default: "
                             "the release's whats-new.json entry, else its CHANGELOG.md section)")
    parser.add_argument("--anvil-withdraw", metavar="VERSION",
                        help="list an Anvil release in catalog/anvil.json's withdrawn (ADR 0026 point 17)")
    parser.add_argument("--release", action="store_true",
                        help="whether a release may be built: both keys listed, every envelope verifies")
    parser.add_argument("--pr-body", type=pathlib.Path, help="where to write the pull request's body")
    parser.add_argument("--catalog", type=pathlib.Path, default=CATALOG, help=argparse.SUPPRESS)
    parser.add_argument("--trusted", type=pathlib.Path, default=TRUSTED, help=argparse.SUPPRESS)
    parser.add_argument("--keys", type=pathlib.Path, default=KEYS, help=argparse.SUPPRESS)
    parser.add_argument("--anvil", type=pathlib.Path, default=ANVIL_PIN, help=argparse.SUPPRESS)
    args = parser.parse_args()
    if sum(map(bool, (args.id, args.check, args.withdraw, args.block, args.clear, args.sign, args.add_key,
                      args.anvil_pin, args.anvil_withdraw, args.release))) != 1:
        parser.error("give one of: a plugin id, --check, --withdraw, --block, --clear, --sign, --add-key, "
                     "--anvil-pin, --anvil-withdraw, --release")
    if args.notes and not args.anvil_pin:
        parser.error("--notes goes with --anvil-pin")
    if (args.base or args.all or args.report or args.base_signed) and not args.check:
        parser.error("--base, --base-signed, --all and --report go with --check")
    if args.base_signed and args.all:
        parser.error("--all compares with no base; leave out --base-signed")
    if args.key and not args.sign:
        parser.error("--key goes with --sign")
    if bool(args.role) != bool(args.add_key):
        parser.error("--add-key needs --role, and --role goes with --add-key")
    if args.base and args.all:
        parser.error("--all verifies every version; leave out --base")
    if args.tag and not args.id:
        parser.error("--tag goes with a plugin id")
    if bool(args.kind) != bool(args.withdraw):
        parser.error("--withdraw needs --kind, and --kind goes with --withdraw")
    if bool(args.reason) != bool(args.withdraw or args.block or args.clear):
        parser.error("--withdraw, --block and --clear need --reason, and --reason goes with them")
    if args.harmful and args.kind != "security":
        parser.error("--harmful goes with --withdraw --kind security")
    if args.workshop and not (args.block and WORKSHOP.fullmatch(args.workshop)):
        parser.error("--workshop goes with --block and is a Workshop item id")
    if args.reason and not valid_reason(args.reason):
        parser.error(f"--reason is one line of 1 to {MAX_REASON} characters")
    if args.pr_body and (args.check or args.sign or args.release):
        parser.error("--pr-body goes with a plugin id, --withdraw, --block, --add-key or --anvil-pin")
    if args.release:
        try:
            return 0 if release_ready(signed_paths(args), args.keys) else 1
        except Problem as problem:
            print(f"release: FAIL\n  {problem}")
            return 1
    try:
        if args.sign:
            return sign(args)
        if args.add_key:
            return add_key(args)
        if args.anvil_pin:
            return anvil_pin(args)
        if args.anvil_withdraw:
            return anvil_withdraw(args)
    except Problem as problem:
        print(f"FAIL, nothing is written: {problem}")
        return 1
    catalog = load_json(args.catalog, "catalog/plugins.json")
    if catalog.get("schema") != 1:
        raise SystemExit("catalog/plugins.json: schema is not 1")
    if args.check:
        if not args.report:
            return check(args, catalog)
        tee = Tee(sys.stdout)
        with contextlib.redirect_stdout(tee):
            code = check(args, catalog)
        verdict = "every check passed" if code == 0 else "some checks failed"
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(f"# The trusted list and the catalog: {verdict}\n\n`catalog/update.py --check"
                               f"{' --all' if not args.base else ''}` on {today()} (UTC).\n\n```\n"
                               f"{tee.kept.getvalue()}```\n", encoding="utf-8", newline="\n")
        return code
    trusted = load_json(args.trusted, "trusted.json") if args.trusted.exists() else None
    if trusted is not None and schema_problems(trusted):
        raise SystemExit("trusted.json does not validate; run --check")
    try:
        if args.withdraw:
            if trusted is None:
                raise SystemExit("catalog/trusted.json does not exist yet")
            return withdraw(args, catalog, trusted)
        if args.block:
            return block(args, catalog, trusted)
        if args.clear:
            return clear(args, trusted)
        return list_release(args, catalog, trusted)
    except Problem as problem:
        print(f"FAIL, nothing is written: {problem}")
        return 1


if __name__ == "__main__":
    sys.exit(main())
