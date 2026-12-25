// ===========================================================================
//  tests/test_core.cpp - math, time groups, ECS, RNG, config, PVS culling
// ===========================================================================
#include <catch_amalgamated.hpp>

#include "core/simd_branchless.hpp"
#include "core/time_groups.hpp"
#include "core/ecs.hpp"
#include "core/rng.hpp"
#include "core/config.hpp"
#include "render/pvs_cull.hpp"
#include "core/detmath.hpp"
#include "core/detmath_lock.hpp"
#include "core/file_io.hpp"
#include "mission/mission_runtime.hpp"
#include "sim/vehicles.hpp"
#include "world/geometry_world.hpp"

#include <cmath>
#include <limits>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace gridfall;

TEST_CASE("branchless primitives", "[core][math]") {
    using math::branchless_select_u32;
    using math::branchless_select_f32;
    using math::branchless_clamp;
    using math::mask_from_bool;
    using math::classify_degree_of_success;

    REQUIRE(branchless_select_u32(0xFFFFFFFFu, 7u, 9u) == 7u);
    REQUIRE(branchless_select_u32(0x00000000u, 7u, 9u) == 9u);
    REQUIRE(branchless_select_f32(mask_from_bool(true), 1.5f, -2.5f) == Catch::Approx(1.5f));
    REQUIRE(branchless_select_f32(mask_from_bool(false), 1.5f, -2.5f) == Catch::Approx(-2.5f));

    REQUIRE(branchless_clamp(5.0f, 0.0f, 1.0f) == Catch::Approx(1.0f));
    REQUIRE(branchless_clamp(-3.0f, 0.0f, 1.0f) == Catch::Approx(0.0f));
    REQUIRE(branchless_clamp(0.25f, 0.0f, 1.0f) == Catch::Approx(0.25f));
    // MAXSS/MINSS rule on every target (the scalar fallback ARM and wasm32
    // build must agree with SSE): NaN clamps to lo, -0 against +0 gives +0
    REQUIRE(branchless_clamp(std::numeric_limits<float>::quiet_NaN(), 0.0f, 1.0f) == 0.0f);
    REQUIRE_FALSE(std::signbit(branchless_clamp(-0.0f, 0.0f, 1.0f)));
    REQUIRE(branchless_clamp(-std::numeric_limits<float>::infinity(), -2.5f, 2.5f) == -2.5f);

    // degrees of success: crit fail / fail / success / crit success
    REQUIRE(classify_degree_of_success(5, 20) == 0);    // diff -15
    REQUIRE(classify_degree_of_success(15, 20) == 1);   // diff  -5
    REQUIRE(classify_degree_of_success(20, 20) == 2);   // diff   0
    REQUIRE(classify_degree_of_success(30, 20) == 3);   // diff +10
}

TEST_CASE("time groups are exact integer rationals", "[core][time]") {
    time::TimeGroups tg{};
    // 1 tick = 1000 subticks
    tg.advance(1000);
    REQUIRE(tg.tick == 1);
    REQUIRE(tg.sim_subticks == 0);
    // Venom off: both groups run at 1.0x
    REQUIRE(tg.world_subticks == 1000);
    REQUIRE(tg.player_subticks == 1000);

    time::TimeGroups venom{};
    venom.venom_active_mask = 0xFFFFFFFFu;
    venom.advance(1000);
    REQUIRE(venom.world_subticks == 200);     // 0.20x
    REQUIRE(venom.player_subticks == 650);    // 0.65x
    REQUIRE(venom.world_scale() == Catch::Approx(0.20f));
    REQUIRE(venom.player_scale() == Catch::Approx(0.65f));
    REQUIRE(venom.player_scale() / venom.world_scale() == Catch::Approx(3.25f));

    // No drift over an hour of simulation: 216,000 ticks.
    time::TimeGroups hour{};
    hour.venom_active_mask = 0xFFFFFFFFu;
    for (int i = 0; i < 216000; ++i) hour.advance(1000);
    REQUIRE(hour.tick == 216000u);
    REQUIRE(hour.world_subticks == 216000ull * 200ull);
    REQUIRE(hour.player_subticks == 216000ull * 650ull);
}

