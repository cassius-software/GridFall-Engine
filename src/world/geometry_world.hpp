// ===========================================================================
//  world/geometry_world.hpp - static collision geometry + uniform spatial hash
//
//  One authoritative static world for M1: axis-aligned convex blocks with a
//  material and role flags, backed by a 4 m uniform hash grid so that rays
//  (AI sight, ballistics, audio) and capsule sweeps never do an O(N) scan.
//  The old demo's O(agents x chunks) LOS loop is explicitly not repeated.
//
//  The shipping path swaps the AABB set for Jolt convex compounds and a BVH
//  (dossier 7.7); this header is the deterministic reference implementation the
//  tests are written against, and the seam where the Jolt adapter plugs in.
// ===========================================================================
#pragma once
#include "../core/save_fields.hpp"

#include <array>
#include <cstdint>
#include <cstddef>
#include <cmath>
#include <cstring>
#include <vector>
#include <algorithm>

#include "../core/simd_branchless.hpp"
#include "../core/hash.hpp"

namespace gridfall::world {

using math::Vec3;

enum class Material : uint8_t {
    Glass = 0,
    Drywall,
    Concrete,
    Steel,
    Bedrock,
    Count
};

namespace flags {
inline constexpr uint8_t Solid        = 1u << 0;  // blocks movement
inline constexpr uint8_t Destructible = 1u << 1;  // may be removed by destruction
inline constexpr uint8_t LightSource  = 1u << 2;  // contributes to local light level
inline constexpr uint8_t SoundPortal  = 1u << 3;  // wall that gates acoustic propagation
inline constexpr uint8_t Cover        = 1u << 4;  // counts as tactical cover
inline constexpr uint8_t Structural   = 1u << 5;  // load-bearing member of a structure graph
} // namespace flags

inline constexpr uint32_t kMaxBoxes  = 2048;
inline constexpr uint32_t kNoBox     = 0xFFFFFFFFu;

// World extent for the hash grid (metres). The Rainline greybox fits easily;
// a streamed district would swap this for a hierarchical grid (dossier 7.16).
inline constexpr float kGridOrigin   = -64.0f;
inline constexpr float kGridCellSize = 4.0f;
inline constexpr int   kGridDim      = 32;   // 32 * 4 m = 128 m per axis
inline constexpr int   kGridCells    = kGridDim * kGridDim;

struct Hit {
    bool     hit      = false;
    float    t        = 0.0f;     // distance along the ray
    uint32_t box      = kNoBox;
    uint8_t  material = 0;
    Vec3     point{};
    Vec3     normal{0.0f, 1.0f, 0.0f};
};

class GeometryWorld {
public:
    GeometryWorld() = default;

    void clear() noexcept {
        count_ = 0;
        for (auto& c : cells_) c.clear();
        hash_ = 0;
    }

    uint32_t add_box(Vec3 mn, Vec3 mx, Material m, uint8_t f, uint32_t member_id = kNoBox) noexcept {
        if (count_ >= kMaxBoxes) return kNoBox;
        const uint32_t id = count_++;
        mn_x_[id] = std::min(mn.x, mx.x);
        mn_y_[id] = std::min(mn.y, mx.y);
        mn_z_[id] = std::min(mn.z, mx.z);
        mx_x_[id] = std::max(mn.x, mx.x);
        mx_y_[id] = std::max(mn.y, mx.y);
        mx_z_[id] = std::max(mn.z, mx.z);
        material_[id] = static_cast<uint8_t>(m);
        flags_[id] = f;
        active_[id] = 1;
        member_[id] = member_id;

        const int cx0 = cell_x(mn_x_[id]), cx1 = cell_x(mx_x_[id]);
        const int cz0 = cell_z(mn_z_[id]), cz1 = cell_z(mx_z_[id]);
        for (int cz = cz0; cz <= cz1; ++cz) {
            for (int cx = cx0; cx <= cx1; ++cx) {
                if (cx < 0 || cx >= kGridDim || cz < 0 || cz >= kGridDim) continue;
                cells_[cz * kGridDim + cx].push_back(id);
            }
        }
        return id;
    }

