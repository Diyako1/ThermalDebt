cmake_minimum_required(VERSION 3.16)
project(ThermalDebt VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Compiler flags
set(CMAKE_CXX_FLAGS_DEBUG "-g -O0 -DDEBUG")
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG")

# Find required packages
include(FetchContent)

# CLI11 - Command line parser
FetchContent_Declare(
    cli11
    GIT_REPOSITORY https://github.com/CLIUtils/CLI11.git
    GIT_TAG v2.4.2
)

# spdlog - Fast C++ logging library
FetchContent_Declare(
    spdlog
    GIT_REPOSITORY https://github.com/gabime/spdlog.git
    GIT_TAG v1.12.0
)

FetchContent_MakeAvailable(cli11 spdlog)

# macOS frameworks
find_library(IOKIT_FRAMEWORK IOKit REQUIRED)
find_library(COREFOUNDATION_FRAMEWORK CoreFoundation REQUIRED)

# Source files
set(SOURCES
    src/main.cpp
    src/thermal_monitor.cpp
    src/thermal_predictor.cpp
    src/mitigation_controller.cpp
    src/process_scheduler.cpp
    src/thermal_data.cpp
)

set(HEADERS
    include/thermal_monitor.hpp
    include/thermal_predictor.hpp
    include/mitigation_controller.hpp
    include/process_scheduler.hpp
    include/thermal_data.hpp
    include/config.hpp
)

# Main executable
add_executable(thermaldebt ${SOURCES} ${HEADERS})

target_include_directories(thermaldebt PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(thermaldebt PRIVATE
    CLI11::CLI11
    spdlog::spdlog
    ${IOKIT_FRAMEWORK}
    ${COREFOUNDATION_FRAMEWORK}
)

# Install target
install(TARGETS thermaldebt DESTINATION bin)

# Add a test build option
option(BUILD_TESTS "Build tests" OFF)
if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
