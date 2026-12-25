#!/usr/bin/env bash
# Levels 3-6 (missions m2-m5: the alley, the warehouse, the crucible, the sanctum) -
# the generated campaign levels. The C++ side (bytecode, the scripted player clearing
# each mission) runs in gate 24 (check_campaign.sh, [campaign]); this gate checks
# that what it runs is current, and plays the same levels in the browser studio.
#   1. content/missions/mN_*.yaml is exactly what tools/levels/build_mN.py generates,
#      and the level lint is clean: studio + C++ reachability stage by stage,
#      standable spawns/patrols/intel, vehicles clear, and every C++ AI point on one
#      nav island before and after each breach (the C++ AI re-plans a failed path
#      every tick, so an island split is a frame-time bug, not just a stuck guard)
#   2. tests/mN_route.hpp (the C++ scripted player's route) is up to date
#   3. the studio bot's waypoints, regenerated from the same search
#   4. tools/ci/check_missions.js: the mission director in the packed studio (Node
#      vm) - briefing, every objective, traps, bosses, the Delta/Grid crossfire, the
#      complete card and level chaining, and a bot that plays each level through
set -uo pipefail
cd "$(dirname "$0")/../.." || exit 1
mkdir -p build
for n in 2 3 4 5; do
    python3 "tools/levels/build_m$n.py" --check -q || exit 1
    python3 "tools/levels/build_m$n.py" --cpp-route "tests/m${n}_route.hpp" --verify || exit 1
    python3 "tools/levels/build_m$n.py" --paths "build/m${n}_paths.json" || exit 1
done
node tools/ci/check_missions.js viewer/grided_studio.html --strict --paths-dir=build || exit 1
echo "PASS campaign levels: m2-m5 generated, lint clean, C++ routes current, studio playthroughs complete"
