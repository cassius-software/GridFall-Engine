#!/usr/bin/env python3
"""tools/levels/missionkit.py - the shared back half of every generated mission (build_mN.py).

A mission builder (tools/levels/build_m2.py ...) describes its level with the level kit
(levelkit.Level) and a MissionSpec: the stage chain a player walks (ROUTE), which stages the C++
capsule walks too, the scripted C++ player's actions, and the studio bot's actions. This module
does the rest, the same way for every mission:

    lint(L, spec)          static checks + a stage-by-stage reachability walk for both movers
    cpp_route(L, spec)     tests/<mN>_route.hpp: the C++ scripted player (campaign::Bot steps)
    bot_paths(L, spec)     build/<mN>_paths.json: the studio bot's steering waypoints
    cli(build, spec, ...)  write / --check / --lint / --cpp-route FILE [--verify] / --paths FILE

ROUTE stage (dict):
    name     unique label
    goal     (x, y, z, radius): a standable spot within radius of this point, on that floor (+-1.2 m)
    remove   box ids gone from this stage on (a breach, a collapse, a shutter that opened)
    add      boxes that appear from this stage on (rubble)
    lesson   {"why": str, "keep": [box ids], "mover": {Mover overrides}}: the stage must be
             UNREACHABLE for the studio player while `keep` stands / with the mover crippled
    cpp      False: a browser-only stage (crawl, jump, a studio shutter) the C++ walk skips

CPP_BOT stage (dict), in walk order, each naming a ROUTE stage:
    stage    ROUTE name
    approach (x, y, z, radius): walk here first with the stage's boxes still standing
    action   list, run at the approach: ("shoot", [boxes], hand[, aim_y]), ("kill", agent, hand),
             ("blade", agent), ("finisher", agent), ("interact", ticks), ("hold", x, z, ticks[, crouch])
    after    the same vocabulary, run once the stage goal is reached
    radius   override the goal radius for the walk (default min(goal radius, 1.2))
    crouch / sprint / venom   1: walk this stage's waypoints crouched / sprinting / under Venom

The C++ capsule (levelcheck.CPP) has no jump and no crawl, and its feet are clamped to y >= 0
(src/physics/movement.hpp), so below ground is solid to it (cpp_floor).

Clean-room: written from scratch for this engine.
"""
from __future__ import annotations

import json
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import levelcheck as lc  # noqa: E402

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))

# real-world vehicle footprints (engine thread spec: length x width x height; the tank incl. barrel)
VEHICLE_DIMS = {"interceptor": (4.95, 1.98, 1.48), "apc": (6.95, 2.72, 2.64), "tank": (9.8, 3.66, 2.44),
                "apache": (15.5, 2.0, 3.87), "suv": (5.70, 2.20, 2.00), "motorcycle": (2.25, 0.95, 1.40),
                "technical": (5.90, 2.00, 1.90), "swat": (6.10, 2.40, 2.80), "sedan": (4.85, 1.84, 1.45),
                "box_truck": (7.50, 2.50, 3.40)}


class MissionSpec:
    def __init__(self, mid: str, level_id: str, out_yaml: str, route: list, cpp_bot: list,
                 bot_route: list | None = None, gun_hand: int = 0, blade_hand: int = 255,
                 max_ticks: int = 6000, bot_doc: str = "", header: str = "",
                 nav_start_removed=(), nav_points=(), nav_strict_route: bool = False):
        self.mid = mid                  # "m2"
        self.level_id = level_id        # studio registry id, e.g. "alley"
        self.out_yaml = out_yaml        # content/missions/m2_....yaml (relative to ROOT)
        self.route = route
        self.cpp_bot = cpp_bot
        self.bot_route = bot_route or []
        self.gun_hand = gun_hand
        self.blade_hand = blade_hand
        self.max_ticks = max_ticks
        self.bot_doc = bot_doc
        self.header = header
        self.nav_start_removed = list(nav_start_removed)   # boxes inactive at mission start (lockdown doors, opened entries)
        self.nav_points = list(nav_points)                 # extra (x, z, label) the C++ AI must be able to reach
        self.nav_strict_route = nav_strict_route           # True: every ground waypoint of the C++ route must be on the main nav island


def cpp_floor(L):
    """The C++ capsule mover clamps feet to y >= 0 (physics/movement.hpp): below ground is solid to it."""
    x0, x1, z0, z1 = L.bounds
    return {"id": "__cpp_floor_plane", "min": [x0, -60.0, z0], "max": [x1, 0.0, z1], "flags": ["solid"]}


