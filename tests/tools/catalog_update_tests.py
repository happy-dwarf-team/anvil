"""Tests of catalog/update.py's checks of the trusted list and the catalog's signatures, run by CTest
(anvil_catalog_update_tests).

Usage: python -X utf8 -I tests/tools/catalog_update_tests.py <catalog/update.py>

No network: the downloads and the gh calls are replaced. The signing keys are made with openssl for each run. The valid list and catalog are the files in
tests/fixtures/catalog; every refusal is that list with one change. The plugin "demo" and its zips are
invented here.
"""
import argparse
import base64
import contextlib
import copy
import hashlib
import importlib.util
import io
import json
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True  # importing catalog/update.py leaves no __pycache__ in the checkout
TOOL = Path(sys.argv.pop(1)).resolve() if len(sys.argv) > 1 else Path(__file__).parents[2] / "catalog/update.py"
FIXTURES = Path(__file__).parents[1] / "fixtures/catalog"

spec = importlib.util.spec_from_file_location("catalog_update", TOOL)
update = importlib.util.module_from_spec(spec)
sys.modules["catalog_update"] = update
spec.loader.exec_module(update)

ANVIL_JSON = TOOL.with_name("anvil.json")  # the committed pin: {"schema": 1, "anvil": null} until a release
REPO = "https://github.com/happy-dwarf-team/demo"
REPO_ID = 4242
COMMITS = {"1.0.0": "a" * 40, "1.1.0": "b" * 40, "1.2.0": "d" * 40}


def url(version, repository=REPO):
    return f"{repository}/releases/download/v{version}/demo-windows-x64.zip"


def demo_files(version, plugin_id="demo", repository=REPO, build="eu4-1.37.5-steam-win64"):
    return {
        f"{plugin_id}/plugin.toml": f'id = "{plugin_id}"\nname = "Demo"\nversion = "{version}"\n'
                                    f'repository = "{repository}"\nsymbols = "symbols.toml"\n',
        f"{plugin_id}/symbols.toml": f'build = "{build}"\n',
        f"{plugin_id}/Data/Defaults.toml": "speed = 1\n",
    }


def make_zip(files, links=(), renames=None):
    """A stored (so byte-stable) zip; `renames` replaces placeholder names with bytes zipfile cannot write."""
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_STORED) as archive:
        for path, content in files.items():
            info = zipfile.ZipInfo(path, date_time=(2026, 12, 2, 0, 0, 0))
            if path in links:
                info.create_system = 3
                info.external_attr = 0o120777 << 16
            archive.writestr(info, content)
    data = out.getvalue()
    for placeholder, raw in (renames or {}).items():
        assert len(placeholder.encode()) == len(raw)
        data = data.replace(placeholder.encode(), raw)
    return data


def demo_zip(version, **kwargs):
    return make_zip(demo_files(version, **kwargs))


def folder_hash(files, root):
    """The §14.1 formula, written again here to cross-check the tool."""
    lines = sorted((p[len(root):].lower(), c.encode() if isinstance(c, str) else c)
                   for p, c in files.items() if p.startswith(root) and not p.endswith("/"))
    text = b"".join(f"{p}\0{len(c)}\0{hashlib.sha256(c).hexdigest()}\n".encode() for p, c in lines)
    return hashlib.sha256(text).hexdigest()


def fixture(name):
    return json.loads((FIXTURES / name).read_text(encoding="utf-8"))


class Network:
    """The replaced downloads and gh calls; `calls` records the downloads."""

    def __init__(self):
        self.zips = {url(v): demo_zip(v) for v in COMMITS}
        self.tags = {f"v{v}": c for v, c in COMMITS.items()}
        self.attested_id = str(REPO_ID)
        self.attested_commit = None  # the --source-digest asked for
        self.runner = "github-hosted"
        self.signer = None  # the --signer-workflow asked for
        self.repository_by_id = REPO
        self.attestation_error = None
        self.immutable = set(self.tags)
        self.calls = []
        self.attested = []  # (repo, workflow, commit) of each attestation check
        self.changelog = ""
        self.whats_new = None  # plugins/anvil-overlay/whats-new.json at the tag; None: the tag has none

    def download(self, address, limit):
        self.calls.append(address)
        if address not in self.zips:
            raise update.Problem(f"cannot download {address}: HTTP Error 404")
        return self.zips[address]

    def attestations(self, file, repo, workflow, commit):
        if self.attestation_error:
            raise update.Problem(self.attestation_error)
        self.attested.append((repo, workflow, commit))
        attested_id = str(update.ANVIL_REPOSITORY_ID) if repo == update.ANVIL_REPO else self.attested_id
        certificate = {"sourceRepositoryIdentifier": attested_id,
                       "sourceRepositoryDigest": self.attested_commit or commit, "runnerEnvironment": self.runner,
                       "buildSignerURI": self.signer or f"https://github.com/{repo}/{workflow}@refs/heads/main"}
        return [{"verificationResult": {"signature": {"certificate": certificate}}}]

    def changelog_at(self, repo, tag):
        return self.changelog

    def whats_new_at(self, repo, tag):
        return self.whats_new

    def tag_commit(self, repo, tag):
        if tag not in self.tags:
            raise update.Problem(f"tag {tag} of {repo}: not found")
        return self.tags[tag]

    def release_verify(self, repo, tag):
        if tag not in self.immutable:
            raise update.Problem(f"the release {tag} is not immutable")

    def provenance(self, file, repo):
        pass

    def repository_url(self, repository_id):
        return self.repository_by_id

    @contextlib.contextmanager
    def installed(self):
        with contextlib.ExitStack() as stack:
            for attribute in ("download", "attestations", "tag_commit", "release_verify", "provenance",
                              "repository_url", "changelog_at", "whats_new_at"):
                stack.enter_context(mock.patch.object(update, attribute, getattr(self, attribute)))
            yield self


class Fixtures(unittest.TestCase):
    def test_the_fixture_hashes_are_the_demo_zips(self):
        trusted = fixture("trusted.json")
        for version in trusted["plugins"][0]["versions"]:
            data = demo_zip(version["version"])
            self.assertEqual(update.read_plugin_zip(data, "demo").hash, version["hash"])
            self.assertEqual(hashlib.sha256(data).hexdigest(), version["zip"]["sha256"])
        self.assertEqual(fixture("plugins.json")["plugins"][0]["zip"]["sha256"],
                         hashlib.sha256(demo_zip("1.1.0")).hexdigest())


class FolderHash(unittest.TestCase):
    def test_hash_follows_the_formula_with_lower_case_paths(self):
        files = demo_files("1.0.0")
        plugin = update.read_plugin_zip(make_zip(files), "demo")
        self.assertEqual(plugin.hash, folder_hash(files, "demo/"))
        self.assertIn("data/defaults.toml", plugin.files)
        self.assertEqual(plugin.manifest["version"], "1.0.0")
        self.assertEqual(update.builds_of(plugin.symbols), ["eu4-1.37.5-steam-win64"])

    def test_the_sums_file_and_folder_entries_do_not_count(self):
        files = demo_files("1.0.0")
        plain = update.read_plugin_zip(make_zip(files), "demo").hash
        with_more = dict(files)
        with_more.update({"SHA256SUMS.txt": "x  demo/plugin.toml\n", "demo/": "", "demo/empty/": ""})
        self.assertEqual(update.read_plugin_zip(make_zip(with_more), "demo").hash, plain)

    def test_a_catalog_pin_finds_the_shallowest_plugin_folder(self):
        files = {"wrap/" + p: c for p, c in demo_files("1.0.0").items()}
        files["README.md"] = "outside"
        plugin = update.read_plugin_zip(make_zip(files))
        self.assertEqual(plugin.root, "wrap/demo/")
        self.assertEqual(plugin.hash, update.read_plugin_zip(demo_zip("1.0.0"), "demo").hash)

    def refused(self, files, expected, plugin_id="demo", **kwargs):
        with self.assertRaises(update.Problem) as caught:
            update.read_plugin_zip(make_zip(files, **kwargs), plugin_id)
        self.assertIn(expected, str(caught.exception))

    def test_refusals(self):
        base = demo_files("1.0.0")
        cases = {
            "another top-level file": ({"README.md": "x"}, {}, "top level holds 'README.md'"),
            "another top-level folder": ({"other/a.txt": "x"}, {}, "top level holds 'other'"),
            "a backslash": ({"demo/aXb.txt": "x"}, {"renames": {"demo/aXb.txt": b"demo/a\\b.txt"}}, "backslash"),
            "a NUL": ({"demo/aXb.txt": "x"}, {"renames": {"demo/aXb.txt": b"demo/a\0b.txt"}}, "NUL"),
            "'..'": ({"demo/../x.txt": "x"}, {}, "'..'"),
            "an empty part": ({"demo//x.txt": "x"}, {}, "empty"),
            "a colon": ({"demo/a:b.txt": "x"}, {}, "Windows"),
            "a device name": ({"demo/sub/CON.txt": "x"}, {}, "Windows"),
            "a case collision beyond ASCII": ({"demo/\u00c4.txt": "x", "demo/\u00e4.txt": "y"}, {}, "differ only in case"),
            "a trailing dot": ({"demo/a.": "x"}, {}, "Windows"),
            "a link": ({"demo/link": "target"}, {"links": ["demo/link"]}, "is a link"),
            "a case collision": ({"demo/Data/defaults.toml": "y"}, {}, "differ only in case"),
            "a file and a folder": ({"demo/data": "x"}, {}, "both a file and a folder"),
            ".git": ({"demo/.gitignore": "x"}, {}, "Workshop upload drops"),
            ".github": ({"demo/.github/x.yml": "x"}, {}, "Workshop upload drops"),
            "*.vdf": ({"demo/upload.VDF": "x"}, {}, "Workshop upload drops"),
            "workshop.toml": ({"demo/sub/workshop.toml": "x"}, {}, "Workshop upload drops"),
            "a name not marked UTF-8": ({"demo/caf_.txt": "x"}, {"renames": {"demo/caf_.txt": b"demo/caf\xe9.txt"}},
                                        "not marked as UTF-8"),
        }
        for label, (extra, kwargs, expected) in cases.items():
            with self.subTest(label):
                files = dict(base)
                files.update(extra)
                self.refused(files, expected, **kwargs)

    def test_missing_manifest_and_symbols(self):
        files = demo_files("1.0.0")
        self.refused({p: c for p, c in files.items() if not p.endswith("plugin.toml")}, "plugin.toml is missing")
        self.refused({p: c for p, c in files.items() if not p.endswith("symbols.toml")}, "symbols.toml is missing")
        self.refused(demo_files("1.0.0", plugin_id="other"), "top level holds 'other'")

    def test_builds_that_are_not_names(self):
        files = demo_files("1.0.0")
        files["demo/symbols.toml"] = "builds = 5\n"
        with self.assertRaises(update.Problem):
            update.builds_of(update.read_plugin_zip(make_zip(files), "demo").symbols)

    def test_a_corrupt_stream_is_a_refusal(self):
        out = io.BytesIO()
        with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as archive:
            for path, content in demo_files("1.0.0").items():
                archive.writestr(path, content * 50)
        data = bytearray(out.getvalue())
        start = data.index(b"demo/plugin.toml") + len("demo/plugin.toml")
        data[start:start + 20] = b"\xff" * 20
        with self.assertRaises(update.Problem):
            update.read_plugin_zip(bytes(data), "demo")

    def test_limits(self):
        with mock.patch.object(update, "MAX_PLUGIN_FILES", 3):
            self.refused(demo_files("1.0.0") | {"demo/four.txt": "x"}, "more than 3 files")
        with mock.patch.object(update, "MAX_PLUGIN_BYTES", 100):
            self.refused(demo_files("1.0.0") | {"demo/big.bin": "x" * 101}, "more than 0 MB")


