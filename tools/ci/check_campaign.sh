#!/usr/bin/env bash
# Gate 24 (WS-5): the campaign - Level 1 (the m0 tutorial) and the five missions.
#   1. bytecode: every mission YAML recompiles to exactly its checked-in bin/*.gmb
#   2. m1: the scripted Rainline run finishes with all three of its Winters Files
#      (campaign mask 0x007, the mask m2 starts from)
#   3. m0 and m2-m5 and every boss / trap / unlock rule: the Catch2 [campaign]
#      suite, which plays each mission end to end with a scripted player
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

n=0
for y in content/missions/m[0-5]_*.yaml; do
    stem=$(basename "$y" .yaml)
    if python3 tools/gridc/gridc.py mission --yaml "$y" --out "$TMP/$stem.gmb" >"$TMP/gridc.log" 2>&1 \
       && cmp -s "$TMP/$stem.gmb" "content/missions/bin/$stem.gmb"; then
        n=$((n+1))
    else
        bad "$stem: bytecode does not match content/missions/bin/$stem.gmb ($(head -3 "$TMP/gridc.log"))"
    fi
done
[ "$n" -eq 6 ] && ok "6/6 missions (Level 1 + m1-m5) compile to their checked-in bytecode" || bad "only $n/6 missions compiled"

if "$RUNTIME" --demo --trace "$TMP/m1.json" --log "$TMP/m1.cmdlog" >"$TMP/m1.log" 2>&1 \
   && grep -q 'mission_completed=1' "$TMP/m1.log"; then
    last=$(grep -o '"wf":[0-9]*' "$TMP/m1.json" | tail -1 | cut -d: -f2)
    if [ "${last:-0}" = "7" ]; then ok "m1 Rainline: scripted run complete, Winters Files 01-03 recovered (mask 0x007)"
    else bad "m1 Rainline: finished with campaign mask ${last:-?}, expected 7"; fi
else
    bad "m1 Rainline: scripted run did not complete ($(tail -3 "$TMP/m1.log"))"
fi

if "$TESTS" "[campaign]" >"$TMP/c.log" 2>&1; then
    ok "Level 1 + m2-m5 + bosses/traps/unlocks: $(grep -o 'All tests passed.*' "$TMP/c.log")"
else
    bad "[campaign] suite: $(grep -E 'FAILED|failed' "$TMP/c.log" | head -5)"
fi
[ "$fail" -eq 0 ] && echo "PASS campaign: Level 1 + m1-m5 bytecode + scripted end-to-end runs" || exit 1
