// ===========================================================================
//  physics/ballistics.hpp - deterministic projectile pool, terminal ballistics
//  and forensic skeletal trauma.
//
//  Replaces the M1 placeholder hitscan (dossier STATUS.md §2) with:
//
//    * an SoA projectile pool integrated at fixed 60 Hz with continuous
//      collision detection (substepped segment-vs-AABB against the geometry
//      world and segment-vs-capsule against agent targets),
//    * data-driven weapons (content/data/ordnance.cfg) with independent L2/R2
//      hands, pellets, spread, cadence, loudness and explosive area,
//    * material penetration costs from gameplay.cfg: a round keeps going while
//      its remaining kinetic energy exceeds the next surface's cost,
//    * kinetic energy transfer Ek = 0.5*m*v^2 scaled 1.75x in Scorpion Venom,
//      armour plates, 64-bit skeletal severance masks, hydrostatic stagger and
//      arterial/terror events consumed by the AI.
//
//  Determinism: no wall clock, no global RNG (spread comes from
//  core::make_stream(seed, RngSystem::Ballistics, tick)), and every loop runs in
//  dense pool order.
// ===========================================================================
#pragma once

#include <cstdint>
#include <cmath>
#include <cstring>
#include <array>
#include <vector>
#include <algorithm>
#include <cstdio>

#include "../core/config.hpp"
#include "../core/rng.hpp"
#include "../core/simd_branchless.hpp"
#include "../world/geometry_world.hpp"

namespace gridfall::ballistics {

using math::Vec3;

// ---------------------------------------------------------------------------
//  1. ARMOURY
// ---------------------------------------------------------------------------
enum class WeaponId : uint8_t {
    None = 0,
    Suppressed9mm = 1,
    Carbine800 = 2,
    Breacher12ga = 3,
    Grenade40mm = 4,
    StructuralCharge = 5,
    CqcBlade = 6,
    // Grid-only ordnance used by the heat escalation waves (WS-3). The player
    // never holds these; they exist so the recon sniper and the APC autocannon
    // fire physical rounds through the same solver as everything else.
    Marksman762 = 7,
    Autocannon20mm = 8,
    Count = 9
};

inline constexpr uint32_t kMaxWeapons = 12;

inline constexpr const char* kWeaponKeys[kMaxWeapons] = {
    "", "suppressed_9mm", "carbine_800", "breacher_12ga", "grenade_40mm", "structural_charge", "cqc_blade",
    "marksman_762", "autocannon_20mm", "", "", ""
};
inline constexpr const char* kWeaponNames[kMaxWeapons] = {
    "none", "SUPPRESSED 9MM", "CARBINE 800RPM", "BREACHER 12GA", "40MM GL", "STRUCT CHARGE", "CQC BLADE",
    "7.62 MARKSMAN", "20MM AUTOCANNON", "?", "?", "?"
};

struct WeaponSpec {
    char     key[24]{};
    float    mass_g = 0.0f;
    float    velocity_mps = 0.0f;
    float    rpm = 0.0f;
    float    spread_deg = 0.0f;
    uint8_t  pellets = 1;
    float    loudness = 0.5f;
    float    area_m = 0.0f;      // >0 = explosive ordnance
    float    pierce = 1.0f;
    uint32_t cooldown_ticks = 1;

    [[nodiscard]] bool is_melee() const noexcept { return pellets == 0; }
    [[nodiscard]] bool is_explosive() const noexcept { return area_m > 0.0f; }
    [[nodiscard]] inline float muzzle_joules() const noexcept {
        const float m = mass_g * 0.001f;
        return 0.5f * m * velocity_mps * velocity_mps;
    }
};

// Loads the armoury from content/data/ordnance.cfg (keys w.<weapon>.<field>).
class WeaponTable {
public:
    bool load(const core::Config& cfg) noexcept {
        bool any = false;
        for (uint32_t i = 1; i < static_cast<uint32_t>(WeaponId::Count); ++i) {
            WeaponSpec& s = specs_[i];
            std::snprintf(s.key, sizeof s.key, "%s", kWeaponKeys[i]);
            char key[64];
            auto field = [&](const char* name, float fallback) {
                std::snprintf(key, sizeof key, "w.%s.%s", kWeaponKeys[i], name);
                return cfg.f32(key, fallback);
            };
            s.mass_g        = field("mass_g", 8.0f);
            s.velocity_mps  = field("velocity", 300.0f);
            s.rpm           = field("rpm", 300.0f);
            s.spread_deg    = field("spread_deg", 0.5f);
            s.pellets       = static_cast<uint8_t>(field("pellets", 1.0f));
            s.loudness      = field("loudness", 0.6f);
            s.area_m        = field("area_m", 0.0f);
            s.pierce        = field("pierce", 1.0f);
            const float rpm = s.rpm > 1.0f ? s.rpm : 60.0f;
            s.cooldown_ticks = static_cast<uint32_t>(std::ceil(3600.0f / rpm - 1e-4f));
            if (s.cooldown_ticks == 0) s.cooldown_ticks = 1;
            any = true;
        }
        loaded_ = any;
        return any;
    }

