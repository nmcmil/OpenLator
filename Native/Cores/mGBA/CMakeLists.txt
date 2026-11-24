# Copyright (c) 2026 OpenLator contributors
# SPDX-License-Identifier: BSD-2-Clause

cmake_minimum_required(VERSION 3.28)
project(OpenLatorMGBA LANGUAGES C)

include(CheckCSourceCompiles)
include(FetchContent)
include(GNUInstallDirs)

# mGBA 0.10.2 still declares a CMake 3.1 policy baseline. CMake 4 refuses
# projects older than 3.5 unless the embedding project supplies a policy
# floor. Keep a user-provided, newer floor while making the pinned dependency
# configurable on current Fedora releases.
if(CMAKE_VERSION VERSION_GREATER_EQUAL 4.0)
    if(NOT DEFINED CMAKE_POLICY_VERSION_MINIMUM OR
       CMAKE_POLICY_VERSION_MINIMUM VERSION_LESS 3.5)
        set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
    endif()
endif()

set(_oe_mgba_repository_license
    "${CMAKE_CURRENT_LIST_DIR}/../../../../mGBA/LICENSE")
if(NOT EXISTS "${_oe_mgba_repository_license}")
    set(_oe_mgba_repository_license "")
endif()

set(OE_CORE_API_INCLUDE_DIR
    "${CMAKE_CURRENT_LIST_DIR}/../../CoreAPI/include"
    CACHE PATH "Directory containing openlator_core.h")
set(OE_MGBA_SOURCE_DIR "" CACHE PATH
    "Complete upstream-compatible mGBA source tree to build when no compatible system library exists")
option(OE_MGBA_FETCH_UPSTREAM
    "Download the pinned, checksum-verified upstream mGBA 0.10.2 engine when no local engine is supplied"
    OFF)
option(OE_MGBA_BUILD_TESTS
    "Build a core-ABI smoke test (requires OE_MGBA_TEST_ROM or the fetched upstream fixture)"
    OFF)
set(OE_MGBA_TEST_ROM "" CACHE FILEPATH
    "Legal GBA ROM used only by the adapter smoke test")
set(OE_MGBA_INCLUDE_DIR "" CACHE PATH
    "Manual mGBA include directory (used with OE_MGBA_LIBRARY)")
set(OE_MGBA_LIBRARY "" CACHE FILEPATH
    "Manual libmgba library (used with OE_MGBA_INCLUDE_DIR)")
set(OE_MGBA_TARGET "" CACHE STRING
    "Existing CMake target that provides the legacy OpenEmu-compatible mGBA engine")
set(OE_MGBA_ENGINE_DEFINITIONS "" CACHE STRING
    "Semicolon-separated mGBA ABI definitions for a manually supplied library (for example MINIMAL_CORE=1)")
set(OE_MGBA_BUNDLE_VERSION "" CACHE STRING
    "Core bundle version (defaults to the discovered engine version or 0.10.2)")
set(OE_MGBA_CORE_INSTALL_ROOT
    "${CMAKE_INSTALL_DATADIR}/openlator/Cores"
    CACHE STRING "CoreRegistry Cores directory, relative to the install prefix or absolute")
set(OE_MGBA_LICENSE_FILE "${_oe_mgba_repository_license}" CACHE FILEPATH
    "MPL-2.0 mGBA license file to include when distributing a vendored engine")

if(NOT EXISTS "${OE_CORE_API_INCLUDE_DIR}/openlator_core.h")
    message(FATAL_ERROR "OE_CORE_API_INCLUDE_DIR does not contain openlator_core.h")
endif()

set(_oe_mgba_target "")
set(_oe_mgba_version "unknown")
set(_oe_mgba_pkg_incompatible FALSE)

if(OE_MGBA_TARGET)
    if(NOT TARGET "${OE_MGBA_TARGET}")
        message(FATAL_ERROR "OE_MGBA_TARGET='${OE_MGBA_TARGET}' is not a CMake target")
    endif()
    set(_oe_mgba_target "${OE_MGBA_TARGET}")
endif()

# Some distributions provide a pkg-config file even though upstream mGBA does
# not currently install one. Prefer it when it describes the legacy mCore API
# used by the OpenEmu-vendored engine snapshot.
if(NOT _oe_mgba_target AND NOT OE_MGBA_FETCH_UPSTREAM AND
   NOT OE_MGBA_SOURCE_DIR AND NOT (OE_MGBA_INCLUDE_DIR AND OE_MGBA_LIBRARY))
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_search_module(MGBA QUIET IMPORTED_TARGET mgba libmgba)
        if(MGBA_FOUND)
            set(CMAKE_REQUIRED_LIBRARIES PkgConfig::MGBA)
            check_c_source_compiles([[
                #include <stddef.h>
                #if defined(__has_include)
                #if __has_include(<mgba/flags.h>)
                #include <mgba/flags.h>
                #endif
                #endif
                #include <mgba/core/core.h>
                #include <mgba/core/blip_buf.h>
                #include <mgba/core/serialize.h>
                #include <mgba/gba/core.h>
                #include <mgba/internal/gba/input.h>
                #include <mgba-util/vfs.h>
                int main(void) {
                    (void)offsetof(struct mCore, desiredVideoDimensions);
                    (void)offsetof(struct mCore, getAudioChannel);
                    return GBACoreCreate == NULL || mCoreLoadFile == NULL ||
                           VFileMemChunk == NULL || GBA_KEY_A != 0;
                }
            ]] OE_MGBA_PKG_HAS_LEGACY_MCORE)
            unset(CMAKE_REQUIRED_LIBRARIES)
            if(OE_MGBA_PKG_HAS_LEGACY_MCORE)
                set(_oe_mgba_target PkgConfig::MGBA)
                set(_oe_mgba_version "${MGBA_VERSION}")
                message(STATUS "Using compatible system mGBA ${MGBA_VERSION} from pkg-config")
            else()
                set(_oe_mgba_pkg_incompatible TRUE)
                message(STATUS "Ignoring pkg-config mGBA ${MGBA_VERSION}: its mCore audio/video API is incompatible with the OpenEmu snapshot")
            endif()
        endif()
    endif()
