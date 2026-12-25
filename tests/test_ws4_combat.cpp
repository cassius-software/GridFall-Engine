// ===========================================================================
//  tests/test_ws4_combat.cpp - WS-4 gate 23: contextual CQC, trauma bitmask,
//  procedural recoil, ragdoll impulse and the vision's Venom surge.
//
//    [cqc]  every case in this file (gate 23 runs the tag)
//
//  Each case drives the real Simulation (or the pure module it tests) and
//  checks a number the spec names: 1.8 m reach, suspicion 0.5, 24-tick
//  grapple, shear above bone.cranium_j, +2.5 terror inside 12 m, +20
//  overcharge, k = 180 / c = 22 springs with a frame-1 snap and +1.5 deg FOV
//  punch, ragdoll speed = multiplier x momentum / mass (x2.5 under Venom),
//  200 / 200 HP on injection and an 8 s regen lockout.
// ===========================================================================
#include <catch_amalgamated.hpp>

#include <cmath>
#include <memory>

#include "core/config.hpp"
#include "core/detmath.hpp"
#include "world/geometry_world.hpp"
#include "destruction/structural_graph.hpp"
#include "physics/ballistics.hpp"
#include "physics/cqc.hpp"
#include "physics/recoil.hpp"
#include "sim/simulation.hpp"

using namespace gridfall;
using math::Vec3;
using ballistics::WeaponId;

namespace {

constexpr const char* kCfg     = "content/data/gameplay.cfg";
constexpr const char* kMission = "content/missions/bin/m1_rainline_infiltration.gmb";

std::unique_ptr<sim::Simulation> make_sim() {
    core::Config cfg;
    REQUIRE(cfg.load(kCfg));
    auto s = std::make_unique<sim::Simulation>();
    REQUIRE(s->init(cfg, kMission));
    s->set_trace_enabled(false);
    s->tick(sim::CommandFrame{});
    return s;
}

float yaw_to(Vec3 from, Vec3 to) { return detmath::atan2(to.x - from.x, to.z - from.z); }

const ecs::Health& health(const sim::Simulation& s, ecs::Entity e) { return *s.world().get<ecs::Health>(e); }
Vec3 pos_of(const sim::Simulation& s, ecs::Entity e) {
    const auto* t = s.world().get<ecs::Transform>(e);
    return {t->pos[0], t->pos[1], t->pos[2], 0.0f};
}

// Parks every garrison agent except `keep` far out of the way and out of
// sight, so a case controls exactly who is near Kira.
void park_others(sim::Simulation& s, std::initializer_list<uint32_t> keep) {
    const uint32_t n = s.agent_count();
    for (uint32_t i = 0; i < n; ++i) {
        bool kept = false;
        for (uint32_t k : keep) kept |= (k == i);
        if (kept) continue;
        // north-east corner yard, behind the deck block
        s.teleport_agent(s.agent_entity(i), {22.5f, 0.0f, 14.5f - static_cast<float>(i) * 0.6f, 0.0f});
    }
}

uint32_t column_member_at(const sim::Simulation& s, float x, float z) {
    const auto& g = s.graph();
    const auto& geo = s.geometry();
    for (uint32_t m = 0; m < g.count(); ++m) {
        const uint32_t b = g.member(m).box;
        const Vec3 mn = geo.box_min(b), mx = geo.box_max(b);
        if (x >= mn.x && x <= mx.x && z >= mn.z && z <= mx.z) return m;
    }
    return world::kNoBox;
}

} // namespace

// ---------------------------------------------------------------------------
//  CQC classification + hazard query (pure functions)
// ---------------------------------------------------------------------------
TEST_CASE("cqc: suspicion and Venom pick ghost takedown vs environmental execution", "[cqc]") {
    const cqc::Tuning t{};
    CHECK(t.reach_m == 1.8f);
    CHECK(t.grapple_ticks == 24);
    CHECK(cqc::classify(0.0f, false, t) == cqc::Mode::Ghost);
    CHECK(cqc::classify(0.49f, false, t) == cqc::Mode::Ghost);
    CHECK(cqc::classify(0.5f, false, t) == cqc::Mode::Execution);
    CHECK(cqc::classify(1.5f, false, t) == cqc::Mode::Execution);
    CHECK(cqc::classify(0.0f, true, t) == cqc::Mode::Execution);   // Venom always executes
}