TEST_CASE("ticker converts wall clock to whole ticks only", "[core][time]") {
    time::Ticker ticker;
    ticker.set_hz(60, 1000);
    // 20 FPS: three ticks per frame, exactly.
    uint32_t total = 0;
    for (int f = 0; f < 20; ++f) total += ticker.ticks_for_frame(1.0 / 20.0);
    REQUIRE(total == 60);

    // 144 FPS: 60 ticks per second within one tick of rounding.
    time::Ticker t144;
    t144.set_hz(60, 1000);
    uint32_t total144 = 0;
    for (int f = 0; f < 144; ++f) total144 += t144.ticks_for_frame(1.0 / 144.0);
    REQUIRE(total144 >= 59);
    REQUIRE(total144 <= 61);
}

TEST_CASE("ECS generational handles reject stale references", "[core][ecs]") {
    ecs::World w;
    const ecs::Entity a = w.create();
    ecs::Transform t{};
    t.pos[0] = 3.0f;
    w.add<ecs::Transform>(a, t);
    REQUIRE(w.has<ecs::Transform>(a));
    REQUIRE(w.get<ecs::Transform>(a)->pos[0] == Catch::Approx(3.0f));

    const ecs::Entity stale = a;
    w.destroy(a);
    REQUIRE_FALSE(w.alive(stale));
    REQUIRE_FALSE(w.has<ecs::Transform>(stale));
    REQUIRE(w.get<ecs::Transform>(stale) == nullptr);

    // Reusing the slot bumps the generation, so the old handle stays invalid.
    const ecs::Entity b = w.create();
    REQUIRE(b.index == stale.index);
    REQUIRE(b.generation != stale.generation);
    REQUIRE_FALSE(w.alive(stale));
    REQUIRE(w.alive(b));
}

TEST_CASE("ECS state hash is order-sensitive and repeatable", "[core][ecs]") {
    auto build = [](bool reverse) {
        ecs::World w;
        ecs::Entity e1 = w.create();
        ecs::Entity e2 = w.create();
        if (reverse) std::swap(e1, e2);
        ecs::Health h{};
        h.current = 10.0f; h.max = 100.0f;
        w.add<ecs::Health>(e1, h);
        h.current = 20.0f;
        w.add<ecs::Health>(e2, h);
        return w.state_hash();
    };
    REQUIRE(build(false) == build(false));
    REQUIRE(build(false) != build(true));
}

TEST_CASE("RNG streams are per-system and reproducible", "[core][rng]") {
    core::Pcg32 a = core::make_stream(1234, core::RngSystem::AiJitter, 42);
    core::Pcg32 b = core::make_stream(1234, core::RngSystem::AiJitter, 42);
    for (int i = 0; i < 1000; ++i) REQUIRE(a.next() == b.next());

    core::Pcg32 c = core::make_stream(1234, core::RngSystem::Ballistics, 42);
    bool differs = false;
    for (int i = 0; i < 32; ++i) {
        if (c.next() != core::make_stream(1234, core::RngSystem::AiJitter, 42).next()) differs = true;
    }
    REQUIRE(differs);

    core::Pcg32 d = core::make_stream(1234, core::RngSystem::AiJitter, 43);
    REQUIRE(d.next() != core::make_stream(1234, core::RngSystem::AiJitter, 42).next());
}

TEST_CASE("config loads gameplay tunables", "[core][config]") {
    core::Config cfg;
    REQUIRE(cfg.load("content/data/gameplay.cfg"));
    REQUIRE(cfg.size() > 20);
    REQUIRE(cfg.f32("physics.step_height_m", 0.0f) == Catch::Approx(0.42f));
    REQUIRE(cfg.u32("ai.radio_window_ticks", 0) == 90u);
    REQUIRE(cfg.f32("time.world_num", 0.0f) == Catch::Approx(1.0f));
    REQUIRE(cfg.f32("time.world_den", 0.0f) == Catch::Approx(5.0f));
    REQUIRE(cfg.f32("time.player_num", 0.0f) == Catch::Approx(13.0f));
    REQUIRE(cfg.f32("time.player_den", 0.0f) == Catch::Approx(20.0f));
    REQUIRE(cfg.hash() != 0u);
}

