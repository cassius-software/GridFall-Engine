#!/usr/bin/env python3
"""GRIDFALL level kit: author large, realistic box-world levels as code, emit GridScript YAML.

The engine's worlds are axis-aligned boxes (yaw-only instances). Authoring a 120 m campus box by
box in YAML is unworkable, so a level is written as a short Python script against this kit
(walls with door and window openings, slabs with stair holes, U-shaped stairwells, lockers, desks,
light panels, fences, vehicles ...) and the kit writes the mission YAML that `gridc mission`
compiles. The YAML stays the source of truth that the C++ simulation and the studio both read;
`tools/levels/build_<level>.py --check` proves the checked-in YAML is what the script produces.

Two kinds of boxes:
  * world boxes   -> `world.boxes`  : compiled by gridc into the .gmb, simulated by C++ and studio
  * studio boxes  -> `studio.boxes` : read only by scripts/pack_viewer.py for the browser level -
                                      dressing (floor finishes, desks, chalk ledges, bars) and
                                      teaching obstacles the C++ capsule cannot use (crawl gaps,
                                      jump barricades, the Venom shutter). gridc ignores `studio:`.

Clean-room: written from scratch for this engine; no third-party code or data.
"""
from __future__ import annotations

import math
from typing import Iterable

MATERIALS = ("glass", "drywall", "concrete", "steel", "bedrock")
FLAGS = ("solid", "destructible", "light", "sound_portal", "cover", "structural")

# Palette (display-referred, the photoreal renderer squares it). Named so a level reads like a
# material sheet and a re-skin is one edit.
PAL = {
    "brick":       [0.62, 0.36, 0.30],
    "brick_dark":  [0.46, 0.27, 0.23],
    "plaster":     [0.80, 0.78, 0.72],
    "plaster_grn": [0.52, 0.62, 0.54],
    "plaster_blu": [0.56, 0.62, 0.70],
    "ceiling":     [0.84, 0.83, 0.80],
    "terrazzo":    [0.62, 0.60, 0.56],
    "lino":        [0.50, 0.56, 0.50],
    "lino_blu":    [0.44, 0.52, 0.60],
    "wood_floor":  [0.70, 0.50, 0.30],
    "wood":        [0.52, 0.36, 0.22],
    "chalkboard":  [0.12, 0.24, 0.18],
    "cork":        [0.66, 0.50, 0.32],
    "locker_blu":  [0.22, 0.36, 0.62],
    "locker_red":  [0.62, 0.17, 0.14],
    "locker_grn":  [0.24, 0.46, 0.32],
    "steel":       [0.56, 0.58, 0.62],
    "steel_dark":  [0.30, 0.32, 0.35],
    "door":        [0.44, 0.30, 0.18],
    "door_steel":  [0.36, 0.40, 0.44],
    "yellow":      [0.96, 0.78, 0.10],
    "hazard_red":  [0.82, 0.16, 0.12],
    "grass":       [0.24, 0.40, 0.16],
    "track":       [0.58, 0.24, 0.16],
    "line_white":  [0.92, 0.92, 0.88],
    "concrete":    [0.50, 0.50, 0.48],
    "kerb":        [0.62, 0.62, 0.60],
    "light_cool":  [1.00, 0.97, 0.90],
    "light_warm":  [1.00, 0.72, 0.42],
    "light_sodium":[1.00, 0.62, 0.26],
    "exit_red":    [1.00, 0.16, 0.10],
    "glass":       [0.46, 0.66, 0.74],
    "bus_yellow":  [0.94, 0.66, 0.08],
    "car_a":       [0.20, 0.24, 0.30],
    "car_b":       [0.55, 0.10, 0.10],
    "car_c":       [0.70, 0.70, 0.72],
    "foliage":     [0.16, 0.28, 0.12],
    "bark":        [0.30, 0.22, 0.16],
}

R3 = lambda v: round(float(v), 3)   # noqa: E731


