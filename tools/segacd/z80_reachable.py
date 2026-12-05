"""Fixed instruction identity over a title-declared reachable Z80 graph."""
from __future__ import annotations
import csv
import hashlib
import io
from pathlib import Path
import struct
import subprocess


def address(value):
    if isinstance(value, bool):
        raise ValueError('Z80 address must be an integer')
    result = int(value, 0) if isinstance(value, str) else int(value)
    if not 0 <= result < 0x4000:
        raise ValueError('Z80 code address outside the native RAM window')
    return result


def walk(capture: Path, decoder: Path, pin: dict) -> dict:
    if pin.get('schema') != 'Z80ReachableInstructions1':
        raise ValueError('missing fixed Z80 reachable-instruction pin')
    roots = {address(value) for value in pin['entry_points']}
    if not {0, 0x38, 0x66}.issubset(roots):
        raise ValueError('Z80 entry points must include reset, IM1 and NMI')
    targets = {address(site): {address(pc) for pc in values}
               for site, values in pin['indirect_targets'].items()}
    result = subprocess.run([str(decoder), str(capture)], check=True,
                            capture_output=True, text=True, encoding='utf-8')
    rows = {int(row['pc']): row for row in csv.DictReader(io.StringIO(result.stdout), delimiter='\t')}
    if set(rows) != set(range(0x4000)):
        raise ValueError('shared Z80 decoder did not cover the RAM window')
    pending, seen, unresolved = list(roots), {}, []
    while pending:
        pc = pending.pop()
        if pc in seen:
            continue
        row = rows[pc]
        raw = bytes.fromhex(row['bytes'])
        if len(raw) != int(row['length']) or not 1 <= len(raw) <= 4:
            raise ValueError('invalid shared Z80 instruction record')
        seen[pc] = raw
        flow, known = int(row['flow']), int(row['has_target'])
        # HALT resumes at the following instruction after an interrupt.
        if flow in (0, 2, 3, 4, 6):
            next_pc = (pc + len(raw)) & 0xffff
            if next_pc < 0x4000:
                pending.append(next_pc)
        if flow in (1, 2, 3, 4):
            destinations = {int(row['target'])} if known else targets.get(pc, set())
            if not destinations:
                unresolved.append({'pc': pc, 'instruction': row['text'], 'reason': 'unobserved indirect target'})
            for target in destinations:
                if target < 0x4000:
                    pending.append(target)
                else:
                    unresolved.append({'pc': pc, 'instruction': row['text'], 'reason': 'target outside RAM', 'target': target})
    digest = hashlib.sha256()
    for pc, raw in sorted(seen.items()):
        digest.update(struct.pack('>HB', pc, len(raw)))
        digest.update(raw)
    return {'sha256': digest.hexdigest(), 'instruction_count': len(seen),
            'instruction_bytes': sum(map(len, seen.values())),
            'unresolved_sites': sorted(unresolved, key=lambda item: item['pc'])}


def qualify(capture: Path, decoder: Path, pin: dict) -> dict:
    result = walk(capture, decoder, pin)
    expected = pin.get('sha256', '')
    if len(expected) != 64 or result['sha256'] != expected.lower():
        raise ValueError('Z80 reachable instruction identity changed: ' + result['sha256'])
    return result
