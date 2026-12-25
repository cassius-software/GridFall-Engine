#!/usr/bin/env bash
# ===========================================================================
#  tools/ci/check_build_bat.sh - build.bat's toolchain selection, run under Wine
#
#  build.bat is the Windows entry point and the one file no Linux gate could
#  execute, which is how a 32-bit developer prompt and a missing user32.lib
#  reached a player. This runs it for real in Wine's cmd.exe against a
#  stand-in Visual Studio: tools/ci/winstub/ holds stub vswhere.exe, where.exe
#  and two cl.exe builds (x86 and x64) whose banners match the real ones; the
#  x64 stub "compiles" by dropping in the genuine Windows runtime, built here
#  with zig, so build.bat's own boot self-test runs the real program.
#
#  The tree is copied into a folder whose name has spaces and parentheses
#  ("gridfall (1)", what Explorer makes of a second download), then:
#    A  32-bit Developer Command Prompt (x86 cl on PATH)  -> switches to x64, builds, self-test passes
#    B  plain prompt, Visual Studio installed             -> vcvars64.bat, builds
#    C  x64 Native Tools prompt                           -> uses the cl already on PATH
#    D  only a Preview / Insiders Visual Studio           -> found through -prerelease
#    E  32-bit prompt, no Visual Studio findable          -> exit 1 with the x64-prompt advice
#    F  nothing installed                                 -> exit 1, "no C++ compiler found"
#    G  "build.bat tests" from the 32-bit prompt           -> the test binary links with an 8 MB stack
#  Every successful build must pass /EHs-c- /D_HAS_EXCEPTIONS=0 /MT and link
#  user32.lib shell32.lib, and the 32-bit cl must never be asked to compile.
#  build.bat itself must have CRLF line endings.
#
#  Honest limits: Wine's cmd.exe is a reimplementation, so this proves the
#  control flow, quoting and environment handling, not every quirk of
#  Windows' own cmd.exe; MSVC itself is never run.
#
#  Needs wine (wine64) and GRIDFALL_ZIG. Exit 2 when either is missing.
# ===========================================================================
set -uo pipefail
cd "$(dirname "$0")/../.." || exit 1
ROOT=$PWD

WINE=""
for w in wine64 wine /usr/lib/wine/wine64; do
    if command -v "$w" >/dev/null 2>&1; then WINE=$(command -v "$w"); break; fi
done
Z=${GRIDFALL_ZIG:-}
if [ -z "$WINE" ] || [ -z "$Z" ] || [ ! -x "$Z" ]; then
    echo "SKIP build.bat under Wine: needs wine and GRIDFALL_ZIG"; exit 2
fi

FAIL=0
ok()  { printf '  ok   %s\n' "$1"; }
bad() { printf '  FAIL %s\n' "$1"; FAIL=$((FAIL+1)); }
TMP=$(mktemp -d)
export WINEPREFIX="$TMP/prefix" WINEDEBUG=-all
cleanup() { WINEPREFIX="$TMP/prefix" "$(dirname "$WINE")/wineserver" -k >/dev/null 2>&1; rm -rf "$TMP"; }
trap cleanup EXIT

# ---- line endings -----------------------------------------------------------
lines=$(wc -l < build.bat); crlf=$(grep -c $'\r$' build.bat)
if [ "$lines" -gt 0 ] && [ "$crlf" -eq "$lines" ] && git check-attr eol build.bat | grep -q 'eol: crlf'; then
    ok "build.bat: CRLF on all $lines lines, pinned by .gitattributes"
else
    bad "build.bat must be CRLF ($crlf of $lines lines) and pinned with '*.bat text eol=crlf' in .gitattributes"
fi

# ---- the Windows runtime and the stubs --------------------------------------
X="$Z c++ -target x86_64-windows-gnu"
XC="$Z cc -target x86_64-windows-gnu -O1"
# shellcheck disable=SC2086
if ! $X -std=c++20 -fno-exceptions -fno-rtti -ffp-contract=off -fno-fast-math -O1 -I src \
        src/main.cpp -o "$TMP/gridfall_runtime.exe" >"$TMP/build.log" 2>&1; then
    bad "zig could not build the Windows runtime: $(head -3 "$TMP/build.log")"; exit 1
