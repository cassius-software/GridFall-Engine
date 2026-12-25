#!/usr/bin/env bash
# CI gate: schemas, Level 1 and all five missions (bytecode up to date) and gameplay data lint
# clean; WS-8: the placeholder art passes the licence / sha256 / integrity gate.
set -uo pipefail
cd "$(dirname "$0")/../.." || exit 1
python3 tools/gridc/gridc.py validate \
    --schema content/schema/components.ecs \
    --mission content/missions/m0_recess_rush.yaml \
    --mission content/missions/m1_rainline_infiltration.yaml \
    --mission content/missions/m2_alley_trap_phoenix.yaml \
    --mission content/missions/m3_derelict_warehouse.yaml \
    --mission content/missions/m4_industrial_crucible.yaml \
    --mission content/missions/m5_zero_hour_sanctum.yaml \
    --data content/data/gameplay.cfg || exit 1
python3 tools/ci/check_assets.py