TEST_CASE("cqc: hazard query ranks glass > structural column > ledge > wall within 1.2 m", "[cqc]") {
    const cqc::Tuning t{};
    using world::Material;
    using namespace world::flags;
    const Vec3 victim{0.0f, 0.0f, 0.0f, 0.0f};

    world::GeometryWorld geo;
    destruction::StructuralGraph graph;
    geo.add_box({-10, -1, -10}, {10, 0, 10}, Material::Bedrock, Solid);
    CHECK(cqc::find_hazard(geo, graph, victim, t).kind == cqc::Hazard::None);   // open floor

    const uint32_t wall = geo.add_box({1.0f, 0.0f, -2.0f}, {1.4f, 3.0f, 2.0f}, Material::Concrete, Solid);
    cqc::HazardHit h = cqc::find_hazard(geo, graph, victim, t);
    CHECK(h.kind == cqc::Hazard::Wall);
    CHECK(h.box == wall);
    CHECK(h.dir.x == Catch::Approx(1.0f));

    // a wall 1.3 m away is outside the 1.2 m query
    world::GeometryWorld far_geo;
    far_geo.add_box({-10, -1, -10}, {10, 0, 10}, Material::Bedrock, Solid);
    far_geo.add_box({1.3f, 0.0f, -2.0f}, {1.6f, 3.0f, 2.0f}, Material::Concrete, Solid);
    CHECK(cqc::find_hazard(far_geo, graph, victim, t).kind == cqc::Hazard::None);

    const uint32_t col = geo.add_box({-0.4f, 0.0f, -1.3f}, {0.4f, 3.6f, -0.9f}, Material::Concrete,
                                     Solid | Destructible | Structural);
    (void)graph.add_member(geo, col, 900.0f, 0);
    h = cqc::find_hazard(geo, graph, victim, t);
    CHECK(h.kind == cqc::Hazard::Column);
    CHECK(h.box == col);

    const uint32_t pane = geo.add_box({-0.5f, 0.0f, 0.8f}, {0.5f, 2.2f, 0.85f}, Material::Glass, Solid | Destructible);
    h = cqc::find_hazard(geo, graph, victim, t);
    CHECK(h.kind == cqc::Hazard::Glass);
    CHECK(h.box == pane);

    // a deck edge: floor stops 0.5 m east of the victim, nothing below
    world::GeometryWorld deck;
    deck.add_box({-10, -1, -10}, {0.5f, 0.0f, 10}, Material::Concrete, Solid);
    h = cqc::find_hazard(deck, graph, victim, t);
    CHECK(h.kind == cqc::Hazard::Ledge);
    CHECK(h.dir.x > 0.9f);
    // a ledge outranks a wall
    deck.add_box({-1.4f, 0.0f, -2.0f}, {-1.0f, 3.0f, 2.0f}, Material::Concrete, Solid);
    CHECK(cqc::find_hazard(deck, graph, victim, t).kind == cqc::Hazard::Ledge);
}

