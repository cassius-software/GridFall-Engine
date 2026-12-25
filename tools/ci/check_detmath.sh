#!/usr/bin/env bash
# ===========================================================================
#  tools/ci/check_detmath.sh - gate 20: detmath cross-platform hash lock (WS-1)
#
#  1. No libm transcendental call survives on a simulation path. (src/input/ is
#     exempt: it converts device geometry into a CommandFrame, and the command
#     log records the converted values, so replays never re-run that maths.)
#  2. The polynomial table in src/core/detmath.hpp is exactly what our own Remez
#     fitter produces (clean-room provenance, tools/detmath/fit_minimax.py).
#  3. tools/detmath/detmath_lock.cpp - 2.4 M detmath outputs hashed - is rebuilt
#     with two DIFFERENT compilers and every flag set available here, including
#     -mavx2 -mfma, and every build must print content/golden/detmath.hash.
#  4. The whole runtime is rebuilt with the compiler the primary build did NOT
#     use, and the scripted demo must land on content/golden/rainline.hash
#     and on the pinned Bayesian belief trajectory, content/golden/belief.hash.
#  Optional (GRIDFALL_ZIG=/path/to/zig): the lock AND the demo as static musl,
#  i686 (SSE) and wasm32-wasi builds, plus a check that a plain x87 i686 build
#  is refused at compile time. wasm runs under the wasmtime Python package
#  (GRIDFALL_WASMTIME_PATH may point at its site directory). Every optional row
#  that cannot run prints an explicit SKIP and is left out of the PASS count.
# ===========================================================================
set -uo pipefail
cd "$(dirname "$0")/../.." || exit 1
FAIL=0
ROWS=0
ok()   { printf '  ok   %s\n' "$1"; ROWS=$((ROWS+1)); }
bad()  { printf '  FAIL %s\n' "$1"; FAIL=$((FAIL+1)); }
skip() { printf '  SKIP %s\n' "$1"; }
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
GOLD_LOCK=$(tr -d '[:space:]' < content/golden/detmath.hash)
GOLD_SIM=$(tr -d '[:space:]' < content/golden/rainline.hash)
GOLD_BEL=$(tr -d '[:space:]' < content/golden/belief.hash)
FLAGS="-std=c++20 -fno-exceptions -fno-rtti -ffp-contract=off -fno-fast-math -Wall -Wextra -I src"
demo_hash() { grep -o 'state_hash=[0-9a-f]*' | tail -1 | cut -d= -f2; }
# "<state hash> <belief hash>" from one demo run's output (gate 27 pins the belief map)
demo_pair() { local o; o=$(cat); printf '%s %s' "$(echo "$o" | demo_hash)" \
              "$(echo "$o" | grep -o 'belief_hash=[0-9a-f]*' | tail -1 | cut -d= -f2)"; }
pair_ok() {   # $1 label, $2 "state belief"
    if [ "$2" = "$GOLD_SIM $GOLD_BEL" ]; then ok "$1: demo state_hash=$GOLD_SIM (golden), belief_hash=$GOLD_BEL (pinned)"
    else bad "$1: demo state/belief = $2, expected $GOLD_SIM $GOLD_BEL"; fi
}

# ---- 1. no libm trig on simulation paths ---------------------------------
# Any spelling: std::sin(, ::sinf (, __builtin_cosf(, sinh(, atan2l( ... A
# leading ':' is excluded, so detmath::sin( never matches while std::sin( does.
PAT='(^|[^A-Za-z0-9_:.])(std::|::)?(__builtin_)?(sin|cos|tan|asin|acos|atan|atan2|sinh|cosh|tanh|asinh|acosh|atanh|sincos)[fl]?[[:space:]]*\('
HITS=$(grep -rnE "$PAT" src --include='*.hpp' --include='*.cpp' --include='*.h' --include='*.hh' \
         --include='*.cc' --include='*.cxx' --include='*.inl' --include='*.ipp' \
       | grep -v '^src/input/' | grep -v '^src/core/detmath' | grep -vE '^\S+:[0-9]+:\s*//' || true)
if [ -z "$HITS" ]; then
    ok "no std::sin/cos/atan2 (or friends, any spelling) on a simulation path"
else
    bad "libm trigonometry on a simulation path:"; echo "$HITS" | sed 's/^/        /'
fi

