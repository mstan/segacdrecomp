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
import native_catalog_build
import owned_native_generate
import runtime_sources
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


def generation_python(engine):
    """SHA-256 of every Python source the generation step loads (this
    engine's and the pinned Genesis media provider's), by relative path."""
    import m68k_catalog,z80_native_generate,z80_reachable  # noqa: F401 - loaded by the generator
    own={Path(__file__).resolve(),Path(native_catalog_build.catalog_shards.__file__).resolve()}
    result={}
    for module in list(sys.modules.values()):
        path=getattr(module,'__file__',None)
        if not path:continue
        path=Path(path).resolve()
        if path.suffix=='.py' and path not in own and path.is_relative_to(engine):
            result[path.relative_to(engine).as_posix()]=native_catalog_build.sha256_file(path)
    return dict(sorted(result.items()))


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
    catalogs=work/'catalogs';tools=work/'tools';z80_build=work/'z80-frontend'
    frontend=(title/manifest['z80_frontend']).resolve(strict=True)
    def revision(path):
        return subprocess.check_output(['git','-C',str(path),'rev-parse','HEAD'],text=True).strip()
    def retained_source(directory,source):
        cache=directory/'CMakeCache.txt'
        if cache.is_file():
            for line in cache.read_text().splitlines():
                if line.startswith('CMAKE_HOME_DIRECTORY:INTERNAL='):
                    retained=Path(line.split('=',1)[1])
                    if revision(retained)!=revision(source) or subprocess.check_output(
                            ['git','-C',str(retained),'status','--porcelain','--untracked-files=no'],text=True).strip():
                        raise ValueError('Retained generator source differs from the pinned engine')
                    return retained
        return source
    # Generated catalogs are a function of their generators and inputs, not of
    # repository commits: the generator executables (rebuilt incrementally,
    # so an unchanged generator keeps its bytes), the Python generation code
    # actually loaded, the recipe and the two original inputs. A commit that
    # changes none of these regenerates nothing and recompiles nothing generated.
    tool_source=retained_source(tools,engine)
    z80_source=retained_source(z80_build,frontend/'recompiler')
    def build_tools(targets):
        if not (tools/'CMakeCache.txt').is_file():
            run([cmake,'-S',tool_source,'-B',tools,'-G','Ninja','-DBUILD_TESTING=OFF',
                '-DCMAKE_BUILD_TYPE=Release','-DGENESIS_BUILD_PROFILE=quick'])
        run([cmake,'--build',tools,'--target',*targets,'--parallel',jobs])
        if not (z80_build/'CMakeCache.txt').is_file():
            run([cmake,'-S',z80_source,'-B',z80_build,'-G','Ninja',
                '-DCMAKE_BUILD_TYPE=Release','-DRECOMP_SHARED_CORE_ROOT='+str(genesis/'external')])
        run([cmake,'--build',z80_build,'--target','SmsRecomp','--parallel',jobs])
    build_tools(['segacd_module_recompiler','segacd_z80_code_map'])
    hash_cache_path=work/'input-hash-cache.json'
    hash_cache=native_catalog_build.load_hash_cache(hash_cache_path)
    identity={'schema':'SegaCDGenerationIdentity2',
              'generators':{name:native_catalog_build.sha256_file(executable(directory,name))
                            for directory,name in ((tools,'segacd_module_recompiler'),
                                                   (tools,'segacd_z80_code_map'),(z80_build,'SmsRecomp'))},
              'python':generation_python(engine),
              'recipe':native_catalog_build.sha256_file(recipe_path),
              'bios':native_catalog_build.sha256_file_cached(bios,hash_cache),
              'disc':native_catalog_build.sha256_file_cached(disc,hash_cache)}
    native_catalog_build.save_hash_cache(hash_cache_path,hash_cache)
    provenance=catalogs/'generation-provenance.json'
    previous=json.loads(provenance.read_text(encoding='utf-8')) if provenance.is_file() else {}
    regenerate=previous.get('generator_identity')!=identity
    print('Generated catalogs '+('are regenerated: their generator or inputs changed' if regenerate else
          'are current for this generator and these inputs'),flush=True)
    if regenerate:
        # The discovery probe only records capture profiles, which are reused
        # by their own input stamp; it does not key the generated sources.
        build_tools(['segacd_module_recompiler','segacd_bios_floor_probe','segacd_z80_code_map'])
        run([sys.executable,engine/'tools/segacd/owned_native_generate.py',
            '--recipe',recipe_path,'--source-root',tool_source,'--bios',bios,'--disc',disc,
            '--generator',executable(tools,'segacd_module_recompiler'),
            '--probe',executable(tools,'segacd_bios_floor_probe'),
            '--z80-generator',executable(z80_build,'SmsRecomp'),
            '--z80-decoder',executable(tools,'segacd_z80_code_map'),
            '--output-dir',catalogs,'--cmake',cmake,'--parallel',jobs,'--resume','--refresh-generator'])
        refreshed=json.loads(provenance.read_text(encoding='utf-8'))
        refreshed['generator_identity']=identity
        provenance.write_text(json.dumps(refreshed,indent=2)+'\n',encoding='utf-8')
    report=json.loads((catalogs/'generation-provenance.json').read_text(encoding='utf-8'))
    if report['recipe_sha256']!=native_catalog_build.sha256_file(recipe_path):
        raise ValueError('Retained catalog recipe differs; select its matching catalog workspace')
    inventory=json.loads((catalogs/'owned-programs/owned-program-manifest.json').read_text(encoding='utf-8'))
    inventory['_bios_sha256']=report['owned_inputs']['bios_sha256']
    z80_dir=next(Path(row.split('|')[1]) for row in (catalogs/'base-catalogs.txt').read_text().splitlines()
                 if row.startswith('Z80|'))
    z80_header=next(z80_dir.glob('*_step.h'))
    runtime_sources.write_runtime_sources(catalogs,report['m68k_catalogs'],
        owned_native_generate.load_recipe(recipe_path)['images'],inventory,disc,
        {'generated':{'header':{'path':str(z80_header)}}})
    if manifest.get('blank_backup'):
        seed=manifest['blank_backup']
        source=catalogs/'captures'/seed['profile']/seed['relative_file']
        if not source.resolve().is_relative_to((catalogs/'captures').resolve()) or (
                source.stat().st_size!=8192 or native_catalog_build.sha256_file(source)!=seed['sha256']):
            raise ValueError('The empty backup seed is not qualified')
        shutil.copyfile(source,build/'segacd-empty-backup.brm')
    if os.name=='nt':sdl=genesis/'runner/external/SDL2/SDL2-2.28.5/cmake'
    else:sdl=Path(subprocess.check_output(['pkg-config','--variable=libdir','sdl2'],text=True).strip())/'cmake/SDL2'
    run([sys.executable,engine/'tools/segacd/native_catalog_build.py','--source-root',engine,
        '--consumer-root',title,'--bios',bios,'--disc',disc,
        '--catalog-manifest',catalogs/'catalog-manifest.json','--base-catalogs',catalogs/'base-catalogs.txt',
        '--append-overlays',catalogs/'append-overlays.txt','--build-dir',build,'--sdl2-dir',sdl,
        '--profile',request['profile'],'--no-canonicalize-catalogs'])
    program=next(p for p in manifest['programs'] if p['target']==request['programs'][0])
    return {'cmake_args':['-C'+str(build/'segacd-native-initial-cache.cmake'),
        '-DGENESIS_BUILD_ROM_'+program['prefix']+'='+str(disc)]}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--request',required=True,type=Path)
    parser.add_argument('--result',required=True,type=Path)
    args=parser.parse_args()
    result=prepare(json.loads(args.request.read_text(encoding='utf-8')))
    args.result.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')


if __name__=='__main__':main()
