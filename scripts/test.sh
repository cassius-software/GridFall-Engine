#!/usr/bin/env bash
# Full verification gate. Every step must pass; this is what CI runs.
set -uo pipefail
cd "$(dirname "$0")/.."
RUNTIME=./build/cmake/gridfall_runtime
TESTS=./build/cmake/gridfall_tests
# CMake+Ninja when available, plain compiler otherwise - both land here.
if [ ! -x "$RUNTIME" ] && [ -x ./build/gridfall_runtime ]; then
    RUNTIME=./build/gridfall_runtime
    TESTS=./build/gridfall_tests
fi
export PATH="$(dirname "$RUNTIME"):$PATH"
PASS=0; FAIL=0; SKIP=0
run() {
    local name="$1"; shift
    printf '%-46s' "  $name"
    if "$@" >/tmp/gate.log 2>&1; then
        echo "PASS"; PASS=$((PASS+1))
    else
        echo "FAIL"; FAIL=$((FAIL+1)); sed 's/^/      /' /tmp/gate.log | tail -12
    fi
}
# Optional gate: exit code 2 means the tool is not installed here (for example a
# headless browser). It is reported as SKIP, never as PASS, so a green run cannot
# imply something was verified when it was not.
run_soft() {
    local name="$1"; shift
    printf '%-46s' "  $name"
    "$@" >/tmp/gate.log 2>&1
    local ec=$?
    if [ "$ec" -eq 0 ]; then
        echo "PASS"; PASS=$((PASS+1))
    elif [ "$ec" -eq 2 ]; then
        echo "SKIP (not installed)"; SKIP=$((SKIP+1))
    else
        echo "FAIL"; FAIL=$((FAIL+1)); sed 's/^/      /' /tmp/gate.log | tail -12
    fi
}
echo "== GRIDFALL verification =="
run "content lint (schema/mission/data)" bash tools/ci/check_content.sh
run "generated header up to date"       bash tools/ci/check_generated.sh
run "no wall-clock in simulation"       bash tools/ci/check_no_wallclock.sh
run "build"                             bash scripts/build.sh
[ -x "$RUNTIME" ] || { echo "build did not produce $RUNTIME"; exit 1; }
run "boot self-test"                    $RUNTIME --selftest
run "unit + integration suite"          $TESTS
run "scripted mission end-to-end"       bash -c "$RUNTIME --demo --trace build/trace_rainline.json --log build/demo.cmdlog | grep -q 'mission_completed=1'"
run "determinism replay 20/60/144 FPS"  $RUNTIME --replay build/demo.cmdlog
run "golden state hash"                 bash tools/ci/check_golden.sh
run "pack replay viewer"                python3 scripts/pack_viewer.py
run "viewer smoke test (headless)"      node tools/ci/check_viewer.js viewer/replay_rainline.html
run "pack GridEd Studio viewer"         python3 scripts/pack_viewer.py --template viewer/studio/index.html --brain content/data/ai_concepts.weights --out viewer/grided_studio.html
run "studio smoke test (headless GL)"   node tools/ci/check_studio.js viewer/grided_studio.html
run "render shapers: shader parse + stub frame"   node tools/ci/check_renderer_glsl.js
run_soft "real-browser render (pixels)"  bash tools/ci/check_render.sh viewer/grided_studio.html
run "cross-platform target matrix"      python3 tools/ci/check_targets.py
run "input routing fixture up to date"  bash tools/ci/check_input_golden.sh
run "pack Controls Lab"                 python3 scripts/pack_viewer.py --controls
run "Controls Lab smoke test (headless)" node tools/ci/check_controls.js viewer/controls_lab.html
run "launch contract (cwd/content/pause)" bash tools/ci/check_launch.sh
# ---- beta gates (WS-1 .. WS-7) -------------------------------------------
run "detmath cross-platform hash lock"     bash tools/ci/check_detmath.sh
run "input transport: evdev/hidraw/XInput/WebHID" bash tools/ci/check_transport.sh
run "heat escalation tiers 1-6 + custody"   $TESTS "[heat_escalation]"
run "CQC, trauma bitmask, recoil, ragdoll"   $TESTS "[cqc]"
run "Winters Files, bosses, Level 1 + campaign" bash tools/ci/check_campaign.sh
run_soft "acoustics + WebAudio DSP graph"     bash tools/ci/check_audio.sh viewer/grided_studio.html
run "Save/Load .gsav state-hash identity check" bash tools/ci/check_save.sh
# ---- post-beta -----------------------------------------------------------------
run "Bayesian log-odds evaluator (kernels, belief replay)" bash tools/ci/check_belief.sh
# ---- Level 1 "Recess Rush" (the tutorial) -----------------------------------
run "Level 1: generated, lint, browser bot" bash tools/ci/check_level1.sh
run_soft "Level 1 in a real browser (both renderers)" node tools/ci/check_tutorial.js viewer/grided_studio.html
# ---- campaign Levels 3-6 (missions m2-m5) ------------------------------------
run "Levels 3-6: generated, lint, browser bots" bash tools/ci/check_campaign_levels.sh
echo "== $PASS passed, $FAIL failed, $SKIP skipped =="
[ "$FAIL" -eq 0 ]
