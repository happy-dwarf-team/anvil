"""Writes anvil-game's value reads from plugins/anvil-game/values.toml, or checks them.

Usage: python -X utf8 -I tools/game-values.py [--write] [--root <checkout>]

A value read is a number anvil-game takes from a country or a province: one 4-byte fixed point (x 1000) at
the offset a getter's bytes give, its symbol in symbols.toml. values.toml lists them, one row per value in the
order of its bit. From the table this writes:

- include/anvil/anvil_game.h: the ANVIL_GAME_VALUE_* and ANVIL_GAME_PROVINCE_VALUE_* bits, and the value
  fields at the end of AnvilGameCountry and AnvilGameProvince, with the trailing comments of each struct
  aligned again;
- sdk/rust/anvil-sdk/src/world.rs: the value fields of Country and Province, and the lines that fill them;
- plugins/anvil-game/src/values.inc: the list the plugin's layout, symbol mapping and reader expand, and the
  tests' fake world.

Without --write it changes nothing and exits 1, with a diff, when any of them differs from what the table
gives (CTest anvil_game_values). Either way it first checks the table: the names, each symbol and its value in
symbols.toml, and that the values already in the header keep their bits and their place (append-only).
"""
import argparse
import difflib
import re
import sys
import tomllib
from dataclasses import dataclass
from pathlib import Path

HEADER = Path("include/anvil/anvil_game.h")
RUST = Path("sdk/rust/anvil-sdk/src/world.rs")
TABLE = Path("plugins/anvil-game/values.toml")
SYMBOLS = Path("plugins/anvil-game/symbols.toml")
INCLUDE = Path("plugins/anvil-game/src/values.inc")

# rustfmt's defaults (max_width 100, fn_call_width 60): a call whose arguments are wider goes one per line.
RUST_WIDTH = 100
RUST_CALL_WIDTH = 60
NAME = re.compile(r"[a-z][a-z0-9_]*\Z")
BIT = re.compile(r"[A-Z][A-Z0-9_]*\Z")


@dataclass(frozen=True)
class Kind:
    key: str  # the table's array
    c_struct: str
    define: str  # the bits' prefix
    rust_struct: str
    macro: str  # values.inc's X-macro


KINDS = (
    Kind("country", "AnvilGameCountry", "ANVIL_GAME_VALUE_", "Country", "ANVIL_GAME_COUNTRY_VALUE"),
    Kind("province", "AnvilGameProvince", "ANVIL_GAME_PROVINCE_VALUE_", "Province", "ANVIL_GAME_PROVINCE_VALUE"),
)


class TableError(Exception):
    pass


@dataclass(frozen=True)
class Row:
    name: str
    bit: str
    symbol: str
    offset: int
    c_doc: tuple
    rust_doc: tuple


def load_rows(root):
    """The table's rows by kind, each checked against symbols.toml."""
    table = tomllib.loads((root / TABLE).read_text(encoding="utf-8"))
    symbols = tomllib.loads((root / SYMBOLS).read_text(encoding="utf-8")).get("symbol", {})
    unknown = set(table) - {k.key for k in KINDS}
    if unknown:
        raise TableError(f"{TABLE}: unknown table(s) {', '.join(sorted(unknown))}")
    rows = {}
    for kind in KINDS:
        out = []
        for i, raw in enumerate(table.get(kind.key, [])):
            where = f"{TABLE}: {kind.key} row {i + 1}"
            extra = set(raw) - {"name", "bit", "symbol", "c_doc", "rust_doc"}
            if extra:
                raise TableError(f"{where}: unknown key(s) {', '.join(sorted(extra))}")
            for key in ("name", "bit", "symbol", "c_doc", "rust_doc"):
                if key not in raw:
                    raise TableError(f"{where}: no {key}")
            name, bit, symbol = raw["name"], raw["bit"], raw["symbol"]
            if not NAME.match(name) or not BIT.match(bit):
                raise TableError(f"{where}: name {name!r} must be snake_case and bit {bit!r} UPPER_CASE")
            for key in ("c_doc", "rust_doc"):
                doc = raw[key]
                if not isinstance(doc, list) or not doc or not all(isinstance(s, str) and s for s in doc):
                    raise TableError(f"{where}: {key} must be a list of non-empty lines")
                if any("*/" in s or "\n" in s for s in doc):
                    raise TableError(f"{where}: {key} must not hold '*/' or a line break")
            entry = symbols.get(symbol)
            if entry is None:
                raise TableError(f"{where}: {symbol} is not in {SYMBOLS}")
            value = entry.get("values", {}).get(name)
            if value is None or "is" not in value:
                raise TableError(
                    f"{where}: {SYMBOLS} [symbol.{symbol}] needs values.{name} with `is`, the offset in every build"
                )
            if value.get("size") != 4:
                raise TableError(f"{where}: values.{name} of {symbol} must be 4 bytes: the offset is a 32-bit field")
            out.append(Row(name, bit, symbol, value["is"], tuple(raw["c_doc"]), tuple(raw["rust_doc"])))
        if len(out) > 32:
            raise TableError(f"{TABLE}: {kind.key} has {len(out)} rows; its bits are a uint32_t")
        for what in ("name", "bit"):
            seen = [getattr(r, what) for r in out]
            twice = sorted({s for s in seen if seen.count(s) > 1})
            if twice:
                raise TableError(f"{TABLE}: {kind.key} has the {what} {', '.join(twice)} twice")
        rows[kind] = out
    return rows


