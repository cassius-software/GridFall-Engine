#!/usr/bin/env python3
"""GRIDFALL level lint: prove a generated level is playable before anyone loads it.

A big hand-authored level fails in boring ways: a door 2 cm too narrow for the capsule, a stair
riser 3 cm too tall, a chalk note floating in a doorway, a guard spawned inside a locker, a
basement nobody can leave. This module catches those statically, mirroring the browser player's
own movement rules (viewer/studio/index.html liveMove: AABB capsule, 0.42 m step-up, jump apex
~0.82 m, crouch height 1.15 m) and the C++ capsule (r 0.38, h 1.75, step 0.42, no jump/crouch).

How it works: the level is rasterised into 0.25 m columns; each column holds the merged vertical
intervals of the solid boxes whose footprint touches the capsule square centred there (exactly the
set the studio's boxOverlapAt/groundHeight test). A state is (column, floor height); transitions
are walking (fall to the floor below), stepping up <= 0.42 m, and - for the studio player - a
jump. A breadth-first search then walks the level stage by stage along a ROUTE, with the boxes
each stage removes (a breached wall, a lifted shutter, an opened gate) taken out.

Each stage can also assert a LESSON: that the stage is impossible WITHOUT the skill it teaches
(no crouch -> the crawl blocks you; no jump -> the barricade blocks you; shutter down -> the
tunnel is shut). That is the "showing, not telling" contract made checkable: the level forces the
lesson, so the doodle never has to.

Clean-room: written from scratch for this engine.
"""
from __future__ import annotations

import math
from collections import deque

CELL = 0.25
EPS = 1e-4


class Mover:
    """Movement rules of one simulation (studio player or C++ capsule)."""

    def __init__(self, name, radius, height, step=0.42, jump=0.0, crouch_height=None, max_drop=6.0,
                 jump_v=0.0, gravity=19.0, air_speed=0.0):
        self.name = name
        self.radius = radius
        self.height = height
        self.step = step
        self.jump = jump              # apex height of a standing jump (0 = cannot jump)
        self.crouch_height = crouch_height
        self.max_drop = max_drop
        self.jump_v = jump_v          # take-off speed, for the ballistic running jump
        self.gravity = gravity
        self.air_speed = air_speed    # horizontal speed in the air (sprint x air control)

    def variant(self, **kw):
        m = Mover(self.name, self.radius, self.height, self.step, self.jump, self.crouch_height, self.max_drop,
                  self.jump_v, self.gravity, self.air_speed)
        for k, v in kw.items():
            setattr(m, k, v)
        return m

    @property
    def h(self):
        return self.crouch_height if self.crouch_height else self.height


# The studio player with the stable-beta real-world physics (engine thread, LIVE_RULES/LIVE_PHYS):
# g 9.80665, sprint 6.3 m/s, jump apex ~0.45 m (take-off ~2.97 m/s), momentum kept in the air.
STUDIO = Mover("studio", 0.34, 1.80, 0.42, jump=0.45, crouch_height=1.15, jump_v=2.97, gravity=9.80665,
               air_speed=6.3)
CPP = Mover("c++", 0.38, 1.75, 0.42)


