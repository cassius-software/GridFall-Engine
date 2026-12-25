#!/usr/bin/env python3
"""Generate content/missions/m4_industrial_crucible.yaml - LEVEL 5, THE INDUSTRIAL CRUCIBLE (campaign m4).

    python3 tools/levels/build_m4.py                      # rewrite the YAML (and lint it)
    python3 tools/levels/build_m4.py --check              # exit 1 if the checked-in YAML is stale
    python3 tools/levels/build_m4.py --lint [-q]          # lint only
    python3 tools/levels/build_m4.py --cpp-route tests/m4_route.hpp [--verify]
    python3 tools/levels/build_m4.py --paths build/agent_m4/m4_paths.json
    python3 tools/levels/build_m4.py --navpaths           # dev aid: C++ AI path lengths (see nav_paths)

THE PITCH
  The Grid's Rainline steel works, the industrial district, in the rain. The foundry that cast the guns
  Winters fed to East Island. PHANTOM's own asset profile (Winters File 07, taken in m3) gave Kira the
  maintenance vent in the melt shop's south wall, by the crucible, which bypasses his sightlines. She comes
  in through the drainage culvert in the east perimeter wall, along the dark service lane, through the vent;
  takes the last three Winters Files (the control room, the scrap yard weighbridge, the rolling mill
  foreman's office); brings the crucible down off its struts; and when PHANTOM comes down off his catwalk
  for her - camouflage, sprint augment, a blade out of nowhere - she kills him. His death is the signal:
  Reaper's Delta Squad comes in along the rail sidings and Prosecutor Phoenix's elite detail through the
  yard gate, and they meet each other in the slag yard. She holds the vent while they fight over it, and
  leaves the way she came in, under Venom.

LAYOUT (metres; +X east, +Z north, Y up). One steel works, 124 x 112 m.
  x[-26,26]  z[-12,8]    MELT SHOP: 16 m eaves; the crucible on two struts (x 7-11), the EAF furnace at the
                         east end, PHANTOM's catwalk along the north wall (deck 3.6, z 5.2-7.3) with a stair
                         down into the ladle aisle and one at its west end; the vent (entry_3) x[13,15] south
  x[-26,-8]  z[-24,-12]  CONTROL BLOCK: MCC room, U-stair, control room at 4.6 m (File 09), window on the hall
  x[-61,-26] z[-24,20]   SCRAP YARD: piles, magnet gantry, scrap bins, weighbridge office (File 08)
  z[8,24]                NORTH YARD: road, containers, conveyor gallery overhead, the LZ
  x[-46,30]  z[24,40]    ROLLING MILL: reheat furnace, roller table, three stands, cooling bed, the pulpit
                         (4.6 m), foreman's office (File 10)
  z[-52,-24]             SLAG YARD: rail sidings A/B/C, hopper cars, gondolas, slag pots, slag bay, the
                         mechanical-draft cooling tower; the yard gate (W) where Phoenix's detail comes in
  x[26,61]               EAST: service lane, baghouse on legs, the STACK (the landmark), fan house,
                         transformer yard, oxygen tanks; NE helipad and Grid car park
  z[47,56]               the canal (boundary); W/E precast perimeter walls; S rail embankment

C++ DESIGN NOTES (src/ is fixed; the level is designed inside it)
  * nav_height 4.0: PHANTOM's catwalk deck (3.6) is on the AI's single nav layer, so the C++ PHANTOM paths
    along it and down its stair. Every opening the AI uses is >= 1.8 m wide, and its C++ lintel starts at
    LINTEL (4.3 m, above the nav ray) with a studio-only infill down to the real door head; upper floors
    (control room, pulpit) start above 4.0 m, so the AI walks the ground under them.
  * The catwalk has no C++ handrail (the studio has full rails): the strut shots from (11.4, 0.9) reach
    PHANTOM's whole patrol (x 0-14 on the deck) inside the 14 m hearing radius with a clear line, so the
    12 ga brings him down the stair at her. melt_radio (a radio operator facing away from the vent) hears
    the same shots and keys up.
  * Every agent, patrol point, portal and trap portal is on one nav island with every ground space Kira
    crosses (missionkit's [nav] line); AI paths are kept short (open yards, wide doors): the C++ AI keeps
    at most 16 string-pulled points of a path (--navpaths checks the long ones).
  * The vent (2.0 m, a real 2.2 m head in C++) sits on the 0.4 m south wall, which no nav cell centre falls
    inside, so the AI ray finds the floor and the head clears the 1.75 m capsule: hunters can come in
    through the vent. The intake louvre bays either side of it are open in C++ from a 0.9 m sill to the
    2.2 m head - no feet through them, but sightlines and rounds from the slag yard pass: the siege at
    the vent is a firefight through the louvres, and the misses crack past Kira at the hold (the
    supersonic snaps). The melt shop, the rolling mill and the control
    block have C++ roofs and the west charging door's head is 6.0 m, so the recon rotorcraft's sniper
    (escalation tier 4) cannot see into the hall or fly into it.

Clean-room: written from scratch for this engine.
"""
from __future__ import annotations

import heapq
import math
import os
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from levelkit import Level, PAL  # noqa: E402
import missionkit as mk  # noqa: E402

PI = math.pi
NAV_H = 4.0          # the C++ AI's nav ray starts here (just over PHANTOM's deck at 3.6)
LINTEL = 4.3         # C++ door lintels start here; a studio infill closes the wall to the real door head
DECK = 3.6           # PHANTOM's catwalk deck (test anchor (2.0, 3.6, 6.5))
CR_FLOOR = 4.6       # control room / pulpit floor
EAVE = 16.0          # melt shop eaves

# ---------------------------------------------------------------------------- material sheet (night)
C = {
    "conc":      [0.34, 0.34, 0.33],
    "conc_dk":   [0.21, 0.21, 0.21],
    "conc_lt":   [0.50, 0.49, 0.47],
    "precast":   [0.44, 0.43, 0.41],
    "asphalt":   [0.085, 0.088, 0.095],
    "asphalt_w": [0.11, 0.115, 0.125],
    "oil":       [0.05, 0.05, 0.055],
    "clad":      [0.27, 0.33, 0.37],
    "clad_dk":   [0.18, 0.22, 0.25],
    "clad_rib":  [0.33, 0.39, 0.43],
    "clad_rust": [0.40, 0.25, 0.17],
    "clad_mill": [0.36, 0.34, 0.30],
    "brick":     [0.38, 0.21, 0.16],
    "steel":     PAL["steel"],
    "steel_dk":  PAL["steel_dark"],
    "rust":      [0.37, 0.20, 0.11],
    "rust_dk":   [0.24, 0.14, 0.09],
    "soot":      [0.07, 0.07, 0.07],
    "yellow":    PAL["yellow"],
    "hazard":    PAL["hazard_red"],
    "white":     [0.86, 0.86, 0.82],
    "slag":      [0.19, 0.17, 0.15],
    "scrap":     [0.29, 0.21, 0.15],
    "scrap2":    [0.35, 0.32, 0.29],
    "scrap3":    [0.22, 0.20, 0.19],
    "grid_blue": [0.10, 0.16, 0.30],
    "grid_red":  [0.55, 0.08, 0.06],
    "glow":      [1.00, 0.45, 0.12],
    "glow_hot":  [1.00, 0.66, 0.28],
    "sodium":    PAL["light_sodium"],
    "cool":      PAL["light_cool"],
    "warm":      PAL["light_warm"],
    "beacon":    [1.00, 0.12, 0.08],
    "screen":    [0.32, 0.62, 0.92],
    "water":     [0.03, 0.05, 0.06],
    "glass":     [0.30, 0.42, 0.48],
    "glass_dk":  [0.10, 0.13, 0.15],
    "ballast":   [0.20, 0.19, 0.18],
    "sleeper":   [0.19, 0.14, 0.10],
    "rail":      [0.46, 0.44, 0.42],
    "rubber":    [0.05, 0.05, 0.05],
    "green":     [0.18, 0.30, 0.21],
    "orange":    [0.72, 0.34, 0.08],
    "crane":     [0.80, 0.60, 0.10],
    "wood":      PAL["wood"],
    "office":    [0.62, 0.60, 0.55],
    "lino":      [0.32, 0.35, 0.34],
    "cabinet":   [0.52, 0.55, 0.52],
    "tank":      [0.70, 0.72, 0.72],
}


class Rng:
    """Deterministic LCG (python's hash() is salted per process; the YAML must be reproducible)."""

    def __init__(self, seed: str):
        self.s = zlib.crc32(seed.encode()) & 0x7FFFFFFF or 1

    def r(self) -> float:
        self.s = (self.s * 1103515245 + 12345) & 0x7FFFFFFF
        return self.s / 0x7FFFFFFF

    def u(self, a, b) -> float:
        return a + (b - a) * self.r()


class CrucibleLevel(Level):
    """levelkit.Level plus the top-level keys this mission keeps from its greybox (gridc reads rewards)."""

    extra_top = ""

    def to_yaml(self, header: str) -> str:
        text = super().to_yaml(header)
        marker = f'district: "{self.district}"\n'
        return text.replace(marker, marker + self.extra_top, 1)


# ---------------------------------------------------------------------------------------- helpers
def W(L, name, mn, mx, color, mat="concrete", flags=("solid",), prefix="box", **kw):
    """A world box (C++ + studio)."""
    return L.box(name, mn, mx, mat, flags, color, prefix=prefix, **kw)


def S(L, mn, mx, color, mat="drywall", prefix="dress", solid=False, flags=None, **kw):
    """A studio-only box (browser dressing; non-solid unless asked)."""
    fl = tuple(flags) if flags is not None else (("solid",) if solid else ())
    return L.box(None, mn, mx, mat, fl, color, studio=True, prefix=prefix, **kw)


def lamp(L, x, y, z, w=0.6, d=0.6, color="sodium", world=True, prefix="lamp"):
    """An emissive lamp head hanging with its underside at y. world=True: a C++ stealth light too
    (GeometryWorld::light_level counts every light box within ~10 m, by xz distance only)."""
    col = C[color] if isinstance(color, str) else color
    return L.box(None, [x - w / 2, y, z - d / 2], [x + w / 2, y + 0.12, z + d / 2], "glass", ("light",), col,
                 studio=not world, prefix=prefix)


def wall(L, prefix, axis, a0, a1, c, y0, y1, ops=(), t=0.4, color=None, mat="concrete", glass_col=None,
         studio=False):
    """A wall along X (axis 'x', at z = c) or Z (axis 'z', at x = c), thickness t, from y0 to y1.

    ops: (o0, o1, oy0, oy1, kind) along the wall:
      'door'  an opening the C++ AI paths through: its C++ lintel starts at LINTEL (over the nav ray), a
              studio-only infill closes the wall down to the real head oy1
      'hole'  a plain opening (lintel at oy1 in both worlds; Kira-only doors, big roller-door openings)
      'glass' a window: C++ glass pane in the hole
      'sglass' a window with a studio-only pane (the C++ sees and shoots through an open hole)
    """
    col = color if color is not None else C["clad"]

    def emit(b0, b1, yy0, yy1, st=studio, m=mat, cc=col, pre=prefix, fl=("solid",)):
        if b1 - b0 < 0.001 or yy1 - yy0 < 0.001:
            return None
        if axis == "x":
            return L.box(None, [b0, yy0, c - t / 2], [b1, yy1, c + t / 2], m, fl, cc, st, pre)
        return L.box(None, [c - t / 2, yy0, b0], [c + t / 2, yy1, b1], m, fl, cc, st, pre)

    cur = a0
    for o in sorted(ops, key=lambda o: o[0]):
        o0, o1, oy0, oy1, kind = o
        emit(cur, o0, y0, y1)
        emit(o0, o1, y0, oy0)
        if kind == "door" and oy1 < LINTEL and not studio:
            emit(o0, o1, LINTEL, y1)
            emit(o0, o1, oy1, LINTEL, st=True, pre=prefix + "_infill")
        else:
            emit(o0, o1, oy1, y1)
        if kind == "glass":
            emit(o0, o1, oy0, oy1, m="glass", cc=glass_col or C["glass"], pre=prefix + "_pane")
        elif kind == "sglass":
            emit(o0, o1, oy0, oy1, st=True, m="glass", cc=glass_col or C["glass"], pre=prefix + "_pane")
        cur = o1
    emit(cur, a1, y0, y1)


def face(L, axis, n, c, a0, a1, y0, y1, d0, d1, color, mat="drywall", prefix="dress", solid=False):
    """A studio box on a facade plane: axis 'x' = the facade runs along X at z=c (outward normal n in z),
    axis 'z' = along Z at x=c. d0..d1 is the depth off the plane (positive = outward)."""
    p0, p1 = c + n * d0, c + n * d1
    lo, hi = min(p0, p1), max(p0, p1)
    if axis == "x":
        return S(L, [a0, y0, lo], [a1, y1, hi], color, mat, prefix, solid)
    return S(L, [lo, y0, a0], [hi, y1, a1], color, mat, prefix, solid)


def ribs(L, axis, n, c, a0, a1, y0, y1, step=1.2, color=None, skip=()):
    """Trapezoidal cladding ribs (studio) on a facade, skipping openings [(s0, s1, top)]."""
    col = color or C["clad_rib"]
    k = int((a1 - a0) / step)
    for i in range(1, k):
        a = a0 + i * step
        lo = y0
        for s0, s1, top in skip:
            if s0 - 0.1 <= a <= s1 + 0.1:
                lo = max(lo, top)
        if lo < y1 - 0.2:
            face(L, axis, n, c, a - 0.05, a + 0.05, lo, y1, 0.0, 0.07, col, "steel", "rib")


def flight(L, name0, prefix, axis, start, l0, l1, base_y, top_y, n, run, color, mat="concrete", studio=False):
    """levelkit's flight, but the first step can carry an exact id (catwalk_stairs)."""
    rise = (top_y - base_y) / n
    sgn = 1.0 if axis[0] == "+" else -1.0
    for i in range(n):
        a = start + sgn * run * i
        b = start + sgn * run * (i + 1)
        lo, hi = min(a, b), max(a, b)
        top = base_y + rise * (i + 1)
        nm = name0 if (i == 0 and name0) else None
        if axis[1] == "x":
            L.box(nm, [lo, base_y, l0], [hi, top, l1], mat, ("solid",), color, studio, prefix)
        else:
            L.box(nm, [l0, base_y, lo], [l1, top, hi], mat, ("solid",), color, studio, prefix)
    return start + sgn * run * n


def handrail(L, axis, a0, a1, c, y, h=1.05, posts=1.5, color=None):
    """Studio handrail: top rail + mid rail (solid, see-through) and posts (dressing)."""
    col = color or C["yellow"]
    if axis == "x":
        S(L, [a0, y + h - 0.05, c - 0.03], [a1, y + h, c + 0.03], col, "steel", "rail", True, seethrough=True)
        S(L, [a0, y + 0.5, c - 0.02], [a1, y + 0.54, c + 0.02], col, "steel", "rail", True, seethrough=True)
        S(L, [a0, y, c - 0.015], [a1, y + 0.12, c + 0.015], C["steel_dk"], "steel", "toe")
        k = max(1, int((a1 - a0) / posts))
        for i in range(k + 1):
            a = a0 + (a1 - a0) * i / k
            S(L, [a - 0.025, y, c - 0.025], [a + 0.025, y + h, c + 0.025], col, "steel", "rpost")
    else:
        S(L, [c - 0.03, y + h - 0.05, a0], [c + 0.03, y + h, a1], col, "steel", "rail", True, seethrough=True)
        S(L, [c - 0.02, y + 0.5, a0], [c + 0.02, y + 0.54, a1], col, "steel", "rail", True, seethrough=True)
        S(L, [c - 0.015, y, a0], [c + 0.015, y + 0.12, a1], C["steel_dk"], "steel", "toe")
        k = max(1, int((a1 - a0) / posts))
        for i in range(k + 1):
            a = a0 + (a1 - a0) * i / k
            S(L, [c - 0.025, y, a - 0.025], [c + 0.025, y + h, a + 0.025], col, "steel", "rpost")


def stair_rails(L, axis, start, l0, l1, base_y, top_y, run_len):
    """Raked studio handrails on both sides of a straight flight (stepped in 4 segments)."""
    sgn = 1.0 if axis[0] == "+" else -1.0
    seg = 4
    for k in range(seg):
        a = start + sgn * run_len * k / seg
        b = start + sgn * run_len * (k + 1) / seg
        lo, hi = min(a, b), max(a, b)
        y = base_y + (top_y - base_y) * (k + 0.5) / seg
        for side in (l0 - 0.04, l1 + 0.04):
            if axis[1] == "x":
                S(L, [lo, y + 0.95, side - 0.025], [hi, y + 1.0, side + 0.025], C["yellow"], "steel", "srail",
                  True, seethrough=True)
            else:
                S(L, [side - 0.025, y + 0.95, lo], [side + 0.025, y + 1.0, hi], C["yellow"], "steel", "srail",
                  True, seethrough=True)


