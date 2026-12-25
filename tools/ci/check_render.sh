#!/usr/bin/env bash
# Real-browser render gate. See tools/ci/check_render.js for what it measures.
#
# check_studio.js proves GL *state* against a stub context; this proves *pixels*
# by rendering the packed viewer in Chromium and reading the framebuffer back.
# It is the regression test for "every draw call succeeded and the screen stayed
# empty", which is a class of bug a stub context cannot see.
#
# Needs playwright + chromium. Without them this exits 2 so the caller can SKIP
# honestly rather than pretend the pixels were checked:
#   cd .cache/pw && npm i playwright && npx playwright install chromium
set -uo pipefail
cd "$(dirname "$0")/../.."
# The runtime half of --game --trailer: it must hand the browser the forwarder
# page (file associations drop #fragments), resolved next to the packed game.
RUNTIME=${RUNTIME:-./build/cmake/gridfall_runtime}
[ -x "$RUNTIME" ] || RUNTIME=./build/gridfall_runtime
if [ -x "$RUNTIME" ]; then
    out=$(GRIDFALL_NO_OPEN=1 "$RUNTIME" --game --trailer 2>&1)
    if ! grep -q "trailer mode: viewer/trailer.html -> viewer/grided_studio.html#trailer" <<<"$out" ||
       ! grep -q "/viewer/trailer.html" <<<"$out"; then
        echo "FAIL render: gridfall_runtime --game --trailer did not resolve viewer/trailer.html"
        echo "$out"
        exit 1
    fi
    echo "  ok   gridfall_runtime --game --trailer opens viewer/trailer.html"
fi
# WS-8: the C++ simulation, as packed into the studio, reproduces the golden
# hash under the JS WASI host (Node) and in a Web Worker in real Chromium.
# Exit 2 (no playwright) falls through: check_render.js then SKIPs the same way.
node tools/ci/check_wasm_sim.js "${1:-viewer/grided_studio.html}"
ec=$?
if [ "$ec" -ne 0 ] && [ "$ec" -ne 2 ]; then exit 1; fi
exec node tools/ci/check_render.js "${1:-viewer/grided_studio.html}" "${@:2}" --out "${RENDER_OUT:-docs/evidence}"
