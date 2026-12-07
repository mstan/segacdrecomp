"""Owned-input recipe services for native module generation.

Loads the title recipe (addresses, input identities and deterministic
diagnostic probe procedures, never game bytes), runs its capture profiles,
resolves each recipe image from the owned BIOS, disc or a capture, and builds
the Z80 flat-step program stages. Used by native_modules.py.
"""
from __future__ import annotations

import gzip
import hashlib
import json
import os
from pathlib import Path, PureWindowsPath
import re
import shutil
import struct
import subprocess

try:
    from . import owned_inputs, z80_native_generate, z80_reachable
    from .shared_media import sgcd_owned_extract
except ImportError:
    import owned_inputs
    from shared_media import sgcd_owned_extract
    import z80_native_generate
    import z80_reachable


class RecipeError(ValueError):
    pass


def load_recipe(path: Path) -> dict:
    if path.suffix.lower() != ".gz":
        return owned_inputs.load_json(path)
    try:
        with gzip.open(path, "rb") as stream:
            data = stream.read(128 * 1024 * 1024 + 1)
        if len(data) > 128 * 1024 * 1024:
            raise RecipeError("expanded recipe exceeds the 128 MiB limit")
        result = json.loads(data.decode("utf-8"))
    except (UnicodeError, json.JSONDecodeError, EOFError) as error:
        raise RecipeError(f"cannot decode compressed recipe: {error}") from error
    if not isinstance(result, dict):
        raise RecipeError("recipe must be a JSON object")
    return result


PROFILE_ID = re.compile(r"[A-Za-z0-9_][A-Za-z0-9_.-]{0,127}\Z")


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def is_reparse(path: Path) -> bool:
    # Python 3.10-compatible Windows junction/reparse detection, also covering
    # ordinary POSIX symbolic links. Never follow these during staging cleanup.
    return path.is_symlink() or bool(getattr(path.lstat(), 'st_file_attributes', 0) & 0x400)


def checked_hash(data: bytes, expected: str, label: str) -> None:
    if not isinstance(expected, str) or not re.fullmatch(r"[0-9a-fA-F]{64}", expected):
        raise RecipeError(f"missing/invalid SHA-256 for {label}")
    if sha(data) != expected.lower():
        raise RecipeError(f"SHA-256 mismatch for {label}: {sha(data)}")


def relative_path(root: Path, value: str) -> Path:
    if not isinstance(value, str) or not value or Path(value).is_absolute() or PureWindowsPath(value).drive:
        raise RecipeError(f"expected a relative path: {value!r}")
    path = (root / value).resolve()
    if not path.is_relative_to(root.resolve()):
        raise RecipeError(f"path escapes its input directory: {value}")
    return path


def integer(value) -> int:
    if isinstance(value, bool) or not isinstance(value, (str, int)):
        raise RecipeError("address/count must be an integer or integer string")
    try:
        return int(value, 0) if isinstance(value, str) else int(value)
    except (TypeError, ValueError, OverflowError) as error:
        raise RecipeError(f"invalid integer: {value!r}") from error


def host_environment(root: Path) -> dict[str, str]:
    root = root.resolve()
    if PureWindowsPath(str(root)).drive.casefold() == "c:":
        raise RecipeError("generated data on C: is refused; choose F: or G:")
    env = {key: value for key, value in os.environ.items() if not key.startswith("SEGACD_PROBE_")}
    for key, suffix in {"TEMP": "temp", "TMP": "temp", "TMPDIR": "temp",
                        "LOCALAPPDATA": "appdata/Local", "APPDATA": "appdata/Roaming",
                        "XDG_CACHE_HOME": "cache", "XDG_DATA_HOME": "data",
                        "XDG_STATE_HOME": "state", "XDG_CONFIG_HOME": "config"}.items():
        path = root / "host-state" / suffix
        path.mkdir(parents=True, exist_ok=True)
        env[key] = str(path)
    env.update({"PYTHONDONTWRITEBYTECODE": "1", "SDL_AUDIODRIVER": "dummy"})
    return env


