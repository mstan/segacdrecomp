"""Fold development-build floor entries into a title's native seed evidence.

A development build prints one line per place the counted floor was entered
(not straight-line floor flow):

    CPU main68000 missed_site=FF1026 count=1024 bytes=<FNV-1a 64 of 16 live bytes>

Each site is matched to every generated module image of that CPU that covers
the address and holds exactly those bytes there; the seed is that module's
SHA-256 plus the offset. Seeds are evidence (no original bytes). The next
build compiles a function at each one.

usage: fold_seeds.py --native <native dir> --seeds <title seeds json> LOG...
"""
import argparse
import json
import re
from pathlib import Path

SCHEMA = "SegaCDNativeSeeds1"
SITE = re.compile(r"^CPU (main68000|sub68000) missed_site=([0-9A-Fa-f]{6}) count=(\d+) bytes=([0-9a-f]{16})$")


def fnv(data):
    h = 14695981039346656037
    for b in data:
        h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def load(path):
    if path.is_file():
        data = json.loads(path.read_text(encoding="utf-8"))
        if data.get("schema") != SCHEMA:
            raise ValueError("unsupported seed evidence schema")
        return {k: set(int(str(v), 0) for v in vs) for k, vs in data.get("modules", {}).items()}
    return {}


def fold(native, logs, seeds):
    report = json.loads((native / "native-modules.json").read_text(encoding="utf-8"))
    modules = []
    for m in report["modules"]:
        data = Path(m["image"]).read_bytes()
        modules.append((m["cpu"], m["base"], m["sha256"], data))
    added = unmatched = sites = 0
    for log in logs:
        for line in log.read_text(encoding="utf-8", errors="replace").splitlines():
            match = SITE.match(line.strip())
            if not match:
                continue
            sites += 1
            cpu = "MAIN" if match.group(1) == "main68000" else "SUB"
            pc, want = int(match.group(2), 16), int(match.group(4), 16)
            hit = False
            for mcpu, base, sha, data in modules:
                offset = pc - base
                if mcpu != cpu or offset < 0 or offset + 2 > len(data) or offset & 1:
                    continue
                window = data[offset:offset + 16]
                if fnv(window if len(window) == 16 else data[offset:offset + 2]) != want:
                    continue
                hit = True
                if offset not in seeds.setdefault(sha, set()):
                    seeds[sha].add(offset)
                    added += 1
            unmatched += not hit
    return {"sites": sites, "added": added, "unmatched": unmatched}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--native", type=Path, required=True)
    parser.add_argument("--seeds", type=Path, required=True)
    parser.add_argument("logs", type=Path, nargs="+")
    args = parser.parse_args()
    seeds = load(args.seeds)
    result = fold(args.native, args.logs, seeds)
    out = {"schema": SCHEMA, "modules": {k: [f"0x{v:06X}" for v in sorted(vs)] for k, vs in sorted(seeds.items()) if vs}}
    args.seeds.write_bytes((json.dumps(out, indent=1) + "\n").encode())
    print(json.dumps(result))


if __name__ == "__main__":
    main()
