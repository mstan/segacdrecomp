"""Native module identity: folding, entries, content keys, reuse, seed folding.

usage: native_modules_test.py <segacd_native_recompiler>
"""
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "segacd"))
import fold_seeds
import native_modules

GENERATOR = Path(sys.argv.pop(1)).resolve(strict=True)
# NOP; NOP; RTS / BSR.S +2; RTS; NOP; RTS
CODE = bytes.fromhex("4E71 4E71 4E75")
CALLS = bytes.fromhex("6102 4E75 4E71 4E75")


def row(prefix, cpu, base, pcs=()):
    return {"prefix": prefix, "cpu": cpu, "load_base": hex(base), "roots_encoding": "pc_list",
            "roots": [hex(pc) for pc in pcs]}


class NativeModuleTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="segacd-native-modules-")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)

    def test_identical_window_folds_into_its_host_with_entries(self):
        host, window = CODE + CALLS, CALLS
        modules, folded = native_modules.collect({}, [
            (row("host", "MAIN", 0x1000, [0x1000]), host),
            (row("window", "MAIN", 0x1006, [0x1006, 0x2000]), window),   # 0x2000 lies outside: ignored
            (row("other_cpu", "SUB", 0x1006, [0x1006]), window),
            (row("changed", "MAIN", 0x1006, [0x1006]), bytes.fromhex("4E71 4E75"))])
        self.assertEqual(len(folded), 1)
        main = [m for m in modules if m["cpu"] == "MAIN"]
        self.assertEqual(len(main), 2, "a different image at the same address stays its own module")
        big = max(main, key=lambda m: len(m["data"]))
        self.assertEqual(big["entries"], {0x1000, 0x1006})
        self.assertEqual(sorted(big["names"]), ["host", "window"])
        self.assertEqual(len([m for m in modules if m["cpu"] == "SUB"]), 1)

    def test_program_entries_cover_vectors_and_mmd_headers(self):
        bios = bytearray(0x400)
        bios[4:8] = (0x200).to_bytes(4, "big")        # reset PC
        bios[0x64:0x68] = (0x300).to_bytes(4, "big")  # level-1 autovector (vector 25)
        bios[0x80:0x84] = (0x301).to_bytes(4, "big")  # odd: not an entry
        self.assertEqual(native_modules.program_entries("MAIN", 0, bytes(bios)), {0x200, 0x300})
        mmd = bytearray(0x200)
        mmd[0x02:0x06] = (0x200100).to_bytes(4, "big")
        mmd[0x0A:0x0E] = (0x200180).to_bytes(4, "big")
        self.assertEqual(native_modules.program_entries("MAIN", 0x200000, bytes(mmd)), {0x200100, 0x200180})
        self.assertEqual(native_modules.program_entries("SUB", 0x6000, CODE), {0x6000})

    def test_content_key_follows_bytes_entries_and_generator(self):
        module = {"cpu": "MAIN", "base": 0x1000, "sha256": "a" * 64}
        key = native_modules.content_key(module, [0x1000], "g1")
        self.assertEqual(key, native_modules.content_key(dict(module), [0x1000], "g1"))
        self.assertNotEqual(key, native_modules.content_key(module, [0x1000, 0x1002], "g1"))
        self.assertNotEqual(key, native_modules.content_key(module, [0x1000], "g2"))
        self.assertNotEqual(key, native_modules.content_key({**module, "sha256": "b" * 64}, [0x1000], "g1"))
        self.assertNotEqual(key, native_modules.content_key({**module, "base": 0x2000}, [0x1000], "g1"))

    def generate(self, data, entries):
        module = {"cpu": "MAIN", "base": 0x1000, "sha256": __import__("hashlib").sha256(data).hexdigest(),
                  "data": data, "entries": set(entries), "names": ["fixture"]}
        work = self.root / "images"
        work.mkdir(exist_ok=True)
        return native_modules.generate(module, self.root / "modules", GENERATOR, "test", work)

    def test_module_is_generated_once_and_reused_by_key(self):
        first = self.generate(CALLS, [0x1000])
        folder = self.root / "modules" / first["key"]
        dispatch = folder / (first["prefix"] + "_dispatch.c")
        self.assertTrue(dispatch.is_file())
        self.assertIn(first["prefix"] + "_func_module", dispatch.read_text())
        self.assertNotIn(CALLS.hex(), (folder / (first["prefix"] + "_part00.c")).read_text().lower(),
                         "generated sources carry no image bytes")
        stamp = (folder / "module.json").stat().st_mtime_ns
        again = self.generate(CALLS, [0x1000])
        self.assertEqual(again["key"], first["key"])
        self.assertEqual((folder / "module.json").stat().st_mtime_ns, stamp, "an unchanged module is not regenerated")
        seeded = self.generate(CALLS, [0x1000, 0x1004])
        self.assertNotEqual(seeded["key"], first["key"])
        self.assertEqual(seeded["entries"], 2)

    def test_seed_folding_matches_live_bytes_only(self):
        native = self.root / "native"
        native.mkdir()
        image = native / "image.bin"
        image.write_bytes(CODE + CALLS)
        sha = __import__("hashlib").sha256(image.read_bytes()).hexdigest()
        (native / "native-modules.json").write_text(json.dumps({"modules": [
            {"cpu": "MAIN", "base": 0x1000, "sha256": sha, "image": str(image)}]}))
        data = image.read_bytes()
        live = fold_seeds.fnv(data[6:6 + 16] if len(data) >= 22 else data[6:8])
        stale = live ^ 1
        log = self.root / "play.log"
        log.write_text("\n".join([
            f"CPU main68000 missed_site=001006 count=9 bytes={live:016x}",
            f"CPU main68000 missed_site=001006 count=1 bytes={stale:016x}",   # other bytes there
            f"CPU sub68000 missed_site=001006 count=1 bytes={live:016x}",     # other CPU
            "CPU main68000 native=1 interpreted=0"]) + "\n")
        seeds = {}
        result = fold_seeds.fold(native, [log], seeds)
        self.assertEqual(result, {"sites": 3, "added": 1, "unmatched": 2})
        self.assertEqual(seeds, {sha: {6}})
        self.assertEqual(fold_seeds.fold(native, [log], seeds)["added"], 0, "folding is idempotent")
        out = self.root / "seeds.json"
        out.write_text(json.dumps({"schema": fold_seeds.SCHEMA, "modules": {sha: ["0x000006"]}}))
        self.assertEqual(native_modules.load_seeds(out), {sha: {6}})


if __name__ == "__main__":
    unittest.main(verbosity=2)