class WholeFile(unittest.TestCase):
    def setUp(self):
        self.trusted = fixture("trusted.json")
        self.catalog = fixture("plugins.json")

    def problems(self, change):
        trusted = copy.deepcopy(self.trusted)
        catalog = copy.deepcopy(self.catalog)
        change(trusted, catalog)
        return update.whole_file_problems(trusted, catalog)

    def test_the_fixture_is_valid(self):
        self.assertEqual(update.whole_file_problems(self.trusted, self.catalog), [])

    def test_refusals(self):
        def plugin(t):
            return t["plugins"][0]

        def version(t, i=0):
            return t["plugins"][0]["versions"][i]

        def other_plugin(t, id_="able"):
            p = copy.deepcopy(plugin(t))
            p["id"] = id_
            for v, h in zip(p["versions"], ("1" * 64, "2" * 64)):
                v["hash"] = h
            return p

        def eleven(t, withdrawn_first):
            p = plugin(t)
            p["versions"] = []
            for n in range(11, 0, -1):
                v = copy.deepcopy(version(self.trusted))
                v.pop("withdrawn", None)
                v.update(version=f"1.{n}.0", hash=f"{n:064x}")
                p["versions"].append(v)
            if withdrawn_first:
                p["versions"][0]["withdrawn"] = {"date": "2026-12-03", "kind": "other", "reason": "Old."}

        cases = {
            "an unknown top-level key": (lambda t, c: t.update(extra=1), "unknown key 'extra'"),
            "no blocked": (lambda t, c: t.pop("blocked"), "blocked is missing"),
            "schema 2": (lambda t, c: t.update(schema=2), "schema is not 1"),
            "schema true": (lambda t, c: t.update(schema=True), "schema is not 1"),
            "an unknown plugin key": (lambda t, c: plugin(t).update(tag="v1"), "unknown key 'tag'"),
            "an unknown version key": (lambda t, c: version(t).update(size=1), "unknown key 'size'"),
            "an unknown zip key": (lambda t, c: version(t)["zip"].update(size=1), "unknown key 'size'"),
            "an unknown withdrawn key": (lambda t, c: version(t, 1)["withdrawn"].update(by="x"), "unknown key 'by'"),
            "an unknown blocked key": (lambda t, c: t["blocked"][0].update(kind="security"), "unknown key 'kind'"),
            "a game outside the set": (lambda t, c: plugin(t).update(game="ck3"), "game is not one of eu4"),
            "a plugin id": (lambda t, c: plugin(t).update(id="Demo"), "is not a plugin id"),
            "a device name as id": (lambda t, c: plugin(t).update(id="com1"), "is not a plugin id"),
            "a repository": (lambda t, c: plugin(t).update(repository=REPO + "/"), "repository is not"),
            "repository_id text": (lambda t, c: plugin(t).update(repository_id="4242"), "repository_id"),
            "repository_id true": (lambda t, c: plugin(t).update(repository_id=True), "repository_id"),
            "a workflow": (lambda t, c: plugin(t).update(workflow="release.yml"), "workflow is not"),
            "a workshop link": (lambda t, c: plugin(t).update(workshop="https://x/?id=1"), "workshop is not"),
            "no versions": (lambda t, c: plugin(t).update(versions=[]), "at least one version"),
            "a version not SemVer": (lambda t, c: version(t).update(version="1.1"), "not a SemVer version"),
            "an upper-case hash": (lambda t, c: version(t).update(hash=version(t)["hash"].upper()), "hash is not 64"),
            "a short commit": (lambda t, c: version(t).update(commit="b" * 7), "commit is not 40"),
            "a zip outside releases": (lambda t, c: version(t)["zip"].update(url=REPO + "/archive/v1.zip"),
                                       "not a GitHub release asset"),
            "a zip sha256": (lambda t, c: version(t)["zip"].update(sha256="x"), "sha256 is not 64"),
            "a listed date": (lambda t, c: version(t).update(listed="2026-02-30"), "listed is not a date"),
            "a basis": (lambda t, c: version(t).update(basis="trusted"), "basis is not one of"),
            "a withdrawal kind": (lambda t, c: version(t, 1)["withdrawn"].update(kind="bug"), "kind is not one of"),
            "a withdrawal before listing": (lambda t, c: version(t, 1)["withdrawn"].update(date="2026-01-01"),
                                            "date is before listed"),
            "a reason of two lines": (lambda t, c: version(t, 1)["withdrawn"].update(reason="a\nb"),
                                      "reason is not one line"),
            "an empty reason": (lambda t, c: t["blocked"][0].update(reason=""), "reason is not one line"),
            "a blocked hash": (lambda t, c: t["blocked"][0].update(hash="c" * 63), "hash is not 64"),
            "a blocked game": (lambda t, c: t["blocked"][0].update(game="vic3"), "game is not one of"),
            "plugins out of order": (lambda t, c: t["plugins"].append(other_plugin(t, "able")),
                                     "plugins are not sorted"),
            "a plugin twice": (lambda t, c: t["plugins"].append(other_plugin(t, "demo")), "there twice"),
            "versions out of order": (lambda t, c: plugin(t)["versions"].reverse(), "not sorted newest first"),
            "a version twice": (lambda t, c: version(t, 1).update(version="1.1.0"), "a version is there twice"),
            "the same precedence": (lambda t, c: version(t, 1).update(version="1.1.0+build"),
                                    "the same precedence"),
            "eleven listed versions": (lambda t, c: eleven(t, False), "11 versions are not withdrawn"),
            "a hash twice": (lambda t, c: version(t, 1).update(hash=version(t)["hash"]), "its hash is also"),
            "a blocked hash that is listed": (lambda t, c: t["blocked"][0].update(hash=version(t)["hash"]),
                                              "its hash"),
            "blocked out of order": (lambda t, c: t["blocked"].insert(0, dict(t["blocked"][0], id="zz")),
                                     "blocked is not sorted"),
            "a pin with another zip": (lambda t, c: c["plugins"][0]["zip"].update(sha256="e" * 64),
                                       "differs from the pin in plugins.json"),
            "a pin of a withdrawn version": (lambda t, c: c["plugins"][0].update(
                version="1.0.0", zip={"sha256": version(t, 1)["zip"]["sha256"]}), "which trusted.json withdraws"),
        }
        for label, (change, expected) in cases.items():
            with self.subTest(label):
                found = self.problems(change)
                self.assertTrue(any(expected in p for p in found), f"{expected!r} not in {found}")
        self.assertEqual(self.problems(lambda t, c: eleven(t, True)), [], "a withdrawn version does not count")


class AgainstTheBase(unittest.TestCase):
    def setUp(self):
        self.base = fixture("trusted.json")
        self.head = copy.deepcopy(self.base)
        self.catalog = fixture("plugins.json")

    def compare(self, created=False, base="fixture"):
        return update.base_problems(self.head, self.base if base == "fixture" else base, self.catalog, created)

    def versions(self):
        return self.head["plugins"][0]["versions"]

    def test_unchanged_is_not_downloaded(self):
        self.assertEqual(self.compare(), ([], [], []))

    def test_fast_path_needs_no_download(self):
        self.versions()[0]["withdrawn"] = {"date": "2026-12-03", "kind": "security", "reason": "A hole."}
        self.head["blocked"].append({"game": "eu4", "id": "zz", "hash": "f" * 64, "date": "2026-12-03",
                                     "reason": "Malicious."})
        self.assertEqual(self.compare(), ([], [], []))
        self.head = copy.deepcopy(self.base)
        del self.versions()[0]  # removing a version that is not withdrawn
        self.assertEqual(self.compare(), ([], [], []))

    def test_an_added_version_is_downloaded(self):
        added = copy.deepcopy(self.versions()[0])
        added.update(version="1.2.0", hash="9" * 64)
        self.versions().insert(0, added)
        problems, to_verify, _ = self.compare()
        self.assertEqual(problems, [])
        self.assertEqual([(v.version["version"], v.added) for v in to_verify], [("1.2.0", True)])

    def test_a_new_workflow_verifies_the_versions_that_stay(self):
        self.head["plugins"][0]["workflow"] = ".github/workflows/publish.yml"
        problems, to_verify, _ = self.compare()
        self.assertEqual(problems, [])
        self.assertEqual([(v.version["version"], v.added) for v in to_verify], [("1.1.0", False)])

    def test_a_rename_is_looked_up(self):
        self.head["plugins"][0]["repository"] = "https://github.com/happy-dwarf-team/demo-renamed"
        problems, to_verify, renamed = self.compare()
        self.assertEqual((problems, to_verify), ([], []))
        self.assertEqual([p["repository"] for p in renamed], ["https://github.com/happy-dwarf-team/demo-renamed"])

    def test_without_a_base_everything_is_verified(self):
        problems, to_verify, _ = self.compare(base=None)
        self.assertEqual(problems, [])
        self.assertEqual(len(to_verify), 2)

    def test_refusals(self):
        def withdrawn():
            return self.versions()[1]

        cases = {
            "a withdrawal removed": (lambda: withdrawn().pop("withdrawn"), "a withdrawal is final"),
            "a withdrawn version removed": (lambda: self.versions().pop(1), "stays for good"),
            "a withdrawn hash changed": (lambda: withdrawn().update(hash="8" * 64), "hash of a withdrawn version"),
            "a withdrawn plugin removed": (lambda: self.head.update(plugins=[]), "stays for good"),
            "a block removed": (lambda: self.head.update(blocked=[]), "a block is final"),
            "a basis changed": (lambda: self.versions()[0].update(basis="baseline"), "a basis never changes"),
            "a listed commit changed": (lambda: self.versions()[0].update(commit="c" * 40), "its commit changed"),
            "a listed zip changed": (lambda: self.versions()[0]["zip"].update(sha256="c" * 64), "its zip changed"),
            "a listed version blocked instead": (
                lambda: (self.head["blocked"].append(dict(self.head["blocked"][0], id="demo",
                                                          hash=self.versions()[0]["hash"])),
                         self.versions().pop(0)),
                "withdrawn, not blocked"),
            "a new repository keeps old versions": (lambda: self.head["plugins"][0].update(repository_id=99),
                                                    "repository_id changed"),
            "a later baseline": (lambda: self.versions().insert(0, dict(self.versions()[0], version="1.2.0",
                                                                         hash="9" * 64, basis="baseline")),
                                 "only in the pull request that creates trusted.json"),
        }
        for label, (change, expected) in cases.items():
            with self.subTest(label):
                self.head = copy.deepcopy(self.base)
                change()
                problems, _, _ = self.compare()
                self.assertTrue(any(expected in p for p in problems), f"{expected!r} not in {problems}")

    def created_list(self, repository=REPO, pinned="1.0.0"):
        head = copy.deepcopy(self.base)
        plugin = head["plugins"][0]
        plugin["repository"] = repository
        plugin["versions"] = [dict(plugin["versions"][1], basis="baseline")]
        plugin["versions"][0].pop("withdrawn")
        self.catalog["plugins"][0]["version"] = pinned
        self.catalog["plugins"][0]["zip"]["sha256"] = plugin["versions"][0]["zip"]["sha256"]
        return head

    def test_baseline_when_the_list_is_created(self):
        self.head = self.created_list()
        problems, to_verify, _ = self.compare(created=True, base=None)
        self.assertEqual(problems, [])
        self.assertEqual([v.added for v in to_verify], [True])
        self.head = self.created_list(repository="https://github.com/someone/demo")
        self.assertIn("only for a repository of happy-dwarf-team", self.compare(created=True, base=None)[0][0])
        self.head = self.created_list(pinned="1.1.0")
        self.assertIn("only for the version plugins.json pins", self.compare(created=True, base=None)[0][0])


