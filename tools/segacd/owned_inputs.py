#!/usr/bin/env python3
"""Qualification of the player's owned BIOS and SGCD disc image."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
import zlib

BIOS_BYTES = 128 * 1024
BIOS_SHA256 = "807384678ef259494d943eddb6954dfc7069693d0dde0c424e2028488d88e81a"
BIOS_CRC32 = 0xC6D10268
DISC_PAYLOAD_SHA256 = "4e822010e42092681b238ddc7cbff41802c0cfc006c9b1510dcebd6b9dd452b1"


class BuildInputError(ValueError):
    pass


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        while True:
            chunk = stream.read(1024 * 1024)
            if not chunk:
                break
            digest.update(chunk)
    return digest.hexdigest()


def load_json(path: Path) -> dict:
    try:
        value = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise BuildInputError(f"cannot read JSON {path}: {error}") from error
    if not isinstance(value, dict):
        raise BuildInputError(f"expected a JSON object in {path}")
    return value


def validate_owned_inputs(bios_path: Path, disc_path: Path) -> dict:
    bios_path = bios_path.resolve(strict=True)
    if not bios_path.is_file() or bios_path.stat().st_size != BIOS_BYTES:
        raise BuildInputError(f"BIOS must be a regular {BIOS_BYTES}-byte file")
    bios_sha = sha256_file(bios_path)
    if bios_sha != BIOS_SHA256:
        raise BuildInputError(f"BIOS SHA-256 is not the qualified revision: {bios_sha}")
    crc = 0
    with bios_path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            crc = zlib.crc32(chunk, crc)
    if crc & 0xFFFFFFFF != BIOS_CRC32:
        raise BuildInputError("BIOS CRC-32 does not match the standalone runner contract")

    disc_path = disc_path.resolve(strict=True)
    if not disc_path.is_file():
        raise BuildInputError("SGCD input is not a regular file")
    try:
        from .shared_media import sgcd_owned_extract as extractor
    except ImportError:
        from shared_media import sgcd_owned_extract as extractor
    try:
        image = extractor.SGCD(disc_path)
    except Exception as error:
        raise BuildInputError(f"invalid SGCD image: {error}") from error
    if image.payload_sha256 != DISC_PAYLOAD_SHA256:
        raise BuildInputError(f"SGCD payload SHA-256 is not the qualified revision: {image.payload_sha256}")
    return {"bios_path": bios_path, "bios_sha256": bios_sha, "bios_crc32": f"{crc & 0xFFFFFFFF:08x}",
            "disc_path": disc_path, "disc_sha256": image.image_sha256,
            "disc_payload_sha256": image.payload_sha256, "disc_payload_bytes": image.payload_bytes}