def floor_patch(L, x0, x1, z0, z1, color, y=0.0, prefix="floor"):
    S(L, [x0, y, z0], [x1, y + 0.012, z1], color, "drywall", prefix)


def stripe(L, x0, x1, z0, z1, color=None, y=0.0):
    S(L, [x0, y + 0.012, z0], [x1, y + 0.02, z1], color or C["yellow"], "drywall", "stripe")


def pole_lamp(L, prefix, x, z, h=8.0, arm=(0.0, 0.0), color="sodium", world=True):
    """Light pole: steel pole (C++ thin) + an emissive head on an arm."""
    W(L, None, [x - 0.1, 0, z - 0.1], [x + 0.1, h, z + 0.1], C["steel_dk"], "steel", prefix=prefix + "_pole")
    ax, az = arm
    if ax or az:
        S(L, [min(x, x + ax) - 0.04, h - 0.1, min(z, z + az) - 0.04], [max(x, x + ax) + 0.04, h, max(z, z + az) + 0.04],
          C["steel_dk"], "steel", prefix + "_arm")
    lamp(L, x + ax, h - 0.12, z + az, 0.7, 0.4, color, world, prefix + "_head")


def mast(L, prefix, x, z, h=18.0, color="cool", world=True):
    """Floodlight mast: lattice-look pole (C++) and a head frame of four lamps."""
    W(L, None, [x - 0.25, 0, z - 0.25], [x + 0.25, h, z + 0.25], C["steel_dk"], "steel", prefix=prefix + "_pole")
    S(L, [x - 1.4, h - 0.1, z - 0.3], [x + 1.4, h + 0.1, z + 0.3], C["steel_dk"], "steel", prefix + "_frame")
    for k, dx in enumerate((-1.05, -0.35, 0.35, 1.05)):
        lamp(L, x + dx, h - 0.45, z, 0.5, 0.35, color, world and k in (1, 2), prefix + "_head")


def pile(L, name, cx, cz, rx, rz, h, cols=("scrap", "scrap2", "rust"), seed="pile"):
    """A scrap mound: stepped C++ boxes (cover and sight blockers) + studio junk on its flanks."""
    rng = Rng(seed + name)
    steps = 3
    for k in range(steps):
        f = 1.0 - k / steps * 0.72
        y0, y1 = h * k / steps, h * (k + 1) / steps
        ox, oz = rng.u(-0.4, 0.4) * k, rng.u(-0.4, 0.4) * k
        W(L, f"{name}_{k}" if k else name, [cx - rx * f + ox, y0, cz - rz * f + oz],
          [cx + rx * f + ox, y1, cz + rz * f + oz], C[cols[k % len(cols)]], "steel", ("solid", "cover"))
    for i in range(14):                  # girders, car shells, drums sticking out of the heap
        a = rng.u(0, 2 * PI)
        rr = rng.u(0.55, 1.0)
        px, pz = cx + math.sin(a) * rx * rr, cz + math.cos(a) * rz * rr
        y = rng.u(0.0, h * 0.55)
        L_ = rng.u(0.6, 2.6)
        if i % 3 == 0:
            S(L, [px - L_ / 2, y, pz - 0.12], [px + L_ / 2, y + 0.25, pz + 0.12], C["rust_dk"], "steel", "junk")
        elif i % 3 == 1:
            S(L, [px - 0.12, y, pz - L_ / 2], [px + 0.12, y + 0.3, pz + L_ / 2], C["scrap3"], "steel", "junk")
        else:
            S(L, [px - 0.3, y, pz - 0.3], [px + 0.3, y + 0.9, pz + 0.3], C["rust"], "steel", "drum")


def container(L, x0, z0, along_x=True, color=None, world=True, high=False, prefix="cont", length=12.19):
    """ISO container (40 ft default): body + corrugation ribs + doors."""
    col = color or C["grid_blue"]
    Lx, Lz = (length, 2.44) if along_x else (2.44, length)
    h = 2.89 if high else 2.59
    name = L.box(None, [x0, 0, z0], [x0 + Lx, h, z0 + Lz], "steel", ("solid", "cover"), col, not world, prefix)
    n = int(length / 0.9)
    for i in range(1, n):
        if along_x:
            a = x0 + i * length / n
            S(L, [a - 0.04, 0.1, z0 - 0.04], [a + 0.04, h - 0.1, z0], [c * 0.8 for c in col], "steel", "corr")
            S(L, [a - 0.04, 0.1, z0 + Lz], [a + 0.04, h - 0.1, z0 + Lz + 0.04], [c * 0.8 for c in col], "steel", "corr")
        else:
            a = z0 + i * length / n
            S(L, [x0 - 0.04, 0.1, a - 0.04], [x0, h - 0.1, a + 0.04], [c * 0.8 for c in col], "steel", "corr")
            S(L, [x0 + Lx, 0.1, a - 0.04], [x0 + Lx + 0.04, h - 0.1, a + 0.04], [c * 0.8 for c in col], "steel", "corr")
    return name


def rails(L, axis, a0, a1, c, sleeper_step=1.3):
    """A standard-gauge track (studio): ballast bed, sleepers, two rails."""
    g = 0.7175
    if axis == "x":
        S(L, [a0, 0.0, c - 1.6], [a1, 0.08, c + 1.6], C["ballast"], "drywall", "ballast")
        n = int((a1 - a0) / sleeper_step)
        for i in range(n):
            a = a0 + (i + 0.5) * sleeper_step
            S(L, [a - 0.12, 0.08, c - 1.3], [a + 0.12, 0.16, c + 1.3], C["sleeper"], "drywall", "sleeper")
        for s in (-g, g):
            S(L, [a0, 0.16, c + s - 0.04], [a1, 0.3, c + s + 0.04], C["rail"], "steel", "rail")
    else:
        S(L, [c - 1.6, 0.0, a0], [c + 1.6, 0.08, a1], C["ballast"], "drywall", "ballast")
        n = int((a1 - a0) / sleeper_step)
        for i in range(n):
            a = a0 + (i + 0.5) * sleeper_step
            S(L, [c - 1.3, 0.08, a - 0.12], [c + 1.3, 0.16, a + 0.12], C["sleeper"], "drywall", "sleeper")
        for s in (-g, g):
            S(L, [c + s - 0.04, 0.16, a0], [c + s + 0.04, 0.3, a1], C["rail"], "steel", "rail")


def railcar(L, name, x0, x1, zc, kind="hopper", color=None):
    """Rolling stock on a track along X: C++ body (cover) + studio bogies, ribs, couplers, ladders."""
    col = color or (C["rust"] if kind == "hopper" else C["green"])
    h = 3.6 if kind == "hopper" else 2.6
    hw = 1.55
    W(L, name, [x0, 0.0, zc - hw], [x1, h, zc + hw], col, "steel", ("solid", "cover"))
    for xb in (x0 + 1.8, x1 - 1.8):        # bogies
        S(L, [xb - 1.3, 0.3, zc - hw - 0.08], [xb + 1.3, 0.95, zc - hw], C["soot"], "steel", "bogie")
        S(L, [xb - 1.3, 0.3, zc + hw], [xb + 1.3, 0.95, zc + hw + 0.08], C["soot"], "steel", "bogie")
    n = int((x1 - x0) / 1.5)
    for i in range(1, n):                  # side posts
        a = x0 + i * (x1 - x0) / n
        S(L, [a - 0.07, 1.0, zc - hw - 0.07], [a + 0.07, h, zc - hw], [c * 0.8 for c in col], "steel", "post")
        S(L, [a - 0.07, 1.0, zc + hw], [a + 0.07, h, zc + hw + 0.07], [c * 0.8 for c in col], "steel", "post")
    for xe, s in ((x0, -1), (x1, 1)):     # couplers + end ladders
        S(L, [min(xe, xe + s * 0.55), 0.7, zc - 0.15], [max(xe, xe + s * 0.55), 1.0, zc + 0.15], C["soot"], "steel", "coupler")
        for k in range(6):
            S(L, [min(xe, xe + s * 0.05), 0.6 + k * 0.45, zc + 0.8], [max(xe, xe + s * 0.05), 0.64 + k * 0.45, zc + 1.3],
              C["yellow"], "steel", "rung")
    if kind == "hopper":                   # discharge chutes under the body
        for xb in (x0 + 4.5, x1 - 4.5):
            S(L, [xb - 0.9, 0.35, zc - 0.9], [xb + 0.9, 0.6, zc + 0.9], C["rust_dk"], "steel", "chute")
    else:                                  # scrap heaped in the gondola
        S(L, [x0 + 0.4, h, zc - 1.2], [x1 - 0.4, h + 0.5, zc + 1.2], C["scrap"], "steel", "load")


def coil(L, x, z, along_x=False, world=True, prefix="coil"):
    """A hot-rolled coil on a saddle: C++ block + studio octagon trim and the bore."""
    L.box(None, [x - 0.95, 0, z - 0.9], [x + 0.95, 1.9, z + 0.9], "steel", ("solid", "cover"), C["steel_dk"],
          not world, prefix)
    S(L, [x - 0.7, 1.9, z - 0.92], [x + 0.7, 1.95, z + 0.92], C["steel"], "steel", prefix + "_rim")
    if along_x:
        S(L, [x - 0.97, 0.75, z - 0.3], [x + 0.97, 1.15, z + 0.3], C["soot"], "steel", prefix + "_bore")
    else:
        S(L, [x - 0.3, 0.75, z - 0.92], [x + 0.3, 1.15, z + 0.92], C["soot"], "steel", prefix + "_bore")


def roof_steps(L, x0, x1, z0, z1, y_eave, rise, color, axis="z", steps=4, prefix="roof", name=None):
    """A low-pitched roof as stepped slabs: ridge along X (axis 'z' slope) at the middle. The eave slab is a
    world box (`name`): the C++ sim needs the roof too (a recon rotorcraft's sniper does not see into a hall,
    and the acoustics hear a room); the steps above it are studio dressing."""
    if axis == "z":
        zm = (z0 + z1) / 2
        half = (z1 - z0) / 2
        for k in range(steps):
            d = half * (1 - k / steps)
            y = y_eave + rise * k / steps
            if k == 0 and name:
                W(L, name, [x0, y, zm - d], [x1, y + 0.25, zm + d], color, "steel")
                continue
            S(L, [x0, y, zm - d], [x1, y + 0.25, zm + d], color, "steel", prefix)
    else:
        xm = (x0 + x1) / 2
        half = (x1 - x0) / 2
        for k in range(steps):
            d = half * (1 - k / steps)
            y = y_eave + rise * k / steps
            S(L, [xm - d, y, z0], [xm + d, y + 0.25, z1], color, "steel", prefix)


def truss(L, x, z0, z1, y, depth=1.6, color=None, prefix="truss"):
    """A roof truss across Z at x (studio): bottom chord, top chord, verticals."""
    col = color or C["steel_dk"]
    S(L, [x - 0.12, y, z0], [x + 0.12, y + 0.25, z1], col, "steel", prefix)
    S(L, [x - 0.12, y + depth, z0], [x + 0.12, y + depth + 0.25, z1], col, "steel", prefix)
    n = int((z1 - z0) / 3.0)
    for i in range(n + 1):
        z = z0 + (z1 - z0) * i / n
        S(L, [x - 0.08, y, z - 0.08], [x + 0.08, y + depth, z + 0.08], col, "steel", prefix)


def sign(L, axis, n, c, a, y, w, h, color, text_col=None, prefix="sign"):
    """A painted sign panel on a facade with a contrasting band (studio)."""
    face(L, axis, n, c, a - w / 2, a + w / 2, y, y + h, 0.01, 0.05, color, "drywall", prefix)
    face(L, axis, n, c, a - w / 2 + 0.1, a + w / 2 - 0.1, y + h * 0.42, y + h * 0.58, 0.05, 0.06,
         text_col or C["white"], "drywall", prefix)


def fence(L, prefix, axis, a0, a1, c, h=2.4, posts=3.0):
    """Security fence: one thin C++ barrier (sight passes over it at 2.4 m) + studio posts/mesh/wire."""
    if axis == "x":
        W(L, None, [a0, 0, c - 0.03], [a1, h, c + 0.03], [0.40, 0.42, 0.44], "steel", prefix=prefix + "_mesh")
    else:
        W(L, None, [c - 0.03, 0, a0], [c + 0.03, h, a1], [0.40, 0.42, 0.44], "steel", prefix=prefix + "_mesh")
    n = max(1, int(math.ceil((a1 - a0) / posts)))
    for k in range(n + 1):
        a = a0 + (a1 - a0) * k / n
        if axis == "x":
            S(L, [a - 0.05, 0, c - 0.05], [a + 0.05, h + 0.4, c + 0.05], C["steel"], "steel", prefix + "_post")
        else:
            S(L, [c - 0.05, 0, a - 0.05], [c + 0.05, h + 0.4, a + 0.05], C["steel"], "steel", prefix + "_post")
    if axis == "x":
        S(L, [a0, h + 0.15, c - 0.12], [a1, h + 0.45, c + 0.12], [0.50, 0.52, 0.54], "steel", prefix + "_wire")
    else:
        S(L, [c - 0.12, h + 0.15, a0], [c + 0.12, h + 0.45, a1], [0.50, 0.52, 0.54], "steel", prefix + "_wire")


def pipe(L, axis, a0, a1, c1, c2, r, color, prefix="pipe", world=False):
    """A pipe of square section 2r along an axis ('x': at (y=c1, z=c2); 'z': at (x=c1, y=c2); 'y': (x=c1, z=c2))."""
    if axis == "x":
        mn, mx = [a0, c1 - r, c2 - r], [a1, c1 + r, c2 + r]
    elif axis == "z":
        mn, mx = [c1 - r, c2 - r, a0], [c1 + r, c2 + r, a1]
    else:
        mn, mx = [c1 - r, a0, c2 - r], [c1 + r, a1, c2 + r]
    return L.box(None, mn, mx, "steel", ("solid",) if world else (), color, not world, prefix)


def jersey(L, x0, z0, x1, z1, world=True):
    L.box(None, [x0, 0, z0], [x1, 0.81, z1], "concrete", ("solid", "cover"), C["conc_lt"], not world, "jersey")


# =============================================================================================== build
def build() -> Level:
    L = CrucibleLevel("m4_industrial_crucible", "rainline_industrial_steelworks",
                      bounds=[-62.0, 62.0, -56.0, 56.0], spawn=[58.5, 0.0, -18.0], spawn_yaw=-PI / 2,
                      nav_height=NAV_H)
    L.extra_top = ('cinematic_framework: "Save_the_Cat_A_Story"\n\n'
                   "pacing_beat_sheet:\n"
                   '  "0%_Infiltration": "the_east_culvert_and_the_south_vent"\n'
                   '  "25%_Sabotage": "crucible_off_its_struts"\n'
                   '  "50%_Boss": "phantom_off_the_catwalk"\n'
                   '  "75%_Siege": "phoenix_and_reaper_in_the_slag_yard"\n'
                   '  "100%_Extraction": "back_out_the_vent_under_venom"\n\n'
                   "rewards:\n  intel: 400\n")
    _ground(L)
    _perimeter(L)
    _melt_shop(L)
    _catwalk(L)
    _crucible(L)
    _furnace(L)
    _control_block(L)
    _scrap_yard(L)
    _north_yard(L)
    _rolling_mill(L)
    _slag_yard(L)
    _east(L)
    _gameplay(L)
    return L


