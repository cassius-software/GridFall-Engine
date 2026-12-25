#!/usr/bin/env bash
# ===========================================================================
#  tools/ci/check_belief.sh - gate 27: the Bayesian log-odds evaluator
#
#  src/ai/bayesian_ace_evaluator.hpp revises the Grid's belief about where
#  Kira is with  log q' = alpha * (log q + log b) + c  on scalar, SSE2 and
#  AVX2 kernels. This gate holds it to the engine's determinism contract:
#
#   1. the boot self-test's Bayesian block passes (Julian's sector 0 / 1
#      numbers, gang diversion steering, SIMD == scalar bits);
#   2. the [belief] unit suite passes;
#   3. tools/ci/belief_kernel_probe.cpp - 256 000 awkward hypotheses (NaN,
#      +-inf, signed zero, subnormals, the clamp and lock edges) plus a
#      scripted 900-tick grid scenario - prints ONE digest and ONE grid hash
#      from every build: AVX2, SSE2-only (the MSVC x64 path), scalar, a second
#      compiler and, with GRIDFALL_ZIG, 32-bit SSE2, Windows under Wine and
#      wasm32 under wasmtime; the AVX2 build contains no FMA; and the studio's
#      JavaScript port (viewer/shared/gridfall_belief.js) prints the same two;
#   4. the scripted demo still lands on the golden state hash AND on the
#      pinned belief trajectory (content/golden/belief.hash): the map is
#      observational, it never moves the game;
#   5. the replay at 20/60/144 FPS and a .gsav saved mid-run and resumed
#      both end on the same belief hash.
#  Gate 20 additionally checks the belief hash on its second-compiler, musl,
#  i686 and wasm32 demo builds.
# ===========================================================================
set -uo pipefail
cd "$(dirname "$0")/../.." || exit 1
RUNTIME=${RUNTIME:-./build/cmake/gridfall_runtime}
TESTS=${TESTS:-./build/cmake/gridfall_tests}
[ -x "$RUNTIME" ] || RUNTIME=./build/gridfall_runtime
[ -x "$TESTS" ] || TESTS=./build/gridfall_tests
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
FAIL=0
ok()   { printf '  ok   %s\n' "$1"; }
bad()  { printf '  FAIL %s\n' "$1"; FAIL=$((FAIL+1)); }
skip() { printf '  SKIP %s\n' "$1"; }
GOLD_SIM=$(tr -d '[:space:]' < content/golden/rainline.hash)
GOLD_BEL=$(tr -d '[:space:]' < content/golden/belief.hash)
FLAGS="-std=c++20 -fno-exceptions -fno-rtti -ffp-contract=off -fno-fast-math -O2 -Wall -Wextra -I src"

# ---- 1. boot self-test ------------------------------------------------------
if line=$("$RUNTIME" --selftest 2>&1 | grep 'Bayesian log-odds AI'); then
    case "$line" in "[PASS]"*) ok "self-test: ${line#\[PASS\] }" ;; *) bad "self-test: $line" ;; esac
else
    bad "the boot self-test has no Bayesian log-odds line"
fi

# ---- 2. unit suite ----------------------------------------------------------
if "$TESTS" "[belief]" >"$TMP/t.log" 2>&1; then ok "[belief] suite: $(grep -o 'All tests passed.*' "$TMP/t.log")"
else bad "[belief] suite: $(grep -E 'FAILED|failed' "$TMP/t.log" | head -3)"; fi

# ---- 3. one kernel, one answer ---------------------------------------------
DIGESTS="$TMP/digests"; : > "$DIGESTS"; GRIDS="$TMP/grids"; : > "$GRIDS"
# the SSE2 / AVX2 rows exist only on x86; aarch64 (Graviton, arm64 macOS) runs
# the scalar kernel under both compilers instead, so 3 rows still have to agree
IS_X86=0; case "$(uname -m)" in x86_64|amd64|i?86) IS_X86=1 ;; esac
HAVE_AVX2=0; [ $IS_X86 -eq 1 ] && grep -qw avx2 /proc/cpuinfo 2>/dev/null && HAVE_AVX2=1
probe() {   # $1 label, $2 expected kernel, $3.. build command (output path appended), runner via RUN
    local label=$1 want=$2; shift 2
    if ! "$@" tools/ci/belief_kernel_probe.cpp -o "$TMP/probe_$label" >"$TMP/pb.log" 2>&1; then
        bad "$label: probe did not build: $(head -2 "$TMP/pb.log")"; return
    fi
    local out all
    if ! all=$(${RUN:-} "$TMP/probe_$label" 2>&1); then bad "$label: $(echo "$all" | tail -2)"; return; fi
    out=$(echo "$all" | tail -1)
    echo "$all" | grep -o 'belief grid scenario:.*hash=[0-9a-f]*' | sed 's/.*hash=//' >> "$GRIDS"
    case "$out" in
        *"belief kernel $want:"*"identical to the scalar reference"*)
            echo "${out##*digest=}" | cut -d, -f1 >> "$DIGESTS"; ok "$label: $out" ;;
        *) bad "$label: expected the $want kernel identical to scalar, got: $out" ;;
    esac
}
if [ $HAVE_AVX2 -eq 1 ]; then
    probe gcc-avx2 AVX2 g++ $FLAGS -msse2 -mavx2 -mfma
    if command -v objdump >/dev/null 2>&1; then
        n=$(objdump -d "$TMP/probe_gcc-avx2" | grep -c 'vfmadd\|vfmsub\|vfnmadd\|vfnmsub')
        [ "$n" -eq 0 ] && ok "the AVX2 build (-mavx2 -mfma) contains no fused multiply-add" \
                       || bad "the AVX2 build contains $n FMA instructions: results would differ from SSE2/scalar"
    fi
