// ===========================================================================
//  physics/cqc.hpp - contextual close-quarters takedowns (WS-4)
//
//  Kira's blade (w.cqc_blade) inside 1.8 m of a living agent branches on what
//  that agent knows and what the room offers:
//
//    GHOST TAKEDOWN      suspicion < 0.5 and Venom off. One tick, silent
//                        (loudness 0.05), no witness evidence outside 2 m, and
//                        the body is lowered and dragged toward the darkest
//                        spot within reach so a passing patrol is less likely
//                        to find it.
//    ENVIRONMENTAL EXECUTION  suspicion >= 0.5, or Venom running. The geometry
//                        within 1.2 m of the victim is queried for a hazard
//                        (glass, structural column, ledge, wall). Kira and the
//                        victim lock for a 24-tick grapple; on the last tick
//                        lethal shear energy (> bone.cranium_j) is applied, the
//                        severed-bone bitmask is written, every enemy brain
//                        within 12 m takes +2.5 C_TERROR_FLINCH, and Kira gains
//                        a +20 HP overcharge buffer. The hazard takes the hit:
//                        glass shatters, a column takes the impact energy, a
//                        ledge sends the body over the edge, a wall stops it.
//
//  Everything here is plain data + pure functions over GeometryWorld and the
//  structural graph; the simulation owns the side effects. Deterministic: no
//  RNG, integer tick counts, detmath for every angle.
// ===========================================================================
#pragma once

#include <cmath>
#include <cstdint>

#include "core/config.hpp"
#include "core/detmath.hpp"
#include "core/hash.hpp"
#include "core/simd_branchless.hpp"
#include "destruction/structural_graph.hpp"
#include "world/geometry_world.hpp"

namespace gridfall::cqc {

using math::Vec3;

enum class Mode : uint8_t { None = 0, Ghost = 1, Execution = 2 };
enum class Hazard : uint8_t { None = 0, Wall = 1, Ledge = 2, Glass = 3, Column = 4 };

[[nodiscard]] inline const char* hazard_name(Hazard h) noexcept {
    switch (h) {
        case Hazard::Wall: return "wall";
        case Hazard::Ledge: return "ledge";
        case Hazard::Glass: return "glass";
        case Hazard::Column: return "structural column";
        default: return "none";
    }
}

struct Tuning {
    float   reach_m = 1.8f;            // blade reach, agent within this of Kira
    float   ghost_suspicion = 0.5f;    // below this (and no Venom): ghost takedown
    float   ghost_loudness = 0.05f;    // acoustic signature of a ghost takedown
    float   witness_radius_m = 2.0f;   // no witness splatter beyond this
    float   drag_m = 1.2f;             // how far the body is dragged toward shadow
    float   hazard_radius_m = 1.2f;    // hazard query radius around the victim
    int32_t grapple_ticks = 24;        // locked execution length
    float   shear_margin = 1.25f;      // execution energy = bone.cranium_j * margin
    float   terror_radius_m = 12.0f;
    float   terror_add = 2.5f;         // C_TERROR_FLINCH steer_add on every brain in radius
    float   overcharge = 20.0f;        // HP buffer granted to Kira per execution
    float   hazard_j = 2400.0f;        // energy delivered into a column / glass by the slam
    float   ledge_drop_m = 1.5f;       // a drop deeper than this within reach is a ledge