# ------------------------------------------------------------------------------------------- ground
def _ground(L):
    W(L, "ground", [-62, -1.0, -56], [62, 0.0, 46.6], C["conc_dk"], "bedrock")
    # the canal: quay wall, bed, black water (studio surface), mooring bollards, a moored barge
    W(L, "canal_bed", [-62, -4.0, 46.6], [62, -3.0, 56], C["soot"], "bedrock")
    W(L, "quay_face", [-62, -3.0, 46.6], [62, 0.0, 47.0], C["conc"], "concrete")
    W(L, "quay_rail", [-62, 0.0, 46.4], [62, 1.1, 46.5], C["yellow"], "steel", seethrough=True)
    S(L, [-62, -1.5, 47.0], [62, -1.48, 56], C["water"], "glass", "water")
    S(L, [-62, 0.0, 45.6], [62, 0.12, 46.6], C["conc_lt"], "concrete", "quay_edge")
    for k in range(13):
        x = -57 + k * 9.5
        S(L, [x - 0.2, 0.0, 45.9], [x + 0.2, 0.7, 46.3], C["soot"], "steel", "bollard", True)
    S(L, [-30, -1.6, 48.5], [6, 0.4, 54.5], C["rust_dk"], "steel", "barge")
    S(L, [-28, 0.4, 49.0], [4, 1.2, 54.0], C["scrap"], "steel", "barge_load")
    S(L, [2.0, 0.4, 49.5], [5.5, 3.2, 53.5], C["white"], "steel", "barge_cab")
    S(L, [2.2, 2.2, 49.45], [5.3, 2.8, 49.5], C["glass_dk"], "glass", "barge_win")
    # roads and hard standing (studio overlays: asphalt lanes, wet patches, markings)
    floor_patch(L, -61.4, 61.4, -24.0, -12.2, C["asphalt"])          # south service lane
    floor_patch(L, -61.4, -24.0, -36.0, -27.0, C["asphalt"])         # gate road
    floor_patch(L, 26.2, 34.0, -12.2, 24.0, C["asphalt"])            # east lane
    floor_patch(L, -26.0, 61.4, 8.2, 23.8, C["asphalt"])             # north yard road
    floor_patch(L, -46.0, 61.4, 40.2, 45.6, C["asphalt_w"])          # quay apron
    rng = Rng("puddles")
    for i in range(46):
        x, z = rng.u(-60, 60), rng.u(-50, 44)
        w, d = rng.u(1.0, 4.0), rng.u(0.8, 3.0)
        S(L, [x, 0.012, z], [x + w, 0.016, z + d], C["oil"] if i % 3 else C["water"], "glass", "puddle")
    for x in range(-60, 61, 6):                                       # lane centre line, dashed
        stripe(L, x, x + 3, -18.08, -17.92, C["white"])
    for z in range(-10, 24, 6):
        stripe(L, 29.92, 30.08, z, z + 3, C["white"])
    for x in range(-24, 60, 6):
        stripe(L, x, x + 3, 15.92, 16.08, C["white"])


# ---------------------------------------------------------------------------------------- perimeter
def _perimeter(L):
    pc = C["precast"]
    # west: precast panels, the yard gate z[-36,-28] (open: Phoenix's detail comes in here)
    W(L, None, [-62, 0, -56], [-61.4, 4.0, -36.0], pc, prefix="wall_w")
    W(L, None, [-62, 0, -28.0], [-61.4, 4.0, 46.6], pc, prefix="wall_w")
    for z in range(-54, 46, 4):
        if -37 < z < -27:
            continue
        S(L, [-61.4, 0, z - 0.2], [-61.2, 4.1, z + 0.2], C["conc_lt"], "concrete", "wall_rib")
    S(L, [-62, 4.0, -56], [-61.4, 4.5, -36.0], [0.5, 0.52, 0.54], "steel", "razor")
    S(L, [-62, 4.0, -28.0], [-61.4, 4.5, 46.6], [0.5, 0.52, 0.54], "steel", "razor")
    W(L, "yard_gate_leaf", [-61.3, 0, -45.0], [-61.0, 2.8, -37.0], C["steel_dk"], "steel", seethrough=True)
    for z in (-36.3, -27.7):
        W(L, None, [-62, 0, z - 0.3], [-61.0, 5.0, z + 0.3], C["conc_lt"], prefix="gate_pier")
    S(L, [-62, 5.0, -36.6], [-61.0, 5.6, -27.4], C["grid_blue"], "steel", "gate_beam")
    sign(L, "z", 1, -61.0, -32.0, 5.0, 6.0, 0.6, C["grid_blue"], C["white"])
    # gatehouse (inside the gate, north side)
    wall(L, "gh", "x", -60.0, -55.6, -26.0, 0, 3.0, [(-58.6, -57.0, 1.0, 2.2, "glass")], t=0.2, color=C["office"])
    wall(L, "gh", "x", -60.0, -55.6, -22.0, 0, 3.0, [], t=0.2, color=C["office"])
    wall(L, "gh", "z", -26.0, -22.0, -55.6, 0, 3.0, [(-25.0, -23.8, 0, 2.2, "hole")], t=0.2, color=C["office"])
    S(L, [-60.2, 3.0, -26.2], [-55.4, 3.25, -21.8], C["conc_dk"], "concrete", "gh_roof")
    S(L, [-58.0, 1.1, -32.1], [-55.0, 1.2, -31.9], C["hazard"], "steel", "barrier_arm")
    lamp(L, -57.8, 2.75, -24.0, 0.6, 0.3, "cool", False)
    # south: the rail embankment (retaining wall + mainline + fence on top)
    W(L, "embankment", [-62, 0, -56], [62, 2.4, -52.0], C["conc"], "concrete")
    S(L, [-62, 2.4, -55.8], [62, 2.5, -52.2], C["ballast"], "drywall", "emb_ballast")
    for s in (-54.7175, -53.2825):
        S(L, [-62, 2.5, s - 0.04], [62, 2.64, s + 0.04], C["rail"], "steel", "emb_rail")
    for x in range(-60, 61, 12):
        S(L, [x - 0.12, 2.4, -55.6], [x + 0.12, 9.0, -55.36], C["steel_dk"], "steel", "catenary")
        S(L, [x - 0.06, 8.4, -55.5], [x + 0.06, 8.5, -52.4], C["steel_dk"], "steel", "catenary_arm")
    S(L, [-62, 8.2, -54.06], [62, 8.24, -53.94], C["steel_dk"], "steel", "contact_wire")
    S(L, [-62, 2.4, -52.12], [62, 4.6, -52.06], [0.40, 0.42, 0.44], "steel", "emb_fence")
    # east: precast wall, the culvert Kira comes in through (z -19..-17), the shut rail gate
    W(L, None, [61.4, 0, -52.0], [62, 4.0, -44.0], pc, prefix="wall_e")
    W(L, None, [61.4, 0, -28.0], [62, 4.0, -19.0], pc, prefix="wall_e")
    W(L, None, [61.4, 2.0, -19.0], [62, 4.0, -17.0], pc, prefix="wall_e")
    W(L, None, [61.4, 0, -17.0], [62, 4.0, 46.6], pc, prefix="wall_e")
    W(L, "rail_gate", [61.5, 0, -44.0], [61.8, 3.6, -28.0], C["steel_dk"], "steel")
    for z in range(-50, 46, 4):
        if -45 < z < -27 or -20 < z < -16:
            continue
        S(L, [61.2, 0, z - 0.2], [61.4, 4.1, z + 0.2], C["conc_lt"], "concrete", "wall_rib")
    S(L, [61.4, 4.0, -52.0], [62, 4.5, 46.6], [0.5, 0.52, 0.54], "steel", "razor")
    # the culvert: a concrete headwall, the drain channel, its grate bent open
    S(L, [60.6, 2.0, -19.6], [61.4, 2.6, -16.4], C["conc"], "concrete", "culvert_head")
    S(L, [55.0, 0.0, -18.6], [61.4, 0.01, -17.4], C["oil"], "glass", "culvert_drain")
    S(L, [60.0, 0.0, -19.8], [60.1, 1.8, -18.3], C["rust"], "steel", "culvert_grate")
    S(L, [59.6, 0.0, -17.0], [60.9, 0.12, -16.2], C["rust"], "steel", "culvert_grate_bent")


# ---------------------------------------------------------------------------------------- melt shop
HX0, HX1, HZ0, HZ1 = -26.0, 26.0, -12.0, 8.0     # wall centrelines
VENT = (13.0, 15.0)                              # entry_3 in the south wall
# the low-level intake louvre bank the vent is one bay of: open in C++ (rounds and sightlines pass, the
# 0.9 m sill and the 2.2 m head keep feet and the nav ray out), fixed blades in the studio
LOUVRES = ((10.4, 12.8), (15.2, 17.6))
LOUVRE_Y = (0.9, 2.2)
COLS_X = (-24.0, -16.0, -8.0, 0.0, 8.0, 16.0, 24.0)


def _melt_shop(L):
    clad = C["clad"]
    # --- shell: C++ walls (cladding colour), studio dado band + ribs + skins
    wall(L, "ms_s", "x", HX0 - 0.2, HX1 + 0.2, HZ0, 0, EAVE,
         [(-25.0, -13.4, 5.6, 7.6, "glass"), (-13.0, -11.2, 0, 2.4, "door"), (VENT[0], VENT[1], 0, 2.2, "hole")]
         + [(a0, a1, LOUVRE_Y[0], LOUVRE_Y[1], "hole") for a0, a1 in LOUVRES],
         color=clad, glass_col=C["glass_dk"])
    wall(L, "ms_n", "x", HX0 - 0.2, HX1 + 0.2, HZ1, 0, EAVE, [(19.0, 24.0, 0, 6.5, "hole")], color=clad)
    wall(L, "ms_w", "z", HZ0 + 0.2, HZ1 - 0.2, HX0, 0, EAVE, [(-7.0, -1.0, 0, 6.0, "hole")], color=clad)
    wall(L, "ms_e", "z", HZ0 + 0.2, HZ1 - 0.2, HX1, 0, EAVE, [], color=clad)
    # the vent: a louvred grille frame (entry_3 itself is the grille; File 07 opens it)
    W(L, "entry_3", [VENT[0], 0, HZ0 - 0.08], [VENT[1], 2.2, HZ0 + 0.08], C["steel_dk"], "steel")
    for n in (-1, 1):
        face(L, "x", n, HZ0, VENT[0] - 0.15, VENT[1] + 0.15, 2.2, 2.4, 0.2, 0.3, C["yellow"], "steel", "vent_frame")
        face(L, "x", n, HZ0, VENT[0] - 0.15, VENT[0], 0, 2.4, 0.2, 0.3, C["yellow"], "steel", "vent_frame")
        face(L, "x", n, HZ0, VENT[1], VENT[1] + 0.15, 0, 2.4, 0.2, 0.3, C["yellow"], "steel", "vent_frame")
    # the opened grille, propped against the wall outside
    S(L, [VENT[1] + 0.3, 0, HZ0 - 0.75], [VENT[1] + 2.3, 2.1, HZ0 - 0.6], C["steel_dk"], "steel", "grille_open")
    for k in range(8):
        S(L, [VENT[1] + 0.35, 0.15 + k * 0.24, HZ0 - 0.82], [VENT[1] + 2.25, 0.21 + k * 0.24, HZ0 - 0.74],
          C["steel"], "steel", "louvre")
    sign(L, "x", -1, HZ0, 14.0, 2.6, 1.6, 0.5, C["yellow"], C["soot"])
    # the intake louvre bays either side of the vent: frames, fixed blades, a sill dado
    for a0, a1 in LOUVRES:
        for n in (-1, 1):
            face(L, "x", n, HZ0, a0 - 0.1, a1 + 0.1, LOUVRE_Y[1], LOUVRE_Y[1] + 0.15, 0.2, 0.28, C["steel_dk"], "steel",
                 "louvre_frame")
            face(L, "x", n, HZ0, a0 - 0.1, a1 + 0.1, LOUVRE_Y[0] - 0.12, LOUVRE_Y[0], 0.2, 0.3, C["steel_dk"], "steel",
                 "louvre_frame")
            face(L, "x", n, HZ0, a0, a1, 0.0, LOUVRE_Y[0] - 0.12, 0.2, 0.25, C["conc"], "concrete", "dado")
        for k in range(6):
            y = LOUVRE_Y[0] + 0.1 + k * 0.2
            S(L, [a0, y, HZ0 - 0.12], [a1, y + 0.04, HZ0 + 0.06], C["steel"], "steel", "louvre_blade")
    # outside: dado band, ribs, roof; inside: dado
    lv = [(a0, a1, 2.4) for a0, a1 in LOUVRES]
    for axis, n, c, a0, a1, skip in (("x", -1, HZ0 - 0.2, HX0, HX1, [(VENT[0], VENT[1], 2.4), (-13.0, -11.2, 2.4)] + lv),
                                      ("x", 1, HZ1 + 0.2, HX0, HX1, [(19.0, 24.0, 6.5)]),
                                      ("z", -1, HX0 - 0.2, HZ0, HZ1, [(-7.0, -1.0, 6.0)]),
                                      ("z", 1, HX1 + 0.2, HZ0, HZ1, [])):
        if axis == "x" and n == -1:
            a0 = -8.0                                   # the control block covers x < -8 on the south side
        lo = 0.0
        segs = [(a0, a1)]
        for s0, s1, _ in skip:
            nxt = []
            for p0, p1 in segs:
                if s1 <= p0 or s0 >= p1:
                    nxt.append((p0, p1))
                    continue
                if s0 > p0:
                    nxt.append((p0, s0))
                if s1 < p1:
                    nxt.append((s1, p1))
            segs = nxt
        for p0, p1 in segs:
            face(L, axis, n, c, p0, p1, lo, 1.4, 0.0, 0.05, C["conc"], "concrete", "dado")
        ribs(L, axis, n, c, a0, a1, 1.4, EAVE, 1.25, skip=skip)
        face(L, axis, n, c, a0, a1, EAVE - 0.6, EAVE, 0.0, 0.2, C["clad_dk"], "steel", "eave")
    sign(L, "x", 1, HZ1 + 0.2, 0.0, 11.0, 14.0, 2.2, C["grid_blue"], C["white"])    # GRID STEEL - MELT SHOP 1
    sign(L, "z", 1, HX1 + 0.2, -2.0, 11.0, 10.0, 2.0, C["grid_blue"], C["white"])
    roof_steps(L, HX0 - 0.6, HX1 + 0.6, HZ0 - 0.6, HZ1 + 0.6, EAVE, 2.2, C["clad_dk"], name="ms_roof")
    S(L, [HX0 + 2, EAVE + 2.2, -3.5], [HX1 - 2, EAVE + 3.5, 0.5], C["clad_dk"], "steel", "monitor")
    for z in (-3.55, 0.45):
        S(L, [HX0 + 2, EAVE + 2.45, z], [HX1 - 2, EAVE + 3.3, z + 0.1], C["glass_dk"], "glass", "monitor_glass")
    for x in (-18.0, -6.0, 6.0, 18.0):                  # roof fans
        S(L, [x - 1.0, EAVE + 3.5, -2.5], [x + 1.0, EAVE + 4.6, -0.5], C["steel_dk"], "steel", "roof_fan")
    for x in range(-24, 25, 8):
        truss(L, float(x) + 4.0, HZ0 + 0.2, HZ1 - 0.2, EAVE - 2.2)
    # interior skins (inner dado)
    for axis, n, c, a0, a1 in (("x", 1, HZ0 + 0.2, -8.0, HX1), ("x", -1, HZ1 - 0.2, HX0, HX1),
                               ("z", 1, HX0 + 0.2, HZ0, HZ1), ("z", -1, HX1 - 0.2, HZ0, HZ1)):
        face(L, axis, n, c, a0, a1, 0, 1.2, 0.0, 0.04, C["conc_lt"], "concrete", "dado_in")
    # --- columns (C++) and crane runways (studio)
    for x in COLS_X:
        W(L, None, [x - 0.3, 0, HZ0 + 0.2], [x + 0.3, 14.2, HZ0 + 0.7], C["steel_dk"], "steel", prefix="col")
        W(L, None, [x - 0.3, 0, HZ1 - 0.7], [x + 0.3, 14.2, HZ1 - 0.2], C["steel_dk"], "steel", prefix="col")
        for z in (HZ0 + 0.45, HZ1 - 0.45):
            S(L, [x - 0.45, 0, z - 0.4], [x + 0.45, 0.25, z + 0.4], C["conc"], "concrete", "col_base")
            S(L, [x - 0.31, 1.0, z - 0.26], [x + 0.31, 1.25, z + 0.26], C["yellow"], "steel", "col_band")
    for z0, z1 in ((HZ0 + 0.2, HZ0 + 1.0), (HZ1 - 1.0, HZ1 - 0.2)):
        S(L, [HX0 + 0.2, 13.0, z0], [HX1 - 0.2, 14.2, z1], C["steel_dk"], "steel", "runway")
        S(L, [HX0 + 0.2, 14.2, (z0 + z1) / 2 - 0.05], [HX1 - 0.2, 14.35, (z0 + z1) / 2 + 0.05], C["rail"], "steel", "crane_rail")
    # two overhead cranes: bridge girders, end carriages, trolley, hook block, ropes
    for xc, hook_y in ((-9.5, 6.0), (4.5, 8.5)):
        for dx in (-0.9, 0.9):
            S(L, [xc + dx - 0.35, 14.4, HZ0 + 0.6], [xc + dx + 0.35, 15.8, HZ1 - 0.6], C["crane"], "steel", "crane_girder")
        for z in (HZ0 + 0.6, HZ1 - 1.6):
            S(L, [xc - 1.6, 14.35, z], [xc + 1.6, 15.2, z + 1.0], C["crane"], "steel", "crane_end")
        S(L, [xc - 1.4, 15.8, -3.0], [xc + 1.4, 16.9, -0.6], C["crane"], "steel", "crane_trolley")
        S(L, [xc - 0.05, hook_y + 1.0, -1.85], [xc + 0.05, 15.8, -1.75], C["steel_dk"], "steel", "rope")
        S(L, [xc - 0.45, hook_y, -2.1], [xc + 0.45, hook_y + 1.0, -1.5], C["steel_dk"], "steel", "hook_block")
        sign(L, "z", 1, xc + 1.25, -1.8, 14.6, 1.4, 0.5, C["hazard"], C["white"])
    # --- floor: plates, walkway lines, the transfer car rails from the charging bay, spills
    floor_patch(L, HX0 + 0.2, HX1 - 0.2, HZ0 + 0.2, HZ1 - 0.2, [0.17, 0.17, 0.17])
    stripe(L, HX0 + 0.2, HX1 - 0.2, -9.25, -9.12)
    stripe(L, HX0 + 0.2, 12.0, 4.4, 4.53)
    stripe(L, -1.8, -1.67, -11.6, 4.4)
    for z in (-4.72, -3.28):
        S(L, [HX0 - 6.0, 0.0, z - 0.04], [-12.0, 0.1, z + 0.04], C["rail"], "steel", "transfer_rail")
    for x in (2.28, 3.72):
        S(L, [x - 0.04, 0.0, -11.6], [x + 0.04, 0.08, 4.0], C["rail"], "steel", "ladle_rail")
    S(L, [5.5, 0.012, -6.2], [12.5, 0.02, 0.6], C["slag"], "drywall", "spill_guard")
    rng = Rng("hallfloor")
    for i in range(16):
        x, z = rng.u(-24, 24), rng.u(-11, 6)
        S(L, [x, 0.02, z], [x + rng.u(0.5, 2.2), 0.024, z + rng.u(0.4, 1.6)], C["oil"], "glass", "stain")
    # --- cover on the floor (C++): ladle car + ladle, ingot stacks, scrap buckets, mould stacks
    W(L, "ladle_car", [2.0, 0, -9.6], [4.0, 0.9, -6.4], C["steel_dk"], "steel", ("solid", "cover"))
    W(L, "ladle", [2.2, 0.9, -9.3], [3.8, 3.4, -6.7], C["rust_dk"], "steel", ("solid", "cover"))
    S(L, [2.1, 3.4, -9.4], [3.9, 3.6, -6.6], C["slag"], "steel", "ladle_lip")
    S(L, [1.9, 2.6, -8.15], [4.1, 2.9, -7.85], C["steel_dk"], "steel", "ladle_trunnion")
    for name, x0, z0, x1, z1, h in (("ingots_a", -6.0, -9.4, -3.6, -8.2, 1.2), ("ingots_b", -19.0, -9.4, -16.6, -8.2, 1.2),
                                    ("ingots_c", 15.6, -10.8, 17.4, -8.8, 1.3), ("ingots_d", 6.0, -10.4, 8.4, -9.2, 1.1),
                                    ("bucket_a", -22.0, 0.0, -19.4, 2.6, 2.2), ("bucket_b", -12.0, -3.0, -9.6, -0.4, 2.0),
                                    ("moulds_a", -4.0, 0.6, -1.0, 2.2, 1.6), ("moulds_b", 22.0, 3.0, 24.6, 5.6, 1.4)):
        W(L, name, [x0, 0, z0], [x1, h, z1], C["steel_dk"] if "ingot" in name else C["rust_dk"], "steel",
          ("solid", "cover"))
        S(L, [x0 + 0.1, h, z0 + 0.1], [x1 - 0.1, h + 0.08, z1 - 0.1], C["rust"], "steel", name + "_top")
    # scrap charging: the bucket on its transfer car at the west door
    W(L, "transfer_car", [-25.0, 0, -5.4], [-21.0, 0.8, -2.6], C["steel_dk"], "steel", ("solid", "cover"))
    S(L, [-24.6, 0.8, -5.0], [-21.4, 3.0, -3.0], C["rust"], "steel", "charge_bucket")
    S(L, [-24.4, 3.0, -4.8], [-21.6, 3.6, -3.2], C["scrap"], "steel", "charge_scrap")
    # lights: high-bays over the north half and the charging bay (C++), the dark south casting aisle
    for x, z in ((-20.0, 0.0), (-10.0, 3.0), (0.0, 3.5)):
        lamp(L, x, 13.4, z, 0.8, 0.8, "cool", True, "highbay")
    for x, z in ((-20.0, -6.0), (8.0, 3.5), (20.0, 5.0)):
        lamp(L, x, 13.4, z, 0.8, 0.8, "cool", False, "highbay")
    # pipes and cable trays along the north wall, a tool board, signage
    pipe(L, "x", HX0 + 0.3, HX1 - 0.3, 9.0, HZ1 - 0.5, 0.18, C["green"])
    pipe(L, "x", HX0 + 0.3, HX1 - 0.3, 9.6, HZ1 - 0.5, 0.12, C["orange"])
    S(L, [HX0 + 0.3, 10.2, HZ1 - 0.9], [HX1 - 0.3, 10.3, HZ1 - 0.3], C["steel"], "steel", "tray")
    pipe(L, "x", -8.0, HX1 - 0.3, 8.4, HZ0 + 0.5, 0.15, C["green"])
    sign(L, "x", 1, HZ0 + 0.24, 4.0, 2.4, 3.0, 0.8, C["yellow"], C["soot"])         # DANGER - MOLTEN METAL
    sign(L, "x", -1, HZ1 - 0.24, -8.0, 2.0, 2.4, 0.7, C["hazard"], C["white"])
    sign(L, "z", 1, HX0 + 0.24, 4.0, 2.4, 2.4, 0.7, C["yellow"], C["soot"])


