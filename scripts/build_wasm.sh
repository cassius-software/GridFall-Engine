#!/usr/bin/env bash
# WS-8: build the C++ simulation runtime for the browser (wasm32-wasi) and
# record what it was built from. The studio embeds viewer/sim/gridfall_sim.wasm
# and runs it under viewer/shared/gridfall_wasi.js; the render gate checks that
# it reproduces the golden demo hash and that it is not stale.
#
#   GRIDFALL_ZIG=/path/to/zig scripts/build_wasm.sh            (re)build + meta
#   GRIDFALL_ZIG=/path/to/zig scripts/build_wasm.sh --verify   rebuild to a temp
#                                       file and require identical bytes
set -euo pipefail
cd "$(dirname "$0")/.." || exit 1
Z="${GRIDFALL_ZIG:-}"
if [ -z "$Z" ] || [ ! -x "$Z" ]; then echo "build_wasm: GRIDFALL_ZIG is not set to a zig binary" >&2; exit 2; fi
# the determinism flags of the native build (detmath.hpp guards the FP model)
FLAGS="-std=c++20 -fno-exceptions -fno-rtti -ffp-contract=off -fno-fast-math -Wall -Wextra -I src -O2 -g0 -s"
OUT=viewer/sim/gridfall_sim.wasm
src_sha() { find src -type f \( -name '*.cpp' -o -name '*.hpp' -o -name '*.h' \) | LC_ALL=C sort | xargs sha256sum | sha256sum | cut -d' ' -f1; }
if [ "${1:-}" = "--verify" ]; then
    TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
    # shellcheck disable=SC2086
    "$Z" c++ -target wasm32-wasi $FLAGS src/main.cpp -o "$TMP/sim.wasm"
    if cmp -s "$TMP/sim.wasm" "$OUT"; then echo "build_wasm: $OUT reproduces byte for byte ($(sha256sum "$OUT" | cut -c1-16))"; exit 0; fi
    echo "build_wasm: $OUT is stale or not reproducible (rebuild: scripts/build_wasm.sh)" >&2; exit 1
fi
mkdir -p viewer/sim
# shellcheck disable=SC2086
"$Z" c++ -target wasm32-wasi $FLAGS src/main.cpp -o "$OUT"
python3 - "$OUT" "$(src_sha)" "$("$Z" version)" "$FLAGS" <<'PY'
import hashlib, json, sys
out, src, zv, flags = sys.argv[1:5]
data = open(out, "rb").read()
meta = {"wasm": "viewer/sim/gridfall_sim.wasm", "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest(),
        "source_sha256": src, "compiler": "zig " + zv + " c++ -target wasm32-wasi", "flags": flags,
        "entry": "--demo --trace build/trace_rainline.json --log build/demo.cmdlog"}
json.dump(meta, open("viewer/sim/gridfall_sim.json", "w"), indent=1)
print(f"build_wasm: {out} {len(data)} bytes sha256 {meta['sha256'][:16]} (sources {src[:16]})")
PY
