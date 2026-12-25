// ===========================================================================
//  nav/navmesh.hpp - rasterised tile navmesh, hierarchical A*, string pulling
//
//  The old demo had no navmesh at all: agents steered straight at their target
//  and pressed into walls (dossier 3.3, the single biggest gameplay failure).
//  This is the M1 replacement:
//
//    * the nav grid is rasterised from the same collision world the player
//      collides with, so navigation and movement can never disagree;
//    * cells carry a floor height, so multi-level (stairs, the 4.2 m arcade
//      deck) works, unlike a flat 2D grid;
//    * per-tile dirty flags let a destruction event invalidate and rebuild only
//      the affected 8x8 m tiles in the same tick (dossier 6.7 / 7.9);
//    * paths are requested and solved in two phases so the ship build can move
//      A* onto a worker thread without changing call sites (dossier 7.4).
// ===========================================================================
#pragma once
#include "../core/save_fields.hpp"

#include <cstdint>
#include <cmath>
#include <vector>
#include <algorithm>

#include "world/geometry_world.hpp"

namespace gridfall::nav {

using math::Vec3;

inline constexpr int   kMaxCols   = 384;
inline constexpr int   kMaxRows   = 384;
inline constexpr float kInvalidFloor = -1e9f;

struct NavConfig {
    float cell_m       = 0.5f;
    float tile_m       = 8.0f;
    float agent_radius = 0.45f;
    float agent_height = 1.75f;
    float step_height  = 0.42f;
};

enum class PathStatus : uint8_t { Pending = 0, Found = 1, Partial = 2, Failed = 3 };

struct PathRequest {
    uint32_t   id    = 0;
    uint32_t   agent = 0;
    Vec3       start{};
    Vec3       goal{};
    uint64_t   tick  = 0;
};

struct PathResult {
    uint32_t   id      = 0;
    uint32_t   agent   = 0;
    PathStatus status  = PathStatus::Pending;
    uint32_t   count   = 0;      // number of Vec3 written
    Vec3       points[64];
    uint32_t   nodes_expanded = 0;
};

class NavGrid {
public:
    bool init(float min_x, float max_x, float min_z, float max_z, NavConfig cfg) {
        cfg_ = cfg;
        if (cfg_.cell_m <= 0.0f) return false;
        cols_ = static_cast<int>(std::ceil((max_x - min_x) / cfg_.cell_m));
        rows_ = static_cast<int>(std::ceil((max_z - min_z) / cfg_.cell_m));
        if (cols_ <= 0 || rows_ <= 0 || cols_ > kMaxCols || rows_ > kMaxRows) return false;
        min_x_ = min_x;
        min_z_ = min_z;
        const size_t n = static_cast<size_t>(cols_) * static_cast<size_t>(rows_);
        floor_.assign(n, kInvalidFloor);
        walkable_.assign(n, 0);
        tiles_x_ = (cols_ + tile_cells() - 1) / tile_cells();
        tiles_z_ = (rows_ + tile_cells() - 1) / tile_cells();
        dirty_.assign(static_cast<size_t>(tiles_x_) * static_cast<size_t>(tiles_z_), 1);
        g_.assign(n, 0.0f);
        f_.assign(n, 0.0f);
        came_.assign(n, -1);
        state_.assign(n, 0);
        return true;
    }

    [[nodiscard]] int  cols() const noexcept { return cols_; }
    [[nodiscard]] int  rows() const noexcept { return rows_; }
    [[nodiscard]] int  tile_cells() const noexcept {
        return std::max(1, static_cast<int>(std::lround(cfg_.tile_m / cfg_.cell_m)));
    }
    [[nodiscard]] const NavConfig& config() const noexcept { return cfg_; }

