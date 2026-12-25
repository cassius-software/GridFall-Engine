#!/usr/bin/env bash
# ===========================================================================
#  tools/ci/check_transport.sh - gate 21: input transport (WS-2)
#
#  1. C++ decoders, loopback round trip and the Linux evdev/hidraw backends
#     driven through real fds: gridfall_tests "[transport],[hid]".
#  2. content/golden/hid_reports.json is exactly what the driver emits now
#     (`gridfall_runtime --hidtest --dump`), so the JS parity below is checked
#     against the current engine, not a stale copy.
#  3. The Windows backend (WM_INPUT + dynamic XInput + HID WriteFile) compiles
#     warning-free for x86_64-windows when a cross compiler is available
#     (GRIDFALL_ZIG=/path/to/zig or x86_64-w64-mingw32-g++). With zig, the
#     object's Win32 imports are also audited against what cl.exe links
#     (tools/ci/check_win_imports.py): MinGW links user32 and shell32 by
#     default and MSVC does not, so a clean cross-link alone proves nothing.
#  4. tools/ci/check_transport.js: WebHID bytes == C++ bytes, router + touch
#     parity, and the packed studio driven in Chromium (gamepad, touch, WebHID).
# ===========================================================================
set -uo pipefail
cd "$(dirname "$0")/../.." || exit 1
FAIL=0
ok()  { printf '  ok   %s\n' "$1"; }
bad() { printf '  FAIL %s\n' "$1"; FAIL=$((FAIL+1)); }
TESTS=build/cmake/gridfall_tests;   [ -x "$TESTS" ] || TESTS=build/gridfall_tests
RUNTIME=build/cmake/gridfall_runtime; [ -x "$RUNTIME" ] || RUNTIME=build/gridfall_runtime
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT

# ---- 1 ----
if out=$("$TESTS" "[transport],[hid]" 2>&1); then ok "C++ transport + HID: $(echo "$out" | tail -1)"
else bad "C++ transport tests"; echo "$out" | tail -20; fi

# ---- 2 ----
if "$RUNTIME" --hidtest --dump "$TMP/hid.json" >/dev/null 2>&1 && cmp -s "$TMP/hid.json" content/golden/hid_reports.json; then
    ok "hid_reports.json matches the driver ($(wc -c < content/golden/hid_reports.json) B)"
else
    bad "content/golden/hid_reports.json is stale - regenerate: $RUNTIME --hidtest --dump content/golden/hid_reports.json"
fi

# ---- 3 ----
XCXX=""
if [ -n "${GRIDFALL_ZIG:-}" ] && [ -x "${GRIDFALL_ZIG}" ]; then XCXX="$GRIDFALL_ZIG c++ -target x86_64-windows-gnu"
elif command -v x86_64-w64-mingw32-g++ >/dev/null 2>&1; then XCXX="x86_64-w64-mingw32-g++"; fi
if [ -n "$XCXX" ]; then
    # shellcheck disable=SC2086
    if $XCXX -std=c++20 -fno-exceptions -fno-rtti -ffp-contract=off -fno-fast-math -Wall -Wextra -Werror -O1 -I src \
         -c src/main.cpp -o "$TMP/main.obj" 2>"$TMP/x.log" && $XCXX "$TMP/main.obj" -o "$TMP/gridfall.exe" 2>>"$TMP/x.log"; then
        ok "Windows runtime incl. WM_INPUT/XInput/HID transport cross-compiles with -Werror"
        if [ -n "${GRIDFALL_ZIG:-}" ]; then
            # zig knows where its lib/ is (beside the binary, Homebrew's Cellar, /usr/lib/zig ...).
            ZLIB=$("$GRIDFALL_ZIG" env 2>/dev/null | sed -n 's/.*lib_dir"\{0,1\}[ =:]*"\([^"]*\)".*/\1/p' | head -1)
            MINGW_DEFS="$ZLIB/libc/mingw"
            if [ -d "$MINGW_DEFS/lib-common" ]; then
                if out=$(python3 tools/ci/check_win_imports.py "$TMP/main.obj" "$MINGW_DEFS" 2>&1); then ok "${out#ok   }"
                else bad "MSVC link line"; echo "$out"; fi
            else
                bad "MSVC import audit: no mingw-w64 .def files at '$MINGW_DEFS' (from '$GRIDFALL_ZIG env')"
            fi
        else
            ok "MSVC import audit needs zig's mingw-w64 .def files (set GRIDFALL_ZIG): not re-checked here"
        fi
    else bad "Windows cross-compile: $(head -5 "$TMP/x.log")"; fi
else
    ok "no Windows cross compiler on this host (set GRIDFALL_ZIG): Win32 transport compile not re-checked here"
fi

# ---- 4 ----
if out=$(node tools/ci/check_transport.js viewer/grided_studio.html 2>&1); then ok "$(echo "$out" | tail -1)"
else bad "browser transport"; echo "$out" | grep -v '^  ok' | tail -20; fi

[ $FAIL -eq 0 ] && echo "PASS transport: native decoders + loopback + Linux fds, HID golden, web gamepad/touch/WebHID parity"
exit $((FAIL > 0))
