cmake_minimum_required(VERSION 3.22)
project(EU4PerfAccelerator LANGUAGES C CXX)

# Enforce static CRT (/MT) across every target and third-party subproject
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

set(OUT_DIR "${CMAKE_SOURCE_DIR}/src/build")
set(PDX_PGO_MODE "OFF" CACHE STRING "Optional MSVC PGO mode: OFF|GEN|USE")

# Shared baseline x86-64 C++20 compiler flags (NEVER add /arch:AVX2 or /fp:fast here!)
add_library(perf_baseline_opts INTERFACE)
target_compile_features(perf_baseline_opts INTERFACE cxx_std_20)
target_compile_options(perf_baseline_opts INTERFACE
    /nologo /O2 /Zi /W4 /wd4324 /utf-8 /EHsc /fp:precise
)

# ==============================================================================
# Core SDK Submodules (GPL-3.0): algo_core, sig_engine, engine_core, clausewitz_kit
# ==============================================================================
set(ALGO_CORE_DIR   "${CMAKE_SOURCE_DIR}/sdk/algo_core"      CACHE PATH "" FORCE)
set(SIG_ENGINE_DIR  "${CMAKE_SOURCE_DIR}/sdk/sig_engine"     CACHE PATH "" FORCE)
set(ENGINE_CORE_DIR "${CMAKE_SOURCE_DIR}/sdk/engine_core"    CACHE PATH "" FORCE)
set(THIRD_PARTY_DIR "${CMAKE_SOURCE_DIR}/src/third_party"    CACHE PATH "" FORCE)

add_subdirectory("${ALGO_CORE_DIR}"                  "${CMAKE_BINARY_DIR}/algo_core")
add_subdirectory("${SIG_ENGINE_DIR}"                 "${CMAKE_BINARY_DIR}/sig_engine")
add_subdirectory("${ENGINE_CORE_DIR}"                "${CMAKE_BINARY_DIR}/engine_core")
add_subdirectory("${CMAKE_SOURCE_DIR}/sdk/clausewitz_kit" "${CMAKE_BINARY_DIR}/clausewitz_kit")

# ==============================================================================
# EU4 Thin Game Plugin -> src/build/eu4_perf_accel.dll
# ==============================================================================
add_library(eu4_perf_accel SHARED
    src/games/eu4/plugin_main.cpp
    src/games/eu4/abi/eu4_sigs.cpp
    src/games/eu4/native/rk_accel.cpp
    src/games/eu4/native/parser_accel.cpp
    src/games/eu4/native/zip_accel.cpp
    src/games/eu4/native/mp_transfer_accel.cpp
    src/games/eu4/native/frame_governor.cpp
    src/games/eu4/native/thread_pool_accel.cpp
    src/games/eu4/native/sim_cache.cpp
    src/games/eu4/native/path_range_accel.cpp
    src/games/eu4/native/calcmod_accel.cpp
    src/games/eu4/native/render_accel.cpp
    src/games/eu4/script/var_accel.cpp
    src/games/eu4/script/mt_custom.cpp
    src/games/eu4/diag/deep_xray.cpp
    src/games/eu4/eu4_perf_accel.rc
)
target_include_directories(eu4_perf_accel PRIVATE
    "${CMAKE_SOURCE_DIR}/src/games/eu4"
    "${CMAKE_SOURCE_DIR}/src/games/eu4/abi"
    "${CMAKE_SOURCE_DIR}/src/games/eu4/native"
    "${CMAKE_SOURCE_DIR}/src/games/eu4/script"
    "${CMAKE_SOURCE_DIR}/src/games/eu4/diag"
)
target_link_libraries(eu4_perf_accel PRIVATE
    perf_baseline_opts
    clausewitz_kit algo_core engine_core sig_engine
    mimalloc_static zlibstatic libdeflate_static
    advapi32 psapi user32
)
target_link_options(eu4_perf_accel PRIVATE /NOIMPLIB /NOEXP /CETCOMPAT /DEBUG /OPT:REF /OPT:ICF)
if(MSVC)
    string(TOUPPER "${PDX_PGO_MODE}" _pdx_pgo_mode)
    if(_pdx_pgo_mode STREQUAL "GEN")
        target_compile_options(eu4_perf_accel PRIVATE /GL)
        target_link_options(eu4_perf_accel PRIVATE "/LTCG:PGI" "/PGD:${CMAKE_CURRENT_BINARY_DIR}/eu4_perf_accel.pgd")
    elseif(_pdx_pgo_mode STREQUAL "USE")
        target_compile_options(eu4_perf_accel PRIVATE /GL)
        target_link_options(eu4_perf_accel PRIVATE "/LTCG:PGO" "/PGD:${CMAKE_CURRENT_BINARY_DIR}/eu4_perf_accel.pgd")
    endif()