fi
timeout 300 "$WINE" wineboot -i >/dev/null 2>&1
C="$WINEPREFIX/drive_c"
[ -d "$C/windows" ] || { bad "wineboot did not create a prefix"; exit 1; }
VSDIR="$C/Program Files/Microsoft Visual Studio/18/Community/VC/Auxiliary/Build"
mkdir -p "$C/gfstub/x64" "$C/gfstub/x86" "$C/gfstub/sys" "$VSDIR" \
         "$C/Program Files (x86)/Microsoft Visual Studio/Installer"
# shellcheck disable=SC2086
$XC -DSTUB_ARCH='"x64"' tools/ci/winstub/cl_stub.c -o "$C/gfstub/x64/cl.exe" &&
$XC -DSTUB_ARCH='"x86"' tools/ci/winstub/cl_stub.c -o "$C/gfstub/x86/cl.exe" &&
$XC tools/ci/winstub/where_stub.c -o "$C/gfstub/sys/where.exe" &&
$XC tools/ci/winstub/vswhere_stub.c -o "$C/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe" \
    || { bad "zig could not build the stubs"; exit 1; }
cp "$TMP/gridfall_runtime.exe" "$C/gfstub/gridfall_runtime.exe"
# vcvars64.bat: records what it inherited, then puts the x64 compiler first.
printf '%s\r\n' '@echo off' \
    'echo vcvars64 ran INCLUDE=[%INCLUDE%] LIB=[%LIB%] START=[%VSCMD_START_DIR%]>>"%STUB_LOG%"' \
    'set "PATH=C:\gfstub\x64;%PATH%"' 'set "INCLUDE=C:\gfstub\inc64;%INCLUDE%"' \
    'set "LIB=C:\gfstub\lib64;%LIB%"' 'set "VSCMD_ARG_TGT_ARCH=x64"' \
    'echo ** Visual Studio Developer Command Prompt (stand-in)' > "$VSDIR/vcvars64.bat"

# ---- the tree, in a folder named like a second download ----------------------
TREE="$TMP/dl/gridfall (1)/gridfall-engine"
mkdir -p "$TREE"
git ls-files -z | tar --null -T - -cf - | tar -x -C "$TREE"
WTREE="Z:$(printf '%s' "$TREE" | tr '/' '\\')"

# scenario NAME SETUP-LINES ARGS -> sets OUT, LOG, EC
scenario() {
    rm -f "$C/gfstub/log.txt" "$TREE/build/gridfall_runtime.exe"
    {
        printf '@echo off\r\n'
        printf 'set "PATH=C:\\gfstub\\sys;%%PATH%%"\r\n'
        printf 'set "__VSCMD_PREINIT_PATH=%%PATH%%"\r\n'
        printf 'set "STUB_LOG=C:\\gfstub\\log.txt"\r\n'
        printf 'set "STUB_EXE=C:\\gfstub\\gridfall_runtime.exe"\r\n'
        printf 'set "STUB_VSPATH=C:\\Program Files\\Microsoft Visual Studio\\18\\Community"\r\n'
        printf '%s\n' "$2" | sed 's/$/\r/'
        printf 'cd /d "%s"\r\n' "$WTREE"
        printf 'call build.bat %s\r\n' "$3"
        printf 'echo SCENARIO_EXIT=%%errorlevel%%\r\n'
    } > "$C/scenario.bat"
    OUT=$(timeout 600 "$WINE" cmd /c 'C:\scenario.bat' 2>&1 | tr -d '\r')
    LOG=$( [ -f "$C/gfstub/log.txt" ] && tr -d '\r' < "$C/gfstub/log.txt" )
    EC=$(printf '%s\n' "$OUT" | sed -n 's/^SCENARIO_EXIT=//p' | tail -1)
}
built_x64() {  # NAME
    local why=""
    [ "$EC" = "0" ] || why="exit $EC"
    printf '%s\n' "$OUT" | grep -q '^\[SELFTEST\] all boot checks passed' || why="$why; no passing self-test"
    printf '%s\n' "$LOG" | grep -q '^x86 cl:' && why="$why; the 32-bit cl was used"
    local line; line=$(printf '%s\n' "$LOG" | grep '^x64 cl:' | head -1)
    for flag in /EHs-c- /D_HAS_EXCEPTIONS=0 /MT /fp:strict /GR- user32.lib shell32.lib; do
        printf '%s\n' "$line" | grep -q -- " $flag" || why="$why; x64 cl line lacks $flag"
    done
    if [ -z "$why" ]; then ok "$1"; else bad "$1 ($why)"; printf '%s\n' "$OUT" | tail -15; fi
}

