"""Tests of catalog/weekly.py, the weekly check of the team's list, run by CTest (anvil_catalog_weekly_tests).

Usage: python -X utf8 -I tests/tools/catalog_weekly_tests.py <catalog/weekly.py>

No network: update.py's run, Steam and the gh calls are replaced. The plugin "demo", its Workshop item and its
runs are invented here.
"""
import contextlib
import copy
import datetime
import importlib.util
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True  # importing catalog/weekly.py leaves no __pycache__ in the checkout
TOOL = Path(sys.argv.pop(1)).resolve() if len(sys.argv) > 1 else Path(__file__).parents[2] / "catalog/weekly.py"
FIXTURES = Path(__file__).parents[1] / "fixtures/catalog"

spec = importlib.util.spec_from_file_location("catalog_weekly", TOOL)
weekly = importlib.util.module_from_spec(spec)
sys.modules["catalog_weekly"] = weekly
spec.loader.exec_module(weekly)

ITEM = "1234567890"
REPO = "happy-dwarf-team/demo"
UPDATED = 1795360038  # 2026-11-22T15:07:18Z
DEMO = weekly.Item("demo", REPO, ITEM)


def details(**changes):
    answer = {"publishedfileid": ITEM, "result": 1, "hcontent_file": "111", "time_updated": UPDATED,
              "visibility": 0, "banned": 0}
    answer.update(changes)
    return answer


def run(start, end, url="https://github.com/happy-dwarf-team/demo/actions/runs/7"):
    return {"run_started_at": start, "created_at": start, "updated_at": end, "html_url": url}


class TeamItems(unittest.TestCase):
    def test_trusted_list_then_catalog_links_of_team_plugins_only(self):
        trusted = json.loads((FIXTURES / "trusted.json").read_text(encoding="utf-8"))
        other = copy.deepcopy(trusted["plugins"][0])
        other.update(id="other", repository="https://github.com/someone/other", workshop="555")
        trusted["plugins"].append(other)
        catalog = {"plugins": [
            {"id": "demo", "repo": "https://github.com/happy-dwarf-team/demo-renamed",
             "workshop": f"https://steamcommunity.com/sharedfiles/filedetails/?id={ITEM}"},
            {"id": "bellows", "repo": "https://github.com/happy-dwarf-team/bellows",
             "workshop": "https://steamcommunity.com/sharedfiles/filedetails/?id=3823747170"},
            {"id": "elsewhere", "repo": "https://github.com/someone/elsewhere",
             "workshop": "https://steamcommunity.com/sharedfiles/filedetails/?id=777"},
            {"id": "no-item", "repo": "https://github.com/happy-dwarf-team/no-item"},
        ]}
        items = weekly.team_items(trusted, catalog)
        self.assertEqual([(i.plugin, i.repo, i.item) for i in items],
                         [("bellows", "happy-dwarf-team/bellows", "3823747170"), ("demo", REPO, ITEM)])

    def test_no_trusted_list(self):
        catalog = {"plugins": [{"id": "demo", "repo": f"https://github.com/{REPO}",
                                "workshop": f"https://steamcommunity.com/sharedfiles/filedetails/?id={ITEM}"}]}
        self.assertEqual(weekly.team_items(None, catalog), [DEMO])


