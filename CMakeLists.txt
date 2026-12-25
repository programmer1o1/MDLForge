cmake_minimum_required(VERSION 3.16)

# Oldest macOS the programs run on. Left unset, it is whatever version the build
# machine has. 11.0 is the first with Apple Silicon. Must come before project();
# ignored on other systems.
if(NOT DEFINED ENV{MACOSX_DEPLOYMENT_TARGET})
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Oldest macOS version to support")
endif()

project(MDLForge LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# macOS has no 32-bit programs, so only insist on 32-bit elsewhere.
if(APPLE)
    set(STUDIOMDL_REQUIRE_32BIT_DEFAULT OFF)
else()
    set(STUDIOMDL_REQUIRE_32BIT_DEFAULT ON)
endif()

option(
    STUDIOMDL_REQUIRE_32BIT
    "Require 32-bit builds (recommended for Source 1 toolchain + vphysics)"
    ${STUDIOMDL_REQUIRE_32BIT_DEFAULT}
)

option(
    STUDIOMDL_MSVC_STATIC_RUNTIME
    "Link the MSVC runtime statically (/MT) for easier redistribution"
    OFF
)

option(
    MDLFORGE_BUILD_VPHYSICS
    "Build the bundled clean-room vphysics module (vendor/vphysics)"
    ON
)

option(
    MDLFORGE_VPHYSICS_TESTS
    "Build + register CTest targets for the vphysics phase tests"
    ON
)

option(
    MDLFORGE_E2E_TESTS
    "Build + register CTest targets that compile small models with studiomdl"
    ON
)

# Compile the same model to the same bytes on every CPU. ARM compilers may
# otherwise fuse a*b+c into one step that rounds differently, and plain `char`
# is unsigned on some ARM systems. Neither flag changes an x86-64 build.
if(NOT MSVC)
    add_compile_options(-ffp-contract=off -fsigned-char)
endif()

# When the vphysics shim is built, studiomdl_mathlib/tier1 get linked into
# a shared library, so they must be position-independent.
if(MDLFORGE_BUILD_VPHYSICS)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

if(STUDIOMDL_REQUIRE_32BIT AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(
        FATAL_ERROR
        "MDLForge currently targets 32-bit (x86) builds. "
        "On Windows use -A Win32. On GCC/Clang use -m32. "
        "Set -DSTUDIOMDL_REQUIRE_32BIT=OFF to try a 64-bit build."
    )
endif()

if(MDLFORGE_VPHYSICS_TESTS OR MDLFORGE_E2E_TESTS)
    enable_testing()
endif()

# Build the studiomdl tool.
add_subdirectory(utils/studiomdl)

# Bundled clean-room vphysics. Must come after studiomdl — it uses
# $<TARGET_FILE_DIR:studiomdl> to colocate its output.
if(MDLFORGE_BUILD_VPHYSICS)
    add_subdirectory(vendor/vphysics)
endif()

# After vphysics, so the collision tests can depend on it.
if(MDLFORGE_E2E_TESTS)
    add_subdirectory(utils/studiomdl/tests)
endif()
