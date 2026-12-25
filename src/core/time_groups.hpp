// ===========================================================================
//  core/time_groups.hpp - fixed 60 Hz deterministic clock + integer-rational
//  time groups (dossier 7.5, the fix for old-demo bug B5)
//
//  1 subtick = 1/60,000 s.  1 tick = 1,000 subticks = 1/60 s.
//
//  Ratios are exact rationals, stored as an integer numerator accumulator with
//  its own remainder so there is NO floating-point drift and NO per-call
//  truncation error:
//      TG_WORLD  = 1/5   (0.20x while Scorpion Venom is active, else 1/1)
//      TG_PLAYER = 13/20 (0.65x while Scorpion Venom is active, else 1/1)
//
//  presentation wall-clock time NEVER enters this file. Wall time is converted
//  to a whole number of ticks by Ticker, which is the only bridge between the
//  variable-rate presentation loop and the fixed-rate simulation.
// ===========================================================================
#pragma once

#include <cstdint>
#include "simd_branchless.hpp"

namespace gridfall::time {

inline constexpr uint32_t kDefaultHz              = 60;
inline constexpr uint32_t kDefaultSubticksPerTick = 1000;

struct TimeGroupConfig {
    uint32_t world_num  = 1;
    uint32_t world_den  = 5;
    uint32_t player_num = 13;
    uint32_t player_den = 20;
};

// Venom ratios, kept as exact integers. Unit-tested in tests/test_time_groups.cpp.
inline constexpr TimeGroupConfig kVenomRatios{};   // 1/5, 13/20

struct TimeGroups {
    // --- configuration ---
    uint32_t subticks_per_tick = kDefaultSubticksPerTick;
    uint32_t world_num  = kVenomRatios.world_num;
    uint32_t world_den  = kVenomRatios.world_den;
    uint32_t player_num = kVenomRatios.player_num;
    uint32_t player_den = kVenomRatios.player_den;

    // --- state (all integer; this is what the state hash covers) ---
    uint64_t tick                = 0;   // TG_SIM ticks since boot
    uint64_t sim_subticks        = 0;   // TG_SIM accumulator
    uint64_t world_sub_num       = 0;   // TG_WORLD numerator remainder
    uint64_t world_subticks      = 0;   // TG_WORLD whole subticks elapsed
    uint64_t player_sub_num      = 0;   // TG_PLAYER numerator remainder
    uint64_t player_subticks     = 0;   // TG_PLAYER whole subticks elapsed
    uint32_t venom_active_mask   = 0;   // 0xFFFFFFFF while SVO is active
    // dev console `timescale`: when override_den != 0 the world runs at
    // override_num / override_den whatever Venom is doing (player unchanged)
    uint32_t override_num        = 0;
    uint32_t override_den        = 0;

    // Advance by `raw_subticks` of simulation time (always 1000 for one tick).
    // Returns the number of whole TG_SIM ticks that elapsed.
    inline uint64_t advance(uint64_t raw_subticks) noexcept {
        sim_subticks += raw_subticks;

        const uint32_t vnum = math::branchless_select_u32(venom_active_mask, world_num, 1u);
        const uint32_t vden = math::branchless_select_u32(venom_active_mask, world_den, 1u);
        const uint32_t wnum = override_den ? override_num : vnum;
        const uint32_t wden = override_den ? override_den : vden;
        const uint32_t pnum = math::branchless_select_u32(venom_active_mask, player_num, 1u);
        const uint32_t pden = math::branchless_select_u32(venom_active_mask, player_den, 1u);

        world_sub_num  += raw_subticks * static_cast<uint64_t>(wnum);
        world_subticks += world_sub_num / wden;
        world_sub_num  %= wden;

        player_sub_num  += raw_subticks * static_cast<uint64_t>(pnum);
        player_subticks += player_sub_num / pden;
        player_sub_num  %= pden;

        const uint64_t elapsed = sim_subticks / subticks_per_tick;
        tick += elapsed;
        sim_subticks -= elapsed * subticks_per_tick;
        return elapsed;
    }

    [[nodiscard]] inline float world_scale() const noexcept {
        if (override_den) return static_cast<float>(override_num) / static_cast<float>(override_den);
        return venom_active_mask ? (static_cast<float>(world_num) / static_cast<float>(world_den)) : 1.0f;
    }
    [[nodiscard]] inline float player_scale() const noexcept {
        return venom_active_mask ? (static_cast<float>(player_num) / static_cast<float>(player_den)) : 1.0f;
    }
    [[nodiscard]] inline uint32_t subticks_to_ticks(uint64_t subticks) const noexcept {
        return static_cast<uint32_t>(subticks / subticks_per_tick);
    }
};

// ---------------------------------------------------------------------------
//  Ticker - the ONLY place wall-clock time may be read.
//
//  The presentation loop hands us real elapsed seconds; we convert them into a
//  whole number of simulation ticks to run this frame. Simulation code never
//  sees a float dt, so a 20 FPS and a 144 FPS machine produce identical results
//  from the same command log (dossier 8.5).
// ---------------------------------------------------------------------------
struct Ticker {
    uint64_t subticks_per_second = 60000;   // hz * subticks_per_tick
    uint64_t subticks_per_tick   = 1000;
    uint64_t accumulator         = 0;       // subticks pending
    uint32_t max_ticks_per_frame = 8;       // spiral-of-death guard

    void set_hz(uint32_t hz, uint32_t subticks_per_tick_in) noexcept {
        subticks_per_tick   = subticks_per_tick_in;
        subticks_per_second = static_cast<uint64_t>(hz) * subticks_per_tick_in;
    }

    // Returns how many fixed ticks to simulate for this frame.
    inline uint32_t ticks_for_frame(double real_seconds) noexcept {
        if (real_seconds <= 0.0) return 0;
        const auto add = static_cast<uint64_t>(real_seconds * static_cast<double>(subticks_per_second) + 0.5);
        accumulator += add;
        uint64_t n = accumulator / subticks_per_tick;
        accumulator -= n * subticks_per_tick;
        if (n > max_ticks_per_frame) {
            // Drop the backlog rather than spiral. Determinism is preserved
            // because the simulation only ever advances in whole ticks.
            n = max_ticks_per_frame;
            accumulator = 0;
        }
        return static_cast<uint32_t>(n);
    }

    [[nodiscard]] inline float alpha() const noexcept {
        return static_cast<float>(accumulator) / static_cast<float>(subticks_per_tick);
    }
};

} // namespace gridfall::time