# -------------------------------------------------------------------------------- PHANTOM's catwalk
def _catwalk(L):
    # the deck (C++ nav layer: top 3.6 < nav_height 4.0); no C++ rail - the studio has the rails
    W(L, "catwalk", [-16.0, DECK - 0.15, 5.2], [18.0, DECK, 7.3], C["steel_dk"], "steel", ("solid", "cover"))
    S(L, [-16.0, DECK, 5.2], [18.0, DECK + 0.01, 7.3], [0.26, 0.27, 0.28], "steel", "grating")
    for x in range(-16, 19, 4):
        W(L, None, [x - 0.1, 0, 5.25], [x + 0.1, DECK - 0.15, 5.45], C["steel_dk"], "steel", prefix="cw_post")
        S(L, [x - 0.08, DECK - 0.6, 5.3], [x + 0.08, DECK - 0.15, 7.3], C["steel_dk"], "steel", "cw_bracket")
    # stairs: down south into the ladle aisle (catwalk_stairs, PHANTOM's way down) and at the west end
    flight(L, "catwalk_stairs", "catwalk_stairs", "+z", -0.4, 12.4, 13.8, 0.0, DECK, 20, 0.28, C["steel_dk"], "steel")
    stair_rails(L, "+z", -0.4, 12.4, 13.8, 0.0, DECK, 5.6)
    flight(L, None, "catwalk_stair_w", "+x", -21.6, 5.5, 6.9, 0.0, DECK, 20, 0.28, C["steel_dk"], "steel")
    stair_rails(L, "+x", -21.6, 5.5, 6.9, 0.0, DECK, 5.6)
    # studio rails along the open south edge (gaps at the stair head) and the east end
    handrail(L, "x", -16.0, 12.4, 5.22, DECK)
    handrail(L, "x", 13.8, 18.0, 5.22, DECK)
    handrail(L, "z", 5.22, 7.3, 18.0, DECK)
    # a lamp at the stair head (studio) - PHANTOM keeps to the dark
    lamp(L, 13.1, DECK + 2.6, 6.8, 0.4, 0.3, "sodium", False, "cw_lamp")
    # the high crane walkway (studio): over the hall along the north runway, from the west stair tower
    S(L, [HX0 + 0.3, 12.4, HZ1 - 2.2], [HX1 - 0.3, 12.55, HZ1 - 1.0], [0.26, 0.27, 0.28], "steel", "high_walk", True)
    handrail(L, "x", HX0 + 0.3, HX1 - 0.3, HZ1 - 2.2, 12.55)


# -------------------------------------------------------------------------------------- the crucible
CRUCIBLE = ["crucible_strut_a", "crucible_strut_b", "crucible_vat"]
WRECK = {"id": "crucible_wreck", "min": [5.8, 0.0, -4.8], "max": [12.2, 1.6, -0.4], "flags": ["solid"]}


def _crucible(L):
    L.member("crucible_strut_a", [7.0, 0.0, -3.1], [8.0, 2.8, -2.1], hp=520, graph="crucible_line", mat="steel",
             flags=["solid", "destructible", "structural"], color=C["steel_dk"], hp_studio=520.0, tag="weak")
    L.member("crucible_strut_b", [10.0, 0.0, -3.1], [11.0, 2.8, -2.1], hp=520, graph="crucible_line", mat="steel",
             flags=["solid", "destructible", "structural"], color=C["steel_dk"], hp_studio=520.0, tag="weak")
    L.member("crucible_vat", [6.2, 2.8, -4.4], [11.8, 6.0, -0.8], hp=2400, graph="crucible_line", mat="steel",
             flags=["solid", "destructible", "structural"], supported_by=["crucible_strut_a", "crucible_strut_b"],
             color=C["soot"], hp_studio=2400.0)
    # dressing that falls with the vat: the refractory rim, the molten glow, trunnions
    S(L, [6.0, 6.0, -4.6], [12.0, 6.35, -0.6], C["slag"], "steel", "crucible_rim", falls_with="crucible_vat")
    S(L, [6.6, 6.35, -4.0], [11.4, 6.4, -1.2], C["glow_hot"], "glass", "crucible_melt", falls_with="crucible_vat")
    S(L, [5.8, 4.2, -2.9], [6.2, 4.8, -2.3], C["steel"], "steel", "trunnion", falls_with="crucible_vat")
    S(L, [11.8, 4.2, -2.9], [12.2, 4.8, -2.3], C["steel"], "steel", "trunnion", falls_with="crucible_vat")
    S(L, [8.4, 5.4, -0.8], [9.6, 6.1, -0.2], C["slag"], "steel", "pour_lip", falls_with="crucible_vat")
    for k in range(4):
        S(L, [6.15, 3.2 + k * 0.7, -4.45], [11.85, 3.3 + k * 0.7, -0.75], C["rust_dk"], "steel", "vat_band",
          falls_with="crucible_vat")
    # hazard tape on the struts, the cradle's floor anchors
    for x in (7.5, 10.5):
        for yb in (0.8, 1.8):
            S(L, [x - 0.52, yb, -3.12], [x + 0.52, yb + 0.12, -2.08], C["hazard"], "drywall", "tape")
        S(L, [x - 0.8, 0, -3.4], [x + 0.8, 0.15, -1.8], C["conc"], "concrete", "anchor")
    # the glow (C++ light: Kira is lit at the crucible) and a warm lamp on the tilt platform
    lamp(L, 9.0, 6.6, -2.6, 1.2, 1.0, "glow", True, "crucible_glow")
    sign(L, "x", 1, -0.8 + 0.01, 9.0, 1.2, 2.4, 0.6, C["yellow"], C["soot"])


def _furnace(L):
    # the electric arc furnace at the east end: shell, roof ring, three electrodes, bus tubes, slag door glow
    W(L, "eaf_shell", [17.5, 0, -6.0], [23.5, 6.5, 0.0], C["soot"], "steel", ("solid", "cover"))
    S(L, [17.2, 6.5, -6.3], [23.8, 7.2, 0.3], C["steel_dk"], "steel", "eaf_roof")
    S(L, [18.2, 7.2, -5.3], [22.8, 7.6, -0.7], C["green"], "steel", "eaf_roof_ring")
    for k, z in enumerate((-4.2, -3.0, -1.8)):
        S(L, [20.3, 7.6, z - 0.3], [20.9, 12.5, z + 0.3], [0.30, 0.30, 0.32], "steel", "electrode")
        S(L, [20.0, 11.6, z - 0.4], [24.6, 12.0, z + 0.4], C["steel"], "steel", "electrode_arm")
    S(L, [24.6, 11.0, -4.8], [25.6, 12.4, -1.2], C["steel_dk"], "steel", "mast")
    for k in range(4):
        S(L, [17.45, 0.6 + k * 1.4, -6.05], [23.55, 0.75 + k * 1.4, 0.05], C["rust_dk"], "steel", "eaf_panel")
    S(L, [17.3, 1.2, -3.6], [17.5, 2.0, -2.4], C["glow_hot"], "glass", "slag_door", flags=("light",))
    lamp(L, 16.6, 1.0, -3.0, 0.8, 1.2, "glow", True, "eaf_glow")
    S(L, [14.8, 0.0, -4.2], [17.2, 1.2, -1.8], C["slag"], "steel", "eaf_slag_pot", True)
    S(L, [15.0, 1.2, -4.0], [17.0, 1.26, -2.0], C["glow"], "glass", "eaf_pot_glow", flags=("light",))
    # the furnace operating pulpit (a glass booth on the floor) and the oxygen lance carriage
    wall(L, "eaf_pulpit", "x", 20.0, 24.0, -8.4, 0, 2.8, [(20.4, 23.6, 1.0, 2.4, "sglass")], t=0.15,
         color=C["office"], studio=True)
    wall(L, "eaf_pulpit", "z", -11.6, -8.4, 20.0, 0, 2.8, [(-11.2, -10.0, 0, 2.2, "hole")], t=0.15,     # door clear of the console
         color=C["office"], studio=True)
    S(L, [19.9, 2.8, -11.7], [25.7, 3.0, -8.3], C["clad_dk"], "steel", "eaf_pulpit_roof")
    S(L, [21.0, 0, -9.4], [24.5, 1.0, -8.6], C["steel_dk"], "steel", "eaf_console", True)
    S(L, [21.2, 1.0, -9.2], [24.3, 1.4, -9.1], C["screen"], "glass", "eaf_screens", flags=("light",))
    S(L, [14.0, 0, 1.4], [15.4, 3.2, 2.4], C["orange"], "steel", "lance_carriage", True)
    S(L, [14.5, 2.8, 2.4], [14.7, 2.9, 7.0], C["steel"], "steel", "lance")


# ------------------------------------------------------------------------------------ control block
CB = (-26.0, -8.0, -24.0, -12.0)


