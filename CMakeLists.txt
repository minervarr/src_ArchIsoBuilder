# archiso_creation: render, check, build, verify and burn the Minerva media live ISO (C++20 core).
# Standalone: cmake -S src_ArchIsoBuilder -B build && cmake --build build
# No third-party dependency: the C++ standard library, POSIX and the sibling library src_ArchiveEngine (submodule). It is a library with no main():
# front ends and tests live in test_ArchIsoBuilder.
cmake_minimum_required(VERSION 3.22)
project(archiso_creation VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# src_ArchiveEngine (submodule): only its util module (sha256, run-time dispatched to SHA-NI / ARMv8 crypto).
set(ARC_BUILD_ARCHIVE OFF)
set(ARC_BUILD_FS OFF)
set(ARC_BUILD_NET OFF)
set(ARC_BUILD_TAG OFF)
add_subdirectory(src_ArchiveEngine)

add_library(archiso_creation_core STATIC
  src/pycompat.cc src/sha256.cc src/json.cc src/toml.cc src/services.cc src/util.cc
  src/profiles.cc src/render.cc src/build.cc src/checks.cc src/verify.cc src/usb.cc)
target_include_directories(archiso_creation_core PUBLIC include)
target_link_libraries(archiso_creation_core PUBLIC arc_util)
if(MSVC)
  target_compile_options(archiso_creation_core PRIVATE /W4)
else()
  target_compile_options(archiso_creation_core PRIVATE -Wall -Wextra -Wpedantic)
endif()
