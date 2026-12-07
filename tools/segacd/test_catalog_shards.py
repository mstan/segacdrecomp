#!/usr/bin/env python3
"""Shared-operation shards keep every catalog's tables and dispatch exactly."""
from __future__ import annotations

from pathlib import Path
import re
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import catalog_shards as shards  # noqa: E402

BODY_X = "  g_cpu.D[0] = 1u;\n"
BODY_Y = "  { uint16_t _fv = 2u;\n    g_cpu.SR &= ~(0x0Fu); }\n"
BODY_Z = "  ctx->charge=12; g_cpu.PC=0x000204u;\n"


def write(path: Path, text: str) -> None:
    path.write_bytes(text.encode("utf-8"))


def read(path: Path) -> str:
    return path.read_bytes().decode("utf-8")


def write_catalog(root: Path, prefix: str, functions: dict[int, str], extra: list[tuple[int, str]] = ()) -> Path:
    directory = root / prefix
    directory.mkdir()
    write(directory / f"{prefix}.h",
          f'#pragma once\n#include "m68k_step.h"\nextern M68kStepModule {prefix}_module;\n'
          f"int {prefix}_bind_image(const uint8_t *,size_t);\n")
    items = sorted(functions.items())
    for part in range(shards.PARTS):
        write(directory / f"{prefix}_part{part:02d}.c", shards.PART_PRELUDE + "".join(
            f"void {prefix}_at_{pc:06X}(M68kStepContext *ctx){{\n{body}}}\n"
            for index, (pc, body) in enumerate(items) if index % shards.PARTS == part))
    rows = sorted([(pc, f"{prefix}_at_{pc:06X}") for pc, _ in items] + list(extra))
    write(directory / f"{prefix}_module.c",
          "/* Generated module; always validate current instruction bytes. */\n"
          f'#include "{prefix}.h"\n' +
          "".join(f"extern void {prefix}_at_{pc:06X}(M68kStepContext *);\n" for pc, _ in items) +
          f"static M68kStepEntry {prefix}_entries[]={{\n" +
          "".join(f" {{0x{pc:06X}u,{{0}},1,{4 + n},{symbol}}},\n" for n, (pc, symbol) in enumerate(rows)) +
          "};\n"
          f"int {prefix}_bind_image(const uint8_t *bytes,size_t size){{\n return bytes&&size==512u;\n}}\n"
          f'M68kStepModule {prefix}_module={{"{prefix}",0x000000u,512u,0x0u,NULL,{len(rows)}}};\n')
    return directory


class CatalogShardTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="segacd-shards-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.a = write_catalog(self.root, "fix_a", {0x100: BODY_X, 0x102: BODY_Y}, [(0x104, "m68k_step_illegal")])
        self.b = write_catalog(self.root, "fix_b", {0x100: BODY_X, 0x200: BODY_Z})
        self.catalogs = [("MAIN", self.a, "fix_a"), ("SUB", self.b, "fix_b")]
        self.output = self.root / "out"

    def run_shards(self):
        return shards.shard(self.catalogs, self.output, target=64 * 1024)

    def tables(self) -> str:
        return "".join(read(p) for p in sorted(self.output.glob("segacd_tables_*.c")))

    def test_identical_bodies_are_defined_once_and_every_table_is_kept(self):
        result = self.run_shards()
        self.assertEqual(result["generated_functions"], 4)
        self.assertEqual(result["shared_operations"], 3)
        self.assertEqual(result["entries"], 5)
        ops = "".join(read(p) for p in self.output.glob("segacd_ops_*.c"))
        self.assertEqual(ops.count(BODY_X), 1)
        for body in (BODY_X, BODY_Y, BODY_Z):
            self.assertIn(f"void {shards.op_name(body)}(M68kStepContext *ctx){{\n{body}}}\n", ops)
        tables = self.tables()
        self.assertIn(f"{{0x000100u,{{0}},1,4,{shards.op_name(BODY_X)}}}", tables)
        self.assertIn("{0x000104u,{0},1,6,m68k_step_illegal}", tables)
        self.assertEqual(tables.count(f"extern void {shards.op_name(BODY_X)}(M68kStepContext *);"), 1)

    def test_tables_round_trip_to_the_generated_modules(self):
        self.run_shards()
        tables = self.tables()
        for directory, prefix in ((self.a, "fix_a"), (self.b, "fix_b")):
            original = read(directory / f"{prefix}_module.c")
            table = original[original.index(f"static M68kStepEntry {prefix}_entries"):]
            start = tables.index(f"static M68kStepEntry {prefix}_entries")
            # Mapping each shared name back to the catalog's own symbol at that
            # PC restores the generated table, bind function and module exactly.
            restored = re.sub(r"\{0x([0-9A-F]{6})u,\{0\},(\d+),(\d+),segacd_op_[0-9a-f]{16}\}",
                              lambda m: f"{{0x{m.group(1)}u,{{0}},{m.group(2)},{m.group(3)},{prefix}_at_{m.group(1)}}}",
                              tables[start:])
            self.assertTrue(restored.startswith(table), prefix)

    def test_named_catalogs_keep_every_operation_name(self):
        result = shards.shard(self.catalogs, self.output, target=64 * 1024, named=frozenset({"fix_b"}))
        self.assertEqual(result["named_catalogs"], ["fix_b"])
        self.assertEqual(result["named_operations"], 2)
        ops = "".join(read(p) for p in self.output.glob("segacd_ops_*.c"))
        for pc, body in ((0x100, BODY_X), (0x200, BODY_Z)):
            name = shards.op_name(body)
            # The name is defined beside its operation, as an alias of it.
            self.assertIn(f"void {name}(M68kStepContext *ctx){{\n{body}}}\n"
                          f"SEGACD_NAMED_OPERATION(fix_b_at_{pc:06X}, {name})\n", ops)
        self.assertEqual(ops.count(shards.NAMED_ALIAS), 1)
        self.assertNotIn("fix_a_at_", ops)
        tables = self.tables()
        self.assertNotIn("fix_b_at_", tables)
        # The tables still name the shared operations directly.
        self.assertIn(f"{{0x000200u,{{0}},1,5,{shards.op_name(BODY_Z)}}}", tables)
        # Changing the named set changes the output identity.
        self.assertFalse(self.run_shards()["reused"])
        ops = "".join(read(p) for p in self.output.glob("segacd_ops_*.c"))
        self.assertNotIn("SEGACD_NAMED_OPERATION", ops)

    def test_engine_fixed_catalogs_are_named_by_default(self):
        self.assertEqual(shards.NAMED_CATALOGS, {"segacd_bios", "segacd_main_ram", "segacd_sub",
                                                 "segacd_boot_main", "segacd_boot_sub", "segacd_sub_patch"})

    def test_unchanged_inputs_are_reused_and_a_change_rewrites(self):
        first = self.run_shards()
        self.assertFalse(first["reused"])
        again = self.run_shards()
        self.assertTrue(again["reused"])
        path = self.b / "fix_b_part01.c"
        write(path, read(path).replace("0x000204u", "0x000206u"))
        changed = self.run_shards()
        self.assertFalse(changed["reused"])
        self.assertEqual(changed["shared_operations"], 3)
        listed = read(self.output / "native_catalog_sources.cmake")
        units = list(self.output.glob("segacd_*.c"))
        self.assertTrue(units)
        for unit in units:
            self.assertIn(unit.name, listed)

    def test_unknown_or_unshareable_text_is_refused(self):
        path = self.a / "fix_a_part00.c"
        original = read(path)
        write(path, original + "int stray;\n")
        with self.assertRaisesRegex(shards.ShardError, "unsupported text"):
            self.run_shards()
        write(path, original.replace(BODY_X, '  puts("x");\n'))
        with self.assertRaisesRegex(shards.ShardError, "cannot be shared"):
            self.run_shards()

    def test_undefined_operation_is_refused(self):
        path = self.b / "fix_b_module.c"
        write(path, read(path).replace(",fix_b_at_000200}", ",fix_b_at_000300}"))
        with self.assertRaisesRegex(shards.ShardError, "undefined operation"):
            self.run_shards()


if __name__ == "__main__":
    unittest.main()