class CheckItem(unittest.TestCase):
    def check(self, answer, previous=None, runs=()):
        calls = []

        def publish_runs(repo, around):
            calls.append((repo, around))
            return list(runs)

        with mock.patch.object(weekly, "publish_runs", publish_runs):
            result = weekly.check_item(DEMO, answer, previous)
        if answer and answer.get("result") == 1 and not answer.get("banned") and not answer.get("visibility"):
            self.assertEqual(calls, [(REPO, datetime.datetime(2026, 11, 22, 15, 7, 18, tzinfo=datetime.timezone.utc))])
        return result

    def test_a_publishing_run_explains_the_update(self):
        text, passed, record = self.check(details(), runs=[run("2026-11-22T15:05:51Z", "2026-11-22T15:07:22Z")])
        self.assertTrue(passed, text)
        self.assertIn("by [workshop-publish.yml](https://github.com/happy-dwarf-team/demo/actions/runs/7)", text)
        self.assertEqual(record, {"hcontent_file": "111", "time_updated": UPDATED})

    def test_the_slack_covers_clocks_a_few_minutes_apart(self):
        text, passed, _ = self.check(details(), runs=[run("2026-11-22T14:50:00Z", "2026-11-22T14:58:00Z")])
        self.assertTrue(passed, text)
        text, passed, _ = self.check(details(), runs=[run("2026-11-22T14:40:00Z", "2026-11-22T14:55:00Z")])
        self.assertFalse(passed, text)

    def test_a_run_at_another_time_does_not_explain_it(self):
        text, passed, record = self.check(details(), previous={"hcontent_file": "100", "time_updated": 1},
                                          runs=[run("2026-11-20T00:00:00Z", "2026-11-20T00:10:00Z")])
        self.assertFalse(passed)
        self.assertIn("its content changed", text)
        self.assertIn("100 → 111", text)
        self.assertEqual(record["hcontent_file"], "111")  # reported once; the issue stays open

    def test_same_content_without_a_run_is_a_texts_only_edit(self):
        text, passed, _ = self.check(details(), previous={"hcontent_file": "111", "time_updated": UPDATED - 600})
        self.assertTrue(passed, text)
        self.assertIn("only texts changed", text)

    def test_unchanged_since_the_previous_run(self):
        text, passed, _ = self.check(details(), previous={"hcontent_file": "111", "time_updated": UPDATED})
        self.assertTrue(passed, text)
        self.assertIn("unchanged since the previous run", text)

    def test_no_run_and_no_record_fails(self):
        text, passed, record = self.check(details())
        self.assertFalse(passed)
        self.assertIn("no earlier run recorded its content", text)
        self.assertEqual(record["hcontent_file"], "111")

    def test_a_vanished_or_hidden_item_fails(self):
        for answer, words in ((None, "result no answer"), (details(result=9), "result 9"),
                              (details(visibility=2), "not public"), (details(banned=1), "banned")):
            with self.subTest(words=words):
                text, passed, record = self.check(answer)
                self.assertFalse(passed)
                self.assertIn(words, text)
                self.assertIsNone(record)

    def test_runs_that_cannot_be_read_fail_and_keep_the_record(self):
        def publish_runs(repo, around):
            raise weekly.Problem("gh api: HTTP 403")

        previous = {"hcontent_file": "100", "time_updated": 1}
        with mock.patch.object(weekly, "publish_runs", publish_runs):
            text, passed, record = weekly.check_item(DEMO, details(), previous)
        self.assertFalse(passed)
        self.assertIn("HTTP 403", text)
        self.assertIs(record, previous)


class CheckWorkshop(unittest.TestCase):
    def test_no_items_pass(self):
        self.assertEqual(weekly.check_workshop([], {"items": {"9": {"a": 1}}}), (True, [], {"items": {"9": {"a": 1}}}))

    def test_steam_down_fails_every_item_and_keeps_the_records(self):
        def steam_details(items):
            raise weekly.Problem("cannot read the Workshop items from Steam: timed out")

        state = {"items": {ITEM: {"hcontent_file": "1", "time_updated": 2}}}
        with mock.patch.object(weekly, "steam_details", steam_details):
            ok, rows, record = weekly.check_workshop([DEMO], state)
        self.assertFalse(ok)
        self.assertEqual([(r[0], r[2]) for r in rows], [(DEMO, False)])
        self.assertEqual(record, state)


class FakeGh:
    """Records gh calls; answers the issue list, the newest comment and the label."""

    def __init__(self, issues=(), last="", label=True):
        self.issues, self.last, self.label = list(issues), last, label
        self.calls, self.bodies = [], []

    def __call__(self, *args):
        self.calls.append(args)
        if "--body-file" in args:
            self.bodies.append(Path(args[args.index("--body-file") + 1]).read_text(encoding="utf-8"))
        if args[:2] == ("issue", "list"):
            return json.dumps(self.issues)
        if args[:2] == ("issue", "view"):
            return json.dumps({"body": "body", "comments": [{"body": self.last}] if self.last else []})
        if args[0] == "api" and args[1].endswith("/labels/catalog-check") and not self.label:
            raise weekly.Problem("gh api repos/x/labels/catalog-check: HTTP 404: Not Found")
        return ""

    def writes(self):
        return [c[:2] for c in self.calls if c[:2] in (("issue", "comment"), ("issue", "create"), ("label", "create"))]


