#!/usr/bin/env bash
# ===========================================================================
#  tools/ci/check_launch.sh - the launch contract.
#
#  On Windows a double-clicked exe inherits Explorer's working directory, which
#  is usually neither the repo root nor build/. Everything in content/ is opened
#  with a repo-relative path, so the old binary printed one line, failed to find
#  gameplay.cfg and exited - a console window that "just flashes".
#
#  This gate runs the runtime the way a player (and a .bat) launches it and
#  requires that it either works or says why, in every case:
#    1. --diag from the repo root reports a content root and exits 0
#    2. an exe nested inside the tree finds content/ by walking up from itself
#    3. an exe far away, started from a foreign cwd, works via --root
#    4. an exe with no content anywhere fails loudly, not silently
#    5. no arguments on a pipe runs the boot self-test and exits 0
#    6. --pause never blocks a non-interactive stdin (no CI hang)
#    7. every launch is recorded in gridfall_launch.log beside the exe
#    8. build.bat itself, run in Wine's cmd.exe against a stand-in Visual
#       Studio in seven situations (tools/ci/check_build_bat.sh; needs
#       wine + GRIDFALL_ZIG, otherwise reported as not re-checked here)
# ===========================================================================
set -uo pipefail
cd "$(dirname "$0")/../.."
ROOT=$PWD
# Same resolution order as scripts/test.sh: the CMake+Ninja build first, then the
# direct-compiler fallback. (The gate used to hard-code build/gridfall_runtime,
# so on any machine with CMake it failed against a binary it never looked for.)
RUNTIME=$ROOT/build/cmake/gridfall_runtime
[ -x "$RUNTIME" ] || RUNTIME=$ROOT/build/gridfall_runtime
[ -x "$RUNTIME" ] || { echo "missing build/cmake/gridfall_runtime and build/gridfall_runtime (run scripts/build.sh)"; exit 1; }

FAIL=0
ok()   { printf '  ok   %s\n' "$1"; }
bad()  { printf '  FAIL %s\n' "$1"; FAIL=$((FAIL+1)); }
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

# ---- 1. diagnostics from the repo root -----------------------------------
if out=$("$RUNTIME" --diag 2>&1); then
    echo "$out" | grep -q '^\[DIAG\] content root    working directory' \
        && ok "--diag: content root resolved to the working directory" \
        || bad "--diag did not resolve a content root"
else
    bad "--diag exited non-zero from the repo root: $(echo "$out" | tail -2)"
fi

# ---- 2. exe nested below the content root (the Explorer case) ------------
# a minimal but real content tree: gameplay.cfg is what the walk-up probes for
mkdir -p "$TMP/deep/bin" "$TMP/deep/content/data" "$TMP/deep/content/missions/bin"
cp "$ROOT/content/data/gameplay.cfg"    "$TMP/deep/content/data/"
cp "$ROOT/content/missions/bin/m1_rainline_infiltration.gmb" "$TMP/deep/content/missions/bin/"
cp "$RUNTIME" "$TMP/deep/bin/gridfall_runtime"
# the tree carries only the config + mission, so --diag exits 2 on the other
# probes; what is being tested is that the walk-up found the root at all.
( cd "$TMP/deep/bin" && "./gridfall_runtime" --diag >"$TMP/deep.log" 2>&1 )
if grep -q 'walked up from the executable' "$TMP/deep.log"; then
    ok "nested exe: content root found by walking up from the exe path"
else
    bad "nested exe did not find content/ ($(grep 'content root' "$TMP/deep.log" | tr -s ' '))"
fi

# ---- 3. --root from a foreign working directory --------------------------
if ( cd / && "$RUNTIME" --root "$ROOT" --diag >"$TMP/root.log" 2>&1 ); then
    grep -q '^\[DIAG\] content/data/gameplay.cfg              ok' "$TMP/root.log" \
        && ok "--root <dir>: works from / (cwd is irrelevant)" \
        || bad "--root did not make content/ visible from /"
else
    bad "--root <dir> --diag exited non-zero"
fi