def capture_profiles(recipe: dict, root: Path, probe: Path, bios: Path, disc: Path,
                     environment: dict[str, str], resume: bool = False,
                     prior_profiles: dict | None = None) -> dict:
    profiles = recipe.get("capture_profiles", [])
    if not isinstance(profiles, list):
        raise RecipeError("capture_profiles must be an ordered array")
    root.mkdir(parents=True, exist_ok=True)
    bios_sha = owned_inputs.sha256_file(bios)
    disc_sha = owned_inputs.sha256_file(disc)
    probe_sha = owned_inputs.sha256_file(probe)
    completed = dict(prior_profiles or {})
    for profile in profiles:
        name = profile["id"]
        if not PROFILE_ID.fullmatch(name) or name in completed:
            raise RecipeError("duplicate/invalid capture profile identifier")
        output = root / name
        env = environment.copy()
        seed = profile.get("backup", {"kind": "fill", "value": 255})
        if seed.get("kind") == "fill":
            value = integer(seed.get("value", 255))
            if not 0 <= value <= 255:
                raise RecipeError("invalid backup fill byte")
            backup = bytes([value]) * 8192
        elif seed.get("kind") == "profile":
            if seed.get("profile") not in completed:
                raise RecipeError("backup dependency must be an earlier capture profile")
            backup = relative_path(root / seed["profile"], seed["relative_file"]).read_bytes()
            checked_hash(backup, seed["sha256"], "captured backup dependency")
            if len(backup) != 8192:
                raise RecipeError("captured backup must be 8192 bytes")
        else:
            raise RecipeError("backup must be generated by a fill or an earlier probe profile")
        stamp = {"profile_spec_sha256": sha(json.dumps(profile, sort_keys=True).encode("utf-8")),
                 "input_backup_sha256": sha(backup), "bios_sha256": bios_sha,
                 "disc_sha256": disc_sha, "probe_sha256": probe_sha}
        if output.exists() and resume:
            previous = owned_inputs.load_json(output / "capture-provenance.json")
            # Producer identity is historical provenance. Reusing a captured
            # image requires the same original inputs/procedure and intact
            # artifacts; fixed image/guard pins separately qualify its code.
            if any(previous.get(key) != value for key, value in stamp.items() if key != 'probe_sha256'):
                raise RecipeError(f"existing capture profile identity differs: {name}")
            artifacts = previous.get("artifacts", [])
            if not artifacts:
                raise RecipeError(f"existing capture profile has no artifact inventory: {name}")
            for artifact in artifacts:
                path = relative_path(output, artifact["path"])
                if owned_inputs.sha256_file(path) != artifact["sha256"]:
                    raise RecipeError(f"existing capture artifact was changed: {path}")
            completed[name] = previous
            continue
        output.mkdir(parents=True, exist_ok=False)
        backup_path = output / "input-backup.bin"
        backup_path.write_bytes(backup)
        env["SEGACD_PROBE_BRAM_IMAGE"] = str(backup_path)
        for field, variable in {"pads": "SEGACD_PROBE_PAD_EVENTS",
                                "snapshot_frames": "SEGACD_PROBE_SNAPSHOT_FRAMES",
                                "capture_main_pc": "SEGACD_PROBE_CAPTURE_MAIN_PC"}.items():
            value = profile.get(field)
            if value is not None and value != [] and value != "":
                env[variable] = ",".join(map(str, value)) if isinstance(value, list) else str(value)
        env["SEGACD_PROBE_PC_ROOTS"] = "1"
        if profile.get("override_start"):
            env["SEGACD_PROBE_PAD_EVENTS_OVERRIDE_START"] = "1"
        if profile.get("vector_changes"):
            env["SEGACD_PROBE_VECTOR_CHANGES"] = "1"
        deadline = integer(profile["subclock_deadline"])
        if deadline <= 0:
            raise RecipeError("capture deadline must be positive")
        command = [str(probe), str(bios), str(deadline), str(output), str(disc)]
        if profile.get("start_frame") is not None:
            start_frame = integer(profile["start_frame"])
            if start_frame < 0:
                raise RecipeError("start_frame must be nonnegative or null")
            command.append(str(start_frame))
        with (output / "probe.log").open("wb") as log:
            subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)
        completed[name] = {**stamp, "command": command,
                           "environment": {key: value for key, value in env.items() if key.startswith("SEGACD_PROBE_")},
                           "artifacts": [{"path": path.relative_to(output).as_posix(),
                                          "sha256": owned_inputs.sha256_file(path)}
                                         for path in sorted(output.rglob("*")) if path.is_file()]}
        (output / "capture-provenance.json").write_text(json.dumps(completed[name], indent=2) + "\n")
    return completed


