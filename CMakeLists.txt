cmake_minimum_required(VERSION 3.22)
project(splyra_emu LANGUAGES C CXX)
set(SPLYRA_EMU_VERSION "0.2.0" CACHE STRING "Splyra Emu plugin version")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(UNICORN_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/vendor/unicorn" CACHE PATH "Unicorn 2.1.4 source")
if(NOT EXISTS "${UNICORN_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Unicorn submodule missing. Run: git submodule update --init --recursive")
endif()

set(UNICORN_ARCH "aarch64" CACHE STRING "Unicorn guest architecture" FORCE)
set(UNICORN_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(UNICORN_INSTALL OFF CACHE BOOL "" FORCE)
set(UNICORN_LOGGING OFF CACHE BOOL "" FORCE)
set(UNICORN_TRACER OFF CACHE BOOL "" FORCE)
set(UNICORN_FUZZ OFF CACHE BOOL "" FORCE)
set(UNICORN_LEGACY_STATIC_ARCHIVE ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS ON CACHE BOOL "" FORCE)
add_subdirectory("${UNICORN_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/unicorn" EXCLUDE_FROM_ALL)

add_library(splyra_emu SHARED src/emu_plugin.cpp)
target_include_directories(splyra_emu PRIVATE include "${UNICORN_SOURCE_DIR}/include")
target_link_libraries(splyra_emu PRIVATE unicorn_static)
target_compile_options(splyra_emu PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden -ffunction-sections -fdata-sections -Wall -Wextra -Werror)
target_compile_definitions(splyra_emu PRIVATE SPLYRA_EMU_VERSION="${SPLYRA_EMU_VERSION}")
target_link_options(splyra_emu PRIVATE "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/exports.map" "-Wl,--gc-sections")
set_target_properties(splyra_emu PROPERTIES OUTPUT_NAME splyra_emu)

include(CTest)
if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
    find_program(SPLYRA_EMU_CLANG clang REQUIRED)
    find_program(SPLYRA_EMU_LLD ld.lld REQUIRED)
    set(SPLYRA_EMU_FIXTURE_OBJECT "${CMAKE_CURRENT_BINARY_DIR}/emu_fixture.o")
    add_custom_command(
        OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/emu_fixture.so"
        COMMAND "${SPLYRA_EMU_CLANG}" --target=aarch64-linux-android24 -fPIC -c
                -o "${SPLYRA_EMU_FIXTURE_OBJECT}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/emu_fixture.S"
        COMMAND "${SPLYRA_EMU_LLD}" -shared --export-dynamic --unresolved-symbols=ignore-all -e _start
                -o "${CMAKE_CURRENT_BINARY_DIR}/emu_fixture.so" "${SPLYRA_EMU_FIXTURE_OBJECT}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/emu_fixture.S"
        VERBATIM)
    add_custom_target(emu_fixture DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/emu_fixture.so")
    add_executable(emu_engine_test tests/emu_engine_test.cpp)
    target_include_directories(emu_engine_test PRIVATE "${UNICORN_SOURCE_DIR}/include")
    target_link_libraries(emu_engine_test PRIVATE unicorn)
    target_compile_definitions(emu_engine_test PRIVATE SPLYRA_EMU_FIXTURE_PATH="${CMAKE_CURRENT_BINARY_DIR}/emu_fixture.so")
    add_dependencies(emu_engine_test emu_fixture)
    add_test(NAME emu_engine_smoke COMMAND emu_engine_test)

    find_path(LUAJIT_INCLUDE_DIR luajit.h PATH_SUFFIXES luajit-2.1 luajit-2.0)
    find_library(LUAJIT_LIBRARY NAMES luajit-5.1 luajit)
    if(LUAJIT_INCLUDE_DIR AND LUAJIT_LIBRARY)
        add_executable(emu_plugin_test tests/emu_plugin_test.cpp)
        target_include_directories(emu_plugin_test PRIVATE include "${LUAJIT_INCLUDE_DIR}")
        target_link_libraries(emu_plugin_test PRIVATE "${LUAJIT_LIBRARY}" ${CMAKE_DL_LIBS})
        target_compile_definitions(emu_plugin_test PRIVATE
            SPLYRA_EMU_PLUGIN_PATH="$<TARGET_FILE:splyra_emu>"
            SPLYRA_EMU_FIXTURE_PATH="${CMAKE_CURRENT_BINARY_DIR}/emu_fixture.so"
            SPLYRA_EMU_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        add_dependencies(emu_plugin_test emu_fixture)
        add_test(NAME emu_plugin_integration COMMAND emu_plugin_test)
        set_tests_properties(emu_plugin_integration PROPERTIES ENVIRONMENT "SPLYRA_EMU_PLUGIN_PATH=$<TARGET_FILE:splyra_emu>")

        set(SPLYRA_EMU_LABS_DIR "${CMAKE_CURRENT_BINARY_DIR}/emu_labs")
        set(SPLYRA_EMU_LAB_OUTPUTS
            "${SPLYRA_EMU_LABS_DIR}/liblab02_xtea.so"
            "${SPLYRA_EMU_LABS_DIR}/liblab03_license.so"
            "${SPLYRA_EMU_LABS_DIR}/liblab04_callback.so"
            "${SPLYRA_EMU_LABS_DIR}/liblab05_bruteforce.so"
            "${SPLYRA_EMU_LABS_DIR}/liblab06_crackme.so")
        add_custom_command(
            OUTPUT ${SPLYRA_EMU_LAB_OUTPUTS}
            COMMAND ${CMAKE_COMMAND} -E env
                    "CLANG=${SPLYRA_EMU_CLANG}"
                    "LLD=${SPLYRA_EMU_LLD}"
                    bash "${CMAKE_CURRENT_SOURCE_DIR}/examples/build_labs.sh" "${SPLYRA_EMU_LABS_DIR}"
            DEPENDS
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/build_labs.sh"
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/native/lab_types.h"
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/native/lab02_xtea.c"
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/native/lab03_license.c"
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/native/lab04_callback.c"
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/native/lab05_bruteforce.c"
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/native/lab06_env.c"
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/native/lab06_crackme.c"
            VERBATIM)
        add_custom_target(emu_labs_fixtures DEPENDS ${SPLYRA_EMU_LAB_OUTPUTS})

        add_executable(emu_labs_test tests/emu_labs_test.cpp)
        target_include_directories(emu_labs_test PRIVATE include "${LUAJIT_INCLUDE_DIR}")
        target_link_libraries(emu_labs_test PRIVATE "${LUAJIT_LIBRARY}" ${CMAKE_DL_LIBS})
        target_compile_definitions(emu_labs_test PRIVATE
            SPLYRA_EMU_PLUGIN_PATH="$<TARGET_FILE:splyra_emu>"
            SPLYRA_EMU_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/examples"
            SPLYRA_EMU_LABS_DIST_DIR="${SPLYRA_EMU_LABS_DIR}")
        add_dependencies(emu_labs_test splyra_emu emu_labs_fixtures)
        add_test(NAME emu_labs_e2e COMMAND emu_labs_test)
        set_tests_properties(emu_labs_e2e PROPERTIES ENVIRONMENT "SPLYRA_EMU_PLUGIN_PATH=$<TARGET_FILE:splyra_emu>")
    endif()
endif()