scenario A 'set "PATH=C:\gfstub\x86;%PATH%"
set "INCLUDE=C:\gfstub\inc86"
set "LIB=C:\gfstub\lib86"
set "VSCMD_ARG_TGT_ARCH=x86"' nopause
built_x64 "A 32-bit developer prompt: switches to x64, builds, self-test passes"
printf '%s\n' "$LOG" | grep -q '^vcvars64 ran INCLUDE=\[\] LIB=\[\]' \
    && ok "A the x86 INCLUDE/LIB were dropped before vcvars64.bat ran" \
    || bad "A vcvars64.bat inherited the x86 environment: $(printf '%s\n' "$LOG" | grep vcvars64)"

scenario B 'rem plain prompt' nopause
built_x64 "B plain prompt with Visual Studio installed: vcvars64.bat, builds"

scenario C 'set "PATH=C:\gfstub\x64;%PATH%"' nopause
built_x64 "C x64 Native Tools prompt: uses the cl on PATH"
printf '%s\n' "$LOG" | grep -q '^vcvars64 ran' && bad "C reloaded vcvars64.bat although an x64 cl was on PATH"

scenario D 'set "STUB_VSWHERE=preonly"' nopause
built_x64 "D Preview-only Visual Studio: found through -prerelease"

scenario E 'set "PATH=C:\gfstub\x86;%PATH%"
set "STUB_VSWHERE=none"' nopause
if [ "$EC" = "1" ] && printf '%s\n' "$OUT" | grep -q 'only a 32-bit (x86) cl.exe' && ! printf '%s\n' "$LOG" | grep -q '^x86 cl:'; then
    ok "E 32-bit prompt without a findable Visual Studio: exit 1 and the x64-prompt advice"
else bad "E expected exit 1 with the x64 advice (exit $EC)"; printf '%s\n' "$OUT" | tail -8; fi

scenario F 'set "STUB_VSWHERE=none"' nopause
if [ "$EC" = "1" ] && printf '%s\n' "$OUT" | grep -q 'no C++ compiler found'; then
    ok "F nothing installed: exit 1, 'no C++ compiler found'"
else bad "F expected exit 1 with 'no C++ compiler found' (exit $EC)"; printf '%s\n' "$OUT" | tail -8; fi

scenario G 'set "PATH=C:\gfstub\x86;%PATH%"' "tests nopause"
tline=$(printf '%s\n' "$LOG" | grep '^x64 cl:' | grep 'gridfall_tests.exe' | head -1)
if [ "$EC" = "0" ] && printf '%s\n' "$tline" | grep -q '/STACK:8388608' && printf '%s\n' "$tline" | grep -q '/MT'; then
    ok "G build.bat tests: the test binary links /MT with an 8 MB stack (its tests keep 1.5-3.3 MB locals)"
else bad "G build.bat tests: expected an x64 test link with /STACK:8388608 (exit $EC): ${tline:-no test link}"; fi

[ $FAIL -eq 0 ] && echo "PASS build.bat under Wine: 7 situations, x64 only, user32 + shell32 linked, no exceptions, 8 MB test stack"
exit $((FAIL > 0))