endif()
set_target_properties(eu4_perf_accel PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${OUT_DIR}"
)

# ==============================================================================
# Offline Verification Suite -> src/build/test_offline.exe
# ==============================================================================
add_executable(test_offline
    src/tests/test_offline.cpp
    src/games/eu4/abi/eu4_sigs.cpp
    src/games/eu4/native/parser_accel.cpp
    src/games/eu4/native/zip_accel.cpp
    src/games/eu4/native/mp_transfer_accel.cpp
    src/games/eu4/native/sim_cache.cpp
)
target_include_directories(test_offline PRIVATE
    "${CMAKE_SOURCE_DIR}/src/games/eu4/abi"
    "${CMAKE_SOURCE_DIR}/src/games/eu4/native"
    "${CMAKE_SOURCE_DIR}/src/games/eu4/script"
    "${CMAKE_SOURCE_DIR}/src/games/eu4/diag"
)
target_link_libraries(test_offline PRIVATE
    perf_baseline_opts
    clausewitz_kit algo_core engine_core sig_engine
    mimalloc_static zlibstatic libdeflate_static
    advapi32 psapi user32
)
set_target_properties(test_offline PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${OUT_DIR}"
)

# ==============================================================================
# Standalone 4-SDK Unit Test -> src/build/test_engines_standalone.exe
# ==============================================================================
add_executable(test_engines_standalone
    src/tests/test_engines_standalone.cpp
)
target_link_libraries(test_engines_standalone PRIVATE
    perf_baseline_opts
    clausewitz_kit algo_core engine_core sig_engine
    mimalloc_static zlibstatic libdeflate_static
    advapi32 psapi
)
set_target_properties(test_engines_standalone PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${OUT_DIR}"
)

# ==============================================================================
# Open-Source Transparent Plugin Loader -> src/build/version.dll (kernel32 ONLY)
# ==============================================================================
set(VERSION_THUNKS_OBJ "${CMAKE_BINARY_DIR}/version_thunks.obj")
file(RELATIVE_PATH VERSION_THUNKS_REL "${CMAKE_SOURCE_DIR}" "${VERSION_THUNKS_OBJ}")
add_custom_command(
    OUTPUT  "${VERSION_THUNKS_OBJ}"
    COMMAND ml64 /nologo /c /Fo"${VERSION_THUNKS_REL}" "sdk/engine_core/src/loader/version_thunks.asm"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    DEPENDS "${CMAKE_SOURCE_DIR}/sdk/engine_core/src/loader/version_thunks.asm"
    COMMENT "Assembling version_thunks.asm (ml64)"
)
add_library(version_proxy SHARED
    sdk/engine_core/src/loader/version_proxy.cpp
    sdk/engine_core/src/loader/version_proxy.rc
    "${VERSION_THUNKS_OBJ}"
)
target_include_directories(version_proxy PRIVATE "${CMAKE_SOURCE_DIR}/sdk/engine_core/src/loader")
target_compile_definitions(version_proxy PRIVATE ENG_PROXY_TARGET_EXE=L"eu4.exe")
target_compile_options(version_proxy PRIVATE /nologo /O2 /W4 /utf-8)
target_link_options(version_proxy PRIVATE /NOIMPLIB /NOEXP "/DEF:${CMAKE_SOURCE_DIR}/sdk/engine_core/src/loader/version_proxy.def")
target_link_libraries(version_proxy PRIVATE kernel32)
set_target_properties(version_proxy PROPERTIES
    OUTPUT_NAME "version"
    RUNTIME_OUTPUT_DIRECTORY "${OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${OUT_DIR}"
)
