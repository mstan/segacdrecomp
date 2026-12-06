# segacdrecomp

`segacdrecomp` is a shared engine for native recompilation of Sega CD games.
It coordinates the main and sub 68000 CPUs and implements the CD drive and
controller, CD audio and PCM, stamp graphics, DMA, disc images and backup RAM.
It builds as libraries and host tools that a game repository can pin as a Git
submodule.

## Sonic CD

[SonicCDRecomp](https://github.com/mstan/SonicCDRecomp) is the first consumer.
Its [shared engine build guide](https://github.com/mstan/SonicCDRecomp/blob/main/docs/BUILDING.md)
shows how to generate native catalogs from an owned BIOS and disc image and
build the playable game. The game repository supplies the input checks, catalog
recipe, title-specific rendering and loading hooks. The engines own the common
launcher, input preparation, build and packaging pipeline. A BIOS-only title
uses the same app/provider with a BIOS file and no disc requirement.
BIOS images, game media and generated catalogs stay in local build directories.

## Dependencies

- [segagenesisrecomp](https://github.com/mstan/segagenesisrecomp) provides the
  shared Genesis bus, VDP, audio and host code. Its submodule pins select the
  [68000 core](https://github.com/mstan/m68k-recomp-core) and
  [Z80 core](https://github.com/mstan/z80-recomp-core).
- Sega CD machine and catalog code lives here. The Genesis dependency provides
  shared components; its former Sega CD machine copy is retired separately.
  Shared hashing, media, audio, input, persistence and diagnostics use the
  providers selected by the pinned dependencies.
- The pinned dependencies require CMake 3.24+ and a C11 compiler. The host catalog tools
  and Python tests use Python 3.10+.
- A native SDL runner also uses a C++17 compiler, [SDL2](https://github.com/libsdl-org/SDL)
  and a pinned [recomp-ui](https://github.com/mstan/recomp-ui) runtime. Sonic CD
  pins the [Z80 generation frontend](https://github.com/mstan/smsggrecomp)
  alongside the engine.

## Build and use

```sh
git clone https://github.com/mstan/segacdrecomp.git
cd segacdrecomp
git submodule update --init external/segagenesisrecomp
git -C external/segagenesisrecomp submodule update --init external/m68k-recomp-core external/z80-recomp-core
cmake -S . -B build
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release --output-on-failure --timeout 0
```

Consumers can link `segacd::devices`, `segacd::disc_image` and `segacd::machine`
through CMake. Titles call Genesis's `genesisrecomp_add_title` with the Sega CD
machine provider in `cmake/SegaCDTitle.cmake`. `title.json` declares original
inputs, recipe, artwork and hook bodies. `SEGACD_BUILD_TOOLS` makes the host generators and BIOS discovery
probe available independently. The probe runs the original program for catalog
discovery. The normal app tries guarded compiled catalogs first and runs a
counted portable fallback for missing or changed instructions on all three CPUs.

Windows builds use MinGW and Ninja. `GENESIS_BUILD_PROFILE=quick` is the
default for local development and review; `release` selects optimized player
builds through the same Genesis engine policy. The common title builder invokes
the Sega CD input provider automatically. `GENESIS_EXECUTION_PROFILE=hle` is the
default; `lle` and `qa-stop` are explicit named build selections.

The shared [license](LICENSE.md), [recompiler license](LICENSE-recompiler) and
[ares notice](runner/cd/ARES-LICENSE.txt) accompany the extracted code.

Catalog generation pins Z80 reachable instruction bytes in the title recipe.
It walks reset, IM1, NMI and direct control flow with the pinned shared decoder;
additional indirect targets are title data. Unobserved indirect sites are
reported. Whole-RAM capture hashes record provenance and are not code pins.
`--z80-decoder` can select the built `segacd_z80_code_map` tool; otherwise the
generator builds that target beside its 68000 generator when necessary.

Generated 68000 descriptors contain zero expected words. Private build-tree
instruction maps supply audit words; verified original-input images supply
runtime guard words before catalog registration. `--resume` checks original
inputs, procedure identity, artifact integrity and fixed code pins. Producer
hashes identify the historical producer, without requiring it to be the newest
tool. After reviewing an emitter change, `--refresh-generator` regenerates
metadata incrementally and preserves unchanged operation files and objects.
Runtime bindings are derived from the selected originals using qualified file
extents and vectors. Diagnostic-only captured images are excluded from native
registration; reached sites use the counted fallback. Runtime input buffers,
captures and instruction maps are never release resources.

## Release tools

Use `external/segagenesisrecomp/tools/package_title.py` for all title packages.
It owns source/build quality, explicit resources, transitive runtime closure,
library/font notices, converter freezing and archive policy. Quick builds are
not release candidates. Select the release profile explicitly and ship no
original firmware/media, generated source, private captures or personal saves.
