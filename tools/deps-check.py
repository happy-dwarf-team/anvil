"""The check of the dependencies CMake fetches, run monthly by .github/workflows/deps-check.yml.

    python tools/deps-check.py [--root DIR] [--report FILE]

Each `FetchContent_Declare` with a `GIT_REPOSITORY` in the tracked CMake files pins a commit:

    GIT_TAG 30172438cee64926dc41fdd9c11fb3ba5b2ba9de) # v3.4.0

The comment names the release tag. For each pin `git ls-remote --tags` of the repository must show the tag at
that commit: a tag that moved, vanished, a pin that is not a 40-digit commit or has no tag comment fails. A
release tag newer than the pinned one (the same form, digits and dots after an optional `v`, no pre-release) is
reported as an update to make by hand: Dependabot does not read CMake files.

The exit code is 1 when a check fails, 2 when every pin holds and an update is available, 0 otherwise. It needs
`git` and Python 3.11 or newer.
"""

from __future__ import annotations

import argparse
import dataclasses
import pathlib
import re
import subprocess
import sys
from typing import Callable

DECLARE = re.compile(r"FetchContent_Declare\(\s*(\w+)")
REPOSITORY = re.compile(r"\bGIT_REPOSITORY\s+(\S+?)\)?(?=\s)")
TAG = re.compile(r"\bGIT_TAG\s+([^\s)#]+)\)?[ \t]*(?:#[ \t]*(\S+))?")
COMMIT = re.compile(r"[0-9a-f]{40}")
RELEASE = re.compile(r"v?(\d+(?:\.\d+)*)")


@dataclasses.dataclass
class Pin:
    name: str
    file: str
    repository: str
    commit: str
    tag: str | None


def declarations(text: str) -> list[tuple[str, str]]:
    """Each FetchContent_Declare's name and its text up to the end of the line of its closing parenthesis."""
    out = []
    for match in DECLARE.finditer(text):
        depth, i = 1, match.end()
        while i < len(text) and depth:
            if text[i] == "#":  # a comment runs to the end of the line
                i = text.find("\n", i)
                i = len(text) if i < 0 else i
                continue
            depth += {"(": 1, ")": -1}.get(text[i], 0)
            i += 1
        end = text.find("\n", i)
        out.append((match.group(1), text[match.start():len(text) if end < 0 else end]))
    return out


def pins(text: str, file: str) -> list[Pin]:
    found = []
    for name, block in declarations(text):
        repository = REPOSITORY.search(block)
        if not repository:
            continue  # a URL download (the SDK test) is pinned by its hash
        tag = TAG.search(block)
        found.append(Pin(name, file, repository.group(1), tag.group(1) if tag else "", tag.group(2) if tag else None))
    return found


def remote_tags(repository: str) -> dict[str, str]:
    result = subprocess.run(["git", "ls-remote", "--tags", repository], capture_output=True, text=True,
                            encoding="utf-8")
    if result.returncode:
        raise RuntimeError(f"git ls-remote {repository}: {result.stderr.strip()}")
    return parse_ls_remote(result.stdout)


def parse_ls_remote(text: str) -> dict[str, str]:
    """Each tag's commit from `git ls-remote --tags` output."""
    tags: dict[str, str] = {}
    for line in text.splitlines():
        commit, _, ref = line.partition("\t")
        name = ref.removeprefix("refs/tags/")
        if name.endswith("^{}"):
            tags[name[:-3]] = commit  # an annotated tag's commit wins over the tag object
        else:
            tags.setdefault(name, commit)
    return tags


def release(tag: str) -> tuple[bool, tuple[int, ...]] | None:
    match = RELEASE.fullmatch(tag)
    return (tag.startswith("v"), tuple(int(p) for p in match.group(1).split("."))) if match else None


def check(pin: Pin, tags: dict[str, str]) -> tuple[str | None, str | None]:
    """The failure of a pin, or None, and the newest release tag above it, or None."""
    if not COMMIT.fullmatch(pin.commit):
        return f"GIT_TAG `{pin.commit}` is not a 40-digit commit", None
    if not pin.tag:
        return "no `# <tag>` comment after GIT_TAG names the release", None
    if pin.tag not in tags:
        return f"the tag `{pin.tag}` is gone from the repository", None
    if tags[pin.tag] != pin.commit:
        return f"the tag `{pin.tag}` moved to `{tags[pin.tag]}`", None
    pinned = release(pin.tag)
    if not pinned:
        return None, None
    newer = [(version, name) for name in tags if (version := release(name)) and version[0] == pinned[0]
             and version[1] > pinned[1]]
    return None, max(newer)[1] if newer else None


def tracked_cmake_files(root: pathlib.Path) -> list[pathlib.Path]:
    result = subprocess.run(["git", "-C", str(root), "ls-files", "*CMakeLists.txt", "*.cmake"],
                            capture_output=True, text=True, encoding="utf-8", check=True)
    return [root / line for line in result.stdout.splitlines() if line]


def run(root: pathlib.Path, files: list[pathlib.Path], lookup: Callable[[str], dict[str, str]]) -> tuple[int, str]:
    rows, failed, updates = [], False, False
    cache: dict[str, dict[str, str]] = {}
    for path in files:
        for pin in pins(path.read_text(encoding="utf-8"), path.relative_to(root).as_posix()):
            try:
                if pin.repository not in cache:
                    cache[pin.repository] = lookup(pin.repository)
                problem, newer = check(pin, cache[pin.repository])
            except RuntimeError as error:
                problem, newer = str(error), None
            failed |= problem is not None
            updates |= newer is not None
            state = f"FAIL: {problem}" if problem else (f"update available: `{newer}`" if newer else "current")
            rows.append(f"| {pin.name} | `{pin.file}` | {pin.tag or '-'} | `{pin.commit[:12]}` | {state} |")
    if not rows:
        return 1, "No FetchContent_Declare with a GIT_REPOSITORY was found.\n"
    report = ["## Fetched dependencies", "", "| Name | File | Tag | Commit | State |", "|---|---|---|---|---|", *rows, ""]
    if updates:
        report += ["An update moves `GIT_TAG` to the new tag's commit (`git ls-remote --tags <repository> <tag>`)"
                   " and its comment to the tag, in a `build` pull request.", ""]
    return (1 if failed else 2 if updates else 0), "\n".join(report)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=pathlib.Path, default=pathlib.Path(__file__).resolve().parents[1])
    parser.add_argument("--report", type=pathlib.Path)
    args = parser.parse_args()
    code, report = run(args.root, tracked_cmake_files(args.root), remote_tags)
    print(report)
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(report, encoding="utf-8")
    return code


if __name__ == "__main__":
    sys.exit(main())
