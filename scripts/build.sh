#!/usr/bin/env bash
# Build GRIDFALL. Prefers CMake+Ninja; falls back to a direct compiler invocation
# so the repo still builds on a machine without CMake.
set -euo pipefail
cd "$(dirname "$0")/.."

if command -v cmake >/dev/null 2>&1; then
    cmake -S . -B build/cmake -G Ninja -DGRIDFALL_BUILD_TESTS="${GRIDFALL_BUILD_TESTS:-ON}" \
          -DGRIDFALL_NATIVE_SIMD="${GRIDFALL_NATIVE_SIMD:-OFF}" >/dev/null
    cmake --build build/cmake -j "$(nproc 2>/dev/null || echo 2)"
    echo "binaries: build/cmake/gridfall_runtime  build/cmake/gridfall_tests"
    exit 0
fi

echo "[build] cmake not found - using direct compiler build"
CXX="${CXX:-g++}"
mkdir -p build
$CXX -std=c++20 -O3 -funroll-loops -ffp-contract=off -fno-fast-math -fno-exceptions -fno-rtti \
     -Wall -Wextra -I src src/main.cpp -o build/gridfall_runtime
if [ "${GRIDFALL_BUILD_TESTS:-ON}" = "ON" ]; then
    $CXX -std=c++20 -O2 -ffp-contract=off -fno-fast-math -fno-exceptions -fno-rtti -I src -I third_party/catch2 \
         -c third_party/catch2/catch_amalgamated.cpp -o build/catch_main.o
    $CXX -std=c++20 -O2 -ffp-contract=off -fno-fast-math -fno-exceptions -fno-rtti -I src -I third_party/catch2 \
         tests/test_core.cpp tests/test_systems.cpp tests/test_net.cpp tests/test_m2.cpp tests/test_m3_input.cpp \
         tests/test_ws4_combat.cpp tests/test_ws6_audio.cpp tests/test_ws7_save.cpp tests/test_gate1_contracts.cpp tests/test_nextgen_graphics.cpp tests/test_dualsense_edge_features.cpp tests/test_nextgen_subsystems.cpp tests/test_venom_viewmodel.cpp build/catch_main.o \
         -o build/gridfall_tests
fi
echo "binaries: build/gridfall_runtime  build/gridfall_tests"
