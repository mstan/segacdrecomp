"""Sega CD input-generation extension for the common title builder.

This prepares inputs and returns CMake arguments. The common builder owns
configuration, compilation, resources and packaging of the title itself.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import shutil
import owned_inputs
from shared_media import disc_image


def run(argv):
    print('+',subprocess.list2cmdline([str(v) for v in argv]),flush=True)
    subprocess.run([str(v) for v in argv],check=True)


def executable(directory,name):
    suffix='.exe' if os.name=='nt' else ''
    for relative in (name+suffix,'Release/'+name+suffix,'bin/'+name+suffix):
        path=directory/relative
        if path.is_file():return path
    raise ValueError('Missing generated tool '+name)


def prepare(request):
    engine=Path(__file__).resolve().parents[2]
    genesis=engine/'external/segagenesisrecomp'
    title=Path(request['title'])
    manifest=json.loads((title/'title.json').read_text(encoding='utf-8'))
    if len(request['roms'])!=1:raise ValueError('This machine provider prepares one disc at a time')
    bios=Path(request['inputs']['BIOS']).resolve(strict=True)
    disc=Path(request['roms'][0]).resolve(strict=True)
    build=Path(request['build_dir']);work=build.parent
    cmake=request['cmake'];jobs=str(request['jobs'])
    if disc.suffix.lower()=='.cue':
        disc=disc_image.prepare_cached(disc,work/'owned-inputs')
    if disc.suffix.lower()!='.sgcd':raise ValueError('Select an SGCD image or the original CUE/BIN set')
    recipe_path=(title/manifest['native_recipe']).resolve(strict=True)
    native=work/'native';tools=work/'tools';z80_build=work/'z80-frontend'
    frontend=(title/manifest['z80_frontend']).resolve(strict=True)
    seeds=(title/manifest['native_seeds']).resolve(strict=True) if manifest.get('native_seeds') else None
    # Host generators: incremental builds of the pinned engine. Every
    # generated module is content-keyed, so unchanged modules are reused.
    run([cmake,'-S',engine,'-B',tools,'-G','Ninja','-DBUILD_TESTING=OFF','-DSEGACD_BUILD_TOOLS=ON',
        '-DCMAKE_BUILD_TYPE=Release','-DGENESIS_BUILD_PROFILE=quick'])
    run([cmake,'--build',tools,'--target','segacd_native_recompiler','segacd_bios_floor_probe',
        'segacd_z80_code_map','--parallel',jobs])
    run([cmake,'-S',frontend/'recompiler','-B',z80_build,'-G','Ninja',
        '-DCMAKE_BUILD_TYPE=Release','-DRECOMP_SHARED_CORE_ROOT='+str(genesis/'external')])
    run([cmake,'--build',z80_build,'--target','SmsRecomp','--parallel',jobs])
    command=[sys.executable,engine/'tools/segacd/native_modules.py',
        '--recipe',recipe_path,'--bios',bios,'--disc',disc,
        '--generator',executable(tools,'segacd_native_recompiler'),
        '--probe',executable(tools,'segacd_bios_floor_probe'),
        '--z80-generator',executable(z80_build,'SmsRecomp'),
        '--z80-decoder',executable(tools,'segacd_z80_code_map'),
        '--source-root',engine,'--cmake',cmake,'--output-dir',native,'--parallel',jobs]
    if seeds:command+=['--seeds',seeds]
    run(command)
    if manifest.get('blank_backup'):
        seed=manifest['blank_backup']
        source=native/'captures'/seed['profile']/seed['relative_file']
        if not source.resolve().is_relative_to((native/'captures').resolve()) or (
                source.stat().st_size!=8192 or owned_inputs.sha256_file(source)!=seed['sha256']):
            raise ValueError('The empty backup seed is not qualified')
        shutil.copyfile(source,build/'segacd-empty-backup.brm')
    program=next(p for p in manifest['programs'] if p['target']==request['programs'][0])
    return {'cmake_args':['-DSEGACD_NATIVE_DIR='+str(native),
        '-DGENESIS_BUILD_ROM_'+program['prefix']+'='+str(disc)]}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--request',required=True,type=Path)
    parser.add_argument('--result',required=True,type=Path)
    args=parser.parse_args()
    result=prepare(json.loads(args.request.read_text(encoding='utf-8')))
    args.result.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')


if __name__=='__main__':main()