class Columns:
    """Merged solid intervals per 0.25 m column, for one capsule radius."""

    def __init__(self, boxes, bounds, radius):
        self.x0, self.x1, self.z0, self.z1 = bounds
        self.nx = int(math.ceil((self.x1 - self.x0) / CELL))
        self.nz = int(math.ceil((self.z1 - self.z0) / CELL))
        raw = [None] * (self.nx * self.nz)
        r = radius
        for b in boxes:
            mn, mx = b["min"], b["max"]
            i0 = max(0, math.floor((mn[0] - r - self.x0) / CELL - 0.5) + 1)
            i1 = min(self.nx - 1, math.ceil((mx[0] + r - self.x0) / CELL - 0.5) - 1)
            k0 = max(0, math.floor((mn[2] - r - self.z0) / CELL - 0.5) + 1)
            k1 = min(self.nz - 1, math.ceil((mx[2] + r - self.z0) / CELL - 0.5) - 1)
            iv = (mn[1], mx[1])
            for k in range(k0, k1 + 1):
                base = k * self.nx
                for i in range(i0, i1 + 1):
                    j = base + i
                    if raw[j] is None:
                        raw[j] = [iv]
                    else:
                        raw[j].append(iv)
        self.iv = []
        for lst in raw:
            if not lst:
                self.iv.append(())
                continue
            lst.sort()
            out = [list(lst[0])]
            for a, b in lst[1:]:
                if a <= out[-1][1] + EPS:
                    if b > out[-1][1]:
                        out[-1][1] = b
                else:
                    out.append([a, b])
            self.iv.append(tuple((a, b) for a, b in out))

    def cell(self, x, z):
        i = int((x - self.x0) / CELL)
        k = int((z - self.z0) / CELL)
        if 0 <= i < self.nx and 0 <= k < self.nz:
            return k * self.nx + i
        return -1

    def centre(self, c):
        return (self.x0 + (c % self.nx + 0.5) * CELL, self.z0 + (c // self.nx + 0.5) * CELL)

    def free(self, c, y, h):
        for a, b in self.iv[c]:
            if a < y + h - EPS and b > y + EPS:
                return False
        return True

    def floor(self, c, y):
        best = None
        for a, b in self.iv[c]:
            if b <= y + EPS and (best is None or b > best):
                best = b
        return best

    def neighbours(self, c):
        i, k = c % self.nx, c // self.nx
        if i > 0:
            yield c - 1
        if i < self.nx - 1:
            yield c + 1
        if k > 0:
            yield c - self.nx
        if k < self.nz - 1:
            yield c + self.nx


def settle(cols: Columns, mover: Mover, x, y, z):
    """The state a player standing at (x, y, z) occupies, or None if that spot is not standable."""
    c = cols.cell(x, z)
    if c < 0:
        return None
    f = cols.floor(c, y + 0.05)
    if f is None or abs(f - y) > 0.45 or not cols.free(c, f, mover.h):
        return None
    return (c, round(f, 3))


def airborne(cols: Columns, mover: Mover, c, y, vy0, with_dir=False):
    """Landing states of a sprint off (c, y) with take-off speed vy0 (a jump, or 0 = running off a
    ledge) in the 8 compass directions. Integrated at 30 Hz the way liveMove does it: momentum
    carries, no steering and no step-up in the air, and the player lands as soon as the floor under
    the footprint is within step reach of the capsule's feet (the studio's generous ground snap)."""
    out = []
    x0, z0 = cols.centre(c)
    h = mover.h
    dt = 1.0 / 30.0
    for k in range(8):
        a = k * math.pi / 4
        dx, dz = math.sin(a) * mover.air_speed * dt, math.cos(a) * mover.air_speed * dt
        x, z, yy, vy = x0, z0, y, vy0
        cur = c
        for _ in range(60):
            nx, nz = x + dx, z + dz
            nc = cols.cell(nx, nz)
            if nc >= 0 and cols.free(nc, yy, h):
                x, z, cur = nx, nz, nc
            else:
                dx = dz = 0.0
            vy -= mover.gravity * dt
            ny = yy + vy * dt
            fl = cols.floor(cur, yy + 0.05 + mover.step)
            if fl is not None and ny <= fl:
                if cols.free(cur, fl, h) and y - fl <= mover.max_drop:
                    out.append(((cur, round(fl, 3)), k) if with_dir else (cur, round(fl, 3)))
                break
            if vy > 0 and not cols.free(cur, ny, h):
                vy = 0.0
                continue
            yy = ny
    return out


def _edge(cols: Columns, c, y, h):
    """True when some neighbour is not plain level floor (a ledge, a wall, a step): only there can
    an airborne move reach anything walking cannot."""
    for n in cols.neighbours(c):
        if not cols.free(n, y, h):
            return True
        f = cols.floor(n, y)
        if f is None or f < y - 0.05:
            return True
    return False


def bfs(cols: Columns, mover: Mover, start, goal_fn, limit=2_000_000, parents=None):
    """Breadth-first search from start state; returns (goal_state, visited) or (None, visited).
    With a `parents` dict, records how each state was first reached: parents[s] = (prev, move), move
    None for a walk / step, or ("air", direction 0..7, take-off speed) for a ledge or jump arc."""
    h = mover.h
    seen = {start}
    dq = deque([start])
    if parents is not None:
        parents[start] = (None, None)
    while dq:
        s = dq.popleft()
        if goal_fn(s):
            return s, seen
        c, y = s
        can_jump = mover.jump > 0 and cols.free(c, y, h + mover.jump)
        if mover.air_speed > 0 and _edge(cols, c, y, h):
            for vy0 in ((0.0, mover.jump_v) if can_jump and mover.jump_v > 0 else (0.0,)):
                for nxt, k in airborne(cols, mover, c, y, vy0, with_dir=True):
                    if nxt not in seen:
                        seen.add(nxt)
                        dq.append(nxt)
                        if parents is not None:
                            parents[nxt] = (s, ("air", k, vy0))
        for n in cols.neighbours(c):
            nxt = None
            if cols.free(n, y, h):
                f = cols.floor(n, y)
                if f is not None and y - f <= mover.max_drop:
                    nxt = (n, round(f, 3))
            else:
                up = y + mover.step
                if cols.free(n, up, h):
                    f = cols.floor(n, up)
                    if f is not None and y - 0.01 < f <= y + mover.step + 0.02:
                        nxt = (n, round(f, 3))
                if nxt is None and can_jump and cols.free(n, y + mover.jump, h):
                    f = cols.floor(n, y + mover.jump)
                    if f is not None and y - f <= mover.max_drop:
                        nxt = (n, round(f, 3))
            if nxt is not None and nxt not in seen:
                seen.add(nxt)
                if parents is not None:
                    parents[nxt] = (s, ("jump",) if nxt[1] > y + mover.step + 0.02 else None)
                if len(seen) > limit:
                    return None, seen
                dq.append(nxt)
    return None, seen


def cheapest(cols: Columns, mover: Mover, start, goal_fn, parents, limit=2_000_000):
    """Like bfs, but the cheapest route by distance, with airborne moves charged extra (a person walks
    round a gap or down the stairs rather than hopping): the route a bot should actually steer."""
    import heapq
    h = mover.h
    best = {start: 0.0}
    parents[start] = (None, None)
    heap = [(0.0, 0, start)]
    tick = 0
    while heap:
        cost, _, s = heapq.heappop(heap)
        if cost > best.get(s, 1e18) + 1e-9:
            continue
        if goal_fn(s):
            return s, best
        c, y = s
        x0, z0 = cols.centre(c)
        can_jump = mover.jump > 0 and cols.free(c, y, h + mover.jump)
        cand = []
        if mover.air_speed > 0 and _edge(cols, c, y, h):
            for vy0 in ((0.0, mover.jump_v) if can_jump and mover.jump_v > 0 else (0.0,)):
                for nxt, k in airborne(cols, mover, c, y, vy0, with_dir=True):
                    x1, z1 = cols.centre(nxt[0])
                    cand.append((nxt, ("air", k, vy0), math.hypot(x1 - x0, z1 - z0) + (6.0 if vy0 > 0 else 4.0)))
        for n in cols.neighbours(c):
            nxt = None
            if cols.free(n, y, h):
                f = cols.floor(n, y)
                if f is not None and y - f <= mover.max_drop:
                    nxt = (n, round(f, 3))
                    if y - f > mover.step + 0.02:
                        nxt = None                    # a drop is an airborne move, priced above
            else:
                up = y + mover.step
                if cols.free(n, up, h):
                    f = cols.floor(n, up)
                    if f is not None and y - 0.01 < f <= y + mover.step + 0.02:
                        nxt = (n, round(f, 3))
                if nxt is None and can_jump and cols.free(n, y + mover.jump, h):
                    f = cols.floor(n, y + mover.jump)
                    if f is not None and y - f <= mover.max_drop:
                        cand.append(((n, round(f, 3)), ("jump",), CELL + 5.0))
            if nxt is not None:
                # crawling costs more than walking, so a route ducks only where it must
                crawl = mover.crouch_height is not None and not cols.free(n, nxt[1], mover.height)
                cand.append((nxt, None, CELL * (2.5 if crawl else 1.0)))
        for nxt, move, w in cand:
            nc = cost + w
            if nc < best.get(nxt, 1e18) - 1e-9:
                best[nxt] = nc
                parents[nxt] = (s, move)
                tick += 1
                heapq.heappush(heap, (nc, tick, nxt))
                if len(best) > limit:
                    return None, best
    return None, best


def path_to(parents, goal):
    """The chain of (state, move) from the BFS start to `goal`."""
    out = []
    s = goal
    while s is not None:
        prev, move = parents[s]
        out.append((s, move))
        s = prev
    out.reverse()
    return out


def waypoints(cols: Columns, mover: Mover, chain, margin=0.15):
    """A BFS chain as steering waypoints for an autopilot: string-pulled along flat floor, with every
    floor change, crouch change and airborne take-off kept. Each waypoint is
    {"p": [x, y, z], "crouch": bool, "air": null | {"dir": k, "vy": v}} (air = how it is reached)."""
    def crouch_at(c, y):
        return mover.crouch_height is not None and not cols.free(c, y, mover.height)

    def flat_clear(a, b, y, crouch):
        (ax, az), (bx, bz) = a, b
        n = max(1, int(math.hypot(bx - ax, bz - az) / 0.08))
        h = mover.crouch_height if crouch else mover.height
        for i in range(n + 1):
            t = i / n
            px, pz = ax + (bx - ax) * t, az + (bz - az) * t
            # keep `margin` off anything: the bot steering this line is never exactly on it
            for ox, oz in ((0.0, 0.0), (margin, 0.0), (-margin, 0.0), (0.0, margin), (0.0, -margin)):
                c = cols.cell(px + ox, pz + oz)
                if c < 0 or not cols.free(c, y, h):
                    return False
                f = cols.floor(c, y + 0.05)
                if f is None or abs(f - y) > 0.03:
                    return False
        return True

    pts = []
    for (c, y), move in chain:
        x, z = cols.centre(c)
        pts.append({"p": [round(x, 3), y, round(z, 3)], "crouch": crouch_at(c, y), "move": move})
    if not pts:
        return []
    out = [pts[0]]
    i = 0
    while i < len(pts) - 1:
        a = pts[i]
        j = i + 1
        # extend while the next point is a plain walk on the same floor, same stance, in a clear line
        while (j + 1 < len(pts) and pts[j + 1]["move"] is None and pts[j]["move"] is None
               and abs(pts[j + 1]["p"][1] - a["p"][1]) < 0.01 and pts[j + 1]["crouch"] == a["crouch"]
               and pts[j]["crouch"] == a["crouch"]
               and flat_clear((a["p"][0], a["p"][2]), (pts[j + 1]["p"][0], pts[j + 1]["p"][2]), a["p"][1], a["crouch"])):
            j += 1
        out.append(pts[j])
        i = j
    res = []
    for w in out:
        mv = w["move"]
        air = {"dir": mv[1], "vy": mv[2]} if mv and mv[0] == "air" else ({"dir": -1, "vy": 1.0} if mv else None)
        res.append({"p": w["p"], "crouch": w["crouch"], "air": air})
    return res


def near_goal(cols: Columns, x, y, z, radius, ytol=1.2):
    def fn(s):
        cx, cz = cols.centre(s[0])
        return (cx - x) ** 2 + (cz - z) ** 2 <= radius * radius and abs(s[1] - y) <= ytol
    return fn


# ---------------------------------------------------------------------------
#  geometry lint (static)
# ---------------------------------------------------------------------------
def _inside(b, p, pad=0.0):
    return all(b["min"][i] - pad <= p[i] <= b["max"][i] + pad for i in range(3))


def lint_notes(notes, boxes):
    """Every chalk note must sit on a surface (a box right behind it) and not be buried in one."""
    errs = []
    for nt in notes:
        p, n = nt["pos"], nt["n"]
        w, hh = nt.get("w", 1.0), nt.get("h", 1.0)
        # tangents: for a floor note u=x, v=z; for walls u = horizontal along the wall, v = up
        if abs(n[1]) > 0.5:
            u, v = (1, 0, 0), (0, 0, 1)
        else:
            u, v = (n[2], 0, -n[0]), (0, 1, 0)
        pts = [p]
        for su, sv in ((-0.4, -0.4), (0.4, -0.4), (-0.4, 0.4), (0.4, 0.4)):
            pts.append([p[i] + u[i] * su * w + v[i] * sv * hh for i in range(3)])
        for q in pts:
            back = [q[i] - n[i] * 0.06 for i in range(3)]
            front = [q[i] + n[i] * 0.03 for i in range(3)]
            if not any(_inside(b, back) for b in boxes):
                errs.append(f"note {nt['id']}: nothing behind it at {[round(c, 2) for c in q]}")
                break
            hit = next((b for b in boxes if _inside(b, front) and "light" not in b["flags"]), None)
            if hit is not None:
                errs.append(f"note {nt['id']}: buried in box {hit['id']} at {[round(c, 2) for c in q]}")
                break
    return errs


def lint_bounds(level, cpp_grid=64.0, max_boxes=2048, nav_cells=384, nav_cell=0.5):
    errs = []
    if len(level.world) > max_boxes:
        errs.append(f"{len(level.world)} world boxes > kMaxBoxes {max_boxes}")
    for b in level.world:
        if b["min"][0] < -cpp_grid or b["max"][0] > cpp_grid or b["min"][2] < -cpp_grid or b["max"][2] > cpp_grid:
            errs.append(f"world box {b['id']} leaves the C++ hash grid [-{cpp_grid},{cpp_grid})")
    x0, x1, z0, z1 = level.bounds
    if (x1 - x0) / nav_cell > nav_cells or (z1 - z0) / nav_cell > nav_cells:
        errs.append(f"bounds {level.bounds} exceed the {nav_cells}x{nav_cells} navmesh at {nav_cell} m")
    if len(level.graphs) > 8:
        errs.append(f"{len(level.graphs)} graphs > 8 tracked by MissionFacts")
    if len(level.agents) > 16:
        errs.append(f"{len(level.agents)} C++ agents > 16 named agents tracked by MissionFacts")
    return errs
