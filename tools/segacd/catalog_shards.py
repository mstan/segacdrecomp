#!/usr/bin/env python3
"""Share identical generated MC68000 operations and cut compile units by size.

The input is the ordered MAIN/SUB catalog list (ROLE|directory|prefix) that the
generator wrote, one catalog per directory: <prefix>.h, <prefix>_module.c and
<prefix>_part00.c .. _part31.c. The output is a set of compile units:

* operation shards: every distinct operation body exactly once. An operation
  is named by the SHA-256 of its exact body text. The text is unchanged and is
  compiled in the same translation-unit context (m68k_step_bind.h only), so a
  shared definition is the same function every original definition was.
* table units: every catalog's own entry table, bind function and module object,
  byte-for-byte as generated except that each entry names the shared operation.

Nothing about dispatch changes: every catalog keeps its module object, its entry
order, its guard words (still copied from the bound image at bind time), its
cycles and its word counts, and the runtime keeps its module order and
first-match lookup. Builtin entries (m68k_step_illegal/unimplemented) are kept.

The engine's fixed catalogs (BIOS, Main RAM, Sub program, boot programs and
the Sub patch) also keep every <prefix>_at_<PC> name linkable, because titles
may call those by name (for example a guarded service that falls back to the
original boot operation). Each name is an alias of its shared operation, defined
beside it, so it is the same function and adds no code to compile. Toolchains
without aliases (MSVC, Apple) get a one-call function instead. Catalogs found at
run time are reached only through their tables.

Units are cut by content, not by catalog: operations are sorted by name and a
unit ends at a content-defined boundary between a minimum and maximum size, so
adding or removing bodies changes only the units that hold them. Files are only
rewritten when their bytes change, which keeps incremental builds incremental.
Any text outside the generator's known format is refused.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import sys

SCHEMA = "SegaCDNativeShards1"
IDENT = r"[A-Za-z_][A-Za-z_0-9]*"
PARTS = 32
PART_PRELUDE = '/* Generated native MC68000 operations; no input image embedded. */\n#include "m68k_step_bind.h"\n'
FUNCTION = re.compile(r"^void (" + IDENT + r")\(M68kStepContext \*ctx\)\{\n(.*?)^\}\n", re.M | re.S)
UNSAFE = re.compile(r'''["'#]|\b(?:static|extern|asm|__asm__|__func__|__FUNCTION__|__FILE__|__LINE__|'''
                    r'''__COUNTER__|__DATE__|__TIME__|goto)\b|__builtin_''')
COMMENTS = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)
ENTRY = re.compile(r" \{0x([0-9A-Fa-f]+)u,\{0\},(\d+),(\d+),(" + IDENT + r")\},")
BUILTINS = frozenset({"m68k_step_illegal", "m68k_step_unimplemented"})
OP_PREFIX = "segacd_op_"
OP_HEX = 16
DEFAULT_TARGET = 4 * 1024 * 1024
# Catalogs whose per-PC operation names stay linkable (see the module comment).
NAMED_ALIAS = ("#if defined(__GNUC__) && !defined(_MSC_VER) && !defined(__APPLE__)\n"
               "#define SEGACD_NAMED_OPERATION(name, op) "
               "void name(M68kStepContext *ctx) __attribute__((alias(#op)));\n"
               "#else\n"
               "#define SEGACD_NAMED_OPERATION(name, op) void name(M68kStepContext *ctx){op(ctx);}\n"
               "#endif\n")
NAMED_CATALOGS = frozenset({"segacd_bios", "segacd_main_ram", "segacd_sub",
                            "segacd_boot_main", "segacd_boot_sub", "segacd_sub_patch"})


class ShardError(ValueError):
    pass


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def read_text(path: Path) -> str:
    try:
        return path.read_bytes().decode("utf-8")
    except (OSError, UnicodeError) as error:
        raise ShardError(f"cannot read generated source {path}: {error}") from error


def parse_catalog_list(text: str) -> list[tuple[str, Path, str]]:
    rows = []
    for number, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        fields = line.split("|")
        if len(fields) != 3:
            raise ShardError(f"catalog list line {number}: expected ROLE|directory|prefix")
        role, directory, prefix = fields
        if role == "Z80":
            continue
        if role not in ("MAIN", "SUB") or not re.fullmatch(IDENT, prefix):
            raise ShardError(f"catalog list line {number}: invalid role or prefix")
        rows.append((role, Path(directory), prefix))
    if not rows:
        raise ShardError("catalog list has no MAIN or SUB catalogs")
    prefixes = [prefix for _, _, prefix in rows]
    if len(set(prefixes)) != len(prefixes):
        raise ShardError("catalog list repeats a prefix")
    return rows


def operations(text: str, prefix: str, path: Path) -> dict[str, str]:
    """Return symbol -> exact body text for one generated part file."""
    if not text.startswith(PART_PRELUDE):
        raise ShardError(f"unsupported operation unit prelude: {path}")
    result = {}
    position = len(PART_PRELUDE)
    symbol_re = re.compile(re.escape(prefix) + r"_at_[0-9A-F]{6}")
    while position < len(text):
        match = FUNCTION.match(text, position)
        if not match:
            raise ShardError(f"unsupported text in operation unit {path} at byte {position}")
        symbol, body = match.groups()
        if not symbol_re.fullmatch(symbol) or symbol in result:
            raise ShardError(f"unexpected or repeated operation {symbol} in {path}")
        if UNSAFE.search(COMMENTS.sub("", body)):
            # Location, storage or preprocessor identity would differ once the
            # body moves; the generator never emits these, so refuse.
            raise ShardError(f"operation {symbol} has a body that cannot be shared")
        result[symbol] = body
        position = match.end()
    return result


def op_name(body: str) -> str:
    return OP_PREFIX + sha256_bytes(body.encode("utf-8"))[:OP_HEX]


def header_declarations(text: str, prefix: str, path: Path) -> str:
    expected = ("#pragma once\n#include \"m68k_step.h\"\n"
                f"extern M68kStepModule {prefix}_module;\n"
                f"int {prefix}_bind_image(const uint8_t *,size_t);\n")
    if text != expected:
        raise ShardError(f"unsupported generated catalog header: {path}")
    return expected.split("\n", 2)[2]


def table_unit(text: str, prefix: str, path: Path, aliases: dict[str, str]) -> tuple[str, set[str], int]:
    """Rewrite one generated module: same table, shared operation names."""
    head = ("/* Generated module; always validate current instruction bytes. */\n"
            f'#include "{prefix}.h"\n')
    if not text.startswith(head):
        raise ShardError(f"unsupported generated module prelude: {path}")
    lines = text[len(head):].split("\n")
    index = 0
    declared = set()
    extern = re.compile(r"extern void (" + re.escape(prefix) + r"_at_[0-9A-F]{6})\(M68kStepContext \*\);")
    while index < len(lines) and (match := extern.fullmatch(lines[index])):
        declared.add(match.group(1))
        index += 1
    if index >= len(lines) or lines[index] != f"static M68kStepEntry {prefix}_entries[]={{":
        raise ShardError(f"unsupported generated entry table: {path}")
    out = [lines[index]]
    index += 1
    used = set()
    count = 0
    previous = -1
    while index < len(lines) and lines[index] != "};":
        match = ENTRY.fullmatch(lines[index])
        if not match:
            raise ShardError(f"unsupported generated descriptor in {path}: {lines[index][:120]}")
        pc, symbol = int(match.group(1), 16), match.group(4)
        if pc <= previous:
            raise ShardError(f"descriptor order changed in {path}")
        previous = pc
        if symbol in BUILTINS:
            target = symbol
        elif symbol in declared and symbol in aliases:
            target = aliases[symbol]
            used.add(target)
        else:
            raise ShardError(f"descriptor names an undefined operation {symbol} in {path}")
        out.append(f" {{0x{match.group(1)}u,{{0}},{match.group(2)},{match.group(3)},{target}}},")
        count += 1
        index += 1
    if index >= len(lines):
        raise ShardError(f"unterminated entry table in {path}")
    tail = "\n".join(lines[index:])
    if (re.search(re.escape(prefix) + r"_at_", tail) or f"int {prefix}_bind_image(" not in tail or
            f"M68kStepModule {prefix}_module=" not in tail or "#" in tail):
        raise ShardError(f"unsupported generated module tail: {path}")
    if not count or f",{count}}};" not in tail:
        raise ShardError(f"module entry count differs from its table: {path}")
    return "\n".join(out) + "\n" + tail, used, count


def boundary(name: str, modulus: int) -> bool:
    return int(name[-8:], 16) % modulus == 0


def write_if_changed(path: Path, text: str) -> bool:
    data = text.encode("utf-8")
    try:
        if path.stat().st_size == len(data) and path.read_bytes() == data:
            return False
    except FileNotFoundError:
        pass
    temporary = path.with_name(path.name + ".tmp")
    temporary.write_bytes(data)
    os.replace(temporary, path)
    return True


def tool_identity() -> str:
    return sha256_bytes(Path(__file__).read_bytes())


def input_identity(catalogs: list[tuple[str, Path, str]], digests: dict[str, str], target: int,
                   named: frozenset[str] = NAMED_CATALOGS) -> str:
    """Identity of everything the output depends on: this tool, the target size,
    the named catalogs, the ordered catalog list and each generated source
    file's SHA-256."""
    digest = hashlib.sha256()
    digest.update(f"{SCHEMA}\n{tool_identity()}\n{target}\n{','.join(sorted(named))}\n".encode())
    for role, directory, prefix in catalogs:
        digest.update(f"{role}|{prefix}\n".encode())
        for name in [f"{prefix}.h", f"{prefix}_module.c"] + [f"{prefix}_part{n:02d}.c" for n in range(PARTS)]:
            digest.update(f"{name}={digests[str(directory / name)]}\n".encode())
    return digest.hexdigest()


