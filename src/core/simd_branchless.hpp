// ===========================================================================
//  GRIDFALL / Scorpion Venom Engine - core/simd_branchless.hpp
//  Branchless math kernel. Portable: uses SSE/AVX2 paths when available,
//  falls back to portable scalar code on other targets. No exceptions, no RTTI.
// ===========================================================================
#pragma once

#include <cstdint>
#include <cstring>
#include <cmath>
#include "detmath.hpp"

#if defined(__SSE__) || defined(_M_X64) || defined(__x86_64__)
#  define GRIDFALL_HAS_SSE 1
#  include <emmintrin.h>
#else
#  define GRIDFALL_HAS_SSE 0
#endif

#if defined(__AVX2__)
#  define GRIDFALL_HAS_AVX2 1
#  include <immintrin.h>
#else
#  define GRIDFALL_HAS_AVX2 0
#endif

namespace gridfall::math {

// ---------------------------------------------------------------------------
// 1. BITWISE BRANCHLESS PRIMITIVES  (zero branch mispredictions)
// ---------------------------------------------------------------------------

// Mask must be exactly 0xFFFFFFFF (select a) or 0x00000000 (select b).
[[nodiscard]] constexpr inline uint32_t branchless_select_u32(uint32_t mask, uint32_t a, uint32_t b) noexcept {
    return (a & mask) | (b & ~mask);
}

[[nodiscard]] inline float branchless_select_f32(uint32_t mask, float a, float b) noexcept {
    uint32_t ua, ub, ur;
    std::memcpy(&ua, &a, sizeof(float));
    std::memcpy(&ub, &b, sizeof(float));
    ur = branchless_select_u32(mask, ua, ub);
    float r;
    std::memcpy(&r, &ur, sizeof(float));
    return r;
}

// True -> 0xFFFFFFFF, false -> 0x00000000, without a branch.
[[nodiscard]] constexpr inline uint32_t mask_from_bool(bool b) noexcept {
    return static_cast<uint32_t>(-static_cast<int32_t>(b));
}

// Branchless clamp [lo, hi], with the MAXSS/MINSS selection rule on every
// target: m = v > lo ? v : lo, then m < hi ? m : hi. A NaN clamps to lo and
// -0 against a +0 bound gives +0.
//
// Written as plain comparisons, not _mm_max_ss/_mm_min_ss intrinsics: GCC
// constant-folds those intrinsics as an order-free max (so a compile-time NaN
// came out NaN and -0 stayed -0 under g++ -O2, but 0 and +0 under clang and at
// run time), while it folds these comparisons by their C meaning. GCC and
// Clang still compile this to exactly maxss + minss on x86 (vmaxss/vminss with
// AVX), and to fcmp/fcsel on ARM: no branch either way.
[[nodiscard]] inline float branchless_clamp(float v, float lo, float hi) noexcept {
    const float m = v > lo ? v : lo;
    return m < hi ? m : hi;
}

// Branchless Degrees-of-Success classifier (dossier 2.2 / 6.10):
//   0 = Crit Fail (< -10), 1 = Fail, 2 = Success, 3 = Crit Success (>= +10)
//
// NOTE: the version quoted in the source dossier returns at most 2 because its
// third term is masked out exactly when the roll succeeded; it was corrected
// here and pinned by tests/test_core.cpp.
[[nodiscard]] constexpr inline uint32_t classify_degree_of_success(int32_t roll_total, int32_t dc) noexcept {
    const int32_t  diff      = roll_total - dc;
    const uint32_t pass      = static_cast<uint32_t>(~(diff >> 31)) & 1u;        // diff >= 0
    const uint32_t crit_pass = static_cast<uint32_t>(~((diff - 10) >> 31)) & 1u; // diff >= 10
    const uint32_t not_cfail = static_cast<uint32_t>(~((diff + 9) >> 31)) & 1u;  // diff > -10
    const uint32_t fail      = 1u - pass;
    return pass * (2u + crit_pass) + fail * not_cfail;
}

// ---------------------------------------------------------------------------
// 2. SIMD-FRIENDLY VECTOR TYPES (16-byte aligned, w-padded)
// ---------------------------------------------------------------------------
struct alignas(16) Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f;

    [[nodiscard]] inline Vec3 operator+(const Vec3& o) const noexcept { return {x + o.x, y + o.y, z + o.z, 0.0f}; }
    [[nodiscard]] inline Vec3 operator-(const Vec3& o) const noexcept { return {x - o.x, y - o.y, z - o.z, 0.0f}; }
    [[nodiscard]] inline Vec3 operator*(float s) const noexcept        { return {x * s, y * s, z * s, 0.0f}; }
    [[nodiscard]] inline bool operator==(const Vec3& o) const noexcept {
        return x == o.x && y == o.y && z == o.z;
    }
};

[[nodiscard]] inline float dot(const Vec3& a, const Vec3& b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }

[[nodiscard]] inline float length_xz(const Vec3& v) noexcept { return std::sqrt(v.x * v.x + v.z * v.z); }

[[nodiscard]] inline Vec3 normalize_xz(const Vec3& v) noexcept {
    const float l = length_xz(v);
    if (l < 1e-6f) return {0.0f, 0.0f, 0.0f, 0.0f};
    const float inv = 1.0f / l;
    return {v.x * inv, 0.0f, v.z * inv, 0.0f};
}

[[nodiscard]] inline float distance_xz(const Vec3& a, const Vec3& b) noexcept {
    const float dx = a.x - b.x, dz = a.z - b.z;
    return std::sqrt(dx * dx + dz * dz);
}

[[nodiscard]] inline float length(const Vec3& v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
[[nodiscard]] inline float distance(const Vec3& a, const Vec3& b) noexcept { return length(a - b); }
[[nodiscard]] inline Vec3 normalize(const Vec3& v) noexcept {
    const float l = length(v);
    if (l < 1e-6f) return {0.0f, 0.0f, 0.0f, 0.0f};
    const float inv = 1.0f / l;
    return {v.x * inv, v.y * inv, v.z * inv, 0.0f};
}

struct alignas(16) Quat {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
};

// Yaw-only rotation (radians, +Y up, right-handed): used for sprint/patrol facing
// in M1 and by the render instance payload. Full 3-axis authoring conversion is
// the ship path (dossier Appendix B.1 change #1) and is not claimed here.
[[nodiscard]] inline Quat quat_from_yaw(float yaw) noexcept {
    float s, c;
    detmath::sincos(yaw * 0.5f, s, c);
    return {0.0f, s, 0.0f, c};
}

} // namespace gridfall::math