endif()

if(NOT _oe_mgba_target AND OE_MGBA_SOURCE_DIR)
    if(NOT EXISTS "${OE_MGBA_SOURCE_DIR}/CMakeLists.txt")
        message(FATAL_ERROR
            "OE_MGBA_SOURCE_DIR must be a complete mGBA source tree with CMakeLists.txt. "
            "The stripped OpenEmu mGBA core checkout is not one; see README.md.")
    endif()
    set(LIBMGBA_ONLY ON CACHE BOOL "Build only libmgba" FORCE)
    set(M_CORE_GBA ON CACHE BOOL "Build the GBA engine" FORCE)
    set(M_CORE_GB OFF CACHE BOOL "Do not build the GB engine" FORCE)
    add_subdirectory("${OE_MGBA_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/mgba" EXCLUDE_FROM_ALL)
    if(TARGET mgba)
        set_target_properties(mgba PROPERTIES POSITION_INDEPENDENT_CODE ON)
        set(_oe_mgba_target mgba)
    else()
        message(FATAL_ERROR "The selected mGBA source tree did not create an 'mgba' library target")
    endif()
endif()

if(NOT _oe_mgba_target AND OE_MGBA_FETCH_UPSTREAM AND
    NOT (OE_MGBA_INCLUDE_DIR AND OE_MGBA_LIBRARY))
    FetchContent_Declare(
        OpenEmuMGBAUpstream
        URL "https://github.com/mgba-emu/mgba/archive/refs/tags/0.10.2.tar.gz"
        URL_HASH "SHA256=60afef8fb79ba1f7be565b737bae73c6604a790391c737f291482a7422d675ae"
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        EXCLUDE_FROM_ALL)
    set(LIBMGBA_ONLY ON CACHE BOOL "Build only libmgba" FORCE)
    set(M_CORE_GBA ON CACHE BOOL "Build the GBA engine" FORCE)
    set(M_CORE_GB OFF CACHE BOOL "Do not build the GB engine" FORCE)
    FetchContent_MakeAvailable(OpenEmuMGBAUpstream)
    if(TARGET mgba)
        # The static engine is linked into our loadable module on Linux.
        set_target_properties(mgba PROPERTIES POSITION_INDEPENDENT_CODE ON)
        set(_oe_mgba_target mgba)
        set(_oe_mgba_version "0.10.2")
        if(NOT OE_MGBA_TEST_ROM)
            set(OE_MGBA_TEST_ROM
                "${openemumgbaupstream_SOURCE_DIR}/cinema/gba/obj/2d-wrap/test.gba")
        endif()
        if(NOT OE_MGBA_LICENSE_FILE)
            set(OE_MGBA_LICENSE_FILE
                "${openemumgbaupstream_SOURCE_DIR}/LICENSE")
        endif()
    else()
        message(FATAL_ERROR "The pinned upstream mGBA source did not create an 'mgba' library target")
    endif()
endif()

if(NOT _oe_mgba_target AND OE_MGBA_INCLUDE_DIR AND OE_MGBA_LIBRARY)
    add_library(OpenEmuMGBAEngine UNKNOWN IMPORTED)
    set_target_properties(OpenEmuMGBAEngine PROPERTIES
        IMPORTED_LOCATION "${OE_MGBA_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${OE_MGBA_INCLUDE_DIR}")
    set(_oe_mgba_target OpenEmuMGBAEngine)
endif()

if(NOT _oe_mgba_target AND NOT _oe_mgba_pkg_incompatible)
    find_path(_oe_mgba_auto_include NAMES mgba/core/core.h)
    find_library(_oe_mgba_auto_library NAMES mgba libmgba)
    if(_oe_mgba_auto_include AND _oe_mgba_auto_library)
        add_library(OpenEmuMGBAEngine UNKNOWN IMPORTED)
        set_target_properties(OpenEmuMGBAEngine PROPERTIES
            IMPORTED_LOCATION "${_oe_mgba_auto_library}"
            INTERFACE_INCLUDE_DIRECTORIES "${_oe_mgba_auto_include}")
        set(_oe_mgba_target OpenEmuMGBAEngine)
        message(STATUS "Using mGBA library found without pkg-config: ${_oe_mgba_auto_library}")
    endif()