def source_image(source: dict, bios: Path, disc: Path, extracted: Path,
                 inventory: dict, captures: Path, verified_profiles: dict | None = None,
                 *, z80_decoder: Path | None = None) -> bytes:
    kind = source.get("kind")
    capture_digest = None
    if z80_decoder is not None and (kind != "probe_capture" or integer(source.get("offset", 0)) != 0 or
                                integer(source["bytes"]) != z80_native_generate.SNAPSHOT_BYTES):
        raise RecipeError("current Z80 input must be an entire qualified RAM capture")
    if kind == "derived_bios_vector":
        setup_source, store_source = source["setup_source"], source["store_source"]
        template_source = source["vector_template_source"]
        for item in (setup_source, store_source, template_source):
            if item.get("kind") != "owned_file" or item.get("file_sha256") != owned_inputs.BIOS_SHA256:
                raise RecipeError("BIOS vector derivation requires the qualified owned BIOS")
        setup = source_image(setup_source, bios, disc, extracted, inventory, captures)
        store = source_image(store_source, bios, disc, extracted, inventory, captures)
        template = source_image(template_source, bios, disc, extracted, inventory, captures)
        if len(setup) != 10 or len(store) != 6 or len(template) != 2:
            raise RecipeError("invalid BIOS LEA/call/store vector proof length")
        lea = int.from_bytes(setup[:2], "big")
        register = (lea >> 9) & 7
        call_target = integer(setup_source["offset"]) + 8 + int.from_bytes(setup[8:10], "big", signed=True)
        destination = int.from_bytes(store[2:4], "big", signed=True) & 0xFFFFFF
        if ((lea & 0xF1FF) != 0x41F9 or int.from_bytes(setup[6:8], "big") not in {0x6100, 0x4EBA} or
                call_target != integer(store_source["offset"]) or
                int.from_bytes(store[:2], "big") != (0x21C8 | register) or
                int.from_bytes(store[4:6], "big") != 0x4E75 or
                destination != integer(source["source_base"]) + 2 or
                int.from_bytes(template, "big") != 0x4EF9 or integer(source["bytes"]) != 6):
            raise RecipeError("owned BIOS does not establish the LEA/call/store vector assignment")
        image = template + setup[2:6]
        checked_hash(image, source["sha256"], "BIOS-derived original vector")
        return image
    if kind == "derived_vector_header":
        target_source, loader_source = source["target_source"], source["loader_source"]
        template_source = source["vector_template_source"]
        if any(item.get("kind") != "owned_file" for item in (target_source, loader_source, template_source)):
            raise RecipeError("header vector requires owned header, loader and BIOS template sources")
        if (template_source.get("mapping") != "direct-BIOS" and
                template_source.get("file_sha256") != owned_inputs.BIOS_SHA256):
            raise RecipeError("header vector template must come from the qualified BIOS")
        template = source_image(template_source, bios, disc, extracted, inventory, captures)
        target = source_image(target_source, bios, disc, extracted, inventory, captures)
        loader = source_image(loader_source, bios, disc, extracted, inventory, captures)
        field, vector_pc = integer(target_source["offset"]), integer(source["source_base"])
        if (field, vector_pc) not in {(12, 0xFFFD0C), (16, 0xFFFD06)}:
            raise RecipeError("header field does not select the declared HInt/VInt vector")
        # The owned IPX loader reads the MMD header in Word RAM, tests for a
        # nonzero handler, then writes its pointer into the BIOS JMP operand.
        proof = struct.pack(">HIHHH", 0x2039, 0x200000 + field, 0x6704, 0x21C0, (vector_pc + 2) & 0xFFFF)
        if proof not in loader or len(target) != 4 or not any(target):
            raise RecipeError("owned loader/header does not establish this vector assignment")
        if len(template) != 2 or int.from_bytes(template, "big") != 0x4EF9 or integer(source["bytes"]) != 6:
            raise RecipeError("header-derived JMP requires the owned six-byte vector template")
        image = template + target
        checked_hash(image, source["sha256"], "header-derived original vector")
        return image
    if kind == "derived_vector":
        writer_source, template_source = source["writer_source"], source["vector_template_source"]
        if writer_source.get("kind") != "owned_file" or template_source.get("kind") != "owned_file":
            raise RecipeError("vector derivation requires owned writer and BIOS template sources")
        if (template_source.get("mapping") != "direct-BIOS" and
                template_source.get("file_sha256") != owned_inputs.BIOS_SHA256):
            raise RecipeError("vector template must come from the qualified owned BIOS")
        writer = source_image(writer_source, bios, disc, extracted, inventory, captures)
        template = source_image(template_source, bios, disc, extracted, inventory, captures)
        if len(template) != 2 or int.from_bytes(template, "big") != 0x4EF9:
            raise RecipeError("owned BIOS does not supply the JMP vector template")
        opcode = int.from_bytes(writer[:2], "big")
        if opcode == 0x21FC and len(writer) == 8:
            destination = int.from_bytes(writer[6:8], "big", signed=True) & 0xFFFFFF
        elif opcode == 0x23FC and len(writer) == 10:
            destination = int.from_bytes(writer[6:10], "big") & 0xFFFFFF
        else:
            raise RecipeError("vector writer is not an immediate longword store to an absolute slot")
        if destination != integer(source["source_base"]) + 2:
            raise RecipeError("vector writer does not target this JMP operand")
        image = template + writer[2:6]
        if integer(source["bytes"]) != 6:
            raise RecipeError("derived JMP vector must contain six bytes")
        checked_hash(image, source["sha256"], "derived original vector")
        return image
    if kind == "owned_file":
        if (source.get("mapping") == "direct-BIOS" or
                source.get("file_sha256") == owned_inputs.BIOS_SHA256):
            path = bios
        elif source.get("segments"):
            path = disc
        else:
            name = source.get("name")
            matches = [row for row in inventory["files"] if row["iso_path"] == name or
                       Path(row["iso_path"]).name == name]
            if len(matches) != 1:
                raise RecipeError(f"owned program name is missing/ambiguous: {name}")
            path = relative_path(extracted, matches[0]["output_path"])
    elif kind == "probe_capture":
        profile = source.get("profile", "")
        if not PROFILE_ID.fullmatch(profile):
            raise RecipeError("invalid capture source profile")
        if verified_profiles is None or profile not in verified_profiles:
            raise RecipeError(f"capture source has no verified current profile: {profile}")
        path = relative_path(captures / profile, source["relative_file"])
        artifacts = verified_profiles[profile].get("artifacts", [])
        artifact = next((item for item in artifacts
                         if relative_path(captures / profile, item["path"]) == path), None)
        if artifact is None or (z80_decoder is None and
                                artifact["sha256"].lower() != source["file_sha256"].lower()):
            raise RecipeError(f"capture source is not a verified profile artifact: {path}")
        capture_digest = artifact["sha256"]
    else:
        raise RecipeError(f"unsupported source kind {kind!r}")
    if source.get("segments"):
        if kind != "owned_file" or path != disc:
            raise RecipeError("segmented reads require the qualified disc")
        pieces = []
        with path.open("rb") as stream:
            for segment in source["segments"]:
                offset, count = integer(segment["raw_offset"]), integer(segment["bytes"])
                if offset < 0 or not 0 < count <= 2352:
                    raise RecipeError("invalid disc segment")
                stream.seek(offset)
                data = stream.read(count)
                if len(data) != count:
                    raise RecipeError("truncated disc segment")
                pieces.append(data)
        image = b"".join(pieces)
        # Container hash is checked once before extraction; segment hashes
        # qualify this mapping independently of a cache file's name.
    else:
        data = path.read_bytes()
        checked_hash(data, capture_digest if z80_decoder is not None else source["file_sha256"], str(path))
        offset, count = integer(source.get("offset", 0)), integer(source["bytes"])
        if offset < 0 or count <= 0 or offset + count > len(data):
            raise RecipeError(f"source slice outside {path}")
        image = data[offset:offset + count]
    if len(image) != integer(source["bytes"]) or not image or len(image) & 1:
        raise RecipeError("source image must have the declared even byte length")
    if z80_decoder is not None:
        # Whole-RAM hashes record provenance; only the fixed reachable-code
        # pin in title data qualifies instruction identity across live captures.
        try:
            z80_reachable.qualify(path, z80_decoder, source['reachable'])
        except ValueError as error:
            raise RecipeError(str(error)) from error
    else:
        checked_hash(image, source["sha256"], "mapped source image")
    return image


