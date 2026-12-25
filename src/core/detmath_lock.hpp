// ===========================================================================
//  core/detmath_lock.hpp - the cross-platform hash lock for gridfall::detmath
//
//  Hashes the exact output bits of sin / cos / sincos / atan2 / wrap_pi over a
//  fixed input sweep. The value is pinned in content/golden/detmath.hash and in
//  kDetmathLockHash below; tests/test_core.cpp [detmath] and gate 20
//  (tools/ci/check_detmath.sh, which recompiles this sweep with every compiler
//  and optimisation level it can find) fail if any build computes a single
//  different bit. Recorded passes: GCC 13 and Clang 18 at -O0/-O2/-O3 with and
//  without -mavx2 -mfma, x86-64 glibc, x86-64 musl (static) and wasm32-wasi.
// ===========================================================================
#pragma once

#include <cstdint>

#include "detmath.hpp"
#include "hash.hpp"

namespace gridfall::detmath {

inline constexpr uint64_t kDetmathLockHash = 0x86b3b79785980c8dull;   // == content/golden/detmath.hash
inline constexpr uint32_t kDetmathLockSamples = 2417249u;

struct LockResult {
    uint64_t hash = 0;
    uint32_t samples = 0;
};

[[nodiscard]] inline LockResult lock_sweep() noexcept {
    core::Hasher h;
    uint32_t n = 0;
    auto put = [&](float v) { h.f32(v); ++n; };

    // 1. sin / cos / sincos on an even grid over the exact-reduction range
    constexpr int32_t kGrid = 1 << 18;
    for (int32_t i = -kGrid; i <= kGrid; ++i) {
        const float x = static_cast<float>(i) * (6434.0f / static_cast<float>(kGrid));
        float s, c;
        sincos(x, s, c);
        put(s);
        put(c);
        put(sin(x * 0.000244140625f));             // the reduced range, densely
    }
    // 2. every 4099th float bit pattern in [0, 8192): exercises the reduction
    //    at all exponents, including subnormals and both signs
    for (uint32_t u = 0; u < 0x46000000u; u += 4099u) {
        const float x = detail::from_bits(u);
        put(sin(x));
        put(cos(-x));
    }
    // 3. atan2 on a 512 x 512 grid over [-64, 64]^2, plus the special values
    for (int32_t iy = -256; iy <= 256; ++iy) {
        for (int32_t ix = -256; ix <= 256; ++ix) {
            const float y = static_cast<float>(iy) * 0.25f + 0.0078125f * static_cast<float>(ix & 7);
            const float x = static_cast<float>(ix) * 0.25f - 0.00390625f * static_cast<float>(iy & 3);
            put(atan2(y, x));
        }
    }
    const float inf = detail::from_bits(0x7F800000u);
    const float specials[] = {0.0f, -0.0f, 1.0f, -1.0f, inf, -inf, 1e-38f, -1e-38f, 3.0e38f, -3.0e38f,
                              2.0e38f, -2.0e38f, 3.4028235e38f};
    for (float y : specials)
        for (float x : specials) put(atan2(y, x));
    // non-finite and huge sin/cos/wrap_pi inputs: canonical NaN, bounded results
    const float nan = detail::from_bits(0x7FC00000u);
    const float edge[] = {inf, -inf, nan, 3.4028235e38f, -3.4028235e38f, 1.0e7f, -1.0e20f};
    for (float x : edge) {
        float s, c;
        sincos(x, s, c);
        put(s);
        put(c);
        put(wrap_pi(x));
    }
    // 4. wrap_pi over a long accumulator range (the vehicle rotor case)
    for (int32_t i = -4000; i <= 4000; ++i) put(wrap_pi(static_cast<float>(i) * 1.37f));
    return {h.value(), n};
}

} // namespace gridfall::detmath
