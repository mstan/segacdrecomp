"""Emit original-input extent metadata, never instruction or asset bytes."""
import json
import re
from pathlib import Path,PurePosixPath
try:
    from .shared_media import sgcd_owned_extract
except ImportError:
    from shared_media import sgcd_owned_extract


def write_runtime_sources(output, images, inventory, disc, z80_header, z80_symbol):
    with disc.open('rb') as stream:
        header=sgcd_owned_extract.HEADER.unpack(stream.read(sgcd_owned_extract.HEADER.size))
    first_lba,payload_offset=header[5],header[7]
    lines=['/* Generated source extents and identities only; no original bytes. */',
           '#include "original_inputs.h"']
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

    identities=[];rows=[]
    for index,row in enumerate(images):
        source=row['source'];prefix=row['prefix']
        if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*',prefix):raise ValueError('Invalid image name '+prefix)
        if row['cpu'] not in ('MAIN','SUB'):raise ValueError('Invalid image CPU '+prefix)
        size=int(str(source['bytes']),0);digest=source['sha256']
        if not re.fullmatch(r'[0-9a-f]{64}',digest):raise ValueError('Invalid image identity '+prefix)
        identities.append(f'  {{"{prefix}",{size},"{digest}"}},')
        node=emit(source)
        rows.append(f'{{&segacd_program_bindings[{index}],&{node},0x{int(str(row["load_base"]),0):06X}u,'+
                    ('0' if row['cpu']=='MAIN' else '1')+'}')
    lines[2:2]=['static const SegaCDProgramImageBinding segacd_program_bindings[]={',*identities,'};']
    lines.append('static const SegaCDOriginalBinding segacd_original_bindings[]={'+','.join(rows)+'};')
    if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*',z80_symbol):raise ValueError('Invalid Z80 step symbol')
    lines+=[f'#include "{Path(z80_header).name}"',
            f'static void (*const segacd_catalog_z80_step)(void)={z80_symbol};']
    path=output/'segacd_app_catalog.h'
    text='\n'.join(lines)+'\n'
    if not path.exists() or path.read_text(encoding='utf-8')!=text:
        path.write_text(text,encoding='utf-8')
    return path
