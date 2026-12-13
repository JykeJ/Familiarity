cmake_minimum_required(VERSION 3.21)

project(Familiarity VERSION 0.1.0 LANGUAGES CXX)

# NG's test suite defaults ON and would otherwise demand Catch2.
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)

# Patch-safety bookkeeping is not needed for this plugin.
set(SKSE_SUPPORT_PATCH_SAFETY OFF CACHE BOOL "" FORCE)

# Static CRT so the DLL has no Microsoft Visual C++ Redistributable dependency.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded" CACHE STRING "" FORCE)

# CommonLibSSE-NG (alandtse/CommonLibVR, branch ng). Clone it into refs/CommonLibVR
# (see BUILD.md), or point FAMILIARITY_COMMONLIB_DIR at a checkout elsewhere.
set(FAMILIARITY_COMMONLIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/refs/CommonLibVR"
    CACHE PATH "CommonLibSSE-NG checkout (alandtse/CommonLibVR, branch ng)")

# Keep the builder's local paths out of the compiled binary. MSVC embeds source
# file paths in exception-handling metadata and debug info; map the two roots to
# neutral virtual paths so release DLLs do not expose the builder's home directory.
if(MSVC)
    add_compile_options("/experimental:deterministic")
    file(TO_NATIVE_PATH "${FAMILIARITY_COMMONLIB_DIR}" _fam_commonlib_native)
    file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}" _fam_source_native)
    add_compile_options("/pathmap:${_fam_commonlib_native}=C:\\src\\CommonLibVR")
    add_compile_options("/pathmap:${_fam_source_native}=C:\\src\\Familiarity")
endif()

add_subdirectory("${FAMILIARITY_COMMONLIB_DIR}" commonlib)

# A plain source add_subdirectory does NOT define add_commonlibsse_plugin.
if(NOT COMMAND add_commonlibsse_plugin)
    include("${FAMILIARITY_COMMONLIB_DIR}/cmake/CommonLibSSE.cmake")
endif()

add_commonlibsse_plugin(Familiarity AUTHOR "jykej" SOURCES
    src/plugin.cpp
    src/skyrimnet_bridge.cpp
    src/config.cpp
    src/keys.cpp
    src/rules.cpp
    src/mirror.cpp
    src/names.cpp
    src/store.cpp
    src/serialize.cpp
    src/tracker.cpp
    src/bond.cpp
    src/metrics.cpp)

target_compile_features(Familiarity PRIVATE cxx_std_23)
target_compile_options(Familiarity PRIVATE /Zc:preprocessor /W4 /permissive-)
target_precompile_headers(Familiarity PRIVATE src/pch.h)
target_include_directories(Familiarity PRIVATE src)

find_package(nlohmann_json CONFIG REQUIRED)
target_link_libraries(Familiarity PRIVATE nlohmann_json::nlohmann_json)

# Optional deploy: pass -DFAMILIARITY_MOD_DIR="<MO2 mod folder root>" at configure
# time. Empty (the default) means no deploy and the build artifacts stay in the
# build tree. When set, the target copies the built DLL (and its PDB, when
# present) into <mod>/SKSE/Plugins and the repo's Data-shaped `mod/` tree into
# <mod>/. deploy.cmake guards the PDB copy so a missing PDB cannot fail the build.
set(FAMILIARITY_MOD_DIR ""
    CACHE PATH "Optional deploy target: an MO2 mod folder root. Empty = no deploy.")
if(FAMILIARITY_MOD_DIR)
    set(FAMILIARITY_DEPLOY_DIR "${FAMILIARITY_MOD_DIR}/SKSE/Plugins")
    set(FAMILIARITY_MOD_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/mod")
    add_custom_target(Familiarity_deploy ALL
        COMMAND ${CMAKE_COMMAND}
            "-DSRC_DLL=$<TARGET_FILE:Familiarity>"
            "-DSRC_PDB=$<TARGET_PDB_FILE:Familiarity>"
            "-DDEST_DIR=${FAMILIARITY_DEPLOY_DIR}"
            "-DMOD_SRC_DIR=${FAMILIARITY_MOD_SRC_DIR}"
            "-DMOD_DEST_DIR=${FAMILIARITY_MOD_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/deploy.cmake"
        DEPENDS Familiarity
        COMMENT "Deploying Familiarity.dll + mod content to ${FAMILIARITY_MOD_DIR}"
        VERBATIM)
else()
    message(STATUS "Familiarity: FAMILIARITY_MOD_DIR not set - deploy skipped (build artifacts stay in the build tree)")
endif()