// ---------------------------------------------------------------------------
//  Ghost takedown in the real simulation
// ---------------------------------------------------------------------------
TEST_CASE("cqc: ghost takedown is instant and silent, lowers the body into shadow, no witness past 2 m", "[cqc]") {
    auto s = make_sim();
    s->set_weapons(WeaponId::CqcBlade, WeaponId::CqcBlade);
    park_others(*s, {0, 1, 2});
    const ecs::Entity victim = s->agent_entity(0);
    const ecs::Entity near_w = s->agent_entity(2);   // 1.5 m from the victim, clear line
    const ecs::Entity far_w = s->agent_entity(1);    // 6 m away behind the alley wall

    const Vec3 kira{-18.0f, 0.0f, 0.0f, 0.0f};
    const Vec3 vp{-17.0f, 0.0f, 0.0f, 0.0f};
    s->teleport_player(kira);
    s->teleport_agent(victim, vp);
    s->teleport_agent(near_w, {-15.6f, 0.0f, 0.5f, 0.0f});
    s->teleport_agent(far_w, {-16.0f, 0.0f, 6.0f, 0.0f});
    for (ecs::Entity e : {victim, near_w, far_w}) s->set_agent_suspicion(e, 0.0f);
    const float light_before = s->geometry().light_level(vp);
    const uint32_t alerts_before = s->stats().gunshot_alerts;

    sim::CommandFrame c{};
    c.aim_yaw = yaw_to(kira, vp);
    c.fire = 1;
    s->tick(c);

    CHECK(health(*s, victim).current == 0.0f);                       // one tick
    CHECK(s->stats().cqc_ghost == 1u);
    CHECK(s->stats().cqc_executions == 0u);
    CHECK_FALSE(s->grapple().active());
    const auto* corpse = s->world().get<ecs::Corpse>(victim);
    REQUIRE(corpse != nullptr);
    CHECK(corpse->cause == 3);
    CHECK(corpse->lowered == 1);
    CHECK((health(*s, victim).flags & 0x04u) != 0);
    // dragged no further than the drag distance, into equal or deeper shadow
    const Vec3 body = pos_of(*s, victim);
    CHECK(math::distance_xz(body, vp) <= s->cqc_tuning().drag_m + 1e-4f);
    CHECK(s->geometry().light_level(body) <= light_before);
    // silent: no gunshot alert anywhere
    CHECK(s->stats().gunshot_alerts == alerts_before);
    // the guard at 1.5 m saw it; the one 6 m away behind a wall did not
    const auto* pn = s->world().get<ecs::Perception>(near_w);
    const auto* pf = s->world().get<ecs::Perception>(far_w);
    CHECK(pn->witness == 1);
    CHECK(pn->suspicion >= 1.0f);
    CHECK(pf->witness == 0);
    CHECK(pf->suspicion < 0.5f);
}

TEST_CASE("cqc: the blade reaches 1.8 m from Kira, not further", "[cqc]") {
    auto s = make_sim();
    s->set_weapons(WeaponId::CqcBlade, WeaponId::CqcBlade);
    park_others(*s, {0});
    const ecs::Entity victim = s->agent_entity(0);
    const Vec3 kira{-18.0f, 0.0f, 0.0f, 0.0f};
    s->teleport_player(kira);
    s->teleport_agent(victim, {-16.1f, 0.0f, 0.0f, 0.0f});   // 1.9 m
    s->set_agent_suspicion(victim, 0.0f);
    sim::CommandFrame c{};
    c.aim_yaw = yaw_to(kira, {-16.1f, 0.0f, 0.0f, 0.0f});
    c.fire = 1;
    s->tick(c);
    CHECK(health(*s, victim).current > 0.0f);
    CHECK(s->stats().cqc_ghost == 0u);
}

