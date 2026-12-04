"""Tests of tools/game-values.py, the generator of anvil-game's value reads, run by CTest (anvil_game_values_tests).

Usage: python -X utf8 -I tests/tools/game_values_tests.py <tools/game-values.py>

Each test works on a copy of the files the tool reads and writes, taken from this checkout.
"""
import contextlib
import importlib.util
import io
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
TOOL = Path(sys.argv.pop(1)).resolve() if len(sys.argv) > 1 else Path(__file__).parents[2] / "tools/game-values.py"
CHECKOUT = TOOL.parents[1]
spec = importlib.util.spec_from_file_location("game_values", TOOL)
gv = importlib.util.module_from_spec(spec)
sys.modules["game_values"] = gv
spec.loader.exec_module(gv)

FILES = (gv.HEADER, gv.RUST, gv.TABLE, gv.SYMBOLS, gv.INCLUDE)

LEGITIMACY = """
[[country]]
name = "legitimacy"
bit = "LEGITIMACY"
symbol = "country_legitimacy"
c_doc = ["x 1000, 0 to 100000"]
rust_doc = ["Legitimacy."]
"""

LEGITIMACY_SYMBOL = """
[symbol.country_legitimacy]
sha256 = "0000000000000000000000000000000000000000000000000000000000000000"
size = 12
memory = "code"
values.legitimacy = { at = 2, size = 4, is = 0x1F40 }
build."eu4-1.37.5-steam-win64" = { rva = 0x1000 }
"""

# A long name: rustfmt puts its call's arguments one per line, and the struct's comments move right.
LONG = """
[[province]]
name = "institution_spread_progress"
bit = "INSTITUTION_SPREAD_PROGRESS"
symbol = "province_institution"
c_doc = ["x 1000: a long one, over", "two lines"]
rust_doc = ["A long one."]
"""

LONG_SYMBOL = """
[symbol.province_institution]
sha256 = "0000000000000000000000000000000000000000000000000000000000000000"
size = 12
memory = "code"
values.institution_spread_progress = { at = 2, size = 4, is = 0x500 }
build."eu4-1.37.5-steam-win64" = { rva = 0x2000 }
"""


class Copy:
    def __init__(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = Path(self.dir.name)
        for f in FILES:
            (self.root / f).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(CHECKOUT / f, self.root / f)

    def append(self, path, text):
        with open(self.root / path, "a", encoding="utf-8", newline="") as f:
            f.write(text)

    def text(self, path):
        return (self.root / path).read_bytes().decode("utf-8").replace("\r\n", "\n")

    def run(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = gv.main(["--root", str(self.root), *args])
        return code, out.getvalue() + err.getvalue()


class Generator(unittest.TestCase):
    def setUp(self):
        self.copy = Copy()
        self.addCleanup(self.copy.dir.cleanup)

    def test_the_checkout_matches_its_table(self):
        code, out = self.copy.run()
        self.assertEqual(code, 0, out)

    def test_a_new_country_value_is_appended_everywhere(self):
        header, rust = self.copy.text(gv.HEADER), self.copy.text(gv.RUST)
        self.copy.append(gv.TABLE, LEGITIMACY)
        self.copy.append(gv.SYMBOLS, LEGITIMACY_SYMBOL)
        code, out = self.copy.run()
        self.assertEqual(code, 1, out)
        self.assertIn("+#define ANVIL_GAME_VALUE_LEGITIMACY 0x20u", out)
        self.assertEqual(self.copy.run("--write")[0], 0)
        self.assertEqual(self.copy.run()[0], 0)
        new_header, new_rust = self.copy.text(gv.HEADER), self.copy.text(gv.RUST)
        # Only added lines: each existing entry stays as it was.
        self.assertEqual(set(header.splitlines()) - set(new_header.splitlines()), set())
        self.assertIn("#define ANVIL_GAME_VALUE_MONTHLY_INCOME 0x10u\n#define ANVIL_GAME_VALUE_LEGITIMACY 0x20u\n",
                      new_header)
        self.assertIn("    int32_t legitimacy;     /* x 1000, 0 to 100000 */\n} AnvilGameCountry;", new_header)
        self.assertEqual(set(rust.splitlines()) - set(new_rust.splitlines()), set())
        self.assertIn("    /// Legitimacy.\n    pub legitimacy: Option<Milli>,\n}", new_rust)
        self.assertIn("            legitimacy: known(raw.legitimacy, v, ANVIL_GAME_VALUE_LEGITIMACY),\n        })",
                      new_rust)
        self.assertIn("ANVIL_GAME_COUNTRY_VALUE(legitimacy, ANVIL_GAME_VALUE_LEGITIMACY, country_legitimacy, 0x1F40)",
                      self.copy.text(gv.INCLUDE))

    def test_a_long_name_realigns_and_wraps_as_the_formatters_do(self):
        self.copy.append(gv.TABLE, LONG)
        self.copy.append(gv.SYMBOLS, LONG_SYMBOL)
        self.assertEqual(self.copy.run("--write")[0], 0)
        header, rust = self.copy.text(gv.HEADER), self.copy.text(gv.RUST)
        self.assertIn("    int32_t base_tax;                    /* x 1000, without the capital's bonus */", header)
        self.assertIn("    int32_t institution_spread_progress; /* x 1000: a long one, over\n"
                      "                                          * two lines */\n} AnvilGameProvince;", header)
        self.assertIn("            institution_spread_progress: known(\n                raw.institution_spread_progress,\n"
                      "                v,\n                ANVIL_GAME_PROVINCE_VALUE_INSTITUTION_SPREAD_PROGRESS,\n"
                      "            ),\n", rust)
        rustfmt = shutil.which("rustfmt")
        if rustfmt:
            import subprocess

            r = subprocess.run([rustfmt, "--check", "--edition", "2021", str(self.copy.root / gv.RUST)],
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_a_moved_row_is_refused(self):
        table = self.copy.text(gv.TABLE)
        first = table.index("[[country]]")
        second = table.index("[[country]]", first + 1)
        third = table.index("[[country]]", second + 1)
        swapped = table[:first] + table[second:third] + table[first:second] + table[third:]
        (self.copy.root / gv.TABLE).write_text(swapped, encoding="utf-8")
        code, out = self.copy.run("--write")
        self.assertEqual(code, 2)
        self.assertIn("only appended", out)

    def test_a_row_without_its_symbol_or_offset_is_refused(self):
        self.copy.append(gv.TABLE, LEGITIMACY)
        code, out = self.copy.run()
        self.assertEqual(code, 2)
        self.assertIn("country_legitimacy is not in", out)
        self.copy.append(gv.SYMBOLS, LEGITIMACY_SYMBOL.replace(", is = 0x1F40", ""))
        code, out = self.copy.run()
        self.assertEqual(code, 2)
        self.assertIn("with `is`", out)

    def test_a_stale_file_is_named_and_left_alone(self):
        path = self.copy.root / gv.INCLUDE
        path.write_text("// edited by hand\n", encoding="utf-8")
        code, out = self.copy.run()
        self.assertEqual(code, 1)
        self.assertIn("values.inc", out)
        self.assertEqual(path.read_text(encoding="utf-8"), "// edited by hand\n")


if __name__ == "__main__":
    unittest.main()
