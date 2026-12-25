// ===========================================================================
//  tests/test_systems.cpp - movement, navmesh, destruction, AI, mission, sim
// ===========================================================================
#include <catch_amalgamated.hpp>

#include <cstring>
#include <limits>
#include <memory>
#include <vector>

#include "physics/movement.hpp"
#include "nav/navmesh.hpp"
#include "destruction/structural_graph.hpp"
#include "ai/concept_brain.hpp"
#include "ai/agent_ai.hpp"
#include "mission/mission_runtime.hpp"
#include "sim/simulation.hpp"

using namespace gridfall;
using math::Vec3;

namespace {

constexpr const char* kCfg     = "content/data/gameplay.cfg";
constexpr const char* kMission = "content/missions/bin/m1_rainline_infiltration.gmb";

// A minimal arena: flat ground, optional wall, one nav grid, one agent world.
struct TestArena {
    world::GeometryWorld geo;
    nav::NavGrid nav;
    ecs::World world;
    ai::ConceptBrain brain;
    std::vector<ai::AgentScratch> scratch;
    ecs::Entity agent = ecs::kNullEntity;

    explicit TestArena(bool with_wall = false, ai::Role role = ai::Role::Guard) {
        geo.add_box({-30.0f, -1.0f, -30.0f}, {30.0f, 0.0f, 30.0f}, world::Material::Bedrock, world::flags::Solid);
        if (with_wall) {
            geo.add_box({-6.0f, 0.0f, 4.0f}, {6.0f, 3.0f, 4.6f}, world::Material::Concrete, world::flags::Solid);
        }
        nav::NavConfig cfg;
        cfg.cell_m = 0.5f;
        cfg.tile_m = 8.0f;
        cfg.agent_radius = 0.45f;
        cfg.agent_height = 1.75f;
        cfg.step_height = 0.42f;
        nav.init(-30.0f, 30.0f, -30.0f, 30.0f, cfg);
        nav.rasterize_all(geo, 6.0f);

        scratch.assign(ecs::kMaxEntities, ai::AgentScratch{});
        brain.load("content/data/ai_concepts.weights");
        brain.set_identity_steering();

        agent = world.create();
        ecs::Transform t{};
        t.pos[0] = 0.0f; t.pos[1] = 0.0f; t.pos[2] = 0.0f;
        t.scale[0] = t.scale[1] = t.scale[2] = 1.0f;
        world.add<ecs::Transform>(agent, t);
        world.add<ecs::Velocity>(agent, ecs::Velocity{});
        ecs::Health h{};
        h.current = 100.0f; h.max = 100.0f; h.team = 1;
        world.add<ecs::Health>(agent, h);
        ecs::Perception per{};
        per.state = ai::aistate::Normal;
        per.radio_operator = (role == ai::Role::RadioOperator) ? 1 : 0;
        world.add<ecs::Perception>(agent, per);
        ecs::AgentState st{};
        st.role = static_cast<uint8_t>(role);
        st.squad = 1;
        world.add<ecs::AgentState>(agent, st);
        scratch[agent.index].patrol_count = 0;
    }

    ai::AiOutcome step(Vec3 player, float light, bool crouch, float speed, uint64_t tick,
                       const float* steer_mul = nullptr) {
        ai::AiContext ctx{};
        ctx.geo = &geo;
        ctx.nav = &nav;
        ctx.player_pos = player;
        ctx.player_light = light;
        ctx.player_crouched = crouch;
        ctx.player_speed = speed;
        ctx.tick = tick;
        ctx.world_dt = 1.0f / 60.0f;
        static float add[ai::kConceptCount] = {};
        static float mul[ai::kConceptCount];
        for (uint32_t i = 0; i < ai::kConceptCount; ++i) mul[i] = 1.0f;
        if (steer_mul) {
            for (uint32_t i = 0; i < ai::kConceptCount; ++i) mul[i] = steer_mul[i];
            ctx.global_steer_add = add;
            ctx.global_steer_mul = mul;
        }
        return ai::AgentAi::update(world, brain, ctx, scratch.data(), 1, belief);
    }
    ai::BeliefGrid* belief = nullptr;        // optional: the Grid's belief map listens in

    [[nodiscard]] ecs::Perception* perception() { return world.get<ecs::Perception>(agent); }
    [[nodiscard]] Vec3 agent_pos() const {
        const auto* t = world.get<ecs::Transform>(agent);
        return {t->pos[0], t->pos[1], t->pos[2], 0.0f};
    }
};

} // namespace

// ===========================================================================
//  MOVEMENT (dossier 7.7 / 8.2)
// ===========================================================================
TEST_CASE("swept capsule climbs a 4.2 m staircase", "[physics][movement]") {
    world::GeometryWorld w;
    w.add_box({-30, -1, -30}, {30, 0, 30}, world::Material::Bedrock, world::flags::Solid);
    for (int i = 0; i < 10; ++i) {
        w.add_box({i * 0.6f, 0.0f, -2.0f}, {(i + 1) * 0.6f, 0.42f * (i + 1), 2.0f},
                  world::Material::Concrete, world::flags::Solid);
    }
    w.add_box({6.0f, 0.0f, -4.0f}, {14.0f, 4.2f, 4.0f}, world::Material::Concrete, world::flags::Solid);

    Vec3 feet{-2.0f, 0.0f, 0.0f, 0.0f};
    physics::MoveParams p;
    p.step_height = 0.42f;
    bool always_grounded = true;
    for (int t = 0; t < 180; ++t) {
        const physics::MoveResult r = physics::CapsuleMover::move(w, feet, {4.4f / 60.0f, -0.02f, 0.0f, 0.0f}, p);
        if (!r.ground.contact) always_grounded = false;
    }
    REQUIRE(always_grounded);
    REQUIRE(feet.x > 7.0f);
    REQUIRE(feet.y == Catch::Approx(4.2f).margin(0.01));
}

