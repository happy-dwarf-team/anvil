"""Writes the overlay's and the Manager's CJK fonts (src/i18n/fonts/README.md).

Each font is the subset of one Source Han Sans Regular face that holds the
characters beyond the Latin font of the language's texts: its catalog
(src/i18n/translations/<code>.toml), the plugin catalog (catalog/plugins.json,
which the Manager's Catalog page shows) and Anvil's own plugins (their
translations/<code>.toml, their panels' tables in src/texts.cpp and the
lines of their whats-new.json).
Simplified Chinese comes from the SC face, Traditional Chinese from TC,
Japanese from the default (J) face and Korean from K. The subsets are
Modified Versions under the SIL Open Font License, so they do not carry the
Reserved Font Name "Source": their family is "Anvil CJK <region>".

Run it after any of those texts changes in a CJK language; anvil_i18n_tests
fails while one uses a character its font lacks.

    python -I tools/i18n/cjk-fonts.py <SourceHanSans.ttc>

The collection is SourceHanSans.ttc from 01_SourceHanSans.ttc.zip of the
2.005R release (adobe-fonts/source-han-sans), checked by SHA-256 below.
Needs fontTools (pip install fonttools==4.55.3).
"""

import hashlib
import json
import pathlib
import re
import sys
import tomllib

from fontTools import subset
from fontTools.ttLib import TTCollection

TTC_SHA256 = "1382ea173f57af2ef9de32b41ce24d9c33fe69b8f4f2eae7cf05e64a4efd8aef"
ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "src" / "i18n" / "fonts"

# language code (its catalog and its key in catalog/plugins.json), face index in the collection, region, output file
FONTS = [
    ("zh-Hans", 17, "SC", "anvil-cjk-sc.otf"),
    ("zh-Hant", 18, "TC", "anvil-cjk-tc.otf"),
    ("ja", 15, "JP", "anvil-cjk-jp.otf"),
    ("ko", 16, "KR", "anvil-cjk-kr.otf"),
]


def latin(cp: int) -> bool:
    """What the Latin font draws (the ranges of tests/i18n_tests.cpp in_fonts)."""
    return (0x20 <= cp <= 0x7E or 0xA0 <= cp <= 0x17F or cp in (0x2013, 0x2014, 0x2022, 0x2026)
            or 0x2018 <= cp <= 0x201E)


def catalog_characters(code: str) -> set[int]:
    """The characters of the language's translations (entries are strings or {text, status})."""
    data = tomllib.loads((ROOT / "src" / "i18n" / "translations" / f"{code}.toml").read_text(encoding="utf-8"))
    chars = set()
    for value in data.get("text", {}).values():
        text = value if isinstance(value, str) else value["text"]
        chars.update(ord(c) for c in text if not latin(ord(c)) and ord(c) >= 0x20)
    return chars


def plugin_catalog_characters(language: str) -> set[int]:
    """The characters of the language's summaries and notes in catalog/plugins.json."""
    catalog = json.loads((ROOT / "catalog" / "plugins.json").read_text(encoding="utf-8"))
    chars = set()
    for plugin in catalog["plugins"]:
        for text in plugin.get("translations", {}).get(language, {}).values():
            chars.update(ord(c) for c in text if not latin(ord(c)) and ord(c) >= 0x20)
    return chars


# The languages of a panel's table after its English (TextEntry::translated in plugins/<id>/src/texts.hpp).
COLUMNS = ["fr", "de", "es", "zh-Hans", "zh-Hant", "ja", "ko", "pl"]


def table_rows(source: str) -> list[list[str]]:
    """The rows of a panel's table of words (kEntries in plugins/<id>/src/texts.cpp): English, then a text
    per language in COLUMNS. Adjacent string literals are joined, as the compiler joins them."""
    body = source[source.index("kEntries[] = {") + len("kEntries[] = {"):]
    rows, row, depth, joined = [], [], 0, False
    for m in re.finditer(r'"((?:[^"\\]|\\.)*)"|([{},;])', body):
        literal, punct = m.group(1), m.group(2)
        if literal is not None:
            if joined:
                row[-1] += literal
            else:
                row.append(literal)
            joined = True
            continue
        joined = False
        if punct == "{":
            depth += 1
            if depth == 1:
                row = []
        elif punct == "}":
            depth -= 1
            if depth == 0:
                rows.append(row)
            elif depth < 0:
                break
        elif punct == ";" and depth == 0:
            break
    return rows


