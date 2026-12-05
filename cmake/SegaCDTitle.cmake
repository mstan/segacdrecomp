# Companion machine provider for the common Genesis title/build pipeline.
include_guard(GLOBAL)
get_filename_component(SEGACD_APP_ENGINE "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(SEGACD_APP_SOURCE_ROOT "${SEGACD_APP_ENGINE}" CACHE PATH "Optional same-revision engine source for incremental development")
function(genesisrecomp_machine_segacd program input_rom)
    file(SHA256 "${input_rom}" identity)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," identity "${identity}")
    file(WRITE "${CMAKE_BINARY_DIR}/segacd_primary_input.h"
        "static const uint8_t segacd_primary_sha256[][32]={{${identity}}};\n")
    set(SEGACD_BUILD_NATIVE_RUNNER OFF CACHE BOOL "" FORCE)
    set(SEGACD_BUILD_NATIVE_PROGRAM ON CACHE BOOL "" FORCE)
    add_subdirectory("${SEGACD_APP_SOURCE_ROOT}" "${CMAKE_BINARY_DIR}/runtime" EXCLUDE_FROM_ALL)
    get_target_property(incs segacd_owned_native_program INCLUDE_DIRECTORIES)
    get_target_property(defs segacd_bios_dual_probe COMPILE_DEFINITIONS)
    set_property(GLOBAL PROPERTY SEGACD_APP_INCLUDES "${incs}")
    set_property(GLOBAL PROPERTY SEGACD_APP_DEFINITIONS "${defs}")
    set(cd "${SEGACD_APP_SOURCE_ROOT}/runner/cd")
    set(gr "${RECOMP_ROOT}/runner")
    set(runner "${cd}/app.c" "${cd}/app_frontend.c" "${cd}/presentation.c" "${cd}/presentation_ui.c"
      "${cd}/bios_services.c" "${cd}/bios_tables.c" "${cd}/backup.c" "${cd}/audio_mix.c" "${cd}/audio_native.c" "${cd}/debug.c"
      "${gr}/video/genesis_raster_jobs.c" "${gr}/video/genesis_hd_gpu.c"
      "${gr}/audio.c" "${gr}/engine_worker.c" "${gr}/host_stream.c" "${gr}/persist_writer.c" "${gr}/host_atomic_file.c"
      "${gr}/app_launcher.c" "${gr}/app_config.c" "${gr}/input_map.c"
      "${gr}/gamepad.c" "${gr}/preloaded_mods.cpp" "${gr}/host_wait.c"
      "${gr}/audio/sn76489.c" "${gr}/audio/ym2612_ymfm.cpp"
      "${gr}/external/ymfm/src/ymfm_opn.cpp" "${gr}/external/ymfm/src/ymfm_ssg.cpp"
      "${gr}/external/ymfm/src/ymfm_adpcm.cpp" "${gr}/external/ymfm/src/ymfm_pcm.cpp")
    set(runner "${runner}" PARENT_SCOPE)
    set(generated "" PARENT_SCOPE)
    set(generated_TARGET segacd_owned_native_program PARENT_SCOPE)
    set(generated_DIR "${SEGACD_BIOS_PROBE_MODULE_DIR}" PARENT_SCOPE)
    set(generated_ROM "${input_rom}" PARENT_SCOPE)
    set(generated_CODE_MAP "${SEGACD_BIOS_PROBE_MODULE_DIR}/segacd_bios_code.map" PARENT_SCOPE)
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
        GENESIS_HD_JOBS=1 GENESIS_ENGINE_WORKERS=$<BOOL:${GENESIS_ENGINE_WORKERS}>)
    target_compile_definitions(segacd_machine PRIVATE GENESIS_HD_JOBS=1
        GENESIS_ENGINE_WORKERS=$<BOOL:${GENESIS_ENGINE_WORKERS}>)
    target_link_libraries(${target} PRIVATE segacd_owned_native_program segacd_machine segacd_disc_image SDL2::SDL2)
    include("${RECOMP_ROOT}/cmake/GenesisRecompOptimization.cmake")
    genesisrecomp_native_optimization(${target})
    set_property(TARGET ${target} PROPERTY GENESIS_COMPANION_ROOT "${SEGACD_APP_ENGINE}")
    set_property(TARGET ${target} PROPERTY RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/runtime")
    if(NOT WIN32)
        target_link_libraries(${target} PRIVATE m)
    endif()
endfunction()