elif [ $IS_X86 -eq 1 ]; then
    skip "this CPU has no AVX2: the AVX2 kernel rows were not run"
else
    skip "$(uname -m) host: no SSE2 / AVX2 kernels, the scalar kernel is checked under gcc and clang"
fi
if [ $IS_X86 -eq 1 ]; then probe gcc-sse2 SSE2 g++ $FLAGS -msse2; else probe gcc-native scalar g++ $FLAGS; fi
probe gcc-scalar scalar g++ $FLAGS -DGRIDFALL_BELIEF_SCALAR
if command -v clang++ >/dev/null 2>&1; then
    if [ $IS_X86 -eq 0 ]; then probe clang-native scalar clang++ $FLAGS
    elif [ $HAVE_AVX2 -eq 1 ]; then probe clang-avx2 AVX2 clang++ $FLAGS -mavx2 -mfma; else probe clang-sse2 SSE2 clang++ $FLAGS; fi
fi
if [ -n "${GRIDFALL_ZIG:-}" ] && [ -x "${GRIDFALL_ZIG}" ]; then
    Z=$GRIDFALL_ZIG
    if [ $IS_X86 -eq 1 ]; then
        probe zig-i686 SSE2 "$Z" c++ -target x86-linux-musl -mcpu=i686 -msse2 -mfpmath=sse $FLAGS
    else
        skip "$(uname -m) host: the i686 and Windows x64 probe rows need an x86 CPU to run"
    fi
    WINE=""
    [ $IS_X86 -eq 1 ] || WINE=skip
    [ -z "$WINE" ] && for w in wine64 wine /usr/lib/wine/wine64; do command -v "$w" >/dev/null 2>&1 && { WINE=$(command -v "$w"); break; }; done
    if [ "$WINE" = skip ]; then :
    elif [ -n "$WINE" ]; then
        export WINEPREFIX="$TMP/wine" WINEDEBUG=-all
        RUN="$WINE" probe zig-windows-x64 SSE2 "$Z" c++ -target x86_64-windows-gnu $FLAGS
        "$(dirname "$WINE")/wineserver" -k >/dev/null 2>&1
    else
        skip "wine not installed: the Windows x64 probe row was not run"
    fi
    if PYTHONPATH="${GRIDFALL_WASMTIME_PATH:-}" python3 -c 'import wasmtime' 2>/dev/null; then
        cat > "$TMP/run_wasi.py" <<'PYEOF'
import os, sys
if os.environ.get('GRIDFALL_WASMTIME_PATH'): sys.path.insert(0, os.environ['GRIDFALL_WASMTIME_PATH'])
from wasmtime import Engine, Store, Module, Linker, WasiConfig
e = Engine(); s = Store(e); c = WasiConfig(); c.argv = ['probe']; c.inherit_stdout(); c.inherit_stderr(); s.set_wasi(c)
l = Linker(e); l.define_wasi()
try:
    l.instantiate(s, Module.from_file(e, sys.argv[1])).exports(s)['_start'](s)
except Exception as ex:
    if 'exit status 0' not in str(ex): print('wasm exit:', ex); sys.exit(1)
PYEOF
        RUN="env PYTHONPATH=${GRIDFALL_WASMTIME_PATH:-} python3 -I $TMP/run_wasi.py" \
            probe zig-wasm32 scalar "$Z" c++ -target wasm32-wasi $FLAGS
    else
        skip "wasmtime Python package not found: the wasm32 probe row was not run"
    fi
else
    skip "GRIDFALL_ZIG unset: 32-bit, Windows and wasm32 probe rows not run"
