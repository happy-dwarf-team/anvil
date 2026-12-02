"""The weekly check of the team's list (ADR 0016 point 3), run by .github/workflows/catalog-check.yml.

    python catalog/weekly.py [--state-in F] [--state-out F] [--report F] [--issue [--dry-run]]

1. `catalog/update.py --check --all` downloads and verifies every pin and every listed version that is not
   withdrawn: a repository that vanished or moved, a tag that moved, a release zip that changed or is gone.
2. The Workshop (#648 decision 4): for each team plugin with a Workshop item (`workshop` in trusted.json, or
   the link of its catalog entry), the item's public details from Steam (`GetPublishedFileDetails`, no key, no
   download): its content id `hcontent_file` and `time_updated`. An update is explained by a successful
   `workshop-publish.yml` run of the plugin's repository that was running at that time. An update no run
   explains fails when its content id differs from the one recorded by the previous run (`--state-in`), or
   when there is no record; with the same content id it changed only texts, which the team edits by hand.
   `--state-out` writes the record for the next run.
3. With `--issue`: a failure comments on the open issue labelled `catalog-check`, or opens one (and creates the
   label when it is missing). A run that passes while that issue is open says so there once; the maintainer
   closes the issue. `--dry-run` reads the issue but prints what it would write.

The exit code is 1 when a check fails. It needs the GitHub CLI (`gh`), signed in or with GH_TOKEN set, and
Python 3.11 or newer.
"""

from __future__ import annotations

import argparse
import dataclasses
import datetime
import importlib.util
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile
import urllib.error
import urllib.parse
import urllib.request

sys.dont_write_bytecode = True  # importing update.py leaves no __pycache__ in the checkout
HERE = pathlib.Path(__file__).resolve().parent
UPDATE = HERE / "update.py"
_spec = importlib.util.spec_from_file_location("catalog_update", UPDATE)
update = importlib.util.module_from_spec(_spec)
sys.modules.setdefault("catalog_update", update)
_spec.loader.exec_module(update)

OWNER = update.OWNER
LABEL = "catalog-check"
LABEL_COLOR = "d93f0b"
LABEL_DESCRIPTION = "The weekly check of the team's list (catalog/weekly.py)"
TITLE = "The weekly check of the team's list fails"
PASS_MARK = "<!-- catalog-check: pass -->"
FAIL_MARK = "<!-- catalog-check: fail -->"
PUBLISH_WORKFLOW = "workshop-publish.yml"
STEAM = "https://api.steampowered.com/ISteamRemoteStorage/GetPublishedFileDetails/v1/"
STEAM_LINK = re.compile(r"https://steamcommunity\.com/sharedfiles/filedetails/\?id=([1-9][0-9]{0,19})")
ITEM_PAGE = "https://steamcommunity.com/sharedfiles/filedetails/?id="
# A publishing run uploads while it runs; the slack covers the clocks of Steam and GitHub.
SLACK = datetime.timedelta(minutes=10)
MAX_RUN = datetime.timedelta(hours=6)  # GitHub's limit for a job
MAX_OUTPUT = 50_000  # characters of update.py's output in a comment (GitHub takes 65536 in all)


class Problem(Exception):
    """A reason the check cannot read something; the message is printed as it is."""


# --- Requests (the tests replace these) ---------------------------------------------------------------------------


def gh(*args: str) -> str:
    result = subprocess.run(["gh", *args], capture_output=True, text=True, encoding="utf-8")
    if result.returncode != 0:
        raise Problem(f"gh {' '.join(args[:2])}: {(result.stderr or result.stdout).strip()}")
    return result.stdout


def run_update() -> tuple[int, str]:
    """`update.py --check --all`: its exit code and what it printed."""
    result = subprocess.run([sys.executable, "-X", "utf8", "-I", str(UPDATE), "--check", "--all"],
                            capture_output=True, text=True, encoding="utf-8")
    return result.returncode, (result.stdout + result.stderr).strip()


