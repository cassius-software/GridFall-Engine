// tools/levels/navscan.cpp - how long do the C++ AI's paths get on a mission map?
//
// The C++ AI keeps 16 corners of each planned path (ai::AgentScratch::path), while
// nav::PathResult carries up to 64. Before r3 a longer path was copied past the array and
// corrupted the agent; since r3 (F23) the agent keeps the first 16 corners, marks the path
// cut and re-plans, so a long route is safe but walked in legs. This measures how long the
// routes get: it runs the engine's own nav::NavGrid::find_path (the real rasteriser, A* and
// string-pull) on the compiled mission, from each AI start read on stdin ("name x z" per
// line: agents, patrol points, spawn portals) to every walkable cell on a step x step cell
// grid, and reports the worst. The AI also plans from wherever it stands, so this is a
// sample, not a bound. A dev aid, not a gate.
//
//   g++ -std=c++20 -O2 -I src tools/levels/navscan.cpp -o build/navscan
//   python3 tools/levels/build_m2.py --ai-starts | ./build/navscan content/missions/bin/m2_alley_trap_phoenix.gmb 8
//
// Exit 0 when no path exceeds the limit (default 16: the paths the AI cuts), 1 when one does (each offender is printed), 2 on
// a usage or load error. Clean-room: written from scratch for this engine.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "core/config.hpp"
#include "sim/simulation.hpp"

using namespace gridfall;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: navscan <mission.gmb> [step_cells=8] [limit=16] < starts\n");
        return 2;
    }
    const int step = argc > 2 ? std::atoi(argv[2]) : 8;
    const uint32_t limit = argc > 3 ? static_cast<uint32_t>(std::atoi(argv[3])) : 16u;
    core::Config cfg;
    if (!cfg.load("content/data/gameplay.cfg")) { std::fprintf(stderr, "navscan: no gameplay.cfg (run from the repo root)\n"); return 2; }
    static sim::Simulation s;
    s.set_winters_files(0x3FF);
    if (!s.init(cfg, argv[1])) { std::fprintf(stderr, "navscan: cannot load %s\n", argv[1]); return 2; }
    auto& nav = const_cast<nav::NavGrid&>(s.navmesh());

    std::vector<math::Vec3> cells;
    for (int j = step / 2; j < nav.rows(); j += step)
        for (int i = step / 2; i < nav.cols(); i += step)
            if (nav.walkable(i, j)) { math::Vec3 c = nav.cell_center(i, j); c.y = nav.floor_y(i, j); cells.push_back(c); }
    std::vector<signed char> reach(cells.size(), -1);   // -1 unknown, 0 off the AI's island, 1 on it

    char name[96];
    float x = 0.0f, z = 0.0f;
    uint32_t worst_all = 0;
    int starts = 0, over_all = 0, solved = 0;
    while (std::scanf("%95s %f %f", name, &x, &z) == 3) {
        ++starts;
        const math::Vec3 a{x, 0.0f, z};
        uint32_t worst = 0;
        math::Vec3 wq{};
        int over = 0;
        for (size_t k = 0; k < cells.size(); ++k) {
            if (reach[k] == 0) continue;              // every AI start is on one island (missionkit nav lint)
            const nav::PathResult pr = nav.find_path(0, a, cells[k], 0);
            if (pr.status != nav::PathStatus::Found) { if (reach[k] < 0) reach[k] = 0; continue; }
            reach[k] = 1;
            ++solved;
            if (pr.count > worst) { worst = pr.count; wq = cells[k]; }
            if (pr.count > limit) {
                ++over;
                if (over <= 3) {
                    std::printf("  OVER %s -> (%.2f, %.2f): %u points |", name, cells[k].x, cells[k].z, pr.count);
                    for (uint32_t q = 0; q < pr.count; ++q) std::printf(" %.1f,%.1f", pr.points[q].x, pr.points[q].z);
                    std::printf("\n");
                }
            }
        }
        if (worst > worst_all) worst_all = worst;
        over_all += over;
        if (over) std::printf("  %-22s worst %2u points (to %.1f, %.1f), %d paths over %u\n", name, worst, wq.x, wq.z, over, limit);
    }
    int on = 0;
    for (signed char r : reach) on += r == 1;
    std::printf("navscan %s: %d AI starts x %d reachable cells (every %d cells), %d paths, longest %u points, %d over %u\n",
                argv[1], starts, on, step, solved, worst_all, over_all, limit);
    return over_all ? 1 : (starts ? 0 : 2);
}