TEST_CASE("PVS bitvector culling intersects three masks", "[render]") {
    render::PVSBitvector pvs, boxes, frustum;
    pvs.fill_all();
    boxes.fill_all();
    frustum.fill_all();
    REQUIRE(render::cull_sectors(pvs, boxes, frustum).visible_sectors == render::kSectorCount);

    // designer cull box hides 8 sectors, frustum sees only 4
    render::PVSBitvector pvs2, box2, fru2;
    for (uint32_t i = 0; i < 16; ++i) pvs2.set(i);
    for (uint32_t i = 0; i < 8; ++i) box2.set(i);
    for (uint32_t i = 0; i < 4; ++i) fru2.set(i);
    const auto r = render::cull_sectors(pvs2, box2, fru2);
    REQUIRE(r.visible_sectors == 4u);
    REQUIRE(r.visible.test(0));
    REQUIRE_FALSE(r.visible.test(4));

    // boundary sectors
    render::PVSBitvector edge;
    edge.set(4095);
    REQUIRE(edge.test(4095));
    edge.clear(4095);
    REQUIRE_FALSE(edge.test(4095));
    REQUIRE(edge.count() == 0u);
}

// ===========================================================================
//  [detmath] - WS-1: bit-identical trigonometry (src/core/detmath.hpp)
// ===========================================================================
namespace {

// Distance in units of the float32 ulp at the reference value (float64 ref).
double ulp_error(float got, double ref) {
    const double mag = std::fabs(ref) < 1e-30 ? 1e-30 : std::fabs(ref);
    int e = 0;
    std::frexp(mag, &e);
    const double ulp = std::ldexp(1.0, e - 24);
    return std::fabs(static_cast<double>(got) - ref) / ulp;
}
uint32_t fbits(float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; }
float from_fbits(uint32_t u) { float f; std::memcpy(&f, &u, 4); return f; }

} // namespace

TEST_CASE("detmath sin/cos stay inside their ulp bounds", "[detmath][core][math]") {
    // reduced range [0, pi/4]: every 61st float bit pattern (~17 M points would be
    // exhaustive; 1 in 61 keeps the suite fast and still hits every exponent)
    double worst_s = 0.0, worst_c = 0.0;
    const uint32_t hi = fbits(0.78539816f);
    for (uint32_t u = 1; u <= hi; u += 61u) {
        const float x = from_fbits(u);
        float s, c;
        detmath::sincos(x, s, c);
        worst_s = std::max(worst_s, ulp_error(s, std::sin(static_cast<double>(x))));
        worst_c = std::max(worst_c, ulp_error(c, std::cos(static_cast<double>(x))));
    }
    INFO("reduced range: sin " << worst_s << " ulp, cos " << worst_c << " ulp");
    REQUIRE(worst_s <= 0.78);
    REQUIRE(worst_c <= 0.78);

    // full exact-reduction range |x| <= 6434, 2 M evenly spaced points
    worst_s = worst_c = 0.0;
    for (int i = 0; i <= 2000000; ++i) {
        const float x = -6434.0f + 12868.0f * (static_cast<float>(i) / 2000000.0f);
        float s, c;
        detmath::sincos(x, s, c);
        worst_s = std::max(worst_s, ulp_error(s, std::sin(static_cast<double>(x))));
        worst_c = std::max(worst_c, ulp_error(c, std::cos(static_cast<double>(x))));
    }
    INFO("|x| <= 6434: sin " << worst_s << " ulp, cos " << worst_c << " ulp");
    REQUIRE(worst_s <= 2.5);
    REQUIRE(worst_c <= 2.5);
    // the known worst inputs, measured exhaustively, as fixed checks
    REQUIRE(ulp_error(detmath::sin(0x1.91c512p-1f), std::sin(double(0x1.91c512p-1f))) <= 0.78);
    REQUIRE(ulp_error(detmath::sin(873.237671f), std::sin(double(873.237671f))) <= 2.5);
    REQUIRE(ulp_error(detmath::cos(26.4514313f), std::cos(double(26.4514313f))) <= 2.5);

    // non-finite inputs give the canonical quiet NaN, same bits on every target
    const float inf = from_fbits(0x7F800000u);
    REQUIRE(fbits(detmath::sin(inf)) == 0x7FC00000u);
    REQUIRE(fbits(detmath::cos(inf)) == 0x7FC00000u);
    REQUIRE(fbits(detmath::sin(-inf)) == 0x7FC00000u);
    REQUIRE(fbits(detmath::cos(-inf)) == 0x7FC00000u);
    REQUIRE(fbits(detmath::sin(std::nanf(""))) == 0x7FC00000u);
    REQUIRE(fbits(detmath::cos(std::nanf(""))) == 0x7FC00000u);
    // huge finite arguments carry no accuracy but stay inside [-1, 1]
    for (const float big : {1.0e7f, -9.9e12f, 3.0e30f, 3.4028235e38f, -3.4028235e38f}) {
        float s, c;
        detmath::sincos(big, s, c);
        REQUIRE(std::fabs(s) <= 1.0f);
        REQUIRE(std::fabs(c) <= 1.0f);
    }
}

