"""Emit original-input extent metadata, never instruction or asset bytes."""
import json
import re
from pathlib import Path,PurePosixPath
try:
    from .shared_media import sgcd_owned_extract
except ImportError:
    from shared_media import sgcd_owned_extract


def write_runtime_sources(output, records, images, inventory, disc, z80):
    with disc.open('rb') as stream:
        header=sgcd_owned_extract.HEADER.unpack(stream.read(sgcd_owned_extract.HEADER.size))
    first_lba,payload_offset=header[5],header[7]
    lines=['/* Generated source extents and identities only; no original bytes. */',
           '#include "original_inputs.h"','#include "segacd_native_bindings.h"']
    nodes={}

    def emit(source):
        key=json.dumps(source,sort_keys=True,separators=(',',':'))
        if key in nodes:return nodes[key]
        kind=source['kind'];name='NULL';offset=int(str(source.get('offset',0)),0)
        count=int(str(source['bytes']),0);a=b=segments='NULL';segment_count=0
        if kind=='probe_capture':
            tag='SEGACD_SOURCE_UNAVAILABLE'
        elif kind=='owned_file':
            if source.get('mapping')=='direct-BIOS' or source.get('file_sha256')==inventory.get('_bios_sha256'):
                tag='SEGACD_SOURCE_BIOS'
            elif source.get('segments'):
                tag='SEGACD_SOURCE_SECTORS';parts=[]
                for part in source['segments']:
                    raw=int(str(part['raw_offset']),0)-payload_offset
                    size=int(str(part['bytes']),0)
                    if raw<0 or size<=0 or size>2352-raw%2352:raise ValueError('Invalid source extent')
                    parts.append(f'{{{first_lba+raw//2352},{raw%2352},{size}}}')
                segments=f'segacd_source_segments_{len(nodes)}'
                lines.append('static const SegaCDOriginalSegment '+segments+'[]={'+','.join(parts)+'};')
                segment_count=len(parts)
            else:
                tag='SEGACD_SOURCE_FILE'
                found=[f for f in inventory['files'] if f['iso_path']==source.get('name') or
                       PurePosixPath(f['iso_path']).name==source.get('name')]
                if len(found)!=1:raise ValueError('Ambiguous original file: '+str(source.get('name')))
                file=found[0]
                if offset<0 or count>file['bytes']-offset:raise ValueError('Source slice outside file')
                offset+=file['disc_lba']*2048
                name=json.dumps(file['iso_path'])
        elif kind in ('derived_vector','derived_vector_header','derived_bios_vector'):
            tag='SEGACD_SOURCE_VECTOR'
            a=emit(source['vector_template_source'])
            other=source['target_source'] if kind=='derived_vector_header' else (
                source['setup_source'] if kind=='derived_bios_vector' else source['writer_source'])
            b=emit(other);offset=0 if kind=='derived_vector_header' else 2
        else:raise ValueError('Unsupported original source '+kind)
        node=f'segacd_source_{len(nodes)}'
        nodes[key]=node
        lines.append(f'static const SegaCDOriginalSource {node}={{'+
            f'{tag},{name},{offset},{count},'+
            (f'&{a}' if a!='NULL' else a)+','+(f'&{b}' if b!='NULL' else b)+
            f',{segments},{segment_count}'+'};')
        return node

    rows=[];by_prefix={row['prefix']:row for row in images}
    for index,record in enumerate(records):
        row=by_prefix[record['prefix']]
        if record['source_sha256']!=row['source']['sha256'] or record['cpu']!=row['cpu']:
            raise ValueError('Catalog source identity differs: '+record['prefix'])
        source=emit(row['source']);prefix=record['prefix']
        lines.append(f'extern const M68kStepModule {prefix}_module;')
        rows.append(f'{{&segacd_program_bindings[{index}],&{source},&{prefix}_module,'+
                    ('0' if row['cpu']=='MAIN' else '1')+'}')
    lines.append('static const SegaCDOriginalBinding segacd_original_bindings[]={'+','.join(rows)+'};')
    z80_header=Path(z80['generated']['header']['path']).name
    z80_symbol=z80.get('step_symbol',Path(z80_header).stem)
    if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*',z80_symbol):raise ValueError('Invalid Z80 step symbol')
    lines+=[f'#include "{z80_header}"',
            f'static void (*const segacd_catalog_z80_step)(void)={z80_symbol};']
    path=output/'segacd_app_catalog.h'
    text='\n'.join(lines)+'\n'
    if not path.exists() or path.read_text(encoding='utf-8')!=text:
        path.write_text(text,encoding='utf-8')
    return path
