#!/usr/bin/env bash
# Level 1 "Recess Rush" (the tutorial) - the browser side; the C++ side runs in
# gate 24 (check_campaign.sh: bytecode + the scripted player, [campaign][tutorial]).
#   1. content/missions/m0_recess_rush.yaml is exactly what tools/levels/build_m0.py
#      generates, and the level lint is clean: studio + C++ reachability stage by
#      stage, every lesson un-cheatable, spawns standable, vehicles clear
#   2. tests/m0_route.hpp (the C++ scripted player's route) is up to date
#   3. the studio bot's waypoints, regenerated from the same search
#   4. tools/ci/check_levels.js: Level 1 in the packed studio (Node vm) - loader,
#      grid parity against brute force, every mechanic, the recess director, and
#      a bot that plays the whole level and gets its report card
set -uo pipefail
cd "$(dirname "$0")/../.." || exit 1
python3 tools/levels/build_m0.py --check -q || exit 1
python3 tools/levels/build_m0.py --cpp-route tests/m0_route.hpp --verify || exit 1
python3 tools/levels/build_m0.py --paths build/m0_paths.json || exit 1
node tools/ci/check_levels.js viewer/grided_studio.html build/m0_paths.json || exit 1
echo "PASS level1: generated, lint clean, C++ route current, studio playthrough complete"