def _control_block(L):
    x0, x1, z0, z1 = CB
    oc = C["brick"]
    # ground storey (0 - 4.6) and upper storey (4.6 - 8.6), brick; the north wall is the hall's
    wall(L, "cb_w", "z", z0, z1 - 0.2, x0, 0, CR_FLOOR, [(-21.0, -19.2, 0, 2.4, "door")], color=oc)
    wall(L, "cb_w", "z", z0, z1 - 0.2, x0, CR_FLOOR, 8.6, [(-22.6, -14.6, 5.6, 7.4, "sglass")], color=oc)
    wall(L, "cb_s", "x", x0 - 0.2, x1 + 0.2, z0, 0, CR_FLOOR,
         [(-24.5, -21.5, 1.0, 2.4, "glass"), (-18.0, -16.2, 0, 2.4, "door"), (-14.5, -12.0, 1.0, 2.4, "glass")],
         color=oc, glass_col=C["glass_dk"])
    wall(L, "cb_s", "x", x0 - 0.2, x1 + 0.2, z0, CR_FLOOR, 8.6, [(-25.0, -13.0, 5.6, 7.4, "sglass")], color=oc)
    wall(L, "cb_e", "z", z0, z1 - 0.2, x1, 0, 8.6, [(-17.0, -14.0, 5.6, 7.4, "sglass")], color=oc)
    # upper slab (min 4.3 > nav 4.0: the AI walks the MCC room under it) with the stair hole
    L.slab("cb_slab", x0 + 0.2, x1 - 0.2, z0 + 0.2, z1 - 0.2, CR_FLOOR - 0.3, CR_FLOOR,
           holes=[(-11.2, -8.2, -23.8, -17.9)], color=C["conc"])
    W(L, "cb_roof", [x0 - 0.3, 8.6, z0 - 0.3], [x1 + 0.3, 8.9, z1 + 0.1], C["conc_dk"], "concrete")
    for xa, xb in ((x0 - 0.3, x1 + 0.3),):
        S(L, [xa, 8.9, z0 - 0.3], [xb, 9.6, z0 - 0.1], C["conc"], "concrete", "parapet")
    for x in (-22.0, -17.0):
        S(L, [x - 1.2, 8.9, -21.0], [x + 1.2, 10.4, -18.6], C["steel"], "steel", "hvac")
    # facade: sills, the GRID sign, a lit doorway
    for a0, a1 in ((-24.5, -21.5), (-14.5, -12.0)):
        face(L, "x", -1, z0 - 0.2, a0 - 0.1, a1 + 0.1, 0.9, 1.0, 0.0, 0.12, C["conc_lt"], "concrete", "sill")
    face(L, "x", -1, z0 - 0.2, -25.1, -12.9, 5.5, 5.6, 0.0, 0.12, C["conc_lt"], "concrete", "sill")
    sign(L, "x", -1, z0 - 0.2, -17.1, 3.0, 4.0, 0.7, C["grid_blue"], C["white"])
    lamp(L, -17.1, 2.6, z0 - 0.5, 0.5, 0.3, "warm", False, "cb_door_lamp")
    # the U-stair: flight 1 south from z -17.9, landing, flight 2 north to the upper floor
    flight(L, None, "cb_stair1", "-z", -17.9, -11.0, -9.8, 0.0, 2.3, 13, 0.28, C["conc_lt"])
    W(L, "cb_landing", [-11.0, 0.0, -23.8], [-8.2, 2.3, -21.54], C["conc_lt"])
    flight(L, None, "cb_stair2", "+z", -21.54, -9.6, -8.2, 2.3, CR_FLOOR, 13, 0.28, C["conc_lt"])
    W(L, "cb_core", [-9.8, 0.0, -21.54], [-9.6, 5.8, -17.9], C["office"], "drywall")
    stair_rails(L, "-z", -17.9, -11.0, -9.8, 0.0, 2.3, 3.64)
    handrail(L, "x", -11.2, -9.6, -17.86, CR_FLOOR, color=C["steel"])
    handrail(L, "z", -23.8, -17.9, -11.24, CR_FLOOR, color=C["steel"])
    # ground floor: MCC cabinet rows (C++ cover), lockers (studio), the shift lockers crate
    for z in (-15.2, -18.6):
        W(L, None, [-23.5, 0, z], [-15.5, 2.2, z + 0.6], C["cabinet"], "steel", ("solid", "cover"), prefix="mcc")
        W(L, None, [-23.5, 2.2, z + 0.2], [-15.5, 2.75, z + 0.4], C["steel"], "steel", prefix="mcc_tray")
        for k in range(10):
            xa = -23.4 + k * 0.8
            S(L, [xa, 1.4, z - 0.01], [xa + 0.12, 1.5, z], C["screen"] if k % 3 else C["hazard"], "glass", "mcc_led",
              flags=("light",))
    for k in range(7):
        xa = -25.6 + k * 0.62
        S(L, [xa, 0, -23.8], [xa + 0.6, 1.9, -23.35], C["green"], "steel", "locker", True)
    floor_patch(L, x0 + 0.2, x1 - 0.2, z0 + 0.2, z1 - 0.2, C["lino"])
    lamp(L, -19.5, 4.2, -16.9, 1.2, 0.3, "cool", False, "mcc_lamp")
    lamp(L, -19.5, 4.2, -21.0, 1.2, 0.3, "cool", False, "mcc_lamp")
    # upper floor: the control room - the console along the hall window, operator desks, the shift desk
    floor_patch(L, x0 + 0.2, -11.4, z0 + 0.2, z1 - 0.2, C["lino"], y=CR_FLOOR)
    W(L, "cr_console", [-25.0, CR_FLOOR, -13.4], [-13.6, CR_FLOOR + 0.9, -12.6], C["steel_dk"], "steel",
      ("solid", "cover"))
    for k in range(8):
        xa = -24.6 + k * 1.4
        S(L, [xa, CR_FLOOR + 0.9, -13.0], [xa + 1.0, CR_FLOOR + 1.55, -12.95], C["screen"], "glass", "cr_screen",
          flags=("light",))
    for xa in (-24.4, -19.4):
        W(L, None, [xa, CR_FLOOR, -20.6], [xa + 3.6, CR_FLOOR + 0.75, -19.4], C["office"], "drywall",
          ("solid", "cover"), prefix="cr_desk")
        S(L, [xa + 0.4, CR_FLOOR + 0.75, -20.4], [xa + 3.2, CR_FLOOR + 1.2, -20.3], C["screen"], "glass", "cr_mon",
          flags=("light",))
    W(L, "shift_desk", [-22.4, CR_FLOOR, -17.3], [-19.6, CR_FLOOR + 0.76, -16.5], C["wood"], "drywall",
      ("solid", "cover"))
    S(L, [-22.2, CR_FLOOR + 0.76, -17.1], [-21.4, CR_FLOOR + 0.8, -16.6], C["white"], "drywall", "papers")
    for k in range(4):
        S(L, [-25.6, CR_FLOOR, -23.4 + k * 0.6], [-25.0, CR_FLOOR + 1.3, -22.85 + k * 0.6], C["cabinet"], "steel",
          "file_cab", True)
    lamp(L, -19.0, 8.4, -17.0, 1.2, 0.3, "cool", True, "cr_lamp")
    lamp(L, -14.5, 8.4, -14.5, 1.2, 0.3, "cool", False, "cr_lamp")
    lamp(L, -23.0, 8.4, -21.0, 1.2, 0.3, "cool", False, "cr_lamp")


# --------------------------------------------------------------------------------------- scrap yard
def _scrap_yard(L):
    pile(L, "pile_a", -53.0, 7.6, 4.5, 3.5, 5.5)       # stands off the bins: their bays stay open to the yard
    pile(L, "pile_b", -44.0, -2.0, 3.4, 3.4, 4.0)
    pile(L, "pile_c", -55.0, -12.0, 4.0, 4.0, 4.5)
    pile(L, "pile_d", -33.0, 13.0, 2.6, 3.0, 3.4)
    # scrap bins along the north edge: concrete push walls
    W(L, None, [-61.4, 0, 19.4], [-44.0, 3.2, 20.0], C["conc"], prefix="bin_wall")
    for x in (-55.5, -49.7, -44.0):
        W(L, None, [x - 0.3, 0, 13.0], [x + 0.3, 3.2, 19.4], C["conc"], prefix="bin_wall")
    for k, (xa, xb) in enumerate(((-61.4, -55.8), (-55.2, -50.0), (-49.4, -44.3))):
        W(L, None, [xa + 0.4, 0, 15.0], [xb - 0.4, 1.4 + 0.3 * k, 19.2], C[("scrap", "scrap2", "rust")[k]], "steel",
          ("solid", "cover"), prefix="bin_heap")
        for i in range(5):
            S(L, [xa + 0.6 + i * 1.0, 1.4 + 0.3 * k, 15.4 + (i % 2)], [xa + 1.4 + i * 1.0, 1.9 + 0.3 * k, 16.6 + (i % 2)],
              C["rust_dk"], "steel", "bin_junk")
    # the magnet gantry: four legs (C++), girder, trolley, cab, magnet (studio)
    for x in (-58.5, -40.0):
        for z in (-0.5, 2.5):
            W(L, None, [x - 0.35, 0, z - 0.35], [x + 0.35, 11.0, z + 0.35], C["crane"], "steel", prefix="gantry_leg")
        S(L, [x - 0.5, 0, -1.5], [x + 0.5, 0.9, 3.5], C["crane"], "steel", "gantry_bogie")
        S(L, [x - 0.12, 0, -20.0], [x - 0.04, 0.1, 18.0], C["rail"], "steel", "gantry_rail")
        S(L, [x + 0.04, 0, -20.0], [x + 0.12, 0.1, 18.0], C["rail"], "steel", "gantry_rail")
    S(L, [-59.2, 11.0, -0.9], [-39.3, 12.4, 2.9], C["crane"], "steel", "gantry_girder")
    S(L, [-50.0, 12.4, -0.4], [-46.6, 13.4, 2.4], C["crane"], "steel", "gantry_trolley")
    S(L, [-41.4, 8.4, -1.6], [-39.4, 10.6, 0.2], C["crane"], "steel", "gantry_cab")
    S(L, [-41.2, 9.0, -1.65], [-39.6, 10.2, -1.6], C["glass_dk"], "glass", "gantry_cab_win")
    S(L, [-48.35, 6.8, 0.95], [-48.25, 12.4, 1.05], C["steel_dk"], "steel", "magnet_rope")
    S(L, [-49.4, 6.2, -0.1], [-47.2, 6.8, 2.1], C["soot"], "steel", "magnet")
    # the weighbridge office (a portable cabin on a raised floor) and the weighbridge
    W(L, "wb_floor", [-50.0, 0, -16.4], [-42.0, 0.25, -13.6], C["conc"])
    # the door is a 1.4 m pair (the C++ AI's 0.45 m radius on 0.5 m cells needs 1.4 m: a narrower door
    # makes the cabin a nav island of its own, and every hunter re-plans each tick while Kira is inside)
    wall(L, "wb_s", "x", -50.0, -42.0, -16.4, 0.25, 2.9, [(-49.2, -47.4, 1.1, 2.1, "glass"), (-46.7, -45.3, 0.25, 2.25, "hole")],
         t=0.15, color=C["office"], glass_col=C["glass_dk"])
    wall(L, "wb_n", "x", -50.0, -42.0, -13.6, 0.25, 2.9, [], t=0.15, color=C["office"])
    wall(L, "wb_w", "z", -16.4, -13.6, -50.0, 0.25, 2.9, [], t=0.15, color=C["office"])
    wall(L, "wb_e", "z", -16.4, -13.6, -42.0, 0.25, 2.9, [(-15.6, -14.4, 1.1, 2.1, "glass")], t=0.15,
         color=C["office"], glass_col=C["glass_dk"])
    S(L, [-50.2, 2.9, -16.6], [-41.8, 3.1, -13.4], C["clad_dk"], "steel", "wb_roof")
    W(L, "wb_desk", [-49.6, 0.25, -14.5], [-47.4, 1.0, -13.75], C["wood"], "drywall", ("solid", "cover"))
    W(L, "wb_cabinet", [-43.0, 0.25, -14.6], [-42.1, 1.6, -13.75], C["cabinet"], "steel")
    S(L, [-49.4, 1.0, -14.2], [-48.6, 1.4, -14.1], C["screen"], "glass", "wb_monitor", flags=("light",))
    lamp(L, -46.0, 2.75, -15.0, 0.8, 0.3, "cool", False, "wb_lamp")
    S(L, [-46.4, 2.3, -16.62], [-45.6, 2.5, -16.55], C["warm"], "glass", "wb_door_lamp", flags=("light",))
    S(L, [-46.7, 0.0, -17.4], [-45.3, 0.25, -16.5], C["steel_dk"], "steel", "wb_step", True)
    S(L, [-41.0, 0.0, -21.2], [-31.0, 0.12, -18.0], C["steel_dk"], "steel", "weighbridge", True)
    S(L, [-41.2, 0.0, -21.4], [-30.8, 0.02, -17.8], C["yellow"], "drywall", "wb_edge")
    # yard clutter: skips, gas bottles, a pallet stack, a wheel loader (studio box), drums
    W(L, "skip_a", [-36.0, 0, -6.0], [-32.0, 1.6, -4.2], C["orange"], "steel", ("solid", "cover"))
    W(L, "skip_b", [-58.0, 0, -21.7], [-54.0, 1.6, -19.9], C["orange"], "steel", ("solid", "cover"))    # behind the gatehouse
    S(L, [-30.0, 0, 2.0], [-28.6, 1.5, 3.2], C["green"], "steel", "gas_cage", True)
    S(L, [-38.0, 0, 6.0], [-35.0, 2.4, 9.0], C["crane"], "steel", "loader", True)
    S(L, [-38.4, 0.4, 8.6], [-34.6, 1.6, 10.2], C["steel_dk"], "steel", "loader_bucket", True)
    rng = Rng("drums")
    for i in range(12):
        x, z = rng.u(-58, -30), rng.u(-22, 12)
        if -51 < x < -41 and -18 < z < -12:
            continue
        S(L, [x - 0.3, 0, z - 0.3], [x + 0.3, 0.9, z + 0.3], C["rust"] if i % 2 else C["grid_blue"], "steel", "drum", True)
    floor_patch(L, -61.4, -26.2, -27.0, 20.0, [0.16, 0.15, 0.14])
    # floodlight masts (C++ pools) - the route keeps to the dark between them
    mast(L, "sy_mast_a", -36.0, -21.5, 16.0, "cool", True)
    mast(L, "sy_mast_b", -60.0, 13.4, 16.0, "cool", True)     # by the wall in front of the bins, clear of the heap
    pole_lamp(L, "sy_pole", -27.4, 6.0, 7.0, (0.8, 0.0), "sodium", False)


# --------------------------------------------------------------------------------------- north yard
def _north_yard(L):
    # containers (40 ft) and a 20 ft by the LZ
    container(L, -20.0, 17.6, True, C["grid_blue"])
    container(L, -20.0, 17.6 - 2.5, True, C["rust"], world=False, high=True, prefix="cont_s")
    container(L, 4.0, 19.0, True, C["green"])
    container(L, 30.6, 11.0, False, C["grid_red"], length=6.06)
    # the conveyor gallery from the melt shop to the rolling mill (studio, overhead) on a C++ trestle
    for z in (15.7,):
        for x in (-1.8, 1.2):
            W(L, None, [x, 0, z], [x + 0.6, 9.0, z + 0.6], C["steel_dk"], "steel", prefix="trestle")
    S(L, [-1.8, 9.0, 8.2], [1.8, 11.6, 23.8], C["clad_mill"], "steel", "gallery")
    for k in range(9):
        z = 8.6 + k * 1.8
        S(L, [-1.85, 9.6, z], [1.85, 10.6, z + 0.9], C["glass_dk"], "glass", "gallery_win")
    # pipe rack along the north face of the melt shop (studio)
    for x in range(-24, 26, 6):
        S(L, [x - 0.15, 0, 9.0], [x + 0.15, 6.2, 9.3], C["steel_dk"], "steel", "rack_post")
    pipe(L, "x", -25.0, 25.0, 6.0, 9.15, 0.25, C["green"])
    pipe(L, "x", -25.0, 25.0, 5.4, 9.15, 0.18, C["tank"])
    # jersey barriers and lights along the road (C++ pools away from the crossings)
    jersey(L, -12.0, 11.0, -6.0, 11.6)
    jersey(L, 8.0, 21.8, 13.0, 22.4)
    pole_lamp(L, "ny_pole", -22.0, 9.6, 8.0, (0.0, 1.2), "sodium", True)
    pole_lamp(L, "ny_pole", 4.0, 9.6, 8.0, (0.0, 1.2), "sodium", True)
    pole_lamp(L, "ny_pole", 28.0, 22.6, 8.0, (0.0, -1.2), "sodium", False)
    # LZ marking
    S(L, [-8.0, 0.012, 11.0 + 1.0], [0.0, 0.02, 11.2 + 1.0], C["yellow"], "drywall", "lz_mark")
    S(L, [-8.0, 0.012, 18.8], [0.0, 0.02, 19.0], C["yellow"], "drywall", "lz_mark")
    S(L, [-4.6, 0.012, 13.0], [-3.4, 0.02, 17.0], C["white"], "drywall", "lz_mark")


# ------------------------------------------------------------------------------------- rolling mill
RM = (-46.0, 30.0, 24.0, 40.0)
RM_COLS = (-42.0, -34.0, -26.0, -18.0, -10.0, -2.0, 6.0, 14.0, 22.0)
# south-wall column line: the bay at x -10 carries the pulpit, so that column stands at the pulpit's west
# edge (x -8.5) - at -10 it stood in the pulpit stair's flight
RM_COLS_S = tuple(-8.5 if x == -10.0 else x for x in RM_COLS)