    void set_active(uint32_t id, bool active) noexcept {
        if (id < count_) active_[id] = active ? 1 : 0;
    }
    [[nodiscard]] bool active(uint32_t id) const noexcept { return id < count_ && active_[id] != 0; }
    [[nodiscard]] uint32_t count() const noexcept { return count_; }

    [[nodiscard]] Vec3 box_min(uint32_t id) const noexcept { return {mn_x_[id], mn_y_[id], mn_z_[id], 0.0f}; }
    [[nodiscard]] Vec3 box_max(uint32_t id) const noexcept { return {mx_x_[id], mx_y_[id], mx_z_[id], 0.0f}; }
    [[nodiscard]] Material material(uint32_t id) const noexcept { return static_cast<Material>(material_[id]); }
    [[nodiscard]] uint8_t box_flags(uint32_t id) const noexcept { return flags_[id]; }
    [[nodiscard]] uint32_t member(uint32_t id) const noexcept { return member_[id]; }
    [[nodiscard]] const uint8_t* material_table() const noexcept { return material_.data(); }

    // ---- spatial hash -----------------------------------------------------
    static int cell_x(float x) noexcept { return static_cast<int>(std::floor((x - kGridOrigin) / kGridCellSize)); }
    static int cell_z(float z) noexcept { return static_cast<int>(std::floor((z - kGridOrigin) / kGridCellSize)); }

    [[nodiscard]] const std::vector<uint32_t>& cell_at(int cx, int cz) const noexcept {
        static const std::vector<uint32_t> kEmpty;
        if (cx < 0 || cx >= kGridDim || cz < 0 || cz >= kGridDim) return kEmpty;
        return cells_[cz * kGridDim + cx];
    }

    // Calls fn(id) for every candidate near the XZ point within `radius`.
    template <class Fn>
    void for_each_near(float x, float z, float radius, Fn&& fn) const {
        const int cx0 = cell_x(x - radius), cx1 = cell_x(x + radius);
        const int cz0 = cell_z(z - radius), cz1 = cell_z(z + radius);
        for (int cz = cz0; cz <= cz1; ++cz) {
            for (int cx = cx0; cx <= cx1; ++cx) {
                for (const uint32_t id : cell_at(cx, cz)) {
                    if (!active_[id]) continue;
                    fn(id);
                }
            }
        }
    }

    // ---- ray queries (AI sight, ballistics, audio occlusion) --------------
    // Slab test against one box. Returns true and sets t_enter if the segment
    // [0, t_max] intersects the box.
    [[nodiscard]] inline bool ray_box(uint32_t id, const Vec3& o, const Vec3& inv_d, float t_max,
                                      float& t_enter, int& axis) const noexcept {
        float tmin = 0.0f, tmax = t_max;
        int best_axis = 0;
        const float lo[3] = {mn_x_[id], mn_y_[id], mn_z_[id]};
        const float hi[3] = {mx_x_[id], mx_y_[id], mx_z_[id]};
        const float oo[3] = {o.x, o.y, o.z};
        const float id3[3] = {inv_d.x, inv_d.y, inv_d.z};
        for (int a = 0; a < 3; ++a) {
            float t0 = (lo[a] - oo[a]) * id3[a];
            float t1 = (hi[a] - oo[a]) * id3[a];
            if (t0 > t1) std::swap(t0, t1);
            if (t0 > tmin) { tmin = t0; best_axis = a; }
            if (t1 < tmax) tmax = t1;
            if (tmin > tmax) return false;
        }
        t_enter = tmin;
        axis = best_axis;
        return true;
    }

