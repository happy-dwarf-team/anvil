"""Writes src/i18n/translations/<code>.toml from the old C++ catalogs.

Until 2026-12 the core's translations were C++ arrays,
src/i18n/catalog_<code>.cpp. This script converts them, keeping every English
key and every translation byte for byte, and gives each entry its review
status: Polish entries whose words are those the maintainer accepted with the
catalog (eu4-engine-lab#25, commit 1bb0ea6) are "checked", every other entry
is a machine draft.

A branch that still adds keys to the old catalogs is converted by running the
script again on that branch's catalogs, before the .cpp files are deleted:

    python -X utf8 -I tools/i18n/catalogs-to-toml.py            # the files in the working tree
    python -X utf8 -I tools/i18n/catalogs-to-toml.py --rev REV  # the files as they are in REV

The script reads git only for --rev and for the Polish review status.
"""

import argparse
import pathlib
import re
import subprocess
import sys
import tomllib

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "src" / "i18n" / "translations"

# old file suffix, code, English name of the language
LANGUAGES = [
    ("fr", "fr", "French"),
    ("de", "de", "German"),
    ("es", "es", "Spanish"),
    ("zh_hans", "zh-Hans", "Simplified Chinese"),
    ("zh_hant", "zh-Hant", "Traditional Chinese"),
    ("ja", "ja", "Japanese"),
    ("ko", "ko", "Korean"),
    ("pl", "pl", "Polish"),
]

# The commit whose catalog a native speaker accepted, per language.
CHECKED_AT = {"pl": "1bb0ea67f4265020d4810c8877c02df48b85be0b"}

NOTES = {
    "pl": ("The maintainer, a native speaker, accepted the catalog on 2026-11-09 (eu4-engine-lab#25);\n"
           "texts added or changed since then are drafts."),
}
DRAFT_NOTE = "Machine-drafted; a native speaker has not checked it yet."


def git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(ROOT), *args], check=True, capture_output=True,
                          encoding="utf-8").stdout


def read_catalog(suffix: str, rev: str | None) -> str:
    path = f"src/i18n/catalog_{suffix}.cpp"
    return git("show", f"{rev}:{path}") if rev else (ROOT / path).read_text(encoding="utf-8")


ESCAPES = {"n": "\n", "t": "\t", "r": "\r", "\\": "\\", '"': '"', "'": "'", "?": "?", "0": "\0"}


def unescape(body: str) -> str:
    """The text of a C string literal's body (UTF-8 source, /utf-8)."""
    out = bytearray()
    i = 0
    while i < len(body):
        c = body[i]
        if c != "\\":
            out += c.encode("utf-8")
            i += 1
            continue
        e = body[i + 1]
        if e == "x":
            m = re.match(r"[0-9A-Fa-f]+", body[i + 2:])
            out.append(int(m.group(0), 16))
            i += 2 + len(m.group(0))
        elif e in "01234567":
            m = re.match(r"[0-7]{1,3}", body[i + 1:])
            out.append(int(m.group(0), 8))
            i += 1 + len(m.group(0))
        elif e in ESCAPES:
            out += ESCAPES[e].encode("utf-8")
            i += 2
        else:
            raise ValueError(f"unknown escape \\{e}")
    return out.decode("utf-8")


def parse_catalog(text: str) -> dict[str, str]:
    """English to translated, in the order of the array."""
    start = text.index("[] = {")
    end = text.index("\n};", start)
    body = text[start + len("[] = {"):end]
    entries: dict[str, str] = {}
    # Each entry is {"english" "more", "translated"}: literals, a comma, literals.
    entry = re.compile(r'\{\s*((?:"(?:[^"\\]|\\.)*"\s*)+),\s*((?:"(?:[^"\\]|\\.)*"\s*)+)\}\s*,?', re.S)
    literal = re.compile(r'"((?:[^"\\]|\\.)*)"', re.S)
    pos = 0
    for m in entry.finditer(body):
        if body[pos:m.start()].strip():
            raise ValueError(f"unexpected text in the array: {body[pos:m.start()].strip()[:60]!r}")
        pos = m.end()
        english = "".join(unescape(x) for x in literal.findall(m.group(1)))
        translated = "".join(unescape(x) for x in literal.findall(m.group(2)))
        if english in entries:
            raise ValueError(f"twice: {english!r}")
        entries[english] = translated
    if body[pos:].strip():
        raise ValueError(f"unexpected text after the array: {body[pos:].strip()[:60]!r}")
    return entries


def toml_string(text: str) -> str:
    out = ['"']
    for c in text:
        if c == '"':
            out.append('\\"')
        elif c == "\\":
            out.append("\\\\")
        elif c == "\n":
            out.append("\\n")
        elif c == "\t":
            out.append("\\t")
        elif c == "\r":
            out.append("\\r")
        elif ord(c) < 0x20 or ord(c) == 0x7F:
            out.append(f"\\u{ord(c):04X}")
        else:
            out.append(c)
    out.append('"')
    return "".join(out)


def write_toml(code: str, name: str, entries: dict[str, str], checked: set[str]) -> str:
    default = "checked" if len(checked) * 2 > len(entries) else "draft"
    note = NOTES.get(code, DRAFT_NOTE)
    lines = [
        f"# Anvil's own texts in {name}: the overlay, the Manager and the reasons the core",
        "# gives (design §15), looked up by their English words in the sources. A text",
        "# without an entry here shows in English; anvil_i18n_tests lists the missing and",
        "# stale ones. Build-time data: anvil_i18n_gen compiles this file into the binaries.",
        "#",
        "# `status` is the review status of every entry written as a plain string;",
        '# an entry written as { text = "...", status = "..." } has its own.',
        *(f"# {line}" for line in note.splitlines()),
        f'status = "{default}"',
        "",
        "[text]",
    ]
    for english in sorted(entries):
        status = "checked" if english in checked else "draft"
        value = toml_string(entries[english])
        if status != default:
            value = f'{{ text = {value}, status = "{status}" }}'
        lines.append(f"{toml_string(english)} = {value}")
    return "\n".join(lines) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--rev", help="read the catalogs as they are in this git revision")
    args = parser.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    for suffix, code, name in LANGUAGES:
        entries = parse_catalog(read_catalog(suffix, args.rev))
        checked: set[str] = set()
        if code in CHECKED_AT:
            accepted = parse_catalog(read_catalog(suffix, CHECKED_AT[code]))
            checked = {k for k, v in entries.items() if accepted.get(k) == v}
        text = write_toml(code, name, entries, checked)
        # Read back: the file must hold exactly the catalog's entries.
        parsed = tomllib.loads(text)
        back = {k: (v if isinstance(v, str) else v["text"]) for k, v in parsed["text"].items()}
        if back != entries:
            print(f"{code}: the TOML does not read back as the catalog")
            return 1
        out = OUT / f"{code}.toml"
        out.write_text(text, encoding="utf-8", newline="\n")
        print(f"{out.relative_to(ROOT).as_posix()}: {len(entries)} texts, {len(checked)} checked")
    return 0


if __name__ == "__main__":
    sys.exit(main())
