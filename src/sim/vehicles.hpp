// ===========================================================================
//  sim/vehicles.hpp - deterministic SoA vehicle pool
//
//  Five classes (Interceptor, APC, Tank, Apache Gunship, Armored SUV) with:
//    * mount / dismount inside 4.0 m (data-driven, ordnance.cfg veh.mount_range_m),
//    * velocity integration + a spring-damper "suspension" that keeps the body on
//      the surface below it (the Apache instead holds a hover altitude),
//    * heavy cannon ordnance that routes straight through StructuralGraph, so a
//      tank shell demolishes a load-bearing column in ONE tick (dossier 6.7),
//    * hijack: a vehicle can be taken while the driver is dead or absent,
//    * an autopilot for Grid-crewed vehicles (WS-3 heat escalation): ground
//      vehicles steer toward a goal and stop; aircraft fly straight to it.
//
//  No wall clock, no RNG, dense iteration order: the same 60 Hz tick always
//  produces the same state.
// ===========================================================================
#pragma once

#include <array>
#include <cstdint>
#include <cmath>

#include "../core/config.hpp"
#include "../core/detmath.hpp"
#include "../core/simd_branchless.hpp"
#include "../world/geometry_world.hpp"
#include "../destruction/structural_graph.hpp"

namespace gridfall::vehicles {

using math::Vec3;

enum class VehicleType : uint8_t { Interceptor = 0, Apc = 1, Tank = 2, Apache = 3, ArmoredSuv = 4, Count = 5 };
inline constexpr uint32_t kVehicleTypes = 5;

// What a Grid crew is doing with the vehicle (0 = parked / player-usable).
enum class VehicleRole : uint8_t {
    None = 0,
    Qrf = 1,          // tier 2: interceptor rushing the breach team in
    Roadblock = 2,    // tier 3: armored SUV parked across an escape lane
    Recon = 3,        // tier 4: rotorcraft with searchlight + sniper
    Siege = 4,        // tier 5: APC with the 20 mm autocannon
    Gunship = 5,      // tier 6: gunship that inserts the kill-squad
};

inline constexpr uint32_t kMaxVehicles  = 16;
inline constexpr uint32_t kNoVehicle    = 0xFFFFFFFFu;
inline constexpr uint32_t kNoDriver     = 0xFFFFFFFFu;

inline constexpr const char* kVehicleNames[kVehicleTypes] = {"INTERCEPTOR", "APC", "TANK", "APACHE", "ARMORED SUV"};

// Rotor / turbine phase is derived from an integer subtick counter, never
// accumulated in float: one revolution per 15000 TG_WORLD subticks (0.25 s,
// ~25.1 rad/s), so an hour of hover lands on exactly the same bits.
inline constexpr uint32_t kRotorPeriodSubticks = 15000;
inline constexpr float    kRotorStep = detmath::kTwoPi / static_cast<float>(kRotorPeriodSubticks);
[[nodiscard]] inline float rotor_phase(uint32_t sub) noexcept {
    return static_cast<float>(sub % kRotorPeriodSubticks) * kRotorStep - detmath::kPi;
}

struct VehicleSpec {
    float max_speed = 30.0f;
    float accel = 12.0f;
    float health = 400.0f;
    float cannon_j = 1200.0f;
    float half_x = 1.1f;    // XZ half-extents used for body collision / blasts
    float half_z = 2.2f;
    float height = 1.6f;
    float hover_y = 0.0f;   // >0 = flight ceiling for the gunship
};

class VehicleTable {
public:
    bool load(const core::Config& cfg) noexcept {
        auto fill = [&](const char* key, VehicleSpec& s) {
            char k[64];
            auto g = [&](const char* f, float d) {
                std::snprintf(k, sizeof k, "veh.%s.%s", key, f);
                return cfg.f32(k, d);
            };
            s.max_speed = g("max_speed", s.max_speed);
            s.accel     = g("accel", s.accel);
            s.health    = g("health", s.health);
            s.cannon_j  = g("cannon_j", s.cannon_j);
        };
        fill("interceptor", spec_[0]);
        fill("apc", spec_[1]);
        fill("tank", spec_[2]);
        fill("apache", spec_[3]);
        fill("suv", spec_[4]);
        spec_[0].half_x = 1.0f;  spec_[0].half_z = 2.1f; spec_[0].height = 1.2f;
        spec_[1].half_x = 1.4f;  spec_[1].half_z = 3.1f; spec_[1].height = 2.1f;
        spec_[2].half_x = 1.7f;  spec_[2].half_z = 3.4f; spec_[2].height = 2.2f;
        spec_[3].half_x = 1.2f;  spec_[3].half_z = 3.0f; spec_[3].height = 1.5f;
        spec_[3].hover_y = 6.0f;                          // gunship flies
        spec_[4].half_x = 1.05f; spec_[4].half_z = 2.5f; spec_[4].height = 1.9f;
        mount_range_m_ = cfg.f32("veh.mount_range_m", 4.0f);
        cannon_cooldown_ = static_cast<int32_t>(cfg.f32("veh.cannon_cooldown_ticks", 54.0f));
        return true;
    }