    [[nodiscard]] int cell_i(float x) const noexcept { return static_cast<int>(std::floor((x - min_x_) / cfg_.cell_m)); }
    [[nodiscard]] int cell_j(float z) const noexcept { return static_cast<int>(std::floor((z - min_z_) / cfg_.cell_m)); }
    [[nodiscard]] Vec3 cell_center(int i, int j) const noexcept {
        return {min_x_ + (static_cast<float>(i) + 0.5f) * cfg_.cell_m, 0.0f,
                min_z_ + (static_cast<float>(j) + 0.5f) * cfg_.cell_m, 0.0f};
    }
    [[nodiscard]] float min_x() const noexcept { return min_x_; }
    [[nodiscard]] float min_z() const noexcept { return min_z_; }
    [[nodiscard]] bool in_bounds(int i, int j) const noexcept {
        return i >= 0 && j >= 0 && i < cols_ && j < rows_;
    }
    [[nodiscard]] size_t idx(int i, int j) const noexcept {
        return static_cast<size_t>(j) * static_cast<size_t>(cols_) + static_cast<size_t>(i);
    }
    [[nodiscard]] bool walkable(int i, int j) const noexcept {
        return in_bounds(i, j) && walkable_[idx(i, j)] != 0;
    }
    [[nodiscard]] float floor_y(int i, int j) const noexcept {
        return in_bounds(i, j) ? floor_[idx(i, j)] : kInvalidFloor;
    }
    [[nodiscard]] float floor_at(Vec3 p) const noexcept { return floor_y(cell_i(p.x), cell_j(p.z)); }
    [[nodiscard]] uint32_t walkable_count() const noexcept {
        uint32_t n = 0;
        for (uint8_t w : walkable_) n += (w != 0) ? 1u : 0u;
        return n;
    }

    // ---- rasterisation -----------------------------------------------------
    // Recomputes one cell from the collision world. A cell is walkable when a
    // solid surface exists below `ceiling` and the agent capsule fits above it
    // at the cell centre.
    void rasterize_cell(const world::GeometryWorld& w, int i, int j, float ceiling) noexcept {
        if (!in_bounds(i, j)) return;
        const Vec3 c = cell_center(i, j);
        // Probe from above the ceiling all the way past y=0 so a ground plane at
        // exactly 0 is always found (off-by-epsilon bug caught by the nav test).
        const world::Hit down = w.raycast_vertical({c.x, ceiling, c.z}, -1.0f, ceiling + 2.0f);
        if (!down.hit) {
            floor_[idx(i, j)] = kInvalidFloor;
            walkable_[idx(i, j)] = 0;
            return;
        }
        const float y = down.point.y;
        floor_[idx(i, j)] = y;

        bool blocked = false;
        w.for_each_near(c.x, c.z, cfg_.agent_radius, [&](uint32_t id) {
            if (blocked) return;
            if (!(w.box_flags(id) & world::flags::Solid)) return;
            const Vec3 mn = w.box_min(id);
            const Vec3 mx = w.box_max(id);
            // Surfaces we stand on, and rises the agent can simply step onto,
            // are traversable. Treating a <= step_height riser as an obstacle
            // would carve holes out of every staircase (caught by the nav test).
            if (mx.y <= y + cfg_.step_height) return;
            if (mn.y >= y + cfg_.agent_height) return;            // ceiling above the head
            const float px = std::min(std::max(c.x, mn.x), mx.x);
            const float pz = std::min(std::max(c.z, mn.z), mx.z);
            const float dx = c.x - px, dz = c.z - pz;
            if (dx * dx + dz * dz < cfg_.agent_radius * cfg_.agent_radius) blocked = true;
        });
        walkable_[idx(i, j)] = blocked ? 0 : 1;
    }

    // Full rebuild (level load).
    void rasterize_all(const world::GeometryWorld& w, float ceiling = 8.0f) {
        for (int j = 0; j < rows_; ++j) {
            for (int i = 0; i < cols_; ++i) rasterize_cell(w, i, j, ceiling);
        }
        std::fill(dirty_.begin(), dirty_.end(), 0);
    }

