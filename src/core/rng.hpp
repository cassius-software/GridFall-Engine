// ===========================================================================
//  core/rng.hpp - PCG32, one stream per system (dossier 7.5)
//
//  The generator is PCG32 (XSH-RR output, 64-bit LCG state) as published by
//  Melissa O'Neill (2014). Its seeding and output steps follow the reference
//  implementation pcg-c-basic (Copyright 2014 Melissa O'Neill, Apache License
//  2.0), restated here as a C++ struct; the licence text is
//  docs/licenses/pcg-c-basic-LICENSE.txt and the credit is in
//  docs/THIRD_PARTY.md. The stream derivation below is this project's own.
//
//  There is no global RNG. Every consumer derives its own stream from
//  (world_seed, system_id, tick) so a replay re-simulates identically and
//  cosmetic randomness can never perturb gameplay.
// ===========================================================================
#pragma once

#include <cstdint>
#include "hash.hpp"

namespace gridfall::core {

struct Pcg32 {
    uint64_t state = 0;
    uint64_t inc   = 1;

    void seed(uint64_t init_state, uint64_t init_stream) noexcept {
        state = 0;
        inc   = (init_stream << 1u) | 1u;
        next();
        state += init_state;
        next();
    }

    inline uint32_t next() noexcept {
        const uint64_t old = state;
        state = old * 6364136223846793005ull + inc;
        const uint32_t xorshifted = static_cast<uint32_t>(((old >> 18u) ^ old) >> 27u);
        const uint32_t rot        = static_cast<uint32_t>(old >> 59u);
        return (xorshifted >> rot) | (xorshifted << ((32u - rot) & 31u));
    }

    [[nodiscard]] inline float next_f01() noexcept { return static_cast<float>(next() >> 8) * (1.0f / 16777216.0f); }

    [[nodiscard]] inline float next_range(float lo, float hi) noexcept { return lo + (hi - lo) * next_f01(); }

    [[nodiscard]] inline uint32_t next_below(uint32_t n) noexcept { return n == 0 ? 0u : (next() % n); }
};

// System IDs reserve a stable namespace for each consumer.
enum class RngSystem : uint32_t {
    AiJitter     = 1,
    Ballistics   = 2,
    Destruction  = 3,
    Mission      = 4,
    Cosmetic     = 5,   // excluded from the determinism hash
};

[[nodiscard]] inline Pcg32 make_stream(uint64_t world_seed, RngSystem sys, uint64_t tick) noexcept {
    const uint64_t s = mix_u64(mix_u64(world_seed, static_cast<uint64_t>(sys)), tick);
    Pcg32 r;
    r.seed(s, static_cast<uint64_t>(sys) * 0x9E3779B97F4A7C15ull + 1u);
    return r;
}

} // namespace gridfall::core
