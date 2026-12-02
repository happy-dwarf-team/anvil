"""Write and check catalog/plugins.json, the Manager's plugin catalog (ADR 0002), and check
catalog/trusted.json, the trusted list (ADR 0016, design §14.2).

    python catalog/update.py <id> [--tag vX.Y.Z]   pin the latest (or that) release of a plugin
    python catalog/update.py --check [--base F]    verify every pin and the trusted list, as CI does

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
withdrawal, a withdrawn version or a blocked entry can never be removed.
Without `--base` every version is verified and the rules that compare with the
base are skipped. CONTRIBUTING.md ("The plugin catalog") lists the checks.

They need the GitHub CLI (`gh`), signed in or with GH_TOKEN set, and Python
3.11 or newer.
"""

from __future__ import annotations

import argparse
import dataclasses
import datetime
import hashlib
import io
import json
import pathlib
import re
import string
import subprocess
import sys
import tempfile
import tomllib
import urllib.error
import urllib.parse
import urllib.request
import zipfile
import zlib

CATALOG = pathlib.Path(__file__).with_name("plugins.json")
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


def repository_url(repository_id: int) -> str:
    """The repository's current URL by its numeric id; a renamed or transferred one answers its new URL."""
    result = subprocess.run(["gh", "api", f"repositories/{repository_id}", "--jq", ".html_url"],
                            capture_output=True, text=True)
    if result.returncode != 0:
        raise Problem(f"the repository with id {repository_id} cannot be read (deleted or private?): "
                      f"{(result.stderr or result.stdout).strip()}")
    return result.stdout.strip()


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
        if "plugin.toml" not in hashed:
            raise Problem(f"{root}plugin.toml is missing")
    lines = hashlib.sha256()
    for relative in sorted(hashed, key=lambda r: r.encode("utf-8")):
        content = hashed[relative]
        lines.update(f"{relative}\0{len(content)}\0{hashlib.sha256(content).hexdigest()}\n".encode("utf-8"))
    manifest = parse_toml(hashed, "plugin.toml", root)
    symbols = None
    if "symbols" in manifest:
        if not isinstance(manifest["symbols"], str):
            raise Problem(f"{root}plugin.toml: symbols is not a path")
        symbols = parse_toml(hashed, manifest["symbols"].replace("\\", "/").translate(ASCII_LOWER), root)
    return PluginZip(root, hashed, lines.hexdigest(), manifest, symbols)


def parse_toml(files: dict[str, bytes], relative: str, root: str) -> dict:
    if relative not in files:
        raise Problem(f"{root}{relative} is missing")
    try:
        return tomllib.loads(files[relative].decode("utf-8"))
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


def pin(entry: dict, tag: str | None) -> None:
    repo = entry["repo"].rstrip("/").rsplit("/", 1)[-1]
    release = json.loads(gh("release", "view", *([tag] if tag else []), "-R", f"{OWNER}/{repo}", "--json", "tagName,assets"))
    assets = [a for a in release["assets"] if a["name"] == entry["zip"]["url"].rsplit("/", 1)[-1]]
    if len(assets) != 1:
        raise SystemExit(f"{repo} {release['tagName']}: no asset named like the current pin")
    asset = assets[0]
    data = download(asset["url"], MAX_ZIP_BYTES)
    plugin = read_plugin_zip(data)
    entry["version"] = plugin.manifest["version"]
    entry["anvil"] = plugin.manifest.get("anvil", "")
    entry["affects_gameplay"] = plugin.manifest.get("affects_gameplay", False)
    entry["builds"] = builds_of(plugin.symbols)
    entry["zip"] = {"url": asset["url"], "size": len(data), "sha256": hashlib.sha256(data).hexdigest()}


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
        sub = keys_problems(withdrawn, f"{where}.withdrawn", ("date", "kind", "reason"))
        if not sub:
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
    problems = keys_problems(entry, where, ("game", "id", "hash", "date", "reason"), ("workshop",))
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
                if "withdrawn" in version:
                    problems.append(f"plugins.json pins {entry['id']} {version['version']}, which trusted.json "
                                    "withdraws; move the pin to the newest version that is not withdrawn, or "
                                    "remove it")
    return problems


def refused_hashes(trusted: dict | None) -> dict[str, str]:
    """The folder hashes the catalog never pins: withdrawn versions and blocked entries."""
    if not trusted:
        return {}
    refused = {v["hash"]: "withdrawn" for p in trusted["plugins"] for v in p["versions"] if "withdrawn" in v}
    refused.update({b["hash"]: "blocked" for b in trusted["blocked"]})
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
    for entry in (base or {}).get("blocked", []):
        if entry["hash"] not in head_blocked:
            problems.append(f"blocked {entry['game']}/{entry['id']} {entry['hash']} is removed; a block is final")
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
            elif new_workflow and not new_repository and "withdrawn" not in version:
                # A new signer workflow: the versions that stay must be attested by it too.
                to_verify.append(ToVerify(plugin, version, False))
    return problems, to_verify, renamed