class OneVersion(unittest.TestCase):
    def setUp(self):
        self.plugin = fixture("trusted.json")["plugins"][0]
        self.net = Network()

    def verify(self, version="1.1.0", added=True, change=None):
        plugin = copy.deepcopy(self.plugin)
        entry = next(v for v in plugin["versions"] if v["version"] == version)
        if change:
            change(plugin, entry)
        with self.net.installed():
            return update.verify_version(plugin, entry, added)

    def test_a_valid_version(self):
        self.assertEqual(self.verify(), [])
        self.assertEqual(self.net.calls, [url("1.1.0")])

    def test_baseline_needs_no_immutable_release(self):
        self.net.immutable.clear()
        self.assertEqual(self.verify("1.0.0"), [])
        self.assertTrue(any("not immutable" in p for p in self.verify("1.1.0")))
        self.assertEqual(self.verify("1.1.0", added=False), [], "only an added version")

    def test_refusals(self):
        def zip_of(files):
            def change(plugin, version):
                data = make_zip(files)
                self.net.zips[url("1.1.0")] = data
                version["zip"]["sha256"] = hashlib.sha256(data).hexdigest()
            return change

        cases = {
            "1, a zip of another repository": (
                lambda p, v: v["zip"].update(url=url("1.1.0", "https://github.com/someone/demo")),
                "not a release asset of"),
            "1, a missing asset": (lambda p, v: v["zip"].update(url=url("1.1.0").replace("v1.1.0", "v9")),
                                   "HTTP Error 404"),
            "1, another SHA-256": (lambda p, v: v["zip"].update(sha256="e" * 64), "the zip's SHA-256 is"),
            "2, no attestation": (lambda p, v: setattr(self.net, "attestation_error", "no attestation found"),
                                  "no attestation found"),
            "2, another repository id": (lambda p, v: setattr(self.net, "attested_id", "7"),
                                         "repository id is 7"),
            "2, another commit": (lambda p, v: setattr(self.net, "attested_commit", "e" * 40),
                                  "the attestation's commit"),
            "2, a self-hosted runner": (lambda p, v: setattr(self.net, "runner", "self-hosted"), "not github-hosted"),
            "2, another signer": (lambda p, v: setattr(
                self.net, "signer", f"{REPO}/.github/workflows/release.yml.evil.yml@refs/heads/main"),
                "the attestation's signer"),
            "3, the tag elsewhere": (lambda p, v: self.net.tags.update({"v1.1.0": "e" * 40}), "the tag v1.1.0 points"),
            "4, another folder hash": (lambda p, v: v.update(hash="7" * 64), "the folder hash of demo/"),
            "4, the zip's layout": (zip_of(demo_files("1.1.0") | {"x.txt": "x"}), "top level holds"),
            "4, plugin.toml's version": (zip_of(demo_files("1.2.0")), "plugin.toml's version"),
            "4, plugin.toml's repository": (
                zip_of(demo_files("1.1.0", repository="https://github.com/someone/demo")),
                "plugin.toml's repository"),
            "5, another game's build": (zip_of(demo_files("1.1.0", build="ck3-1.0")),
                                        "not eu4's"),
            "8, a mutable release": (lambda p, v: self.net.immutable.clear(), "not immutable"),
        }
        for label, (change, expected) in cases.items():
            with self.subTest(label):
                self.net = Network()
                problems = self.verify(change=change)
                self.assertTrue(any(expected in p for p in problems), f"{expected!r} not in {problems}")

    def test_a_renamed_repository_is_checked_only_for_added_versions(self):
        def renamed(plugin, version):
            plugin["repository"] = "https://github.com/happy-dwarf-team/demo-renamed"
            version["zip"]["url"] = url("1.1.0", plugin["repository"])
        self.net.zips[url("1.1.0", "https://github.com/happy-dwarf-team/demo-renamed")] = demo_zip("1.1.0")
        self.assertEqual(self.verify(added=False, change=renamed), [])
        self.assertTrue(any("plugin.toml's repository" in p for p in self.verify(change=renamed)))

    def test_an_older_version_keeps_its_url_after_a_rename(self):
        def renamed(plugin, version):
            plugin["repository"] = "https://github.com/happy-dwarf-team/demo-renamed"
        self.assertEqual(self.verify(added=False, change=renamed), [])
        self.assertTrue(any("not a release asset" in p for p in self.verify(change=renamed)))


class TheCheck(unittest.TestCase):
    """check_trusted as the Catalog step runs it, with --base."""

    def run_check(self, head, base):
        folder = Path(tempfile.mkdtemp())
        trusted = folder / "trusted.json"
        if head is not None:
            trusted.write_text(json.dumps(head), encoding="utf-8")
        base_file = folder / "base.json"
        base_file.write_text("" if base is None else json.dumps(base), encoding="utf-8")
        out = io.StringIO()
        net = Network()
        with net.installed(), contextlib.redirect_stdout(out):
            ok, _ = update.check_trusted(trusted, fixture("plugins.json"), base_file)
        return ok, out.getvalue(), net

    def test_no_list_yet(self):
        ok, out, _ = self.run_check(None, None)
        self.assertTrue(ok)
        self.assertIn("not created yet", out)

    def test_the_list_cannot_be_removed(self):
        ok, out, _ = self.run_check(None, fixture("trusted.json"))
        self.assertFalse(ok)
        self.assertIn("it is removed", out)

    def test_a_withdrawal_takes_the_fast_path(self):
        head = fixture("trusted.json")
        head["plugins"][0]["versions"][0]["withdrawn"] = {"date": "2026-12-03", "kind": "crash", "reason": "Crash."}
        ok, out, net = self.run_check(head, fixture("trusted.json"))
        # The catalog still pins 1.1.0, which is withdrawn now: the pull request moves the pin too.
        self.assertFalse(ok)
        self.assertIn("which trusted.json withdraws", out)
        self.assertEqual(net.calls, [])

    def test_a_rename_must_be_the_repository_of_the_id(self):
        head = fixture("trusted.json")
        head["plugins"][0]["repository"] = "https://github.com/someone/demo"
        ok, out, _ = self.run_check(head, fixture("trusted.json"))
        self.assertFalse(ok)
        self.assertIn("but the repository with id 4242 is", out)

    def test_duplicate_keys_are_refused(self):
        folder = Path(tempfile.mkdtemp())
        (folder / "trusted.json").write_text('{"schema": 1, "schema": 1, "plugins": [], "blocked": []}',
                                             encoding="utf-8")
        with self.assertRaises(SystemExit) as caught:
            update.load_json(folder / "trusted.json", "trusted.json")
        self.assertIn("'schema' is there twice", str(caught.exception))

    def test_an_added_version_is_downloaded_and_verified(self):
        head = fixture("trusted.json")
        added = dict(head["plugins"][0]["versions"][0], version="1.2.0", commit=COMMITS["1.2.0"],
                     hash=update.read_plugin_zip(demo_zip("1.2.0"), "demo").hash,
                     zip={"url": url("1.2.0"), "sha256": hashlib.sha256(demo_zip("1.2.0")).hexdigest()})
        head["plugins"][0]["versions"].insert(0, added)
        ok, out, net = self.run_check(head, fixture("trusted.json"))
        self.assertTrue(ok, out)
        self.assertIn("eu4/demo 1.2.0 (added): ok", out)
        self.assertIn("2 versions not downloaded (unchanged, or only withdrawn)", out)
        self.assertEqual(net.calls, [url("1.2.0")])


class HarmfulAndCleared(unittest.TestCase):
    """ADR 0016 A1 and A5: `harmful` on a security withdrawal, `cleared` on a withdrawal or a block."""

    def setUp(self):
        self.trusted = fixture("trusted.json")
        self.catalog = fixture("plugins.json")

    def withdrawn(self, t):
        return t["plugins"][0]["versions"][1]["withdrawn"]

    def problems(self, change):
        trusted = copy.deepcopy(self.trusted)
        change(trusted)
        return update.whole_file_problems(trusted, self.catalog)

    def test_the_schema(self):
        security = {"date": "2026-12-01", "kind": "security", "reason": "Sends files.", "harmful": True}
        cleared = {"date": "2026-12-04", "reason": "The report was wrong."}
        self.assertEqual(self.problems(lambda t: self.withdrawn(t).update(security)), [])
        self.assertEqual(self.problems(lambda t: self.withdrawn(t).update(cleared=cleared)), [])
        self.assertEqual(self.problems(lambda t: t["blocked"][0].update(cleared=cleared)), [])
        cases = {
            "harmful on a crash": (lambda t: self.withdrawn(t).update(harmful=True), "harmful goes only with kind"),
            "harmful false": (lambda t: self.withdrawn(t).update(security, harmful=False), "harmful is true or absent"),
            "harmful text": (lambda t: self.withdrawn(t).update(security, harmful="yes"), "harmful is true or absent"),
            "cleared before the withdrawal": (
                lambda t: self.withdrawn(t).update(cleared=dict(cleared, date="2026-11-30")), "before the mark's"),
            "cleared before the block": (
                lambda t: t["blocked"][0].update(cleared=dict(cleared, date="2026-11-30")), "before the mark's"),
            "a cleared date": (lambda t: t["blocked"][0].update(cleared=dict(cleared, date="4 Dec")), "not a date"),
            "a cleared reason": (lambda t: t["blocked"][0].update(cleared=dict(cleared, reason="")), "reason is not"),
            "an unknown cleared key": (lambda t: t["blocked"][0].update(cleared=dict(cleared, by="x")),
                                       "unknown key 'by'"),
            "cleared without a reason": (lambda t: t["blocked"][0].update(cleared={"date": "2026-12-04"}),
                                         "reason is missing"),
        }
        for label, (change, expected) in cases.items():
            with self.subTest(label):
                found = self.problems(change)
                self.assertTrue(any(expected in p for p in found), f"{expected!r} not in {found}")

    def test_a_cleared_mark_is_not_in_force(self):
        trusted = copy.deepcopy(self.trusted)
        self.assertEqual(set(update.refused_hashes(trusted).values()), {"withdrawn", "blocked"})
        self.withdrawn(trusted)["cleared"] = {"date": "2026-12-04", "reason": "Wrong report."}
        trusted["blocked"][0]["cleared"] = {"date": "2026-12-04", "reason": "Wrong sample."}
        self.assertEqual(update.refused_hashes(trusted), {})
        # The catalog may pin a version whose withdrawal is cleared.
        version = trusted["plugins"][0]["versions"][1]
        catalog = copy.deepcopy(self.catalog)
        catalog["plugins"][0].update(version=version["version"], zip={"sha256": version["zip"]["sha256"]})
        self.assertEqual(update.whole_file_problems(trusted, catalog), [])

    def test_against_the_base(self):
        base = copy.deepcopy(self.trusted)
        self.withdrawn(base).update(kind="security", harmful=True)
        base["blocked"][0]["cleared"] = {"date": "2026-12-04", "reason": "Wrong sample."}

        def compare(change):
            head = copy.deepcopy(base)
            change(head)
            return update.base_problems(head, base, self.catalog, False)

        # Adding `cleared` to a withdrawal takes the fast path; so does `harmful` on a security withdrawal.
        self.assertEqual(compare(lambda h: self.withdrawn(h).update(cleared={"date": "2026-12-05", "reason": "No."})),
                         ([], [], []))
        plain = copy.deepcopy(self.trusted)
        self.withdrawn(plain).update(kind="security")
        head = copy.deepcopy(plain)
        self.withdrawn(head)["harmful"] = True
        self.assertEqual(update.base_problems(head, plain, self.catalog, False), ([], [], []))
        cases = {
            "harmful removed": (lambda h: self.withdrawn(h).pop("harmful"), "harmful is removed"),
            "a cleared block changed": (lambda h: t_block(h).update(reason="Another."), "a cleared block never changes"),
            "a cleared block's cleared removed": (lambda h: t_block(h).pop("cleared"), "a cleared block never changes"),
            "a cleared block removed": (lambda h: h.update(blocked=[]), "a block is final"),
        }

        def t_block(h):
            return h["blocked"][0]

        for label, (change, expected) in cases.items():
            with self.subTest(label):
                problems = compare(change)[0]
                self.assertTrue(any(expected in p for p in problems), f"{expected!r} not in {problems}")
        cleared = copy.deepcopy(base)
        self.withdrawn(cleared)["cleared"] = {"date": "2026-12-05", "reason": "No."}
        for label, change in {"its reason": lambda h: self.withdrawn(h).update(reason="Other."),
                              "its cleared": lambda h: self.withdrawn(h)["cleared"].update(reason="Other."),
                              "cleared removed": lambda h: self.withdrawn(h).pop("cleared")}.items():
            with self.subTest(label):
                head = copy.deepcopy(cleared)
                change(head)
                problems = update.base_problems(head, cleared, self.catalog, False)[0]
                self.assertTrue(any("a cleared withdrawal never changes" in p for p in problems), problems)


class Pruning(unittest.TestCase):
    def test_the_newest_ten_that_are_not_withdrawn_stay(self):
        def version(minor, withdrawn=False):
            v = {"version": f"1.{minor}.0"}
            if withdrawn:
                v["withdrawn"] = {}
            return v
        plugin = {"versions": [version(m, withdrawn=m in (3, 12)) for m in range(13, 0, -1)]}
        pruned = update.add_version(plugin, version(14))
        self.assertEqual([v["version"] for v in pruned], ["1.2.0", "1.1.0"])
        self.assertEqual([v["version"] for v in plugin["versions"]],
                         [f"1.{m}.0" for m in range(14, 2, -1)])  # 1.12.0 and 1.3.0 are withdrawn and stay