# ---- 2. coefficients == clean-room Remez fit ------------------------------
if python3 -I -c 'import numpy' 2>/dev/null; then
    if out=$(python3 -I tools/detmath/fit_minimax.py --check 2>&1); then ok "$out"
    else bad "$out"; fi
else
    skip "numpy not installed: coefficient re-fit not run (the lock hash below still pins every bit)"
fi

# ---- 3. hash lock across compilers and flag sets --------------------------
BUILT=0
NCC=0
IS_X86=0; case "$(uname -m)" in x86_64|amd64|i?86) IS_X86=1 ;; esac
for CXX in g++ clang++; do
    command -v "$CXX" >/dev/null 2>&1 || continue
    NCC=$((NCC+1))
    SETS=("-O0" "-O2")
    [ $IS_X86 -eq 1 ] && SETS+=("-O3 -mavx2 -mfma")
    for SET in "${SETS[@]}"; do
        BIN="$TMP/lock_${CXX//+/x}_$(echo "$SET" | tr -c 'a-zA-Z0-9' _)"
        # shellcheck disable=SC2086
        if ! $CXX $FLAGS $SET tools/detmath/detmath_lock.cpp -o "$BIN" 2>"$TMP/cc.log"; then
            bad "$CXX $SET failed to compile the lock probe: $(head -3 "$TMP/cc.log")"; continue
        fi
        BUILT=$((BUILT+1))
        if line=$("$BIN" --expect "$GOLD_LOCK"); then ok "$CXX $SET -> $line"
        else bad "$CXX $SET -> $line"; fi
    done
done
if [ $NCC -lt 2 ]; then
    if [ "${GRIDFALL_DETMATH_SINGLE_CC:-0}" = "1" ]; then
        skip "only $NCC compiler available (GRIDFALL_DETMATH_SINGLE_CC=1): cross-compiler rows not run"
    else
        bad "only $NCC compiler(s) available; gate 20 needs g++ and clang++ (or set GRIDFALL_DETMATH_SINGLE_CC=1)"
    fi
fi

# ---- 4. the scripted demo, rebuilt with the OTHER compiler ----------------
PRIMARY=$(grep -m1 '^CMAKE_CXX_COMPILER:' build/cmake/CMakeCache.txt 2>/dev/null | cut -d= -f2)
[ -n "$PRIMARY" ] && PRIMARY=$(readlink -f "$PRIMARY" 2>/dev/null || echo "$PRIMARY")
case "$(basename "${PRIMARY:-g++}")" in *clang*) SECOND=g++ ;; *) SECOND=clang++ ;; esac   # the one NOT used
if command -v "$SECOND" >/dev/null 2>&1; then
    # shellcheck disable=SC2086
    if $SECOND $FLAGS -O1 src/main.cpp -o "$TMP/runtime_2nd" 2>"$TMP/cc.log"; then
        H=$("$TMP/runtime_2nd" --demo --trace "$TMP/t.json" --log "$TMP/d.cmdlog" | demo_pair)
        pair_ok "$SECOND -O1 runtime (primary build: $(basename "${PRIMARY:-g++}"))" "$H"
    else
        bad "$SECOND could not build the runtime: $(head -3 "$TMP/cc.log")"
    fi
elif [ "${GRIDFALL_DETMATH_SINGLE_CC:-0}" = "1" ]; then
    skip "$SECOND not found: second-compiler demo not run (GRIDFALL_DETMATH_SINGLE_CC=1)"
else
    bad "$SECOND not found: cannot rebuild the runtime with a second compiler"
fi