TEST_CASE("capsule cannot walk through a wall and reports GroundState", "[physics][movement]") {
    world::GeometryWorld w;
    w.add_box({-30, -1, -30}, {30, 0, 30}, world::Material::Bedrock, world::flags::Solid);
    w.add_box({2.0f, 0.0f, -5.0f}, {2.5f, 3.0f, 5.0f}, world::Material::Concrete, world::flags::Solid);
    Vec3 feet{0.0f, 0.0f, 0.0f, 0.0f};
    physics::MoveParams p;
    bool hit = false;
    for (int t = 0; t < 120; ++t) {
        const auto r = physics::CapsuleMover::move(w, feet, {4.4f / 60.0f, -0.02f, 0.0f, 0.0f}, p);
        if (r.wall_hit) hit = true;
        REQUIRE(r.ground.contact);
        REQUIRE(r.ground.box != world::kNoBox);      // explicit ground identity
    }
    REQUIRE(hit);
    REQUIRE(feet.x < 2.0f);                           // never penetrated the wall
    REQUIRE(feet.x > 1.5f);
}

TEST_CASE("capsule falls off a ledge and loses ground contact", "[physics][movement]") {
    world::GeometryWorld w;
    w.add_box({-30, -1, -30}, {30, 0, 30}, world::Material::Bedrock, world::flags::Solid);
    w.add_box({-30, 0, -30}, {1.0f, 3.0f, 30}, world::Material::Concrete, world::flags::Solid);
    Vec3 feet{0.0f, 3.0f, 0.0f, 0.0f};
    physics::MoveParams p;
    bool left_ground = false;
    for (int t = 0; t < 200; ++t) {
        const auto r = physics::CapsuleMover::move(w, feet, {3.0f / 60.0f, -0.25f, 0.0f, 0.0f}, p);
        if (!r.ground.contact) left_ground = true;
    }
    REQUIRE(left_ground);
    REQUIRE(feet.x > 1.5f);
    REQUIRE(feet.y == Catch::Approx(0.0f).margin(0.05));   // landed on the lower floor
}

// ===========================================================================
//  NAVIGATION (dossier 8.3)
// ===========================================================================
TEST_CASE("A* routes around a wall instead of through it", "[nav]") {
    TestArena arena(true);
    const nav::PathResult direct = arena.nav.find_path(0, {0, 0, 0}, {0, 0, 12});
    REQUIRE(direct.status == nav::PathStatus::Found);
    REQUIRE(direct.count >= 2);

    // straight-line distance is 12 m; any sane path around a 12 m wall is longer
    float length = 0.0f;
    for (uint32_t i = 1; i < direct.count; ++i) {
        length += math::distance_xz(direct.points[i - 1], direct.points[i]);
    }
    REQUIRE(length > 12.0f);
    // and every waypoint is on walkable, connected ground
    for (uint32_t i = 0; i < direct.count; ++i) {
        REQUIRE(arena.nav.walkable(arena.nav.cell_i(direct.points[i].x), arena.nav.cell_j(direct.points[i].z)));
    }
    REQUIRE(arena.nav.floor_at(direct.points[direct.count - 1]) == Catch::Approx(0.0f));
}

TEST_CASE("navmesh floor heights let agents use stairs", "[nav]") {
    world::GeometryWorld w;
    w.add_box({-30, -1, -30}, {30, 0, 30}, world::Material::Bedrock, world::flags::Solid);
    for (int i = 0; i < 10; ++i) {
        w.add_box({0.0f + i * 0.6f, 0.0f, -1.5f}, {0.6f + i * 0.6f, 0.42f * (i + 1), 1.5f},
                  world::Material::Concrete, world::flags::Solid);
    }
    w.add_box({6.0f, 0.0f, -3.0f}, {14.0f, 4.2f, 3.0f}, world::Material::Concrete, world::flags::Solid);
    nav::NavGrid nav;
    nav::NavConfig cfg;
    cfg.cell_m = 0.5f;
    cfg.agent_radius = 0.45f;
    nav.init(-10.0f, 16.0f, -8.0f, 8.0f, cfg);
    nav.rasterize_all(w, 6.0f);

    const nav::PathResult r = nav.find_path(0, {-3.0f, 0.0f, 0.0f}, {9.0f, 4.2f, 0.0f});
    REQUIRE(r.status == nav::PathStatus::Found);
    REQUIRE(nav.floor_at({9.0f, 0.0f, 0.0f}) == Catch::Approx(4.2f).margin(0.01));
}