def _num(v: float) -> str:
    r = round(float(v), 3)
    if r == int(r):
        return f"{int(r)}.0"
    return repr(r)


def _vec(v: Iterable[float]) -> str:
    return "[" + ", ".join(_num(x) for x in v) + "]"


class Level:
    """A level under construction: boxes, volumes, agents, vehicles, intel and studio data."""

    def __init__(self, mission: str, district: str, bounds, spawn, spawn_yaw: float = 0.0,
                 nav_height: float = 8.0):
        self.mission = mission
        self.district = district
        self.bounds = [float(x) for x in bounds]
        self.spawn = [float(x) for x in spawn]
        self.spawn_yaw = float(spawn_yaw)
        self.nav_height = float(nav_height)
        self.world: list[dict] = []        # world.boxes (C++ + studio)
        self.studio_boxes: list[dict] = [] # studio.boxes (browser only)
        self.graphs: list[str] = []
        self.volumes: list[dict] = []
        self.agents: list[dict] = []
        self.studio_agents: list[dict] = []
        self.vehicles: list[dict] = []
        self.intel: list[dict] = []
        self.objectives: list[dict] = []
        self.branch: list[dict] = []
        self.beats: list[dict] = []
        self.traps: list[dict] = []
        self.loadout: dict = {}
        self.studio: dict = {}
        self._ids: set = set()
        self._counters: dict = {}

    # ------------------------------------------------------------------ ids
    def uid(self, prefix: str) -> str:
        n = self._counters.get(prefix, 0)
        while True:
            name = f"{prefix}_{n}"
            n += 1
            if name not in self._ids:
                self._counters[prefix] = n
                return name

    # ------------------------------------------------------------------ boxes
    def box(self, name: str | None, mn, mx, mat: str = "concrete", flags=("solid",), color=None,
            studio: bool = False, prefix: str = "box", **extra) -> str | None:
        """Add one axis-aligned box. Degenerate boxes (any extent < 1 mm) are skipped."""
        mn = [R3(x) for x in mn]
        mx = [R3(x) for x in mx]
        lo = [min(a, b) for a, b in zip(mn, mx)]
        hi = [max(a, b) for a, b in zip(mn, mx)]
        if any(h - l < 0.001 for l, h in zip(lo, hi)):
            return None
        if mat not in MATERIALS:
            raise ValueError(f"unknown material {mat}")
        for f in flags:
            if f not in FLAGS:
                raise ValueError(f"unknown flag {f}")
        if name is None:
            name = self.uid(prefix)
        if name in self._ids:
            raise ValueError(f"duplicate box id {name}")
        self._ids.add(name)
        b = {"id": name, "min": lo, "max": hi, "material": mat, "flags": list(flags)}
        if color is not None:
            b["color"] = [R3(c) for c in (PAL[color] if isinstance(color, str) else color)]
        for k, v in extra.items():
            if v is not None:
                b[k] = v
        (self.studio_boxes if studio else self.world).append(b)
        return name

    def member(self, name, mn, mx, hp: float, graph: str, mat="concrete", flags=None,
               supported_by=(), color=None, **extra) -> str:
        """A structural / destructible member of a named graph (gridc `member:` block)."""
        if graph not in self.graphs:
            self.graphs.append(graph)
        fl = list(flags) if flags else ["solid", "destructible", "structural", "sound_portal"]
        m = {"hp": float(hp), "graph": graph}
        if supported_by:
            m["supported_by"] = list(supported_by)
        return self.box(name, mn, mx, mat, fl, color, member=m, **extra)

    # ------------------------------------------------------------------ walls
    def wall_x(self, prefix, x0, x1, z, t, y0, y1, openings=(), mat="drywall", color="plaster",
               flags=("solid",), studio=False, glass=None):
        """Wall running along X at z (thickness t centred), from y0 to y1.

        openings: iterable of (a0, a1, oy0, oy1[, kind]) along X. kind 'glass' fills the hole with a
        pane (glass dict: {"destructible": bool, "color": ...}); 'door' leaves it open.
        """
        self._wall(prefix, 0, x0, x1, z, t, y0, y1, openings, mat, color, flags, studio, glass)

    def wall_z(self, prefix, z0, z1, x, t, y0, y1, openings=(), mat="drywall", color="plaster",
               flags=("solid",), studio=False, glass=None):
        """Wall running along Z at x."""
        self._wall(prefix, 2, z0, z1, x, t, y0, y1, openings, mat, color, flags, studio, glass)

    def _wall(self, prefix, axis, a0, a1, c, t, y0, y1, openings, mat, color, flags, studio, glass):
        ops = sorted([tuple(o) for o in openings], key=lambda o: o[0])

        def emit(b0, b1, yy0, yy1, m=mat, col=color, fl=flags, st=studio, pre=prefix):
            if b1 - b0 < 0.001 or yy1 - yy0 < 0.001:
                return None
            if axis == 0:
                return self.box(None, [b0, yy0, c - t / 2], [b1, yy1, c + t / 2], m, fl, col, st, pre)
            return self.box(None, [c - t / 2, yy0, b0], [c + t / 2, yy1, b1], m, fl, col, st, pre)

        cur = a0
        for o in ops:
            o0, o1, oy0, oy1 = o[0], o[1], o[2], o[3]
            kind = o[4] if len(o) > 4 else "door"
            emit(cur, o0, y0, y1)                       # pier before the opening
            emit(o0, o1, y0, oy0)                       # sill
            emit(o0, o1, oy1, y1)                       # lintel
            if kind == "glass":
                g = glass or {}
                fl = ["solid", "destructible"] if g.get("destructible") else ["solid"]
                emit(o0, o1, oy0, oy1, m="glass", col=g.get("color", "glass"), fl=fl,
                     st=g.get("studio", studio), pre=prefix + "_pane")
                if g.get("bars"):
                    n = max(2, int((o1 - o0) / 0.18))
                    for k in range(1, n):
                        a = o0 + (o1 - o0) * k / n
                        if axis == 0:
                            self.box(None, [a - 0.012, oy0, c - t / 2 - 0.06], [a + 0.012, oy1, c - t / 2 - 0.035],
                                     "steel", ("solid",), "steel_dark", True, prefix + "_bar")
                        else:
                            self.box(None, [c - t / 2 - 0.06, oy0, a - 0.012], [c - t / 2 - 0.035, oy1, a + 0.012],
                                     "steel", ("solid",), "steel_dark", True, prefix + "_bar")
            cur = o1
        emit(cur, a1, y0, y1)

    # ------------------------------------------------------------------ slabs
    def slab(self, prefix, x0, x1, z0, z1, y0, y1, holes=(), mat="concrete", color="concrete",
             flags=("solid",), studio=False, **extra):
        """Rectangular slab minus rectangular holes, decomposed into strips along X."""
        xs = {x0, x1}
        for h in holes:
            xs.add(min(max(h[0], x0), x1))
            xs.add(min(max(h[1], x0), x1))
        xs = sorted(xs)
        for i in range(len(xs) - 1):
            sx0, sx1 = xs[i], xs[i + 1]
            if sx1 - sx0 < 0.001:
                continue
            mid = (sx0 + sx1) / 2
            cuts = sorted((max(h[2], z0), min(h[3], z1)) for h in holes if h[0] < mid < h[1])
            cz = z0
            for c0, c1 in cuts:
                if c0 > cz:
                    self.box(None, [sx0, y0, cz], [sx1, y1, c0], mat, flags, color, studio, prefix, **extra)
                cz = max(cz, c1)
            if cz < z1:
                self.box(None, [sx0, y0, cz], [sx1, y1, z1], mat, flags, color, studio, prefix, **extra)

    # ------------------------------------------------------------------ stairs
    def flight(self, prefix, axis: str, start: float, l0: float, l1: float, base_y: float,
               top_y: float, n: int, run: float, mat="concrete", color="terrazzo", studio=False):
        """A straight flight of n steps climbing from base_y to top_y.

        axis: '+x', '-x', '+z' or '-z' - the direction you walk to go UP. `start` is the coordinate
        of the first riser, [l0, l1] the lateral extent. Each step is a solid block down to base_y
        (the engine has no ramps; 0.42 m step-up handles real 0.19 m risers easily).
        """
        rise = (top_y - base_y) / n
        sgn = 1.0 if axis[0] == "+" else -1.0
        for i in range(n):
            a = start + sgn * run * i
            b = start + sgn * run * (i + 1)
            lo, hi = min(a, b), max(a, b)
            top = base_y + rise * (i + 1)
            if axis[1] == "x":
                self.box(None, [lo, base_y, l0], [hi, top, l1], mat, ("solid",), color, studio, prefix)
            else:
                self.box(None, [l0, base_y, lo], [l1, top, hi], mat, ("solid",), color, studio, prefix)
        return start + sgn * run * n

    # ------------------------------------------------------------------ dressing
    def light_panel(self, x, z, y, w=1.2, d=0.3, color="light_cool", studio=False, prefix="lamp"):
        """Ceiling light: a thin emissive panel just under the ceiling (not solid)."""
        return self.box(None, [x - w / 2, y - 0.05, z - d / 2], [x + w / 2, y, z + d / 2], "glass",
                        ("light",), color, studio, prefix)

    def lockers(self, prefix, a0, a1, c, facing: str, h=1.85, d=0.45, color="locker_blu", y=0.0):
        """A run of lockers against a wall, standing on floor height y.
        facing: '+z' / '-z' / '+x' / '-x' (the side the doors face)."""
        n = max(1, int(round((a1 - a0) / 2.0)))
        seg = (a1 - a0) / n
        for k in range(n):
            s0, s1 = a0 + seg * k + 0.01, a0 + seg * (k + 1) - 0.01
            if facing in ("+z", "-z"):
                z0, z1 = (c, c + d) if facing == "+z" else (c - d, c)
                self.box(None, [s0, y, z0], [s1, y + h, z1], "steel", ("solid", "cover"), color, True, prefix)
            else:
                x0, x1 = (c, c + d) if facing == "+x" else (c - d, c)
                self.box(None, [x0, y, s0], [x1, y + h, s1], "steel", ("solid", "cover"), color, True, prefix)

    def desk_grid(self, prefix, x0, x1, z0, z1, y, rows, cols, studio=True):
        """Classroom desks with chairs, as cover-height blocks."""
        dx = (x1 - x0) / cols
        dz = (z1 - z0) / rows
        for r in range(rows):
            for c in range(cols):
                cx = x0 + dx * (c + 0.5)
                cz = z0 + dz * (r + 0.5)
                self.box(None, [cx - 0.35, y, cz - 0.25], [cx + 0.35, y + 0.74, cz + 0.25], "drywall",
                         ("solid", "cover"), "wood", studio, prefix)
                self.box(None, [cx - 0.2, y, cz + 0.38], [cx + 0.2, y + 0.46, cz + 0.72], "steel",
                         ("solid",), "steel_dark", studio, prefix + "_chair")

    def chalkboard(self, prefix, a0, a1, c, y, facing: str, h=1.2):
        """Green chalkboard on a wall (studio dressing); returns its centre for a chalk note."""
        if facing in ("+z", "-z"):
            s = 1 if facing == "+z" else -1
            self.box(None, [a0, y, c], [a1, y + h, c + s * 0.04], "drywall", ("solid",), "chalkboard", True, prefix)
            self.box(None, [a0, y - 0.06, c], [a1, y, c + s * 0.10], "drywall", ("solid",), "wood", True, prefix + "_ledge")
            return [(a0 + a1) / 2, y + h / 2, c + s * 0.05]
        s = 1 if facing == "+x" else -1
        self.box(None, [c, y, a0], [c + s * 0.04, y + h, a1], "drywall", ("solid",), "chalkboard", True, prefix)
        self.box(None, [c, y - 0.06, a0], [c + s * 0.10, y, a1], "drywall", ("solid",), "wood", True, prefix + "_ledge")
        return [c + s * 0.05, y + h / 2, (a0 + a1) / 2]

    def fence(self, prefix, axis, a0, a1, c, h=2.6, post_every=3.0, studio_mesh=True):
        """Chain-link fence: steel posts and a top rail (world), see-through mesh panels (studio)."""
        n = max(1, int(math.ceil((a1 - a0) / post_every)))
        for k in range(n + 1):
            a = a0 + (a1 - a0) * k / n
            if axis == "x":
                self.box(None, [a - 0.05, 0, c - 0.05], [a + 0.05, h, c + 0.05], "steel", ("solid",), "steel", False, prefix + "_post")
            else:
                self.box(None, [c - 0.05, 0, a - 0.05], [c + 0.05, h, a + 0.05], "steel", ("solid",), "steel", False, prefix + "_post")
        # the mesh blocks movement but not sight: a thin solid glass-like panel in the C++ world would
        # block AI sight, so the world keeps a solid low kick-rail + rails and the studio draws mesh
        if axis == "x":
            self.box(None, [a0, 0, c - 0.03], [a1, h, c + 0.03], "steel", ("solid",), [0.42, 0.44, 0.46], studio_mesh, prefix + "_mesh")
            self.box(None, [a0, h - 0.06, c - 0.04], [a1, h, c + 0.04], "steel", ("solid",), "steel", False, prefix + "_rail")
        else:
            self.box(None, [c - 0.03, 0, a0], [c + 0.03, h, a1], "steel", ("solid",), [0.42, 0.44, 0.46], studio_mesh, prefix + "_mesh")
            self.box(None, [c - 0.04, h - 0.06, a0], [c + 0.04, h, a1], "steel", ("solid",), "steel", False, prefix + "_rail")

    def tree(self, prefix, x, z, h=6.0, r=2.2):
        self.box(None, [x - 0.18, 0, z - 0.18], [x + 0.18, h * 0.55, z + 0.18], "drywall", ("solid",), "bark", False, prefix + "_trunk")
        self.box(None, [x - r, h * 0.45, z - r], [x + r, h, z + r], "drywall", (), "foliage", True, prefix + "_crown")
        self.box(None, [x - r * 0.7, h * 0.85, z - r * 0.7], [x + r * 0.7, h * 1.12, z + r * 0.7], "drywall", (), "foliage", True, prefix + "_crown")

    def car(self, prefix, x, z, along_x=True, color="car_a", studio=False):
        L, W = (2.3, 0.95) if along_x else (0.95, 2.3)
        self.box(None, [x - L, 0.25, z - W], [x + L, 1.0, z + W], "steel", ("solid", "cover"), color, studio, prefix)
        cl, cw = (L * 0.55, W * 0.92) if along_x else (L * 0.92, W * 0.55)
        self.box(None, [x - cl, 1.0, z - cw], [x + cl, 1.5, z + cw], "glass", ("solid",), [0.20, 0.24, 0.28], studio, prefix + "_cab")

    def bus(self, prefix, x, z, along_x=True, studio=False):
        L, W = (5.6, 1.25) if along_x else (1.25, 5.6)
        self.box(None, [x - L, 0.35, z - W], [x + L, 3.0, z + W], "steel", ("solid", "cover"), "bus_yellow", studio, prefix)
        if along_x:
            self.box(None, [x - L + 0.4, 1.7, z - W - 0.02], [x + L - 1.4, 2.5, z + W + 0.02], "glass", ("solid",), [0.16, 0.18, 0.20], True, prefix + "_win")
        else:
            self.box(None, [x - W - 0.02, 1.7, z - L + 0.4], [x + W + 0.02, 2.5, z + L - 1.4], "glass", ("solid",), [0.16, 0.18, 0.20], True, prefix + "_win")

    def lamp_post(self, prefix, x, z, h=6.5, color="light_sodium"):
        self.box(None, [x - 0.08, 0, z - 0.08], [x + 0.08, h, z + 0.08], "steel", ("solid",), "steel_dark", False, prefix + "_pole")
        self.box(None, [x - 0.35, h - 0.12, z - 0.25], [x + 0.35, h, z + 0.25], "glass", ("light",), color, False, prefix + "_head")

    # ------------------------------------------------------------------ gameplay data
    def volume(self, name, center, radius, min_y=None, max_y=None):
        v = {"id": name, "center": [R3(c) for c in center], "radius_m": R3(radius)}
        v["min_y"] = R3(center[1] - 1.0 if min_y is None else min_y)
        v["max_y"] = R3(center[1] + 2.6 if max_y is None else max_y)
        self.volumes.append(v)
        return name

    def agent(self, name, pos, role="guard", squad=1, patrol=None, studio_only=False, floor_y=0.0,
              **extra):
        """A guard standing on floor height floor_y. `pos` is [x, z]; C++ drops it onto the first
        surface below floor_y + 1.5 (always emitted: the 8 m default would land indoor guards on roofs).
        A patrol longer than two points becomes a studio `route` (C++ walks its first two points)."""
        a = {"id": name, "pos": [R3(pos[0]), R3(pos[1])], "role": role, "squad": int(squad)}
        if patrol:
            a["patrol"] = [[R3(p[0]), R3(p[1])] for p in patrol[:2]]
        if floor_y is not None:
            a["floor_y"] = R3(floor_y)
        for k in ("plates", "hp", "armor_j", "team"):
            if k in extra:
                a[k] = extra.pop(k)
        studio = {k: v for k, v in extra.items() if v is not None}
        if patrol and len(patrol) > 2:
            studio["route"] = [[R3(p[0]), R3(p[1])] for p in patrol]
        if studio_only:
            a["studio_only"] = True
            a.update(studio)
            self.studio_agents.append(a)
        else:
            self.agents.append(a)
            if studio:
                self.studio.setdefault("agent_extras", {})[name] = studio
        return name

    # ------------------------------------------------------------------ YAML
    def to_yaml(self, header: str) -> str:
        out = []
        w = out.append
        for line in header.strip("\n").split("\n"):
            w("# " + line if line else "#")
        w(f'mission: "{self.mission}"')
        w(f'district: "{self.district}"')
        w("")
        if self.volumes:
            w("volumes:")
            for v in self.volumes:
                w(f'  - {{id: {v["id"]}, center: {_vec(v["center"])}, radius_m: {_num(v["radius_m"])}, '
                  f'min_y: {_num(v["min_y"])}, max_y: {_num(v["max_y"])}}}')
            w("")
        if self.beats:
            w("cutscene_beats:")
            for b in self.beats:
                w(f'  - {{pct: {int(b["pct"])}, label: "{b["label"]}", when: "{b["when"]}"}}')
            w("")
        w("objectives:")
        for o in self.objectives:
            parts = [f"id: {o['id']}", f"type: {o['type']}"]
            for k, v in o.items():
                if k in ("id", "type", "requires"):
                    continue
                parts.append(f"{k}: {_vec(v) if isinstance(v, list) else (_num(v) if isinstance(v, float) else v)}")
            parts.append("requires: [" + ", ".join(o.get("requires", [])) + "]")
            w("  - {" + ", ".join(parts) + "}")
        w("")
        if self.branch:
            w("branch:")
            for b in self.branch:
                w(f'  - {{when: "{b["when"]}", goto: {b["goto"]}, label: "{b["label"]}"}}')
            w("")
        w("world:")
        w(f"  bounds: {_vec(self.bounds)}")
        w(f"  nav_height_m: {_num(self.nav_height)}")
        w(f"  player_spawn: {_vec(self.spawn)}")
        w("  graphs: [" + ", ".join(self.graphs) + "]")
        w("  boxes:")
        for b in self.world:
            w("    - " + self._box_yaml(b))
        w("  agents:")
        for a in self.agents:
            w("    - " + self._agent_yaml(a))
        if self.vehicles:
            w("  vehicles:")
            for v in self.vehicles:
                w(f'    - {{type: {v["type"]}, pos: {_vec(v["pos"])}, yaw: {_num(v.get("yaw", 0.0))}}}')
        w("")
        if self.intel:
            w("intel:")
            for it in self.intel:
                w(f'  - {{file: {int(it["file"])}, pos: {_vec(it["pos"])}}}')
            w("")
        if self.traps:
            w("traps:")
            for t in self.traps:
                w("  - {" + ", ".join(f"{k}: {self._val(v)}" for k, v in t.items()) + "}")
            w("")
        if self.loadout:
            w("loadout: {" + ", ".join(f"{k}: {self._val(v)}" for k, v in self.loadout.items()) + "}")
            w("")
        w("# ---------------------------------------------------------------------------")
        w("# studio: browser-only level data (ignored by gridc, read by scripts/pack_viewer.py)")
        w("# ---------------------------------------------------------------------------")
        w("studio:")
        w("  boxes:")
        for b in self.studio_boxes:
            w("    - " + self._box_yaml(b))
        w("  agents:")
        for a in self.studio_agents:
            w("    - " + self._agent_yaml(a))
        for k, v in self.studio.items():
            w(f"  {k}: " + self._val(v))
        return "\n".join(out) + "\n"

    @staticmethod
    def _val(v) -> str:
        import json
        if isinstance(v, bool):
            return "true" if v else "false"
        if isinstance(v, (int, float)):
            return _num(v) if isinstance(v, float) else str(v)
        if isinstance(v, str):
            return json.dumps(v)
        return json.dumps(v, separators=(", ", ": "))

    def _box_yaml(self, b: dict) -> str:
        parts = [f"id: {b['id']}", f"min: {_vec(b['min'])}", f"max: {_vec(b['max'])}",
                 f"material: {b['material']}", "flags: [" + ", ".join(b["flags"]) + "]"]
        if "color" in b:
            parts.append(f"color: {_vec(b['color'])}")
        if "member" in b:
            m = b["member"]
            mp = [f"hp: {_num(m['hp'])}", f"graph: {m['graph']}"]
            if m.get("supported_by"):
                mp.append("supported_by: [" + ", ".join(m["supported_by"]) + "]")
            parts.append("member: {" + ", ".join(mp) + "}")
        for k, v in b.items():
            if k in ("id", "min", "max", "material", "flags", "color", "member"):
                continue
            parts.append(f"{k}: {self._val(v)}")
        return "{" + ", ".join(parts) + "}"

    def _agent_yaml(self, a: dict) -> str:
        parts = []
        for k, v in a.items():
            if k in ("pos",) or (isinstance(v, list) and v and isinstance(v[0], (int, float))):
                parts.append(f"{k}: {_vec(v)}")
            elif k == "patrol" or k == "route":
                parts.append(f"{k}: [" + ", ".join(_vec(p) for p in v) + "]")
            elif k == "plates":
                parts.append("plates: [" + ", ".join(v) + "]")
            elif k in ("id", "role", "team"):
                parts.append(f"{k}: {v}")
            else:
                parts.append(f"{k}: {self._val(v)}")
        return "{" + ", ".join(parts) + "}"

    def stats(self) -> dict:
        return {"world_boxes": len(self.world), "studio_boxes": len(self.studio_boxes),
                "agents": len(self.agents), "studio_agents": len(self.studio_agents),
                "volumes": len(self.volumes), "vehicles": len(self.vehicles)}