    [[nodiscard]] const VehicleSpec& get(VehicleType t) const noexcept {
        const uint32_t i = static_cast<uint32_t>(t);
        return spec_[i < kVehicleTypes ? i : 0];
    }
    [[nodiscard]] float mount_range() const noexcept { return mount_range_m_; }
    [[nodiscard]] int32_t cannon_cooldown() const noexcept { return cannon_cooldown_; }

private:
    std::array<VehicleSpec, kVehicleTypes> spec_{};
    float mount_range_m_ = 4.0f;
    int32_t cannon_cooldown_ = 54;
};

struct VehiclePool {
    alignas(64) std::array<Vec3, kMaxVehicles> pos{};
    alignas(64) std::array<Vec3, kMaxVehicles> vel{};
    alignas(64) std::array<float, kMaxVehicles> yaw{};
    alignas(64) std::array<float, kMaxVehicles> health{};
    alignas(64) std::array<float, kMaxVehicles> wheel_spin{};
    alignas(64) std::array<float, kMaxVehicles> rotor{};       // derived from rotor_sub
    alignas(64) std::array<uint32_t, kMaxVehicles> rotor_sub{};
    alignas(64) std::array<float, kMaxVehicles> body_y{};      // suspension-smoothed height
    alignas(64) std::array<uint32_t, kMaxVehicles> driver{};
    alignas(64) std::array<uint8_t, kMaxVehicles> type{};
    alignas(64) std::array<uint8_t, kMaxVehicles> active{};
    alignas(64) std::array<int32_t, kMaxVehicles> cooldown{};
    // --- Grid crew autopilot + weapons state (all hashed) -------------------
    alignas(64) std::array<uint8_t, kMaxVehicles> role{};        // VehicleRole
    alignas(64) std::array<uint8_t, kMaxVehicles> wave{};        // heat tier that sent it
    alignas(64) std::array<uint8_t, kMaxVehicles> deployed{};    // crew has dismounted
    alignas(64) std::array<Vec3, kMaxVehicles> goal{};
    alignas(64) std::array<int32_t, kMaxVehicles> ai_timer{};    // ticks in the current leg
    alignas(64) std::array<int32_t, kMaxVehicles> burst{};       // rounds left in the burst
    alignas(64) std::array<int32_t, kMaxVehicles> lit_ticks{};   // searchlight lock on Kira
    alignas(64) std::array<Vec3, kMaxVehicles> spot{};           // searchlight spot (ground)
    uint32_t count = 0;
    uint32_t shells_fired = 0;

    void clear() noexcept {
        for (auto& a : active) a = 0;
        for (auto& d : driver) d = kNoDriver;
        count = 0;
        shells_fired = 0;
    }

    [[nodiscard]] uint32_t spawn(VehicleType t, Vec3 p, float initial_yaw, float hp,
                                 const VehicleTable& table) noexcept {
        for (uint32_t i = 0; i < kMaxVehicles; ++i) {
            if (active[i]) continue;
            active[i] = 1;
            type[i] = static_cast<uint8_t>(t);
            pos[i] = p;
            vel[i] = Vec3{};
            yaw[i] = initial_yaw;
            health[i] = hp > 0.0f ? hp : table.get(t).health;
            wheel_spin[i] = 0.0f;
            rotor_sub[i] = 0;
            rotor[i] = rotor_phase(0);
            body_y[i] = p.y;
            driver[i] = kNoDriver;
            cooldown[i] = 0;
            role[i] = 0;
            wave[i] = 0;
            deployed[i] = 0;
            goal[i] = p;
            ai_timer[i] = 0;
            burst[i] = 0;
            lit_ticks[i] = 0;
            spot[i] = Vec3{p.x, 0.0f, p.z, 0.0f};
            ++count;
            return i;
        }
        return kNoVehicle;
    }