TEST_CASE("100 agents path across the district without getting stuck", "[nav][integration]") {
    // Rainline-like arena: 48 x 32 m with pillars and a wall segment.
    world::GeometryWorld w;
    w.add_box({-24, -1, -16}, {24, 0, 16}, world::Material::Bedrock, world::flags::Solid);
    for (int i = 0; i < 6; ++i) {
        w.add_box({-10.0f + i * 3.0f, 0.0f, 6.0f}, {-9.2f + i * 3.0f, 3.0f, 6.8f},
                  world::Material::Concrete, world::flags::Solid);
    }
    w.add_box({4.0f, 0.0f, -12.0f}, {20.0f, 3.0f, -11.0f}, world::Material::Concrete, world::flags::Solid);

    nav::NavGrid nav;
    nav::NavConfig cfg;
    cfg.cell_m = 0.5f;
    cfg.agent_radius = 0.45f;
    cfg.step_height = 0.42f;
    nav.init(-24.0f, 24.0f, -16.0f, 16.0f, cfg);
    nav.rasterize_all(w, 6.0f);

    constexpr int kAgents = 100;
    core::Pcg32 rng = core::make_stream(7, core::RngSystem::AiJitter, 0);
    std::vector<Vec3> pos(kAgents), goal(kAgents);
    std::vector<nav::PathResult> paths(kAgents);
    int spawned = 0;
    while (spawned < kAgents) {
        const float x = rng.next_range(-22.0f, 22.0f);
        const float z = rng.next_range(-14.0f, 14.0f);
        const int i = nav.cell_i(x), j = nav.cell_j(z);
        if (!nav.walkable(i, j)) continue;
        pos[spawned] = {x, 0.0f, z, 0.0f};
        // ~40 m away, guaranteed walkable
        goal[spawned] = {-x, 0.0f, -z, 0.0f};
        const int gi = nav.cell_i(goal[spawned].x), gj = nav.cell_j(goal[spawned].z);
        if (!nav.walkable(gi, gj)) continue;
        paths[spawned] = nav.find_path(static_cast<uint32_t>(spawned), pos[spawned], goal[spawned], 0);
        if (paths[spawned].status != nav::PathStatus::Found) continue;
        ++spawned;
    }
    REQUIRE(spawned == kAgents);

    physics::MoveParams mp;
    std::vector<uint32_t> cursor(kAgents, 0);
    std::vector<uint32_t> arrived(kAgents, 0);
    std::vector<float> stuck(kAgents, 0.0f);
    std::vector<float> worst_stuck(kAgents, 0.0f);

    for (int t = 0; t < 1800; ++t) {           // 30 s of simulation
        for (int a = 0; a < kAgents; ++a) {
            if (arrived[a]) continue;
            const auto& path = paths[a];
            while (cursor[a] < path.count && math::distance_xz(pos[a], path.points[cursor[a]]) < 0.6f) ++cursor[a];
            if (cursor[a] >= path.count) { arrived[a] = 1; continue; }
            const Vec3 dir = math::normalize_xz(path.points[cursor[a]] - pos[a]);
            const Vec3 before = pos[a];
            physics::CapsuleMover::move(w, pos[a], {dir.x * 3.4f / 60.0f, -0.05f, dir.z * 3.4f / 60.0f, 0.0f}, mp);
            if (math::distance_xz(before, pos[a]) < 0.002f) {
                stuck[a] += 1.0f / 60.0f;
                worst_stuck[a] = std::max(worst_stuck[a], stuck[a]);
            } else {
                stuck[a] = 0.0f;
            }
        }
    }

    int reached = 0;
    int pathologically_stuck = 0;
    for (int a = 0; a < kAgents; ++a) {
        if (arrived[a]) ++reached;
        if (worst_stuck[a] > 5.0f) ++pathologically_stuck;
    }
    INFO("reached=" << reached << " worst_stuck_agents=" << pathologically_stuck);
    REQUIRE(pathologically_stuck == 0);              // criterion S3: nothing stuck > 5 s
    REQUIRE(reached >= 97);                           // all but a few pathological diagonal cases
}

TEST_CASE("destroying a wall invalidates only the affected navmesh tiles", "[nav][destruction]") {
    TestArena arena(true);
    const uint32_t before = arena.nav.walkable_count();
    // wall at z=4..4.6 spans 12 m -> removes cells, then removed => restored
    arena.geo.set_active(1, false);                   // wall box id 1
    const uint32_t marked = arena.nav.invalidate_rect(-6.0f, 6.0f, 3.0f, 5.6f);
    REQUIRE(marked > 0);
    const uint32_t rebuilt = arena.nav.rebuild_dirty(arena.geo, 6.0f);
    REQUIRE(rebuilt > 0);
    REQUIRE(rebuilt < static_cast<uint32_t>(arena.nav.cols() * arena.nav.rows()));   // partial, not a full rebuild
    REQUIRE(arena.nav.walkable_count() > before);
    REQUIRE(arena.nav.find_path(0, {0, 0, 0}, {0, 0, 8}).count <= 3);                 // now a straight shot
}

