cmake_minimum_required(VERSION 3.16)

# End-to-end tests: each one generates a model source, runs the built studiomdl
# on it and checks the files it writes.
add_executable(e2e_compile e2e_compile.cpp)
set_target_properties(e2e_compile PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
)
add_dependencies(e2e_compile studiomdl)

set(E2E_TESTS large_mesh limitrotation maxverts materials weightlist total_verts)
if(TARGET mdlforge_vphysics)
    # Needs a collision module next to studiomdl to write a .phy.
    add_dependencies(e2e_compile mdlforge_vphysics)
    list(APPEND E2E_TESTS inertia)
    target_compile_definitions(e2e_compile PRIVATE E2E_HAVE_VPHYSICS)
endif()
if(APPLE AND "arm64" IN_LIST CMAKE_OSX_ARCHITECTURES AND "x86_64" IN_LIST CMAKE_OSX_ARCHITECTURES)
    # Needs both compilers in one binary, i.e. a universal build.
    list(APPEND E2E_TESTS same_bytes)
endif()

foreach(e2e_test ${E2E_TESTS})
    add_test(
        NAME e2e_${e2e_test}
        COMMAND e2e_compile $<TARGET_FILE:studiomdl> ${CMAKE_CURRENT_BINARY_DIR}/work ${e2e_test}
    )
    set_tests_properties(e2e_${e2e_test} PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
endforeach()