    [[nodiscard]] const WeaponSpec& get(WeaponId id) const noexcept {
        const uint32_t i = static_cast<uint32_t>(id);
        return specs_[i < kMaxWeapons ? i : 0];
    }
    [[nodiscard]] static const char* name(WeaponId id) noexcept {
        const uint32_t i = static_cast<uint32_t>(id);
        return kWeaponNames[i < kMaxWeapons ? i : 0];
    }
    [[nodiscard]] bool loaded() const noexcept { return loaded_; }

private:
    std::array<WeaponSpec, kMaxWeapons> specs_{};
    bool loaded_ = false;
};

// ---------------------------------------------------------------------------
//  2. FORENSIC TERMINAL BALLISTICS + SKELETAL TRAUMA
// ---------------------------------------------------------------------------
enum class BodyZone : uint8_t { Head = 0, Torso = 1, Limb = 2, Count = 3 };

inline constexpr uint8_t kPlateHead  = 1u << 0;
inline constexpr uint8_t kPlateTorso = 1u << 1;
inline constexpr uint8_t kPlateLimb  = 1u << 2;

// Bone bit layout inside the 64-bit severance mask (8 joints per group).
inline constexpr uint32_t kHeadBoneBase = 0;
inline constexpr uint32_t kTorsoBoneBase = 8;
inline constexpr uint32_t kLimbBoneBase = 24;
inline constexpr uint32_t kUpperLimbBitBase = 40;
inline constexpr uint32_t kLowerLimbBitBase = 48;
inline constexpr uint32_t kSpineBitBase = 56;

struct TraumaTuning {
    float plate_head_j = 420.0f;
    float plate_torso_j = 260.0f;
    float plate_limb_j = 140.0f;
    float shear_limb_j = 420.0f;
    float shear_cranium_j = 550.0f;
    float shear_torso_j = 1800.0f;
    float blast_scale = 0.85f;