    static Tuning from_config(const core::Config& c) noexcept {
        Tuning t;
        t.reach_m = c.f32("cqc.reach_m", 1.8f);
        t.ghost_suspicion = c.f32("cqc.ghost_max_suspicion", 0.5f);
        t.ghost_loudness = c.f32("cqc.ghost_loudness", 0.05f);
        t.witness_radius_m = c.f32("cqc.ghost_witness_radius_m", 2.0f);
        t.drag_m = c.f32("cqc.ghost_drag_m", 1.2f);
        t.hazard_radius_m = c.f32("cqc.hazard_radius_m", 1.2f);
        t.grapple_ticks = c.i32("cqc.grapple_ticks", 24);
        t.shear_margin = c.f32("cqc.shear_margin", 1.25f);
        t.terror_radius_m = c.f32("cqc.terror_radius_m", 12.0f);
        t.terror_add = c.f32("cqc.terror_steer_add", 2.5f);
        t.overcharge = c.f32("cqc.overcharge_hp", 20.0f);
        t.hazard_j = c.f32("cqc.hazard_j", 2400.0f);
        t.ledge_drop_m = c.f32("cqc.ledge_drop_m", 1.5f);
        if (t.grapple_ticks < 1) t.grapple_ticks = 1;
        return t;
    }
};

[[nodiscard]] inline Mode classify(float suspicion, bool venom_active, const Tuning& t) noexcept {
    return (suspicion < t.ghost_suspicion && !venom_active) ? Mode::Ghost : Mode::Execution;
}

struct HazardHit {
    Hazard   kind = Hazard::None;
    uint32_t box = world::kNoBox;
    Vec3     point{};                  // closest point on the hazard (or the ledge lip)
    Vec3     dir{};                    // unit XZ direction victim -> hazard
};

// Closest point of an AABB to p.
[[nodiscard]] inline Vec3 closest_on_box(const world::GeometryWorld& geo, uint32_t b, Vec3 p) noexcept {
    const Vec3 mn = geo.box_min(b), mx = geo.box_max(b);
    return {math::branchless_clamp(p.x, mn.x, mx.x), math::branchless_clamp(p.y, mn.y, mx.y),
            math::branchless_clamp(p.z, mn.z, mx.z), 0.0f};
}

// Finds the most cinematic hazard within `t.hazard_radius_m` of the victim's
// chest. Priority: glass > structural column > ledge > wall; ties go to the
// nearer one, then the lower box id (deterministic).
[[nodiscard]] inline HazardHit find_hazard(const world::GeometryWorld& geo, const destruction::StructuralGraph& graph,
                                           Vec3 victim_feet, const Tuning& t) noexcept {
    HazardHit best{};
    float best_d = 1.0e30f;
    int best_rank = -1;
    const Vec3 chest{victim_feet.x, victim_feet.y + 1.15f, victim_feet.z, 0.0f};
    auto consider = [&](Hazard kind, uint32_t box, Vec3 pt, float d) {
        static constexpr int kRank[5] = {0, 1, 2, 4, 3};   // None, Wall, Ledge, Glass, Column
        const int rank = kRank[static_cast<uint32_t>(kind)];
        if (rank > best_rank || (rank == best_rank && d < best_d)) {
            best_rank = rank;
            best_d = d;
            best.kind = kind;
            best.box = box;
            best.point = pt;
            const float dx = pt.x - victim_feet.x, dz = pt.z - victim_feet.z;
            const float l = std::sqrt(dx * dx + dz * dz);
            best.dir = l > 1e-4f ? Vec3{dx / l, 0.0f, dz / l, 0.0f} : Vec3{0.0f, 0.0f, 1.0f, 0.0f};
        }
    };
    geo.for_each_near(chest.x, chest.z, t.hazard_radius_m + 0.5f, [&](uint32_t b) {
        if (!(geo.box_flags(b) & world::flags::Solid)) return;
        const Vec3 mn = geo.box_min(b), mx = geo.box_max(b);
        // must stand beside the victim (overlap the body's height band), not be the floor
        if (mx.y <= victim_feet.y + 0.3f || mn.y >= victim_feet.y + 1.9f) return;
        const Vec3 cp = closest_on_box(geo, b, chest);
        const float dx = cp.x - chest.x, dz = cp.z - chest.z;
        const float d = std::sqrt(dx * dx + dz * dz);
        if (d > t.hazard_radius_m) return;
        const auto mat = geo.material(b);
        if (mat == world::Material::Glass) consider(Hazard::Glass, b, cp, d);
        else if ((geo.box_flags(b) & world::flags::Structural) && graph.member_for_box(b) != world::kNoBox)
            consider(Hazard::Column, b, cp, d);
        else consider(Hazard::Wall, b, cp, d);
    });
    // ledge: walk eight headings out to the hazard radius in 0.3 m steps; the
    // first step with no floor within ledge_drop_m is the lip. The nearest lip
    // wins, so the heading straight at the edge beats the diagonals.
    const Vec3 hip{victim_feet.x, victim_feet.y + 0.4f, victim_feet.z, 0.0f};
    for (uint32_t k = 0; k < 8; ++k) {
        float s, c;
        detmath::sincos(static_cast<float>(k) * 0.785398163f, s, c);
        for (uint32_t step = 1; step <= 4; ++step) {
            const float r = t.hazard_radius_m * static_cast<float>(step) * 0.25f;
            const Vec3 probe{victim_feet.x + s * r, hip.y, victim_feet.z + c * r, 0.0f};
            if (geo.line_blocked(hip, probe)) break;
            const world::Hit down = geo.raycast_vertical(probe, -1.0f, t.ledge_drop_m + 0.4f);
            if (down.hit) continue;
            consider(Hazard::Ledge, world::kNoBox, {probe.x, victim_feet.y, probe.z, 0.0f}, r);
            break;
        }
    }
    return best;
}

// The darkest reachable point within `drag_m` of the body (8 directions + stay).
[[nodiscard]] inline Vec3 shadow_drag_target(const world::GeometryWorld& geo, Vec3 body, const Tuning& t) noexcept {
    Vec3 best = body;
    float best_l = geo.light_level(body);
    for (uint32_t k = 0; k < 8; ++k) {
        float s, c;
        detmath::sincos(static_cast<float>(k) * 0.785398163f, s, c);
        const Vec3 p{body.x + s * t.drag_m, body.y, body.z + c * t.drag_m, 0.0f};
        if (geo.line_blocked({body.x, body.y + 0.3f, body.z, 0.0f}, {p.x, p.y + 0.3f, p.z, 0.0f})) continue;
        if (!geo.raycast_vertical({p.x, p.y + 0.3f, p.z, 0.0f}, -1.0f, 0.6f).hit) continue;   // no floor: no drag
        const float l = geo.light_level(p);
        if (l < best_l - 1e-4f) { best_l = l; best = p; }
    }
    return best;
}

// The locked grapple. Owned by the simulation, hashed with it.
struct Grapple {
    uint8_t  mode = 0;                 // Mode
    uint8_t  hazard = 0;               // Hazard
    uint32_t victim = 0xFFFFFFFFu;     // entity index
    uint32_t victim_gen = 0;
    uint32_t hazard_box = world::kNoBox;
    int32_t  ticks_left = 0;
    Vec3     anchor{};                 // where Kira is locked
    Vec3     hazard_point{};
    Vec3     hazard_dir{};

    [[nodiscard]] bool active() const noexcept { return ticks_left > 0; }
    [[nodiscard]] uint64_t hash() const noexcept {
        core::Hasher h;
        h.u32(mode); h.u32(hazard); h.u32(victim); h.u32(victim_gen); h.u32(hazard_box); h.i32(ticks_left);
        h.f32(anchor.x); h.f32(anchor.y); h.f32(anchor.z);
        h.f32(hazard_point.x); h.f32(hazard_point.z); h.f32(hazard_dir.x); h.f32(hazard_dir.z);
        return h.value();
    }
};

} // namespace gridfall::cqc