TEST_CASE("detmath is bit-exactly symmetric and sincos matches sin/cos", "[detmath][core][math]") {
    uint32_t checked = 0;
    for (uint32_t u = 0; u < 0x45C90000u; u += 997u) {    // 0 .. ~6432
        const float x = from_fbits(u);
        float s, c;
        detmath::sincos(x, s, c);
        REQUIRE(fbits(s) == fbits(detmath::sin(x)));
        REQUIRE(fbits(c) == fbits(detmath::cos(x)));
        REQUIRE(fbits(detmath::sin(-x)) == (fbits(s) ^ 0x80000000u));   // odd, to the bit
        REQUIRE(fbits(detmath::cos(-x)) == fbits(c));                   // even, to the bit
        // Pythagorean identity to within a few float32 ulps
        REQUIRE(std::fabs(static_cast<double>(s) * s + static_cast<double>(c) * c - 1.0) < 4.0e-7);
        ++checked;
    }
    REQUIRE(checked > 1000000u);
}

TEST_CASE("detmath atan2 follows the IEEE conventions and its ulp bound", "[detmath][core][math]") {
    const float pi = detmath::kPi, pio2 = detmath::kPiO2Hi, pio4 = detmath::kPiO4Hi;
    const float inf = from_fbits(0x7F800000u);
    REQUIRE(fbits(detmath::atan2(0.0f, 1.0f)) == fbits(0.0f));
    REQUIRE(fbits(detmath::atan2(-0.0f, 1.0f)) == fbits(-0.0f));
    REQUIRE(detmath::atan2(0.0f, -1.0f) == pi);
    REQUIRE(detmath::atan2(-0.0f, -1.0f) == -pi);
    REQUIRE(detmath::atan2(0.0f, -0.0f) == pi);
    REQUIRE(detmath::atan2(0.0f, 0.0f) == 0.0f);
    REQUIRE(detmath::atan2(1.0f, 0.0f) == pio2);
    REQUIRE(detmath::atan2(-1.0f, 0.0f) == -pio2);
    REQUIRE(detmath::atan2(1.0f, 1.0f) == pio4);
    REQUIRE(detmath::atan2(inf, inf) == pio4);
    REQUIRE(detmath::atan2(5.0f, inf) == 0.0f);
    REQUIRE(detmath::atan2(5.0f, -inf) == pi);
    REQUIRE(std::isnan(detmath::atan2(std::nanf(""), 1.0f)));
    REQUIRE(std::isnan(detmath::atan2(1.0f, std::nanf(""))));
    // exact axis values on the x < 0 side too (pi/2 + r0, not pi - (pi/2 - r0))
    REQUIRE(detmath::atan2(1.0f, -0.0f) == pio2);
    REQUIRE(detmath::atan2(-1.0f, -0.0f) == -pio2);
    REQUIRE(detmath::atan2(inf, -1.0f) == pio2);
    REQUIRE(detmath::atan2(-inf, -1.0f) == -pio2);
    // operands near FLT_MAX: mn + mx must not overflow to inf
    REQUIRE(ulp_error(detmath::atan2(3.0e38f, 2.0e38f), std::atan2(3.0e38, 2.0e38)) <= 2.12);
    REQUIRE(ulp_error(detmath::atan2(2.0e38f, 3.0e38f), std::atan2(2.0e38, 3.0e38)) <= 2.12);
    REQUIRE(ulp_error(detmath::atan2(-3.0e38f, -2.0e38f), std::atan2(-3.0e38, -2.0e38)) <= 2.12);
    REQUIRE(ulp_error(detmath::atan2(3.4e38f, 1.8e38f), std::atan2(3.4e38, 1.8e38)) <= 2.12);
    REQUIRE(ulp_error(detmath::atan2(0x1.b0f912p-2f, 1.0f), std::atan2(double(0x1.b0f912p-2f), 1.0)) <= 2.12);

    double worst = 0.0;
    for (int iy = -400; iy <= 400; ++iy) {
        for (int ix = -400; ix <= 400; ++ix) {
            const float y = static_cast<float>(iy) * 0.137f, x = static_cast<float>(ix) * 0.113f;
            const double ref = std::atan2(static_cast<double>(y), static_cast<double>(x));
            const float got = detmath::atan2(y, x);
            if (ref == 0.0) { REQUIRE(got == 0.0f); continue; }
            worst = std::max(worst, ulp_error(got, ref));
            REQUIRE(fbits(detmath::atan2(-y, x)) == (fbits(got) ^ 0x80000000u));   // odd in y
        }
    }
    // ratio sweep: tiny to huge slopes in all four quadrants
    for (uint32_t u = 0x33800000u; u < 0x4B000000u; u += 4093u) {
        const float t = from_fbits(u);
        worst = std::max(worst, ulp_error(detmath::atan2(t, 1.0f), std::atan2(static_cast<double>(t), 1.0)));
        worst = std::max(worst, ulp_error(detmath::atan2(1.0f, t), std::atan2(1.0, static_cast<double>(t))));
        worst = std::max(worst, ulp_error(detmath::atan2(t, -1.0f), std::atan2(static_cast<double>(t), -1.0)));
        worst = std::max(worst, ulp_error(detmath::atan2(-1.0f, -t), std::atan2(-1.0, -static_cast<double>(t))));
    }
    INFO("atan2 worst " << worst << " ulp");
    REQUIRE(worst <= 2.12);
}