    // Exact 2D DDA over the hash grid, testing each candidate box on the way.
    // `ignore` skips a box id (used so a character cannot hit itself).
    [[nodiscard]] Hit raycast(Vec3 origin, Vec3 dir, float max_t, uint32_t ignore = kNoBox) const noexcept {
        Hit out{};
        if (math::length_xz(dir) < 1e-6f) {
            // vertical ray: still valid for "is there a floor" checks
            return raycast_vertical(origin, dir.y, max_t, ignore);
        }
        const float invlen = 1.0f / std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
        const Vec3 nd{dir.x * invlen, dir.y * invlen, dir.z * invlen, 0.0f};
        const Vec3 inv_d{1.0f / (std::fabs(nd.x) < 1e-9f ? 1e-9f : nd.x),
                         1.0f / (std::fabs(nd.y) < 1e-9f ? 1e-9f : nd.y),
                         1.0f / (std::fabs(nd.z) < 1e-9f ? 1e-9f : nd.z), 0.0f};

        int cx = cell_x(origin.x);
        int cz = cell_z(origin.z);
        const int step_x = nd.x >= 0.0f ? 1 : -1;
        const int step_z = nd.z >= 0.0f ? 1 : -1;
        auto cell_boundary = [](int c, int step) {
            const float base = kGridOrigin + static_cast<float>(c) * kGridCellSize;
            return step > 0 ? base + kGridCellSize : base;
        };
        float next_x = cell_boundary(cx, step_x);
        float next_z = cell_boundary(cz, step_z);
        float t_max_x = std::fabs(nd.x) < 1e-9f ? 1e30f : (next_x - origin.x) / nd.x;
        float t_max_z = std::fabs(nd.z) < 1e-9f ? 1e30f : (next_z - origin.z) / nd.z;
        const float t_delta_x = std::fabs(nd.x) < 1e-9f ? 1e30f : std::fabs(kGridCellSize / nd.x);
        const float t_delta_z = std::fabs(nd.z) < 1e-9f ? 1e30f : std::fabs(kGridCellSize / nd.z);

        float best = max_t;
        uint32_t best_id = kNoBox;
        int best_axis = 0;
        float cell_entry = 0.0f;

        for (int guard = 0; guard < 4 * kGridDim && cell_entry <= best; ++guard) {
            if (cx >= 0 && cx < kGridDim && cz >= 0 && cz < kGridDim) {
                for (const uint32_t id : cells_[cz * kGridDim + cx]) {
                    if (!active_[id] || id == ignore || !(flags_[id] & flags::Solid)) continue;
                    float t_enter = 0.0f;
                    int axis = 0;
                    if (ray_box(id, origin, inv_d, best, t_enter, axis) && t_enter < best) {
                        best = t_enter;
                        best_id = id;
                        best_axis = axis;
                    }
                }
            }
            if (best_id != kNoBox && best < std::min(t_max_x, t_max_z)) break;
            if (t_max_x < t_max_z) {
                cell_entry = t_max_x;
                cx += step_x;
                t_max_x += t_delta_x;
            } else {
                cell_entry = t_max_z;
                cz += step_z;
                t_max_z += t_delta_z;
            }
        }

        if (best_id != kNoBox && best <= max_t) {
            out.hit = true;
            out.t = best;
            out.box = best_id;
            out.material = material_[best_id];
            out.point = {origin.x + dir.x * invlen * best, origin.y + dir.y * invlen * best, origin.z + dir.z * invlen * best, 0.0f};
            out.normal = {best_axis == 0 ? -static_cast<float>(step_x) * (nd.x > 0 ? 1.0f : -1.0f) : 0.0f,
                          best_axis == 1 ? (nd.y > 0 ? -1.0f : 1.0f) : 0.0f,
                          best_axis == 2 ? -static_cast<float>(step_z) * (nd.z > 0 ? 1.0f : -1.0f) : 0.0f, 0.0f};
        }
        return out;
    }