endif()

if(NOT _oe_mgba_target)
    message(FATAL_ERROR
        "No compatible libmgba was found. Install/build a legacy OpenEmu-compatible engine, "
        "enable OE_MGBA_FETCH_UPSTREAM, or set OE_MGBA_SOURCE_DIR / "
        "OE_MGBA_INCLUDE_DIR + OE_MGBA_LIBRARY. See README.md.")
endif()

if(OE_MGBA_BUNDLE_VERSION)
    set(OE_MGBA_CONFIGURED_VERSION "${OE_MGBA_BUNDLE_VERSION}")
elseif(NOT _oe_mgba_version STREQUAL "unknown" AND NOT _oe_mgba_version STREQUAL "")
    set(OE_MGBA_CONFIGURED_VERSION "${_oe_mgba_version}")
else()
    set(OE_MGBA_CONFIGURED_VERSION "0.10.2")
endif()
if(NOT OE_MGBA_CONFIGURED_VERSION MATCHES "^[A-Za-z0-9][A-Za-z0-9._+~-]*$")
    message(FATAL_ERROR
        "OE_MGBA_BUNDLE_VERSION must contain only letters, digits, '.', '_', '+', '~', or '-'")
endif()
if(OE_MGBA_CORE_INSTALL_ROOT STREQUAL "")
    message(FATAL_ERROR "OE_MGBA_CORE_INSTALL_ROOT cannot be empty")
endif()

set(OE_MGBA_CONFIGURED_LIBRARY "openemu_mgba_core${CMAKE_SHARED_MODULE_SUFFIX}")
set(_oe_mgba_bundle_install_dir
    "${OE_MGBA_CORE_INSTALL_ROOT}/org.openemu.mGBA")
configure_file(
    "${CMAKE_CURRENT_LIST_DIR}/core.json.in"
    "${CMAKE_CURRENT_BINARY_DIR}/core.json"
    @ONLY
    NEWLINE_STYLE UNIX)

add_library(openemu_mgba_core MODULE openemu_mgba_core.c)
target_compile_features(openemu_mgba_core PRIVATE c_std_11)
target_include_directories(openemu_mgba_core PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/include"
    "${OE_CORE_API_INCLUDE_DIR}")
target_link_libraries(openemu_mgba_core PRIVATE "${_oe_mgba_target}")
target_compile_definitions(openemu_mgba_core PRIVATE
    "OE_MGBA_ENGINE_VERSION=\"${OE_MGBA_CONFIGURED_VERSION}\""
    ${OE_MGBA_ENGINE_DEFINITIONS}
    "$<TARGET_PROPERTY:${_oe_mgba_target},COMPILE_DEFINITIONS>")
set_target_properties(openemu_mgba_core PROPERTIES
    PREFIX ""
    OUTPUT_NAME "openemu_mgba_core")

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(openemu_mgba_core PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

if(OE_MGBA_BUILD_TESTS)
    if(NOT OE_MGBA_TEST_ROM OR NOT EXISTS "${OE_MGBA_TEST_ROM}")
        message(FATAL_ERROR
            "OE_MGBA_BUILD_TESTS requires a legal ROM in OE_MGBA_TEST_ROM; "
            "OE_MGBA_FETCH_UPSTREAM provides an mGBA cinema fixture automatically")
    endif()
    enable_testing()
    add_executable(openemu_mgba_smoke tests/openemu_mgba_smoke.c)
    target_compile_features(openemu_mgba_smoke PRIVATE c_std_11)
    target_include_directories(openemu_mgba_smoke PRIVATE
        "${OE_CORE_API_INCLUDE_DIR}")
    target_link_libraries(openemu_mgba_smoke PRIVATE ${CMAKE_DL_LIBS})
    add_dependencies(openemu_mgba_smoke openemu_mgba_core)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(openemu_mgba_smoke PRIVATE
            -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(
        NAME openemu_mgba_core_abi_smoke
        COMMAND openemu_mgba_smoke
            "$<TARGET_FILE:openemu_mgba_core>"
            "${OE_MGBA_TEST_ROM}")
endif()

install(TARGETS openemu_mgba_core
    LIBRARY DESTINATION "${_oe_mgba_bundle_install_dir}"
    RUNTIME DESTINATION "${_oe_mgba_bundle_install_dir}")
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/core.json"
    "${CMAKE_CURRENT_LIST_DIR}/LICENSE"
    DESTINATION "${_oe_mgba_bundle_install_dir}")
if(OE_MGBA_LICENSE_FILE)
    if(NOT EXISTS "${OE_MGBA_LICENSE_FILE}")
        message(FATAL_ERROR "OE_MGBA_LICENSE_FILE does not exist: ${OE_MGBA_LICENSE_FILE}")
    endif()
    install(FILES "${OE_MGBA_LICENSE_FILE}"
        DESTINATION "${_oe_mgba_bundle_install_dir}"
        RENAME "LICENSE.mGBA")
endif()