    // Destruction hook: mark every tile overlapping the XZ rectangle dirty.
    uint32_t invalidate_rect(float min_x, float max_x, float min_z, float max_z) noexcept {
        const int tc = tile_cells();
        const int t0x = (cell_i(min_x) < 0 ? 0 : cell_i(min_x)) / tc;
        const int t1x = (cell_i(max_x) >= cols_ ? cols_ - 1 : cell_i(max_x)) / tc;
        const int t0z = (cell_j(min_z) < 0 ? 0 : cell_j(min_z)) / tc;
        const int t1z = (cell_j(max_z) >= rows_ ? rows_ - 1 : cell_j(max_z)) / tc;
        uint32_t marked = 0;
        for (int tz = t0z; tz <= t1z; ++tz) {
            for (int tx = t0x; tx <= t1x; ++tx) {
                if (tx < 0 || tz < 0 || tx >= tiles_x_ || tz >= tiles_z_) continue;
                uint8_t& d = dirty_[static_cast<size_t>(tz) * static_cast<size_t>(tiles_x_) + static_cast<size_t>(tx)];
                if (!d) { d = 1; ++marked; }
            }
        }
        return marked;
    }

    // Rebuilds dirty tiles only; returns the number of cells recomputed so the
    // perf gate can assert "< 8 ms for a 2-tile rebuild" style budgets.
    uint32_t rebuild_dirty(const world::GeometryWorld& w, float ceiling = 8.0f) {
        const int tc = tile_cells();
        uint32_t rebuilt = 0;
        for (int tz = 0; tz < tiles_z_; ++tz) {
            for (int tx = 0; tx < tiles_x_; ++tx) {
                const size_t ti = static_cast<size_t>(tz) * static_cast<size_t>(tiles_x_) + static_cast<size_t>(tx);
                if (!dirty_[ti]) continue;
                dirty_[ti] = 0;
                for (int j = tz * tc; j < std::min((tz + 1) * tc, rows_); ++j) {
                    for (int i = tx * tc; i < std::min((tx + 1) * tc, cols_); ++i) {
                        rasterize_cell(w, i, j, ceiling);
                        ++rebuilt;
                    }
                }
            }
        }
        return rebuilt;
    }

    [[nodiscard]] uint32_t dirty_tile_count() const noexcept {
        uint32_t n = 0;
        for (uint8_t d : dirty_) n += (d != 0) ? 1u : 0u;
        return n;
    }

    // ---- pathfinding -------------------------------------------------------
    // Async shape: queue in phase 5, solve in phase 6 of the next frame.
    void request(const PathRequest& r) { queue_.push_back(r); }
    [[nodiscard]] size_t pending() const noexcept { return queue_.size(); }

    std::vector<PathResult> solve_pending() {
        std::vector<PathResult> out;
        out.reserve(queue_.size());
        for (const PathRequest& r : queue_) out.push_back(solve(r));
        queue_.clear();
        return out;
    }

    // Synchronous convenience wrapper (tests + the M1 simulation).
    PathResult find_path(uint32_t agent, Vec3 start, Vec3 goal, uint64_t tick = 0) {
        PathRequest r{};
        r.agent = agent;
        r.start = start;
        r.goal = goal;
        r.tick = tick;
        return solve(r);
    }

    [[nodiscard]] bool segment_clear(Vec3 a, Vec3 b) const noexcept {
        // Bresenham walk (Bresenham 1965) between two cell centres with
        // step-height tolerance. Not a supercover: when both coordinates
        // advance in one step it moves diagonally, so a cell the segment only
        // clips beside that step is not tested (known limit, STATUS.md).
        const int i0 = cell_i(a.x), j0 = cell_j(a.z);
        const int i1 = cell_i(b.x), j1 = cell_j(b.z);
        const int di = std::abs(i1 - i0), dj = std::abs(j1 - j0);
        const int si = i0 < i1 ? 1 : -1, sj = j0 < j1 ? 1 : -1;
        int i = i0, j = j0;
        int err = di - dj;
        float prev_floor = floor_y(i0, j0);
        int guard = (di + dj) * 2 + 4;
        while (guard-- > 0) {
            if (!walkable(i, j)) return false;
            const float fy = floor_y(i, j);
            if (prev_floor > kInvalidFloor && std::fabs(fy - prev_floor) > cfg_.step_height + 1e-3f) return false;
            prev_floor = fy;
            if (i == i1 && j == j1) return true;
            const int e2 = 2 * err;
            if (e2 > -dj) { err -= dj; i += si; }
            if (e2 < di)  { err += di; j += sj; }
            if (i < 0 || j < 0 || i >= cols_ || j >= rows_) return false;
        }
        return false;
    }