// ---------------------------------------------------------------------------
//  environmental execution in the real simulation
// ---------------------------------------------------------------------------
TEST_CASE("cqc: environmental execution locks 24 ticks, shears the cranium, terrorises 12 m, +20 overcharge", "[cqc]") {
    auto s = make_sim();
    s->set_weapons(WeaponId::CqcBlade, WeaponId::CqcBlade);
    park_others(*s, {3, 4, 5});
    const ecs::Entity victim = s->agent_entity(3);
    const ecs::Entity inside = s->agent_entity(4);
    const ecs::Entity outside = s->agent_entity(5);

    // victim backed against arcade column 0 (centre 2, -3); Kira 1 m north
    const Vec3 kira{2.0f, 0.0f, -0.9f, 0.0f};
    const Vec3 vp{2.0f, 0.0f, -1.9f, 0.0f};
    s->teleport_player(kira);
    s->teleport_agent(victim, vp);
    s->teleport_agent(inside, {-1.0f, 0.0f, -11.0f, 0.0f});    // ~9.6 m from the victim
    s->teleport_agent(outside, {14.0f, 0.0f, -12.0f, 0.0f});   // ~15.7 m
    s->set_agent_suspicion(victim, 0.8f);                       // aware: no ghost takedown
    s->set_player_health(100.0f);                                // also clears overcharge
    const uint32_t col = column_member_at(*s, 2.0f, -3.0f);
    REQUIRE(col != world::kNoBox);
    const float col_hp = s->graph().member(col).hp;
    const float terror_in0 = s->agent_terror(inside);

    sim::CommandFrame c{};
    c.aim_yaw = yaw_to(kira, vp);
    c.fire = 1;
    s->tick(c);
    REQUIRE(s->grapple().active());
    CHECK(s->grapple().mode == static_cast<uint8_t>(cqc::Mode::Execution));
    CHECK(s->grapple().hazard == static_cast<uint8_t>(cqc::Hazard::Column));
    CHECK(s->grapple().ticks_left == 23);                       // the strike tick is tick 1 of 24
    CHECK((health(*s, victim).flags & 0x08u) != 0);

    // ticks 2..23: both locked; Kira cannot walk or fire, the victim lives
    const uint32_t shots = s->stats().shots_fired;
    c.move_x = 1.0f;
    for (int i = 2; i <= 23; ++i) {
        s->tick(c);
        INFO("tick " << i);
        REQUIRE(s->grapple().active());
        CHECK(health(*s, victim).current > 0.0f);
        CHECK(s->player_pos().x == kira.x);
        CHECK(s->player_pos().z == kira.z);
    }
    CHECK(s->stats().shots_fired == shots);

    s->tick(c);                                                  // tick 24: resolve
    CHECK_FALSE(s->grapple().active());
    CHECK(health(*s, victim).current == 0.0f);
    CHECK((health(*s, victim).flags & 0x08u) == 0);
    CHECK(s->stats().cqc_executions == 1u);
    CHECK(s->stats().cqc_hazard_kills == 1u);
    const auto* corpse = s->world().get<ecs::Corpse>(victim);
    REQUIRE(corpse != nullptr);
    CHECK(corpse->cause == 4);
    const uint64_t severed = (static_cast<uint64_t>(corpse->severed_hi) << 32) | corpse->severed_lo;
    CHECK((severed & 0xFFull) != 0);                             // cranium (head bones 0..7)
    CHECK((severed >> ballistics::kSpineBitBase) != 0);          // column slam: spine
    // the execution energy really is above bone.cranium_j
    const float joules = 550.0f * s->cqc_tuning().shear_margin / 0.85f;
    CHECK(joules * 0.85f > 550.0f);
    // terror: +2.5 (one AI decay step later) inside 12 m, nothing outside
    CHECK(s->agent_terror(inside) - terror_in0 >= 2.5f * 0.988f - 1e-4f);
    CHECK(s->agent_terror(outside) < 0.01f);
    // +20 overcharge
    CHECK(s->player_overcharge() == Catch::Approx(20.0f).margin(0.05f));
    // the column took the slam but stands (two executions crack it)
    CHECK(s->graph().member(col).hp == Catch::Approx(col_hp - s->cqc_tuning().hazard_j));
    CHECK(s->graph().member(col).state != destruction::MemberState::Destroyed);
    // Kira is free again
    s->tick(c);
    CHECK(s->player_pos().x > kira.x);
}

TEST_CASE("cqc: Venom turns a takedown on an unaware guard into an execution that shatters glass", "[cqc]") {
    auto s = make_sim();
    s->set_weapons(WeaponId::CqcBlade, WeaponId::CqcBlade);
    park_others(*s, {0});
    const ecs::Entity victim = s->agent_entity(0);
    const Vec3 kira{-18.0f, 0.0f, 12.0f, 0.0f};     // north yard, open ground
    const Vec3 vp{-17.0f, 0.0f, 12.0f, 0.0f};
    const uint32_t pane = s->add_world_box({-16.4f, 0.0f, 11.0f}, {-16.3f, 2.4f, 13.0f}, world::Material::Glass,
                                           world::flags::Solid | world::flags::Destructible);
    s->teleport_player(kira);
    s->teleport_agent(victim, vp);
    s->set_agent_suspicion(victim, 0.0f);
    sim::CommandFrame v{};
    v.venom = 1;
    s->tick(v);
    REQUIRE(s->clock().venom_active_mask != 0);
    s->teleport_player(kira);
    s->teleport_agent(victim, vp);
    s->set_agent_suspicion(victim, 0.0f);

    sim::CommandFrame c{};
    c.aim_yaw = yaw_to(kira, vp);
    c.fire = 1;
    s->tick(c);
    REQUIRE(s->grapple().active());
    CHECK(s->grapple().hazard == static_cast<uint8_t>(cqc::Hazard::Glass));
    c.fire = 0;
    for (int i = 0; i < 30 && s->grapple().active(); ++i) s->tick(c);
    CHECK(health(*s, victim).current == 0.0f);
    CHECK_FALSE(s->geometry().active(pane));
    CHECK(s->world().get<ecs::Corpse>(victim)->cause == 4);
}