    [[nodiscard]] bool active_at(uint32_t i) const noexcept { return i < kMaxVehicles && active[i] != 0; }
    [[nodiscard]] Vec3 position(uint32_t i) const noexcept { return active_at(i) ? pos[i] : Vec3{}; }
    [[nodiscard]] VehicleType type_at(uint32_t i) const noexcept {
        return static_cast<VehicleType>(active_at(i) ? type[i] : 0);
    }
    [[nodiscard]] bool occupied(uint32_t i) const noexcept { return active_at(i) && driver[i] != kNoDriver; }

    // Nearest mountable vehicle within `range` of `from`. Deterministic: ties go
    // to the lowest pool index.
    [[nodiscard]] uint32_t nearest_mountable(Vec3 from, float range) const noexcept {
        uint32_t best = kNoVehicle;
        float best_d = range;
        for (uint32_t i = 0; i < kMaxVehicles; ++i) {
            if (!active[i] || driver[i] != kNoDriver) continue;
            if (health[i] <= 0.0f) continue;             // a wreck is not mountable
            const float d = math::distance_xz(from, pos[i]);
            if (d <= best_d) { best_d = d; best = i; }
        }
        return best;
    }

    [[nodiscard]] bool mount(uint32_t i, uint32_t driver_entity) noexcept {
        if (!active_at(i) || driver[i] != kNoDriver) return false;
        if (health[i] <= 0.0f) return false;
        driver[i] = driver_entity;
        return true;
    }

    void dismount(uint32_t i) noexcept {
        if (active_at(i)) driver[i] = kNoDriver;
    }

    [[nodiscard]] uint32_t vehicle_of_driver(uint32_t entity) const noexcept {
        for (uint32_t i = 0; i < kMaxVehicles; ++i) {
            if (active[i] && driver[i] == entity) return i;
        }
        return kNoVehicle;
    }

