#!/usr/bin/env bash
# Gate: the routing fixture in content/golden/ must be exactly what the current
# router produces. If this fails the router changed behaviour - either that was
# intended (re-run with --update and bump the doc) or it was a regression.
set -uo pipefail
cd "$(dirname "$0")/../.."
RUNTIME=./build/cmake/gridfall_runtime
[ -x "$RUNTIME" ] || RUNTIME=./build/gridfall_runtime
GOLD=content/golden/input_routing.json
NOW=build/input_routing.now.json
mkdir -p build
"$RUNTIME" --inputtest --dump "$NOW" >/dev/null || { echo "input harness failed"; exit 1; }
if [ ! -f "$GOLD" ]; then echo "missing $GOLD - run --inputtest --dump $GOLD"; exit 1; fi
if cmp -s "$GOLD" "$NOW"; then
    echo "routing fixture matches the router ($(wc -c <"$GOLD") B)"
else
    echo "routing fixture is stale - regenerate with:"
    echo "  $RUNTIME --inputtest --dump $GOLD"
    diff <(tr ',' '\n' <"$GOLD") <(tr ',' '\n' <"$NOW") | head -12
    exit 1
fi