def _rolling_mill(L):
    x0, x1, z0, z1 = RM
    mc = C["clad_mill"]
    wall(L, "rm_s", "x", x0 - 0.2, x1 + 0.2, z0, 0, 11.0, [(-41.0, -35.0, 0, 6.0, "hole"), (15.0, 21.0, 0, 6.0, "hole")],
         color=mc)
    wall(L, "rm_n", "x", x0 - 0.2, x1 + 0.2, z1, 0, 11.0, [], color=mc)
    wall(L, "rm_w", "z", z0 + 0.2, z1 - 0.2, x0, 0, 11.0, [], color=mc)
    wall(L, "rm_e", "z", z0 + 0.2, z1 - 0.2, x1, 0, 11.0, [], color=mc)
    for axis, n, c, a0, a1, skip in (("x", -1, z0 - 0.2, x0, x1, [(-41.0, -35.0, 6.0), (15.0, 21.0, 6.0)]),
                                      ("x", 1, z1 + 0.2, x0, x1, []), ("z", -1, x0 - 0.2, z0, z1, []),
                                      ("z", 1, x1 + 0.2, z0, z1, [])):
        ribs(L, axis, n, c, a0, a1, 1.2, 11.0, 1.4, color=[0.40, 0.38, 0.34], skip=skip)
        face(L, axis, n, c, a0, a1, 8.0, 9.2, 0.0, 0.04, C["glass_dk"], "glass", "clerestory")
    for a0, a1 in ((-41.0, -35.0), (15.0, 21.0)):          # roller doors rolled up, a hood over each
        face(L, "x", -1, z0 - 0.2, a0 - 0.3, a1 + 0.3, 6.0, 6.9, 0.0, 0.6, C["steel_dk"], "steel", "door_hood")
        for a in (a0 - 0.15, a1 + 0.15):
            face(L, "x", -1, z0 - 0.2, a - 0.15, a + 0.15, 0, 6.0, 0.0, 0.25, C["yellow"], "steel", "door_guide")
    sign(L, "x", -1, z0 - 0.2, -12.0, 8.0, 12.0, 1.6, C["grid_blue"], C["white"])     # ROLLING MILL 2
    roof_steps(L, x0 - 0.6, x1 + 0.6, z0 - 0.6, z1 + 0.6, 11.0, 1.6, C["clad_dk"], name="rm_roof")
    for x in range(-42, 30, 8):
        truss(L, float(x) + 4.0, z0 + 0.2, z1 - 0.2, 9.2, 1.2)
    for xs, xn in zip(RM_COLS_S, RM_COLS):
        W(L, None, [xs - 0.3, 0, z0 + 0.2], [xs + 0.3, 9.6, z0 + 0.7], C["steel_dk"], "steel", prefix="rm_col")
        W(L, None, [xn - 0.3, 0, z1 - 0.7], [xn + 0.3, 9.6, z1 - 0.2], C["steel_dk"], "steel", prefix="rm_col")
    S(L, [x0 + 0.2, 8.4, z0 + 0.2], [x1 - 0.2, 9.2, z0 + 0.9], C["steel_dk"], "steel", "rm_runway")
    S(L, [x0 + 0.2, 8.4, z1 - 0.9], [x1 - 0.2, 9.2, z1 - 0.2], C["steel_dk"], "steel", "rm_runway")
    for dx in (-0.7, 0.7):
        S(L, [4.0 + dx - 0.3, 9.3, z0 + 0.6], [4.0 + dx + 0.3, 10.3, z1 - 0.6], C["crane"], "steel", "rm_crane")
    floor_patch(L, x0 + 0.2, x1 - 0.2, z0 + 0.2, z1 - 0.2, [0.18, 0.18, 0.17])
    stripe(L, x0 + 0.2, x1 - 0.2, 27.6, 27.72)
    # the reheat furnace (walking beam) at the west end, its discharge door glowing onto the table
    W(L, "reheat_furnace", [-45.6, 0, 27.4], [-38.0, 6.5, 37.0], C["soot"], "steel", ("solid", "cover"))
    for k in range(5):
        S(L, [-45.65, 1.0 + k * 1.1, 27.35], [-37.95, 1.12 + k * 1.1, 37.05], C["rust_dk"], "steel", "rh_band")
    S(L, [-37.95, 0.9, 30.4], [-37.85, 2.2, 32.1], C["glow_hot"], "glass", "rh_door", flags=("light",))
    lamp(L, -37.0, 2.6, 31.25, 0.8, 1.6, "glow", True, "rh_glow")
    S(L, [-44.0, 6.5, 30.0], [-41.6, 14.0, 32.4], C["steel_dk"], "steel", "rh_flue")
    # roller table segments (C++ 0.95 m: a barrier the stands and gaps let you cross)
    tz0, tz1 = 30.5, 32.0
    segs = [(-38.0, -21.0), (-16.5, -3.0), (2.0, 10.5), (18.5, 28.0)]
    for k, (a0, a1) in enumerate(segs):
        W(L, f"roller_table_{k}", [a0, 0, tz0], [a1, 0.95, tz1], C["steel_dk"], "steel", ("solid", "cover"))
        n = int((a1 - a0) / 0.6)
        for i in range(n):
            a = a0 + (i + 0.5) * (a1 - a0) / n
            S(L, [a - 0.13, 0.95, tz0 + 0.1], [a + 0.13, 1.05, tz1 - 0.1], C["steel"], "steel", "roll")
    # a hot billet riding the table (studio emissive) - the mill's light signature
    S(L, [-30.0, 1.05, 30.95], [-18.0, 1.3, 31.55], C["glow_hot"], "glass", "billet", flags=("light",))
    S(L, [4.0, 1.05, 30.95], [9.0, 1.25, 31.55], C["glow"], "glass", "billet", flags=("light",))
    lamp(L, -24.0, 2.0, 31.25, 1.0, 0.5, "glow", True, "billet_glow")
    # mill stands: housings straddling the line (C++), the top crossbeam and rolls (studio)
    for name, a0, a1 in (("stand_r1", -21.0, -18.5), ("stand_f1", 10.5, 13.0), ("stand_f2", 16.0, 18.5)):
        W(L, name, [a0, 0, 29.3], [a1, 6.0, tz0 - 0.1], C["green"], "steel", ("solid", "cover"))
        W(L, name + "_n", [a0, 0, tz1 + 0.1], [a1, 6.0, 33.2], C["green"], "steel", ("solid", "cover"))
        S(L, [a0, 6.0, 29.3], [a1, 7.2, 33.2], C["green"], "steel", "stand_beam")
        S(L, [a0 + 0.3, 1.0, tz0 - 0.1], [a1 - 0.3, 1.5, tz1 + 0.1], C["steel"], "steel", "work_roll")
        S(L, [a0 + 0.3, 2.0, tz0 - 0.1], [a1 - 0.3, 3.2, tz1 + 0.1], C["steel_dk"], "steel", "backup_roll")
        S(L, [a0 - 0.4, 0, 33.2], [a1 + 0.4, 2.2, 35.0], C["steel_dk"], "steel", "drive_motor", True)
    # cooling bed (C++ 0.4: steppable), the hot bars on it (studio)
    W(L, "cooling_bed", [-14.0, 0, 34.0], [27.6, 0.4, 37.0], C["steel_dk"], "steel")
    for i in range(18):
        a = -13.0 + i * 2.3
        S(L, [a, 0.4, 34.1], [a + 0.12, 0.55, 36.9], C["rust_dk"], "steel", "bed_rack")
    for i in range(6):
        S(L, [-12.0 + i * 6.5, 0.55, 34.6 + (i % 3) * 0.8], [-7.0 + i * 6.5, 0.65, 34.75 + (i % 3) * 0.8],
          C["glow"] if i < 2 else C["rust"], "glass" if i < 2 else "steel", "hot_bar")
    # coils in the south aisle (C++ cover screening the aisle from the north side)
    for x in (-31.0, -27.0, -12.0, -5.5, 0.0, 6.0, 9.6):        # -5.5: under the pulpit, between its legs
        coil(L, x, 29.0, along_x=False)
    for x in (-24.0, 3.0):
        coil(L, x, 29.0, along_x=False, world=False)
    # the pulpit: legs and floor (C++, floor above nav), glass booth (studio), stair along the south wall
    for x, z in ((-8.5, 25.0), (-2.5, 25.0), (-8.5, 28.6), (-2.5, 28.6)):
        W(L, None, [x - 0.15, 0, z - 0.15], [x + 0.15, CR_FLOOR - 0.3, z + 0.15], C["steel_dk"], "steel", prefix="pulpit_leg")
    W(L, "pulpit_floor", [-8.8, CR_FLOOR - 0.3, 24.7], [-2.2, CR_FLOOR, 28.9], C["steel_dk"], "steel")
    flight(L, None, "pulpit_stair", "+x", -16.2, 24.3, 25.4, 0.0, CR_FLOOR, 26, 0.28, C["steel_dk"], "steel")
    for ax, a0, a1, c in (("x", -8.8, -2.2, 28.9), ("z", 24.7, 28.9, -2.2)):
        wall(L, "pulpit", ax, a0, a1, c, CR_FLOOR, CR_FLOOR + 2.6, [(a0 + 0.2, a1 - 0.2, CR_FLOOR + 0.9, CR_FLOOR + 2.4, "sglass")],
             t=0.1, color=C["office"], studio=True)
    wall(L, "pulpit", "z", 25.6, 28.9, -8.8, CR_FLOOR, CR_FLOOR + 2.6, [(25.8, 28.7, CR_FLOOR + 0.9, CR_FLOOR + 2.4, "sglass")],
         t=0.1, color=C["office"], studio=True)
    S(L, [-8.9, CR_FLOOR + 2.6, 24.6], [-2.1, CR_FLOOR + 2.8, 29.0], C["clad_dk"], "steel", "pulpit_roof")
    S(L, [-8.4, CR_FLOOR, 28.0], [-2.6, CR_FLOOR + 0.9, 28.7], C["steel_dk"], "steel", "pulpit_console", True)
    S(L, [-8.2, CR_FLOOR + 0.9, 28.3], [-2.8, CR_FLOOR + 1.3, 28.4], C["screen"], "glass", "pulpit_screens",
      flags=("light",))
    lamp(L, -5.5, CR_FLOOR + 2.45, 26.8, 0.8, 0.3, "cool", False, "pulpit_lamp")
    # the foreman's office in the SE corner (File 10)
    wall(L, "fo_n", "x", 22.4, x1 - 0.2, 29.0, 0, 3.0, [(24.0, 28.6, 1.0, 2.2, "glass")], t=0.15, color=C["office"],
         glass_col=C["glass_dk"])
    wall(L, "fo_w", "z", z0 + 0.2, 29.0, 22.4, 0, 3.0, [(25.6, 26.8, 0, 2.2, "hole")], t=0.15, color=C["office"])
    S(L, [22.3, 3.0, z0 + 0.2], [x1 - 0.2, 3.15, 29.1], C["office"], "drywall", "fo_ceiling")
    W(L, "fo_desk", [27.4, 0, 24.6], [29.6, 0.76, 25.6], C["wood"], "drywall", ("solid", "cover"))
    W(L, "fo_cabinet", [23.0, 0, 28.0], [24.6, 1.8, 28.8], C["cabinet"], "steel")
    S(L, [27.6, 0.76, 24.8], [28.4, 1.2, 24.9], C["screen"], "glass", "fo_monitor", flags=("light",))
    S(L, [24.6, 0.9, 24.25], [27.0, 1.8, 24.3], C["white"], "drywall", "fo_rota")
    lamp(L, 26.0, 2.85, 26.6, 0.8, 0.3, "warm", True, "fo_lamp")
    # high-bays (sparse; C++ pools only at the stands)
    for x in (-30.0, -14.0, 2.0, 18.0):
        lamp(L, x, 8.2, 32.0, 0.8, 0.8, "cool", False, "rm_highbay")
    lamp(L, 14.5, 8.2, 31.2, 0.8, 0.8, "cool", True, "rm_highbay")
    # the dock outside the north wall (studio): a loading apron with a dock leveller
    S(L, [-24.0, 0, 40.2], [-16.0, 1.2, 42.0], C["conc"], "concrete", "dock", True)
    S(L, [-23.0, 1.2, 40.2], [-17.0, 1.25, 41.4], C["steel_dk"], "steel", "dock_plate")


# ---------------------------------------------------------------------------------------- slag yard
TRACK_A, TRACK_B, TRACK_C = -30.0, -36.0, -42.0


def _slag_yard(L):
    for z in (TRACK_A, TRACK_B, TRACK_C):
        rails(L, "x", -24.0, 61.3, z)
        S(L, [-24.6, 0, z - 1.2], [-24.0, 1.2, z + 1.2], C["hazard"], "steel", "buffer_stop", True)
    # track A: shunter, three hoppers (a 1.2 m coupler gap, then an 8 m gap at the portal apron)
    W(L, "shunter", [-16.0, 0, TRACK_A - 1.4], [-8.0, 3.9, TRACK_A + 1.4], C["orange"], "steel", ("solid", "cover"))
    S(L, [-10.0, 3.9, TRACK_A - 1.2], [-8.4, 4.6, TRACK_A + 1.2], C["orange"], "steel", "shunter_cab")
    S(L, [-9.9, 4.0, TRACK_A - 1.25], [-8.5, 4.5, TRACK_A + 1.25], C["glass_dk"], "glass", "shunter_win")
    railcar(L, "hopper_a1", -4.0, 8.2, TRACK_A)
    railcar(L, "hopper_a2", 9.4, 21.6, TRACK_A)
    railcar(L, "hopper_a3", 30.0, 42.2, TRACK_A)
    # track B: two scrap gondolas
    railcar(L, "gondola_b1", -16.0, -3.8, TRACK_B, "gondola")
    railcar(L, "gondola_b2", 44.0, 56.2, TRACK_B, "gondola", C["rust_dk"])
    # track C: slag pot carriers, the pots still glowing
    for k, xc in enumerate((2.0, 8.0, 30.0)):
        W(L, f"slag_pot_{k}", [xc - 2.2, 0, TRACK_C - 1.7], [xc + 2.2, 3.4, TRACK_C + 1.7], C["slag"], "steel",
          ("solid", "cover"))
        S(L, [xc - 1.8, 3.4, TRACK_C - 1.3], [xc + 1.8, 3.5, TRACK_C + 1.3], C["glow"], "glass", "pot_glow",
          flags=("light",))
    lamp(L, 5.0, 4.4, TRACK_C, 1.0, 1.0, "glow", True, "pot_glow_lamp")
    # the slag bay: retaining walls and the tipped slag
    W(L, None, [-24.0, 0, -50.4], [-10.0, 3.0, -49.8], C["conc"], prefix="slag_bay")
    W(L, None, [-24.0, 0, -49.8], [-23.4, 3.0, -44.0], C["conc"], prefix="slag_bay")
    W(L, None, [-10.6, 0, -49.8], [-10.0, 3.0, -44.0], C["conc"], prefix="slag_bay")
    W(L, "slag_heap", [-22.6, 0, -49.4], [-11.4, 1.6, -45.4], C["slag"], "steel", ("solid", "cover"))
    S(L, [-20.0, 1.6, -48.4], [-15.0, 1.7, -46.6], C["glow"], "glass", "slag_glow", flags=("light",))
    # the mechanical-draft cooling tower: three fan cells, louvres, fan stacks, a stair (studio)
    W(L, "cooling_tower", [36.0, 0, -50.4], [56.0, 9.0, -44.0], C["conc_lt"], "concrete")
    for k in range(3):
        xc = 39.4 + k * 6.6
        S(L, [xc - 2.6, 9.0, -49.8], [xc + 2.6, 11.6, -44.6], C["conc"], "concrete", "fan_stack")
        S(L, [xc - 2.2, 11.6, -49.4], [xc + 2.2, 11.7, -45.0], C["soot"], "steel", "fan_hole")
        for i in range(6):
            face(L, "x", 1, -44.0, xc - 3.0, xc + 3.0, 1.0 + i * 0.9, 1.4 + i * 0.9, 0.0, 0.15, C["clad_dk"], "steel",
                 "louvre")
    S(L, [33.6, 0, -47.0], [36.0, 3.0, -44.6], C["office"], "drywall", "pump_house", True)
    lamp(L, 34.8, 2.9, -44.4, 0.5, 0.3, "sodium", False, "pump_lamp")
    # sodium lamps along the south lane's slag yard edge (C++ pools south of Kira's walk)
    for x in (-18.0, 2.0, 24.0, 46.0):
        pole_lamp(L, "sl_pole", x, -25.0, 8.0, (0.0, -1.2), "sodium", True)
    # yard fencing between the lane and the sidings, gaps for the crossings. In front of the control
    # block the fence stands off the facade (a 2 m apron) with a pedestrian gate at its front door.
    fence(L, "sl_fence", "x", -24.0, -19.2, -26.2)
    fence(L, "sl_fence", "x", -15.0, -12.0, -26.2)
    for x in (-19.2, -15.0):                            # the gate leaves, swung out onto the sidings
        S(L, [x - 0.03, 0.05, -28.0], [x + 0.03, 2.2, -26.25], [0.40, 0.42, 0.44], "steel", "sl_gate")
        S(L, [x - 0.06, 0.0, -26.3], [x + 0.06, 2.6, -26.1], C["steel"], "steel", "sl_gate_post", True)
    fence(L, "sl_fence", "x", 44.0, 61.4, -24.6)


