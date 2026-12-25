// ===========================================================================
//  physics/movement.hpp - swept-capsule character movement kernel
//
//  Replaces the old demo's `resolve_cylinder_world` (dossier Appendix B.2) with
//  the mandatory changes applied:
//    * explicit GroundState out-parameter (no `ground_y = 0` ambiguity, no
//      hidden global flag),
//    * step height and push threshold are data-driven constants from
//      gameplay.cfg, validated by the editor, not magic numbers,
//    * substepped horizontal sweeps with real headroom checks for step-up,
//    * deterministic resolution order (candidates processed by ascending box id).
//
//  This is the deterministic reference kernel the tests are written against.
//  M2 swaps the resolver for Jolt's swept capsule while keeping this API.
// ===========================================================================
#pragma once

#include <cstdint>
#include <cmath>
#include "world/geometry_world.hpp"
#include "core/simd_branchless.hpp"

namespace gridfall::physics {

using math::Vec3;
using world::GeometryWorld;
using world::kNoBox;

struct MoveParams {
    float radius      = 0.38f;
    float height      = 1.75f;
    float step_height = 0.42f;
    float slope_limit_deg = 50.0f;
    float ground_snap = 0.28f;   // max distance to snap down onto a floor
    uint32_t substeps = 4;
};

struct GroundState {
    bool     contact  = false;
    float    y        = 0.0f;
    Vec3     normal{0.0f, 1.0f, 0.0f, 0.0f};
    uint32_t box      = kNoBox;
    uint8_t  material = 0;
};

struct MoveResult {
    bool        wall_hit   = false;
    uint32_t    wall_box   = kNoBox;
    bool        stepped_up = false;
    bool        ceiling    = false;
    GroundState ground{};
};

class CapsuleMover {
public:
    // Move `feet` by `delta` (metres, already scaled by the caller's time group).
    // Mutates feet; returns what happened so gameplay can react (footstep noise,
    // landing impact, wall-slide audio).
    static MoveResult move(const GeometryWorld& w, Vec3& feet, Vec3 delta, const MoveParams& p) noexcept {
        MoveResult res{};
        const uint32_t substeps = p.substeps == 0 ? 1u : p.substeps;
        const float sx = delta.x / static_cast<float>(substeps);
        const float sz = delta.z / static_cast<float>(substeps);

        // Feet are never allowed below the world floor plane for the greybox.
        for (uint32_t i = 0; i < substeps; ++i) {
            feet.x += sx;
            feet.z += sz;
            resolve_horizontal(w, feet, p, res);
        }

        // Vertical: integrate, then snap onto the highest support beneath us.
        // The support search is bounded above by the pre-move feet height so we
        // can never teleport upward onto a ledge (that is step-up's job), and
        // bounded below by the snap distance so we can fall off edges cleanly.
        const float y_before = feet.y;
        feet.y += delta.y;
        resolve_vertical(w, feet, y_before, p, res);

        if (feet.y < 0.0f) {
            feet.y = 0.0f;
            res.ground.contact = true;
            res.ground.y = 0.0f;
            res.ground.normal = {0.0f, 1.0f, 0.0f, 0.0f};
        }
        return res;
    }

private:
    // Highest box top under the capsule's XZ disc that is at or below `ceil`.
    [[nodiscard]] static bool highest_support_under(const GeometryWorld& w, float x, float z, float radius,
                                                    float upper, float lower, uint32_t& box, float& top) noexcept {
        bool found = false;
        float best = lower;
        w.for_each_near(x, z, radius + 0.05f, [&](uint32_t id) {
            if (!(w.box_flags(id) & world::flags::Solid)) return;
            const Vec3 mn = w.box_min(id);
            const Vec3 mx = w.box_max(id);
            const float cx = std::min(std::max(x, mn.x), mx.x);
            const float cz = std::min(std::max(z, mn.z), mx.z);
            const float dx = x - cx, dz = z - cz;
            if (dx * dx + dz * dz > radius * radius) return;      // not under the disc
            if (mx.y > upper || mx.y < lower) return;             // outside the support band
            if (mx.y >= best) {
                best = mx.y;
                box = id;
                found = true;
            }
        });
        top = best;
        return found;
    }

    [[nodiscard]] static bool overlaps_solid(const GeometryWorld& w, float x, float z, float radius,
                                             float y_lo, float y_hi) noexcept {
        bool blocked = false;
        w.for_each_near(x, z, radius + 0.05f, [&](uint32_t id) {
            if (blocked) return;
            if (!(w.box_flags(id) & world::flags::Solid)) return;
            const Vec3 mn = w.box_min(id);
            const Vec3 mx = w.box_max(id);
            if (mx.y <= y_lo + 0.01f || mn.y >= y_hi - 0.01f) return;   // no vertical overlap
            const float cx = std::min(std::max(x, mn.x), mx.x);
            const float cz = std::min(std::max(z, mn.z), mx.z);
            const float dx = x - cx, dz = z - cz;
            if (dx * dx + dz * dz < radius * radius * 0.998f) blocked = true;
        });
        return blocked;
    }