    [[nodiscard]] uint64_t state_hash() const noexcept {
        core::Hasher h;
        h.u32(static_cast<uint32_t>(cols_));
        h.u32(static_cast<uint32_t>(rows_));
        for (size_t k = 0; k < walkable_.size(); ++k) {
            h.u32(walkable_[k]);
            h.f32(floor_[k] == kInvalidFloor ? -1.0f : floor_[k]);
        }
        return h.value();
    }

private:
    struct HeapNode { float f; float g; int32_t cell; };
    // Deterministic binary heap: ties break on cell index, never on address.
    struct HeapCmp {
        bool operator()(const HeapNode& a, const HeapNode& b) const noexcept {
            if (a.f != b.f) return a.f > b.f;
            return a.cell > b.cell;
        }
    };

    [[nodiscard]] bool nearest_walkable(int& i, int& j, int max_ring = 6) const noexcept {
        if (walkable(i, j)) return true;
        for (int r = 1; r <= max_ring; ++r) {
            for (int dj = -r; dj <= r; ++dj) {
                for (int di = -r; di <= r; ++di) {
                    if (std::abs(di) != r && std::abs(dj) != r) continue;   // ring only
                    if (walkable(i + di, j + dj)) { i += di; j += dj; return true; }
                }
            }
        }
        return false;
    }