class Commands(unittest.TestCase):
    """update.py <id>, --withdraw, --block and --check --all on copies of the fixtures."""

    def setUp(self):
        self.folder = Path(tempfile.mkdtemp())
        catalog = fixture("plugins.json")
        catalog["plugins"][0].update(anvil="", affects_gameplay=False, builds=["eu4-1.37.5-steam-win64"],
                                     translations={code: {} for code in update.LANGUAGES})
        self.write("plugins.json", catalog)
        self.write("trusted.json", fixture("trusted.json"))
        # The fixtures are not signed: no key, and no envelope next to them (class Signatures has its own).
        self.write("keys.json", {"keys": []})
        self.write("anvil.json", {"schema": 1, "anvil": None})
        self.net = Network()
        self.drafts = set()
        self.history = None  # what historic_entry finds

    def write(self, file, data):
        (self.folder / file).write_text(json.dumps(data, indent=2), encoding="utf-8")

    def read(self, file):
        return json.loads((self.folder / file).read_text(encoding="utf-8"))

    def release_of(self, repo, tag):
        tag = tag or "v1.2.0"
        if tag in self.drafts:
            raise SystemExit(f"{repo} {tag}: a draft; only a published release is listed")
        version = tag[1:]
        return {"tagName": tag, "url": f"{REPO}/releases/tag/{tag}", "isDraft": False,
                "assets": [{"name": "demo-windows-x64.zip", "url": url(version)}]}

    def run_tool(self, *argv):
        out = io.StringIO()
        argv = ["update.py", *argv, "--catalog", str(self.folder / "plugins.json"),
                "--trusted", str(self.folder / "trusted.json"), "--keys", str(self.folder / "keys.json"),
                "--anvil", str(self.folder / "anvil.json")]
        if "--check" not in argv:
            argv += ["--pr-body", str(self.folder / "body.md")]
        with self.net.installed(), mock.patch.object(update, "release_of", self.release_of), \
                mock.patch.object(update, "historic_entry", lambda plugin_id, catalog: self.history), \
                mock.patch.object(update, "today", lambda: "2026-12-03"), \
                mock.patch.object(sys, "argv", argv), contextlib.redirect_stdout(out):
            code = update.main()
        return code, out.getvalue()

    def body(self):
        return (self.folder / "body.md").read_text(encoding="utf-8")

    def test_a_release_is_listed_and_pinned(self):
        code, out = self.run_tool("demo")
        self.assertEqual(code, 0, out)
        self.assertIn("pull request title: chore(catalog): demo 1.2.0", out)
        listed = self.read("trusted.json")["plugins"][0]["versions"][0]
        self.assertEqual({k: listed[k] for k in ("version", "commit", "listed", "basis")},
                         {"version": "1.2.0", "commit": COMMITS["1.2.0"], "listed": "2026-12-03",
                          "basis": "reviewed"})
        self.assertEqual(listed["hash"], folder_hash(demo_files("1.2.0"), "demo/"))
        pin = self.read("plugins.json")["plugins"][0]
        self.assertEqual((pin["version"], pin["zip"]["sha256"]), ("1.2.0", listed["zip"]["sha256"]))
        body = self.body()
        for expected in ("Only the maintainer merges this pull request", "1.1.0 → 1.2.0",
                         f"{REPO}/compare/{COMMITS['1.1.0']}...{COMMITS['1.2.0']}",
                         "Files outside the plugin folder", "### What the maintainer reads"):
            self.assertIn(expected, body)
        self.assertNotIn("](../", body)

    def test_an_older_release_is_read_in_full_and_leaves_the_pin(self):
        self.net.zips[url("0.9.0")] = demo_zip("0.9.0")
        self.net.tags["v0.9.0"] = "e" * 40
        self.net.immutable.add("v0.9.0")
        code, out = self.run_tool("demo", "--tag", "v0.9.0")
        self.assertEqual(code, 0, out)
        self.assertEqual([v["version"] for v in self.read("trusted.json")["plugins"][0]["versions"]],
                         ["1.1.0", "1.0.0", "0.9.0"])
        self.assertIn("No listed version is older than this release, so there is no diff to review: a full read",
                      self.body())
        self.assertIn("1.1.0 (unchanged: this release is older", self.body())
        self.assertEqual(self.read("plugins.json")["plugins"][0]["version"], "1.1.0")

    def test_a_release_between_listed_versions_is_diffed_from_the_nearest_older(self):
        self.net.zips[url("1.0.5")] = demo_zip("1.0.5")
        self.net.tags["v1.0.5"] = "e" * 40
        self.net.immutable.add("v1.0.5")
        self.assertEqual(self.run_tool("demo", "--tag", "v1.0.5")[0], 0)
        self.assertIn(f"the nearest older listed version, 1.0.0 (`basis` baseline, withdrawn): "
                      f"[{'a' * 12}...{'e' * 12}]({REPO}/compare/{'a' * 40}...{'e' * 40})", self.body())

    def test_refused_releases_write_nothing(self):
        before = [(self.folder / f).read_bytes() for f in ("plugins.json", "trusted.json")]
        self.drafts.add("v1.2.0")
        with self.assertRaises(SystemExit) as caught:
            self.run_tool("demo")
        self.assertIn("a draft", str(caught.exception))
        with self.assertRaises(SystemExit) as caught:
            self.run_tool("demo", "--tag", "v1.1.0")
        self.assertIn("already on the trusted list", str(caught.exception))
        self.drafts.clear()
        self.net.immutable.discard("v1.2.0")
        code, out = self.run_tool("demo")
        self.assertEqual(code, 1)
        self.assertIn("is not immutable", out)
        self.assertIn("nothing is written", out)
        self.assertEqual([(self.folder / f).read_bytes() for f in ("plugins.json", "trusted.json")], before)

    def test_withdrawing_the_pinned_version_moves_the_pin(self):
        self.assertEqual(self.run_tool("demo")[0], 0)
        code, out = self.run_tool("--withdraw", "demo", "1.2.0", "--kind", "crash", "--reason", "Crashes at start.")
        self.assertEqual(code, 0, out)
        self.assertIn("pull request title: chore(catalog): withdraw demo 1.2.0", out)
        self.assertEqual(self.read("trusted.json")["plugins"][0]["versions"][0]["withdrawn"],
                         {"date": "2026-12-03", "kind": "crash", "reason": "Crashes at start."})
        self.assertEqual(self.read("plugins.json")["plugins"][0]["version"], "1.1.0")
        self.assertIn("1.2.0 → 1.1.0", self.body())

    def test_withdrawing_the_last_version_removes_the_pin_and_a_release_restores_it(self):
        entry = copy.deepcopy(self.read("plugins.json")["plugins"][0])
        code, out = self.run_tool("--withdraw", "demo", "1.1.0", "--kind", "security", "--reason", "Leaks a file.")
        self.assertEqual(code, 0, out)
        self.assertEqual(self.read("plugins.json")["plugins"], [])
        self.assertIn("removed: no listed version of demo is left", self.body())
        self.history = (entry, 0)
        code, out = self.run_tool("demo")
        self.assertEqual(code, 0, out)
        self.assertIn("the entry restored from Git history", out)
        pin = self.read("plugins.json")["plugins"][0]
        self.assertEqual((pin["version"], pin["translations"]), ("1.2.0", entry["translations"]))

    def test_a_pin_removed_by_hand_is_not_restored(self):
        catalog = self.read("plugins.json")
        self.history = (catalog["plugins"].pop(0), 0)
        self.write("plugins.json", catalog)
        code, out = self.run_tool("demo")
        self.assertEqual(code, 0, out)
        self.assertEqual(self.read("plugins.json")["plugins"], [])
        self.assertIn("none: the plugin is not in the catalog", self.body())

    def test_a_history_that_cannot_be_read_is_said(self):
        with self.assertRaises(SystemExit) as caught:
            update.historic_entry("demo", self.folder / "plugins.json")  # the folder is no Git repository
        self.assertIn("cannot read the Git history", str(caught.exception))

    def test_withdraw_refusals(self):
        for argv, expected in (
                (("demo", "1.0.0"), "already withdrawn"),
                (("demo", "0.9.0"), "--block"),
                (("other", "1.0.0"), "not on the trusted list")):
            with self.subTest(argv=argv), self.assertRaises(SystemExit) as caught:
                self.run_tool("--withdraw", *argv, "--kind", "other", "--reason", "Why.")
            self.assertIn(expected, str(caught.exception))

    def test_a_harmful_withdrawal_and_a_clear(self):
        code, out = self.run_tool("--withdraw", "demo", "1.1.0", "--kind", "security", "--harmful", "--reason",
                                  "Sends save files away.")
        self.assertEqual(code, 0, out)
        self.assertIn("withdrawn (security, harmful)", out)
        self.assertEqual(self.read("trusted.json")["plugins"][0]["versions"][0]["withdrawn"],
                         {"date": "2026-12-03", "kind": "security", "reason": "Sends save files away.", "harmful": True})
        self.assertIn("Anvil holds this version", self.body())
        self.assertIn("**Of malice**", self.body())
        hash_ = self.read("trusted.json")["plugins"][0]["versions"][0]["hash"]
        code, out = self.run_tool("--clear", hash_, "--reason", "The report was about another plugin.")
        self.assertEqual(code, 0, out)
        self.assertIn(f"pull request title: chore(catalog): clear {hash_[:8]}", out)
        self.assertEqual(self.read("trusted.json")["plugins"][0]["versions"][0]["withdrawn"]["cleared"],
                         {"date": "2026-12-03", "reason": "The report was about another plugin."})
        self.assertIn("a cleared mark is final", self.body())
        blocked = self.read("trusted.json")["blocked"][0]["hash"]
        self.assertEqual(self.run_tool("--clear", blocked, "--reason", "Wrong sample.")[0], 0)
        self.assertEqual(self.read("trusted.json")["blocked"][0]["cleared"]["reason"], "Wrong sample.")
        for target, expected in ((hash_, "already cleared"), (blocked, "already cleared"),
                                 ("9" * 64, "neither withdrawn nor blocked"), ("xyz", "is not a folder hash")):
            with self.subTest(target=target), self.assertRaises(SystemExit) as caught:
                self.run_tool("--clear", target, "--reason", "Again.")
            self.assertIn(expected, str(caught.exception))
        with self.assertRaises(SystemExit) as caught:
            self.run_tool("--withdraw", "demo", "1.1.0", "--kind", "security", "--reason", "Again.")
        self.assertIn("already withdrawn", str(caught.exception))

    def plugin_folder(self, files):
        root = Path(tempfile.mkdtemp())
        for path, content in files.items():
            (root / path).parent.mkdir(parents=True, exist_ok=True)
            (root / path).write_text(content, encoding="utf-8", newline="\n")
        return root / next(iter(files)).split("/")[0]

    def test_a_harmful_folder_is_blocked(self):
        files = demo_files("6.6.6", plugin_id="able-ducats")
        code, out = self.run_tool("--block", str(self.plugin_folder(files)), "--workshop", "987654321",
                                  "--reason", "Steals saves.")
        self.assertEqual(code, 0, out)
        blocked = self.read("trusted.json")["blocked"]
        self.assertEqual([b["id"] for b in blocked], ["able-ducats", "free-ducats"])
        self.assertEqual(blocked[0], {"game": "eu4", "id": "able-ducats",
                                      "hash": folder_hash(files, "able-ducats/"), "workshop": "987654321",
                                      "date": "2026-12-03", "reason": "Steals saves."})
        self.assertIn("pull request title: chore(catalog): block able-ducats", out)

    def test_a_folder_anvil_loads_is_blocked_whatever_its_toml(self):
        files = demo_files("6.6.6", plugin_id="able-ducats")
        files["able-ducats/plugin.toml"] = "\ufeff" + files["able-ducats/plugin.toml"]
        del files["able-ducats/symbols.toml"]
        code, out = self.run_tool("--block", str(self.plugin_folder(files)), "--reason", "Steals | saves.")
        self.assertEqual(code, 0, out)
        self.assertEqual(self.read("trusted.json")["blocked"][0]["hash"], folder_hash(files, "able-ducats/"))
        self.assertIn("| Reason | Steals \\| saves. |", self.body())

    def test_a_pinned_folder_is_not_blocked(self):
        trusted = self.read("trusted.json")
        trusted["plugins"] = []  # the catalog pins demo 1.1.0, which is not listed now
        self.write("trusted.json", trusted)
        with self.assertRaises(SystemExit) as caught:
            self.run_tool("--block", str(self.plugin_folder(demo_files("1.1.0"))), "--reason", "Bad.")
        self.assertIn("move or remove the pin first", str(caught.exception))

    def test_a_listed_folder_is_withdrawn_not_blocked(self):
        with self.assertRaises(SystemExit) as caught:
            self.run_tool("--block", str(self.plugin_folder(demo_files("1.1.0"))), "--reason", "Bad.")
        self.assertIn("withdraw it (--withdraw) instead", str(caught.exception))

    def test_the_periodic_check_writes_a_report(self):
        report = self.folder / "report.md"
        code, out = self.run_tool("--check", "--all", "--report", str(report))
        self.assertEqual(code, 0, out)
        text = report.read_text(encoding="utf-8")
        self.assertIn("eu4/demo 1.1.0 (listed): ok", out)
        self.assertIn("eu4/demo 1.0.0 (withdrawn): not verified", out)  # nobody installs it through the list
        self.assertIn("eu4/demo 1.1.0 (listed)", text)
        self.assertTrue(text.startswith("# The trusted list and the catalog: "))
        self.assertIn("every check passed", text)
        self.net.immutable.discard("v1.1.0")  # --all asks every reviewed version for an immutable release
        code, out = self.run_tool("--check", "--all")
        self.assertEqual(code, 1)
        self.assertIn("v1.1.0 is not immutable", out)

    def test_arguments(self):
        for argv in (("--withdraw", "demo", "1.1.0", "--reason", "x"), ("demo", "--kind", "crash"),
                     ("--check", "--all", "--base", "x"), ("--block", "x"), ("demo", "--report", "r.md"),
                     ("--withdraw", "demo", "1.1.0", "--kind", "crash", "--harmful", "--reason", "x"),
                     ("--clear", "9" * 64), ("--clear", "9" * 64, "--block", "x", "--reason", "x")):
            with self.subTest(argv=argv), self.assertRaises(SystemExit), \
                    contextlib.redirect_stderr(io.StringIO()):
                self.run_tool(*argv)