    // Integrates every vehicle. `throttle`/`steer` come from the driver's
    // CommandFrame (or zero for a parked vehicle). Ground height is sampled from
    // the collision world; the Apache instead damps toward its hover altitude.
    // `rotor_subticks` is the TG_WORLD subtick count this step covers (1000 at
    // 1x, 200 at the Venom 0.20x world scale). The vehicle Kira drives runs on
    // her own time group (`driven_dt`, TG_PLAYER); everything else on TG_WORLD.
    void update(const world::GeometryWorld& geo, const VehicleTable& table, float throttle, float steer,
                uint32_t driven, float world_dt, uint32_t rotor_subticks = 1000,
                float driven_dt = -1.0f) noexcept {
        for (uint32_t i = 0; i < kMaxVehicles; ++i) {
            if (!active[i]) continue;
            const VehicleSpec& spec = table.get(static_cast<VehicleType>(type[i]));
            const bool is_driven = (driven == i);
            const float dt = (is_driven && driven_dt > 0.0f) ? driven_dt : world_dt;
            rotor_sub[i] = (rotor_sub[i] + rotor_subticks) % kRotorPeriodSubticks;
            rotor[i] = rotor_phase(rotor_sub[i]);
            if (health[i] <= 0.0f) {                       // a wreck does not move
                vel[i] = Vec3{};
                continue;
            }
            const bool autopilot = !is_driven && role[i] != 0 && driver[i] == kNoDriver;

            if (cooldown[i] > 0) --cooldown[i];

            if (autopilot) {
                autopilot_step(i, spec, dt);
            } else if (is_driven) {
                const float speed = std::sqrt(vel[i].x * vel[i].x + vel[i].z * vel[i].z);
                // steer authority falls off with speed (no pivoting on the spot)
                yaw[i] += steer * dt * (2.4f - 1.4f * math::branchless_clamp(speed / spec.max_speed, 0.0f, 1.0f));
                const float target = throttle * spec.max_speed;
                const float dv = math::branchless_clamp(target - speed, -spec.accel * dt, spec.accel * dt);
                const float new_speed = speed + dv;
                float sy, cy;
                detmath::sincos(yaw[i], sy, cy);
                vel[i] = Vec3{sy * new_speed, 0.0f, cy * new_speed, 0.0f};
                wheel_spin[i] = detmath::wrap_pi(wheel_spin[i] + new_speed * dt * 2.0f);
            } else {
                // parked: coast to a stop
                vel[i] = Vec3{vel[i].x * 0.90f, 0.0f, vel[i].z * 0.90f, 0.0f};
            }

            pos[i].x += vel[i].x * dt;
            pos[i].z += vel[i].z * dt;

            // ---- suspension / hover -------------------------------------
            if (spec.hover_y > 0.0f) {
                const float target_y = spec.hover_y + detmath::sin(rotor[i]) * 0.15f;
                body_y[i] += (target_y - body_y[i]) * math::branchless_clamp(dt * 3.0f, 0.0f, 1.0f);
            } else {
                const world::Hit ground = geo.raycast_vertical({pos[i].x, pos[i].y + spec.height + 2.0f, pos[i].z},
                                                               -1.0f, spec.height + 8.0f);
                const float target_y = ground.hit ? ground.point.y : 0.0f;
                body_y[i] += (target_y - body_y[i]) * math::branchless_clamp(dt * 12.0f, 0.0f, 1.0f);
            }
            pos[i].y = body_y[i];

            // ---- keep the hull out of walls (cheap AABB push-out) --------
            const float r = spec.half_x + 0.15f;
            geo.for_each_near(pos[i].x, pos[i].z, r + 0.4f, [&](uint32_t id) {
                if (!geo.active(id) || !(geo.box_flags(id) & world::flags::Solid)) return;
                const Vec3 mn = geo.box_min(id), mx = geo.box_max(id);
                if (mx.y <= pos[i].y + 0.15f || mn.y >= pos[i].y + spec.height) return;
                const float cx = std::min(std::max(pos[i].x, mn.x), mx.x);
                const float cz = std::min(std::max(pos[i].z, mn.z), mx.z);
                const float dx = pos[i].x - cx, dz = pos[i].z - cz;
                const float d2 = dx * dx + dz * dz;
                if (d2 >= r * r) return;
                if (d2 > 1e-6f) {
                    const float d = std::sqrt(d2);
                    const float push = r - d;
                    pos[i].x += (dx / d) * push;
                    pos[i].z += (dz / d) * push;
                    vel[i] = Vec3{vel[i].x * 0.3f, 0.0f, vel[i].z * 0.3f, 0.0f};
                } else {
                    pos[i].x += r;
                }
            });
        }
    }

    // Grid crew autopilot. Aircraft fly straight at the goal (they clear the
    // greybox) and hold a hover; ground vehicles turn toward it at a speed-
    // limited rate and brake to a stop inside 1.5 m. Deterministic: detmath
    // angles, no RNG.
    void autopilot_step(uint32_t i, const VehicleSpec& spec, float dt) noexcept {
        const float dx = goal[i].x - pos[i].x, dz = goal[i].z - pos[i].z;
        const float dist = std::sqrt(dx * dx + dz * dz);
        ++ai_timer[i];
        if (spec.hover_y > 0.0f) {
            const float cruise = spec.max_speed * 0.35f;
            const float sp = std::min(cruise, dist * 1.5f);
            const float inv = dist > 1e-3f ? 1.0f / dist : 0.0f;
            vel[i] = Vec3{dx * inv * sp, 0.0f, dz * inv * sp, 0.0f};
            if (dist > 0.5f) yaw[i] = detmath::atan2(dx, dz);
            return;
        }
        const float speed = std::sqrt(vel[i].x * vel[i].x + vel[i].z * vel[i].z);
        const float want_yaw = detmath::atan2(dx, dz);
        const float err = detmath::wrap_pi(want_yaw - yaw[i]);
        const float max_turn = 1.8f * dt;
        yaw[i] = detmath::wrap_pi(yaw[i] + math::branchless_clamp(err, -max_turn, max_turn));
        // slow down for sharp turns and on the final approach
        const float align = std::max(0.0f, 1.0f - std::fabs(err) / 1.6f);
        float target = std::min(spec.max_speed * 0.55f, dist * 1.1f) * (0.25f + 0.75f * align);
        if (dist < 1.5f) target = 0.0f;
        const float dv = math::branchless_clamp(target - speed, -spec.accel * dt * 1.5f, spec.accel * dt);
        const float ns = std::max(0.0f, speed + dv);
        float sy, cy;
        detmath::sincos(yaw[i], sy, cy);
        vel[i] = Vec3{sy * ns, 0.0f, cy * ns, 0.0f};
        wheel_spin[i] = detmath::wrap_pi(wheel_spin[i] + ns * dt * 2.0f);
    }

