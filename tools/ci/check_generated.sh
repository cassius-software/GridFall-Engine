#!/usr/bin/env bash
# CI gate: the checked-in generated component header must match the IDL.
set -uo pipefail
cd "$(dirname "$0")/../.." || exit 1
TMP=$(mktemp)
python3 tools/gridc/gridc.py codegen --schema content/schema/components.ecs --out "$TMP" >/dev/null || exit 1
if diff -q "$TMP" src/generated/components_generated.hpp >/dev/null; then
    echo "PASS generated components header is up to date"
    rm -f "$TMP"; exit 0
fi
echo "FAIL src/generated/components_generated.hpp is stale - run 'cmake --build build --target gridfall_content'"
diff "$TMP" src/generated/components_generated.hpp | head -20
rm -f "$TMP"; exit 1