def steam_details(items: list[str]) -> dict[str, dict]:
    """GetPublishedFileDetails of the Workshop items, by item id; no key is needed."""
    form = {"itemcount": str(len(items))} | {f"publishedfileids[{i}]": item for i, item in enumerate(items)}
    request = urllib.request.Request(STEAM, data=urllib.parse.urlencode(form).encode("ascii"),
                                     headers={"User-Agent": "anvil-catalog-check"})
    try:
        with urllib.request.urlopen(request, timeout=60) as reply:
            details = json.loads(reply.read())["response"]["publishedfiledetails"]
    except (OSError, urllib.error.URLError, ValueError, KeyError, TypeError) as error:
        raise Problem(f"cannot read the Workshop items from Steam: {error}") from None
    return {str(d.get("publishedfileid")): d for d in details if isinstance(d, dict)}


def publish_runs(repo: str, around: datetime.datetime) -> list[dict]:
    """The successful runs of the repository's workshop-publish.yml that started up to MAX_RUN before `around`."""
    start, end = around - MAX_RUN - SLACK, around + SLACK
    query = urllib.parse.urlencode({"status": "success", "per_page": "100",
                                    "created": f"{iso(start)}..{iso(end)}"})
    try:
        text = gh("api", f"repos/{repo}/actions/workflows/{PUBLISH_WORKFLOW}/runs?{query}")
    except Problem as problem:
        if "Not Found" in str(problem) or "404" in str(problem):
            return []  # the repository has no publishing workflow
        raise
    return json.loads(text).get("workflow_runs", [])


# --- The Workshop ----------------------------------------------------------------------------------------------------


@dataclasses.dataclass
class Item:
    plugin: str
    repo: str   # owner/name
    item: str   # the Workshop item id