class Signatures(unittest.TestCase):
    """The envelopes and keys.json (ADR 0021): --add-key, --sign and check_signatures, with keys openssl makes for
    this run and openssl as the signer, as the maintainer's recovery key would sign."""

    @classmethod
    def setUpClass(cls):
        cls.openssl = update.openssl_path()
        cls.keys_folder = Path(tempfile.mkdtemp())
        cls.primary = cls.make_key("primary")
        cls.recovery = cls.make_key("recovery")
        cls.stranger = cls.make_key("stranger")

    @classmethod
    def make_key(cls, name):
        import subprocess
        private = cls.keys_folder / f"{name}.pem"
        public = cls.keys_folder / f"{name}.pub.pem"
        subprocess.run([cls.openssl, "genpkey", "-algorithm", "EC", "-pkeyopt", "ec_paramgen_curve:P-256",
                        "-out", str(private)], check=True, capture_output=True)
        subprocess.run([cls.openssl, "pkey", "-in", str(private), "-pubout", "-out", str(public)], check=True,
                       capture_output=True)
        point = update.point_of_pem(public.read_text(encoding="ascii"))
        return {"private": private, "public": public, "point": point, "id": update.key_id(point)}

    def signer(self, key):
        return f'"{self.openssl}" dgst -sha256 -sign "{key["private"]}"'

    def setUp(self):
        self.folder = Path(tempfile.mkdtemp())
        self.trusted = self.folder / "trusted.json"
        self.plugins = self.folder / "plugins.json"
        self.keys = self.folder / "keys.json"
        self.anvil = self.folder / "anvil.json"
        self.trusted.write_bytes((FIXTURES / "trusted.json").read_bytes())
        self.plugins.write_bytes((FIXTURES / "plugins.json").read_bytes())
        self.anvil.write_bytes(ANVIL_JSON.read_bytes())
        self.keys.write_text('{"keys": []}\n', encoding="utf-8")
        self.base_sequence = 0

    def args(self, **kwargs):
        import argparse
        values = {"keys": self.keys, "trusted": self.trusted, "catalog": self.plugins, "anvil": self.anvil,
                  "key": None, "pr_body": self.folder / "body.md", "add_key": None, "role": None}
        values.update(kwargs)
        return argparse.Namespace(**values)

    def add(self, key, role):
        with contextlib.redirect_stdout(io.StringIO()), mock.patch.object(update, "today", lambda: "2026-12-03"):
            return update.add_key(self.args(add_key=key["public"], role=role))

    def sign(self, signer_key, **kwargs):
        out = io.StringIO()
        with mock.patch.dict(update.os.environ, {update.SIGNER_VARIABLE: self.signer(signer_key)}), \
                mock.patch.object(update, "origin_main_sequence", lambda: self.base_sequence), \
                contextlib.redirect_stdout(out):
            try:
                code = update.sign(self.args(**kwargs))
            except update.Problem as problem:  # as main() prints it
                print(f"FAIL, nothing is written: {problem}")
                code = 1
        return code, out.getvalue()

    def check(self, base=None):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            ok = update.check_signatures(update.signed_paths(self.args()), self.keys, base)
        return ok, out.getvalue()

    def envelope(self, file):
        return json.loads((self.folder / update.envelope_name(file)).read_text(encoding="utf-8"))

    def write_envelope(self, file, envelope):
        update.write_json(self.folder / update.envelope_name(file), envelope)

    def snapshot(self):
        """The folder as a base commit would have it."""
        base = Path(tempfile.mkdtemp())
        for path in self.folder.iterdir():
            if path.suffix == ".json":
                (base / path.name).write_bytes(path.read_bytes())
        return base

    def test_the_message_and_the_signature_forms(self):
        self.assertEqual(update.signed_message("trusted.json", 17, b"abc"),
                         b"anvil-catalog-signature-v1\nfile trusted.json\nsequence 17\n"
                         b"sha256 ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\n")
        self.assertEqual(update.envelope_name("plugins.json"), "plugins.signed.json")
        raw = bytes(range(1, 33)) + bytes([0x80] + [0] * 31)
        self.assertEqual(update.signature_from_der(update.signature_to_der(raw)), raw)
        small = bytes(31) + b"\x05" + bytes(31) + b"\x07"
        self.assertEqual(update.signature_to_der(small), bytes.fromhex("3006020105020107"))
        for bad in ("3006020105020107ff", "3006020005020107", "300702020005020107", "3006020185020107",
                    "3006020100020107", "3106020105020107", "30060201050201"):
            with self.assertRaises(update.Problem, msg=bad):
                update.signature_from_der(bytes.fromhex(bad))
        order = update.P256_N.to_bytes(32, "big")
        with self.assertRaises(update.Problem):
            update.signature_from_der(update.signature_to_der(order + small[32:]))
        self.assertEqual(update.b64decode("Zm9v"), b"foo")
        for bad in ("Zm9", "Zm9v\n", "Zh==", "Zm-v", 5, "Zm9vÿ"):
            self.assertIsNone(update.b64decode(bad))

    def test_a_public_key_in_pem(self):
        self.assertTrue(update.on_curve(self.primary["point"]))
        self.assertEqual(len(self.primary["id"]), 16)
        import subprocess
        other = self.keys_folder / "ed25519.pem"
        subprocess.run([self.openssl, "genpkey", "-algorithm", "ed25519", "-out", str(other)], check=True,
                       capture_output=True)
        public = subprocess.run([self.openssl, "pkey", "-in", str(other), "-pubout"], check=True,
                                capture_output=True).stdout.decode()
        with self.assertRaisesRegex(update.Problem, "not an uncompressed P-256"):
            update.point_of_pem(public)
        with self.assertRaisesRegex(update.Problem, "not a PEM public key"):
            update.point_of_pem(self.primary["private"].read_text(encoding="ascii"))
        off = b"\x04" + bytes(range(64))
        self.assertFalse(update.on_curve(off))

    def test_keys_json_is_checked(self):
        good = {"id": self.primary["id"], "p256": self.primary["point"].hex(), "role": "primary",
                "added": "2026-12-03"}
        self.assertEqual(update.signing_keys_problems({"keys": [good]}), [])
        self.assertEqual(update.signing_keys_problems({"keys": []}), [])
        cases = {
            "id is not the first 16": dict(good, id=self.recovery["id"]),
            "role is not one of": dict(good, role="backup"),
            "added is not a date": dict(good, added="today"),
            "a point on the P-256 curve": dict(good, p256="04" + "11" * 64),
            "unknown key 'note'": dict(good, note="x"),
            "p256 is missing": {k: v for k, v in good.items() if k != "p256"},
        }
        for expected, key in cases.items():
            problems = update.signing_keys_problems({"keys": [key]})
            self.assertTrue(any(expected in p for p in problems), (expected, problems))
        self.assertTrue(any("listed twice" in p for p in update.signing_keys_problems({"keys": [good, good]})))
        self.assertTrue(update.signing_keys_problems({"keys": {}}))
        self.assertTrue(update.signing_keys_problems([]))

    def test_without_keys_no_envelope_is_required_and_none_is_allowed(self):
        ok, out = self.check()
        self.assertTrue(ok, out)
        self.assertIn("keys.json holds no key yet", out)
        (self.folder / "anvil.signed.json").write_text("{}", encoding="utf-8")
        ok, out = self.check()
        self.assertFalse(ok)
        self.assertIn("anvil.signed.json: an envelope, but keys.json holds no key", out)
        (self.folder / "trusted.signed.json").write_text("{}", encoding="utf-8")
        ok, out = self.check()
        self.assertFalse(ok)
        self.assertIn("an envelope, but keys.json holds no key", out)

    def test_the_yubikey_signer_names_what_it_signs(self):
        spec = importlib.util.spec_from_file_location("yubikey_signer", TOOL.with_name("yubikey_signer.py"))
        signer = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(signer)
        self.assertEqual(signer.what(update.signed_message("trusted.json", 7, b"{}")), "trusted.json, sequence 7")
        with self.assertRaisesRegex(SystemExit, "not a catalog signature message"):
            signer.what(b"anything else")

    def test_add_a_key_then_sign_and_check(self):
        self.assertEqual(self.add(self.primary, "primary"), 0)
        keys = json.loads(self.keys.read_text(encoding="utf-8"))["keys"]
        self.assertEqual(keys, [{"id": self.primary["id"], "p256": self.primary["point"].hex(), "role": "primary",
                                 "added": "2026-12-03"}])
        self.assertIn("Only the maintainer merges", (self.folder / "body.md").read_text(encoding="utf-8"))
        with self.assertRaisesRegex(update.Problem, "is in keys.json already"):
            update.add_key(self.args(add_key=self.primary["public"], role="primary"))
        # A key, but no envelopes yet: CI fails until the files are signed.
        ok, out = self.check()
        self.assertFalse(ok)
        self.assertIn("trusted.signed.json: missing", out)
        self.base_sequence = 4
        code, out = self.sign(self.primary)
        self.assertEqual(code, 0, out)
        for file, path in (("trusted.json", self.trusted), ("plugins.json", self.plugins), ("anvil.json", self.anvil)):
            envelope = self.envelope(file)
            self.assertEqual((envelope["schema"], envelope["file"], envelope["sequence"]), (1, file, 5))
            self.assertEqual(base64.b64decode(envelope["payload"]), path.read_bytes())
            self.assertEqual([s["key"] for s in envelope["signatures"]], [self.primary["id"]])
        ok, out = self.check()
        self.assertTrue(ok, out)
        self.assertIn(f"trusted.signed.json: sequence 5, signed by {self.primary['id']}", out)

    def test_a_signer_that_fails_or_signs_with_another_key_writes_nothing(self):
        self.add(self.primary, "primary")
        code, out = self.sign(self.stranger)
        self.assertEqual(code, 1)
        self.assertIn("verifies with no key in keys.json", out)
        self.assertFalse((self.folder / "trusted.signed.json").exists())
        self.add(self.recovery, "recovery")
        code, out = self.sign(self.recovery, key=self.primary["id"])
        self.assertEqual(code, 1)
        self.assertIn(f"(--key {self.primary['id']})", out)
        failing = f'"{sys.executable}" -c "import sys; sys.stderr.write(\'PIN refused\\\\n\'); sys.exit(3)"'
        with mock.patch.dict(update.os.environ, {update.SIGNER_VARIABLE: failing}), \
                mock.patch.object(update, "origin_main_sequence", lambda: 0), \
                self.assertRaisesRegex(update.Problem, r"the signer \(ANVIL_CATALOG_SIGNER\) failed with 3: PIN refused"):
            update.sign(self.args())
        # A signer that writes something other than a DER signature.
        with mock.patch.dict(update.os.environ, {update.SIGNER_VARIABLE: f'"{sys.executable}" -c "print(42)"'}), \
                mock.patch.object(update, "origin_main_sequence", lambda: 0), \
                self.assertRaisesRegex(update.Problem, "not a DER ECDSA signature"):
            update.sign(self.args())
        self.assertFalse(any(p.name.endswith(".signed.json") for p in self.folder.iterdir()))
        with mock.patch.dict(update.os.environ, {update.SIGNER_VARIABLE: ""}), self.assertRaises(SystemExit):
            update.sign(self.args())

    def test_two_keys_sign_one_envelope_during_a_rotation(self):
        self.add(self.primary, "primary")
        self.add(self.recovery, "recovery")
        self.assertEqual(self.sign(self.primary)[0], 0)
        self.assertEqual(self.sign(self.recovery)[0], 0)
        signers = [s["key"] for s in self.envelope("trusted.json")["signatures"]]
        self.assertEqual(signers, [self.primary["id"], self.recovery["id"]])
        self.assertTrue(self.check()[0])
        # Signing again after a change drops the signature that no longer covers the bytes.
        self.trusted.write_bytes(self.trusted.read_bytes().replace(b"Crashes on load", b"Crashes at load"))
        self.assertEqual(self.sign(self.primary)[0], 0)
        self.assertEqual([s["key"] for s in self.envelope("trusted.json")["signatures"]], [self.primary["id"]])

    def test_each_problem_of_an_envelope(self):
        self.add(self.primary, "primary")
        self.add(self.recovery, "recovery")
        self.sign(self.primary)
        good = self.envelope("trusted.json")

        def refused(envelope, expected):
            self.write_envelope("trusted.json", envelope)
            ok, out = self.check()
            self.assertFalse(ok, out)
            self.assertIn(expected, out)

        refused(dict(good, schema=2), "schema is not 1")
        refused(dict(good, file="plugins.json"), "file is 'plugins.json'")
        refused(dict(good, sequence=0), "sequence is not a positive whole number")
        refused(dict(good, sequence=True), "sequence is not a positive whole number")
        refused(dict(good, sequence=2), "does not verify")
        refused(dict(good, payload="not base64"), "payload is not base64")
        refused(dict(good, payload=base64.b64encode(b"{}").decode()), "the payload is not trusted.json's bytes")
        refused(dict(good, signatures=[]), "a list of one or more")
        refused(dict(good, extra=1), "unknown key 'extra'")
        signature = good["signatures"][0]
        refused(dict(good, signatures=[dict(signature, key=self.stranger["id"])]), "is not in keys.json")
        refused(dict(good, signatures=[dict(signature, key=self.recovery["id"])]), "does not verify")
        refused(dict(good, signatures=[signature, signature]), "signs twice")
        refused(dict(good, signatures=[dict(signature, signature="AAAA")]), "not base64 of 64 bytes")
        # A changed file without signing again.
        self.write_envelope("trusted.json", good)
        self.assertTrue(self.check()[0])
        self.plugins.write_bytes(self.plugins.read_bytes() + b"\n")
        ok, out = self.check()
        self.assertFalse(ok)
        self.assertIn("plugins.signed.json: the payload is not plugins.json's bytes", out)
        # Two sequences.
        self.sign(self.primary)
        self.base_sequence = 7
        self.sign(self.primary)
        self.write_envelope("trusted.json", good)
        ok, out = self.check()
        self.assertFalse(ok)
        self.assertIn("the envelopes carry different sequences", out)

    def test_against_the_base(self):
        self.add(self.primary, "primary")
        self.add(self.recovery, "recovery")
        self.base_sequence = 9
        self.sign(self.primary)  # sequence 10
        base = self.snapshot()
        # Unchanged files: the base's envelopes stand.
        ok, out = self.check(base)
        self.assertTrue(ok, out)
        # A changed list needs a new sequence, above the base's.
        self.trusted.write_bytes(self.trusted.read_bytes().replace(b"Crashes on load", b"Crashes at load"))
        self.base_sequence = 9  # an origin/main that was not fetched: the number is too low
        self.sign(self.primary)
        ok, out = self.check(base)
        self.assertFalse(ok)
        self.assertIn("the sequence must be above the base's 10", out)
        self.base_sequence = 10
        self.sign(self.primary)
        ok, out = self.check(base)
        self.assertTrue(ok, out)
        # A key that signs the base's envelopes stays.
        keys = json.loads(self.keys.read_text(encoding="utf-8"))
        keys["keys"] = [k for k in keys["keys"] if k["id"] != self.primary["id"]]
        update.write_json(self.keys, keys)
        self.sign(self.recovery)
        ok, out = self.check(base)
        self.assertFalse(ok)
        self.assertIn(f"the key {self.primary['id']} signs the base's envelopes and cannot be removed", out)

    def release(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            ok = update.release_ready(update.signed_paths(self.args()), self.keys)
        return ok, out.getvalue()

    def test_a_release_needs_both_keys_and_verifying_envelopes(self):
        # No key yet: --check passes, a release does not.
        ok, out = self.release()
        self.assertFalse(ok)
        self.assertIn("keys.json: no primary key", out)
        self.assertIn("keys.json: no recovery key", out)
        # A primary key and its envelopes: still no recovery key.
        self.assertEqual(self.add(self.primary, "primary"), 0)
        self.assertEqual(self.sign(self.primary)[0], 0)
        ok, out = self.release()
        self.assertFalse(ok)
        self.assertNotIn("no primary key", out)
        self.assertIn("keys.json: no recovery key", out)
        # Both keys, envelopes signed by the primary: a release may be built.
        self.assertEqual(self.add(self.recovery, "recovery"), 0)
        ok, out = self.release()
        self.assertTrue(ok, out)
        self.assertIn("release: ok", out)
        # An envelope that does not verify, or a file changed after signing: refused.
        envelope = self.envelope("plugins.json")
        envelope["signatures"][0]["signature"] = envelope["signatures"][0]["signature"][::-1]
        self.write_envelope("plugins.json", envelope)
        ok, out = self.release()
        self.assertFalse(ok)
        self.assertIn("the signatures above do not pass", out)
        self.assertEqual(self.sign(self.primary)[0], 0)
        self.assertTrue(self.release()[0])
        self.trusted.write_bytes(self.trusted.read_bytes() + b"\n")
        ok, out = self.release()
        self.assertFalse(ok)
        self.assertIn("the payload is not trusted.json's bytes", out)
        # A missing envelope.
        (self.folder / update.envelope_name("trusted.json")).unlink()
        self.assertFalse(self.release()[0])

    def test_a_changed_anvil_pin_needs_a_new_sequence_for_every_envelope(self):
        self.add(self.primary, "primary")
        self.base_sequence = 3
        self.sign(self.primary)  # sequence 4
        base = self.snapshot()
        self.anvil.write_text(json.dumps({"schema": 1, "anvil": None, "x": 1}) + "\n", encoding="utf-8")
        ok, out = self.check(base)
        self.assertFalse(ok)
        self.assertIn("anvil.signed.json: the payload is not anvil.json's bytes", out)
        self.sign(self.primary)  # an origin/main that was not fetched: 4 again
        ok, out = self.check(base)
        self.assertFalse(ok)
        self.assertIn("the sequence must be above the base's 4", out)
        self.base_sequence = 4
        self.sign(self.primary)
        self.assertEqual({self.envelope(f)["sequence"] for f in update.SIGNED_FILES}, {5})
        ok, out = self.check(base)
        self.assertTrue(ok, out)
        # The pin's envelope is required like the others once a key is listed.
        (self.folder / "anvil.signed.json").unlink()
        ok, out = self.check(base)
        self.assertFalse(ok)
        self.assertIn("anvil.signed.json: missing; every change to anvil.json is signed", out)


ANVIL_VERSION = "1.29.0"
ANVIL_COMMIT = "c" * 40


def anvil_version_files(version=ANVIL_VERSION):
    return {"anvil_core.dll": b"core", "anvil-crash.exe": b"crash", "docs/README.txt": b"Read me.\n",
            "plugins/anvil-game/plugin.toml": b'id = "anvil-game"\n'}


def anvil_manifest(files, version=ANVIL_VERSION, loader_abi=1, core_min=1, order=None):
    paths = order or sorted(files, key=lambda p: p.encode())
    lines = ["anvil-manifest 1", f"version {version}", f"loader_abi {loader_abi}", f"core_min_loader_abi {core_min}"]
    lines += [f"file {hashlib.sha256(files[p]).hexdigest()} {len(files[p])} {p}" for p in paths]
    return "\n".join(lines) + "\n"


def anvil_package(version=ANVIL_VERSION, files=None, manifest=None, top=None):
    """An anvil-windows-x64.zip in the versioned layout (spec §6)."""
    files = anvil_version_files(version) if files is None else files
    folder = f"anvil/versions/{version}/"
    entries = {"version.dll": b"loader", "anvil/anvil.toml": b"", "anvil/plugins/README.txt": b"Plugins.\n"}
    if top is not None:
        entries = top
    entries.update({folder + p: c for p, c in files.items()})
    entries[folder + "manifest.txt"] = anvil_manifest(files, version) if manifest is None else manifest
    return make_zip(entries)


class AnvilPin(unittest.TestCase):
    """catalog/anvil.json (ADR 0026 point 11, the versioned install spec §5): the form, the files and --anvil-pin."""

    def setUp(self):
        self.folder = Path(tempfile.mkdtemp())
        self.net = Network()
        self.net.tags[f"v{ANVIL_VERSION}"] = ANVIL_COMMIT
        self.package = anvil_package()
        self.manager = b"MZ the Manager"
        self.serve(ANVIL_VERSION, self.package, self.manager)

    def serve(self, version, package, manager):
        for asset, data in (("anvil-windows-x64.zip", package), ("AnvilManager.exe", manager)):
            for address in update.anvil_urls(version, f"v{version}", asset):
                self.net.zips[address] = data

    def pin(self, version=ANVIL_VERSION):
        result = {"version": version, "tag": f"v{version}", "min_loader_abi": 1,
                  "notes": {"en": ["One line for players."]}, "published": "2026-12-08"}
        for key, data in (("package", self.package), ("manager", self.manager)):
            url, fallback = update.anvil_urls(version, f"v{version}", update.ANVIL_ASSETS[key])
            result[key] = {"url": url, "fallback_url": fallback, "size": len(data),
                           "sha256": hashlib.sha256(data).hexdigest()}
        return result

    def test_the_committed_file_pins_nothing_and_validates(self):
        document = json.loads(ANVIL_JSON.read_text(encoding="utf-8"))
        self.assertEqual(update.anvil_pin_problems(document), [])
        if document["anvil"] is None:
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertTrue(update.check_anvil_pin(ANVIL_JSON))
            self.assertIn("anvil.json (no release pinned): ok", out.getvalue())

    def test_the_form(self):
        good = self.pin()
        self.assertEqual(update.anvil_pin_problems({"schema": 1, "anvil": good}), [])
        self.assertEqual(update.anvil_pin_problems({"schema": 1, "anvil": None}), [])
        package, manager = good["package"], good["manager"]
        github = "https://github.com/happy-dwarf-team/anvil/releases/download/v1.29.0/"
        cases = {
            "schema is not 1": {"schema": 2, "anvil": None},
            "anvil is missing": {"schema": 1},
            "unknown key 'pins'": {"schema": 1, "anvil": None, "pins": []},
            "anvil: unknown key 'channel'": dict(good, channel="beta"),
            "anvil: notes is missing": {k: v for k, v in good.items() if k != "notes"},
            "is not a SemVer version": dict(good, version="1.29"),
            "tag is 'v1.28.0'": dict(good, tag="v1.28.0"),
            "anvil.package: url is not https://dl.happydwarf.dev/anvil/1.29.0/anvil-windows-x64.zip":
                dict(good, package=dict(package, url="https://example.com/anvil/1.29.0/anvil-windows-x64.zip")),
            "anvil.manager: url is not": dict(good, manager=dict(manager, url=package["url"])),
            "anvil.package: fallback_url is not": dict(good, package=dict(
                package, fallback_url=github.replace("happy-dwarf-team/anvil", "someone/anvil")
                + "anvil-windows-x64.zip")),
            "anvil.manager: fallback_url is not": dict(good, manager=dict(
                manager, fallback_url=github.replace("v1.29.0", "v1.28.0") + "AnvilManager.exe")),
            "anvil.package: size is not a whole number from 1 to": dict(good, package=dict(package,
                                                                                         size=(256 << 20) + 1)),
            "anvil.manager: size is not": dict(good, manager=dict(manager, size=0)),
            "anvil.package: size is not a": dict(good, package=dict(package, size=True)),
            "anvil.package: sha256 is not 64": dict(good, package=dict(package, sha256="A" * 64)),
            "anvil.manager: sha256 is missing": dict(good, manager={k: v for k, v in manager.items()
                                                                    if k != "sha256"}),
            "min_loader_abi is not a positive": dict(good, min_loader_abi=0),
            "version 1.30.0-rc.1 is a pre-release or has build metadata": dict(good, version="1.30.0-rc.1"),
            "version 1.29.0+build.5 is a pre-release or has build metadata": dict(good, version="1.29.0+build.5"),
            "notes is not an object of languages": dict(good, notes=["One line for players."]),
            "notes.en is missing; English is required": dict(good, notes={"de": ["Eine Zeile."]}),
            "notes.xx: not a language of Anvil": dict(good, notes={"en": [], "xx": []}),
            "notes.zh-hans: not a language": dict(good, notes={"en": [], "zh-hans": []}),
            "notes.en is not a list of at most 20": dict(good, notes={"en": ["x"] * 21}),
            "notes.de is not a list of at most 20": dict(good, notes={"en": [], "de": "Eine Zeile."}),
            "notes.en: note 1 is not one line of 1 to 300": dict(good, notes={"en": ["x" * 301]}),
            "notes.pl: note 2 is not one line": dict(good, notes={"en": [], "pl": ["fine", "two\nlines"]}),
            "notes.en: note 1 is not one line ": dict(good, notes={"en": [""]}),
            "published is not a date": dict(good, published="2026-12-32"),
        }
        for expected, pin in cases.items():
            document = pin if "schema" in pin else {"schema": 1, "anvil": pin}
            problems = update.anvil_pin_problems(document)
            self.assertTrue(any(expected in p for p in problems), (expected, problems))
        every = {code: ["x" * 300] * 20 for code in update.NOTE_LANGUAGES}
        self.assertEqual(update.anvil_pin_problems({"schema": 1, "anvil": dict(good, notes=every)}), [])
        self.assertEqual(update.anvil_pin_problems({"schema": 1, "anvil": dict(good, notes={"en": []})}), [])
        # A note is one line: no control (C0, DEL, C1) and no Unicode line or paragraph separator.
        for character in ("\n", "\t", "\x7f", "\x85", "\x9b", "\u2028", "\u2029"):
            with self.subTest(character=hex(ord(character))):
                problems = update.anvil_pin_problems(
                    {"schema": 1, "anvil": dict(good, notes={"en": [f"one{character}two"]})})
                self.assertTrue(any("note 1 is not one line" in p for p in problems), problems)
        self.assertTrue(update.valid_note("Ünïcode, 中文 and a — dash are fine"))

    def test_a_pin_may_go_back(self):
        """Withdrawing a bad release: a lower version validates and, against a base that pins a newer one, passes."""
        base = Path(tempfile.mkdtemp())
        newer = dict(self.pin(), version="1.30.0", tag="v1.30.0")
        for key, asset in update.ANVIL_ASSETS.items():
            url, fallback = update.anvil_urls("1.30.0", "v1.30.0", asset)
            newer[key] = dict(newer[key], url=url, fallback_url=fallback)
        self.assertEqual(update.anvil_pin_problems({"schema": 1, "anvil": newer}), [])
        update.write_json(base / "anvil.json", {"schema": 1, "anvil": newer})
        head = self.folder / "anvil.json"
        update.write_json(head, {"schema": 1, "anvil": self.pin()})
        self.assertTrue(update.anvil_pin_changed(head, base))
        out = io.StringIO()
        with self.net.installed(), contextlib.redirect_stdout(out):
            self.assertTrue(update.check_anvil_pin(head, update.anvil_pin_changed(head, base)))
        self.assertIn("anvil.json (Anvil 1.29.0): ok", out.getvalue())

    def test_withdrawn(self):
        """ADR 0026 point 17: anvil.json may list withdrawn releases; --anvil-withdraw adds one."""
        good = self.pin()
        self.assertEqual(update.anvil_pin_problems({"schema": 1, "anvil": good, "withdrawn": ["1.28.1"]}), [])
        self.assertEqual(update.anvil_pin_problems({"schema": 1, "anvil": None, "withdrawn": ["1.29.1"]}), [])
        cases = {
            "withdrawn is not a list": {"schema": 1, "anvil": None, "withdrawn": "1.29.1"},
            "withdrawn '1.29' is not a stable SemVer version": {"schema": 1, "anvil": None, "withdrawn": ["1.29"]},
            "withdrawn '1.30.0-rc.1' is not": {"schema": 1, "anvil": None, "withdrawn": ["1.30.0-rc.1"]},
            "withdrawn lists a version twice": {"schema": 1, "anvil": None, "withdrawn": ["1.29.1", "1.29.1"]},
            "withdrawn lists more than 32": {"schema": 1, "anvil": None,
                                             "withdrawn": [f"1.{n}.0" for n in range(33)]},
            f"the pinned version {ANVIL_VERSION} is withdrawn": {"schema": 1, "anvil": good,
                                                                 "withdrawn": [ANVIL_VERSION]},
        }
        for expected, document in cases.items():
            problems = update.anvil_pin_problems(document)
            self.assertTrue(any(expected in p for p in problems), (expected, problems))

        head = self.folder / "anvil.json"
        update.write_json(head, {"schema": 1, "anvil": good})
        args = argparse.Namespace(anvil=head, anvil_withdraw="v1.28.2")
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(update.anvil_withdraw(args), 0)
            args.anvil_withdraw = "1.28.1"
            self.assertEqual(update.anvil_withdraw(args), 0)
        document = json.loads(head.read_text(encoding="utf-8"))
        self.assertEqual(document["withdrawn"], ["1.28.1", "1.28.2"])
        self.assertEqual(document["anvil"], good)
        with self.assertRaises(SystemExit):
            update.anvil_withdraw(args)  # listed already
        args.anvil_withdraw = ANVIL_VERSION
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(update.anvil_withdraw(args), 1)
        self.assertIn("is the pinned version", out.getvalue())

    def test_the_pull_request_check_downloads_only_a_changed_pin(self):
        head = self.folder / "anvil.json"
        update.write_json(head, {"schema": 1, "anvil": self.pin()})
        base = Path(tempfile.mkdtemp())
        (base / "anvil.json").write_bytes(head.read_bytes())
        self.assertFalse(update.anvil_pin_changed(head, base))
        out = io.StringIO()
        with self.net.installed(), contextlib.redirect_stdout(out):
            self.assertTrue(update.check_anvil_pin(head, update.anvil_pin_changed(head, base)))
        self.assertIn("unchanged against the base: its files are not downloaded here", out.getvalue())
        self.assertEqual(self.net.calls, [])
        # An envelope that appears or changes counts as a change; no base (--all, the weekly check) always downloads.
        (self.folder / "anvil.signed.json").write_text("{}", encoding="utf-8")
        self.assertTrue(update.anvil_pin_changed(head, base))
        (base / "anvil.signed.json").write_text("{}", encoding="utf-8")
        self.assertFalse(update.anvil_pin_changed(head, base))
        self.assertTrue(update.anvil_pin_changed(head, None))
        (base / "anvil.json").write_text('{"schema": 1, "anvil": null}\n', encoding="utf-8")
        self.assertTrue(update.anvil_pin_changed(head, base))

    def test_a_valid_pin_is_downloaded_from_both_hosts_and_attested(self):
        pin = self.pin()
        with self.net.installed():
            self.assertEqual(update.verify_anvil_pin(pin), [])
        self.assertEqual(sorted(self.net.calls), sorted(
            [pin[k][w] for k in ("package", "manager") for w in ("url", "fallback_url")]))
        self.assertEqual(self.net.attested, [(update.ANVIL_REPO, ".github/workflows/release.yml", ANVIL_COMMIT)] * 2)

    def test_the_files_refused(self):
        def refused(expected, pin=None, change=None):
            net = Network()
            net.tags[f"v{ANVIL_VERSION}"] = ANVIL_COMMIT
            self.net = net
            self.serve(ANVIL_VERSION, self.package, self.manager)
            if change:
                change(net)
            with net.installed():
                problems = update.verify_anvil_pin(pin or self.pin())
            self.assertTrue(any(expected in p for p in problems), (expected, problems))

        pin = self.pin()
        refused("package: cannot download https://dl.happydwarf.dev/anvil/1.29.0/anvil-windows-x64.zip",
                change=lambda net: net.zips.pop(pin["package"]["url"]))
        refused("manager: https://dl.happydwarf.dev/anvil/1.29.0/AnvilManager.exe has 5 bytes",
                change=lambda net: net.zips.__setitem__(pin["manager"]["url"], b"other"))
        refused("manager: cannot download https://github.com/",
                change=lambda net: net.zips.pop(pin["manager"]["fallback_url"]))
        refused("tag v1.29.0 of happy-dwarf-team/anvil: not found", change=lambda net: net.tags.pop("v1.29.0"))
        refused("package: no provenance", change=lambda net: setattr(net, "attestation_error", "no provenance"))
        refused("the attestation's commit is " + "e" * 40,
                change=lambda net: setattr(net, "attested_commit", "e" * 40))
        refused("the attestation's runner is 'self-hosted'", change=lambda net: setattr(net, "runner", "self-hosted"))
        refused("the attestation's signer is",
                change=lambda net: setattr(net, "signer", "https://github.com/happy-dwarf-team/anvil/"
                                                          ".github/workflows/build.yml@refs/heads/main"))
        refused("min_loader_abi is 2, the package's manifest.txt says core_min_loader_abi 1",
                pin=dict(pin, min_loader_abi=2))

    def test_the_package_and_its_manifest(self):
        files = anvil_version_files()
        folder = f"anvil/versions/{ANVIL_VERSION}/"
        self.assertEqual(update.package_problems(anvil_package(), ANVIL_VERSION), ([], 1))
        self.assertEqual(update.package_problems(anvil_package(manifest=anvil_manifest(files, core_min=2,
                                                                                       loader_abi=3)),
                                                 ANVIL_VERSION), ([], 2))
        crlf = anvil_manifest(files).replace("\n", "\r\n")
        self.assertEqual(update.package_problems(anvil_package(manifest=crlf), ANVIL_VERSION), ([], 1))
        extra = dict(files, **{"plugins/stray.dll": b"stray"})
        no_core = {k: v for k, v in files.items() if k != "anvil_core.dll"}
        changed = dict(files, **{"anvil-crash.exe": b"other"})
        cases = {
            "not a zip that can be read": b"not a zip",
            "has no version.dll": anvil_package(top={"anvil/anvil.toml": b""}),
            f"has no {folder}manifest.txt": make_zip({"version.dll": b"x", folder + "anvil_core.dll": b"core"}),
            "the version folder holds plugins/stray.dll, which manifest.txt does not list":
                anvil_package(files=extra, manifest=anvil_manifest(files)),
            "manifest.txt lists anvil-crash.exe, which the version folder does not hold":
                anvil_package(files={k: v for k, v in files.items() if k != "anvil-crash.exe"},
                              manifest=anvil_manifest(files)),
            "anvil-crash.exe has another size or SHA-256": anvil_package(files=changed,
                                                                          manifest=anvil_manifest(files)),
            "does not list anvil_core.dll": anvil_package(files=no_core),
            "the paths are not sorted bytewise": anvil_package(manifest=anvil_manifest(
                files, order=sorted(files, reverse=True))),
            "line 2 is not 'version 1.29.0'": anvil_package(manifest=anvil_manifest(files, version="1.28.0")),
            "line 4 is not 'core_min_loader_abi": anvil_package(manifest=anvil_manifest(files).replace(
                "core_min_loader_abi 1", "core_min_loader_abi one")),
            "core_min_loader_abi 2 is above the package's own loader_abi 1":
                anvil_package(manifest=anvil_manifest(files, core_min=2)),
            "is not 'file <sha256> <size> <path>'": anvil_package(manifest=anvil_manifest(files) + "file x\n"),
            "is not a relative path": anvil_package(manifest=anvil_manifest(files).replace(
                " docs/README.txt", " docs/../README.txt")),
            "listed twice": anvil_package(manifest=anvil_manifest(
                files, order=sorted(files) + ["plugins/anvil-game/plugin.toml"])),
            "has an empty, '.' or '..' part": make_zip({"version.dll": b"x", "anvil/AA/evil.txt": b""},
                                                       renames={"anvil/AA/evil.txt": b"anvil/../evil.txt"}),
            # Windows unpacks a case variant into the version folder: it is part of it, and unlisted.
            "the version folder holds extra.dll, which manifest.txt does not list": anvil_package(
                top={"version.dll": b"x", f"anvil/Versions/{ANVIL_VERSION}/extra.dll": b"extra"}),
            "anvil_core.dll twice (or in two cases)": anvil_package(
                top={"version.dll": b"x", f"anvil/versions/{ANVIL_VERSION}/ANVIL_CORE.DLL": b"core"}),
            "manifest.txt: ANVIL_CORE.DLL is listed twice (or in two cases)": anvil_package(manifest=anvil_manifest(
                files, order=sorted(files)) + f"file {hashlib.sha256(b'core').hexdigest()} 4 ANVIL_CORE.DLL\n"),
            # Only version.dll, the version folder, anvil/anvil.toml, anvil/plugins/README.txt, AnvilManager.exe and
            # SHA256SUMS.txt (spec §6).
            "the package holds anvil/versions/9.9.9/anvil_core.dll, outside": anvil_package(
                top={"version.dll": b"x", "anvil/versions/9.9.9/anvil_core.dll": b"core"}),
            "the package holds anvil/versions/current.toml, outside": anvil_package(
                top={"version.dll": b"x", "anvil/versions/current.toml": b'current = "1.29.0"\n'}),
            "the package holds anvil/plugins/anvil-game/plugin.toml, outside": anvil_package(
                top={"version.dll": b"x", "anvil/plugins/anvil-game/plugin.toml": b""}),
            "the package holds readme.md, outside": anvil_package(top={"version.dll": b"x", "readme.md": b""}),
        }
        for expected, data in cases.items():
            problems, _ = update.package_problems(data, ANVIL_VERSION)
            self.assertTrue(any(expected in p for p in problems), (expected, problems))
        # Case differences that land on the same files pass, and folder entries are allowed.
        mixed = {("Anvil_Core.dll" if p == "anvil_core.dll" else p): c for p, c in files.items()}
        self.assertEqual(update.package_problems(anvil_package(
            files=mixed, manifest=anvil_manifest(files),
            top={"Version.dll": b"x", "anvil/": b"", "anvil/versions/": b"", "anvil/plugins/": b"",
                 "Anvil/Plugins/ReadMe.txt": b"", "anvil/anvil.toml": b"",
                 # The release's own zip holds these two as well (v1.29.0).
                 "AnvilManager.exe": b"x", "SHA256SUMS.txt": b""}), ANVIL_VERSION), ([], 1))

    def test_notes_from_the_changelog(self):
        text = ("# Changelog\n\n## [1.29.0](https://github.com/happy-dwarf-team/anvil/compare/v1.28.0...v1.29.0) "
                "(2026-12-08)\n\n\n### Features\n\n"
                "* **overlay:** `updates` asks once ([#801](https://x/issues/801)) ([abc1234](https://x/commit/abc))\n"
                "* **Anvil Manager:** see [the guide](https://x/guide) for more. "
                "([#802](https://x/pull/802), [#803](https://x/pull/803))\n\n### Bug Fixes\n\n"
                "* **core:** a fix ([#804](https://x/issues/804)) ([def5678](https://x/commit/def)), closes "
                "[#700](https://x/issues/700) [#701](https://x/issues/701)\n\n"
                "## [1.28.0](https://x) (2026-12-01)\n\n* older\n")
        self.assertEqual(update.notes_from_changelog(text, "1.29.0"),
                         ["overlay: updates asks once", "Anvil Manager: see the guide for more.", "core: a fix"])
        with self.assertRaisesRegex(update.Problem, "no section for 1.30.0"):
            update.notes_from_changelog(text, "1.30.0")

    def run_tool(self, *argv, release=None):
        out = io.StringIO()
        anvil = self.folder / "anvil.json"
        if not anvil.exists():
            update.write_json(anvil, {"schema": 1, "anvil": None})  # whatever the committed file pins by now
        release = release or {
            "tagName": f"v{ANVIL_VERSION}",
            "url": f"https://github.com/happy-dwarf-team/anvil/releases/tag/v{ANVIL_VERSION}",
            "isDraft": False, "publishedAt": "2026-12-08T18:00:00Z",
            "assets": [{"name": a, "url": update.anvil_urls(ANVIL_VERSION, f"v{ANVIL_VERSION}", a)[1]}
                       for a in ("anvil-windows-x64.zip", "AnvilManager.exe", "SHA256SUMS.txt")]}
        argv = ["update.py", *argv, "--anvil", str(anvil), "--pr-body", str(self.folder / "body.md")]
        with self.net.installed(), mock.patch.object(update, "release_of", lambda repo, tag: release), \
                mock.patch.object(sys, "argv", argv), contextlib.redirect_stdout(out):
            code = update.main()
        return code, out.getvalue()

    def test_the_pin_command(self):
        self.net.changelog = f"## [{ANVIL_VERSION}](https://x) (2026-12-08)\n\n* **core:** versioned install\n"
        code, out = self.run_tool("--anvil-pin", ANVIL_VERSION)
        self.assertEqual(code, 0, out)
        self.assertIn(f"pull request title: chore(catalog): pin Anvil {ANVIL_VERSION}", out)
        written = json.loads((self.folder / "anvil.json").read_text(encoding="utf-8"))
        self.assertEqual(written, {"schema": 1, "anvil": dict(self.pin(), notes={"en": ["core: versioned install"]})})
        body = (self.folder / "body.md").read_text(encoding="utf-8")
        for expected in ("Only the maintainer merges this pull request", "none → 1.29.0", "- core: versioned install",
                         "`.github/workflows/release.yml`", "en (1)"):
            self.assertIn(expected, body)
        with self.assertRaisesRegex(SystemExit, "1.29.0 is pinned already"):
            self.run_tool("--anvil-pin", ANVIL_VERSION)

    def test_the_notes_come_from_whats_new(self):
        """whats-new.json's entry (anvil#833's shape): its notes become "en", its translations the other codes."""
        self.net.changelog = f"## [{ANVIL_VERSION}](https://x)\n\n* **core:** from the changelog\n"
        self.net.whats_new = json.dumps({"schema": 1, "releases": [
            {"version": "1.30.0", "notes": ["Later."]},
            {"version": ANVIL_VERSION,
             "notes": ["Anvil installs each version in a folder of its own.", "It can update itself."],
             "translations": {"de": ["Anvil installiert jede Version in einen eigenen Ordner.",
                                     "Es kann sich selbst aktualisieren."],
                              "zh-Hans": ["Anvil 将每个版本安装到单独的文件夹中。", "它可以自行更新。"]}},
        ]}, ensure_ascii=False)
        code, out = self.run_tool("--anvil-pin", ANVIL_VERSION)
        self.assertEqual(code, 0, out)
        notes = json.loads((self.folder / "anvil.json").read_text(encoding="utf-8"))["anvil"]["notes"]
        self.assertEqual(notes, {"en": ["Anvil installs each version in a folder of its own.", "It can update itself."],
                                 "de": ["Anvil installiert jede Version in einen eigenen Ordner.",
                                        "Es kann sich selbst aktualisieren."],
                                 "zh-Hans": ["Anvil 将每个版本安装到单独的文件夹中。", "它可以自行更新。"]})
        body = (self.folder / "body.md").read_text(encoding="utf-8")
        self.assertIn("en (2), de (2), zh-Hans (2), from the 1.29.0 entry of `plugins/anvil-overlay/whats-new.json`",
                      body)
        # No entry for the version: the changelog, English only.
        (self.folder / "anvil.json").unlink()
        self.net.whats_new = json.dumps({"schema": 1, "releases": [{"version": "1.30.0", "notes": ["Later."]}]})
        code, out = self.run_tool("--anvil-pin", ANVIL_VERSION)
        self.assertEqual(code, 0, out)
        notes = json.loads((self.folder / "anvil.json").read_text(encoding="utf-8"))["anvil"]["notes"]
        self.assertEqual(notes, {"en": ["core: from the changelog"]})
        self.assertIn("has no entry for 1.29.0", (self.folder / "body.md").read_text(encoding="utf-8"))
        # A translation in a language Anvil does not have fails the pin's check; nothing is written.
        (self.folder / "anvil.json").unlink()
        self.net.whats_new = json.dumps({"schema": 1, "releases": [
            {"version": ANVIL_VERSION, "notes": ["Fine."], "translations": {"it": ["Bene."]}}]})
        code, out = self.run_tool("--anvil-pin", ANVIL_VERSION)
        self.assertEqual(code, 1)
        self.assertIn("notes.it: not a language of Anvil", out)
        self.assertIsNone(json.loads((self.folder / "anvil.json").read_text(encoding="utf-8"))["anvil"])
        for text, expected in (("{", "does not parse"), ('{"schema": 1}', "has no list of releases"),
                               (json.dumps({"releases": [{"version": ANVIL_VERSION}] * 2}), "has 1.29.0 twice")):
            with self.subTest(text=text), self.assertRaisesRegex(update.Problem, expected):
                update.notes_from_whats_new(text, ANVIL_VERSION)

    def test_the_pin_command_goes_back(self):
        """A lower release withdraws a bad one: allowed, and the body says what players see."""
        older = "1.28.5"
        self.net.tags[f"v{older}"] = "d" * 40
        self.serve(older, anvil_package(older), self.manager)
        update.write_json(self.folder / "anvil.json", {"schema": 1, "anvil": self.pin()})
        self.net.changelog = f"## [{older}](https://x)\n\n* fine\n"
        release = {"tagName": f"v{older}", "url": "u", "isDraft": False, "publishedAt": "2026-12-01T00:00:00Z",
                   "assets": [{"name": a, "url": update.anvil_urls(older, f"v{older}", a)[1]}
                              for a in ("anvil-windows-x64.zip", "AnvilManager.exe")]}
        code, out = self.run_tool("--anvil-pin", older, release=release)
        self.assertEqual(code, 0, out)
        self.assertIn("(was 1.29.0, going back)", out)
        self.assertEqual(json.loads((self.folder / "anvil.json").read_text(encoding="utf-8"))["anvil"]["version"],
                         older)
        self.assertIn("**going back**: updaters stop offering 1.29.0; an install on 1.29.0 stays on it",
                      (self.folder / "body.md").read_text(encoding="utf-8"))

    def test_notes_from_a_file_and_refusals(self):
        notes = self.folder / "notes.json"
        given = {"en": ["Anvil installs each version in a folder of its own.", "It can update itself."],
                 "de": ["Anvil installiert jede Version in einen eigenen Ordner."]}
        notes.write_text(json.dumps(given, ensure_ascii=False), encoding="utf-8")
        code, out = self.run_tool("--anvil-pin", f"v{ANVIL_VERSION}", "--notes", str(notes))
        self.assertEqual(code, 0, out)
        written = json.loads((self.folder / "anvil.json").read_text(encoding="utf-8"))
        self.assertEqual(written["anvil"]["notes"], given)
        self.assertIn("en (2), de (1)", (self.folder / "body.md").read_text(encoding="utf-8"))
        (self.folder / "anvil.json").unlink()
        # A notes file without English, or as plain lines: nothing is written.
        for text, expected in ((json.dumps({"de": ["Eine Zeile."]}), "notes.en is missing"),
                               ("One line.\nAnother.\n", "--notes: cannot read")):
            notes.write_text(text, encoding="utf-8")
            with self.subTest(text=text):
                try:
                    code, out = self.run_tool("--anvil-pin", ANVIL_VERSION, "--notes", str(notes))
                except SystemExit as error:
                    code, out = 1, str(error)
                self.assertEqual(code, 1)
                self.assertIn(expected, out)
            (self.folder / "anvil.json").unlink()
        # A changelog section too long for players: nothing is written, and --notes is named.
        self.net.changelog = f"## [{ANVIL_VERSION}](https://x)\n\n* " + "x" * 301 + "\n"
        code, out = self.run_tool("--anvil-pin", ANVIL_VERSION)
        self.assertEqual(code, 1)
        self.assertIn("pass it with --notes", out)
        self.assertEqual(json.loads((self.folder / "anvil.json").read_text(encoding="utf-8"))["anvil"], None)
        # A package without the versioned layout.
        self.net.changelog = f"## [{ANVIL_VERSION}](https://x)\n\n* fine\n"
        self.serve(ANVIL_VERSION, make_zip({"version.dll": b"x", "anvil/plugins/README.txt": b""}), self.manager)
        code, out = self.run_tool("--anvil-pin", ANVIL_VERSION)
        self.assertEqual(code, 1)
        self.assertIn("it is not in the versioned layout", out)
        # The mirror does not have it yet.
        self.serve(ANVIL_VERSION, self.package, self.manager)
        self.net.zips.pop(update.anvil_urls(ANVIL_VERSION, f"v{ANVIL_VERSION}", "anvil-windows-x64.zip")[0])
        code, out = self.run_tool("--anvil-pin", ANVIL_VERSION)
        self.assertEqual(code, 1)
        self.assertIn("cannot download https://dl.happydwarf.dev/anvil/1.29.0/anvil-windows-x64.zip", out)
        for argv, expected in ((("--anvil-pin", "1.29.0-rc.1"), "is a pre-release"),
                               (("--anvil-pin", "1.29.0+build.5"), "has build metadata"),
                               (("--anvil-pin", "latest"), "is not a SemVer version")):
            with self.subTest(argv=argv), self.assertRaisesRegex(SystemExit, expected):
                self.run_tool(*argv)
        release = {"tagName": "v1.29.0", "url": "u", "isDraft": False, "assets": []}
        with self.assertRaisesRegex(SystemExit, "no asset anvil-windows-x64.zip"):
            self.run_tool("--anvil-pin", ANVIL_VERSION, release=release)
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
            self.run_tool("--check", "--notes", str(notes))


class History(unittest.TestCase):
    def test_the_newest_removed_entry_is_found(self):
        import subprocess
        folder = Path(tempfile.mkdtemp())
        catalog = folder / "plugins.json"

        def commit(plugins):
            catalog.write_text(json.dumps({"schema": 1, "plugins": plugins}), encoding="utf-8")
            for argv in (["add", "plugins.json"], ["-c", "user.name=test", "-c", "user.email=test@example.invalid",
                                                   "commit", "-q", "-m", "x"]):
                subprocess.run(["git", "-C", str(folder), *argv], check=True)
        subprocess.run(["git", "init", "-q", str(folder)], check=True)
        commit([{"id": "able", "note": "old"}, {"id": "demo", "note": "old"}])
        commit([{"id": "able", "note": "old"}, {"id": "demo", "note": "new"}])
        commit([{"id": "able", "note": "old"}])
        self.assertEqual(update.historic_entry("demo", catalog), ({"id": "demo", "note": "new"}, 1))
        self.assertIsNone(update.historic_entry("other", catalog))


if __name__ == "__main__":
    unittest.main()