def append_only(kind, what, existing, generated):
    """The values a file has must stay first, in their order: a struct and its bits only grow (API 2)."""
    if generated[: len(existing)] != existing:
        raise TableError(
            f"{kind.key}: the {what} would change from {existing} to {generated[: len(existing)]}; rows of "
            f"{TABLE} are only appended (API 2), so a value keeps its place and its bit"
        )


# --- include/anvil/anvil_game.h -------------------------------------------------------------------------------

DECL = re.compile(r"^(\s+[^/]*?;)\s+(/\*.*)$")


def align_comments(body):
    """Aligns the trailing comments of a struct's fields one space after its longest commented field, and the
    lines that continue such a comment one column further, as the header writes them."""
    items = []
    i = 0
    while i < len(body):
        m = DECL.match(body[i])
        if not m:
            items.append(("plain", body[i]))
            i += 1
            continue
        decl, comment = m.group(1), m.group(2)
        rest = []
        closed = "*/" in comment
        i += 1
        while not closed and i < len(body):
            rest.append(body[i].lstrip())
            closed = "*/" in body[i]
            i += 1
        items.append(("field", decl, comment, rest))
    width = max((len(it[1]) for it in items if it[0] == "field"), default=0)
    out = []
    for it in items:
        if it[0] == "plain":
            out.append(it[1])
            continue
        _, decl, comment, rest = it
        out.append(decl.ljust(width) + " " + comment)
        out.extend(" " * (width + 2) + line for line in rest)
    return out


def c_field(row):
    first = f"    int32_t {row.name}; /* {row.c_doc[0]}"
    if len(row.c_doc) == 1:
        return [first + " */"]
    lines = [first] + [f"     * {s}" for s in row.c_doc[1:]]
    lines[-1] += " */"
    return lines


def header_text(text, rows):
    lines = text.split("\n")
    for kind in KINDS:
        table = rows[kind]
        # The bits: the one run of the kind's defines.
        define = re.compile(rf"^#define {re.escape(kind.define)}([A-Z0-9_]+) 0x([0-9a-f]+)u$")
        at = [i for i, line in enumerate(lines) if define.match(line)]
        if not at or at != list(range(at[0], at[-1] + 1)):
            raise TableError(f"{HEADER}: the {kind.define}* bits are not one run of lines")
        existing = [(define.match(lines[i]).group(1), int(define.match(lines[i]).group(2), 16)) for i in at]
        generated = [(r.bit, 1 << n) for n, r in enumerate(table)]
        append_only(kind, "bits", existing, generated)
        lines[at[0] : at[-1] + 1] = [f"#define {kind.define}{r.bit} 0x{1 << n:x}u" for n, r in enumerate(table)]
        # The struct: its value fields are the ones after `uint32_t values;`, up to its end.
        try:
            start = lines.index(f"typedef struct {kind.c_struct} {{")
            end = lines.index(f"}} {kind.c_struct};", start)
        except ValueError:
            raise TableError(f"{HEADER}: no struct {kind.c_struct}") from None
        values = next((i for i in range(start + 1, end) if re.match(r"\s+uint32_t values;", lines[i])), None)
        if values is None:
            raise TableError(f"{HEADER}: {kind.c_struct} has no `uint32_t values;`")
        existing = re.findall(r"(?m)^\s+int32_t (\w+);", "\n".join(lines[values + 1 : end]))
        append_only(kind, f"fields of {kind.c_struct}", existing, [r.name for r in table])
        fields = [line for r in table for line in c_field(r)]
        lines[start + 1 : end] = align_comments(lines[start + 1 : values + 1] + fields)
    return "\n".join(lines)


# --- sdk/rust/anvil-sdk/src/world.rs ----------------------------------------------------------------------------


def rust_fill(kind, row):
    bit = f"{kind.define}{row.bit}"
    args = f"raw.{row.name}, v, {bit}"
    line = f"            {row.name}: known({args}),"
    if len(args) <= RUST_CALL_WIDTH and len(line) <= RUST_WIDTH:
        return [line]
    return [f"            {row.name}: known(", f"                raw.{row.name},", "                v,",
            f"                {bit},", "            ),"]