def iso(moment: datetime.datetime) -> str:
    return moment.astimezone(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def parse_time(text: str) -> datetime.datetime:
    return datetime.datetime.fromisoformat(text.replace("Z", "+00:00"))


def team_items(trusted: dict | None, catalog: dict) -> list[Item]:
    """The team's plugins with a Workshop item: trusted.json's `workshop`, then the catalog's links."""
    items: dict[str, Item] = {}
    for plugin in (trusted or {}).get("plugins", []):
        match = update.REPOSITORY.fullmatch(plugin.get("repository", ""))
        if match and match.group(1) == OWNER and plugin.get("workshop"):
            items.setdefault(plugin["workshop"], Item(plugin["id"], f"{OWNER}/{match.group(2)}", plugin["workshop"]))
    for entry in catalog.get("plugins", []):
        link = STEAM_LINK.fullmatch(entry.get("workshop", ""))
        match = update.REPOSITORY.fullmatch(entry.get("repo", ""))
        if link and match and match.group(1) == OWNER:
            items.setdefault(link.group(1), Item(entry["id"], f"{OWNER}/{match.group(2)}", link.group(1)))
    return sorted(items.values(), key=lambda i: (i.plugin, i.item))


def check_item(item: Item, details: dict | None, previous: dict | None) -> tuple[str, bool, dict | None]:
    """One item: (what the report says, whether it passes, its record for the next run or None)."""
    if not details or details.get("result") != 1:
        code = (details or {}).get("result", "no answer")
        return f"Steam cannot read the item (result {code}): deleted, or not public?", False, None
    if details.get("banned"):
        return "the item is banned on the Workshop", False, None
    if details.get("visibility", 0) != 0:
        return f"the item is not public (visibility {details.get('visibility')})", False, None
    content, updated = str(details.get("hcontent_file", "")), details.get("time_updated")
    if not content or not isinstance(updated, int):
        return "Steam's answer has no hcontent_file or time_updated", False, None
    record = {"hcontent_file": content, "time_updated": updated}
    moment = datetime.datetime.fromtimestamp(updated, datetime.timezone.utc)
    try:
        runs = publish_runs(item.repo, moment)
    except (Problem, ValueError) as problem:
        return f"the runs of {item.repo}'s {PUBLISH_WORKFLOW} cannot be read: {problem}", False, previous
    for run in runs:
        try:
            started = parse_time(run.get("run_started_at") or run["created_at"])
            ended = parse_time(run["updated_at"])
        except (KeyError, TypeError, ValueError):
            continue
        if started - SLACK <= moment <= ended + SLACK:
            return f"updated {iso(moment)} by [{PUBLISH_WORKFLOW}]({run.get('html_url', '')})", True, record
    if previous and previous.get("hcontent_file") == content:
        if previous.get("time_updated") == updated:
            return f"unchanged since the previous run (updated {iso(moment)})", True, record
        return (f"updated {iso(moment)} with no {PUBLISH_WORKFLOW} run, its content unchanged "
                f"(hcontent_file {content}): only texts changed"), True, record
    if previous:
        return (f"**its content changed** (hcontent_file {previous.get('hcontent_file')} → {content}, updated "
                f"{iso(moment)}) with no successful {PUBLISH_WORKFLOW} run of {item.repo} to explain it"), False, record
    return (f"**updated {iso(moment)} with no successful {PUBLISH_WORKFLOW} run of {item.repo}** to explain it, and "
            f"no earlier run recorded its content to tell a texts-only edit (hcontent_file {content})"), False, record


def check_workshop(items: list[Item], state: dict) -> tuple[bool, list[tuple[Item, str, bool]], dict]:
    """Every item: (all pass, the rows of the report, the record for the next run)."""
    records = dict(state.get("items", {}))
    if not items:
        return True, [], {"items": records}
    try:
        details = steam_details([i.item for i in items])
    except Problem as problem:
        return False, [(i, str(problem), False) for i in items], {"items": records}
    rows = []
    for item in items:
        text, passed, record = check_item(item, details.get(item.item), records.get(item.item))
        if record is not None:
            records[item.item] = record
        rows.append((item, text, passed))
    return all(passed for _, _, passed in rows), rows, {"items": records}


# --- The report and the issue --------------------------------------------------------------------------------------


def run_link() -> str:
    server, repo, run = (os.environ.get(k) for k in ("GITHUB_SERVER_URL", "GITHUB_REPOSITORY", "GITHUB_RUN_ID"))
    return f"[run {run}]({server}/{repo}/actions/runs/{run})" if server and repo and run else "a local run"


def report(code: int, output: str, rows: list[tuple[Item, str, bool]], ok: bool, day: str) -> str:
    if len(output) > MAX_OUTPUT:
        output = output[:MAX_OUTPUT] + "\n… (cut; the run's log has the rest)"
    lines = [f"## The weekly check of the team's list: {'every check passed' if ok else 'some checks failed'}", "",
             f"`catalog/weekly.py` on {day} (UTC), {run_link()}.", "",
             f"### The list and the catalog (`update.py --check --all`, exit code {code})", "",
             "```text", output.replace("```", "'''"), "```", "", "### The Workshop", ""]
    if not rows:
        lines.append("No team plugin with a Workshop item is listed.")
    else:
        lines += ["| Plugin | Item | | |", "| --- | --- | --- | --- |"]
        for item, text, passed in rows:
            cell = text.replace("|", "\\|")
            lines.append(f"| {item.plugin} | [{item.item}]({ITEM_PAGE}{item.item}) | {'ok' if passed else 'FAIL'} | "
                         f"{cell} |")
    return "\n".join(lines) + "\n"


NEW_ISSUE = """{mark}
The weekly check of the team's list (`.github/workflows/catalog-check.yml`) found a problem.

- **A pin or a listed version** whose repository, tag or release zip vanished or changed: the entry stays (the
  reviewed bytes are pinned), no new version of the plugin is accepted until the source is back, and the
  maintainer decides whether to withdraw
  ([catalog/REVIEW.md](https://github.com/{repo}/blob/main/catalog/REVIEW.md#withdrawals-and-blocks)).
- **A Workshop item** whose content changed with no `workshop-publish` run: find out who uploaded it and what, and
  publish the release again through the plugin's `workshop-publish.yml`. Players with the opt-in meet an unlisted
  hash and get the usual prompt (the list fails safe).

Each failing run comments here; a run that passes again says so once. The maintainer closes this issue.

{report}"""


def open_issue(repo: str) -> dict | None:
    issues = json.loads(gh("issue", "list", "-R", repo, "--label", LABEL, "--state", "open",
                           "--json", "number,url", "--limit", "20"))
    return min(issues, key=lambda i: i["number"]) if issues else None


def last_words(repo: str, number: int) -> str:
    """The newest comment of the issue, or its body when it has none."""
    issue = json.loads(gh("issue", "view", str(number), "-R", repo, "--json", "body,comments"))
    comments = issue.get("comments") or []
    return comments[-1].get("body", "") if comments else issue.get("body", "")


def ensure_label(repo: str, dry_run: bool) -> None:
    try:
        gh("api", f"repos/{repo}/labels/{LABEL}")
        return
    except Problem as problem:
        if "Not Found" not in str(problem) and "404" not in str(problem):
            raise
    if dry_run:
        print(f"dry run: would create the label {LABEL}")
        return
    gh("label", "create", LABEL, "-R", repo, "--color", LABEL_COLOR, "--description", LABEL_DESCRIPTION)


def with_body(dry_run: bool, what: str, body: str, *args: str) -> None:
    """Run a gh command that takes --body-file, or print it on a dry run."""
    if dry_run:
        print(f"dry run: would {what}:\n{body}")
        return
    with tempfile.TemporaryDirectory() as temp:
        path = pathlib.Path(temp) / "body.md"
        path.write_text(body, encoding="utf-8", newline="\n")
        gh(*args, "--body-file", str(path))
    print(what)


def handle_issue(repo: str, ok: bool, text: str, dry_run: bool) -> None:
    issue = open_issue(repo)
    if ok:
        if issue and not last_words(repo, issue["number"]).startswith(PASS_MARK):
            body = (f"{PASS_MARK}\nEvery check passes again: {run_link()}. Close this issue once its findings are "
                    "handled.\n")
            with_body(dry_run, f"comment on {issue['url']} (passes again)", body,
                      "issue", "comment", str(issue["number"]), "-R", repo)
        elif not issue:
            print(f"no open issue labelled {LABEL}; nothing to write")
        return
    if issue:
        with_body(dry_run, f"comment on {issue['url']}", f"{FAIL_MARK}\n{text}",
                  "issue", "comment", str(issue["number"]), "-R", repo)
        return
    ensure_label(repo, dry_run)
    with_body(dry_run, f"open an issue labelled {LABEL}", NEW_ISSUE.format(mark=FAIL_MARK, repo=repo, report=text),
              "issue", "create", "-R", repo, "--title", TITLE, "--label", LABEL)


# --- Running --------------------------------------------------------------------------------------------------------


def load_trusted() -> dict | None:
    """trusted.json when it exists and validates; update.py reports it otherwise."""
    if not update.TRUSTED.exists():
        return None
    try:
        trusted = update.load_json(update.TRUSTED, "trusted.json")
    except SystemExit:
        return None
    return None if update.schema_problems(trusted) else trusted


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--state-in", type=pathlib.Path, help="the previous run's record of Workshop content ids")
    parser.add_argument("--state-out", type=pathlib.Path, help="where to write the record for the next run")
    parser.add_argument("--report", type=pathlib.Path, help="also write the report as Markdown")
    parser.add_argument("--issue", action="store_true", help=f"comment on or open the issue labelled {LABEL}")
    parser.add_argument("--dry-run", action="store_true", help="with --issue: print what would be written")
    parser.add_argument("--repo", default=os.environ.get("GITHUB_REPOSITORY", f"{OWNER}/anvil"),
                        help="the repository of the issue (default: GITHUB_REPOSITORY, or the team's anvil)")
    args = parser.parse_args()
    if args.dry_run and not args.issue:
        parser.error("--dry-run goes with --issue")

    state: dict = {}
    if args.state_in and args.state_in.exists():
        try:
            state = json.loads(args.state_in.read_text(encoding="utf-8"))
        except (OSError, ValueError) as error:
            print(f"the previous record cannot be read, so it is left out: {error}")
        if not isinstance(state, dict) or not isinstance(state.get("items", {}), dict):
            state = {}

    code, output = run_update()
    print(output)
    try:
        catalog = update.load_json(update.CATALOG, "catalog/plugins.json")
    except SystemExit:
        catalog = {}  # update.py has reported it
    items = team_items(load_trusted(), catalog if isinstance(catalog, dict) else {})
    workshop_ok, rows, record = check_workshop(items, state)
    for item, text, passed in rows:
        print(f"workshop {item.plugin} {item.item}: {'ok' if passed else 'FAIL'}: {text}")
    ok = code == 0 and workshop_ok
    text = report(code, output, rows, ok, update.today())
    if args.state_out:
        args.state_out.parent.mkdir(parents=True, exist_ok=True)
        args.state_out.write_text(json.dumps(record, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(text, encoding="utf-8", newline="\n")
    if args.issue:
        handle_issue(args.repo, ok, text, args.dry_run)
    print("every check passed" if ok else "some checks failed")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
