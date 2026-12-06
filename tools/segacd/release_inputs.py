"""Record each original image and its own emitted maps for release auditing."""
import argparse
import json
from pathlib import Path, PurePosixPath

import native_catalog_build
import owned_native_generate
from shared_media import sgcd_owned_extract


def write_inputs(bios, disc, catalogs, recipe, bios_map, decoder, output):
    output = Path(output)
    originals = {'bios': {'format': 1, 'kind': 'segacd-original-instructions', 'name': 'bios',
                         'image': str(bios), 'size': bios.stat().st_size,
                         'sha256': native_catalog_build.sha256_file(bios), 'maps': []}}
    if disc:
        originals['disc'] = {'format': 1, 'kind': 'segacd-original-instructions', 'name': 'disc',
                            'image': str(disc), 'size': disc.stat().st_size,
                            'sha256': native_catalog_build.sha256_file(disc), 'maps': []}
        report = json.loads((catalogs / 'generation-provenance.json').read_text())
        inventory = json.loads((catalogs / 'owned-programs/owned-program-manifest.json').read_text())
        rows = {row['prefix']: row for row in owned_native_generate.load_recipe(recipe)['images']}
        with disc.open('rb') as stream:
            header = sgcd_owned_extract.HEADER.unpack(stream.read(sgcd_owned_extract.HEADER.size))
        first_lba, payload_offset = header[5], header[7]
        for record in report['m68k_catalogs']:
            source = rows[record['prefix']]['source']
            directory = Path(record['catalog'])
            item = {'image': str(directory.parent / 'owned-image.bin'), 'sha256': record['source_sha256'],
                    'map': str(directory / (record['prefix'] + '_code.map')), 'decoder': str(decoder),
                    'segments': [], 'processor': record['cpu']}
            group = 'disc'
            if source['kind'] == 'owned_file':
                offset, count = int(str(source.get('offset', 0)), 0), int(str(source['bytes']), 0)
                if source.get('mapping') == 'direct-BIOS' or source.get('file_sha256') == originals['bios']['sha256']:
                    group = 'bios'
                    item['segments'].append({'input_offset': offset, 'image_offset': 0, 'bytes': count})
                elif source.get('segments'):
                    at = 0
                    for segment in source['segments']:
                        size = int(str(segment['bytes']), 0)
                        item['segments'].append({'input_offset': int(str(segment['raw_offset']), 0),
                                                 'image_offset': at, 'bytes': size})
                        at += size
                else:
                    found = [p for p in inventory['files'] if p['iso_path'] == source.get('name') or
                             PurePosixPath(p['iso_path']).name == source.get('name')]
                    if len(found) != 1:
                        raise ValueError('Ambiguous original program: ' + str(source.get('name')))
                    logical, at = found[0]['disc_lba'] * 2048 + offset, 0
                    while at < count:
                        lba, within = divmod(logical, 2048)
                        size = min(2048 - within, count - at)
                        item['segments'].append({'input_offset': payload_offset + (lba-first_lba)*2352 + 16 + within,
                                                 'image_offset': at, 'bytes': size})
                        logical += size
                        at += size
            # Every catalog remains listed and decoded. Derived/capture-only
            # bytes grant no original-image code exemption without extents.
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
    for key in ('disc', 'catalogs', 'recipe', 'bios-map'):
        parser.add_argument('--' + key, type=Path)
    args = parser.parse_args()
    write_inputs(args.bios, args.disc, args.catalogs, args.recipe, args.bios_map, args.decoder, args.output)