TEST_CASE("detmath: zero drift across 216,000 ticks and the cross-platform hash lock", "[detmath][determinism]") {
    // Engine angles that run for a long time (the gunship rotor) are derived
    // from an integer subtick counter, not accumulated in float. Step a real
    // VehiclePool for one hour (216,000 ticks) and check the rotor bits against
    // the phase computed independently from the tick, at every tick.
    constexpr uint32_t kTicks = 216000;
    world::GeometryWorld geo;
    geo.clear();
    geo.add_box({-50.0f, -1.0f, -50.0f}, {50.0f, 0.0f, 50.0f}, world::Material::Bedrock, world::flags::Solid);
    vehicles::VehicleTable table;
    core::Config empty;
    (void)table.load(empty);
    vehicles::VehiclePool pool;
    pool.clear();
    const uint32_t heli = pool.spawn(vehicles::VehicleType::Apache, {0.0f, 6.0f, 0.0f}, 0.0f, 0.0f, table);
    REQUIRE(heli != vehicles::kNoVehicle);
    core::Hasher h;
    uint32_t mismatches = 0;
    for (uint32_t t = 1; t <= kTicks; ++t) {
        const uint32_t sub = (t % 600u == 0u) ? 200u : 1000u;      // some Venom-rate steps too
        pool.update(geo, table, 0.0f, 0.0f, vehicles::kNoVehicle, (1.0f / 60.0f) * float(sub) / 1000.0f, sub);
        h.f32(pool.rotor[heli]);
        // independent reference: total subticks so far, from integers only
        const uint64_t total = uint64_t(t) * 1000u - uint64_t(t / 600u) * 800u;
        const float expect = vehicles::rotor_phase(static_cast<uint32_t>(total % vehicles::kRotorPeriodSubticks));
        mismatches += (fbits(pool.rotor[heli]) != fbits(expect)) ? 1u : 0u;
        float s, c;
        detmath::sincos(pool.rotor[heli], s, c);
        h.f32(s);
        h.f32(c);
    }
    REQUIRE(mismatches == 0u);
    REQUIRE(pool.rotor[heli] >= -detmath::kPi);
    REQUIRE(pool.rotor[heli] < detmath::kPi);

    // Why: a float accumulator wrapped with wrap_pi is deterministic but it
    // drifts. Exactly kTicks additions, compared with the exact double result.
    const float step = detmath::kTwoPi / 21600.0f;
    float acc = 0.0f;
    for (uint32_t t = 0; t < kTicks; ++t) {
        acc = detmath::wrap_pi(acc + step);
        if ((t & 1023u) == 0u) h.f32(acc);
    }
    h.f32(acc);
    const double two_pi = 2.0 * 3.14159265358979323846;
    const double exact_end = std::remainder(double(kTicks) * double(step), two_pi);
    const double drift = std::fabs(std::remainder(double(acc) - exact_end, two_pi));
    INFO("float accumulator drifted by " << drift << " rad");
    REQUIRE(drift > 1.0e-4);
    REQUIRE(drift < 1.0e-1);

    // Pinned trajectory hash for this exact sweep - identical on every target.
    INFO("trajectory hash " << std::hex << h.value());
    REQUIRE(h.value() == 0x0e5292db93bdec8full);

    // The full lock sweep (2.4 M outputs). Same constant as content/golden/
    // detmath.hash; gate 20 recompiles it with every available toolchain.
    const detmath::LockResult r = detmath::lock_sweep();
    REQUIRE(r.samples == detmath::kDetmathLockSamples);
    REQUIRE(r.hash == detmath::kDetmathLockHash);
    std::FILE* f = std::fopen("content/golden/detmath.hash", "rb");
    REQUIRE(f != nullptr);
    char text[32] = {};
    const size_t got = std::fread(text, 1, sizeof text - 1, f);
    std::fclose(f);
    REQUIRE(got >= 16);
    REQUIRE(std::strtoull(text, nullptr, 16) == detmath::kDetmathLockHash);
}

