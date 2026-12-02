"""Tests of tools/deps-check.py, the check of the fetched dependencies, run by CTest (anvil_deps_check_tests).

Usage: python -X utf8 -I tests/tools/deps_check_tests.py <tools/deps-check.py>

No network: the repositories' tags are given here.
"""
import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
TOOL = Path(sys.argv.pop(1)).resolve() if len(sys.argv) > 1 else Path(__file__).parents[2] / "tools/deps-check.py"
spec = importlib.util.spec_from_file_location("deps_check", TOOL)
deps = importlib.util.module_from_spec(spec)
sys.modules["deps_check"] = deps
spec.loader.exec_module(deps)

A = "a" * 40
B = "b" * 40
REPO = "https://github.com/example/lib.git"

CMAKE = f"""include(FetchContent)
FetchContent_Declare(lib
    GIT_REPOSITORY {REPO}
    GIT_TAG {A}) # v1.2.0
FetchContent_Declare(other
    GIT_REPOSITORY https://github.com/example/other.git
    GIT_TAG {A} # 3.0.2
    SOURCE_SUBDIR no-cmake)
# A comment with a ) does not end the block
FetchContent_Declare(sdk URL "${{ANVIL_SDK_URL}}" URL_HASH "SHA256=${{ANVIL_SDK_SHA256}}")
"""


class Pins(unittest.TestCase):
    def test_reads_commit_and_tag_comment_in_both_forms(self):
        found = deps.pins(CMAKE, "CMakeLists.txt")
        self.assertEqual([(p.name, p.repository, p.commit, p.tag) for p in found],
                         [("lib", REPO, A, "v1.2.0"), ("other", "https://github.com/example/other.git", A, "3.0.2")])

    def test_a_tag_or_a_missing_comment_fails(self):
        tag = deps.pins(f"FetchContent_Declare(x\n GIT_REPOSITORY {REPO}\n GIT_TAG v1.2.0\n GIT_SHALLOW TRUE)\n", "f")[0]
        self.assertIn("not a 40-digit commit", deps.check(tag, {"v1.2.0": A})[0])
        bare = deps.pins(f"FetchContent_Declare(x\n GIT_REPOSITORY {REPO}\n GIT_TAG {A})\n", "f")[0]
        self.assertIn("comment", deps.check(bare, {"v1.2.0": A})[0])


class Check(unittest.TestCase):
    pin = deps.Pin("lib", "f", REPO, A, "v1.2.0")

    def test_current(self):
        self.assertEqual(deps.check(self.pin, {"v1.2.0": A, "v1.1.9": B, "v1.3.0-rc1": B}), (None, None))

    def test_moved_and_gone_tags_fail(self):
        self.assertIn("moved", deps.check(self.pin, {"v1.2.0": B})[0])
        self.assertIn("gone", deps.check(self.pin, {"v1.1.0": A})[0])

    def test_newest_release_of_the_same_form(self):
        tags = {"v1.2.0": A, "v1.10.0": B, "v1.9.3": B, "2.0.0": B, "nightly": B}
        self.assertEqual(deps.check(self.pin, tags), (None, "v1.10.0"))

    def test_annotated_tag_is_peeled(self):
        tags = deps.parse_ls_remote(f"{B}\trefs/tags/v1.2.0\n{A}\trefs/tags/v1.2.0^{{}}\n")
        self.assertEqual(tags, {"v1.2.0": A})
        self.assertEqual(deps.check(self.pin, tags), (None, None))


class Run(unittest.TestCase):
    def run_on(self, tags):
        root = Path(tempfile.mkdtemp())
        (root / "CMakeLists.txt").write_text(CMAKE, encoding="utf-8")
        return deps.run(root, [root / "CMakeLists.txt"], lambda repository: tags[repository])

    def test_exit_codes(self):
        other = "https://github.com/example/other.git"
        self.assertEqual(self.run_on({REPO: {"v1.2.0": A}, other: {"3.0.2": A}})[0], 0)
        code, report = self.run_on({REPO: {"v1.2.0": A, "v1.2.1": B}, other: {"3.0.2": A}})
        self.assertEqual(code, 2)
        self.assertIn("update available: `v1.2.1`", report)
        self.assertEqual(self.run_on({REPO: {"v1.2.0": B}, other: {"3.0.2": A}})[0], 1)


if __name__ == "__main__":
    unittest.main()
