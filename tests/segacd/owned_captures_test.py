"""Reject incomplete, changed or unowned recipe inputs before generation."""
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "segacd"))
import owned_captures as generation

# The capture probe is never run here (subprocess is patched); any file will do.
PROBE = Path(sys.executable).resolve(strict=True)
Z80_DECODER = Path(sys.argv.pop(1)).resolve(strict=True) if len(sys.argv) > 1 else None


class OwnedCaptureTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="segacd-owned-generation-")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)

    def test_z80_fixed_reachable_pin_allows_data_changes_and_rejects_code_changes(self):
        self.assertIsNotNone(Z80_DECODER)
        profile = self.root / 'live'
        profile.mkdir()
        capture = profile / 'ram.bin'
        image = bytearray(8192)
        image[:3] = bytes.fromhex('C3 00 10')  # JP 1000
        image[0x38] = image[0x66] = image[0x1000] = 0xC9  # RET
        capture.write_bytes(image)
        pin = {'schema': 'Z80ReachableInstructions1', 'entry_points': [0, 0x38, 0x66],
               'indirect_targets': {}}
        pin['sha256'] = generation.z80_reachable.walk(capture, Z80_DECODER, pin)['sha256']
        source = {'kind': 'probe_capture', 'profile': 'live', 'relative_file': 'ram.bin',
                  'offset': 0, 'bytes': 8192, 'reachable': pin}

        def build_input():
            profiles = {'live': {'artifacts': [{'path': 'ram.bin', 'sha256': generation.sha(capture.read_bytes())}]}}
            return generation.source_image(source, Path('unused'), Path('unused'), self.root,
                                           {}, self.root, profiles, z80_decoder=Z80_DECODER)

        self.assertEqual(build_input(), bytes(image))
        image[0x100] = 0xAA  # Outside the graph, even though a native case exists there.
        capture.write_bytes(image)
        self.assertEqual(build_input(), bytes(image))
        image[0x1000] = 0x00  # Reachable RET changed to NOP.
        capture.write_bytes(image)
        with self.assertRaisesRegex(generation.RecipeError, 'reachable instruction identity changed'):
            build_input()

    def test_no_start_pulse_is_added_to_unspecified_probe_schedule(self):
        bios, disc = self.root / "bios.bin", self.root / "disc.sgcd"
        bios.write_bytes(b"owned-bios")
        disc.write_bytes(b"owned-disc")
        with patch.object(generation.subprocess, "run") as invoke:
            generation.capture_profiles({"capture_profiles": [{"id": "no-start", "subclock_deadline": 1}]},
                                        self.root / "captures", PROBE, bios, disc, {})
            command = invoke.call_args.args[0]
            self.assertEqual(len(command), 5, "absence of sixth argv must disable implicit Start")
            self.assertNotIn("SEGACD_PROBE_PAD_EVENTS_OVERRIDE_START", invoke.call_args.kwargs["env"])

    def test_vector_derivation_binds_actual_writer_destination(self):
        bios = self.root / "bios.bin"
        bios.write_bytes(bytes.fromhex("4EF9"))
        writer = bytes.fromhex("21FC 0020 0100 FD08")
        self.root.joinpath("program.bin").write_bytes(writer)
        inventory = {"files": [{"iso_path": "PROGRAM.BIN", "output_path": "program.bin"}]}
        source = {"kind": "derived_vector", "source_base": 0xFFFD06, "bytes": 6,
                  "sha256": generation.sha(bytes.fromhex("4EF9 0020 0100")),
                  "vector_template_source": {"kind": "owned_file", "mapping": "direct-BIOS",
                      "offset": 0, "bytes": 2, "sha256": generation.sha(bios.read_bytes()),
                      "file_sha256": generation.sha(bios.read_bytes())},
                  "writer_source": {"kind": "owned_file", "name": "PROGRAM.BIN", "offset": 0,
                      "bytes": 8, "sha256": generation.sha(writer), "file_sha256": generation.sha(writer)}}
        self.assertEqual(generation.source_image(source, bios, Path("unused"), self.root, inventory, self.root),
                         bytes.fromhex("4EF9 0020 0100"))
        source["source_base"] = 0xFFFD0C
        with self.assertRaisesRegex(generation.RecipeError, "does not target"):
            generation.source_image(source, bios, Path("unused"), self.root, inventory, self.root)

    def test_source_is_resolved_from_owned_inventory_never_historical_path(self):
        self.root.joinpath("program.bin").write_bytes(bytes.fromhex("4E71 4E75"))
        source = {"kind": "owned_file", "name": "PROGRAM.BIN", "path": "historical/nonexistent.bin",
                  "offset": 0, "bytes": 4, "sha256": generation.sha(bytes.fromhex("4E71 4E75")),
                  "file_sha256": generation.sha(bytes.fromhex("4E71 4E75"))}
        inventory = {"files": [{"iso_path": "PROGRAM.BIN", "output_path": "program.bin"}]}
        data = generation.source_image(source, Path("unused"), Path("unused"), self.root,
                                       inventory, self.root)
        self.assertEqual(data, bytes.fromhex("4E71 4E75"))
        self.root.joinpath("program.bin").write_bytes(bytes.fromhex("4E70 4E75"))
        with self.assertRaisesRegex(generation.RecipeError, "SHA-256 mismatch"):
            generation.source_image(source, Path("unused"), Path("unused"), self.root,
                                    inventory, self.root)

    def test_capture_paths_cannot_escape_profile(self):
        for path in ("../other/input.bin", "C:/private/input.bin", "G:\\private\\input.bin"):
            with self.subTest(path=path), self.assertRaises(generation.RecipeError):
                generation.relative_path(self.root, path)

    def test_old_capture_cannot_be_used_without_current_recipe_dependency(self):
        directory = self.root / "old-profile"
        directory.mkdir()
        directory.joinpath("ram.bin").write_bytes(bytes.fromhex("4E71 4E75"))
        digest = generation.sha(bytes.fromhex("4E71 4E75"))
        source = {"kind": "probe_capture", "profile": "old-profile", "relative_file": "ram.bin",
                  "offset": 0, "bytes": 4, "sha256": digest, "file_sha256": digest}
        with self.assertRaisesRegex(generation.RecipeError, "no verified current profile"):
            generation.source_image(source, Path("unused"), Path("unused"), self.root,
                                    {"files": []}, self.root, {})
        with self.assertRaisesRegex(generation.RecipeError, "not a verified profile artifact"):
            generation.source_image(source, Path("unused"), Path("unused"), self.root,
                                    {"files": []}, self.root, {"old-profile": {"artifacts": []}})


if __name__ == "__main__":
    unittest.main(verbosity=2)