// ===========================================================================
//  DESTRUCTION (dossier 6.7 / 8.4)
// ===========================================================================
TEST_CASE("structural failure cascades load and emits every world consequence", "[destruction]") {
    world::GeometryWorld w;
    w.add_box({-1, -1, -1}, {1, 0, 1}, world::Material::Bedrock, world::flags::Solid);
    const uint32_t parent_box = w.add_box({0, 0, 0}, {1, 3.5f, 1}, world::Material::Concrete,
                                          world::flags::Solid | world::flags::Destructible);
    const uint32_t child_box = w.add_box({2, 0, 0}, {3, 3.5f, 1}, world::Material::Concrete,
                                         world::flags::Solid | world::flags::Destructible);

    destruction::StructuralGraph g;
    // child (braced column) is supported by parent (primary column)
    const uint32_t child = g.add_member(w, child_box, 900.0f, 0, 1.5f);
    const uint32_t parent = g.add_member(w, parent_box, 900.0f, 0, 1.5f);
    REQUIRE(g.link(child, parent));

    std::vector<destruction::DestructEvent> events;
    REQUIRE(g.apply_energy(w, parent, 1000.0f, events));
    REQUIRE(g.member(parent).state == destruction::MemberState::Destroyed);
    REQUIRE_FALSE(w.active(parent_box));                     // collision box removed

    // every consequence of the failure, in the same tick
    auto has = [&](destruction::EventKind k) {
        for (const auto& e : events) if (e.kind == k) return true;
        return false;
    };
    REQUIRE(has(destruction::EventKind::NavmeshInvalidate));
    REQUIRE(has(destruction::EventKind::OcclusionInvalidate));
    REQUIRE(has(destruction::EventKind::LightProbeInvalidate));
    REQUIRE(has(destruction::EventKind::AcousticPortalOpen));
    REQUIRE(has(destruction::EventKind::CoverCreated));
    REQUIRE(has(destruction::EventKind::EvidenceCreated));

    // the unsupported child is overloaded -> cracking with a 1-3 s warning window
    REQUIRE(g.member(child).load > g.member(child).capacity);
    REQUIRE(g.member(child).state == destruction::MemberState::Cracking);
    REQUIRE(g.member(child).crack_ticks >= 60);
    REQUIRE(g.member(child).crack_ticks <= 180);

    // the warning window really is 1-3 seconds before it fails
    int ticks = 0;
    while (g.member(child).state == destruction::MemberState::Cracking && ticks < 400) {
        g.tick(w, events);
        ++ticks;
    }
    REQUIRE(g.member(child).state == destruction::MemberState::Destroyed);
    REQUIRE_FALSE(w.active(child_box));
    REQUIRE(ticks >= 59);
    REQUIRE(ticks <= 181);
}

// ===========================================================================
//  AI (dossier 6.4 / 8.3)
// ===========================================================================
TEST_CASE("concept brain selects RADIO_CALL and steering can ablate it", "[ai]") {
    ai::ConceptBrain brain;
    REQUIRE(brain.load("content/data/ai_concepts.weights"));
    brain.set_identity_steering();
    float sensors[ai::kSensorCount] = {};
    sensors[ai::S_SIGHT_CONF]  = 1.0f;
    sensors[ai::S_IS_RADIO_OP] = 1.0f;
    sensors[ai::S_DISTANCE]    = 0.25f;

    float acts[ai::kConceptCount];
    const uint32_t c1 = brain.evaluate(sensors, acts);
    REQUIRE(c1 == ai::C_RADIO_CALL);
    REQUIRE(acts[ai::C_RADIO_CALL] > 0.0f);

    // activation steering: an EMP jammer clamps the concept to zero
    brain.steer_mul[ai::C_RADIO_CALL] = 0.0f;
    const uint32_t c2 = brain.evaluate(sensors, acts);
    REQUIRE(c2 != ai::C_RADIO_CALL);
    REQUIRE(acts[ai::C_RADIO_CALL] == Catch::Approx(0.0f));
}

TEST_CASE("perception is blocked by geometry and needs light and motion", "[ai][perception]") {
    SECTION("wall blocks sight entirely") {
        TestArena arena(true);
        for (int t = 0; t < 120; ++t) arena.step({0.0f, 0.0f, 10.0f, 0.0f}, 1.0f, false, 7.0f, static_cast<uint64_t>(t));
        REQUIRE(arena.perception()->suspicion < 0.05f);
        REQUIRE(arena.perception()->state == ai::aistate::Normal);
    }
    SECTION("clear line of sight with light and sprinting escalates to Alert") {
        TestArena arena(false);
        bool alerted = false;
        for (int t = 0; t < 120 && !alerted; ++t) {
            arena.step({0.0f, 0.0f, 8.0f, 0.0f}, 1.0f, false, 7.0f, static_cast<uint64_t>(t));
            if (arena.perception()->state == ai::aistate::Alert) alerted = true;
        }
        REQUIRE(alerted);
    }
    SECTION("crouching in the dark at range is much slower than sprinting up close") {
        TestArena dark(false), bright(false);
        for (int t = 0; t < 30; ++t) {
            dark.step({0.0f, 0.0f, 20.0f, 0.0f}, 0.05f, true, 0.0f, static_cast<uint64_t>(t));
            bright.step({0.0f, 0.0f, 6.0f, 0.0f}, 1.0f, false, 7.0f, static_cast<uint64_t>(t));
        }
        REQUIRE(bright.perception()->suspicion > dark.perception()->suspicion * 4.0f);
        REQUIRE(bright.perception()->suspicion > 0.5f);
    }
}

TEST_CASE("radio call is an interruptible 90-tick window", "[ai][radio]") {
    SECTION("completes after exactly 90 ticks and raises the alarm") {
        TestArena arena(false, ai::Role::RadioOperator);
        int start_tick = -1;
        int complete_tick = -1;
        for (int t = 0; t < 400 && complete_tick < 0; ++t) {
            const auto out = arena.step({0.0f, 0.0f, 6.0f, 0.0f}, 1.0f, false, 0.0f, static_cast<uint64_t>(t));
            if (start_tick < 0 && arena.perception()->radio_timer_ticks > 0) start_tick = t;
            if (out.radio_completions > 0) complete_tick = t;
        }
        REQUIRE(start_tick >= 0);
        REQUIRE(complete_tick >= 0);
        REQUIRE(complete_tick - start_tick == 90);
    }
    SECTION("silencing the operator inside the window prevents the alarm") {
        TestArena arena(false, ai::Role::RadioOperator);
        int interrupts = 0;
        int completions = 0;
        for (int t = 0; t < 400; ++t) {
            auto out = arena.step({0.0f, 0.0f, 6.0f, 0.0f}, 1.0f, false, 0.0f, static_cast<uint64_t>(t));
            completions += static_cast<int>(out.radio_completions);
            // shoot the operator one tick before the call would finish
            if (arena.perception()->radio_timer_ticks == 1) {
                REQUIRE(ai::AgentAi::interrupt_radio(arena.world, arena.agent));
                ++interrupts;
                auto* hp = arena.world.get<ecs::Health>(arena.agent);
                hp->current = 0.0f;          // and the operator goes down
            }
        }
        REQUIRE(interrupts >= 1);
        REQUIRE(completions == 0);
    }
    SECTION("a non-radio-operator cannot raise the alarm") {
        TestArena arena(false, ai::Role::Guard);
        int completions = 0;
        for (int t = 0; t < 400; ++t) {
            completions += static_cast<int>(arena.step({0.0f, 0.0f, 6.0f, 0.0f}, 1.0f, false, 0.0f,
                                                       static_cast<uint64_t>(t)).radio_completions);
        }
        REQUIRE(completions == 0);
    }
}

