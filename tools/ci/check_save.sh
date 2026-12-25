#!/usr/bin/env bash
# Gate 26 (WS-7): .gsav save / load state-hash identity, and the dev console.
#   1. Catch2 [save] + [console]: every byte of every saved type is saved or
#      padding; save at T -> load -> T+300 identical on Rainline and on m2-m5
#      in Venom, a CQC execution, the hitstop duck and a collapse; damaged /
#      truncated / foreign files refused; the ten console commands, and a
#      console session that is deterministic and survives a save
#   2. the runtime: the Rainline demo saved at ticks 0, 333 and 650 and each
#      save resumed with the demo's command log ends on the golden hash
#   3. a console session in the command log (GCL1 v3): replayed at 20/60/144
#      FPS and resumed from a save taken mid-session, both identical
#   4. a save with one flipped byte is refused by name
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
GOLDEN=$(tr -d ' \n\r' < content/golden/rainline.hash)

if "$TESTS" "[save],[console]" >"$TMP/t.log" 2>&1; then
    ok "[save] + [console]: $(grep -o 'All tests passed.*' "$TMP/t.log")"
else
    bad "[save]/[console] suites: $(grep -E 'FAILED|failed' "$TMP/t.log" | head -5)"
fi

for T in 0 333 650; do
    if ! "$RUNTIME" --demo --trace "$TMP/d.json" --log "$TMP/d.cmdlog" --save-at "$T" --save "$TMP/d$T.gsav" >"$TMP/d$T.log" 2>&1; then
        bad "demo with --save-at $T failed ($(tail -2 "$TMP/d$T.log"))"; continue
    fi
    size=$(wc -c <"$TMP/d$T.gsav")
    if "$RUNTIME" --resume "$TMP/d$T.gsav" --log "$TMP/d.cmdlog" >"$TMP/r$T.log" 2>&1 \
       && grep -q "state_hash=$GOLDEN.*IDENTICAL" "$TMP/r$T.log" && grep -q 'mission_completed=1' "$TMP/r$T.log"; then
        ok "Rainline saved at tick $T ($size bytes), reloaded, finished on the golden $GOLDEN"
    else
        bad "Rainline resume from tick $T: $(grep RESUME "$TMP/r$T.log" | tail -2)"
    fi
done

"$RUNTIME" --demo --trace "$TMP/c.json" --log "$TMP/c.cmdlog" --save-at 310 --save "$TMP/c.gsav" \
    --console "100:god" --console "150:timescale 0.5" --console "260:set_ai alert" \
    --console "300:spawn_veh apc" --console "320:venom_trigger" --console "400:demolish 6" \
    --console "450:set_heat 6" --console "500:noclip" >"$TMP/c.log" 2>&1
lines=$(grep -c '^\[CONSOLE\]' "$TMP/c.log")
if [ "$lines" -eq 8 ] && "$RUNTIME" --replay "$TMP/c.cmdlog" >"$TMP/cr.log" 2>&1 \
   && grep -q '8 console lines' "$TMP/cr.log" && grep -q 'PASS - deterministic' "$TMP/cr.log"; then
    ok "console session (8 commands) in the command log replays identically at 20/60/144 FPS"
else
    bad "console session replay: $lines lines; $(grep REPLAY "$TMP/cr.log" | tail -3)"
fi
if "$RUNTIME" --resume "$TMP/c.gsav" --log "$TMP/c.cmdlog" >"$TMP/cs.log" 2>&1 && grep -q IDENTICAL "$TMP/cs.log"; then
    ok "a save taken mid-session (tick 310, god + timescale on) resumes through the rest of the session identically"
else
    bad "console session resume: $(grep RESUME "$TMP/cs.log" | tail -2)"
fi

python3 - "$TMP/d333.gsav" "$TMP/bad.gsav" <<'PY'
import sys
b = bytearray(open(sys.argv[1], 'rb').read())
b[len(b) // 2] ^= 0x10
open(sys.argv[2], 'wb').write(b)
PY
if ! "$RUNTIME" --resume "$TMP/bad.gsav" --log "$TMP/d.cmdlog" >"$TMP/bad.log" 2>&1 && grep -q 'checksum' "$TMP/bad.log"; then
    ok "a save with one flipped byte is refused: $(grep -o 'corrupt.*' "$TMP/bad.log" | head -1)"
else
    bad "a damaged save was not refused ($(tail -2 "$TMP/bad.log"))"
fi
[ "$fail" -eq 0 ] && echo "PASS save/load: .gsav state-hash identity + replayable dev console" || exit 1