    static TraumaTuning from_config(const core::Config& cfg) noexcept {
        TraumaTuning t;
        t.plate_head_j  = cfg.f32("armor.plate_head_j", 420.0f);
        t.plate_torso_j = cfg.f32("armor.plate_j", 260.0f);
        t.plate_limb_j  = cfg.f32("armor.plate_limb_j", 140.0f);
        t.shear_limb_j    = cfg.f32("bone.limb_j", 420.0f);
        t.shear_cranium_j = cfg.f32("bone.cranium_j", 550.0f);
        t.shear_torso_j   = cfg.f32("bone.torso_j", 1800.0f);
        t.blast_scale     = cfg.f32("blast.damage_scale", 0.85f);
        return t;
    }
};

struct TraumaResult {
    float    absorbed_j = 0.0f;      // energy deposited in tissue
    float    residual_j = 0.0f;      // energy remaining in the projectile
    float    stagger = 0.0f;         // hydrostatic stagger impulse (m/s-ish)
    uint64_t severed_bone_bitmask = 0;
    uint8_t  zone = 0;
    bool     arterial = false;       // spawn a PBR arterial fluid emitter
    bool     terror = false;         // spike C_TERROR_FLINCH in nearby brains
    bool     plate_broken = false;   // armour plate consumed by this hit
    bool     lethal_zone = false;    // head/upper-spine hit
};

// Pure function: the exact maths is unit-tested in tests/test_ballistics.cpp.
[[nodiscard]] inline TraumaResult resolve_trauma(float projectile_joules, uint8_t zone_u8, float armor_j,
                                                 uint8_t live_plates, uint32_t bone_index,
                                                 const TraumaTuning& t) noexcept {
    TraumaResult r{};
    const BodyZone zone = zone_u8 < 3 ? static_cast<BodyZone>(zone_u8) : BodyZone::Torso;
    r.zone = static_cast<uint8_t>(zone);

    // Armour plate absorbs first, and is destroyed if it takes more than half
    // its rating in one hit (plate_torso_j vs plate_head_j differ by zone).
    float plate = 0.0f;
    const uint8_t plate_bit = zone == BodyZone::Head ? kPlateHead
                            : zone == BodyZone::Torso ? kPlateTorso : kPlateLimb;
    if (live_plates & plate_bit) {
        plate = zone == BodyZone::Head ? t.plate_head_j
              : zone == BodyZone::Torso ? t.plate_torso_j : t.plate_limb_j;
        plate += armor_j;
        r.plate_broken = projectile_joules > plate * 0.5f;
    }

    const float after_armor = math::branchless_clamp(projectile_joules - plate, 0.0f, 1.0e6f);
    r.absorbed_j = math::branchless_clamp(after_armor * 0.85f, 0.0f, after_armor);
    r.residual_j = after_armor - r.absorbed_j;
    r.stagger = r.absorbed_j * 0.042f;

    const float shear = zone == BodyZone::Head ? t.shear_cranium_j
                      : zone == BodyZone::Torso ? t.shear_torso_j : t.shear_limb_j;
    if (r.absorbed_j >= shear) {
        uint32_t bit = 0;
        if (zone == BodyZone::Head) {
            bit = kHeadBoneBase + (bone_index % 8u);
        } else if (zone == BodyZone::Torso) {
            // torso hits either take an arm (upper) or open the spine
            bit = (bone_index % 2u) ? (kSpineBitBase + (bone_index % 8u))
                                    : (kUpperLimbBitBase + (bone_index % 8u));
        } else {
            bit = (bone_index % 2u) ? (kLowerLimbBitBase + (bone_index % 8u))
                                    : (kLimbBoneBase + (bone_index % 8u));
        }
        r.severed_bone_bitmask = 1ull << (bit & 63u);
        r.arterial = true;
        r.terror = true;
        r.lethal_zone = (zone == BodyZone::Head) || (zone == BodyZone::Torso);
    } else if (r.absorbed_j >= 120.0f) {
        r.arterial = true;               // deep wound, still fatal-adjacent
    }
    return r;
}

// ---------------------------------------------------------------------------
//  3. PROJECTILE POOL (SoA, CCD)
// ---------------------------------------------------------------------------
inline constexpr uint32_t kMaxProjectiles = 384;
inline constexpr uint32_t kNoProjectile = 0xFFFFFFFFu;
inline constexpr uint32_t kNoAgent = 0xFFFFFFFFu;

// Delta Squad (WS-5) is a third side: its rounds hit Kira and the Grid, and
// Grid rounds hit Delta. Same-faction rounds never collide (no friendly fire).
enum class Faction : uint8_t { Player = 0, Grid = 1, Delta = 2 };

struct Projectile {
    Vec3     pos{};
    Vec3     vel{};
    float    mass_kg = 0.008f;
    float    energy_j = 0.0f;
    float    life_s = 0.0f;
    uint32_t owner_entity = 0xFFFFFFFFu;
    uint8_t  weapon = 0;
    uint8_t  faction = 0;
    uint8_t  active = 0;
    uint8_t  exploded = 0;
};

struct ProjectilePool {
    alignas(64) std::array<Vec3, kMaxProjectiles>   pos{};
    alignas(64) std::array<Vec3, kMaxProjectiles>   vel{};
    alignas(64) std::array<float, kMaxProjectiles>  mass{};
    alignas(64) std::array<float, kMaxProjectiles>  energy{};
    alignas(64) std::array<float, kMaxProjectiles>  life{};
    alignas(64) std::array<uint32_t, kMaxProjectiles> owner{};
    alignas(64) std::array<uint8_t, kMaxProjectiles> weapon{};
    alignas(64) std::array<uint8_t, kMaxProjectiles> faction{};
    alignas(64) std::array<uint8_t, kMaxProjectiles> active{};
    uint32_t live_count = 0;
    uint32_t spawned_total = 0;

    void clear() noexcept {
        active.fill(0);
        live_count = 0;
        spawned_total = 0;
    }