def plugin_characters(code: str) -> set[int]:
    """The characters of Anvil's own plugins in the language: their translations/<code>.toml (descriptions and
    settings) and their panels' tables (src/texts.cpp)."""
    texts = []
    for file in sorted((ROOT / "plugins").glob(f"*/translations/{code}.toml")):
        texts += tomllib.loads(file.read_text(encoding="utf-8")).get("text", {}).values()
    column = 1 + COLUMNS.index(code)
    for file in sorted((ROOT / "plugins").glob("*/src/texts.cpp")):
        for row in table_rows(file.read_text(encoding="utf-8")):
            if len(row) != 1 + len(COLUMNS):
                raise SystemExit(f"{file}: a row of {len(row)} texts, not {1 + len(COLUMNS)}: {row[:1]}")
            texts.append(row[column])
    return {ord(c) for text in texts for c in text if not latin(ord(c)) and ord(c) >= 0x20}


def whats_new_characters(code: str) -> set[int]:
    """The characters of the language's lines in the whats-new.json of Anvil's own plugins (anvil-overlay's
    holds Anvil's), which the overlay's What's new notice and tab draw."""
    texts = []
    for file in sorted((ROOT / "plugins").glob("*/whats-new.json")):
        for release in json.loads(file.read_text(encoding="utf-8")).get("releases", []):
            texts += release.get("translations", {}).get(code, [])
    return {ord(c) for text in texts for c in text if not latin(ord(c)) and ord(c) >= 0x20}


def rename(font, region: str) -> None:
    family = f"Anvil CJK {region}"
    postscript = f"AnvilCJK{region}-Regular"
    name = font["name"]
    for record in list(name.names):
        if record.nameID in (1, 16):
            record.string = family
        elif record.nameID in (2, 17):
            record.string = "Regular"
        elif record.nameID == 3:
            record.string = f"{postscript};2.005R subset"
        elif record.nameID == 4:
            record.string = f"{family} Regular"
        elif record.nameID == 6:
            record.string = postscript
    name.names = [r for r in name.names if r.nameID in (0, 1, 2, 3, 4, 5, 6, 13, 14, 16, 17)]
    cff = font["CFF "].cff
    cff.fontNames = [postscript]
    top = cff.topDictIndex[0]
    for key in ("FullName", "FamilyName"):
        if hasattr(top, key):
            setattr(top, key, f"{family} Regular" if key == "FullName" else family)
    if hasattr(top, "FDArray"):
        for fd in top.FDArray:
            if hasattr(fd, "FontName"):
                fd.FontName = fd.FontName.replace("SourceHanSans", f"AnvilCJK{region}")


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    ttc = pathlib.Path(sys.argv[1])
    digest = hashlib.sha256(ttc.read_bytes()).hexdigest()
    if digest != TTC_SHA256:
        print(f"{ttc}: SHA-256 {digest}, expected {TTC_SHA256}")
        return 1
    collection = TTCollection(str(ttc), lazy=False)
    for code, index, region, file in FONTS:
        chars = (catalog_characters(code) | plugin_catalog_characters(code) | plugin_characters(code)
                 | whats_new_characters(code))
        font = collection.fonts[index]
        options = subset.Options()
        options.layout_features = []
        options.hinting = False
        options.notdef_outline = True
        options.name_IDs = ["*"]
        options.name_languages = ["*"]
        options.drop_tables += ["VORG", "vhea", "vmtx", "BASE", "GDEF", "GSUB", "GPOS", "meta", "DSIG"]
        subsetter = subset.Subsetter(options)
        subsetter.populate(unicodes=sorted(chars))
        subsetter.subset(font)
        rename(font, region)
        out = OUT / file
        font.save(str(out))
        cmap = font.getBestCmap()
        missing = sorted(c for c in chars if c not in cmap)
        print(f"{file}: {len(chars)} characters, {font['maxp'].numGlyphs} glyphs, {out.stat().st_size} bytes"
              + (f"; not in the face: {' '.join(f'U+{c:04X}' for c in missing)}" if missing else ""))
        collection = TTCollection(str(ttc), lazy=False)  # subsetting changed the face in place
    return 0


if __name__ == "__main__":
    sys.exit(main())