TEST_CASE("wrap_pi keeps accumulators in range without changing the angle", "[detmath][core][math]") {
    // an angle already inside [-pi, pi) comes back bit-for-bit
    for (const float x : {0.0f, -0.0f, 1.0f, 2.5f, 3.0f, -3.0f, 3.14159f, -3.1415925f, 0x1.921fb4p+1f}) {
        REQUIRE(fbits(detmath::wrap_pi(x)) == fbits(x));
    }
    for (int i = -4000; i <= 4000; ++i) {
        const float x = static_cast<float>(i) * (3.1415f / 4000.0f);
        REQUIRE(fbits(detmath::wrap_pi(x)) == fbits(x));
    }
    // non-finite -> the canonical NaN; huge finite stays inside the bound
    REQUIRE(fbits(detmath::wrap_pi(std::numeric_limits<float>::infinity())) == 0x7FC00000u);
    REQUIRE(fbits(detmath::wrap_pi(-std::numeric_limits<float>::infinity())) == 0x7FC00000u);
    for (const float big : {1.0e9f, -3.0e20f, 3.4e38f}) {
        const float w = detmath::wrap_pi(big);
        REQUIRE(w >= -detmath::kPi);
        REQUIRE(w < detmath::kPi);
    }
    for (int i = -20000; i <= 20000; ++i) {
        const float x = static_cast<float>(i) * 0.731f;
        const float w = detmath::wrap_pi(x);
        REQUIRE(w >= -detmath::kPi);
        REQUIRE(w < detmath::kPi);
        const double turns = (static_cast<double>(x) - static_cast<double>(w)) / (2.0 * 3.14159265358979323846);
        REQUIRE(std::fabs(turns - std::round(turns)) < 1.0e-4);
    }
}

TEST_CASE("file reads are LLP64-safe: no long, no ftell, explicit cap", "[core][io][portability]") {
    std::vector<uint8_t> buf;
    REQUIRE(core::read_file_bytes("content/missions/bin/m1_rainline_infiltration.gmb", buf, 1u << 20) ==
            core::ReadStatus::Ok);
    REQUIRE(buf.size() > 100u);
    REQUIRE(std::memcmp(buf.data(), "GMB1", 4) == 0);
    REQUIRE(static_cast<int64_t>(buf.size()) ==
            core::file_size_bytes("content/missions/bin/m1_rainline_infiltration.gmb"));
    // the cap is enforced (a 1 MiB mission limit used to be a 32-bit long)
    REQUIRE(core::read_file_bytes("content/missions/bin/m1_rainline_infiltration.gmb", buf, 64) ==
            core::ReadStatus::TooLarge);
    REQUIRE(buf.empty());
    REQUIRE(core::read_file_bytes("content/does_not_exist.bin", buf, 1u << 20) == core::ReadStatus::Missing);
    REQUIRE(core::file_size_bytes("content/does_not_exist.bin") == -1);
    // a file larger than one 64 KiB chunk is counted exactly (multi-chunk path)
    const int64_t html = core::file_size_bytes("viewer/studio/index.html");
    REQUIRE(html > 64 * 1024);
    REQUIRE(core::read_file_bytes("viewer/studio/index.html", buf, std::size_t{1} << 24) == core::ReadStatus::Ok);
    REQUIRE(static_cast<int64_t>(buf.size()) == html);
    // and MissionRuntime::load goes through it
    mission::MissionRuntime m;
    REQUIRE(m.load("content/missions/bin/m1_rainline_infiltration.gmb"));
    REQUIRE_FALSE(m.load("content/does_not_exist.gmb"));
    // the size type is wide enough on every data model
    STATIC_REQUIRE(sizeof(int64_t) == 8);
    STATIC_REQUIRE(sizeof(std::size_t) >= sizeof(uint32_t));
}