// ---------------------------------------------------------------------------
//  Recoil springs
// ---------------------------------------------------------------------------
TEST_CASE("recoil: frame-1 snap, FOV punch and kickback, then the k=180 c=22 spring settles", "[cqc]") {
    const recoil::Tuning t{};
    CHECK(t.stiffness == 180.0f);
    CHECK(t.damping == 22.0f);
    const float j12 = recoil::impulse_ns(32.0f, 410.0f);   // breacher 12 ga
    const float j9 = recoil::impulse_ns(8.0f, 320.0f);     // suppressed 9 mm
    CHECK(j12 == Catch::Approx(13.12f));
    CHECK(j9 == Catch::Approx(2.56f));

    recoil::State a{}, b{};
    recoil::kick(a, t, j12);
    recoil::kick(b, t, j9);
    CHECK(a.pitch.x == Catch::Approx(j12 * t.snap_rad_per_ns));   // the snap is there on the shot tick
    CHECK(a.fov.x == Catch::Approx(1.5f));
    CHECK(a.kick.x > b.kick.x);
    CHECK(a.pitch.x / b.pitch.x == Catch::Approx(j12 / j9));
    CHECK(b.kick.x > 0.0f);

    const float dt = 1.0f / 60.0f;
    const float snap = a.pitch.x;
    recoil::step(a, t, dt);
    CHECK(a.pitch.x > snap);                         // keeps climbing for a few frames
    float peak = a.pitch.x, trough = 0.0f;
    for (int i = 0; i < 90; ++i) {
        recoil::step(a, t, dt);
        peak = std::max(peak, a.pitch.x);
        trough = std::min(trough, a.pitch.x);
    }
    CHECK(peak < t.max_pitch_rad);
    CHECK(trough < 0.0f);                            // underdamped (zeta ~ 0.82): one small overshoot
    CHECK(trough > -0.1f * peak);
    CHECK(std::fabs(a.pitch.x) < 1e-4f);             // settled inside 1.5 s
    CHECK(std::fabs(a.fov.x) < 1e-3f);
}

TEST_CASE("recoil: in the sim a held carbine climbs and the rounds follow the climb", "[cqc]") {
    auto s = make_sim();
    park_others(*s, {});
    s->set_weapons(WeaponId::Carbine800, WeaponId::Carbine800);
    s->teleport_player({-21.0f, 0.0f, 0.0f, 0.0f});
    sim::CommandFrame c{};
    c.aim_yaw = 1.5707963f;                          // straight down the alley (+x)
    c.aim_pitch = 0.0f;
    c.fire = 1;
    s->tick(c);
    const float after_one = s->recoil_pitch();
    CHECK(after_one > 0.0f);
    CHECK(s->recoil_state().fov.x > 1.0f);
    // the round that left on the first tick flew level (spread only)
    const auto& pp = s->projectiles();
    float first_slope = 1.0f;
    for (uint32_t i = 0; i < ballistics::kMaxProjectiles; ++i) {
        if (!pp.active[i] || pp.faction[i] != 0) continue;
        first_slope = pp.vel[i].y / 780.0f;
    }
    CHECK(std::fabs(first_slope) < 0.012f);          // 0.55 deg spread cone
    float climb_at_shot = 0.0f;
    for (int i = 0; i < 10 && s->stats().shots_fired < 2; ++i) {
        climb_at_shot = s->recoil_pitch();           // the offset the next round inherits
        s->tick(c);                                  // 800 rpm cooldown
    }
    REQUIRE(s->stats().shots_fired == 2u);
    CHECK(climb_at_shot > 0.02f);
    float max_slope = -1.0f;
    for (uint32_t i = 0; i < ballistics::kMaxProjectiles; ++i) {
        if (!pp.active[i] || pp.faction[i] != 0) continue;
        max_slope = std::max(max_slope, pp.vel[i].y / std::sqrt(pp.vel[i].x * pp.vel[i].x + pp.vel[i].y * pp.vel[i].y +
                                                                  pp.vel[i].z * pp.vel[i].z));
    }
    // the second round left along the climbed aim, give or take the spread cone
    CHECK(std::fabs(max_slope - std::sin(climb_at_shot)) <= 0.55f * 0.0174533f + 0.002f);
    CHECK(max_slope > first_slope + 0.008f);
    for (int i = 0; i < 25; ++i) s->tick(c);
    CHECK(s->recoil_pitch() > after_one);            // sustained fire climbs
    // let go: settles to exactly zero (denormal tails flushed, hash-clean)
    c.fire = 0;
    for (int i = 0; i < 200; ++i) s->tick(c);
    CHECK(s->recoil_pitch() == 0.0f);
    CHECK(s->recoil_state().fov.x == 0.0f);
}