TEST_CASE("a patrolling agent actually walks its route", "[ai][nav]") {
    TestArena arena(false);
    arena.scratch[arena.agent.index].patrol[0] = {0.0f, 0.0f, 10.0f, 0.0f};
    arena.scratch[arena.agent.index].patrol[1] = {0.0f, 0.0f, 0.0f, 0.0f};
    arena.scratch[arena.agent.index].patrol_count = 2;
    const Vec3 start = arena.agent_pos();
    for (int t = 0; t < 400; ++t) arena.step({0.0f, 0.0f, 60.0f, 0.0f}, 0.2f, true, 0.0f, static_cast<uint64_t>(t));
    REQUIRE(math::distance_xz(start, arena.agent_pos()) > 3.0f);
}

// A string-pulled path can have up to 64 corners (nav::PathResult::points),
// the agent keeps 16 (AgentScratch::path). A serpentine of ten walls gives
// about 20: the agent must keep the first 16 and re-plan, not write past
// path[] into path_count (which then indexed path[] far out of bounds). The
// cut path's last corner is not the goal, so it must not count as "the goal
// moved" either: that re-planned on every tick and left the agent pacing at
// the first wall's end.
TEST_CASE("a path longer than the agent's 16 waypoints is cut, not written past the array", "[ai][nav]") {
    TestArena arena(false);
    for (int k = 0; k < 10; ++k) {
        const float z = -24.0f + 5.2f * static_cast<float>(k);
        const float x0 = (k % 2 == 0) ? -30.0f : -25.0f, x1 = (k % 2 == 0) ? 25.0f : 30.0f;
        arena.geo.add_box({x0, 0.0f, z}, {x1, 3.0f, z + 0.6f}, world::Material::Concrete, world::flags::Solid);
    }
    arena.nav.rasterize_all(arena.geo, 6.0f);
    const Vec3 from{0.0f, 0.0f, -28.0f, 0.0f}, to{0.0f, 0.0f, 28.0f, 0.0f};
    REQUIRE(arena.nav.find_path(arena.agent.index, from, to).count > 16u);    // the case really arises here
    auto* tf = arena.world.get<ecs::Transform>(arena.agent);
    tf->pos[0] = from.x; tf->pos[1] = from.y; tf->pos[2] = from.z;
    ai::AgentScratch& sc = arena.scratch[arena.agent.index];
    sc.last_pos = from;
    sc.patrol[0] = to;
    sc.patrol_count = 1;
    uint32_t requests = 0;
    for (int t = 0; t < 1200; ++t) {
        requests += arena.step({29.0f, 0.0f, 29.0f, 0.0f}, 0.0f, true, 0.0f, static_cast<uint64_t>(t)).path_requests;
        REQUIRE(sc.path_count <= 16u);
        REQUIRE((sc.path_count == 0u || sc.path_cursor <= sc.path_count));   // stuck recovery zeroes the count only
        REQUIRE(sc.patrol_count == 1u);                // the fields next door are untouched
        REQUIRE(sc.patrol[0].z == to.z);
    }
    CHECK(requests <= 60u);                            // the 30-tick timer and path ends, not every tick (1200)
    REQUIRE(arena.agent_pos().z > -23.4f);             // round the first wall and into the second lane
}

// The cap must not cost a route that fits: a complete 16-point route fills
// path[] exactly but is not marked as cut, so it still re-plans on the tick
// its goal moves, as it did before the cap.
TEST_CASE("a complete 16-point route still re-plans on the tick its goal moves", "[ai][nav]") {
    TestArena arena(false);
    for (int k = 0; k < 6; ++k) {
        const float z = -24.0f + (52.0f / 6.0f) * static_cast<float>(k);
        const float x0 = (k % 2 == 0) ? -30.0f : -25.0f, x1 = (k % 2 == 0) ? 25.0f : 30.0f;
        arena.geo.add_box({x0, 0.0f, z}, {x1, 3.0f, z + 0.6f}, world::Material::Concrete, world::flags::Solid);
    }
    arena.nav.rasterize_all(arena.geo, 6.0f);
    const Vec3 from{0.0f, 0.0f, -28.0f, 0.0f}, to{0.0f, 0.0f, 28.0f, 0.0f};
    REQUIRE(arena.nav.find_path(arena.agent.index, from, to).count == 16u);   // exactly fills path[]
    auto* tf = arena.world.get<ecs::Transform>(arena.agent);
    tf->pos[0] = from.x; tf->pos[1] = from.y; tf->pos[2] = from.z;
    ai::AgentScratch& sc = arena.scratch[arena.agent.index];
    sc.last_pos = from;
    sc.patrol[0] = to;
    sc.patrol_count = 1;
    REQUIRE(arena.step({29.0f, 0.0f, 29.0f, 0.0f}, 0.0f, true, 0.0f, 0u).path_requests == 1u);
    CHECK(sc.path_count == 16u);
    CHECK(sc.path_cut == 0u);                          // a route that fits, not a cut one
    for (uint64_t t = 1; t < 5; ++t)
        REQUIRE(arena.step({29.0f, 0.0f, 29.0f, 0.0f}, 0.0f, true, 0.0f, t).path_requests == 0u);
    sc.patrol[0] = Vec3{4.0f, 0.0f, 28.0f, 0.0f};      // the goal moves 4 m
    REQUIRE(arena.step({29.0f, 0.0f, 29.0f, 0.0f}, 0.0f, true, 0.0f, 5u).path_requests == 1u);
}

