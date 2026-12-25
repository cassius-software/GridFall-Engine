#!/usr/bin/env bash
# Golden state-hash gate: the scripted scenario must reproduce bit-for-bit.
#
# This pins the *reference* toolchain (GCC or Clang, x86-64, the flags in
# CMakeLists.txt). Floating-point results may legally differ by one ulp on a
# different ISA/optimiser, so CI compares on the same image; a mismatch means a
# gameplay-affecting change was made without regenerating the golden file.
set -uo pipefail
cd "$(dirname "$0")/../.." || exit 1
RUNTIME=${RUNTIME:-./build/cmake/gridfall_runtime}
[ -x "$RUNTIME" ] || RUNTIME=./build/gridfall_runtime
GOLDEN=content/golden/rainline.hash
OUT=$(mktemp)
"$RUNTIME" --demo --trace /tmp/ci_trace.json --log /tmp/ci.cmdlog >"$OUT" 2>&1 || { echo "FAIL demo run"; exit 1; }
HASH=$(grep -o 'state_hash=[0-9a-f]*' "$OUT" | head -1 | cut -d= -f2)
if [ ! -f "$GOLDEN" ]; then echo "$HASH" > "$GOLDEN"; echo "PASS golden created ($HASH)"; rm -f "$OUT"; exit 0; fi
EXPECTED=$(tr -d '[:space:]' < "$GOLDEN")
if [ "$HASH" = "$EXPECTED" ]; then
    echo "PASS golden state hash $HASH"
    rm -f "$OUT"; exit 0
fi
echo "FAIL state hash changed: expected $EXPECTED, got $HASH"
echo "     if this change is intentional: echo $HASH > $GOLDEN"
rm -f "$OUT"; exit 1