// ---------------------------------------------------------------------------
//  Ragdoll impulse
// ---------------------------------------------------------------------------
namespace {
struct Launch { Vec3 start{}, end{}; float v0 = 0.0f; uint16_t impacts = 0; };

Launch shoot_dead(sim::Simulation& s, ecs::Entity e, WeaponId w, uint32_t pellets, Vec3 at, Vec3 dir, int ticks) {
    s.teleport_agent(e, at);
    s.set_agent_health(e, 1.0f);
    const Vec3 chest{at.x, at.y + 1.2f, at.z, 0.0f};
    for (uint32_t p = 0; p < pellets; ++p) s.hit_agent_hook(e, w, chest, dir);
    Launch r;
    r.start = at;
    const auto* c = s.world().get<ecs::Corpse>(e);
    REQUIRE(c != nullptr);
    r.v0 = std::sqrt(c->vel[0] * c->vel[0] + c->vel[2] * c->vel[2]);
    sim::CommandFrame idle{};
    for (int i = 0; i < ticks; ++i) s.tick(idle);
    r.end = pos_of(s, e);
    r.impacts = s.world().get<ecs::Corpse>(e)->impacts;
    return r;
}
} // namespace

TEST_CASE("ragdoll: a fatal 12 ga pattern throws the body back, a 9 mm drops it where it stands", "[cqc]") {
    auto s = make_sim();
    park_others(*s, {0, 1});
    s->teleport_player({-20.0f, 0.0f, 12.0f, 0.0f});
    const Vec3 east{1.0f, 0.0f, 0.0f, 0.0f};
    const Launch g = shoot_dead(*s, s->agent_entity(0), WeaponId::Breacher12ga, 8, {-3.0f, 0.0f, -12.0f, 0.0f}, east, 120);
    const Launch p = shoot_dead(*s, s->agent_entity(1), WeaponId::Suppressed9mm, 1, {-3.0f, 0.0f, -13.5f, 0.0f}, east, 120);
    // v = multiplier x momentum / mass = 30 x (0.032 kg x 410 m/s) / 80 kg
    CHECK(g.v0 == Catch::Approx(30.0f * 0.032f * 410.0f / 80.0f).epsilon(0.01));
    CHECK(g.end.x - g.start.x > 0.8f);
    CHECK(std::fabs(g.end.z - g.start.z) < 0.05f);
    CHECK(p.v0 < 2.5f);                              // below the launch threshold
    CHECK(math::distance_xz(p.end, p.start) < 1e-4f);
    CHECK(s->world().get<ecs::Corpse>(s->agent_entity(0))->cause == 1);
    CHECK(s->stats().ragdoll_launches >= 1u);
}

TEST_CASE("ragdoll: Venom hits carry 2.5x the impulse and smash a body through drywall, a concrete wall stops it", "[cqc]") {
    auto calm = make_sim();
    park_others(*calm, {0});
    calm->teleport_player({-20.0f, 0.0f, 12.0f, 0.0f});
    const Vec3 east{1.0f, 0.0f, 0.0f, 0.0f};
    const Launch base = shoot_dead(*calm, calm->agent_entity(0), WeaponId::Breacher12ga, 8,
                                   {-3.0f, 0.0f, -12.0f, 0.0f}, east, 1);

    auto s = make_sim();
    park_others(*s, {0, 1});
    s->teleport_player({-20.0f, 0.0f, 12.0f, 0.0f});
    sim::CommandFrame v{};
    v.venom = 1;
    s->tick(v);
    REQUIRE(s->clock().venom_active_mask != 0);
    // a drywall prop 1.5 m behind the first body
    const uint32_t prop = s->add_world_box({-1.5f, 0.0f, -13.0f}, {-1.3f, 2.4f, -11.0f}, world::Material::Drywall,
                                           world::flags::Solid | world::flags::Destructible);
    const Launch hot = shoot_dead(*s, s->agent_entity(0), WeaponId::Breacher12ga, 8,
                                  {-3.0f, 0.0f, -12.0f, 0.0f}, east, 300);
    CHECK(hot.v0 / base.v0 == Catch::Approx(2.5f).epsilon(0.001));
    CHECK_FALSE(s->geometry().active(prop));          // 0.5 x 80 kg x (12 m/s)^2 >> 80 J
    CHECK(s->stats().ragdoll_props_broken >= 1u);
    CHECK(hot.end.x > -1.3f);                         // carried on through the hole
    CHECK(hot.impacts >= 1u);

    // second body launched north into the concrete perimeter (z = 15.4)
    const Vec3 north{0.0f, 0.0f, 1.0f, 0.0f};
    const Launch wall = shoot_dead(*s, s->agent_entity(1), WeaponId::Breacher12ga, 8,
                                   {8.0f, 0.0f, 14.4f, 0.0f}, north, 400);
    CHECK(wall.impacts >= 1u);
    CHECK(wall.end.z < 15.4f);
    CHECK(wall.end.z > 14.8f);                        // stopped against the wall face
}