# ---- optional: other libcs / ISAs through zig ------------------------------
if [ -n "${GRIDFALL_ZIG:-}" ] && [ -x "${GRIDFALL_ZIG}" ]; then
    Z=$GRIDFALL_ZIG
    zig_row() {   # $1 label, $2 target, $3 extra flags
        # shellcheck disable=SC2086
        if $Z c++ -target "$2" $3 $FLAGS -O2 tools/detmath/detmath_lock.cpp -o "$TMP/lock_$1" 2>"$TMP/zc.log"; then
            line=$("$TMP/lock_$1" --expect "$GOLD_LOCK") && ok "zig $2 $3 lock -> $line" || bad "zig $2 lock -> $line"
        else
            bad "zig $2 could not build the lock probe: $(head -3 "$TMP/zc.log")"
        fi
        # shellcheck disable=SC2086
        if $Z c++ -target "$2" $3 $FLAGS -O1 src/main.cpp -o "$TMP/rt_$1" 2>"$TMP/zc.log"; then
            H=$("$TMP/rt_$1" --demo --trace "$TMP/t_$1.json" --log "$TMP/d_$1.cmdlog" | demo_pair)
            pair_ok "zig $2 runtime" "$H"
        else
            bad "zig $2 could not build the runtime: $(head -3 "$TMP/zc.log")"
        fi
    }
    zig_row musl x86_64-linux-musl ""
    if [ $IS_X86 -eq 1 ]; then
        zig_row i686 x86-linux-musl "-msse2 -mfpmath=sse"
        # an x87 build must not compile at all (detmath.hpp #error)
        # shellcheck disable=SC2086
        if $Z c++ -target x86-linux-musl -mcpu=i686 $FLAGS -O2 tools/detmath/detmath_lock.cpp -o "$TMP/x87" 2>"$TMP/zc.log"; then
            bad "a plain x87 i686 build compiled; detmath.hpp must refuse it"
        elif grep -q "no x87 excess precision" "$TMP/zc.log"; then
            ok "plain x87 i686 build refused at compile time (detmath.hpp guard)"
        else
            bad "x87 i686 build failed for an unexpected reason: $(head -3 "$TMP/zc.log")"
        fi
    fi
    # shellcheck disable=SC2086
    if PYTHONPATH="${GRIDFALL_WASMTIME_PATH:-}" python3 -c 'import wasmtime' 2>/dev/null; then
        if $Z c++ -target wasm32-wasi $FLAGS -O2 tools/detmath/detmath_lock.cpp -o "$TMP/lock.wasm" 2>"$TMP/zc.log" &&
           $Z c++ -target wasm32-wasi $FLAGS -O1 src/main.cpp -o "$TMP/rt.wasm" 2>>"$TMP/zc.log"; then
            cat > "$TMP/run_wasi.py" <<'EOF'
import os, sys
if os.environ.get('GRIDFALL_WASMTIME_PATH'): sys.path.insert(0, os.environ['GRIDFALL_WASMTIME_PATH'])
from wasmtime import Engine, Store, Module, Linker, WasiConfig
root, wasm = sys.argv[1], sys.argv[2]
e = Engine(); s = Store(e); c = WasiConfig(); c.argv = ['gridfall'] + sys.argv[3:]
c.preopen_dir(root, '.'); c.inherit_stdout(); c.inherit_stderr(); s.set_wasi(c)
l = Linker(e); l.define_wasi()
try:
    l.instantiate(s, Module.from_file(e, wasm)).exports(s)['_start'](s)
except Exception as ex:
    if 'exit status 0' not in str(ex): print('wasm exit:', ex)
EOF
            line=$(PYTHONPATH="${GRIDFALL_WASMTIME_PATH:-}" python3 -I "$TMP/run_wasi.py" . "$TMP/lock.wasm" --expect "$GOLD_LOCK" 2>&1)
            case "$line" in *"$GOLD_LOCK"*) ok "zig wasm32-wasi lock -> $line" ;; *) bad "wasm32-wasi lock -> $line" ;; esac
            mkdir -p "$TMP/wasm_out"
            H=$(PYTHONPATH="${GRIDFALL_WASMTIME_PATH:-}" python3 -I "$TMP/run_wasi.py" . "$TMP/rt.wasm" --demo \
                  --trace build/wasi_trace.json --log build/wasi.cmdlog 2>&1 | demo_pair)
            pair_ok "zig wasm32-wasi runtime" "$H"
        else
            bad "zig wasm32-wasi build failed: $(head -3 "$TMP/zc.log")"
        fi
    else
        skip "wasmtime Python package not found: wasm32-wasi rows not run (set GRIDFALL_WASMTIME_PATH)"
    fi
    # WS-8: the browser build the studio embeds must be what these sources compile to today
    if line=$(scripts/build_wasm.sh --verify 2>&1); then ok "studio wasm: $line"; else bad "studio wasm: $line"; fi
else
    skip "GRIDFALL_ZIG unset: musl / i686-SSE / wasm32 rows not run"
fi

[ $FAIL -eq 0 ] && echo "PASS detmath: lock $GOLD_LOCK + demo $GOLD_SIM + belief $GOLD_BEL held on all $ROWS executed rows ($BUILT native lock builds, $NCC compilers)"
exit $((FAIL > 0))