def cleanup_generator_refresh(staging: Path, destination: Path):
    if (staging.resolve().parent != destination.resolve().parent or
            staging.name != destination.name + '-generator-refresh' or is_reparse(staging)):
        raise RecipeError('unexpected generator staging cleanup path')
    for item in staging.rglob('*'):
        if item.name == '.git' or is_reparse(item):
            raise RecipeError('unexpected repository or reparse point in generated staging')
    shutil.rmtree(staging)


def build_z80_capture_probe(source_root: Path, build_dir: Path, z80_dir: Path,
                            cmake: str, environment: dict, parallel: int) -> Path:
    """Explicit discovery tool: diagnostic M68K, strict native Z80 only."""
    build_dir.mkdir(parents=True, exist_ok=True)
    configure = [cmake, "-S", str(source_root), "-B", str(build_dir),
                 "-DBUILD_TESTING=OFF",
                 f"-DSEGACD_BIOS_PROBE_Z80_MODULE_DIR={z80_dir}",
                 "-DSEGACD_BUILD_TOOLS=ON"]
    build = [cmake, "--build", str(build_dir), "--config", "Release",
             "--target", "segacd_bios_floor_probe", "--parallel", str(parallel)]
    with (build_dir / "build.log").open("wb") as log:
        subprocess.run(configure, env=environment, stdout=log, stderr=subprocess.STDOUT, check=True)
        subprocess.run(build, env=environment, stdout=log, stderr=subprocess.STDOUT, check=True)
    suffix = ".exe" if os.name == "nt" else ""
    candidates = [build_dir / "Release" / ("segacd_bios_floor_probe" + suffix),
                  build_dir / ("segacd_bios_floor_probe" + suffix)]
    matches = [path for path in candidates if path.is_file()]
    if len(matches) != 1:
        raise RecipeError("could not identify the newly built native-Z80 diagnostic probe")
    probe = matches[0]
    (build_dir / "build-provenance.json").write_text(json.dumps({
        "configure": configure, "build": build, "probe": str(probe),
        "probe_sha256": owned_inputs.sha256_file(probe),
        "z80_c_sha256": owned_inputs.sha256_file(z80_dir / "sonic_cd_z80_step.c"),
        "diagnostic_m68k_only": True, "z80_interpreter_fallback": False}, indent=2) + "\n")
    return probe