// ===========================================================================
//  MISSION DSL (dossier 6.11 / criterion S6)
// ===========================================================================
TEST_CASE("compiled mission bytecode drives the objective graph", "[mission]") {
    mission::MissionRuntime m;
    REQUIRE(m.load(kMission));
    REQUIRE(m.objectives().size() == 5);

    mission::MissionFacts f{};
    f.tick = 10;
    m.tick(f);                                        // nothing satisfied yet
    REQUIRE(m.done_count() == 0);

    // reach checkpoint 04
    f.in_volume = true;
    f.volume_id = m.index_of("checkpoint_04");
    m.tick(f);
    REQUIRE(m.done_count() == 1);

    // scan all four weak points
    f.in_volume = false;
    f.scanned = 4;
    f.scanned_all = true;
    m.tick(f);
    REQUIRE(m.done_count() == 2);

    // collapse two members -> unlocks extraction
    f.members_destroyed = 2;
    m.tick(f);
    REQUIRE(m.done_count() == 3);

    // silent-extraction branch fires on a radio interrupt
    f.radio_interrupted = 1;
    m.tick(f);
    REQUIRE(m.branches()[0].fired);

    // reach the extraction volume
    f.in_volume = true;
    f.volume_id = m.index_of("north_transit");
    m.tick(f);
    REQUIRE(m.completed());
    REQUIRE(m.reward_intel() == 250u);
}

// ===========================================================================
//  SIMULATION (dossier 8.5 / criteria S5, S8)
// ===========================================================================
TEST_CASE("simulation is deterministic and time-group driven", "[sim][determinism]") {
    core::Config cfg;
    REQUIRE(cfg.load(kCfg));

    auto run = [&](int ticks, bool venom) -> uint64_t {
        auto sim = std::make_unique<sim::Simulation>();
        REQUIRE(sim->init(cfg, kMission));
        sim->set_trace_enabled(false);
        sim::CommandFrame c{};
        c.move_x = 1.0f;
        c.venom = venom ? 1 : 0;
        for (int i = 0; i < ticks; ++i) sim->tick(c);
        return sim->state_hash();
    };

    REQUIRE(run(600, false) == run(600, false));
    REQUIRE(run(600, false) != run(600, true));   // venom changes the state, as it must

    auto sim = std::make_unique<sim::Simulation>();
    REQUIRE(sim->init(cfg, kMission));
    sim->set_trace_enabled(false);
    sim::CommandFrame c{};
    for (int i = 0; i < 1000; ++i) {
        c.venom = (i > 200 && i < 400) ? 1 : 0;
        sim->tick(c);
    }
    const auto& clock = sim->clock();
    REQUIRE(clock.tick == 1000u);
    REQUIRE(clock.sim_subticks == 0u);           // no fractional tick drift, ever
}

TEST_CASE("destruction re-opens navigation in the same tick", "[sim][destruction]") {
    core::Config cfg;
    REQUIRE(cfg.load(kCfg));
    auto sim = std::make_unique<sim::Simulation>();
    REQUIRE(sim->init(cfg, kMission));
    sim->set_trace_enabled(false);

    const uint32_t walkable_before = sim->navmesh().walkable_count();
    sim::CommandFrame c{};
    sim->tick(c);

    // blow up the drywall shortcut wall
    for (uint32_t m = 0; m < sim->graph().count(); ++m) {
        const auto& mem = sim->graph().member(m);
        const auto mn = sim->geometry().box_min(mem.box);
        if (sim->geometry().material(mem.box) == world::Material::Drywall && mn.x > 8.0f) {
            sim->damage_member(m, 500.0f);
            break;
        }
    }
    const uint32_t walkable_after = sim->navmesh().walkable_count();
    INFO("walkable " << walkable_before << " -> " << walkable_after);
    REQUIRE(walkable_after > walkable_before);                       // navmesh updated within the tick
    REQUIRE(sim->stats().nav_invalidations > 0);
    REQUIRE(sim->stats().nav_cells_rebuilt > 0);
    REQUIRE(sim->stats().light_probe_invalidations > 0);
    REQUIRE(sim->stats().acoustic_portals_opened > 0);
}