def rust_text(text, rows):
    lines = text.split("\n")
    for kind in KINDS:
        table = rows[kind]
        names = [r.name for r in table]
        # The struct's value fields, with their doc comments, are the last fields.
        try:
            start = lines.index(f"pub struct {kind.rust_struct} {{")
            end = lines.index("}", start)
        except ValueError:
            raise TableError(f"{RUST}: no struct {kind.rust_struct}") from None
        field = re.compile(r"^    pub (\w+): Option<Milli>,$")
        first = next((i for i in range(start + 1, end) if names and lines[i] == f"    pub {names[0]}: Option<Milli>,"),
                     None)
        if first is None:
            first = end
        else:
            while lines[first - 1].startswith("    ///"):
                first -= 1
        existing = [m.group(1) for line in lines[first:end] if (m := field.match(line))]
        append_only(kind, f"fields of {kind.rust_struct}", existing, names)
        lines[first:end] = [line for r in table
                            for line in [f"    /// {s}" for s in r.rust_doc] + [f"    pub {r.name}: Option<Milli>,"]]
        # The lines that fill it: from its first value to the end of `Ok(<struct> {`.
        try:
            ok = lines.index(f"        Ok({kind.rust_struct} {{")
            close = lines.index("        })", ok)
        except ValueError:
            raise TableError(f"{RUST}: no `Ok({kind.rust_struct} {{` in a function") from None
        fill = next((i for i in range(ok + 1, close) if names and lines[i].startswith(f"            {names[0]}:")),
                    close)
        existing = re.findall(r"(?m)^            (\w+):", "\n".join(lines[fill:close]))
        append_only(kind, f"values that fill {kind.rust_struct}", existing, names)
        lines[fill:close] = [line for r in table for line in rust_fill(kind, r)]
    return "\n".join(lines)


# --- plugins/anvil-game/src/values.inc --------------------------------------------------------------------------


def include_text(rows, newline):
    out = [
        "// Generated by tools/game-values.py from plugins/anvil-game/values.toml: change the table and run",
        "// `python -X utf8 -I tools/game-values.py --write`, not this file.",
        "//",
        "// anvil-game's value reads, as X-macros expanded only where they are defined:",
        "//   ANVIL_GAME_COUNTRY_VALUE(field, bit, symbol, offset)",
        "//   ANVIL_GAME_PROVINCE_VALUE(field, bit, symbol, offset)",
        "// `field` names the field of AnvilGameCountry or AnvilGameProvince, the layout's offset and the value of",
        "// `symbol` (symbols.toml) that holds it; `bit` is its ANVIL_GAME_*VALUE_* bit; `offset` is that value's",
        "// `is`, the same in every build, for the tests' fake world. No include guard: it is included once per use.",
    ]
    for kind in KINDS:
        out.append(f"#ifdef {kind.macro}")
        out += [f"{kind.macro}({r.name}, {kind.define}{r.bit}, {r.symbol}, 0x{r.offset:X})" for r in rows[kind]]
        out.append("#endif")
    return newline.join(out) + newline


# --- main ---------------------------------------------------------------------------------------------------


def read(path):
    data = path.read_bytes().decode("utf-8")
    newline = "\r\n" if "\r\n" in data else "\n"
    return data.replace("\r\n", "\n"), newline


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--write", action="store_true", help="write the files instead of checking them")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent,
                        help="the checkout (default: this tool's)")
    args = parser.parse_args(argv)
    root = args.root
    try:
        rows = load_rows(root)
        header, header_nl = read(root / HEADER)
        rust, rust_nl = read(root / RUST)
        inc_path = root / INCLUDE
        inc, inc_nl = read(inc_path) if inc_path.exists() else ("", header_nl)
        wanted = {
            HEADER: (header, header_text(header, rows), header_nl),
            RUST: (rust, rust_text(rust, rows), rust_nl),
            INCLUDE: (inc, include_text(rows, "\n"), inc_nl),
        }
    except (TableError, tomllib.TOMLDecodeError, OSError) as e:
        print(f"game-values: {e}", file=sys.stderr)
        return 2
    stale = [path for path, (now, new, _) in wanted.items() if now != new]
    if args.write:
        for path in stale:
            _, new, newline = wanted[path]
            (root / path).write_bytes(new.replace("\n", newline).encode("utf-8"))
            print(f"game-values: wrote {path.as_posix()}")
        if not stale:
            print("game-values: up to date")
        return 0
    for path in stale:
        now, new, _ = wanted[path]
        sys.stdout.writelines(difflib.unified_diff(now.splitlines(True), new.splitlines(True),
                                                   f"a/{path.as_posix()}", f"b/{path.as_posix()}"))
    if stale:
        print(f"game-values: {len(stale)} file(s) differ from {TABLE.as_posix()}: run "
              "`python -X utf8 -I tools/game-values.py --write` and commit them", file=sys.stderr)
        return 1
    print(f"game-values: {sum(len(r) for r in rows.values())} values, the header, world.rs and values.inc "
          "match the table")
    return 0


if __name__ == "__main__":
    sys.exit(main())