def _studio_extra(L):
    st = L.studio or {}
    teach = [dict(t) for t in st.get("teaching_boxes", [])]
    shut = [{"id": t["id"], "min": t["min"], "max": t["max"], "flags": ["solid"]} for t in st.get("shutters", [])]
    gone = set(st.get("remove", ()))
    return [b for b in L.world if b["id"] not in gone] + L.studio_boxes + teach + shut


# ------------------------------------------------------------------------------- C++ AI nav grid
class NavGrid:
    """What the C++ AI can walk: an emulation of nav::NavGrid::rasterize_cell (src/nav/navmesh.hpp).

    One layer: each 0.5 m cell takes the first solid surface a ray finds going down from
    nav_height_m (a box the ray starts inside counts at nav_height_m), and is walkable when no solid
    box taller than a 0.42 m step and lower than the 1.75 m capsule comes within 0.45 m of the cell
    centre. Neighbours connect 8-ways when their floors differ by <= 0.42 m (diagonals only when
    both side cells connect too). Upper storeys above nav_height_m do not exist for the C++ AI.

    Why it matters: an agent whose path goal is on another island gets no path, and the C++ AI
    asks again EVERY tick (agent_ai.hpp re-plans while path_count == 0), each time searching its
    whole island. A reinforcement wave that cannot reach Kira turns a 100k ticks/s mission into a
    100 ticks/s one, and the campaign/save/acoustics gates replay every mission several times.
    """
    STEP, HEIGHT, RADIUS, CELL, TILE, BREACH_CEILING = 0.42, 1.75, 0.45, 0.5, 8.0, 6.0

    def __init__(self, L, removed=()):
        x0, x1, z0, z1 = L.bounds
        self.x0, self.z0 = x0, z0
        self.cols = int(math.floor((x1 - x0) / self.CELL + 1e-6))
        self.rows = int(math.floor((z1 - z0) / self.CELL + 1e-6))
        self.gone = set(removed)
        self.boxes = [b for b in L.world if "solid" in b["flags"]]
        B = self._B = 4.0
        self.buckets = {}
        for k, b in enumerate(self.boxes):
            for bx in range(int(math.floor((b["min"][0] - 0.5) / B)), int(math.floor((b["max"][0] + 0.5) / B)) + 1):
                for bz in range(int(math.floor((b["min"][2] - 0.5) / B)), int(math.floor((b["max"][2] + 0.5) / B)) + 1):
                    self.buckets.setdefault((bx, bz), []).append(k)
        self.floor = [None] * (self.cols * self.rows)
        self.walk = bytearray(self.cols * self.rows)
        ceil = float(L.nav_height)
        for j in range(self.rows):
            for i in range(self.cols):
                self._raster(i, j, ceil)
        self.island = self._islands()

    def _raster(self, i, j, ceil):
        """nav::NavGrid::rasterize_cell for one cell, ignoring the boxes in self.gone."""
        cx = self.x0 + (i + 0.5) * self.CELL
        cz = self.z0 + (j + 0.5) * self.CELL
        ix = j * self.cols + i
        cand = [k for k in self.buckets.get((int(math.floor(cx / self._B)), int(math.floor(cz / self._B))), ())
                if self.boxes[k]["id"] not in self.gone]
        y = None
        for k in cand:
            b = self.boxes[k]
            if not (b["min"][0] <= cx <= b["max"][0] and b["min"][2] <= cz <= b["max"][2]):
                continue
            if b["min"][1] > ceil:
                continue
            top = min(b["max"][1], ceil)
            if top < -2.0:
                continue
            if y is None or top > y:
                y = top
        if y is None:
            self.floor[ix] = None
            self.walk[ix] = 0
            return
        self.floor[ix] = y
        r2 = self.RADIUS * self.RADIUS
        for k in cand:
            b = self.boxes[k]
            if b["max"][1] <= y + self.STEP or b["min"][1] >= y + self.HEIGHT:
                continue
            px = min(max(cx, b["min"][0]), b["max"][0])
            pz = min(max(cz, b["min"][2]), b["max"][2])
            if (cx - px) ** 2 + (cz - pz) ** 2 < r2:
                self.walk[ix] = 0
                return
        self.walk[ix] = 1

    def breach(self, box_ids):
        """What the C++ does when boxes are destroyed (simulation.hpp consume_destruction_events): each
        box marks the 8 m nav tiles its XZ rect grown by 1 m touches, and rebuild_dirty re-rasterises
        those whole tiles with a 6.0 m ceiling - NOT nav_height_m. So a breach under a low lintel or
        a deck can join (or split) islands differently from a fresh load. Recomputes the islands."""
        tc = max(1, int(round(self.TILE / self.CELL)))
        by_id = {b["id"]: b for b in self.boxes}
        tiles = set()
        for bid in box_ids:
            b = by_id.get(bid)
            self.gone.add(bid)
            if b is None:
                continue
            ci0 = max(0, int(math.floor((b["min"][0] - 1.0 - self.x0) / self.CELL)))
            ci1 = min(self.cols - 1, int(math.floor((b["max"][0] + 1.0 - self.x0) / self.CELL)))
            cj0 = max(0, int(math.floor((b["min"][2] - 1.0 - self.z0) / self.CELL)))
            cj1 = min(self.rows - 1, int(math.floor((b["max"][2] + 1.0 - self.z0) / self.CELL)))
            for tz in range(cj0 // tc, cj1 // tc + 1):
                for tx in range(ci0 // tc, ci1 // tc + 1):
                    tiles.add((tx, tz))
        for tx, tz in sorted(tiles):
            for j in range(tz * tc, min((tz + 1) * tc, self.rows)):
                for i in range(tx * tc, min((tx + 1) * tc, self.cols)):
                    self._raster(i, j, self.BREACH_CEILING)
        self.island = self._islands()

    def cell(self, x, z):
        i = int(math.floor((x - self.x0) / self.CELL))
        j = int(math.floor((z - self.z0) / self.CELL))
        return i, j

    def _ok(self, i, j):
        return 0 <= i < self.cols and 0 <= j < self.rows and self.walk[j * self.cols + i]

    def _islands(self):
        lab = [-1] * (self.cols * self.rows)
        n = 0
        self.sizes = []
        for s0 in range(self.cols * self.rows):
            if not self.walk[s0] or lab[s0] >= 0:
                continue
            lab[s0] = n
            stack, size = [s0], 0
            while stack:
                c = stack.pop()
                size += 1
                ci, cj = c % self.cols, c // self.cols
                fy = self.floor[c]
                for di, dj in ((1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1)):
                    ni, nj = ci + di, cj + dj
                    if not self._ok(ni, nj):
                        continue
                    nx = nj * self.cols + ni
                    if lab[nx] >= 0 or abs(self.floor[nx] - fy) > self.STEP + 1e-3:
                        continue
                    if di and dj:
                        a, b = cj * self.cols + ni, nj * self.cols + ci
                        if not (self.walk[a] and self.walk[b]) or abs(self.floor[a] - fy) > self.STEP + 1e-3 \
                                or abs(self.floor[b] - fy) > self.STEP + 1e-3:
                            continue
                    lab[nx] = n
                    stack.append(nx)
            self.sizes.append(size)
            n += 1
        return lab

    def island_at(self, x, z, ring=6):
        """The island the C++ AI snaps (x, z) to (nav::NavGrid::nearest_walkable, 6 rings), or -1."""
        i0, j0 = self.cell(x, z)
        if self._ok(i0, j0):
            return self.island[j0 * self.cols + i0]
        for r in range(1, ring + 1):
            for dj in range(-r, r + 1):
                for di in range(-r, r + 1):
                    if abs(di) != r and abs(dj) != r:
                        continue
                    if self._ok(i0 + di, j0 + dj):
                        return self.island[(j0 + dj) * self.cols + i0 + di]
        return -1


def ai_starts(L) -> list:
    """(x, z, label) for every C++ agent, patrol point and spawn portal (reinforcements,
    roadblocks, landing zones, trap portals): where the C++ AI plans paths from."""
    out = []
    for a in L.agents:
        out.append((a["pos"][0], a["pos"][1], f"agent {a['id']}"))
        for k, p in enumerate(a.get("patrol", [])):
            out.append((p[0], p[1], f"agent {a['id']} patrol {k}"))
    portals = {t.get("portal") for t in L.traps if t.get("portal")}
    for v in L.volumes:
        if v["id"].startswith(("portal_", "roadblock_", "lz_")) or v["id"] in portals:
            out.append((v["center"][0], v["center"][2], f"volume {v['id']}"))
    return out


def patrol_lint(L, every) -> list:
    """Studio guards walk their patrol as straight legs, looping back to the first point
    (gridfall_level.js patrolStep: a 0.3 m x 1.7 m body, ground followed within 0.6 m). A leg
    that clips a wall makes the guard give up on that waypoint and stand there, and one through
    a parked vehicle walks him through the bodywork - so every leg must be clear of both."""
    errs = []
    guard = lc.STUDIO.variant(radius=0.3, height=1.6, crouch_height=None)
    cols = lc.Columns([b for b in every if "solid" in b["flags"]], L.bounds, 0.3)
    st = L.studio or {}
    cars = []
    for v in list(L.vehicles) + list(st.get("vehicles", [])):
        if v["type"] not in VEHICLE_DIMS:
            continue
        ln, wd, ht = VEHICLE_DIMS[v["type"]]
        yaw = v.get("yaw", 0.0)
        cars.append((v, math.sin(yaw), math.cos(yaw), ln / 2 + 0.3, wd / 2 + 0.3, ht))
    extras = st.get("agent_extras", {}) or {}
    for a in list(L.agents) + list(L.studio_agents):
        a = dict(a, **extras.get(a["id"], {}))           # what pack_viewer hands the studio
        route = a.get("route") or a.get("patrol") or []
        if a.get("idle") or len(route) < 2 or all(math.hypot(p[0] - route[0][0], p[1] - route[0][1]) < 0.5
                                                  for p in route):
            continue                                      # a post, not a patrol
        y0 = a.get("floor_y", 0.0)
        legs = list(zip(route, route[1:])) + [(route[-1], route[0])]
        for p, q in legs:
            d = math.hypot(q[0] - p[0], q[1] - p[1])
            n = max(1, int(math.ceil(d / 0.2)))
            y, bad = y0, None
            for k in range(n + 1):
                x, z = p[0] + (q[0] - p[0]) * k / n, p[1] + (q[1] - p[1]) * k / n
                got = lc.settle(cols, guard, x, y, z)
                if got is None:
                    bad = f"clips a wall or drops near ({x:.1f}, {z:.1f})"
                    break
                y = got[1]
                for v, fx, fz, hl, hw, ht in cars:
                    rx, rz = x - v["pos"][0], z - v["pos"][2]
                    if (abs(rx * fx + rz * fz) < hl and abs(rx * fz - rz * fx) < hw
                            and y < v["pos"][1] + ht and y + 1.7 > v["pos"][1]):
                        bad = f"walks through the {v['type']} at ({v['pos'][0]:.1f}, {v['pos'][2]:.1f})"
                        break
                if bad:
                    break
            if bad:
                errs.append(f"agent {a['id']} patrol leg ({p[0]:.1f}, {p[1]:.1f}) -> ({q[0]:.1f}, {q[1]:.1f}) {bad} (studio)")
    return errs


def nav_lint(L, spec, verbose=True) -> list:
    """Every C++ agent, patrol point, reinforcement portal and trap portal on ONE nav island."""
    ng = NavGrid(L, spec.nav_start_removed)
    pts = []
    for a in L.agents:
        pts.append((a["pos"][0], a["pos"][1], f"agent {a['id']}", True))
        for p in a.get("patrol", []):
            pts.append((p[0], p[1], f"agent {a['id']} patrol {p}", True))
    for v in L.volumes:
        if v["id"].startswith(("portal_", "roadblock_", "lz_")):
            pts.append((v["center"][0], v["center"][2], f"volume {v['id']}", True))
    for t in L.traps:
        if t.get("portal"):
            v = next((v for v in L.volumes if v["id"] == t["portal"]), None)
            if v is not None:
                pts.append((v["center"][0], v["center"][2], f"trap portal {t['portal']}", True))
    for x, z, label in spec.nav_points:
        pts.append((x, z, label, True))
    route = []
    try:
        txt = cpp_route(L, spec)
        import re
        for m in re.finditer(r"to\(([-\d.]+)f, ([-\d.]+)f, ([-\d.]+)f", txt):
            x, y, z = float(m.group(1)), float(m.group(2)), float(m.group(3))
            if y < 0.5:
                route.append((x, z, f"route waypoint ({x:.1f}, {z:.1f})", spec.nav_strict_route))
    except SystemExit:
        pass
    votes = {}
    for x, z, _, _ in pts + route:
        k = ng.island_at(x, z)
        if k >= 0:
            votes[k] = votes.get(k, 0) + 1
    if not votes:
        return ["nav: nothing the C++ AI needs is on a walkable cell"]
    main = max(votes, key=lambda k: (votes[k], ng.sizes[k]))
    errs, off_route = [], 0
    for x, z, label, hard in pts + route:
        k = ng.island_at(x, z)
        if k == main:
            continue
        if hard:
            errs.append(f"nav: {label} at ({x:.1f}, {z:.1f}) is " + ("off the nav grid" if k < 0 else
                        f"on island {k} ({ng.sizes[k]} cells), not the main island") + " - the C++ AI re-plans it every tick")
        else:
            off_route += 1
    if verbose:
        print(f"  [nav] {ng.cols}x{ng.rows} cells at {ng.CELL} m under {L.nav_height} m: main island "
              f"{ng.sizes[main]} cells, {len(ng.sizes)} islands; {len(pts)} AI points checked; "
              f"{off_route}/{len(route)} ground route waypoints off the main island")
    # Breaches: the C++ re-rasterises the 8 m tiles around each destroyed box with a 6 m ceiling, so a
    # lintel, deck or roof slab between nav_height and 6 m can become the "floor" of those cells and cut
    # the AI off (or a wall that comes down joins a new island). Re-check after every ROUTE removal.
    cpp_ids = {b["id"] for b in L.world}
    done = set(spec.nav_start_removed)
    for stg in spec.route:
        ids = [i for i in stg.get("remove", ()) if i in cpp_ids and i not in done]
        if not ids:
            continue
        done |= set(ids)
        ng.breach(ids)
        votes = {}
        for x, z, _, _ in pts:
            k = ng.island_at(x, z)
            if k >= 0:
                votes[k] = votes.get(k, 0) + 1
        if not votes:
            errs.append(f"nav: after stage '{stg['name']}' removes {ids} no AI point is on a walkable cell")
            continue
        bmain = max(votes, key=lambda k: (votes[k], ng.sizes[k]))
        bad = [(x, z, label, ng.island_at(x, z)) for x, z, label, hard in pts if hard and ng.island_at(x, z) != bmain]
        for x, z, label, k in bad:
            errs.append(f"nav: after stage '{stg['name']}' removes {ids}, {label} at ({x:.1f}, {z:.1f}) is "
                        + ("off the nav grid" if k < 0 else f"on island {k} ({ng.sizes[k]} cells)")
                        + " - the breach rebuild (8 m tiles, 6 m ceiling) cut it off")
        if verbose:
            print(f"  [nav] breach at '{stg['name']}' ({len(ids)} boxes): main island {ng.sizes[bmain]} cells, "
                  f"{len(ng.sizes)} islands, {len(bad)} AI points cut off")
    return errs


# ---------------------------------------------------------------------------------------------- lint
def lint(L, spec: MissionSpec, verbose=True) -> list:
    errs = lc.lint_bounds(L)
    st = L.studio or {}
    every = _studio_extra(L)
    if st.get("notes"):
        errs += lc.lint_notes(st["notes"], every)
    names = [s["name"] for s in spec.route]
    if len(set(names)) != len(names):
        errs.append("ROUTE stage names are not unique")
    known = {s["name"] for s in spec.route}
    for item in spec.cpp_bot:
        if item["stage"] not in known:
            errs.append(f"CPP_BOT names unknown stage '{item['stage']}'")
    for item in spec.bot_route:
        if item["stage"] not in known:
            errs.append(f"BOT_ROUTE names unknown stage '{item['stage']}'")
    cache = {}

    def cols(mode, removed, added, radius):
        key = (mode, frozenset(removed), tuple(b["id"] for b in added), radius)
        if key not in cache:
            src = L.world + [cpp_floor(L)] if mode == "c++" else every
            boxes = [b for b in src if "solid" in b["flags"] and b["id"] not in removed] + list(added)
            cache[key] = lc.Columns(boxes, L.bounds, radius)
        return cache[key]

    def walk(mode, mover, stages):
        removed, added = set(), []
        sp = L.spawn
        start = lc.settle(cols(mode, removed, added, mover.radius), mover, sp[0], sp[1], sp[2])
        if start is None:
            return [f"[{mode}] player spawn {sp} is not standable"]
        out = []
        for stg in spec.route:
            removed |= set(stg.get("remove", ()))
            added = added + list(stg.get("add", ()))
            if stg not in stages:
                continue
            gx, gy, gz, gr = stg["goal"]
            cg = cols(mode, removed, added, mover.radius)
            found, seen = lc.bfs(cg, mover, start, lc.near_goal(cg, gx, gy, gz, gr))
            if found is None:
                out.append(f"[{mode}] cannot reach '{stg['name']}' (explored {len(seen)} states)")
                break
            ls = stg.get("lesson") if mode == "studio" else None
            if ls:
                keep = set(ls.get("keep", ()))
                cl = cols(mode, removed - keep, added, mover.radius)
                mv = mover.variant(**ls.get("mover", {}))
                cheat, _ = lc.bfs(cl, mv, start, lc.near_goal(cl, gx, gy, gz, gr))
                if cheat is not None:
                    out.append(f"[{mode}] lesson leak: '{stg['name']}' is reachable without {ls['why']}")
            if verbose:
                print(f"  [{mode}] ok  {stg['name']:<46} ({len(seen)} states)")
            start = found
        return out

    errs += walk("studio", lc.STUDIO, [s for s in spec.route])
    cpp_names = {i["stage"] for i in spec.cpp_bot}
    errs += walk("c++", lc.CPP, [s for s in spec.route if s.get("cpp", True) and s["name"] in cpp_names])

    # spawns: every guard, checkpoint and pickup stands on a real floor with headroom
    cw = cols("c++", set(), [], lc.CPP.radius)
    cs = cols("studio", set(), [], lc.STUDIO.radius)
    upright_c, upright_s = lc.CPP.variant(crouch_height=None), lc.STUDIO.variant(crouch_height=None)
    for a in L.agents:
        y = a.get("floor_y", 0.0)
        if lc.settle(cw, upright_c, a["pos"][0], y, a["pos"][1]) is None:
            errs.append(f"agent {a['id']} at {a['pos']} floor {y} is not standable (C++)")
        if lc.settle(cs, upright_s, a["pos"][0], y, a["pos"][1]) is None:
            errs.append(f"agent {a['id']} at {a['pos']} floor {y} is not standable (studio)")
        for p in a.get("patrol", []):
            if lc.settle(cw, upright_c, p[0], y, p[1]) is None:
                errs.append(f"agent {a['id']} patrol point {p} is not standable (C++)")
    for a in L.studio_agents:
        if lc.settle(cs, upright_s, a["pos"][0], a.get("floor_y", 0.0), a["pos"][1]) is None:
            errs.append(f"studio agent {a['id']} at {a['pos']} is not standable")
    for it in L.intel:
        if lc.settle(cw, lc.CPP, *it["pos"]) is None:
            errs.append(f"intel file {it['file']} at {it['pos']} is not standable (C++)")
    for cp in st.get("checkpoints", []):
        if lc.settle(cs, upright_s, *cp["pos"]) is None:
            errs.append(f"checkpoint {cp['id']} at {cp['pos']} is not standable")
    for pk in st.get("pickups", []):
        if lc.settle(cs, lc.STUDIO, *pk["pos"]) is None:
            errs.append(f"pickup {pk['id']} at {pk['pos']} is not standable")
    for v in L.volumes:
        c = v["center"]
        if not (L.bounds[0] <= c[0] <= L.bounds[1] and L.bounds[2] <= c[2] <= L.bounds[3]):
            errs.append(f"volume {v['id']} centre {c} is outside the bounds")

    # vehicles: real footprints, clear of walls, rotor discs clear, not parked inside each other
    cpp_world = [b for b in L.world + L.studio_boxes if "solid" in b["flags"]]
    studio_world = [b for b in every if "solid" in b["flags"]]
    fleet = [(v, cpp_world) for v in L.vehicles] + [(v, studio_world) for v in st.get("vehicles", [])]
    for v, boxes in fleet:
        if v["type"] not in VEHICLE_DIMS:
            errs.append(f"vehicle type {v['type']} unknown")
            continue
        p, (ln, wd, ht) = v["pos"], VEHICLE_DIMS[v["type"]]
        along_z = abs(math.cos(v.get("yaw", 0.0))) > 0.5
        hx, hz = (wd / 2, ln / 2) if along_z else (ln / 2, wd / 2)
        for b in boxes:
            if (p[0] + hx > b["min"][0] and p[0] - hx < b["max"][0] and p[2] + hz > b["min"][2]
                    and p[2] - hz < b["max"][2] and p[1] + ht > b["min"][1] and p[1] + 0.25 < b["max"][1]):
                errs.append(f"vehicle {v['type']} at {p} overlaps {b['id']}")
                break
        if v["type"] == "apache":
            for b in boxes:
                dx = max(b["min"][0] - p[0], 0.0, p[0] - b["max"][0])
                dz = max(b["min"][2] - p[2], 0.0, p[2] - b["max"][2])
                if math.hypot(dx, dz) < 7.3 and b["max"][1] > p[1] + 0.3 and b["min"][1] < p[1] + ht + 3.75:
                    errs.append(f"apache rotor disc at {p} hits {b['id']}")
                    break
    for i, (a, _) in enumerate(fleet):
        for b, _ in fleet[i + 1:]:
            if a["type"] not in VEHICLE_DIMS or b["type"] not in VEHICLE_DIMS:
                continue
            ra, rb = VEHICLE_DIMS[a["type"]][0] / 2, VEHICLE_DIMS[b["type"]][0] / 2
            if math.hypot(a["pos"][0] - b["pos"][0], a["pos"][2] - b["pos"][2]) < (ra + rb) * 0.55:
                if abs(a["pos"][0] - b["pos"][0]) < 2.5 and abs(a["pos"][2] - b["pos"][2]) < 2.5:
                    errs.append(f"vehicles {a['type']} and {b['type']} share a spot")
    errs += patrol_lint(L, every)
    errs += nav_lint(L, spec, verbose)
    return errs


# ------------------------------------------------------------------------------ C++ scripted player
def _act_lines(acts) -> list:
    out = []
    for act in acts or ():
        k = act[0]
        if k == "shoot":
            aim = f", {act[3]:.2f}f" if len(act) > 3 else ""
            for box in act[1]:
                out.append(f'        with_hand(shoot_box("{box}"{aim}), {act[2]}),')
        elif k == "kill":
            out.append(f'        with_hand(kill("{act[1]}"), {act[2]}),')
        elif k == "blade":
            out.append(f'        blade("{act[1]}"),')
        elif k == "finisher":
            out.append(f'        finisher("{act[1]}"),')
        elif k == "interact":
            out.append(f"        interact({int(act[1])}),")
        elif k == "hold":
            cr = int(act[4]) if len(act) > 4 else 1
            out.append(f"        hold({act[1]:.3f}f, {act[2]:.3f}f, {int(act[3])}, {cr}),")
        else:
            raise SystemExit(f"cpp_route: unknown action {act!r}")
    return out


def cpp_route(L, spec: MissionSpec) -> str:
    mover = lc.CPP
    by_name = {s["name"]: s for s in spec.route}
    order = [s["name"] for s in spec.route]
    removed, added = set(), []

    def world(rm, ad):
        return lc.Columns([b for b in L.world + [cpp_floor(L)] if "solid" in b["flags"] and b["id"] not in rm]
                          + list(ad), L.bounds, mover.radius)

    def walk(cols, state, goal, label):
        par = {}
        found, _ = lc.cheapest(cols, mover, state, goal, par)
        if found is None:
            raise SystemExit(f"cpp_route: the C++ capsule cannot reach '{label}'")
        # the C++ capsule slides along walls, so a line that grazes one is still a line it can walk
        return found, lc.waypoints(cols, mover, lc.path_to(par, found), margin=0.0)

    def go(w, item):
        x, y, z = w["p"]
        flags = (item.get("crouch", 0), item.get("sprint", 0), item.get("venom", 0))
        tail = "" if flags == (0, 0, 0) else f", 0.45f, {flags[0]}, {flags[1]}, {flags[2]}"
        return f"        to({x:.3f}f, {y:.2f}f, {z:.3f}f{tail}),"

    sp = L.spawn
    state = lc.settle(world(removed, added), mover, sp[0], sp[1], sp[2])
    if state is None:
        raise SystemExit("cpp_route: the player spawn is not standable for the C++ capsule")
    lines, done = [], 0
    for item in spec.cpp_bot:
        name = item["stage"]
        idx = order.index(name)
        for skipped in order[done:idx]:
            removed |= set(by_name[skipped].get("remove", ()))
            added += list(by_name[skipped].get("add", ()))
        done = idx + 1
        stg = by_name[name]
        lines.append(f"        // {name}")
        if "approach" in item:
            ax, ay, az, ar = item["approach"]
            cols = world(removed, added)
            state, pts = walk(cols, state, lc.near_goal(cols, ax, ay, az, ar), name + " (approach)")
            lines += [go(w, item) for w in pts[1:]]
        lines += _act_lines(item.get("action"))
        removed |= set(stg.get("remove", ()))
        added += list(stg.get("add", ()))
        gx, gy, gz, gr = stg["goal"]
        cols = world(removed, added)
        state, pts = walk(cols, state, lc.near_goal(cols, gx, gy, gz, item.get("radius", min(gr, 1.2))), name)
        lines += [go(w, item) for w in pts[1:]]
        lines += _act_lines(item.get("after"))
    body = "\n".join(lines)
    up = spec.mid.upper()
    doc = "\n".join("//  " + ln if ln else "//" for ln in spec.bot_doc.strip().splitlines())
    return f"""// ===========================================================================
//  tests/{spec.mid}_route.hpp - GENERATED by tools/levels/build_{spec.mid}.py --cpp-route; edit the script.
//
{doc}
//
//  Every waypoint comes from the reachability search the level lint runs for
//  the C++ capsule (radius {mover.radius} m, step {mover.step} m, no crawl, no jump),
//  string-pulled, with each floor change kept.
// ===========================================================================
#pragma once

#include "campaign_bot.hpp"

namespace campaign {{

inline constexpr int k{up}Ticks = {spec.max_ticks};

inline Bot {spec.mid}_bot() {{
    Bot b({{
{body}
    }}, /*gun_hand=*/{spec.gun_hand}, /*blade_hand=*/{spec.blade_hand});
    return b;
}}

}} // namespace campaign
"""


# --------------------------------------------------------------------------------- studio bot paths
def bot_paths(L, spec: MissionSpec) -> dict:
    mover = lc.STUDIO
    base = _studio_extra(L)
    by_name = {s["name"]: s for s in spec.route}
    order = [s["name"] for s in spec.route]
    removed, added = set(), []

    def world(rm, ad):
        return lc.Columns([b for b in base if b["id"] not in rm and "solid" in b["flags"]] + list(ad),
                          L.bounds, mover.radius)

    sp = L.spawn
    state = lc.settle(world(removed, added), mover, sp[0], sp[1], sp[2])
    out = {"level": spec.level_id, "mover": {"radius": mover.radius, "height": mover.height}, "stages": []}
    done = 0
    for item in spec.bot_route:
        name = item["stage"]
        idx = order.index(name)
        for skipped in order[done:idx]:
            removed |= set(by_name[skipped].get("remove", ()))
            added += list(by_name[skipped].get("add", ()))
        done = idx + 1
        stg = by_name[name]
        rec = {"name": name, "approach": [], "path": [], "action": item.get("action"), "after": item.get("after")}
        if "approach" in item:
            ax, ay, az, ar = item["approach"]
            cols = world(removed, added)
            par = {}
            found, _ = lc.cheapest(cols, mover, state, lc.near_goal(cols, ax, ay, az, ar), par)
            if found is None:
                raise SystemExit(f"bot_paths: cannot reach the approach of '{name}'")
            rec["approach"] = lc.waypoints(cols, mover, lc.path_to(par, found))
            state = found
        removed |= set(stg.get("remove", ()))
        added += list(stg.get("add", ()))
        gx, gy, gz, gr = stg["goal"]
        cols = world(removed, added)
        par = {}
        found, _ = lc.cheapest(cols, mover, state, lc.near_goal(cols, gx, gy, gz, item.get("radius", min(gr, 1.2))), par)
        if found is None:
            raise SystemExit(f"bot_paths: cannot reach '{name}'")
        rec["path"] = lc.waypoints(cols, mover, lc.path_to(par, found))
        rec["goal"] = [gx, gy, gz, gr]
        state = found
        out["stages"].append(rec)
    return out


# ------------------------------------------------------------------------------------------------ CLI
def cli(build, spec: MissionSpec, argv=None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    tag = f"build_{spec.mid}"
    L = build()
    text = L.to_yaml(spec.header)
    out = os.path.join(ROOT, spec.out_yaml)
    rel = spec.out_yaml
    if "--check" in argv:
        cur = open(out, encoding="utf-8").read() if os.path.exists(out) else ""
        if cur != text:
            print(f"{tag}: {rel} is stale - run python3 tools/levels/{tag}.py")
            return 1
        print(f"{tag}: {rel} up to date ({L.stats()})")
    elif "--paths" in argv:
        dst = argv[argv.index("--paths") + 1]
        paths = bot_paths(L, spec)
        os.makedirs(os.path.dirname(os.path.abspath(dst)), exist_ok=True)
        with open(dst, "w", encoding="utf-8") as fh:
            json.dump(paths, fh, separators=(",", ":"))
        n = sum(len(s["approach"]) + len(s["path"]) for s in paths["stages"])
        print(f"{tag}: wrote {dst} ({len(paths['stages'])} stages, {n} waypoints)")
        return 0
    elif "--ai-starts" in argv:
        # every place a C++ AI plans a path from, for tools/levels/navscan.cpp ("name x z" lines)
        for x, z, label in ai_starts(L):
            print(label.replace(" ", "_"), f"{x:.3f}", f"{z:.3f}")
        return 0
    elif "--cpp-route" in argv:
        dst = argv[argv.index("--cpp-route") + 1]
        body = cpp_route(L, spec)
        if "--verify" in argv:
            cur = open(dst, encoding="utf-8").read() if os.path.exists(dst) else ""
            if cur != body:
                print(f"{tag}: {dst} is stale - run python3 tools/levels/{tag}.py --cpp-route {dst}")
                return 1
            print(f"{tag}: {dst} up to date ({body.count('to(')} waypoints)")
            return 0
        with open(dst, "w", encoding="utf-8") as fh:
            fh.write(body)
        print(f"{tag}: wrote {dst} ({body.count('to(')} waypoints)")
        return 0
    elif "--lint" not in argv:
        with open(out, "w", encoding="utf-8") as fh:
            fh.write(text)
        print(f"{tag}: wrote {rel} {L.stats()}")
    errs = lint(L, spec, verbose="-q" not in argv)
    for e in errs:
        print("  LINT " + e)
    print(f"{tag}: lint {'FAILED (%d)' % len(errs) if errs else 'clean'}")
    return 1 if errs else 0