    [[nodiscard]] uint32_t spawn(Vec3 p, Vec3 v, const WeaponSpec& spec, uint32_t owner_entity,
                                 Faction fac, WeaponId wid) noexcept {
        for (uint32_t i = 0; i < kMaxProjectiles; ++i) {
            if (active[i]) continue;
            active[i] = 1;
            pos[i] = p;
            vel[i] = v;
            mass[i] = spec.mass_g * 0.001f;
            energy[i] = spec.muzzle_joules();
            life[i] = 3.0f;
            owner[i] = owner_entity;
            weapon[i] = static_cast<uint8_t>(wid);
            faction[i] = static_cast<uint8_t>(fac);
            ++live_count;
            ++spawned_total;
            return i;
        }
        return kNoProjectile;
    }

    [[nodiscard]] uint64_t state_hash() const noexcept {
        core::Hasher h;
        h.u32(live_count);
        for (uint32_t i = 0; i < kMaxProjectiles; ++i) {
            h.u32(active[i]);
            if (!active[i]) continue;
            h.f32(pos[i].x); h.f32(pos[i].y); h.f32(pos[i].z);
            h.f32(vel[i].x); h.f32(vel[i].y); h.f32(vel[i].z);
            h.f32(energy[i]); h.f32(life[i]); h.u32(weapon[i]);
        }
        return h.value();
    }
};

// A non-owning SoA view of the entities a projectile can hit. The simulation
// fills this once per tick from the ECS; the pool stays free of ECS coupling.
struct TargetView {
    uint32_t count = 0;
    const float*    x = nullptr;
    const float*    y = nullptr;      // feet height
    const float*    z = nullptr;
    const float*    radius = nullptr; // capsule radius
    const float*    height = nullptr; // capsule height
    const uint32_t* entity = nullptr;
    const uint8_t*  faction = nullptr;
    const uint8_t*  alive = nullptr;
};

struct HitEvent {
    uint32_t projectile = kNoProjectile;
    uint32_t box = world::kNoBox;
    uint32_t target = kNoAgent;      // index into TargetView, kNoAgent if geometry
    Vec3     point{};
    Vec3     normal{0.0f, 1.0f, 0.0f, 0.0f};
    Vec3     dir{};
    float    energy_j = 0.0f;
    float    speed_mps = 0.0f;
    uint8_t  material = 0;
    uint8_t  weapon = 0;
    uint8_t  faction = 0;
    uint32_t owner_entity = 0xFFFFFFFFu;
    bool     penetrated = false;
    bool     final_hit = false;
    bool     explosive = false;
    float    area_m = 0.0f;
    uint32_t tick = 0;
};

// Sweeps one tick of every live projectile through the world.
// `out` receives every hit in deterministic (projectile index, then distance)
// order; the caller applies damage and structural effects.
class ProjectileSolver {
public:
    static constexpr float kSubstepMetres = 0.35f;   // never tunnel a thin wall

