cmake_minimum_required(VERSION 3.24)
project(fix_parser VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---------------------------------------------------------------------------
# Global compile options
# ---------------------------------------------------------------------------
add_compile_options(-O3 -march=native -Wall -Wextra -Wpedantic)

# ---------------------------------------------------------------------------
# Optional SIMD flags — probe compiler support
# ---------------------------------------------------------------------------
include(CheckCXXCompilerFlag)

check_cxx_compiler_flag(-mavx2   HAS_AVX2)
check_cxx_compiler_flag(-msse4.2 HAS_SSE42)

if(HAS_AVX2)
    add_compile_options(-mavx2)
elseif(HAS_SSE42)
    add_compile_options(-msse4.2)
endif()

# ---------------------------------------------------------------------------
# io_uring detection (Linux only)
# ---------------------------------------------------------------------------
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_library(LIBURING_LIB uring)
    find_path(LIBURING_INCLUDE liburing.h)
    if(LIBURING_LIB AND LIBURING_INCLUDE)
        set(HAS_URING TRUE)
        message(STATUS "io_uring found: ${LIBURING_LIB}")
    endif()
endif()

# ---------------------------------------------------------------------------
# FetchContent — GoogleTest, Google Benchmark, HdrHistogram_c
# ---------------------------------------------------------------------------
include(FetchContent)

FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG        v1.14.0
)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK   OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

FetchContent_Declare(
    benchmark
    GIT_REPOSITORY https://github.com/google/benchmark.git
    GIT_TAG        v1.8.3
)
set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(benchmark)

# HdrHistogram_c — O(1) latency recorder used by BM_ParseLatencyHDR and
# BM_BusyWaitLatency.  Falls back to a sorted-vector implementation in
# latency_recorder.hpp when this is disabled.
option(FIX_ENABLE_HDR_HISTOGRAM "Build with HdrHistogram_c" ON)
if(FIX_ENABLE_HDR_HISTOGRAM)
    FetchContent_Declare(
        hdr_histogram
        GIT_REPOSITORY https://github.com/HdrHistogram/HdrHistogram_c.git
        GIT_TAG        0.11.8
    )
    set(HDR_HISTOGRAM_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
    set(HDR_LOG_REQUIRED             OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(hdr_histogram)
    set(HAS_HDR_HISTOGRAM TRUE)
    message(STATUS "HdrHistogram_c: enabled")
else()
    message(STATUS "HdrHistogram_c: disabled (vector fallback)")
endif()

# ---------------------------------------------------------------------------
# Target 1: fix_parser (STATIC library)
# ---------------------------------------------------------------------------
set(FIX_PARSER_SOURCES
    src/parser.cpp
    src/session.cpp
)

if(HAS_URING)
    list(APPEND FIX_PARSER_SOURCES src/io_uring_acceptor.cpp)
endif()

add_library(fix_parser STATIC ${FIX_PARSER_SOURCES})

target_include_directories(fix_parser PUBLIC include/)

target_compile_features(fix_parser PUBLIC cxx_std_20)

if(HAS_URING)
    target_link_libraries(fix_parser PUBLIC ${LIBURING_LIB})
    target_compile_definitions(fix_parser PUBLIC FIX_HAS_URING)
    target_include_directories(fix_parser PRIVATE ${LIBURING_INCLUDE})
endif()

# ---------------------------------------------------------------------------
# Target 2: fix_tests (executable)
# ---------------------------------------------------------------------------
add_executable(fix_tests test/test_parser.cpp)
target_link_libraries(fix_tests PRIVATE fix_parser GTest::gtest_main)
target_compile_features(fix_tests PRIVATE cxx_std_20)

# ---------------------------------------------------------------------------
# Target 3: fix_bench (executable)
# ---------------------------------------------------------------------------
add_executable(fix_bench bench/bench_parser.cpp)
target_link_libraries(fix_bench PRIVATE fix_parser benchmark::benchmark_main)
target_compile_features(fix_bench PRIVATE cxx_std_20)
target_compile_options(fix_bench PRIVATE -O3 -march=native)
if(HAS_HDR_HISTOGRAM)
    target_link_libraries(fix_bench PRIVATE hdr_histogram_static)
    target_compile_definitions(fix_bench PRIVATE FIX_HAS_HDR_HISTOGRAM)
endif()

# ---------------------------------------------------------------------------
# Target 3b: fix_bench_comparison (Enhancement 1 — traditional vs ours)
# ---------------------------------------------------------------------------
add_executable(fix_bench_comparison bench/bm_comparison.cpp)
target_link_libraries(fix_bench_comparison PRIVATE fix_parser benchmark::benchmark_main)
target_compile_features(fix_bench_comparison PRIVATE cxx_std_20)
target_compile_options(fix_bench_comparison PRIVATE -O3 -march=native)
if(HAS_HDR_HISTOGRAM)
    target_link_libraries(fix_bench_comparison PRIVATE hdr_histogram_static)
    target_compile_definitions(fix_bench_comparison PRIVATE FIX_HAS_HDR_HISTOGRAM)
endif()

# ---------------------------------------------------------------------------
# Target 4: fix_fuzz (Clang only)
# ---------------------------------------------------------------------------
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    add_executable(fix_fuzz fuzz/fuzz_parser.cpp)
    target_link_libraries(fix_fuzz PRIVATE fix_parser)
    target_compile_options(fix_fuzz PRIVATE -fsanitize=fuzzer,address -g)
    target_link_options(fix_fuzz PRIVATE -fsanitize=fuzzer,address)
endif()

# ---------------------------------------------------------------------------
# Custom targets
# ---------------------------------------------------------------------------
add_custom_target(bench
    COMMAND $<TARGET_FILE:fix_bench>
            --benchmark_format=json
            --benchmark_out=${CMAKE_SOURCE_DIR}/metrics.json
            --benchmark_repetitions=5
            --benchmark_report_aggregates_only=true
    DEPENDS fix_bench
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    COMMENT "Running benchmarks → metrics.json"
)

add_custom_target(compare
    COMMAND $<TARGET_FILE:fix_bench_comparison>
            --benchmark_format=json
            --benchmark_out=${CMAKE_SOURCE_DIR}/comparison.json
            --benchmark_repetitions=3
            --benchmark_report_aggregates_only=true
    DEPENDS fix_bench_comparison
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    COMMENT "Running comparison benchmarks → comparison.json"
)

if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    add_custom_target(fuzz
        COMMAND $<TARGET_FILE:fix_fuzz> -max_total_time=30 -jobs=4
        DEPENDS fix_fuzz
        COMMENT "Fuzzing for 30 seconds"
    )
endif()

# ---------------------------------------------------------------------------
# Testing
# ---------------------------------------------------------------------------
enable_testing()
include(GoogleTest)
gtest_discover_tests(fix_tests)

# ---------------------------------------------------------------------------
# Build summary
# ---------------------------------------------------------------------------
message(STATUS "=== FIX Parser Build Config ===")
message(STATUS "  Compiler: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "  AVX2: ${HAS_AVX2}")
message(STATUS "  SSE4.2: ${HAS_SSE42}")
message(STATUS "  io_uring: ${HAS_URING}")
message(STATUS "  HdrHistogram: ${HAS_HDR_HISTOGRAM}")
message(STATUS "  Build type: ${CMAKE_BUILD_TYPE}")
