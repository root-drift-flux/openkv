cmake_minimum_required(VERSION 3.16)

project(openkv VERSION 1.2.0 LANGUAGES C)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    set(OPENKV_BUILD_TESTS_DEFAULT ON)
else()
    set(OPENKV_BUILD_TESTS_DEFAULT OFF)
endif()

option(OPENKV_BUILD_TESTS "Build the openkv test suite" ${OPENKV_BUILD_TESTS_DEFAULT})
option(OPENKV_BUILD_STRESS "Build the long-running randomized stress test" OFF)
option(OPENKV_BUILD_BENCHMARKS "Build the benchmark runner" OFF)
option(OPENKV_BUILD_FUZZER "Build the libFuzzer harness (requires Clang)" OFF)
option(OPENKV_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(OPENKV_USE_FETCHCONTENT "Fetch the pinned openhash v2.0.0 source instead of using an installed package" OFF)
set(OPENKV_OPENHASH_SOURCE_DIR "" CACHE PATH
    "Path to the pinned openhash v2.0.0 source tree used by the test and fuzzer builds")

if(OPENKV_USE_FETCHCONTENT)
    include(FetchContent)
    FetchContent_Declare(openhash
        GIT_REPOSITORY https://github.com/root-drift-flux/openhash.git
        GIT_TAG c32b406df1c8fab1274245721da24e14bbd5826c # v2.0.0
    )
    FetchContent_MakeAvailable(openhash)
    if(NOT OPENKV_OPENHASH_SOURCE_DIR)
        set(OPENKV_OPENHASH_SOURCE_DIR "${openhash_SOURCE_DIR}")
    endif()
else()
    find_package(openhash 2.0 CONFIG REQUIRED)
endif()

function(okv_enable_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
        if(OPENKV_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
        if(OPENKV_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

if(WIN32)
    set(OPENKV_PLATFORM_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/platform_win32.c")
else()
    set(OPENKV_PLATFORM_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/platform_posix.c")
endif()

if(OPENKV_BUILD_TESTS OR OPENKV_BUILD_FUZZER)
    if(NOT EXISTS "${OPENKV_OPENHASH_SOURCE_DIR}/hashmap.c")
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../openhash/hashmap.c")
            set(OPENKV_OPENHASH_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../openhash")
        endif()
    endif()
    if(NOT EXISTS "${OPENKV_OPENHASH_SOURCE_DIR}/hashmap.c")
        message(FATAL_ERROR
            "The openkv tests and fuzzer need the pinned openhash v2.0.0 source tree. Set OPENKV_OPENHASH_SOURCE_DIR or enable OPENKV_USE_FETCHCONTENT.")
    endif()
endif()

set(OPENKV_OPENHASH_HASHMAP_SOURCE "${OPENKV_OPENHASH_SOURCE_DIR}/hashmap.c")

add_library(openkv STATIC
    src/openkv.c
    src/format.c
    "${OPENKV_PLATFORM_SOURCE}"
)
add_library(openkv::openkv ALIAS openkv)
target_compile_features(openkv PUBLIC c_std_11)
target_link_libraries(openkv PRIVATE openhash::openhash)
target_include_directories(openkv
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
set_target_properties(openkv PROPERTIES
    PUBLIC_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/openkv.h"
)
okv_enable_warnings(openkv)

if(OPENKV_BUILD_TESTS)
    enable_testing()

    set_source_files_properties("${OPENKV_OPENHASH_HASHMAP_SOURCE}" PROPERTIES
        COMPILE_DEFINITIONS "OPENHASH_TESTING"
    )

    add_executable(test_openkv_internal
        tests/test_openkv.c
        src/openkv.c
        src/format.c
        src/mock_io.c
        "${OPENKV_PLATFORM_SOURCE}"
        "${OPENKV_OPENHASH_HASHMAP_SOURCE}"
    )
    target_compile_features(test_openkv_internal PRIVATE c_std_11)
    target_compile_definitions(test_openkv_internal PRIVATE OPENKV_TESTING OPENHASH_TESTING)
    target_include_directories(test_openkv_internal PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${OPENKV_OPENHASH_SOURCE_DIR}
    )
    okv_enable_warnings(test_openkv_internal)
    add_test(NAME openkv_internal
        COMMAND test_openkv_internal
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/golden.kv")

    add_executable(test_openkv_api tests/test_openkv_api.c)
    target_compile_features(test_openkv_api PRIVATE c_std_11)
    target_link_libraries(test_openkv_api PRIVATE openkv openhash::openhash)
    okv_enable_warnings(test_openkv_api)
    add_test(NAME openkv_api COMMAND test_openkv_api)

    if(NOT WIN32)
        foreach(okv_test IN ITEMS
            test_R1_owner_group_compact
            test_R2_compact_preserve
            test_R4_fchown_matching_ids
        )
            add_executable(${okv_test}
                tests/${okv_test}.c
                tests/okv_test_helper.c
                src/openkv.c
                src/format.c
                src/mock_io.c
                "${OPENKV_PLATFORM_SOURCE}"
                "${OPENKV_OPENHASH_HASHMAP_SOURCE}"
            )
            target_compile_features(${okv_test} PRIVATE c_std_11)
            target_compile_definitions(${okv_test} PRIVATE OPENKV_TESTING OPENHASH_TESTING)
            target_include_directories(${okv_test} PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}
                ${CMAKE_CURRENT_SOURCE_DIR}/src
                ${OPENKV_OPENHASH_SOURCE_DIR}
            )
            okv_enable_warnings(${okv_test})
            add_test(NAME ${okv_test} COMMAND ${okv_test})
        endforeach()
    endif()
endif()

if(OPENKV_BUILD_STRESS)
    add_executable(test_openkv_stress tests/stress_openkv.c)
    target_compile_features(test_openkv_stress PRIVATE c_std_11)
    target_link_libraries(test_openkv_stress PRIVATE openkv openhash::openhash)
    okv_enable_warnings(test_openkv_stress)
    if(OPENKV_BUILD_TESTS)
        add_test(NAME openkv_stress
            COMMAND test_openkv_stress 0x9e3779b9 20000)
    endif()
endif()

if(OPENKV_BUILD_BENCHMARKS)
    add_executable(openkv_bench bench/bench_openkv.c)
    target_compile_features(openkv_bench PRIVATE c_std_11)
    target_link_libraries(openkv_bench PRIVATE openkv)
    okv_enable_warnings(openkv_bench)
    if(OPENKV_BUILD_TESTS)
        add_test(NAME openkv_bench_smoke COMMAND openkv_bench 1)
    endif()
endif()

if(OPENKV_BUILD_FUZZER)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "OPENKV_BUILD_FUZZER requires Clang")
    endif()
    add_executable(fuzz_openkv
        fuzz/fuzz_openkv.c
        src/openkv.c
        src/format.c
        src/mock_io.c
        "${OPENKV_PLATFORM_SOURCE}"
        "${OPENKV_OPENHASH_HASHMAP_SOURCE}"
    )
    target_compile_features(fuzz_openkv PRIVATE c_std_11)
    target_compile_definitions(fuzz_openkv PRIVATE OPENKV_TESTING)
    target_include_directories(fuzz_openkv PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${OPENKV_OPENHASH_SOURCE_DIR}
    )
    target_compile_options(fuzz_openkv PRIVATE
        -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer
    )
    target_link_options(fuzz_openkv PRIVATE
        -fsanitize=fuzzer,address,undefined
    )
    okv_enable_warnings(fuzz_openkv)
endif()

set(OPENKV_CMAKE_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/openkv")

if(OPENKV_USE_FETCHCONTENT)
    # CMake cannot export a target that links a non-imported openhash target.
    # Fetch mode installs the library and header only; install openkv from a
    # build that uses find_package(openhash) to get the CMake package files.
    message(STATUS "openkv: fetch mode installs the library and header without CMake package files")
    install(TARGETS openkv
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )
else()
    install(TARGETS openkv
        EXPORT openkvTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )

    install(EXPORT openkvTargets
        FILE openkvTargets.cmake
        NAMESPACE openkv::
        DESTINATION ${OPENKV_CMAKE_INSTALL_DIR}
    )

    configure_package_config_file(
        cmake/openkvConfig.cmake.in
        "${CMAKE_CURRENT_BINARY_DIR}/openkvConfig.cmake"
        INSTALL_DESTINATION ${OPENKV_CMAKE_INSTALL_DIR}
    )

    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/openkvConfigVersion.cmake"
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMajorVersion
    )

    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/openkvConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/openkvConfigVersion.cmake"
        DESTINATION ${OPENKV_CMAKE_INSTALL_DIR}
    )
endif()