def file_digests(catalogs: list[tuple[str, Path, str]]) -> dict[str, str]:
    result = {}
    for _, directory, prefix in catalogs:
        for name in [f"{prefix}.h", f"{prefix}_module.c"] + [f"{prefix}_part{n:02d}.c" for n in range(PARTS)]:
            path = directory / name
            result[str(path)] = sha256_bytes(path.read_bytes())
    return result


def up_to_date(output: Path, identity: str) -> dict | None:
    manifest_path = output / "native-shards.json"
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None
    if manifest.get("schema") != SCHEMA or manifest.get("input_identity") != identity:
        return None
    for name, record in manifest.get("outputs", {}).items():
        try:
            stat = (output / name).stat()
        except OSError:
            return None
        if stat.st_size != record["bytes"] or stat.st_mtime_ns != record["mtime_ns"]:
            return None
    return manifest


def shard(catalogs: list[tuple[str, Path, str]], output: Path, *, target: int = DEFAULT_TARGET,
          digests: dict[str, str] | None = None, named: frozenset[str] = NAMED_CATALOGS) -> dict:
    if target < 64 * 1024:
        raise ShardError("unit size target must be at least 64 KiB")
    named = frozenset(named)
    output.mkdir(parents=True, exist_ok=True)
    identity = input_identity(catalogs, digests or file_digests(catalogs), target, named)
    current = up_to_date(output, identity)
    if current is not None:
        current["reused"] = True
        return current
    minimum, maximum = target // 2, target * 2
    bodies: dict[str, str] = {}
    function_count = function_bytes = entry_count = named_count = 0
    names_of: dict[str, list[str]] = {}
    tables: list[tuple[str, str]] = []
    unit_text: list[str] = []
    unit_used: set[str] = set()
    unit_first = None
    unit_size = 0
    table_modulus = 4

    def flush_tables():
        nonlocal unit_text, unit_used, unit_first, unit_size
        if not unit_text:
            return
        name = f"segacd_tables_{unit_first}.c"
        text = ('/* Generated catalog entry tables; operations are shared by exact body text. */\n'
                '#include "m68k_step.h"\n' +
                "".join(f"extern void {op}(M68kStepContext *);\n" for op in sorted(unit_used)) +
                "".join(unit_text))
        tables.append((name, text))
        unit_text, unit_used, unit_first, unit_size = [], set(), None, 0

    for role, directory, prefix in catalogs:
        aliases = {}
        for part in range(PARTS):
            path = directory / f"{prefix}_part{part:02d}.c"
            for symbol, body in operations(read_text(path), prefix, path).items():
                name = op_name(body)
                known = bodies.setdefault(name, body)
                if known != body:
                    raise ShardError(f"operation name collision at {name}; widen OP_HEX")
                aliases[symbol] = name
                function_count += 1
                function_bytes += len(body)
        header = header_declarations(read_text(directory / f"{prefix}.h"), prefix, directory / f"{prefix}.h")
        module_path = directory / f"{prefix}_module.c"
        table, used, count = table_unit(read_text(module_path), prefix, module_path, aliases)
        entry_count += count
        text = f"/* {role} {prefix} */\n{header}{table}"
        if prefix in named:
            # Callers outside the dispatch tables keep the generated name.
            for symbol, op in aliases.items():
                names_of.setdefault(op, []).append(symbol)
            named_count += len(aliases)
        if unit_text and unit_size + len(text) > maximum:
            flush_tables()
        if unit_first is None:
            unit_first = prefix
        unit_text.append(text)
        unit_used |= used
        unit_size += len(text)
        if unit_size >= minimum and boundary(sha256_bytes(prefix.encode()), table_modulus):
            flush_tables()
    flush_tables()

    names = sorted(bodies)
    average = sum(len(bodies[n]) for n in names) // max(1, len(names)) + 64
    modulus = max(1, (target - minimum) // max(1, average))
    units: list[tuple[str, str]] = []
    chunk: list[str] = []
    size = 0
    for name in names:
        text = f"void {name}(M68kStepContext *ctx){{\n{bodies[name]}}}\n" + "".join(
            f"SEGACD_NAMED_OPERATION({symbol}, {name})\n" for symbol in sorted(names_of.get(name, ())))
        if chunk and size + len(text) > maximum:
            units.append((chunk[0], "".join(chunk[1:])))
            chunk, size = [], 0
        if not chunk:
            chunk = [name]
        chunk.append(text)
        size += len(text)
        if size >= minimum and boundary(name, modulus):
            units.append((chunk[0], "".join(chunk[1:])))
            chunk, size = [], 0
    if chunk:
        units.append((chunk[0], "".join(chunk[1:])))
    operation_units = [(f"segacd_ops_{first[len(OP_PREFIX):]}.c", PART_PRELUDE.replace(
        "Generated native MC68000 operations", "Generated shared native MC68000 operations") +
        (NAMED_ALIAS if "SEGACD_NAMED_OPERATION(" in text else "") + text)
        for first, text in units]

    written = 0
    outputs = {}
    for name, text in operation_units + tables:
        written += write_if_changed(output / name, text)
    keep = {name for name, _ in operation_units + tables}
    for stale in output.glob("segacd_*.c"):
        if stale.name not in keep:
            stale.unlink()
    sources = output / "native_catalog_sources.cmake"
    write_if_changed(sources, "# Generated by tools/segacd/catalog_shards.py\nset(SEGACD_NATIVE_SHARD_SOURCES\n" +
                     "".join(f'  "${{CMAKE_CURRENT_LIST_DIR}}/{name}"\n' for name in sorted(keep)) + ")\n")
    for name in sorted(keep) + [sources.name]:
        stat = (output / name).stat()
        outputs[name] = {"bytes": stat.st_size, "mtime_ns": stat.st_mtime_ns}
    unique_bytes = sum(len(bodies[n]) for n in names)
    manifest = {
        "schema": SCHEMA, "input_identity": identity, "target_bytes": target,
        "catalogs": len(catalogs), "entries": entry_count,
        "generated_functions": function_count, "generated_function_bytes": function_bytes,
        "shared_operations": len(names), "shared_operation_bytes": unique_bytes,
        "duplicate_function_rate": round(1 - len(names) / max(1, function_count), 6),
        "operation_units": len(operation_units), "table_units": len(tables),
        "named_catalogs": sorted(named & {prefix for _, _, prefix in catalogs}), "named_operations": named_count,
        "units_rewritten": written, "outputs": outputs,
        "equivalence": "exact operation body text in one m68k_step_bind.h context; tables, order and guards unchanged",
    }
    (output / "native-shards.json").write_text(json.dumps(manifest, indent=1) + "\n", encoding="utf-8")
    manifest["reused"] = False
    return manifest


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--catalog-list", required=True, type=Path, action="append",
                        help="ROLE|directory|prefix list; repeat in dispatch order")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--target-bytes", type=int, default=DEFAULT_TARGET)
    args = parser.parse_args(argv)
    try:
        catalogs = []
        for path in args.catalog_list:
            catalogs += parse_catalog_list(path.read_text(encoding="utf-8"))
        result = shard(catalogs, args.output, target=args.target_bytes)
    except (OSError, ShardError) as error:
        print(f"catalog shards: {error}", file=sys.stderr)
        return 1
    print(json.dumps({k: v for k, v in result.items() if k != "outputs"}, indent=1))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
