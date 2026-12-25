// ===========================================================================
//  tests/tutorial_m0.hpp - Level 1 "Recess Rush" (the tutorial) in the C++
//  simulation, played end to end by the scripted player. Included by
//  tests/test_m2.cpp next to the m2-m5 campaign runs ([campaign] suite).
//
//  The browser studio teaches with chalk, a recess clock and a pop quiz
//  (viewer/shared/gridfall_tutorial.js, tools/ci/check_levels.js); this is
//  the same mission sheet as the C++ simulation runs it: out of detention, up
//  the stairs, the blade from behind, the radio operator, Winters File 02 and
//  the 12 ga it unlocks, a wall, the mezzanine's posts, the yard, the armoured
//  hall monitor, the exit gate, dismissal. The route (tests/m0_route.hpp) is
//  generated from the level's own C++ reachability search.
// ===========================================================================
#pragma once

#include "m0_route.hpp"

namespace {

constexpr const char* kM0 = "content/missions/bin/m0_recess_rush.gmb";
constexpr int kM0Ticks = 9000;

struct M0Run {
    bool     complete = false;
    uint64_t ticks = 0;
    float    hp = 0.0f;
    uint64_t hash = 0;
    uint32_t done = 0;
    uint32_t intel = 0;
};

M0Run play_m0() {
    core::Config cfg;
    REQUIRE(cfg.load("content/data/gameplay.cfg"));
    sim::Simulation s;
    s.set_winters_files(0);
    REQUIRE(s.init(cfg, kM0));
    s.set_trace_enabled(false);
    campaign::Bot bot = campaign::m0_bot();
    for (int t = 0; t < kM0Ticks && !s.mission().completed() && s.player_health() > 0.0f; ++t) s.tick(bot.frame(s));
    M0Run r{};
    r.complete = s.mission().completed();
    r.ticks = s.tick_count();
    r.hp = s.player_health();
    r.hash = s.state_hash();
    r.done = s.mission().done_count();
    r.intel = s.mission_intel();
    return r;
}

} // namespace

TEST_CASE("Level 1 tutorial: the scripted player clears Recess Rush, every objective in order", "[campaign][tutorial]") {
    const M0Run a = play_m0();
    INFO("ticks " << a.ticks << " hp " << a.hp << " objectives " << a.done << "/11");
    REQUIRE(a.done == 11u);
    REQUIRE(a.complete);
    REQUIRE(a.hp > 0.0f);
    REQUIRE(a.intel >= 1u);                    // Winters File 02: the 12 ga came from the floor, not the kit
    const M0Run b = play_m0();                 // same build, same frames: same world
    REQUIRE(b.hash == a.hash);
    REQUIRE(b.ticks == a.ticks);
}
