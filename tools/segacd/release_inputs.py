"""Record each original image and its own emitted maps for release auditing."""
import argparse
import json
from pathlib import Path, PurePosixPath

import owned_inputs
from shared_media import sgcd_owned_extract


def disc_segments(source, inventory, first_lba, payload_offset):
    """Input-file extents of one owned disc program slice, image-relative."""
    offset, count = int(str(source.get('offset', 0)), 0), int(str(source['bytes']), 0)
    segments = []
    if source.get('segments'):
        at = 0
        for segment in source['segments']:
            size = int(str(segment['bytes']), 0)
            segments.append({'input_offset': int(str(segment['raw_offset']), 0), 'image_offset': at, 'bytes': size})
            at += size
        return segments
    found = [p for p in inventory['files'] if p['iso_path'] == source.get('name') or
             PurePosixPath(p['iso_path']).name == source.get('name')]
    if len(found) != 1:
        raise ValueError('Ambiguous original program: ' + str(source.get('name')))
    logical, at = found[0]['disc_lba'] * 2048 + offset, 0
    while at < count:
        lba, within = divmod(logical, 2048)
        size = min(2048 - within, count - at)
        segments.append({'input_offset': payload_offset + (lba - first_lba) * 2352 + 16 + within,
                         'image_offset': at, 'bytes': size})
        logical += size
        at += size
    return segments


def write_inputs(bios, disc, native, bios_map, decoder, output):
    output = Path(output)
    originals = {'bios': {'format': 1, 'kind': 'segacd-original-instructions', 'name': 'bios',
                         'image': str(bios), 'size': bios.stat().st_size,
                         'sha256': owned_inputs.sha256_file(bios), 'maps': []}}
    if disc:
        originals['disc'] = {'format': 1, 'kind': 'segacd-original-instructions', 'name': 'disc',
                            'image': str(disc), 'size': disc.stat().st_size,
                            'sha256': owned_inputs.sha256_file(disc), 'maps': []}
        report = json.loads((native / 'native-modules.json').read_text(encoding='utf-8'))
        inventory = json.loads((native / 'owned-programs/owned-program-manifest.json').read_text(encoding='utf-8'))
        rows = {row['prefix']: row for row in report['images']}
        with disc.open('rb') as stream:
            header = sgcd_owned_extract.HEADER.unpack(stream.read(sgcd_owned_extract.HEADER.size))
        first_lba, payload_offset = header[5], header[7]
        for module in report['modules']:
            # One map per compiled module; each owned original the module
            # covers contributes its extents. Capture-only modules stay listed
            # and decoded but grant no original-image exemption.
            items = {}
            for name in module['names']:
                row = rows[name]
                source = row['source']
                if source['kind'] != 'owned_file':
                    continue
                group = 'disc'
                delta = int(str(row['load_base']), 0) - module['base']
                if source.get('mapping') == 'direct-BIOS' or source.get('file_sha256') == originals['bios']['sha256']:
                    group = 'bios'
                    segments = [{'input_offset': int(str(source.get('offset', 0)), 0), 'image_offset': 0,
                                 'bytes': int(str(source['bytes']), 0)}]
                else:
                    segments = disc_segments(source, inventory, first_lba, payload_offset)
                item = items.setdefault(group, {'image': module['image'], 'sha256': module['sha256'],
                                                'map': module['code_map'], 'decoder': str(decoder),
                                                'segments': [], 'processor': module['cpu']})
                for segment in segments:
                    segment = dict(segment, image_offset=segment['image_offset'] + delta)
                    if segment not in item['segments']:
                        item['segments'].append(segment)
            if not items:
                items['disc'] = {'image': module['image'], 'sha256': module['sha256'], 'map': module['code_map'],
                                 'decoder': str(decoder), 'segments': [], 'processor': module['cpu']}
            for group, item in items.items():
                originals[group]['maps'].append(item)
    else:
        originals['bios']['maps'].append({'image': str(bios), 'sha256': originals['bios']['sha256'],
            'map': str(bios_map), 'decoder': str(decoder), 'processor': 'MAIN',
            'segments': [{'input_offset': 0, 'image_offset': 0, 'bytes': bios.stat().st_size}]})
    pairs = []
    for name, item in originals.items():
        path = output.with_name(output.stem + '-' + name + '.json')
        path.write_text(json.dumps(item, indent=2) + '\n', encoding='utf-8')
        pairs.append({'image': item['image'], 'map': str(path)})
    output.write_text(json.dumps({'format': 1, 'kind': 'segacd-release-inputs',
                                 'bios_only': disc is None, 'inputs': pairs}, indent=2) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('bios', 'decoder', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    for key in ('disc', 'native', 'bios-map'):
        parser.add_argument('--' + key, type=Path)
    args = parser.parse_args()
    write_inputs(args.bios, args.disc, args.native, args.bios_map, args.decoder, args.output)