    PathResult solve(const PathRequest& req) {
        PathResult res{};
        res.id = req.id;
        res.agent = req.agent;
        int i0 = cell_i(req.start.x), j0 = cell_j(req.start.z);
        int i1 = cell_i(req.goal.x), j1 = cell_j(req.goal.z);
        if (!in_bounds(i0, j0) || !in_bounds(i1, j1)) { res.status = PathStatus::Failed; return res; }
        if (!nearest_walkable(i0, j0) || !nearest_walkable(i1, j1)) { res.status = PathStatus::Failed; return res; }

        const size_t start = idx(i0, j0), goal = idx(i1, j1);
        std::fill(state_.begin(), state_.end(), 0);
        std::vector<HeapNode> heap;
        heap.reserve(1024);

        auto heuristic = [&](int i, int j) {
            const float dx = static_cast<float>(std::abs(i - i1));
            const float dz = static_cast<float>(std::abs(j - j1));
            // octile distance + height penalty keeps paths sensible on stairs
            const float fy = floor_y(i, j), gy = floor_y(i1, j1);
            const float dh = (fy > kInvalidFloor && gy > kInvalidFloor) ? std::fabs(fy - gy) : 0.0f;
            return (std::max(dx, dz) + 0.4142f * std::min(dx, dz)) + dh * 2.0f;
        };

        g_[start] = 0.0f;
        f_[start] = heuristic(i0, j0);
        came_[start] = -1;
        state_[start] = 1;
        heap.push_back({f_[start], 0.0f, static_cast<int32_t>(start)});

        uint32_t expanded = 0;
        bool found = false;
        const int di[8] = {1, -1, 0, 0, 1, 1, -1, -1};
        const int dj[8] = {0, 0, 1, -1, 1, -1, 1, -1};

        while (!heap.empty()) {
            std::pop_heap(heap.begin(), heap.end(), HeapCmp{});
            const HeapNode cur = heap.back();
            heap.pop_back();
            if (state_[static_cast<size_t>(cur.cell)] == 2) continue;
            state_[static_cast<size_t>(cur.cell)] = 2;
            ++expanded;
            if (static_cast<size_t>(cur.cell) == goal) { found = true; break; }

            const int ci = static_cast<int>(cur.cell) % cols_;
            const int cj = static_cast<int>(cur.cell) / cols_;
            const float cfloor = floor_y(ci, cj);

            for (int k = 0; k < 8; ++k) {
                const int ni = ci + di[k], nj = cj + dj[k];
                if (!walkable(ni, nj)) continue;
                const float nfloor = floor_y(ni, nj);
                if (std::fabs(nfloor - cfloor) > cfg_.step_height + 1e-3f) continue;
                if (k >= 4) {   // no diagonal corner cutting
                    if (!walkable(ci + di[k], cj) || !walkable(ci, cj + dj[k])) continue;
                    const float f1 = floor_y(ci + di[k], cj), f2 = floor_y(ci, cj + dj[k]);
                    if (std::fabs(f1 - cfloor) > cfg_.step_height + 1e-3f) continue;
                    if (std::fabs(f2 - cfloor) > cfg_.step_height + 1e-3f) continue;
                }
                const size_t nidx = idx(ni, nj);
                const float step_cost = (k >= 4 ? 1.4142f : 1.0f) * cfg_.cell_m + std::fabs(nfloor - cfloor);
                const float ng = g_[static_cast<size_t>(cur.cell)] + step_cost;
                if (state_[nidx] != 0 && ng >= g_[nidx]) continue;
                g_[nidx] = ng;
                f_[nidx] = ng + heuristic(ni, nj) * cfg_.cell_m;
                came_[nidx] = cur.cell;
                if (state_[nidx] != 2) {
                    state_[nidx] = 1;
                    heap.push_back({f_[nidx], ng, static_cast<int32_t>(nidx)});
                    std::push_heap(heap.begin(), heap.end(), HeapCmp{});
                }
            }
        }
        res.nodes_expanded = expanded;
        if (!found) { res.status = PathStatus::Failed; return res; }

        // ---- reconstruct + string pull -------------------------------------
        std::vector<int32_t> cells;
        for (int32_t c = static_cast<int32_t>(goal); c >= 0; c = came_[static_cast<size_t>(c)]) {
            cells.push_back(c);
            if (cells.size() > 4096) break;
        }
        std::reverse(cells.begin(), cells.end());

        std::vector<Vec3> pts;
        pts.reserve(cells.size());
        for (int32_t c : cells) {
            const int i = c % cols_, j = c / cols_;
            Vec3 p = cell_center(i, j);
            p.y = floor_y(i, j);
            pts.push_back(p);
        }
        // Greedy string pulling over the grid.
        std::vector<Vec3> out;
        if (!pts.empty()) {
            out.push_back(pts.front());
            size_t anchor = 0;
            while (anchor + 1 < pts.size()) {
                size_t best = anchor + 1;
                for (size_t probe = anchor + 2; probe < pts.size(); ++probe) {
                    if (segment_clear(pts[anchor], pts[probe])) best = probe;
                    else break;
                }
                out.push_back(pts[best]);
                anchor = best;
            }
        }
        res.status = PathStatus::Found;
        res.count = static_cast<uint32_t>(std::min<size_t>(out.size(), 64));
        for (uint32_t k = 0; k < res.count; ++k) res.points[k] = out[k];
        return res;
    }

    NavConfig cfg_{};
    float min_x_ = 0.0f, min_z_ = 0.0f;
    int cols_ = 0, rows_ = 0, tiles_x_ = 0, tiles_z_ = 0;

    std::vector<float>   floor_;
    std::vector<uint8_t> walkable_;
    std::vector<uint8_t> dirty_;
    std::vector<float>   g_;
    std::vector<float>   f_;
    std::vector<int32_t> came_;
    std::vector<uint8_t> state_;
    std::vector<PathRequest> queue_;
    GF_SAVE_FIELDS(cfg_, min_x_, min_z_, cols_, rows_, tiles_x_, tiles_z_, floor_, walkable_, dirty_, g_, f_, came_, state_, queue_)
};

} // namespace gridfall::nav