    static void step(ProjectilePool& pool, const world::GeometryWorld& geo, const TargetView& targets,
                     const WeaponTable& weapons, const float material_cost[5], uint64_t tick, float venom_mul,
                     std::vector<HitEvent>& out) noexcept {
        for (uint32_t i = 0; i < kMaxProjectiles; ++i) {
            if (!pool.active[i]) continue;
            if (pool.life[i] <= 0.0f) { pool.active[i] = 0; --pool.live_count; continue; }

            const WeaponSpec& spec = weapons.get(static_cast<WeaponId>(pool.weapon[i]));
            const float dt = 1.0f / 60.0f;
            const float speed = std::sqrt(pool.vel[i].x * pool.vel[i].x + pool.vel[i].y * pool.vel[i].y +
                                          pool.vel[i].z * pool.vel[i].z);
            float remaining = speed * dt;
            Vec3 p = pool.pos[i];
            Vec3 dir = speed > 1e-4f ? Vec3{pool.vel[i].x / speed, pool.vel[i].y / speed, pool.vel[i].z / speed, 0.0f}
                                     : Vec3{0, 0, 1, 0};
            bool dead = false;
            // Termination budget: every sub-hit must either consume distance or
            // spend energy. A projectile that starts inside a volume (t == 0) has
            // no distance to give up, so we bound the number of contacts outright
            // and never let the CCD loop spin without progress.
            uint32_t sub_hits = 0;

            while (remaining > 1e-4f && !dead) {
                const float step_len = std::min(remaining, kSubstepMetres);
                const Vec3 seg_end{p.x + dir.x * step_len, p.y + dir.y * step_len, p.z + dir.z * step_len, 0.0f};

                // ---- nearest geometry hit along this sub-segment -----------
                // `t` values below are distances in metres from `p`; the slab
                // test runs against the unit direction, so no rescaling is
                // needed when the contact point is reconstructed.
                float best_t = step_len;
                uint32_t best_box = world::kNoBox;
                int best_axis = 0;
                const float inv[3] = {1.0f / (std::fabs(dir.x) < 1e-6f ? 1e-6f : dir.x),
                                      1.0f / (std::fabs(dir.y) < 1e-6f ? 1e-6f : dir.y),
                                      1.0f / (std::fabs(dir.z) < 1e-6f ? 1e-6f : dir.z)};
                geo.for_each_near(p.x, p.z, step_len + 1.5f, [&](uint32_t id) {
                    if (!geo.active(id)) return;
                    if (!(geo.box_flags(id) & world::flags::Solid)) return;
                    const Vec3 mn = geo.box_min(id), mx = geo.box_max(id);
                    float tmin = 0.0f, tmax = best_t;
                    int axis = 0;
                    const float lo[3] = {mn.x, mn.y, mn.z}, hi[3] = {mx.x, mx.y, mx.z};
                    const float o[3] = {p.x, p.y, p.z};
                    bool hit = true;
                    for (int a = 0; a < 3; ++a) {
                        float t0 = (lo[a] - o[a]) * inv[a];
                        float t1 = (hi[a] - o[a]) * inv[a];
                        if (t0 > t1) std::swap(t0, t1);
                        if (t0 > tmin) { tmin = t0; axis = a; }
                        if (t1 < tmax) tmax = t1;
                        if (tmin > tmax) { hit = false; break; }
                    }
                    if (hit && tmin < best_t && tmin >= 0.0f) {
                        best_t = tmin;
                        best_box = id;
                        best_axis = axis;
                    }
                });

                // ---- nearest agent hit along this sub-segment ---------------
                float best_agent_t = step_len;                 // metres
                uint32_t best_agent = kNoAgent;
                for (uint32_t a = 0; a < targets.count; ++a) {
                    if (!targets.alive[a]) continue;
                    if (targets.faction[a] == pool.faction[i]) continue;   // no friendly fire
                    const float t01 = ray_capsule(p, dir, seg_end, targets.x[a], targets.y[a],
                                                  targets.z[a], targets.radius[a], targets.height[a]);
                    if (t01 >= 0.0f && t01 * step_len < best_agent_t) {
                        best_agent_t = t01 * step_len;
                        best_agent = a;
                    }
                }

                if (best_agent != kNoAgent && best_agent_t <= best_t) {
                    HitEvent ev{};
                    ev.projectile = i;
                    ev.target = best_agent;
                    ev.point = {p.x + dir.x * best_agent_t, p.y + dir.y * best_agent_t,
                                p.z + dir.z * best_agent_t, 0.0f};
                    ev.dir = dir;
                    ev.energy_j = pool.energy[i] * venom_mul;
                    ev.speed_mps = speed;
                    ev.weapon = pool.weapon[i];
                    ev.faction = pool.faction[i];
                    ev.owner_entity = pool.owner[i];
                    ev.final_hit = true;
                    ev.explosive = spec.is_explosive();
                    ev.area_m = spec.area_m;
                    ev.tick = static_cast<uint32_t>(tick);   // HitEvent keeps the low 32 bits
                    out.push_back(ev);
                    // Explosive ordnance detonates on the first surface it meets.
                    if (!spec.is_explosive()) {
                        const float advance = best_agent_t;
                        if (advance <= 1e-3f || ++sub_hits > 6) { dead = true; break; }
                        pool.energy[i] *= 0.45f;              // tissue keeps a little momentum
                        pool.vel[i] = dir * (speed * 0.35f);
                        p = ev.point;
                        remaining -= advance;
                        // a projectile that has hit a body keeps flying (over-penetration)
                        continue;
                    }
                    dead = true;
                    break;
                }

                if (best_box != world::kNoBox) {
                    const uint8_t mat = static_cast<uint8_t>(geo.material(best_box));
                    const float cost = material_cost[mat < 5 ? mat : 4] * spec.pierce;
                    HitEvent ev{};
                    ev.projectile = i;
                    ev.box = best_box;
                    ev.material = mat;
                    ev.point = {p.x + dir.x * best_t, p.y + dir.y * best_t,
                                p.z + dir.z * best_t, 0.0f};
                    ev.dir = dir;
                    ev.normal = {best_axis == 0 ? -dir.x : 0.0f, best_axis == 1 ? -dir.y : 0.0f,
                                 best_axis == 2 ? -dir.z : 0.0f, 0.0f};
                    ev.energy_j = pool.energy[i] * venom_mul;
                    ev.speed_mps = speed;
                    ev.weapon = pool.weapon[i];
                    ev.faction = pool.faction[i];
                    ev.owner_entity = pool.owner[i];
                    ev.explosive = spec.is_explosive();
                    ev.area_m = spec.area_m;
                    ev.tick = static_cast<uint32_t>(tick);   // HitEvent keeps the low 32 bits

                    const bool destroys_surface = ev.energy_j >= cost && !spec.is_explosive();
                    ev.penetrated = destroys_surface;
                    ev.final_hit = !destroys_surface;
                    out.push_back(ev);

                    if (destroys_surface) {
                        if (best_t <= 1e-3f && cost < 1.0f) { dead = true; break; }
                        if (++sub_hits > 6) { dead = true; break; }
                        pool.energy[i] -= cost;              // energy spent defeating the material
                        const float new_speed = std::sqrt(std::max(0.0f, 2.0f * pool.energy[i] /
                                                                        std::max(1e-6f, pool.mass[i])));
                        if (new_speed < 25.0f) { dead = true; break; }
                        pool.vel[i] = dir * new_speed;
                        p = {ev.point.x + dir.x * 0.02f, ev.point.y + dir.y * 0.02f, ev.point.z + dir.z * 0.02f, 0.0f};
                        remaining -= best_t;
                        continue;
                    }
                    dead = true;
                    break;
                }

                p = seg_end;
                remaining -= step_len;
            }

            if (!dead) {
                pool.pos[i] = p;
                pool.life[i] -= 1.0f / 60.0f;
            } else {
                pool.active[i] = 0;
                --pool.live_count;
                // The final position still matters for impact FX / decals.
                pool.pos[i] = p;
            }
        }
    }

