# Copyright (c) 2026 OpenLator contributors
# SPDX-License-Identifier: BSD-3-Clause

cmake_minimum_required(VERSION 3.28)
project(OpenLatorBSNES LANGUAGES C)

include(GNUInstallDirs)

set(OE_CORE_API_INCLUDE_DIR
    "${CMAKE_CURRENT_LIST_DIR}/../../CoreAPI/include"
    CACHE PATH "Directory containing openlator_core.h")
set(OE_BSNES_LIBRETRO_PATH
    "/usr/lib64/libretro/bsnes_mercury_performance_libretro.so"
    CACHE FILEPATH "Fedora bsnes-mercury libretro engine loaded by the adapter")
set(OE_BSNES_CORE_INSTALL_ROOT
    "${CMAKE_INSTALL_DATADIR}/openlator/Cores"
    CACHE STRING "CoreRegistry Cores directory")
option(OE_BSNES_BUILD_TESTS "Build the core-ABI smoke test" OFF)
set(OE_BSNES_TEST_ROM "" CACHE FILEPATH "User-provided legal SNES ROM for the smoke test")

if(NOT EXISTS "${OE_CORE_API_INCLUDE_DIR}/openlator_core.h")
    message(FATAL_ERROR "OE_CORE_API_INCLUDE_DIR does not contain openlator_core.h")
endif()

add_library(openemu_bsnes_core MODULE openemu_bsnes_core.c)
target_compile_features(openemu_bsnes_core PRIVATE c_std_11)
target_include_directories(openemu_bsnes_core PRIVATE "${OE_CORE_API_INCLUDE_DIR}")
target_compile_definitions(openemu_bsnes_core PRIVATE
    "OE_BSNES_LIBRETRO_PATH=\"${OE_BSNES_LIBRETRO_PATH}\"")
target_link_libraries(openemu_bsnes_core PRIVATE ${CMAKE_DL_LIBS})
set_target_properties(openemu_bsnes_core PROPERTIES PREFIX "")
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(openemu_bsnes_core PRIVATE -Wall -Wextra -Wconversion -Wshadow)
endif()

if(OE_BSNES_BUILD_TESTS)
    if(NOT OE_BSNES_TEST_ROM OR NOT EXISTS "${OE_BSNES_TEST_ROM}")
        message(FATAL_ERROR "OE_BSNES_BUILD_TESTS requires OE_BSNES_TEST_ROM")
    endif()
    enable_testing()
    add_executable(openemu_bsnes_smoke
        "${CMAKE_CURRENT_LIST_DIR}/../mGBA/tests/openemu_mgba_smoke.c")
    target_compile_features(openemu_bsnes_smoke PRIVATE c_std_11)
    target_include_directories(openemu_bsnes_smoke PRIVATE "${OE_CORE_API_INCLUDE_DIR}")
    target_link_libraries(openemu_bsnes_smoke PRIVATE ${CMAKE_DL_LIBS} m)
    add_dependencies(openemu_bsnes_smoke openemu_bsnes_core)
    add_test(NAME openemu_bsnes_core_abi_smoke COMMAND openemu_bsnes_smoke
        "$<TARGET_FILE:openemu_bsnes_core>" "${OE_BSNES_TEST_ROM}")
endif()

configure_file(core.json.in core.json @ONLY NEWLINE_STYLE UNIX)
set(bundle_dir "${OE_BSNES_CORE_INSTALL_ROOT}/org.openemu.BSNES")
install(TARGETS openemu_bsnes_core LIBRARY DESTINATION "${bundle_dir}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/core.json" "${CMAKE_CURRENT_LIST_DIR}/../../../LICENSE"
    DESTINATION "${bundle_dir}")
