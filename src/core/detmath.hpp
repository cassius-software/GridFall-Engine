// ===========================================================================
//  core/detmath.hpp - gridfall::detmath, bit-identical trigonometry
//
//  Why this exists (docs/PORTABILITY.md §4.1): std::sin / std::cos /
//  std::atan2 are NOT required to be correctly rounded, and glibc, MSVC UCRT,
//  Apple libm, musl and wasi-libc all disagree in the last ulp for some inputs
//  (glibc even picks a different code path at run time when the CPU has FMA).
//  One ulp in an AI facing angle is enough to fork the whole simulation, so the
//  replay hash used to be pinned per toolchain. Every trigonometric call on a
//  simulation path now goes through this file instead.
//
//  The contract that makes the result identical on every platform:
//    * only IEEE-754 binary32 +, -, *, / (correctly rounded everywhere, round to
//      nearest even), integer ops and float<->int conversions;
//    * a fixed evaluation order, no fused multiply-add (the build pins
//      -ffp-contract=off / MSVC /fp:strict, which forbids contraction), no
//      fast-math reassociation, no x87 excess precision (SSE2 / NEON / wasm);
//    * no data-dependent branches: quadrant, sign and special-case handling is
//      done with integer masks, so there is also nothing for an optimiser to
//      speculate differently.
//
//  Accuracy (measured by tests/test_core.cpp [detmath] against a float64
//  reference; the kernel numbers come from tools/detmath/fit_minimax.py):
//    sin/cos   0.78 ulp on the reduced range [-pi/4, pi/4],
//              2.5 ulp for |x| <= 6434 (4-part Cody-Waite reduction exact there),
//              beyond that the result stays in [-1, 1] but carries no accuracy
//              (angles on simulation paths are wrapped with wrap_pi first),
//              the canonical quiet NaN 0x7FC00000 for +-inf / NaN
//    atan2     2.12 ulp, exact IEEE sign / signed-zero / axis / inf conventions
//
//  Clean-room: the coefficients are produced by our own weighted Remez exchange
//  (tools/detmath/fit_minimax.py) and checked against this header by
//  `fit_minimax.py --check`. The argument reduction is the published
//  Cody-Waite method with this project's own split constants.
//  No libm source was copied. The cos kernel's compensated 1 - z/2 is the
//  published two-sum technique (Dekker 1971) that fdlibm's cos kernel also
//  uses; it is credited in docs/THIRD_PARTY.md.
// ===========================================================================
#pragma once

#include <cfloat>
#include <cstdint>
#include <cstring>

// The bit-identity contract needs binary32 evaluation with no x87 excess
// precision. 32-bit x86 compilers default to the x87 stack (FLT_EVAL_METHOD 2)
// and would silently compute different bits, so refuse to build instead.
#if (defined(__i386__) && !defined(__SSE_MATH__)) || \
    (defined(_M_IX86) && (!defined(_M_IX86_FP) || _M_IX86_FP < 2)) || \
    (defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD > 0)
#error "gridfall::detmath needs SSE scalar float maths (no x87 excess precision): build 32-bit x86 with -msse2 -mfpmath=sse (GCC/Clang) or /arch:SSE2 (MSVC)"
#endif
// Contraction into FMA would also change bits; the build passes
// -ffp-contract=off, and this keeps clang honest for consumers that forget it.
#if defined(__clang__)
#pragma clang fp contract(off)
#endif