fi
n=$(sort -u "$DIGESTS" | wc -l)
rows=$(wc -l < "$DIGESTS")
if [ "$rows" -ge 3 ] && [ "$n" -eq 1 ]; then ok "all $rows kernel builds print the same digest $(head -1 "$DIGESTS")"
else bad "kernel builds disagree or too few ran ($rows rows, $n distinct digests)"; fi
gn=$(sort -u "$GRIDS" | wc -l); grows=$(wc -l < "$GRIDS")
if [ "$grows" -eq "$rows" ] && [ "$gn" -eq 1 ]; then ok "all $grows builds run the scripted grid scenario to hash $(head -1 "$GRIDS")"
else bad "grid scenario hashes disagree ($grows rows, $gn distinct: $(sort -u "$GRIDS" | tr '\n' ' '))"; fi
STUDIO=viewer/grided_studio.html
if command -v node >/dev/null 2>&1; then
    if out=$(node tools/ci/check_belief_js.js "$(head -1 "$DIGESTS")" "$(head -1 "$GRIDS")" "$STUDIO" 2>&1); then
        echo "$out" | grep '^  ok' | sed 's/^  ok   /  ok   studio JS: /'
    else
        echo "$out" | grep -v '^PASS'; FAIL=$((FAIL+1))
    fi
else
    skip "node not installed: the studio's JavaScript belief port was not checked"
fi

# ---- 4. demo: golden game, pinned belief ------------------------------------
"$RUNTIME" --demo --trace "$TMP/d.json" --log "$TMP/d.cmdlog" >"$TMP/demo.log" 2>&1 || bad "demo run failed"
H=$(grep -o 'state_hash=[0-9a-f]*' "$TMP/demo.log" | tail -1 | cut -d= -f2)
B=$(grep -o 'belief_hash=[0-9a-f]*' "$TMP/demo.log" | tail -1 | cut -d= -f2)
[ "$H" = "$GOLD_SIM" ] && ok "demo state_hash=$H (golden: the belief map never moves the game)" \
                       || bad "demo state_hash=$H, golden $GOLD_SIM"
if [ "$B" = "$GOLD_BEL" ]; then ok "demo $(grep -o 'belief_hash=.*' "$TMP/demo.log" | tail -1)"
else bad "demo belief_hash=$B, pinned $GOLD_BEL (if intended: echo $B > content/golden/belief.hash)"; fi
if grep -q '"bl":\[' "$TMP/d.json"; then ok "trace samples carry the belief summary (\"bl\") for the GridEd panel"
else bad "trace has no \"bl\" belief field"; fi

# ---- 5. replay rates + save / resume ----------------------------------------
"$RUNTIME" --replay "$TMP/d.cmdlog" >"$TMP/replay.log" 2>&1
nb=$(grep -o 'belief_hash=[0-9a-f]*' "$TMP/replay.log" | sort -u)
if grep -q 'PASS - deterministic' "$TMP/replay.log" && [ "$nb" = "belief_hash=$GOLD_BEL" ]; then
    ok "replay at 20/60/144 FPS: one belief hash ($GOLD_BEL)"
else
    bad "replay belief hashes: $(echo $nb) / $(grep 'REPLAY\] [PF]' "$TMP/replay.log")"
fi
"$RUNTIME" --demo --trace "$TMP/s.json" --log "$TMP/s.cmdlog" --save-at 333 --save "$TMP/s.gsav" >/dev/null 2>&1
if "$RUNTIME" --resume "$TMP/s.gsav" --log "$TMP/s.cmdlog" >"$TMP/r.log" 2>&1 && grep -q "belief_hash=$GOLD_BEL" "$TMP/r.log"; then
    ok "saved at tick 333, resumed: belief_hash=$GOLD_BEL (the map travels in the .gsav)"
else
    bad "resume belief: $(grep -o 'belief_hash=[0-9a-f]*' "$TMP/r.log") (pinned $GOLD_BEL)"
fi

# ---- 6. console: a decoy tip is anecdotal evidence ---------------------------
"$RUNTIME" --demo --trace "$TMP/c.json" --log "$TMP/c.cmdlog" --console "200:tip -12 4" >"$TMP/c.log" 2>&1
if grep -q 'tip (-12.0, 4.0) - anecdotal report, trust 0.10: +0.220 log-odds' "$TMP/c.log"; then
    ok "console 'tip -12 4': $(grep -o 'tip (-12.0.*' "$TMP/c.log" | head -1)"
else
    bad "console tip: $(grep CONSOLE "$TMP/c.log" | head -2)"
fi

[ $FAIL -eq 0 ] && echo "PASS Bayesian evaluator: kernels agree bit for bit, belief replay pinned, golden untouched"
exit $((FAIL > 0))