# --------------------------------------------------------------------------------------------- east
def _east(L):
    # the baghouse on legs (body above the nav ray; dark underneath)
    for x in (36.3, 43.0, 49.7):
        for z in (-7.7, -2.0, 3.7):
            W(L, None, [x - 0.3, 0, z - 0.3], [x + 0.3, 6.0, z + 0.3], C["steel_dk"], "steel", prefix="bh_leg")
    W(L, "baghouse", [36.0, 6.0, -8.0], [50.0, 16.0, 4.0], C["clad_rust"], "steel")
    for k in range(4):
        xc = 38.0 + k * 3.4
        S(L, [xc - 1.2, 4.0, -6.5], [xc + 1.2, 6.0, 2.5], C["rust_dk"], "steel", "bh_hopper")
    ribs(L, "x", -1, -8.0, 36.0, 50.0, 6.0, 16.0, 1.4, color=[0.46, 0.30, 0.20])
    sign(L, "x", -1, -8.0, 43.0, 12.0, 8.0, 1.4, C["grid_blue"], C["white"])
    S(L, [35.6, 16.0, -8.4], [50.4, 17.0, 4.4], C["clad_dk"], "steel", "bh_roof")
    # ducts: melt shop roof -> baghouse -> fan house -> stack
    S(L, [HX1, 13.0, -4.5], [36.0, 15.0, -2.5], C["steel_dk"], "steel", "duct")
    S(L, [50.0, 4.0, -4.0], [52.0, 6.0, -2.0], C["steel_dk"], "steel", "duct")
    W(L, "fan_house", [50.6, 0, 0.0], [58.0, 5.0, 6.0], C["clad"], "steel")
    S(L, [52.0, 5.0, 1.4], [56.0, 6.6, 4.6], C["steel_dk"], "steel", "fan_casing")
    # THE STACK: a 50 m chimney (C++ base; the shaft, bands, platform and beacon in the studio)
    W(L, "stack", [52.0, 0, -6.0], [56.0, 14.0, -2.0], C["conc_lt"], "concrete")
    for k, (r, y0, y1) in enumerate(((1.9, 14.0, 30.0), (1.7, 30.0, 44.0), (1.5, 44.0, 50.0))):
        S(L, [54.0 - r, y0, -4.0 - r], [54.0 + r, y1, -4.0 + r], C["conc_lt"] if k < 2 else C["hazard"], "concrete",
          "stack_shaft")
    for y in (20.0, 34.0, 46.0):
        S(L, [51.9, y, -6.1], [56.1, y + 0.8, -1.9], C["hazard"] if y > 40 else C["white"], "concrete", "stack_band")
    S(L, [51.4, 38.0, -6.6], [56.6, 38.3, -1.4], C["steel_dk"], "steel", "stack_platform")
    S(L, [53.6, 50.0, -4.4], [54.4, 50.6, -3.6], C["beacon"], "glass", "beacon", flags=("light",))
    S(L, [53.7, 30.0, -4.3], [54.3, 30.4, -3.7], C["beacon"], "glass", "beacon", flags=("light",))
    S(L, [55.9, 0.0, -2.2], [56.1, 38.0, -2.0], C["steel_dk"], "steel", "stack_ladder")
    # transformer yard (fenced) and oxygen plant tanks
    fence(L, "tx_fence", "x", 36.0, 46.0, 9.6)
    fence(L, "tx_fence", "z", 9.6, 20.0, 46.0)
    for k, xa in enumerate((37.0, 41.4)):
        W(L, f"transformer_{k}", [xa, 0, 12.0], [xa + 3.4, 3.6, 16.0], C["green"], "steel", ("solid", "cover"))
        for i in range(5):
            S(L, [xa + 0.3 + i * 0.6, 0.4, 11.85], [xa + 0.42 + i * 0.6, 3.2, 12.0], C["green"], "steel", "tx_fin")
        S(L, [xa + 0.6, 3.6, 13.2], [xa + 1.0, 5.2, 13.6], C["white"], "steel", "bushing")
        S(L, [xa + 2.4, 3.6, 13.2], [xa + 2.8, 5.2, 13.6], C["white"], "steel", "bushing")
    for k, (x, z) in enumerate(((52.0, 12.0), (57.0, 12.0), (52.0, 18.0), (57.0, 18.0))):
        W(L, f"o2_tank_{k}", [x - 1.5, 0, z - 1.5], [x + 1.5, 11.0, z + 1.5], C["tank"], "steel")
        S(L, [x - 1.1, 11.0, z - 1.1], [x + 1.1, 11.6, z + 1.1], C["tank"], "steel", "tank_dome")
        S(L, [x - 1.55, 0, z - 0.1], [x + 1.55, 11.0, z + 0.1], [0.62, 0.64, 0.64], "steel", "tank_seam")
    pipe(L, "x", 46.0, 58.5, 4.5, 15.0, 0.15, C["tank"])
    # Grid car park + helipad (NE)
    S(L, [42.0, 0.012, 27.0], [58.0, 0.02, 43.0], [0.13, 0.13, 0.14], "drywall", "helipad")
    S(L, [47.6, 0.02, 31.0], [48.4, 0.03, 39.0], C["white"], "drywall", "helipad_h")
    S(L, [51.6, 0.02, 31.0], [52.4, 0.03, 39.0], C["white"], "drywall", "helipad_h")
    S(L, [48.4, 0.02, 34.6], [51.6, 0.03, 35.4], C["white"], "drywall", "helipad_h")
    for x in range(36, 61, 4):
        stripe(L, x - 0.06, x + 0.06, 24.2, 26.8, C["white"])
    for x, z in ((42.0, 27.4), (58.0, 27.4), (42.0, 42.6), (58.0, 42.6)):
        S(L, [x - 0.15, 0, z - 0.15], [x + 0.15, 0.3, z + 0.15], C["yellow"], "glass", "pad_light", flags=("light",))
    pole_lamp(L, "ne_pole", 36.0, 33.0, 8.0, (1.2, 0.0), "cool", True)
    pole_lamp(L, "el_pole", 33.4, -6.0, 8.0, (-1.2, 0.0), "sodium", True)
    pole_lamp(L, "el_pole", 33.4, 16.0, 8.0, (-1.2, 0.0), "sodium", False)
    lamp(L, 43.0, 5.6, -8.4, 0.6, 0.3, "sodium", True, "bh_lamp")
    # cable bridge from the transformers to the melt shop (studio)
    S(L, [HX1, 9.0, 13.6], [37.0, 9.4, 14.4], C["steel"], "steel", "cable_bridge")
    S(L, [HX1, 0, 8.2], [26.6, 9.0, 8.6], C["steel_dk"], "steel", "cable_riser")
    _service_lane(L)


def _service_lane(L):
    """The south service lane between the culvert and the vent: the works' back yard (studio-only props,
    so the C++ siege through the louvres is unchanged). Cover every 8-10 m for Kira and the browser's
    guards, kept to the lane's edges: the walk from the culvert to the vent stays a dark, open strip
    down the middle, and nothing stands within 1.5 m of it."""
    cov = ("solid", "cover")
    # precast drainage pipes for the culvert works, two on the ground and one chocked on top
    for k, (x0, y0) in enumerate(((51.0, 0.0), (53.8, 0.0), (52.4, 1.5))):
        S(L, [x0, y0, -23.4], [x0 + 2.4, y0 + 1.5, -21.9], C["conc_lt"], "concrete", "pipe_section", flags=cov)
        S(L, [x0 - 0.02, y0 + 0.25, -23.15], [x0, y0 + 1.25, -22.15], C["soot"], "concrete", "pipe_bore")
    S(L, [52.2, 1.5, -23.5], [52.4, 1.7, -21.8], C["wood"], "drywall", "chock")
    # refractory brick on pallets, shrink-wrapped, waiting by the baghouse for the next furnace reline
    for x in (47.0, 48.6, 50.2):
        S(L, [x, 0.0, -14.6], [x + 1.2, 0.15, -13.6], C["wood"], "drywall", "pallet")
        S(L, [x + 0.04, 0.15, -14.56], [x + 1.16, 1.15, -13.64], [0.62, 0.44, 0.30], "concrete", "firebrick", flags=cov)
    # an oxygen / acetylene cylinder cage
    S(L, [40.6, 0.0, -14.4], [42.6, 2.0, -13.2], [0.34, 0.36, 0.36], "steel", "gas_cage", flags=cov)
    for k in range(6):
        x = 40.85 + k * 0.3
        S(L, [x, 0.1, -13.24], [x + 0.22, 1.6, -13.16], C["green"] if k % 2 else C["hazard"], "steel", "cylinder")
    # a roll-off skip half full of furnace brick, against the yard fence
    S(L, [37.0, 0.0, -23.5], [41.0, 1.6, -21.7], [0.55, 0.42, 0.08], "steel", "skip", flags=cov)
    S(L, [37.2, 1.6, -23.3], [40.8, 1.75, -21.9], C["scrap2"], "steel", "skip_load")
    # two cable drums on their rims, chocked
    for cx in (30.0, 32.4):
        S(L, [cx - 1.0, 0.0, -23.2], [cx + 1.0, 2.0, -22.1], C["wood"], "drywall", "cable_drum", flags=cov)
        S(L, [cx - 0.6, 0.4, -23.3], [cx + 0.6, 1.6, -22.0], C["soot"], "drywall", "cable_coil")
    # a diesel forklift parked against the melt shop wall, forks down
    S(L, [27.6, 0.0, -14.0], [30.0, 1.6, -12.9], C["yellow"], "steel", "forklift", flags=cov)
    S(L, [27.8, 1.6, -13.95], [29.2, 2.2, -12.95], C["soot"], "steel", "forklift_cage")
    S(L, [27.4, 0.0, -14.0], [27.6, 2.6, -12.9], C["steel_dk"], "steel", "forklift_mast")
    S(L, [26.2, 0.0, -13.85], [27.4, 0.08, -13.65], C["steel_dk"], "steel", "fork")
    S(L, [26.2, 0.0, -13.25], [27.4, 0.08, -13.05], C["steel_dk"], "steel", "fork")
    # banded ingot moulds stacked for the siege side of the vent (west) and pallets east of it
    S(L, [4.0, 0.0, -15.8], [6.4, 1.3, -14.6], C["rust_dk"], "steel", "mould_stack", flags=cov)
    S(L, [4.2, 1.3, -15.6], [6.2, 1.38, -14.8], C["rust"], "steel", "mould_stack_top")
    for x in (21.5, 22.9):
        S(L, [x, 0.0, -18.6], [x + 1.2, 0.15, -17.6], C["wood"], "drywall", "pallet")
        S(L, [x + 0.04, 0.15, -18.56], [x + 1.16, 1.2, -17.64], [0.62, 0.44, 0.30], "concrete", "firebrick", flags=cov)


# ----------------------------------------------------------------------------------------- gameplay
def _gameplay(L):
    V = L.volume
    V("vent_exit", [14.0, 0.0, -13.8], 1.8, -0.5, 2.0)
    V("portal_yard", [26.0, 0.0, -33.0], 2.0, -1.0, 3.0)
    V("portal_gate", [-56.0, 0.0, -32.0], 2.0, -1.0, 3.0)
    V("roadblock_south", [-6.0, 0.0, -27.0], 3.0, -1.0, 3.0)
    V("lz_north_yard", [-4.0, 0.0, 15.0], 3.0, -1.0, 3.0)
    # browser checkpoints (never overlapping an objective volume)
    V("v_melt_shop", [14.0, 0.0, -10.0], 1.6, -0.5, 2.6)
    V("v_control_room", [-14.0, CR_FLOOR, -16.0], 2.0, CR_FLOOR - 0.4, CR_FLOOR + 2.4)
    V("v_scrap_yard", [-30.0, 0.0, -20.0], 2.0, -0.5, 2.6)
    V("v_rolling_mill", [-37.0, 0.0, 26.5], 2.4, -0.5, 2.6)
    V("v_furnace_door", [21.5, 0.0, 10.0], 2.0, -0.5, 2.6)

    A = L.agent
    A("phantom", [9.0, 6.3], "phantom", 9, [[5.0, 6.3], [15.0, 6.3]], floor_y=DECK, hp=400.0, flashlight=False)
    A("fg_a", [-14.0, 3.3], "guard", 1, [[-19.0, 3.3], [-6.0, 3.3]], flashlight=True)
    A("fg_b", [-59.5, 0.0], "guard", 2, [[-59.5, -5.0], [-59.5, 4.0]], flashlight=True)
    A("melt_radio", [14.5, -7.0], "radio_operator", 1, [[14.5, -7.0], [14.5, -7.0]], yaw=0.0, idle=True,
      flashlight=False)
    A("melt_guard", [12.8, -7.6], "guard", 1, [[12.8, -7.6], [12.8, -7.6]], yaw=0.0, idle=True, flashlight=False)
    A("yard_a", [26.0, -33.6], "guard", 3, [[18.0, -33.6], [34.0, -33.6]], flashlight=True)
    A("mill_a", [15.0, 38.4], "guard", 4, [[4.0, 38.4], [26.0, 38.4]], flashlight=True)
    # browser-only extras: the control room operator, the pulpit operator, the gate pair, the north
    # yard patrol, the helipad sentry, the east lane, a second scrap yard guard, the cooling tower
    A("cr_operator", [-17.0, -13.9], "guard", 11, None, studio_only=True, floor_y=CR_FLOOR, yaw=0.0, idle=True)
    A("pulpit_op", [-5.5, 27.0], "guard", 12, None, studio_only=True, floor_y=CR_FLOOR, yaw=0.0, idle=True)
    A("gate_a", [-58.0, -29.6], "rifleman", 13, None, studio_only=True, yaw=PI / 2, idle=True, flashlight=True)
    A("gate_b", [-57.0, -34.4], "rifleman", 13, [[-57.0, -34.4], [-50.0, -34.4]], studio_only=True)
    A("north_a", [-10.0, 14.0], "guard", 14, [[-22.0, 14.0], [10.0, 14.0]], studio_only=True, flashlight=True)
    # (studio patrols walk straight lines: these go round the parked Apache and the scrap pile, not through them)
    A("heli_guard", [44.0, 30.0], "rifleman", 15, [[44.0, 30.0], [44.0, 44.5], [56.0, 44.5], [44.0, 44.5]],
      studio_only=True, flashlight=True)
    A("lane_guard", [30.0, 0.0], "guard", 16, [[30.0, -8.0], [30.0, 18.0]], studio_only=True, flashlight=True)
    A("scrap_b", [-40.0, 14.0], "guard", 17, [[-40.0, 10.5], [-40.0, 19.0], [-29.0, 19.0], [-40.0, 19.0]],
      studio_only=True)
    A("tower_guard", [40.0, -42.0], "guard", 18, [[34.0, -42.0], [50.0, -42.0]], studio_only=True, flashlight=True)

    # ---------------- vehicles: the Grid motor pool by the gate, the NE car park and helipad ----------------
    L.vehicles = [
        {"type": "apache", "pos": [50.0, 0.0, 35.0], "yaw": 0.0},
        {"type": "apc", "pos": [-48.0, 0.0, -42.0], "yaw": PI / 2},
        {"type": "tank", "pos": [-34.0, 0.0, -44.5], "yaw": PI / 2},
        {"type": "suv", "pos": [-55.0, 0.0, -45.0], "yaw": 0.0},
        {"type": "suv", "pos": [44.0, 0.0, 25.5], "yaw": 0.0},
        {"type": "interceptor", "pos": [40.0, 0.0, 25.5], "yaw": 0.0},
    ]
    # ---------------- intel: the last three Winters Files ----------------
    L.intel = [{"file": 9, "pos": [-21.0, CR_FLOOR, -15.5]},    # STRUCTURAL CHARGE REQUISITION - the shift desk
               {"file": 8, "pos": [-45.0, 0.25, -15.0]},         # FALSE FLAG: TARGET PACKAGE 2039 - weighbridge office
               {"file": 10, "pos": [26.5, 0.0, 26.2]}]           # BLACK SITE 4 - TRANSCRIPT - mill foreman's office
    L.traps = [
        # PHANTOM's death is the signal: Reaper's squad along the rail sidings...
        {"kind": "delta_strike", "trigger": "boss_dead", "agent": "phantom", "portal": "portal_yard", "count": 3,
         "fuse_ticks": 120},
        # ...and Prosecutor Cameron Phoenix's Grid detail through the yard gate
        {"kind": "elite_guards", "trigger": "boss_dead", "agent": "phantom", "portal": "portal_gate", "count": 2,
         "fuse_ticks": 360},
    ]
    L.loadout = {"gated": True, "left": "suppressed_9mm", "right": "breacher_12ga"}

    O = L.objectives
    O.append({"id": "sabotage_crucible", "type": "destroy_structure", "target": "crucible_line", "min_members": 2,
              "requires": []})
    O.append({"id": "kill_phantom", "type": "eliminate_target", "target": "phantom", "requires": ["sabotage_crucible"]})
    O.append({"id": "survive_cameron_and_dante", "type": "survive_ticks", "ticks": 600, "requires": ["kill_phantom"]})
    O.append({"id": "extract", "type": "reach_volume", "volume": "vent_exit", "requires": ["survive_cameron_and_dante"]})
    L.beats = [
        {"pct": 0, "label": "OPENING IMAGE - the stack's red light over the steel works that cast East Island's guns",
         "when": "objective_done >= 0"},
        {"pct": 25, "label": "BREAK INTO TWO - the crucible comes off its struts", "when": "objective_done >= 1"},
        {"pct": 50, "label": "MIDPOINT - PHANTOM comes off the catwalk for her", "when": "objective_done >= 2"},
        {"pct": 75, "label": "BAD GUYS CLOSE IN - Phoenix's detail and Reaper's squad meet in the slag yard",
         "when": "objective_done >= 3"},
        {"pct": 100, "label": "FINALE - out the vent under Venom while they fight over the door",
         "when": "mission_complete >= 1"},
    ]
    L.studio.update(_studio_data())