    static void resolve_horizontal(const GeometryWorld& w, Vec3& feet, const MoveParams& p, MoveResult& res) noexcept {
        // Collect candidates once, then resolve in ascending id order for determinism.
        uint32_t ids[64];
        uint32_t n = 0;
        w.for_each_near(feet.x, feet.z, p.radius + 0.1f, [&](uint32_t id) {
            if (n < 64) ids[n++] = id;
        });
        // local insertion sort (n is tiny and this is branch-predictable)
        for (uint32_t i = 1; i < n; ++i) {
            const uint32_t v = ids[i];
            int32_t j = static_cast<int32_t>(i) - 1;
            while (j >= 0 && ids[j] > v) { ids[j + 1] = ids[j]; --j; }
            ids[j + 1] = v;
        }

        for (uint32_t k = 0; k < n; ++k) {
            const uint32_t id = ids[k];
            if (!(w.box_flags(id) & world::flags::Solid)) continue;
            const Vec3 mn = w.box_min(id);
            const Vec3 mx = w.box_max(id);
            // Body span, excluding the small step-up tolerance at the bottom.
            const float body_lo = feet.y + 0.02f;
            const float body_hi = feet.y + p.height;
            if (mx.y <= body_lo || mn.y >= body_hi) continue;

            const float cx = std::min(std::max(feet.x, mn.x), mx.x);
            const float cz = std::min(std::max(feet.z, mn.z), mx.z);
            const float dx = feet.x - cx;
            const float dz = feet.z - cz;
            const float d2 = dx * dx + dz * dz;
            if (d2 >= p.radius * p.radius) continue;

            // --- step-up: is this a low ledge we can mount? -------------------
            const float rise = mx.y - feet.y;
            if (rise > 0.0f && rise <= p.step_height + 1e-3f) {
                const bool headroom = !overlaps_solid(w, feet.x, feet.z, p.radius, mx.y + 0.02f, mx.y + p.height);
                if (headroom) {
                    feet.y = mx.y;
                    res.stepped_up = true;
                    res.ground.contact = true;
                    res.ground.y = mx.y;
                    res.ground.box = id;
                    res.ground.material = static_cast<uint8_t>(w.material(id));
                    continue;
                }
            }

            // --- otherwise push out along the horizontal contact normal --------
            res.wall_hit = true;
            res.wall_box = id;
            if (d2 > 1e-8f) {
                const float d = std::sqrt(d2);
                const float push = p.radius - d;
                feet.x += (dx / d) * push;
                feet.z += (dz / d) * push;
            } else {
                // Degenerate: centre exactly inside the box. Push out on the
                // shallowest axis so the result stays deterministic.
                const float to_min_x = feet.x - mn.x, to_max_x = mx.x - feet.x;
                const float to_min_z = feet.z - mn.z, to_max_z = mx.z - feet.z;
                const float m = std::min(std::min(to_min_x, to_max_x), std::min(to_min_z, to_max_z));
                if (m == to_min_x)      feet.x = mn.x - p.radius;
                else if (m == to_max_x) feet.x = mx.x + p.radius;
                else if (m == to_min_z) feet.z = mn.z - p.radius;
                else                    feet.z = mx.z + p.radius;
            }
        }
    }

    static void resolve_vertical(const GeometryWorld& w, Vec3& feet, float y_before,
                                 const MoveParams& p, MoveResult& res) noexcept {
        uint32_t box = kNoBox;
        float top = 0.0f;
        // Landing / standing: highest support in [feet - snap, y_before + eps].
        if (highest_support_under(w, feet.x, feet.z, p.radius, y_before + 0.02f,
                                  feet.y - p.ground_snap, box, top)) {
            feet.y = top;
            res.ground.contact = true;
            res.ground.y = top;
            res.ground.box = box;
            res.ground.material = static_cast<uint8_t>(w.material(box));
            res.ground.normal = {0.0f, 1.0f, 0.0f, 0.0f};
        }
        // Ceiling: do not let the head enter geometry.
        const float head = feet.y + p.height;
        w.for_each_near(feet.x, feet.z, p.radius + 0.05f, [&](uint32_t id) {
            if (!(w.box_flags(id) & world::flags::Solid)) return;
            const Vec3 mn = w.box_min(id);
            const Vec3 mx = w.box_max(id);
            if (mn.y < head - 0.001f || mn.y > head + p.height) return;
            const float cx = std::min(std::max(feet.x, mn.x), mx.x);
            const float cz = std::min(std::max(feet.z, mn.z), mx.z);
            const float dx = feet.x - cx, dz = feet.z - cz;
            if (dx * dx + dz * dz < p.radius * p.radius) {
                feet.y = mn.y - p.height;
                res.ceiling = true;
            }
        });
        if (!res.ground.contact) {
            res.ground = GroundState{};   // airborne: no stale ground data
        }
    }
};

} // namespace gridfall::physics