TEST_CASE("agents never leave walkable ground or sink through the world", "[sim][ai]") {
    core::Config cfg;
    REQUIRE(cfg.load(kCfg));
    auto sim = std::make_unique<sim::Simulation>();
    REQUIRE(sim->init(cfg, kMission));
    sim->set_trace_enabled(false);
    sim::CommandFrame c{};
    for (int t = 0; t < 900; ++t) {
        sim->tick(c);
        for (uint32_t a = 0; a < sim->agent_count(); ++a) {
            const Vec3 p = sim->agent_pos(a);
            REQUIRE(p.y >= -0.01f);
            // The real invariant: the agent's capsule never ends up inside solid
            // geometry. (A navmesh cell check is too coarse: 0.5 m quantisation
            // inflated by the agent radius disagrees with the exact position.)
            const auto& geo = sim->geometry();
            bool inside = false;
            geo.for_each_near(p.x, p.z, 0.40f, [&](uint32_t id) {
                if (inside || !geo.active(id)) return;
                if (!(geo.box_flags(id) & world::flags::Solid)) return;
                const auto mn = geo.box_min(id);
                const auto mx = geo.box_max(id);
                if (mx.y <= p.y + 0.02f) return;        // the floor we stand on
                if (mn.y >= p.y + 1.75f) return;        // above the head
                const float cx = std::min(std::max(p.x, mn.x), mx.x);
                const float cz = std::min(std::max(p.z, mn.z), mx.z);
                const float dx = p.x - cx, dz = p.z - cz;
                if (dx * dx + dz * dz < 0.38f * 0.38f * 0.90f) inside = true;
            });
            REQUIRE_FALSE(inside);
        }
    }
}


// ===========================================================================
//  Bayesian log-odds evaluator (ai/bayesian_ace_evaluator.hpp)
// ===========================================================================
TEST_CASE("belief kernel: Julian's sector 0 / sector 1 numbers, every path equals the scalar bits", "[belief]") {
    auto chunk = std::make_unique<ai::BayesianBeliefChunkSoA>();
    chunk->log_odds_prior[0] = ai::LOG_ODDS_SUSPICION_TRIGGER;
    chunk->log_likelihood_ev[0] = ai::LOG_LR_9_TO_1;
    chunk->alpha_trust_exp[0] = ai::evidence_tier::ALPHA_EMPIRICAL;
    chunk->log_odds_prior[1] = ai::LOG_ODDS_PRIOR_NEUTRAL;
    chunk->log_likelihood_ev[1] = ai::LOG_LR_9_TO_1;
    chunk->alpha_trust_exp[1] = ai::evidence_tier::ALPHA_ANECDOTAL;
    for (uint32_t i = 2; i < ai::kBeliefChunkCells; ++i) {
        chunk->log_odds_prior[i] = static_cast<float>(static_cast<int>(i) - 64) * 0.37f;
        chunk->log_likelihood_ev[i] = static_cast<float>(static_cast<int>(i % 9) - 4) * 0.81f;
        chunk->alpha_trust_exp[i] = (i % 3 == 0) ? 0.95f : ((i % 3 == 1) ? 0.5f : 0.1f);
        chunk->norm_bias_c[i] = (i % 5 == 0) ? -0.25f : 0.0f;
    }
    auto ref = std::make_unique<ai::BayesianBeliefChunkSoA>(*chunk);
    ai::update_bayesian_belief_chunk(*chunk);
    ai::update_bayesian_belief_chunk_scalar(*ref);
    CHECK(std::memcmp(chunk.get(), ref.get(), sizeof *ref) == 0);
    CHECK(chunk->log_odds_prior[0] == Catch::Approx(0.95f * (1.3862944f + 2.1972246f)));
    CHECK(chunk->threshold_passed[0] == 0xFFFFFFFFu);          // empirical sighting: ATU lock
    CHECK(chunk->log_odds_prior[1] == Catch::Approx(0.21972246f));
    CHECK(chunk->threshold_passed[1] == 0u);                   // anecdotal decoy: damped
    // the clamp keeps every belief inside [-10, 10], NaN included
    CHECK(ai::update_bayesian_log_odds_scalar(9.0f, 9.0f, 0.95f) == 10.0f);
    CHECK(ai::update_bayesian_log_odds_scalar(-9.0f, -9.0f, 0.95f) == -10.0f);
    CHECK(ai::update_bayesian_log_odds_scalar(std::numeric_limits<float>::quiet_NaN(), 1.0f, 0.95f) == -10.0f);
    // gang diversion steering: belief pulls the radio call up, decoy noise pushes it down, clamped to +-2.5
    CHECK(ai::compute_gang_diversion_steering_delta(4.0f, 0.0f) == Catch::Approx(1.0f));
    CHECK(ai::compute_gang_diversion_steering_delta(0.0f, 10.0f) == Catch::Approx(-1.0f));
    CHECK(ai::compute_gang_diversion_steering_delta(10.0f, -100.0f) == 2.5f);
}

TEST_CASE("belief grid: sightings lock, decoys stay damped, an agreeing tip never erases a lead", "[belief]") {
    ai::BeliefGrid g;
    g.init(-20.0f, 20.0f, -10.0f, 10.0f, ai::BeliefTuning{});
    REQUIRE(g.cells() > 0);
    REQUIRE(g.cells() <= ai::kBeliefMaxCells);
    // two full-confidence sightings in a row cross the ATU lock (P >= 0.95)
    g.observe(5.0f, 3.0f, ai::LOG_LR_9_TO_1, ai::EvidenceTier::Empirical);
    g.step(1);
    CHECK(g.log_odds_at(5.0f, 3.0f) < ai::LOG_ODDS_ATU_6STAR_LOCK);
    g.observe(5.0f, 3.0f, ai::LOG_LR_9_TO_1, ai::EvidenceTier::Empirical);
    g.step(1);
    const float locked = g.log_odds_at(5.0f, 3.0f);
    CHECK(locked >= ai::LOG_ODDS_ATU_6STAR_LOCK);
    ai::BeliefSummary s = g.summary(5.0f, 3.0f);
    CHECK(s.locked == 1);
    CHECK(s.top_count == 1);
    CHECK(s.kira == locked);
    // a gang decoy far away: one anecdotal report is 0.22 log-odds, nowhere near a patrol
    g.observe(-15.0f, -5.0f, ai::LOG_LR_9_TO_1, ai::EvidenceTier::Anecdotal);
    g.step(1);
    CHECK(g.log_odds_at(-15.0f, -5.0f) == Catch::Approx(0.1f * 2.1972246f).epsilon(1e-4));
    CHECK(g.log_odds_at(-15.0f, -5.0f) < ai::LOG_ODDS_SUSPICION_TRIGGER);
    // the same tip ON the confirmed lead adds a little; it must not cut it by 90 %
    const float before = g.log_odds_at(5.0f, 3.0f);
    g.observe(5.0f, 3.0f, ai::LOG_LR_9_TO_1, ai::EvidenceTier::Anecdotal);
    g.step(1);
    CHECK(g.log_odds_at(5.0f, 3.0f) > before);
}

