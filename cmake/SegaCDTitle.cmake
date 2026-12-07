# Companion machine provider for the common Genesis title/build pipeline.
include_guard(GLOBAL)
get_filename_component(SEGACD_APP_ENGINE "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(SEGACD_APP_SOURCE_ROOT "${SEGACD_APP_ENGINE}" CACHE PATH "Optional same-revision engine source for incremental development")
function(genesisrecomp_machine_segacd program input_rom)
    _genesis_title_get(bios_only "${program}" OFF bios_only)
    file(SHA256 "${input_rom}" identity)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," identity "${identity}")
    file(WRITE "${CMAKE_BINARY_DIR}/segacd_primary_input.h"
        "#define SEGACD_PRIMARY_SHA256 {{${identity}}}\n")
    _genesis_title_get(blank_seed_sha "${_gt_manifest}" "" blank_backup sha256)
    file(APPEND "${CMAKE_BINARY_DIR}/segacd_primary_input.h"
        "#define SEGACD_BLANK_BACKUP_SHA256 \"${blank_seed_sha}\"\n")
    set(SEGACD_BUILD_NATIVE_RUNNER OFF CACHE BOOL "" FORCE)
    if(bios_only)
        set(SEGACD_BUILD_NATIVE_PROGRAM OFF CACHE BOOL "" FORCE)
    else()
        set(SEGACD_BUILD_NATIVE_PROGRAM ON CACHE BOOL "" FORCE)
    endif()
    add_subdirectory("${SEGACD_APP_SOURCE_ROOT}" "${CMAKE_BINARY_DIR}/runtime" EXCLUDE_FROM_ALL)
    if(bios_only)
        # BIOS titles use the identical machine/app. Only their data set lacks
        # disc programs; RAM-loaded code uses the ordinary counted fallback.
        set(bios_output "${CMAKE_BINARY_DIR}/generated/bios")
        set(bios_sources "${bios_output}/segacd_bios_module.c")
        foreach(part RANGE 0 31)
            if(part LESS 10)
                set(part "0${part}")
            endif()
            list(APPEND bios_sources "${bios_output}/segacd_bios_part${part}.c")
        endforeach()
        add_custom_command(OUTPUT ${bios_sources} "${bios_output}/segacd_bios.h"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${bios_output}"
            COMMAND segacd_module_recompiler "${input_rom}" "${bios_output}" segacd_bios 0 --all
            DEPENDS segacd_module_recompiler "${input_rom}" VERBATIM)
        add_library(segacd_owned_native_program OBJECT ${bios_sources})
        set_property(TARGET segacd_owned_native_program PROPERTY GENESIS_NATIVE_IPO_DISABLED TRUE)
        target_include_directories(segacd_owned_native_program PRIVATE "${bios_output}")
        target_link_libraries(segacd_owned_native_program PRIVATE segacd_machine)
        set(incs "${bios_output}")
        set(defs "")
    else()
        get_target_property(incs segacd_owned_native_program INCLUDE_DIRECTORIES)
        get_target_property(defs segacd_bios_dual_probe COMPILE_DEFINITIONS)
        set(bios_output "${SEGACD_BIOS_PROBE_MODULE_DIR}")
    endif()
    set_property(GLOBAL PROPERTY SEGACD_APP_INCLUDES "${incs}")
    set_property(GLOBAL PROPERTY SEGACD_APP_DEFINITIONS "${defs}")
    set(cd "${SEGACD_APP_SOURCE_ROOT}/runner/cd")
    set(gr "${RECOMP_ROOT}/runner")
    set(runner "${cd}/app.c" "${cd}/app_frontend.c" "${cd}/app_import.cpp" "${cd}/app_diagnostics.c" "${cd}/app_mods.cpp" "${cd}/presentation.c" "${cd}/presentation_ui.c"
      "${cd}/bios_services.c" "${cd}/bios_tables.c" "${cd}/backup.c" "${cd}/audio_mix.c" "${cd}/audio_native.c"
      "${gr}/video/genesis_raster_jobs.c" "${gr}/video/genesis_hd_gpu.c"
      "${gr}/audio.c" "${gr}/engine_worker.c" "${gr}/host_stream.c" "${gr}/persist_writer.c" "${gr}/host_atomic_file.c"
      "${gr}/app_launcher.c" "${gr}/app_config.c" "${gr}/input_map.c"
      "${gr}/gamepad.c" "${gr}/preloaded_mods.cpp" "${gr}/host_wait.c" "${gr}/build_quality.c"
      "${gr}/audio/sn76489.c" "${gr}/audio/ym2612_ymfm.cpp"
      "${gr}/external/ymfm/src/ymfm_opn.cpp" "${gr}/external/ymfm/src/ymfm_ssg.cpp"
      "${gr}/external/ymfm/src/ymfm_adpcm.cpp" "${gr}/external/ymfm/src/ymfm_pcm.cpp")
    if(NOT GENESIS_BUILD_PROFILE STREQUAL "release")
        list(APPEND runner "${cd}/debug.c")
    endif()
    if(NOT bios_only)
        list(APPEND runner "${cd}/original_inputs.cpp" "${cd}/catalog_program.c")
        get_filename_component(bundle "${SEGACD_BIOS_PROBE_MODULE_DIR}/../../.." ABSOLUTE)
        list(APPEND incs "${bundle}")
        set_property(GLOBAL PROPERTY SEGACD_APP_INCLUDES "${incs}")
    endif()
    set(runner "${runner}" PARENT_SCOPE)
    # The shared build-info header stamps this companion commit beside the
    # title, engine and UI commits (build_quality.c, release packaging).
    set(GENESIS_COMPANION_ROOT "${SEGACD_APP_ENGINE}" PARENT_SCOPE)
    set(generated "" PARENT_SCOPE)
    set(generated_TARGET segacd_owned_native_program PARENT_SCOPE)
    set(generated_DIR "${bios_output}" PARENT_SCOPE)
    set(generated_ROM "${input_rom}" PARENT_SCOPE)
    set_property(GLOBAL PROPERTY SEGACD_RELEASE_INPUT "${input_rom}")
    set_property(GLOBAL PROPERTY SEGACD_RELEASE_BIOS_ONLY "${bios_only}")
    set_property(GLOBAL PROPERTY SEGACD_RELEASE_BIOS_MAP "${bios_output}/segacd_bios_code.map")
    set(generated_CODE_MAP "${CMAKE_BINARY_DIR}/segacd-release-inputs.json" PARENT_SCOPE)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/runtime" PARENT_SCOPE)
endfunction()
function(genesisrecomp_machine_segacd_target target program)
    get_property(incs GLOBAL PROPERTY SEGACD_APP_INCLUDES)
    get_property(defs GLOBAL PROPERTY SEGACD_APP_DEFINITIONS)
    set(cd "${SEGACD_APP_SOURCE_ROOT}/runner/cd")
    set(gr "${RECOMP_ROOT}/runner")
    target_include_directories(${target} PRIVATE ${incs} "${CMAKE_BINARY_DIR}" "${cd}" "${gr}" "${gr}/include"
        "${gr}/video" "${gr}/external/ymfm/src" "${RECOMP_ROOT}/recompiler/src"
        "${RECOMP_ROOT}/runner/external/clownmdemu" ${SDL2_PARENT_INCLUDE_DIRS})
    target_compile_definitions(${target} PRIVATE ${defs} _CRT_SECURE_NO_WARNINGS
        SEGACD_ENABLE_QA=$<NOT:$<STREQUAL:${GENESIS_BUILD_PROFILE},release>>
        GENESIS_HD_JOBS=1 GENESIS_ENGINE_WORKERS=$<BOOL:${GENESIS_ENGINE_WORKERS}>)
    target_compile_definitions(segacd_machine PRIVATE GENESIS_HD_JOBS=1
        GENESIS_ENGINE_WORKERS=$<BOOL:${GENESIS_ENGINE_WORKERS}>)
    target_link_libraries(${target} PRIVATE segacd_owned_native_program segacd_machine segacd_disc_image SDL2::SDL2 recomp-diagnostics-core::core)
    include("${RECOMP_ROOT}/cmake/GenesisRecompOptimization.cmake")
    genesisrecomp_native_optimization(${target})
    if(NOT TARGET segacd_app_mods_test)
        add_executable(segacd_app_mods_test EXCLUDE_FROM_ALL
            "${SEGACD_APP_ENGINE}/tests/segacd/app_mods_test.cpp" "${cd}/app_mods.cpp")
        target_include_directories(segacd_app_mods_test PRIVATE "${cd}" "${gr}" "${gr}/video"
            "${gr}/include" "${gr}/external/clownmdemu"
            "${RECOMP_ROOT}/external/m68k-recomp-core/runtime"
            "${RECOMP_ROOT}/external/m68k-recomp-core/common"
            "${RECOMP_ROOT}/external/m68k-recomp-core/profiles/genesis"
            "${RECOMP_ROOT}/external/z80-recomp-core/include"
            "${SEGACD_APP_ENGINE}/external/recomp-image-core/include")
        target_compile_features(segacd_app_mods_test PRIVATE cxx_std_17)
        target_link_libraries(segacd_app_mods_test PRIVATE recomp-mod-core::core)
    endif()
    # Each original has its own maps; a disc is never paired with the BIOS map.
    get_property(original GLOBAL PROPERTY SEGACD_RELEASE_INPUT)
    get_property(bios_only GLOBAL PROPERTY SEGACD_RELEASE_BIOS_ONLY)
    get_property(bios_map GLOBAL PROPERTY SEGACD_RELEASE_BIOS_MAP)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(release_args --bios "${original}" --bios-map "${bios_map}")
    if(NOT bios_only)
        get_filename_component(catalogs "${bios_map}/../../../.." ABSOLUTE)
        _genesis_title_get(recipe "${_gt_manifest}" "" native_recipe)
        get_filename_component(title_source "${_GT_MANIFEST}" DIRECTORY)
        set(release_args --bios "${GENESIS_BUILD_INPUT_BIOS}" --disc "${original}"
            --catalogs "${catalogs}" --recipe "${title_source}/${recipe}")
    endif()
    add_dependencies(${target} M68kStepRecomp)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${Python3_EXECUTABLE}" -B "${SEGACD_APP_ENGINE}/tools/segacd/release_inputs.py"
            ${release_args} --decoder "$<TARGET_FILE:M68kStepRecomp>"
            --output "${CMAKE_BINARY_DIR}/segacd-release-inputs.json"
        VERBATIM)
    set_property(TARGET ${target} PROPERTY GENESIS_COMPANION_ROOT "${SEGACD_APP_ENGINE}")
    set_property(TARGET ${target} PROPERTY RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/runtime")
    if(NOT WIN32)
        target_link_libraries(${target} PRIVATE m)
    endif()
endfunction()
