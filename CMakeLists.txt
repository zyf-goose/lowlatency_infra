cmake_minimum_required(VERSION 3.12)
project(lowlatency_infra)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Find required libraries
find_package(Threads REQUIRED)

# NUMA library (required)
find_library(NUMA_LIB numa)
if(NOT NUMA_LIB)
    message(FATAL_ERROR "NUMA library not found. Please install libnuma-dev/libnuma.")
endif()
message(STATUS "Found NUMA library: ${NUMA_LIB}")

# Include directories
include_directories(${CMAKE_SOURCE_DIR})

# Core library sources
# Example application
add_executable(example_app
    app/example.cpp
)

target_link_libraries(example_app
    Threads::Threads
    ${NUMA_LIB}
)
target_compile_definitions(example_app PRIVATE HAVE_NUMA)

# Cache benchmark
add_executable(benchmark_cache
    profile/benchmark_cache.cpp
)

target_link_libraries(benchmark_cache
    Threads::Threads
    ${NUMA_LIB}
)
target_compile_definitions(benchmark_cache PRIVATE HAVE_NUMA)

# SPSC ring buffer benchmark
add_executable(benchmark_spsc
    profile/benchmark_spsc.cpp
)

target_link_libraries(benchmark_spsc
    Threads::Threads
    ${NUMA_LIB}
)
target_compile_definitions(benchmark_spsc PRIVATE HAVE_NUMA)

# Copy config file to build directory
configure_file(
    ${CMAKE_SOURCE_DIR}/config.ini
    ${CMAKE_BINARY_DIR}/config.ini
    COPYONLY
)

# Compiler flags for optimization
target_compile_options(example_app PRIVATE
    -Wall
    -Wextra
    -O3
    -march=native
)