    // Segment vs vertical capsule. Returns the parametric t in [0,1] of first
    // contact, or -1. The capsule is the same shape the character controller uses.
    [[nodiscard]] static float ray_capsule(Vec3 origin, Vec3 dir, Vec3 seg_end, float cx, float feet_y, float cz,
                                           float radius, float height) noexcept {
        // `dir` is carried for call-site symmetry with raycast_*; the swept
        // direction is derived from seg_end - origin so CCD subsegments stay exact.
        (void)dir;
        // Solve in XZ as a 2D ray/circle, then validate the Y span.
        const float ox = origin.x - cx, oz = origin.z - cz;
        const float dx = seg_end.x - origin.x, dz = seg_end.z - origin.z;
        const float a = dx * dx + dz * dz;
        const float b = 2.0f * (ox * dx + oz * dz);
        const float c = ox * ox + oz * oz - radius * radius;
        float t = -1.0f;
        if (a < 1e-9f) {
            if (c <= 0.0f) t = 0.0f;                          // starting inside
        } else {
            const float disc = b * b - 4.0f * a * c;
            if (disc < 0.0f) return -1.0f;
            const float sq = std::sqrt(disc);
            const float t0 = (-b - sq) / (2.0f * a);
            const float t1 = (-b + sq) / (2.0f * a);
            t = (t0 >= 0.0f && t0 <= 1.0f) ? t0 : ((t1 >= 0.0f && t1 <= 1.0f) ? t1 : -1.0f);
            if (t < 0.0f) return -1.0f;
        }
        const float hy = origin.y + (seg_end.y - origin.y) * t;
        if (hy < feet_y - 0.05f || hy > feet_y + height + 0.05f) return -1.0f;
        return t;
    }

    // Maps a hit height on the capsule to an anatomical zone.
    [[nodiscard]] static uint8_t zone_from_height(float hit_y, float feet_y, float height) noexcept {
        const float rel = (hit_y - feet_y) / std::max(0.1f, height);
        if (rel > 0.86f) return static_cast<uint8_t>(BodyZone::Head);
        if (rel > 0.45f) return static_cast<uint8_t>(BodyZone::Torso);
        return static_cast<uint8_t>(BodyZone::Limb);
    }
};

} // namespace gridfall::ballistics