# --- The trusted list: one version (checks 1-5 and 8) ---------------------------------------------------------------


def verify_version(plugin: dict, version: dict, added: bool) -> list[str]:
    """Download one listed version and verify it; empty when it holds."""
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
    if not problems and not results:
        problems.append("gh attestation verify returned no attestation")
    for result in results:
        try:
            certificate = result["verificationResult"]["signature"]["certificate"]
        except (KeyError, TypeError):
            problems.append("an attestation has no certificate in gh's JSON")
            continue
        if certificate.get("sourceRepositoryIdentifier") != str(plugin["repository_id"]):
            problems.append(f"the attestation's repository id is {certificate.get('sourceRepositoryIdentifier')}, "
                            f"the entry says {plugin['repository_id']}")
        if certificate.get("sourceRepositoryDigest") != version["commit"]:
            problems.append(f"the attestation's commit is {certificate.get('sourceRepositoryDigest')}, "
                            f"the entry says {version['commit']}")
        if certificate.get("runnerEnvironment") != "github-hosted":
            problems.append(f"the attestation's runner is {certificate.get('runnerEnvironment')!r}, not github-hosted")
        signer = f"https://github.com/{repo}/{plugin['workflow']}@"
        if not str(certificate.get("buildSignerURI", "")).lower().startswith(signer.lower()):
            problems.append(f"the attestation's signer is {certificate.get('buildSignerURI')!r}, not {signer}…")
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
    if added and version["basis"] == "reviewed":
        try:
            release_verify(repo, tag)
        except Problem as problem:
            problems.append(str(problem))
    return problems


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
    """Check the trusted list; (ok, the list when it validates)."""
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
    problems = whole_file_problems(trusted, catalog)
    compared, to_verify, renamed = base_problems(trusted, base, catalog, created)
    problems += compared
    for plugin in renamed:
        # A rename or transfer keeps repository_id; the new URL must be where that id lives now.
        try:
            current = repository_url(plugin["repository_id"])
            if current != plugin["repository"]:
                problems.append(f"{name(plugin)}: repository changed to {plugin['repository']}, but the repository "
                                f"with id {plugin['repository_id']} is {current}")
        except Problem as problem:
            problems.append(f"{name(plugin)}: {problem}")
    print(f"trusted.json: {'ok' if not problems else 'FAIL'}")
    for problem in problems:
        print(f"  {problem}")
    if base_path is None:
        print("  no --base: every version is verified; finality and the basis rules are not checked")
    ok = not problems
    total = sum(len(p["versions"]) for p in trusted["plugins"])
    for item in to_verify:
        found = verify_version(item.plugin, item.version, item.added)
        print(f"{name(item.plugin)} {item.version['version']} ({'added' if item.added else 're-verified'}): "
              f"{'ok' if not found else 'FAIL'}")
        for problem in found:
            print(f"  {problem}")
        ok &= not found
    if len(to_verify) < total:
        print(f"trusted.json: {total - len(to_verify)} unchanged versions, not downloaded")
    return ok, trusted


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("id", nargs="?", help="the plugin to pin to a new release")
    parser.add_argument("--tag", help="the release to pin (default: the latest)")
    parser.add_argument("--check", action="store_true", help="verify every pin and the trusted list")
    parser.add_argument("--base", type=pathlib.Path,
                        help="with --check: trusted.json of the base commit, or an empty file when it has none")
    parser.add_argument("--catalog", type=pathlib.Path, default=CATALOG, help=argparse.SUPPRESS)
    parser.add_argument("--trusted", type=pathlib.Path, default=TRUSTED, help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.base is not None and not args.check:
        parser.error("--base goes with --check")
    catalog = load_json(args.catalog, "catalog/plugins.json")
    if catalog.get("schema") != 1:
        raise SystemExit("catalog/plugins.json: schema is not 1")
    if args.id:
        entries = [e for e in catalog["plugins"] if e["id"] == args.id]
        if not entries:
            raise SystemExit(f"{args.id} is not in the catalog")
        pin(entries[0], args.tag)
    elif not args.check:
        parser.error("give a plugin id or --check")
    failed = False
    trusted = None
    if args.check:
        ok, trusted = check_trusted(args.trusted, catalog, args.base)
        failed |= not ok
    refused = refused_hashes(trusted)
    pinned_ok = False
    for entry in catalog["plugins"] if args.check or not args.id else entries:
        problems = translation_problems(entry) + verify(entry, refused)
        print(f"{entry['id']} {entry['version']}: {'ok' if not problems else 'FAIL'}")
        for problem in problems:
            print(f"  {problem}")
        failed |= bool(problems)
        if args.id and entry is entries[0]:
            pinned_ok = not problems
    # A new pin is written only once it has been verified.
    if args.id:
        if pinned_ok:
            args.catalog.write_text(json.dumps(catalog, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
            print(f"{args.id}: pinned {entries[0]['version']}")
        else:
            print(f"{args.id}: not pinned, {args.catalog.name} is unchanged")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
