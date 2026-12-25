# ===========================================================================
#  GRIDFALL / SCORPION VENOM ENGINE - build
#
#  Verified configurations:
#    * GCC 14 / C++20, Linux x86-64  (this repo's CI sandbox)
#    * Clang / C++20                 (flags are Clang-first; GCC accepts them)
#  MSVC (Visual Studio "Open Folder" or -G "Visual Studio 18 2026" -A x64) gets
#  the same flags and libraries as build.bat; build.bat is the tested route.
#
#  Middleware policy (dossier 7.1 / IP mandate): only permissive licences.
#  Catch2 (BSL-1.0) is vendored in third_party/. Jolt (MIT) is optional and off
#  by default because the M1 character controller is the in-house deterministic
#  reference kernel; see STATUS.md "Deviations" before turning it on.
# ===========================================================================
cmake_minimum_required(VERSION 3.24)
project(GRIDFALL VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

option(GRIDFALL_BUILD_TESTS  "Build the Catch2 test suite"        ON)
option(GRIDFALL_WITH_JOLT    "Fetch + link Jolt Physics (M2 work)" OFF)
option(GRIDFALL_WARNINGS_AS_ERRORS "Treat warnings as errors"      OFF)
option(GRIDFALL_NATIVE_SIMD  "Compile with -march=native SIMD"     OFF)
option(GRIDFALL_BUILD_NATIVE_APP "Build standalone native SDL3 + Vulkan desktop app (gridfall)" OFF)

# --- compiler flags --------------------------------------------------------
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    if(WIN32)
        add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
    endif()
    add_compile_options(-Wall -Wextra -Wpedantic -Wshadow
                        -fno-exceptions -fno-rtti
                        # Determinism: forbid FMA contraction and fast-math
                        # reassociation so the state hash does not depend on the
                        # optimiser or the CPU generation (dossier 7.5).
                        -ffp-contract=off -fno-fast-math)
    if(GRIDFALL_WARNINGS_AS_ERRORS)
        add_compile_options(-Werror)
    endif()
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        add_compile_options(-msse2)
        if(GRIDFALL_NATIVE_SIMD)
            add_compile_options(-march=native)
        else()
            add_compile_options(-mavx2 -mfma -mpopcnt)
        endif()
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "i[3-6]86|^x86$" OR
           (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64" AND CMAKE_SIZEOF_VOID_P EQUAL 4))
        # 32-bit x86: SSE scalar maths, never the x87 stack (detmath.hpp #errors otherwise)
        add_compile_options(-msse2 -mfpmath=sse)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|ARM64")
        add_compile_options(-march=armv8.2-a+fp16+dotprod)
    endif()
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    # Mirrors build.bat: strict IEEE maths (no contraction), no RTTI, static
    # CRT. Exception handling is chosen per target below, so CMake's default
    # /EHsc is taken out of the global flags here.
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/fp:strict> $<$<COMPILE_LANGUAGE:CXX>:/GR-> /W3 /D_CRT_SECURE_NO_WARNINGS)
    string(REGEX REPLACE "/EH[a-z-]*" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    if(GRIDFALL_WARNINGS_AS_ERRORS)
        add_compile_options(/WX)
    endif()
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        message(WARNING "32-bit MSVC build: the gates and the golden hash are verified "
                        "on x64. Configure with -A x64 (or the x64 Native Tools prompt).")
    endif()
endif()

# --- optional middleware ---------------------------------------------------
if(GRIDFALL_WITH_JOLT)
    include(FetchContent)
    FetchContent_Declare(JoltPhysics
        GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
        GIT_TAG v5.2.0
        SOURCE_SUBDIR Build)
    set(JPH_CROSS_PLATFORM_DETERMINISTIC ON CACHE BOOL "" FORCE)
    set(JPH_DOUBLE_PRECISION OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(JoltPhysics)
endif()

# --- core (header-only simulation library + the one .cpp) ------------------
add_library(gridfall_core INTERFACE)
target_include_directories(gridfall_core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    # consumers of the headers inherit the determinism flags too
    target_compile_options(gridfall_core INTERFACE -ffp-contract=off -fno-fast-math)
endif()
if(GRIDFALL_WITH_JOLT)
    target_compile_definitions(gridfall_core INTERFACE GRIDFALL_WITH_JOLT=1)
    target_link_libraries(gridfall_core INTERFACE Jolt)
endif()

add_executable(gridfall_runtime src/main.cpp)
target_link_libraries(gridfall_runtime PRIVATE gridfall_core)
if(WIN32)
    # Raw Input window + message pump (user32) and ShellExecuteA (shell32).
    # MinGW links both by default; MSVC does not. The sources also request them
    # with #pragma comment(lib), so this is belt and braces.
    target_link_libraries(gridfall_runtime PRIVATE user32 shell32)
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    # No C++ exceptions in the shipped runtime, in the compiler (/EHs-c-) and in
    # the C++ library (_HAS_EXCEPTIONS=0), matching -fno-exceptions elsewhere.
    target_compile_options(gridfall_runtime PRIVATE /EHs-c-)
    target_compile_definitions(gridfall_runtime PRIVATE _HAS_EXCEPTIONS=0)
endif()

# --- tests -----------------------------------------------------------------
if(GRIDFALL_BUILD_TESTS)
    enable_testing()
    add_library(catch2_amalgamated STATIC third_party/catch2/catch_amalgamated.cpp)
    target_include_directories(catch2_amalgamated PUBLIC third_party/catch2)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(catch2_amalgamated PRIVATE -Wno-unused-parameter)
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            target_compile_options(catch2_amalgamated PRIVATE -Wno-c2y-extensions)
        endif()
    endif()

    add_executable(gridfall_tests
        tests/test_core.cpp
        tests/test_systems.cpp
        tests/test_net.cpp
        tests/test_m2.cpp
        tests/test_m3_input.cpp
        tests/test_ws4_combat.cpp
        tests/test_ws6_audio.cpp
        tests/test_ws7_save.cpp
        tests/test_gate1_contracts.cpp
        tests/test_nextgen_graphics.cpp
        tests/test_dualsense_edge_features.cpp
        tests/test_nextgen_subsystems.cpp
        tests/test_venom_viewmodel.cpp)
    target_link_libraries(gridfall_tests PRIVATE gridfall_core catch2_amalgamated)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        # Catch2 uses exceptions internally (build.bat does the same).
        target_compile_options(catch2_amalgamated PRIVATE /EHsc)
        target_compile_options(gridfall_tests PRIVATE /EHsc)
    endif()
    # Several tests keep an ecs::World (1.5 MB) or two test arenas (3.3 MB) as
    # locals. Linux gives a thread 8 MB; Windows linkers reserve 1 MB (MSVC) or
    # 2 MB (MinGW), so the test binary asks for 8 MB there.
    if(MSVC)
        target_link_options(gridfall_tests PRIVATE /STACK:8388608)
    elseif(MINGW)
        target_link_options(gridfall_tests PRIVATE -Wl,--stack,8388608)
    endif()

    add_test(NAME unit COMMAND gridfall_tests)
    add_test(NAME boot_selftest COMMAND gridfall_runtime --selftest)
    add_test(NAME determinism_replay
             COMMAND ${CMAKE_COMMAND}
                     -DRUNTIME=$<TARGET_FILE:gridfall_runtime>
                     -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/ci/replay_gate.cmake)
    set_tests_properties(unit boot_selftest determinism_replay
                         PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
endif()

# --- content pipeline (gridc) ----------------------------------------------
# The generated component header and the compiled missions are checked in, so a
# build never requires Python. Regenerate explicitly:
#     cmake --build build --target gridfall_content
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND)
    add_custom_target(gridfall_content
        COMMAND ${Python3_EXECUTABLE} tools/gridc/gridc.py codegen
                --schema content/schema/components.ecs
                --out src/generated/components_generated.hpp
        COMMAND ${Python3_EXECUTABLE} tools/gridc/gridc.py mission
                --yaml content/missions/m1_rainline_infiltration.yaml
                --out content/missions/bin/m1_rainline_infiltration.gmb
        COMMAND ${Python3_EXECUTABLE} tools/gridc/gridc.py mission
                --yaml content/missions/m2_alley_trap_phoenix.yaml
                --out content/missions/bin/m2_alley_trap_phoenix.gmb
        COMMAND ${Python3_EXECUTABLE} tools/gridc/gridc.py mission
                --yaml content/missions/m3_derelict_warehouse.yaml
                --out content/missions/bin/m3_derelict_warehouse.gmb
        COMMAND ${Python3_EXECUTABLE} tools/gridc/gridc.py mission
                --yaml content/missions/m4_industrial_crucible.yaml
                --out content/missions/bin/m4_industrial_crucible.gmb
        COMMAND ${Python3_EXECUTABLE} tools/gridc/gridc.py mission
                --yaml content/missions/m5_zero_hour_sanctum.yaml
                --out content/missions/bin/m5_zero_hour_sanctum.gmb
        COMMAND ${Python3_EXECUTABLE} tools/gridc/gridc.py validate
                --schema content/schema/components.ecs
                --mission content/missions/m1_rainline_infiltration.yaml
                --mission content/missions/m2_alley_trap_phoenix.yaml
                --mission content/missions/m3_derelict_warehouse.yaml
                --mission content/missions/m4_industrial_crucible.yaml
                --mission content/missions/m5_zero_hour_sanctum.yaml
                --data content/data/gameplay.cfg
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "gridc: compiling component IDL + mission bytecode")
endif()

# --- standalone native desktop app (SDL3 + Vulkan 1.3/1.4) -----------------
if(GRIDFALL_BUILD_NATIVE_APP)
    find_package(Vulkan REQUIRED)
    find_package(SDL3 QUIET)
    if(NOT SDL3_FOUND)
        include(FetchContent)
        FetchContent_Declare(SDL3
            GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
            GIT_TAG release-3.2.8
            GIT_SHALLOW TRUE)
        set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
        set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
        FetchContent_MakeAvailable(SDL3)
    endif()

    find_program(GLSLC_EXECUTABLE NAMES glslc HINTS "${Vulkan_GLSLC_EXECUTABLE}" "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin" REQUIRED)

    add_executable(gridfall src/platform/native_main.cpp)
    target_link_libraries(gridfall PRIVATE gridfall_core Vulkan::Vulkan SDL3::SDL3)
    target_include_directories(gridfall PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    if(WIN32)
        target_link_libraries(gridfall PRIVATE user32 shell32)
    endif()

    # Compile SPIR-V into build/shaders/ (no generator expressions in BYPRODUCTS)
    set(GRIDFALL_SPV_OUT "")
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    foreach(SH gridfall_native.vert gridfall_native.frag)
        set(SRC_SH "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${SH}")
        set(BIN_SPV "${CMAKE_CURRENT_BINARY_DIR}/shaders/${SH}.spv")
        add_custom_command(
            OUTPUT "${BIN_SPV}"
            COMMAND ${GLSLC_EXECUTABLE} -O "${SRC_SH}" -o "${BIN_SPV}"
            DEPENDS "${SRC_SH}"
            COMMENT "glslc: compiling ${SH} -> ${SH}.spv")
        list(APPEND GRIDFALL_SPV_OUT "${BIN_SPV}")
        add_custom_command(
            TARGET gridfall POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${BIN_SPV}" "$<TARGET_FILE_DIR:gridfall>/${SH}.spv"
            COMMENT "copying ${SH}.spv beside gridfall")
    endforeach()
    add_custom_target(gridfall_shaders DEPENDS ${GRIDFALL_SPV_OUT})
    add_dependencies(gridfall gridfall_shaders)

    # Copy SDL3.dll beside gridfall.exe on Windows (fixes System Error: SDL3.dll not found)
    if(WIN32)
        add_custom_command(
            TARGET gridfall POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:SDL3::SDL3>" "$<TARGET_FILE_DIR:gridfall>"
            COMMENT "copying SDL3 runtime DLL beside gridfall.exe")
    endif()
endif()