    [[nodiscard]] bool arrived(uint32_t i, float radius) const noexcept {
        return active_at(i) && math::distance_xz(pos[i], goal[i]) <= radius;
    }

    // Fires the main gun along `dir`. Returns the world-space impact point.
    // The caller applies the structural energy via `cannon_joules()`.
    [[nodiscard]] bool fire_cannon(uint32_t i, Vec3 dir, const world::GeometryWorld& geo,
                                   const VehicleTable& table, Vec3& impact, uint32_t& hit_box) noexcept {
        if (!active_at(i) || cooldown[i] > 0) return false;
        cooldown[i] = table.cannon_cooldown();
        ++shells_fired;
        const Vec3 muzzle{pos[i].x, pos[i].y + 1.2f, pos[i].z, 0.0f};
        const world::Hit h = geo.raycast(muzzle, dir, 90.0f);
        const float t = h.hit ? h.t : 90.0f;
        impact = {muzzle.x + dir.x * t, muzzle.y + dir.y * t, muzzle.z + dir.z * t, 0.0f};
        hit_box = h.hit ? h.box : world::kNoBox;
        return true;
    }

    [[nodiscard]] uint64_t state_hash() const noexcept {
        core::Hasher h;
        h.u32(count);
        for (uint32_t i = 0; i < kMaxVehicles; ++i) {
            h.u32(active[i]);
            if (!active[i]) continue;
            h.f32(pos[i].x); h.f32(pos[i].y); h.f32(pos[i].z);
            h.f32(yaw[i]); h.f32(health[i]); h.u32(type[i]); h.u32(driver[i]);
            h.i32(cooldown[i]);
            h.u32(role[i]); h.u32(wave[i]); h.u32(deployed[i]);
            h.f32(goal[i].x); h.f32(goal[i].z);
            h.i32(ai_timer[i]); h.i32(burst[i]); h.i32(lit_ticks[i]);
            h.f32(spot[i].x); h.f32(spot[i].z);
        }
        return h.value();
    }
};

// Applies a heavy ordnance hit at `impact` to the structural graph: every member
// whose collision box centre lies inside `blast_radius` takes `joules`. Emits the
// standard destruction events, so navigation/occlusion/light/audio all react in
// the same tick.
inline uint32_t blast_structure(destruction::StructuralGraph& graph, world::GeometryWorld& geo,
                                Vec3 impact, float joules, float blast_radius,
                                std::vector<destruction::DestructEvent>& events) noexcept {
    uint32_t hits = 0;
    for (uint32_t m = 0; m < graph.count(); ++m) {
        const destruction::Member& mem = graph.member(m);
        if (mem.state == destruction::MemberState::Destroyed) continue;
        if (mem.box == world::kNoBox || mem.box >= geo.count()) continue;
        const Vec3 mn = geo.box_min(mem.box), mx = geo.box_max(mem.box);
        const Vec3 c{(mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f, 0.0f};
        const float d = math::distance_xz(c, impact);
        if (d > blast_radius) continue;
        const float falloff = 1.0f - math::branchless_clamp(d / std::max(0.1f, blast_radius), 0.0f, 1.0f) * 0.6f;
        graph.apply_energy(geo, m, joules * falloff, events);
        ++hits;
    }
    return hits;
}

} // namespace gridfall::vehicles
