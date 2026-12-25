#!/usr/bin/env bash
# Gate 25 (WS-6): acoustic raycasting & WebAudio DSP graph verification.
#   1. C++ acoustics: the Catch2 [acoustics] suite (inverse distance, per-material
#      transmission and low-pass, structural portals, Sabine RT60, sonic snaps,
#      the -24 dB / 120 ms hitstop, and a deterministic m4 cue stream)
#   2. the cross-language golden: --audiotest re-evaluates 130 source/listener
#      pairs and must reproduce content/golden/acoustics.json byte for byte
#   3. the WebAudio half: tools/ci/check_audio.js re-runs those 130 cases through
#      the JS port, then renders every synth voice offline in Chromium and
#      measures it, then the mixer (routing, mute / solo / OFF silence, the
#      limiter ceiling, automix, loudness), the object renderer's orientation
#      and height layer, the supersonic crack, repeatable renders, and the
#      options panel with and without localStorage (exit 2 = no headless
#      browser here, reported as SKIP)
set -uo pipefail
cd "$(dirname "$0")/../.." || exit 1
RUNTIME=${RUNTIME:-./build/cmake/gridfall_runtime}
TESTS=${TESTS:-./build/cmake/gridfall_tests}
[ -x "$RUNTIME" ] || RUNTIME=./build/gridfall_runtime
[ -x "$TESTS" ] || TESTS=./build/gridfall_tests
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
fail=0
ok()  { echo "  ok   $*"; }
bad() { echo "  FAIL $*"; fail=1; }

if "$TESTS" "[acoustics]" >"$TMP/a.log" 2>&1; then
    ok "C++ acoustics: $(grep -o 'All tests passed.*' "$TMP/a.log")"
else
    bad "[acoustics] suite: $(grep -E 'FAILED|failed' "$TMP/a.log" | head -5)"
fi

if "$RUNTIME" --audiotest --dump "$TMP/acoustics.json" >"$TMP/at.log" 2>&1 \
   && cmp -s "$TMP/acoustics.json" content/golden/acoustics.json; then
    ok "golden: --audiotest reproduces content/golden/acoustics.json ($(wc -c <content/golden/acoustics.json) bytes)"
else
    bad "golden: --audiotest output differs from content/golden/acoustics.json ($(tail -2 "$TMP/at.log"))"
fi
[ "$fail" -eq 0 ] || exit 1

node tools/ci/check_audio.js "${1:-viewer/grided_studio.html}"
exit $?