def _studio_data() -> dict:
    return {
        "level_id": "crucible",
        "title": "LEVEL 5 - THE INDUSTRIAL CRUCIBLE",
        "subtitle": "Grid steel works, Rainline industrial district",
        "briefing": "PHANTOM's own file gave me the vent in the melt shop wall. Winters' last three files are "
                    "somewhere in this steel works. I take them, I bring the crucible down off its struts, and when "
                    "the Grid's ghost comes off his catwalk for me, I end him. Then Phoenix and Reaper both come for "
                    "me at once - and I leave the way I came in.",
        "next_level": "sanctum",
        "spawn_yaw": -PI / 2,
        "kit": {"left": "9mm-suppressed", "right": "12ga-breacher", "locked": ["smg-9", "45-sidearm", "40mm-gl"]},
        "par_seconds": 420,
        "headlamp": False,
        "remove": ["entry_3"],          # the campaign holds File 07: the vent stands open
        "checkpoints": [
            {"id": "culvert", "pos": [58.5, 0.0, -18.0], "yaw": -PI / 2},
            {"id": "melt_shop", "on": "v_melt_shop", "pos": [14.0, 0.0, -10.4], "yaw": -PI / 2},
            {"id": "control_room", "on": "v_control_room", "pos": [-12.6, CR_FLOOR, -16.0], "yaw": -PI / 2},
            {"id": "scrap_yard", "on": "v_scrap_yard", "pos": [-30.0, 0.0, -20.0], "yaw": -PI / 2},
            {"id": "rolling_mill", "on": "v_rolling_mill", "pos": [-37.0, 0.0, 26.5], "yaw": PI / 2},
            {"id": "furnace_door", "on": "v_furnace_door", "pos": [21.5, 0.0, 10.0], "yaw": PI},
        ],
        "pickups": [
            {"id": "shift_lockers", "pos": [-23.0, 0.0, -22.6], "kind": "crate", "title": "SHIFT LOCKERS - SMG, .45",
             "gives": ["smg-9", "45-sidearm"]},
            {"id": "tower_cache", "pos": [34.8, 0.0, -43.6], "kind": "crate",
             "title": "PUMP HOUSE CACHE - 40 MM", "gives": ["40mm-gl"]},
        ],
        "vehicles": [
            {"type": "box_truck", "pos": [-35.0, 0.0, -19.6], "yaw": PI / 2},
            {"type": "box_truck", "pos": [-20.0, 0.0, 44.0], "yaw": PI / 2},
            {"type": "swat", "pos": [-46.0, 0.0, -37.6], "yaw": PI / 2},
            {"type": "technical", "pos": [-41.0, 0.0, -48.0], "yaw": 0.0},
            {"type": "sedan", "pos": [48.0, 0.0, 25.5], "yaw": 0.0},
            {"type": "sedan", "pos": [56.0, 0.0, 25.5], "yaw": PI},
            {"type": "motorcycle", "pos": [-22.4, 0.0, -25.25], "yaw": PI / 2},     # by the control block door
        ],
    }


# ---------------------------------------------------------------------------------- the critical path
STRUT_SPOT = (11.4, 0.0, 0.9)
HOLD = (10.6, -10.6)
ROUTE = [
    {"name": "in through the culvert, west along the service lane", "goal": (34.0, 0.0, -16.5, 1.2),
     "remove": ["entry_3"]},
    {"name": "the maintenance vent (File 07)", "goal": (14.0, 0.0, -13.4, 0.8)},
    {"name": "into the melt shop", "goal": (14.0, 0.0, -10.4, 0.8)},
    {"name": "west along the dark casting aisle", "goal": (-12.1, 0.0, -10.6, 0.8)},
    {"name": "into the control block", "goal": (-12.1, 0.0, -14.0, 0.8)},
    {"name": "up the stair to the control room", "goal": (-10.0, CR_FLOOR, -16.4, 0.8)},
    {"name": "Winters File 09 (the shift desk)", "goal": (-21.0, CR_FLOOR, -15.5, 0.5)},
    {"name": "down and out the west door", "goal": (-29.0, 0.0, -20.1, 1.0)},
    {"name": "Winters File 08 (weighbridge office)", "goal": (-45.0, 0.25, -15.0, 0.5)},
    {"name": "north through the scrap yard to the rolling mill", "goal": (-38.0, 0.0, 26.5, 1.0)},
    {"name": "down the mill's south aisle", "goal": (19.0, 0.0, 26.3, 1.0)},
    {"name": "Winters File 10 (foreman's office)", "goal": (26.5, 0.0, 26.2, 0.5)},
    {"name": "out across the north yard", "goal": (21.5, 0.0, 10.0, 1.0)},
    {"name": "in by the furnace", "goal": (20.0, 0.0, 4.0, 1.0)},
    {"name": "the crucible off its struts", "goal": STRUT_SPOT + (0.6,), "remove": list(CRUCIBLE), "add": [WRECK]},
    {"name": "hold the vent while Phoenix and Reaper arrive", "goal": HOLD[:1] + (0.0,) + HOLD[1:] + (0.6,)},
    {"name": "out the vent under Venom", "goal": (14.0, 0.0, -13.9, 0.8)},
]

CPP_BOT = [
    {"stage": "in through the culvert, west along the service lane"},
    {"stage": "the maintenance vent (File 07)"},
    {"stage": "into the melt shop", "crouch": 1},
    {"stage": "west along the dark casting aisle", "crouch": 1},
    {"stage": "into the control block"},
    {"stage": "up the stair to the control room"},
    {"stage": "Winters File 09 (the shift desk)", "radius": 0.5},
    {"stage": "down and out the west door"},
    {"stage": "Winters File 08 (weighbridge office)", "radius": 0.5},
    {"stage": "north through the scrap yard to the rolling mill"},
    {"stage": "down the mill's south aisle"},
    {"stage": "Winters File 10 (foreman's office)", "radius": 0.5},
    {"stage": "out across the north yard"},
    {"stage": "in by the furnace", "crouch": 1},
    {"stage": "the crucible off its struts", "approach": STRUT_SPOT + (0.4,),
     "action": [("shoot", ["crucible_strut_a", "crucible_strut_b"], 0)],
     "after": [("kill", "phantom", 0)]},
    {"stage": "hold the vent while Phoenix and Reaper arrive", "after": [("hold", HOLD[0], HOLD[1], 340)]},
    {"stage": "out the vent under Venom", "sprint": 1, "venom": 1},
]

BOT_ROUTE = [
    {"stage": "in through the culvert, west along the service lane"},
    {"stage": "the maintenance vent (File 07)"},
    {"stage": "into the melt shop"},
    {"stage": "west along the dark casting aisle"},
    {"stage": "into the control block"},
    {"stage": "up the stair to the control room"},
    {"stage": "Winters File 09 (the shift desk)", "radius": 0.5},
    {"stage": "down and out the west door"},
    {"stage": "Winters File 08 (weighbridge office)", "radius": 0.5},
    {"stage": "north through the scrap yard to the rolling mill"},
    {"stage": "down the mill's south aisle"},
    {"stage": "Winters File 10 (foreman's office)", "radius": 0.5},
    {"stage": "out across the north yard"},
    {"stage": "in by the furnace"},
    {"stage": "the crucible off its struts", "approach": STRUT_SPOT + (0.4,),
     "action": {"kind": "shoot", "side": "r", "boxes": ["crucible_strut_a", "crucible_strut_b"], "until": "crucible_vat"},
     "after": {"kind": "kill", "agent": "phantom", "weapon": "9mm-suppressed"}},
    {"stage": "hold the vent while Phoenix and Reaper arrive", "after": {"kind": "survive", "ticks": 420}},
    {"stage": "out the vent under Venom"},
]

HEADER = """===========================================================================
m4 - LEVEL 5: THE INDUSTRIAL CRUCIBLE - GENERATED by tools/levels/build_m4.py; edit the script.
The Grid steel works in Rainline's industrial district, in the rain. Kira comes in through the
east-wall culvert and the melt shop vent PHANTOM's own profile gave away (File 07), takes the
last three Winters Files, brings the crucible down off its struts and kills PHANTOM when he comes
off the catwalk for her; Phoenix's elite detail and Reaper's Delta Squad arrive together and she
leaves through the vent under Venom. gridc compiles world/objectives/intel/traps/loadout to
bin/m4_industrial_crucible.gmb (GMB v3); the studio also reads `studio:`.
==========================================================================="""

BOT_DOC = """m4 "The Industrial Crucible" as the C++ scripted player runs it: in through
the east culvert, along the dark service lane and through the vent (File 07),
crouched west along the casting aisle (melt_radio has his back to the vent,
PHANTOM walks the catwalk on the far wall), up to the control room (File 09),
out to the scrap yard weighbridge (File 08), through the rolling mill to the
foreman's office (File 10), back in by the furnace; the 12 ga into both
crucible struts from under the catwalk stair - PHANTOM hears it and comes
down for her, gets his blade in, dies to the 12 ga - then she holds inside
the vent, west of the louvre bank, while Reaper's squad and Phoenix's detail
shoot it out through the louvres (their misses crack past her), and leaves
through it sprinting under Venom."""

SPEC = mk.MissionSpec(
    mid="m4", level_id="crucible", out_yaml="content/missions/m4_industrial_crucible.yaml",
    route=ROUTE, cpp_bot=CPP_BOT, bot_route=BOT_ROUTE, gun_hand=0, blade_hand=255,
    max_ticks=8450, bot_doc=BOT_DOC, header=HEADER,
    nav_start_removed=["entry_3"])


# ------------------------------------------------------------------------------ dev aid: AI paths
def nav_paths(L, removed=("entry_3",)):
    """Emulates nav::NavGrid::solve (A* on the 0.5 m nav grid + greedy string pulling) for the long
    hunts of this mission and prints how many points each path keeps. The C++ AI copies a path into a
    16-point buffer (ai::AgentScratch::path). Before r3 a longer path overran it; since r3 the hunter
    keeps the first 16 points and re-plans, so this only shows which hunts are walked in legs."""
    ng = mk.NavGrid(L, removed)
    cols, rows = ng.cols, ng.rows

    def ok(i, j):
        return 0 <= i < cols and 0 <= j < rows and ng.walk[j * cols + i]

    def fl(i, j):
        return ng.floor[j * cols + i]

    def snap(x, z):
        i0, j0 = ng.cell(x, z)
        if ok(i0, j0):
            return i0, j0
        for r in range(1, 7):
            for dj in range(-r, r + 1):
                for di in range(-r, r + 1):
                    if abs(di) != r and abs(dj) != r:
                        continue
                    if ok(i0 + di, j0 + dj):
                        return i0 + di, j0 + dj
        return None

    def seg_clear(a, b):
        (i0, j0), (i1, j1) = a, b
        di, dj = abs(i1 - i0), abs(j1 - j0)
        si, sj = (1 if i0 < i1 else -1), (1 if j0 < j1 else -1)
        i, j, err = i0, j0, di - dj
        prev = fl(i0, j0)
        for _ in range((di + dj) * 2 + 4):
            if not ok(i, j):
                return False
            if abs(fl(i, j) - prev) > 0.42 + 1e-3:
                return False
            prev = fl(i, j)
            if i == i1 and j == j1:
                return True
            e2 = 2 * err
            if e2 > -dj:
                err -= dj
                i += si
            if e2 < di:
                err += di
                j += sj
        return False

    def solve(p, q):
        s, g = snap(*p), snap(*q)
        if s is None or g is None:
            return None
        gi, gj = g

        def h(i, j):
            dx, dz = abs(i - gi), abs(j - gj)
            return (max(dx, dz) + 0.4142 * min(dx, dz)) * 0.5
        best = {s: 0.0}
        came = {s: None}
        heap = [(h(*s), s)]
        closed = set()
        while heap:
            _, cur = heapq.heappop(heap)
            if cur in closed:
                continue
            closed.add(cur)
            if cur == g:
                break
            ci, cj = cur
            cf = fl(ci, cj)
            for k, (di, dj) in enumerate(((1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1))):
                ni, nj = ci + di, cj + dj
                if not ok(ni, nj) or abs(fl(ni, nj) - cf) > 0.42 + 1e-3:
                    continue
                if k >= 4 and (not ok(ci + di, cj) or not ok(ci, cj + dj)
                               or abs(fl(ci + di, cj) - cf) > 0.42 + 1e-3 or abs(fl(ci, cj + dj) - cf) > 0.42 + 1e-3):
                    continue
                ng_ = best[cur] + (1.4142 if k >= 4 else 1.0) * 0.5 + abs(fl(ni, nj) - cf)
                if ng_ < best.get((ni, nj), 1e18):
                    best[(ni, nj)] = ng_
                    came[(ni, nj)] = cur
                    heapq.heappush(heap, (ng_ + h(ni, nj), (ni, nj)))
        if g not in came:
            return None
        cells = []
        c = g
        while c is not None:
            cells.append(c)
            c = came[c]
        cells.reverse()
        out = [cells[0]]
        a = 0
        while a + 1 < len(cells):
            b = a + 1
            for pr in range(a + 2, len(cells)):
                if seg_clear(cells[a], cells[pr]):
                    b = pr
                else:
                    break
            out.append(cells[b])
            a = b
        return out

    starts = {"portal_yard": (26.0, -33.0), "portal_gate": (-56.0, -32.0), "roadblock_south": (-6.0, -27.0),
              "lz_north_yard": (-4.0, 15.0), "phantom": (9.0, 6.3), "fg_a": (-14.0, 3.3), "fg_b": (-59.5, 0.0),
              "yard_a": (26.0, -33.6), "mill_a": (15.0, 38.4), "melt_radio": (14.5, -7.0),
              "melt_guard": (12.8, -7.6)}
    kira = {"strut spot": (11.4, 0.9), "hold": HOLD, "vent_exit": (14.0, -13.8), "control block": (-12.0, -16.0),
            "weighbridge": (-45.0, -17.5), "mill office": (21.0, 26.2), "culvert lane": (50.0, -18.0),
            "north door": (21.5, 10.0)}
    worst = 0
    for sn, sp in starts.items():
        row = []
        for kn, kp in kira.items():
            pts = solve(sp, kp)
            n = len(pts) if pts else -1
            worst = max(worst, n)
            row.append(f"{kn} {n}")
        print(f"  [navpaths] {sn:<16} " + ", ".join(row))
    print(f"  [navpaths] longest path: {worst} points (C++ buffer 16)")
    return worst


if __name__ == "__main__":
    if "--navpaths" in sys.argv:
        sys.exit(0 if nav_paths(build()) <= 16 else 1)
    sys.exit(mk.cli(build, SPEC))