    // Straight vertical probe (little helper for floor/ceiling tests and nav raster).
    [[nodiscard]] Hit raycast_vertical(Vec3 origin, float dy, float max_t, uint32_t ignore = kNoBox) const noexcept {
        Hit out{};
        if (std::fabs(dy) < 1e-6f) return out;
        const int cx = cell_x(origin.x);
        const int cz = cell_z(origin.z);
        float best = max_t;
        uint32_t best_id = kNoBox;
        const Vec3 inv_d{1e9f, 1.0f / dy, 1e9f, 0.0f};
        if (cx >= 0 && cx < kGridDim && cz >= 0 && cz < kGridDim) {
            for (const uint32_t id : cells_[cz * kGridDim + cx]) {
                if (!active_[id] || id == ignore || !(flags_[id] & flags::Solid)) continue;
                if (origin.x < mn_x_[id] || origin.x > mx_x_[id]) continue;
                if (origin.z < mn_z_[id] || origin.z > mx_z_[id]) continue;
                float t_enter = 0.0f;
                int axis = 0;
                if (ray_box(id, origin, inv_d, best, t_enter, axis) && t_enter < best) {
                    best = t_enter;
                    best_id = id;
                }
            }
        }
        if (best_id != kNoBox && best <= max_t) {
            out.hit = true;
            out.t = best;
            out.box = best_id;
            out.material = material_[best_id];
            out.point = {origin.x, origin.y + best * dy, origin.z, 0.0f};
            out.normal = {0.0f, dy > 0 ? -1.0f : 1.0f, 0.0f, 0.0f};
        }
        return out;
    }

    [[nodiscard]] bool line_blocked(Vec3 a, Vec3 b) const noexcept {
        const Vec3 d = b - a;
        const float dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        if (dist < 1e-5f) return false;
        const Hit h = raycast(a, d, dist - 1e-3f);
        return h.hit;
    }

    // ---- local light level (gameplay: light changes AI detection) ---------
    [[nodiscard]] float light_level(Vec3 p) const noexcept {
        float lum = 0.25f;   // ambient night floor for the rain-soaked district
        for_each_near(p.x, p.z, 10.0f, [&](uint32_t id) {
            if (!(flags_[id] & flags::LightSource)) return;
            const float cx = 0.5f * (mn_x_[id] + mx_x_[id]);
            const float cz = 0.5f * (mn_z_[id] + mx_z_[id]);
            const float dx = p.x - cx, dz = p.z - cz;
            const float d2 = dx * dx + dz * dz;
            lum += 0.55f / (1.0f + d2 * 0.28f);
        });
        return math::branchless_clamp(lum, 0.05f, 1.0f);
    }

    [[nodiscard]] uint64_t state_hash() const noexcept {
        core::Hasher h;
        h.u32(count_);
        for (uint32_t i = 0; i < count_; ++i) {
            h.f32(mn_x_[i]); h.f32(mn_y_[i]); h.f32(mn_z_[i]);
            h.f32(mx_x_[i]); h.f32(mx_y_[i]); h.f32(mx_z_[i]);
            h.u32(material_[i]); h.u32(flags_[i]); h.u32(active_[i]); h.u32(member_[i]);
        }
        return h.value();
    }

private:
    uint32_t count_ = 0;
    uint64_t hash_ = 0;
    std::array<float, kMaxBoxes> mn_x_{}, mn_y_{}, mn_z_{}, mx_x_{}, mx_y_{}, mx_z_{};
    std::array<uint8_t, kMaxBoxes> material_{}, flags_{}, active_{};
    std::array<uint32_t, kMaxBoxes> member_{};
    std::array<std::vector<uint32_t>, kGridCells> cells_{};
    GF_SAVE_FIELDS(count_, hash_, mn_x_, mn_y_, mn_z_, mx_x_, mx_y_, mx_z_, material_, flags_, active_, member_, cells_)
};

} // namespace gridfall::world
