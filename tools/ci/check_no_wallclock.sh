#!/usr/bin/env bash
# CI gate: simulation code must never read a wall clock (dossier 7.5 / 8.5).
# Wall-clock access is permitted ONLY in src/main.cpp and src/platform/native_main.cpp (presentation pacing).
set -uo pipefail
cd "$(dirname "$0")/../.." || exit 1
PATTERN='std::chrono|std::clock|CLOCKS_PER_SEC|gettimeofday|time\(NULL\)|SDL_GetTicks|clock_gettime'
FAIL=0
while IFS= read -r f; do
    case "$f" in
        src/main.cpp|src/platform/native_main.cpp) continue ;;   # presentation-only zone
    esac
    if grep -nE "$PATTERN" "$f" >/dev/null 2>&1; then
        echo "FAIL $f: wall-clock access in simulation code:"
        grep -nE "$PATTERN" "$f" | sed 's/^/    /'
        FAIL=1
    fi
done < <(find src -name '*.hpp' -o -name '*.cpp' -o -name '*.comp' | sort)
if [ "$FAIL" -eq 0 ]; then
    echo "PASS no wall-clock access in simulation code"
fi
exit "$FAIL"