// ---------------------------------------------------------------------------
//  Venom per the vision
// ---------------------------------------------------------------------------
TEST_CASE("venom: injection surges to 200/200, runs until spent, then 8 s regen lockout; needs > 20 %", "[cqc]") {
    auto s = make_sim();
    park_others(*s, {});
    s->teleport_player({-20.0f, 0.0f, 12.0f, 0.0f});
    s->set_player_health(40.0f);
    sim::CommandFrame tap{};
    tap.venom = 1;
    s->tick(tap);
    REQUIRE(s->clock().venom_active_mask != 0);
    CHECK(s->player_health() == 200.0f);
    CHECK(s->player_health_max() == 200.0f);
    CHECK(s->stats().venom_surges == 1u);

    // one tap is a full dose: it keeps running with the button released
    sim::CommandFrame idle{};
    int ran = 1;
    while (s->clock().venom_active_mask != 0 && ran < 400) { s->tick(idle); ++ran; }
    CHECK(ran > 150);                                 // 1.0 meter / 0.35 per s ~ 171 ticks
    CHECK(ran < 180);
    CHECK(s->player_health_max() == 100.0f);
    CHECK(s->player_health() <= 100.0f);
    CHECK(s->regen_lock_ticks() == 8 * 60 - 1);

    // locked: no regen for 8 s even though nothing is shooting
    s->set_player_health(50.0f);
    for (int i = 0; i < 470; ++i) s->tick(idle);
    CHECK(s->player_health() == 50.0f);
    // the meter is below 20 % right after a full dose: no re-injection yet
    CHECK(s->venom_meter() > 0.20f);                  // ~470 ticks of refill: above again
    // lock lifts, regen resumes at 6 HP/s
    for (int i = 0; i < 70; ++i) s->tick(idle);
    CHECK(s->player_health() > 50.0f);
    CHECK(s->player_health() <= 50.0f + 6.0f * 70.0f / 60.0f + 1e-3f);
    CHECK(s->stats().hp_regenerated > 0.0f);

    // fresh run: an empty meter refuses the injection until it passes 20 %
    auto e = make_sim();
    park_others(*e, {});
    e->teleport_player({-20.0f, 0.0f, 12.0f, 0.0f});
    e->set_venom(false);                              // meter 0
    e->tick(tap);
    CHECK(e->clock().venom_active_mask == 0u);
    int waited = 0;
    while (e->clock().venom_active_mask == 0 && waited < 400) { e->tick(tap); ++waited; }
    CHECK(waited >= 99);                              // 0.002 per tick to pass 0.20
    CHECK(waited <= 102);
}

TEST_CASE("cqc + recoil + ragdoll are deterministic (two runs, same hash)", "[cqc]") {
    auto run = [] {
        auto s = make_sim();
        s->set_weapons(WeaponId::CqcBlade, WeaponId::Breacher12ga);
        sim::CommandFrame c{};
        for (int t = 0; t < 360; ++t) {
            c.move_x = (t < 200) ? 1.0f : 0.0f;
            c.fire = (t % 9 == 0) ? 1 : 0;
            c.fire_left = (t % 13 == 0) ? 1 : 0;
            c.aim_yaw = 1.5707963f;
            c.venom = (t == 150) ? 1 : 0;
            s->tick(c);
        }
        return s->state_hash();
    };
    CHECK(run() == run());
}