class HandleIssue(unittest.TestCase):
    REPO = "happy-dwarf-team/anvil"
    OPEN = [{"number": 9, "url": "https://github.com/happy-dwarf-team/anvil/issues/9"},
            {"number": 4, "url": "https://github.com/happy-dwarf-team/anvil/issues/4"}]

    def handle(self, fake, ok, dry_run=False):
        out = io.StringIO()
        with mock.patch.object(weekly, "gh", fake), contextlib.redirect_stdout(out):
            weekly.handle_issue(self.REPO, ok, "REPORT", dry_run)
        return out.getvalue()

    def test_a_failure_opens_an_issue_and_the_label(self):
        fake = FakeGh(label=False)
        self.handle(fake, False)
        self.assertEqual(fake.writes(), [("label", "create"), ("issue", "create")])
        create = next(c for c in fake.calls if c[:2] == ("issue", "create"))
        self.assertIn("--label", create)
        self.assertEqual(create[create.index("--label") + 1], "catalog-check")
        self.assertTrue(fake.bodies[0].startswith(weekly.FAIL_MARK))
        self.assertIn("REPORT", fake.bodies[0])
        self.assertIn("https://github.com/happy-dwarf-team/anvil/blob/main/catalog/REVIEW.md", fake.bodies[0])

    def test_an_existing_label_is_not_created_again(self):
        fake = FakeGh()
        self.handle(fake, False)
        self.assertEqual(fake.writes(), [("issue", "create")])

    def test_a_failure_comments_on_the_oldest_open_issue(self):
        fake = FakeGh(issues=self.OPEN)
        self.handle(fake, False)
        self.assertEqual(fake.writes(), [("issue", "comment")])
        comment = next(c for c in fake.calls if c[:2] == ("issue", "comment"))
        self.assertEqual(comment[2], "4")
        self.assertEqual(fake.bodies, [f"{weekly.FAIL_MARK}\nREPORT"])

    def test_a_pass_says_so_once_on_the_open_issue(self):
        fake = FakeGh(issues=self.OPEN[:1], last=f"{weekly.FAIL_MARK}\nREPORT")
        self.handle(fake, True)
        self.assertEqual(fake.writes(), [("issue", "comment")])
        self.assertTrue(fake.bodies[0].startswith(weekly.PASS_MARK))
        fake = FakeGh(issues=self.OPEN[:1], last=f"{weekly.PASS_MARK}\nEvery check passes again")
        self.handle(fake, True)
        self.assertEqual(fake.writes(), [])

    def test_a_pass_without_an_issue_writes_nothing(self):
        fake = FakeGh()
        self.handle(fake, True)
        self.assertEqual(fake.writes(), [])

    def test_a_dry_run_reads_but_writes_nothing(self):
        for issues in ([], self.OPEN):
            fake = FakeGh(issues=issues, label=False)
            out = self.handle(fake, False, dry_run=True)
            self.assertEqual(fake.writes(), [])
            self.assertIn("dry run: would", out)
            self.assertIn("REPORT", out)


class Main(unittest.TestCase):
    def main(self, code, *argv, trusted=False):
        catalog = {"schema": 1, "plugins": [
            {"id": "demo", "repo": f"https://github.com/{REPO}",
             "workshop": f"https://steamcommunity.com/sharedfiles/filedetails/?id={ITEM}"}]}
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            (folder / "plugins.json").write_text(json.dumps(catalog), encoding="utf-8")
            trusted_path = folder / "trusted.json"
            if trusted:
                trusted_path.write_text((FIXTURES / "trusted.json").read_text(encoding="utf-8"), encoding="utf-8")
            state_in = folder / "in.json"
            state_in.write_text(json.dumps({"items": {ITEM: {"hcontent_file": "111", "time_updated": 5}}}),
                                encoding="utf-8")
            out = io.StringIO()
            argv = ["weekly.py", "--state-in", str(state_in), "--state-out", str(folder / "out/state.json"),
                    "--report", str(folder / "report.md"), *argv]
            with mock.patch.object(weekly.update, "CATALOG", folder / "plugins.json"), \
                    mock.patch.object(weekly.update, "TRUSTED", trusted_path), \
                    mock.patch.object(weekly, "run_update", lambda: (code, "trusted.json: not created yet")), \
                    mock.patch.object(weekly, "steam_details", lambda items: {ITEM: details()}), \
                    mock.patch.object(weekly, "publish_runs", lambda repo, around: []), \
                    mock.patch.object(weekly.update, "today", lambda: "2026-12-07"), \
                    mock.patch.object(sys, "argv", argv), contextlib.redirect_stdout(out):
                result = weekly.main()
            state = json.loads((folder / "out/state.json").read_text(encoding="utf-8"))
            report = (folder / "report.md").read_text(encoding="utf-8")
        return result, state, report, out.getvalue()

    def test_passes_while_the_list_does_not_exist(self):
        result, state, report, out = self.main(0)
        self.assertEqual(result, 0, out)
        self.assertEqual(state, {"items": {ITEM: {"hcontent_file": "111", "time_updated": UPDATED}}})
        self.assertIn("every check passed", report)
        self.assertIn("trusted.json: not created yet", report)
        self.assertIn("only texts changed", report)

    def test_the_list_failing_fails(self):
        result, _, report, _ = self.main(1)
        self.assertEqual(result, 1)
        self.assertIn("some checks failed", report)
        self.assertIn("exit code 1", report)

    def test_the_trusted_list_adds_its_workshop_items(self):
        result, state, report, _ = self.main(0, trusted=True)
        self.assertEqual(result, 0)
        self.assertEqual(report.count(f"[{ITEM}]"), 1)  # demo's item once, from either file

    def test_dry_run_needs_issue(self):
        with mock.patch.object(sys, "argv", ["weekly.py", "--dry-run"]), \
                contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            weekly.main()


if __name__ == "__main__":
    unittest.main()