TEST_CASE("belief grid: guards who see nothing clear a cell, old leads fade, a stopped Grid clock stops it", "[belief]") {
    ai::BeliefGrid g;
    g.init(0.0f, 30.0f, 0.0f, 30.0f, ai::BeliefTuning{});
    for (int k = 0; k < 4; ++k) { g.observe(10.0f, 10.0f, ai::LOG_LR_9_TO_1, ai::EvidenceTier::Empirical); g.step(1); }
    const float lead = g.log_odds_at(10.0f, 10.0f);
    REQUIRE(lead > 5.0f);
    // the lead fades with nobody looking: about 20 s of Grid time halves it
    g.step(1200);
    CHECK(g.log_odds_at(10.0f, 10.0f) == Catch::Approx(lead * 0.5f).epsilon(0.02));
    // a guard standing there who sees nothing drives it negative quickly
    for (int k = 0; k < 60; ++k) { g.observe(10.0f, 10.0f, g.tuning().lr_clear, ai::EvidenceTier::Empirical); g.step(1); }
    CHECK(g.log_odds_at(10.0f, 10.0f) < 0.0f);
    // Venom: zero Grid ticks this sim tick -> evidence waits, nothing is revised
    const uint64_t h = g.hash();
    g.observe(20.0f, 20.0f, ai::LOG_LR_9_TO_1, ai::EvidenceTier::Empirical, 0.2f);
    g.step(0);
    CHECK(g.hash() == h);
    g.step(1);
    CHECK(g.log_odds_at(20.0f, 20.0f) == Catch::Approx(0.95f * 2.1972246f * 0.2f).epsilon(1e-4));
    // positions off the map land on its edge, NaN included, never out of range
    CHECK(g.cell_of(-1.0e9f, 1.0e9f) < g.cells());
    CHECK(g.cell_of(std::numeric_limits<float>::quiet_NaN(), 5.0f) < g.cells());
    // a map too large for 4096 cells of 2 m grows its cells instead
    ai::BeliefGrid big;
    big.init(-500.0f, 500.0f, -500.0f, 500.0f, ai::BeliefTuning{});
    CHECK(big.cells() <= ai::kBeliefMaxCells);
    CHECK(big.cell_m() > 2.0f);
}

TEST_CASE("belief grid listens to the AI's sensor channels: a guard that sees Kira locks her cell", "[belief][ai]") {
    TestArena arena;
    ai::BeliefGrid g;
    g.init(-30.0f, 30.0f, -30.0f, 30.0f, ai::BeliefTuning{});
    arena.belief = &g;
    const Vec3 kira{0.0f, 0.0f, 6.0f, 0.0f};
    for (int t = 0; t < 30; ++t) {
        arena.step(kira, 1.0f, false, 4.0f, static_cast<uint64_t>(t));
        g.step(1);
    }
    CHECK(g.log_odds_at(kira.x, kira.z) >= ai::LOG_ODDS_ATU_6STAR_LOCK);
    const Vec3 me = arena.agent_pos();
    CHECK(g.log_odds_at(me.x, me.z) <= 0.0f);                 // where he stands, she is not
    // Kira far out of sight: the guard keeps clearing his own cell, her old cell only fades
    for (int t = 30; t < 90; ++t) {
        arena.step({0.0f, 0.0f, 60.0f, 0.0f}, 0.2f, true, 0.0f, static_cast<uint64_t>(t));
        g.step(1);
    }
    CHECK(g.log_odds_at(kira.x, kira.z) > ai::LOG_ODDS_SUSPICION_TRIGGER);
}

TEST_CASE("the simulation revises its belief map on the Grid's clock and never hashes it", "[belief][sim]") {
    core::Config cfg;
    REQUIRE(cfg.load(kCfg));
    auto a = std::make_unique<sim::Simulation>();
    auto b = std::make_unique<sim::Simulation>();
    REQUIRE(a->init(cfg, kMission));
    REQUIRE(b->init(cfg, kMission));
    a->set_trace_enabled(false);
    b->set_trace_enabled(false);
    sim::CommandFrame c{};
    for (int t = 0; t < 120; ++t) { a->tick(c); b->tick(c); }
    CHECK(a->belief().cells() > 0);
    CHECK(a->belief().summary(0.0f, 0.0f).updates == 120);    // one revision per Grid tick, no Venom
    CHECK(a->belief_hash() == b->belief_hash());
    // a tip moves the belief but not the game state
    const uint64_t state = b->state_hash();
    b->report_tip(3.0f, 2.0f);
    CHECK(b->state_hash() == state);
    a->tick(c); b->tick(c);
    CHECK(a->state_hash() == b->state_hash());
    CHECK(a->belief_hash() != b->belief_hash());
}