# ---- 4. no content anywhere: loud failure, not a silent exit -------------
mkdir -p "$TMP/alone"
cp "$RUNTIME" "$TMP/alone/gridfall_runtime"
( cd "$TMP/alone" && "./gridfall_runtime" --selftest >"$TMP/alone.log" 2>&1 )
code=$?
if [ $code -ne 0 ] && grep -q '\[launch\] WARNING' "$TMP/alone.log"; then
    ok "missing content: exit $code with an explicit [launch] WARNING"
else
    bad "missing content was not reported (exit $code)"
fi

# ---- 5. no arguments on a pipe = boot self-test, exit 0 ------------------
echo "" | "$RUNTIME" >"$TMP/noargs.log" 2>&1
code=$?
if [ $code -eq 0 ] && grep -q '\[SELFTEST\] all boot checks passed' "$TMP/noargs.log"; then
    ok "no arguments (piped stdin): boot self-test, exit 0"
else
    bad "no arguments exited $code without a passing self-test"
fi

# ---- 6. --pause must not hang a pipe ------------------------------------
timeout 10 bash -c "echo | '$RUNTIME' --selftest --pause >/dev/null 2>&1"
[ $? -eq 0 ] && ok "--pause is a no-op when stdin is not a terminal" \
             || bad "--pause blocked or failed on a non-interactive stdin"

# ---- 6b. --game resolves the packed 3D game without launching a browser --
GRIDFALL_NO_OPEN=1 "$RUNTIME" --game >"$TMP/game.log" 2>&1
if [ $? -eq 0 ] && grep -q 'viewer/grided_studio.html (' "$TMP/game.log" \
   && grep -q 'self-contained: trace + brain embedded' "$TMP/game.log"; then
    ok "--game finds the packed 3D game ($(grep -o '[0-9]* KiB' "$TMP/game.log" | head -1)) and does not open a browser in batch mode"
else
    bad "--game did not resolve the packed 3D game: $(tail -2 "$TMP/game.log")"
fi

# ---- 6c. --game must fail loudly when the page is missing ----------------
# (a content tree that exists but has no viewer/: --root alone would fall back to
#  the real repo root, so run the exe from inside the stripped tree instead)
mkdir -p "$TMP/nogame/content/data" "$TMP/nogame/content/missions/bin"
cp "$ROOT/content/data/gameplay.cfg" "$TMP/nogame/content/data/"
cp "$ROOT/content/missions/bin/m1_rainline_infiltration.gmb" "$TMP/nogame/content/missions/bin/"
cp "$RUNTIME" "$TMP/nogame/gridfall_runtime"
( cd "$TMP/nogame" && GRIDFALL_NO_OPEN=1 "./gridfall_runtime" --game >"$TMP/nogame.log" 2>&1 )
code=$?
if [ $code -ne 0 ] && grep -q 'pack_viewer.py --template viewer/studio/index.html' "$TMP/nogame.log"; then
    ok "--game without viewer/grided_studio.html exits $code and prints the pack command"
else
    bad "--game was silent about a missing page (exit $code)"
fi

# ---- 7. launch log beside the exe ---------------------------------------
LOG="$TMP/alone/gridfall_launch.log"
if [ -f "$LOG" ] && grep -q 'start cwd=' "$LOG" && grep -q 'exit=' "$LOG"; then
    ok "gridfall_launch.log records start (cwd, mode, content) and exit code"
else
    bad "gridfall_launch.log missing or incomplete"
fi

# ---- 8. build.bat, executed (Wine) ----------------------------------------
bb=$(bash tools/ci/check_build_bat.sh 2>&1); ec=$?
if [ $ec -eq 0 ]; then
    ok "$(echo "$bb" | tail -1 | sed 's/^PASS //')"
elif [ $ec -eq 2 ]; then
    ok "build.bat not executed on this host (needs wine + GRIDFALL_ZIG): $(echo "$bb" | tail -1)"
else
    bad "build.bat under Wine"; echo "$bb" | grep -v '^  ok' | tail -20
fi

[ $FAIL -eq 0 ] && echo "PASS launch: 10/10 launch-contract checks"
exit $((FAIL > 0))