namespace gridfall::detmath {

// --- polynomial kernels (generated: python3 tools/detmath/fit_minimax.py) ----
inline constexpr float kSin[3] = {-1.6666655e-01f, 8.332163e-03f, -1.9515282e-04f};  // remez rel.err 3.79e-09, float32 kernel max 0.78 ulp
inline constexpr float kCos[3] = {4.1666646e-02f, -1.3887316e-03f, 2.4433157e-05f};  // remez rel.err 1.16e-10, float32 kernel max 0.73 ulp
inline constexpr float kAtan[5] = {-3.3333316e-01f, 1.9998476e-01f, -1.4243533e-01f, 1.0593814e-01f, -6.0782216e-02f};  // remez rel.err 6.73e-10, float32 kernel max 0.61 ulp

// --- constants, as exact hexadecimal binary32 values -------------------------
inline constexpr float kTwoOverPi = 0x1.45f306p-1f;     // 2/pi
// pi/2 split in four for Cody-Waite reduction. P1..P3 carry 12 significant
// bits each, so k*P1, k*P2 and k*P3 are exact for |k| < 4096 (|x| <= ~6434),
// and P1+P2+P3+P4 matches pi/2 to ~2e-21: the reduced argument is accurate even
// next to a zero of sin/cos, where a 3-part split loses tens of ulps.
inline constexpr float kP1 = 0x1.922p+0f;               //  1.57080078125
inline constexpr float kP2 = -0x1.2aep-18f;             // -4.4535845518e-06
inline constexpr float kP3 = -0x1.deap-31f;             // -8.7061380327e-10
inline constexpr float kP4 = 0x1.184698p-44f;           //  6.2233719697e-14
inline constexpr float kPiO2Hi = 0x1.921fb6p+0f;        // pi/2 = Hi + Lo
inline constexpr float kPiO2Lo = -0x1.777a5cp-25f;
inline constexpr float kPiHi = 0x1.921fb6p+1f;          // pi   = Hi + Lo
inline constexpr float kPiLo = -0x1.777a5cp-24f;
inline constexpr float kPiO4Hi = 0x1.921fb6p-1f;        // pi/4 = Hi + Lo
inline constexpr float kPiO4Lo = -0x1.777a5cp-26f;
inline constexpr float kTanPiO8 = 0x1.a8279ap-2f;       // tan(pi/8)
inline constexpr float kPi = kPiHi;
inline constexpr float kTwoPi = 0x1.921fb6p+2f;

namespace detail {

[[nodiscard]] inline uint32_t bits(float f) noexcept {
    uint32_t u;
    std::memcpy(&u, &f, sizeof u);
    return u;
}
[[nodiscard]] inline float from_bits(uint32_t u) noexcept {
    float f;
    std::memcpy(&f, &u, sizeof f);
    return f;
}
// all-ones when `c` is true, zero otherwise
[[nodiscard]] constexpr uint32_t mask(bool c) noexcept { return 0u - static_cast<uint32_t>(c); }
[[nodiscard]] inline float select(uint32_t m, float a, float b) noexcept {
    return from_bits((bits(a) & m) | (bits(b) & ~m));
}
[[nodiscard]] inline float fabs(float x) noexcept { return from_bits(bits(x) & 0x7FFFFFFFu); }

// Horner, highest order first; the exact order the fitter emulates.
template <int N>
[[nodiscard]] inline float horner(const float (&c)[N], float z) noexcept {
    float acc = c[N - 1];
    for (int i = N - 2; i >= 0; --i) acc = acc * z + c[i];
    return acc;
}

// r in [-pi/4, pi/4]
[[nodiscard]] inline float k_sin(float r) noexcept {
    const float z = r * r;
    return r + (r * z) * horner(kSin, z);
}
// cos(r) = 1 - z/2 + z^2 C(z). The leading 1 - z/2 is rounded once, and its
// rounding error is recovered exactly (Dekker's 1971 two-sum, the same
// compensation fdlibm's cos kernel uses) and added back with the polynomial.
[[nodiscard]] inline float k_cos(float r) noexcept {
    const float z = r * r;
    const float half_z = 0.5f * z;
    const float lead = 1.0f - half_z;
    const float lost = (1.0f - lead) - half_z;   // what rounding lead dropped
    return lead + ((z * z) * horner(kCos, z) + lost);
}

// Splits x into k*(pi/2) + r with r in ~[-pi/4, pi/4]. Returns r, writes k.
[[nodiscard]] inline float reduce(float x, int32_t& k_out) noexcept {
    float fk = x * kTwoOverPi;
    // NaN -> 0 and clamp to +-2^30 so the float->int conversion is never UB;
    // NaN/inf still propagate through r below.
    fk = select(mask(fk == fk), fk, 0.0f);
    fk = select(mask(fk > 1073741824.0f), 1073741824.0f, fk);
    fk = select(mask(fk < -1073741824.0f), -1073741824.0f, fk);
    // round half away from zero: add +-0.5 (sign copied by bits), then truncate
    const float half = from_bits(0x3F000000u | (bits(fk) & 0x80000000u));
    const int32_t k = static_cast<int32_t>(fk + half);
    const float kf = static_cast<float>(k);
    k_out = k;
    float r = (((x - kf * kP1) - kf * kP2) - kf * kP3) - kf * kP4;
    // Past |x| ~ 6434 the split is no longer exact and r can drift outside
    // [-pi/4, pi/4]; clamp so sin/cos stay bounded (|r| <= 0.7854 inside the
    // exact range, so this never changes a bit there).
    r = select(mask(r > 0.79f), 0.79f, r);
    r = select(mask(r < -0.79f), -0.79f, r);
    return r;
}

// x minus qf quarter turns, with the same exact 4-part split as reduce().
[[nodiscard]] inline float sub_quarters(float x, float qf) noexcept {
    return (((x - qf * kP1) - qf * kP2) - qf * kP3) - qf * kP4;
}

} // namespace detail

// --- public API ---------------------------------------------------------------

// Writes sin(x) and cos(x). Bit-identical to calling sin() and cos() separately.
inline void sincos(float x, float& s_out, float& c_out) noexcept {
    int32_t k = 0;
    const float r = detail::reduce(x, k);
    const float s = detail::k_sin(r);
    const float c = detail::k_cos(r);
    const uint32_t q = static_cast<uint32_t>(k) & 3u;
    const uint32_t swap = detail::mask((q & 1u) != 0u);
    const uint32_t sb = detail::bits(detail::select(swap, c, s)) ^ ((q & 2u) << 30);
    const uint32_t cb = detail::bits(detail::select(swap, s, c)) ^ (((q + 1u) & 2u) << 30);
    // |x| < 2^-12: sin(x) rounds to x exactly (x^3/6 is under 1/12 ulp), which
    // also keeps the sign of -0 and subnormals that the reduction would lose.
    const uint32_t tiny = detail::mask(detail::fabs(x) < 0x1p-12f);
    // +-inf / NaN: the canonical quiet NaN, same bits on every architecture
    // (hardware NaN payloads differ between x86, ARM and wasm).
    const uint32_t bad = detail::mask((detail::bits(x) & 0x7F800000u) == 0x7F800000u);
    const float qnan = detail::from_bits(0x7FC00000u);
    s_out = detail::select(bad, qnan, detail::select(tiny, x, detail::from_bits(sb)));
    c_out = detail::select(bad, qnan, detail::from_bits(cb));
}

[[nodiscard]] inline float sin(float x) noexcept {
    float s, c;
    sincos(x, s, c);
    return s;
}

[[nodiscard]] inline float cos(float x) noexcept {
    float s, c;
    sincos(x, s, c);
    return c;
}

// Four-quadrant arctangent with the IEEE conventions for signed zeros and the
// axes: atan2(+-0, +x) = +-0, atan2(+-0, -x) = +-pi, atan2(+-y, 0) = +-pi/2,
// atan2(+-inf, +-inf) = +-pi/4 / +-3pi/4, NaN in -> NaN out.
[[nodiscard]] inline float atan2(float y, float x) noexcept {
    using namespace detail;
    const float ax = fabs(x), ay = fabs(y);
    const uint32_t swap = mask(ay > ax);
    float mn = select(swap, ax, ay);
    float mx = select(swap, ay, ax);
    const uint32_t both_inf = mask(bits(mn) == 0x7F800000u);
    mn = select(both_inf, 1.0f, mn);                     // atan2(inf, inf) = pi/4 octant
    mx = select(both_inf, 1.0f, mx);
    const float den = select(mask(mx > 0.0f), mx, 1.0f); // 0/0 is never formed
    const float a = mn / den;
    // Octant split at tan(pi/8). Above it, atan(a) = pi/4 + atan((mn-mx)/(mn+mx));
    // the quotient is formed from mn/mx directly so it is rounded once, not twice.
    const uint32_t big = mask(a > kTanPiO8);
    // mn + mx overflows once mx nears FLT_MAX; scale both by an exact power of
    // two (on the big path mn > 0.41 * mx, so mn * 0.25 stays normal and exact).
    // Below 2^125 the scale is 1 and no bit changes.
    const float sc = select(mask(mx > 0x1p+125f), 0x1p-2f, 1.0f);
    const float t = select(big, mn * sc - mx * sc, mn) / select(big, mn * sc + mx * sc, den);
    const float z = t * t;
    const float at = t + (t * z) * horner(kAtan, z);
    // One selection from the unswapped octant value r0, so the x < 0 swap case
    // is pi/2 + r0 (exact pi/2 on the axis) rather than pi - (pi/2 - r0).
    const float r0 = select(big, kPiO4Hi + (at + kPiO4Lo), at);
    const uint32_t neg = mask((bits(x) & 0x80000000u) != 0u);
    float r = select(swap,
                     select(neg, kPiO2Hi + (r0 + kPiO2Lo), (kPiO2Hi - r0) + kPiO2Lo),
                     select(neg, (kPiHi - r0) + kPiLo, r0));
    r = from_bits(bits(r) | (bits(y) & 0x80000000u));
    const uint32_t nan = mask(x != x || y != y);
    return select(nan, from_bits(0x7FC00000u), r);
}

// Maps an angle into [-pi, pi). Whole turns are removed with the same exact
// Cody-Waite split (never with a single rounded 2*pi), so accumulators (rotor
// phase, yaw) stay where sin/cos are sub-ulp accurate, and an angle that is
// already in range comes back with exactly the same bits.
[[nodiscard]] inline float wrap_pi(float x) noexcept {
    int32_t k = 0;
    // reduce() works in quarter turns; whole turns = round-half-away(k / 4)
    (void)detail::reduce(x, k);
    const int32_t sign = (k >> 31) | 1;                  // -1 or +1, no branch
    const int32_t turns = sign * ((sign * k + 2) / 4);
    const float qf = static_cast<float>(turns * 4);      // quarter turns, exact
    const float r0 = detail::sub_quarters(x, qf);
    // at the seam, step one more whole turn (still an exact multiple of 4)
    const float adj = detail::select(detail::mask(r0 >= kPiHi), 4.0f,
                      detail::select(detail::mask(r0 < -kPiHi), -4.0f, 0.0f));
    float r = detail::sub_quarters(x, qf + adj);
    r = detail::select(detail::mask(x >= -kPiHi && x < kPiHi), x, r);   // identity in range
    // far outside the exact range: keep the documented [-pi, pi) bound
    r = detail::select(detail::mask(r >= kPiHi), -kPiHi, r);
    r = detail::select(detail::mask(r < -kPiHi), -kPiHi, r);
    const uint32_t bad = detail::mask((detail::bits(x) & 0x7F800000u) == 0x7F800000u);
    return detail::select(bad, detail::from_bits(0x7FC00000u), r);   // +-inf / NaN
}

} // namespace gridfall::detmath