def generate_z80_stages(recipe: dict, output: Path, profiles: dict, bios: Path, disc: Path,
                         extracted: Path, inventory: dict, args, environment: dict) -> tuple[dict, dict]:
    stages = recipe.get("z80_stages")
    if not isinstance(stages, list) or not stages:
        raise RecipeError("z80_stages must be a nonempty ordered array")
    if args.z80_generator is None:
        raise RecipeError("the full recipe requires --z80-generator")
    if args.z80_decoder is None:
        args.z80_decoder = args.generator.resolve().with_name('segacd_z80_code_map' + ('.exe' if os.name == 'nt' else ''))
        if not args.z80_decoder.is_file():
            subprocess.run([args.cmake, '--build', str(args.generator.resolve().parent),
                            '--target', 'segacd_z80_code_map', '--parallel', str(args.parallel)],
                           env=environment, check=True)
    generator = args.z80_generator.resolve(strict=True)
    generator_sha = owned_inputs.sha256_file(generator)
    previous, result = None, {}
    used_ids = set()
    for stage in stages:
        name = stage["id"]
        if not PROFILE_ID.fullmatch(name) or name in used_ids:
            raise RecipeError("invalid/duplicate Z80 bootstrap stage")
        used_ids.add(name)
        if stage.get("capture_profiles"):
            if previous is None or args.source_root is None:
                raise RecipeError("Z80 discovery capture needs a prior native Z80 program and --source-root")
            probe = build_z80_capture_probe(args.source_root.resolve(strict=True), output / "probes" / name,
                                            Path(previous["generated"]["c"]["path"]).parent,
                                            args.cmake, environment, args.parallel)
            profiles = capture_profiles(stage, output / "captures", probe, bios, disc, environment,
                                         args.resume, profiles)
        rows = []
        for source in stage["sources"]:
            if source.get("kind") != "probe_capture" or integer(source.get("offset", 0)) != 0:
                raise RecipeError("Z80 source must be an entire qualified probe RAM capture")
            image = source_image(source, bios, disc, extracted, inventory, output / "captures", profiles,
                                 z80_decoder=args.z80_decoder)
            if len(image) != z80_native_generate.SNAPSHOT_BYTES:
                raise RecipeError("Z80 source capture must contain 8192 bytes")
            rows.append({"path": str(relative_path(output / "captures" / source["profile"], source["relative_file"])),
                         "sha256": sha(image), "profile": source["profile"],
                         "reachable": z80_reachable.qualify(relative_path(output / "captures" / source["profile"], source["relative_file"]), args.z80_decoder, source['reachable']),
                         "capture_profile_spec_sha256": profiles[source["profile"]]["profile_spec_sha256"]})
        rows = z80_native_generate._source_rows(rows)
        destination = output / "z80" / name
        if destination.exists() and args.resume:
            manifest = owned_inputs.load_json(destination / "manifest.json")
            old_rows = [{key: value for key, value in row['source'].items() if key != 'reachable'}
                        for row in manifest["source_rows"]]
            current_rows = [{key: value for key, value in row.items() if key != 'reachable'} for row in rows]
            if old_rows != current_rows:
                raise RecipeError(f"existing Z80 generator inputs changed: {name}")
            if manifest["generator"]["sha256"] != generator_sha and not args.refresh_generator:
                raise RecipeError('existing Z80 generator changed; use --refresh-generator after reviewing its change')
            for key in ("c", "header"):
                item = manifest["generated"][key]
                expected_path = destination / "seed" / "generated" / ("sonic_cd_z80_step.c" if key == "c" else "sonic_cd_z80_step.h")
                if Path(item["path"]).resolve() != expected_path.resolve():
                    raise RecipeError(f"existing Z80 generated output path differs: {name}/{key}")
                if owned_inputs.sha256_file(Path(item["path"])) != item["sha256"]:
                    raise RecipeError(f"existing Z80 generated source changed: {name}/{key}")
            expected_bytes = [set() for _ in range(z80_native_generate.MIRRORED_BYTES)]
            for source in rows:
                data = Path(source["path"]).read_bytes() * 2
                for pc, value in enumerate(data):
                    expected_bytes[pc].add(value)
            z80_native_generate._audit_generated_c(Path(manifest["generated"]["c"]["path"]), expected_bytes)
            if b"void sonic_cd_z80_step(void);" not in Path(manifest["generated"]["header"]["path"]).read_bytes():
                raise RecipeError("existing Z80 header lost its entry declaration")
            for item, source in zip(manifest['source_rows'], rows):
                item['source'] = source
            if args.refresh_generator:
                staging = destination.with_name(destination.name + '-generator-refresh')
                fresh = z80_native_generate.generate(rows, generator, staging, environment)
                for key in ('c', 'header'):
                    generated = Path(fresh['generated'][key]['path'])
                    retained = Path(manifest['generated'][key]['path'])
                    if generated.read_bytes() != retained.read_bytes():
                        shutil.copyfile(generated, retained)
                    fresh['generated'][key]['path'] = str(retained)
                manifest = fresh
                cleanup_generator_refresh(staging, destination)
            (destination / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
        else:
            manifest = z80_native_generate.generate(rows, generator, destination, environment)
        result[name] = manifest
        previous = manifest
    return previous, {"stages": result, "profiles": profiles}
