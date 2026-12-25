#!/usr/bin/env python3
"""Generate content/missions/m3_derelict_warehouse.yaml - LEVEL 4, THE DERELICT WAREHOUSE (campaign m3).

    python3 tools/levels/build_m3.py                      # rewrite the YAML (and lint it)
    python3 tools/levels/build_m3.py --check              # exit 1 if the checked-in YAML is stale
    python3 tools/levels/build_m3.py --lint [-q]          # lint only
    python3 tools/levels/build_m3.py --cpp-route tests/m3_route.hpp [--verify]
    python3 tools/levels/build_m3.py --paths build/agent_m3/m3_paths.json

THE PITCH
  The East Island pier at night, in the rain: a Grid container terminal gone half derelict. Transit
  Shed 3 is where Winters' product moves off the island, and the Delta liaison log (Winters File 04)
  gave away how Delta Squad gets in: the bay 3 roof hatch. Kira comes in along the old rail siding,
  climbs the shed's fire stair, drops through the hatch onto the office loft and takes the two files
  the Grid keeps in the office crates. The first one out of its crate is the tell: Dante "Riverside"
  Reaper brings Delta Squad through the pier gate, straight into the Grid's gate crew - three ways.
  She rides it out in the records room and is gone under the dock shutter onto the quay before the
  Grid lockdown drops it.

LAYOUT (metres; +X east, +Z north, Y up). A pier with water south (z < -40) and east (x > 56).
  x[-62,-53]          West Road (the west gate, Grid reinforcements)            - boundary
  z[13,26]  x<-8      the rail siding: two tracks, boxcars, the rail gate (spawn)
  x[-48,-8] z[-22,12] TRANSIT SHED 3: 10.5 m eaves, pallet racking, the gantry crane, a mezzanine
                      office block (deck 4.0: DISPATCH, RADIO, MANAGER, RECORDS; loft roof 7.2),
                      four dock doors on the quay (the westmost is the dock shutter), east roller doors
  x[0,56]   z[-24,20] the container stacks: 1-3 high, 6 m and 4 m lanes, 1 m alleys
  z[24,48]  x>-4      the truck yard, the PIER GATE (x 25..33 on the north fence) and the guard hut
  z[26,48]  x[-53,-4] the port authority block and the empties yard                 - boundary
  z[-40,-22]          the quay apron: the STS crane, bollards, the moored patrol boat, the LZ
  z>48                East Island Road                                               - boundary
  Across both roads stand the neighbours' buildings (bonded stores, a cold store, a marine
  workshop), the siding's line leaves through a shut rail-yard gate, the island road is closed by a
  Grid hoarding east of the pier, the harbour substation fills the NE corner: no edge of the map
  can be walked off, and none of it is a bare perimeter wall. Water is the boundary south and east.

C++ DESIGN NOTES (src/ is fixed; the level is designed inside it)
  * nav_height 2.1: under every ground door head (2.4 / 4.5 m) and the 3.7 m mezzanine soffit, and
    more than a step (0.42) below the 2.59 m top of a single container, so container, trailer and
    boxcar tops are never walkable nav islands (the nav ray starts inside them). Low props (crates,
    bollards, jersey barriers, desks) live in studio boxes; the few low C++ boxes (fence kick-rails,
    the quay coping) sit between nav cell centres. The C++ AI's ground is ONE island.
  * Kira's whole hunted stretch (the offices on the deck, the floor, the quay) projects onto that
    island: the deck and loft are above nav_height, so the AI sees the open storage under them.
  * The three-way: delta_strike spawns at portal_pier, the pier gate, next to the two gate guards -
    Grid and Delta are inside 22 m with a clear line from the first tick. Delta's walk from the gate to
    the shed (the east roller door, then under the deck) is ~95 m; Kira is out on the quay long before.
  * wh_radio works the SE dock corner: > 25 m from Kira's exit and > 14 m from every gunfight, so no
    radio call goes out. Nobody sees the scripted run until the files are in her hands.

Clean-room: written from scratch for this engine.
"""
from __future__ import annotations

import math
import os
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from levelkit import Level, PAL  # noqa: E402
import missionkit as mk  # noqa: E402

PI = math.pi
NAV_H = 2.1

# shed geometry
WX0, WX1, WZ0, WZ1 = -48.0, -8.0, -22.0, 12.0      # wall centre lines
WT = 0.3                                            # wall thickness
EAVE, ROOF = 10.5, 10.8                             # roof slab underside / top
DECK, LOFT = 4.0, 7.2                               # mezzanine deck / office roof (loft) tops
OFX0, OFX1, OFZ = -44.0, -25.0, 4.4                 # office block x range, front wall z
HATCH = (-29.8, -25.4, 9.5, 11.1)                   # the bay 3 roof hatch hole (x0, x1, z0, z1)
CRANE_X, CRANE_Z = -36.0, -19.68                    # the gantry crane trolley, parked over the dock aisle
DOCKS = [(-42.8, -39.2), (-34.8, -31.2), (-26.8, -23.2), (-18.8, -15.2)]   # south wall dock doors
FILE07 = (-26.8, DECK, 9.6)                         # DISPATCH office crate
FILE06 = (-42.6, DECK, 9.8)                         # RECORDS office crate
HOLD = (-42.4, 9.0)                                 # the lee of the records room's north-west corner
HOLD_TICKS = 150                                    # riding out the three-way in the records room
DROP_TICKS = 300                                    # waiting in the dark for the crane load to come down
SHOT = (-47.0, -19.5)                               # where she drops the crane load from
CROUCH_GAP = 1.25                                   # the jammed roller doors: a crouch under (studio)
ESTAIR_FOOT = 10.2                                  # the east egress stair's foot (by the rail door)

# ---------------------------------------------------------------------------- material sheet (night)
C = {
    "asphalt":   [0.075, 0.078, 0.085],
    "asphalt_w": [0.105, 0.11, 0.12],
    "apron":     [0.30, 0.30, 0.29],
    "apron_d":   [0.22, 0.22, 0.215],
    "slab":      [0.42, 0.42, 0.40],
    "clad":      [0.29, 0.35, 0.39],
    "clad_d":    [0.22, 0.27, 0.30],
    "clad_rust": [0.36, 0.24, 0.17],
    "plinth":    [0.40, 0.40, 0.38],
    "roof":      [0.15, 0.15, 0.16],
    "floor":     [0.36, 0.36, 0.35],
    "steel":     PAL["steel"],
    "steel_dk":  PAL["steel_dark"],
    "rust":      [0.36, 0.20, 0.12],
    "rack_up":   [0.15, 0.25, 0.50],
    "rack_beam": [0.84, 0.40, 0.08],
    "goods":     [0.50, 0.40, 0.28],
    "wrap":      [0.58, 0.60, 0.62],
    "pallet":    [0.55, 0.43, 0.28],
    "crane":     [0.80, 0.60, 0.10],
    "crane_w":   [0.80, 0.80, 0.78],
    "water":     [0.022, 0.040, 0.050],
    "quay_face": [0.24, 0.24, 0.23],
    "hull":      [0.17, 0.21, 0.25],
    "hull_red":  [0.40, 0.10, 0.08],
    "deck":      [0.38, 0.38, 0.36],
    "boxcar":    [0.33, 0.17, 0.11],
    "tank_car":  [0.11, 0.11, 0.12],
    "trailer":   [0.76, 0.76, 0.74],
    "trailer_b": [0.22, 0.28, 0.38],
    "cab":       [0.62, 0.10, 0.08],
    "brick":     [0.38, 0.23, 0.18],
    "render":    [0.48, 0.47, 0.43],
    "win":       [0.06, 0.075, 0.09],
    "win_lit":   [0.86, 0.60, 0.33],
    "glass_off": [0.30, 0.42, 0.48],
    "office":    [0.68, 0.66, 0.60],
    "carpet":    [0.20, 0.22, 0.24],
    "desk":      [0.42, 0.32, 0.21],
    "file_cab":  [0.46, 0.48, 0.50],
    "crate":     [0.36, 0.40, 0.30],
    "yellow":    [0.80, 0.62, 0.10],
    "white":     [0.78, 0.78, 0.74],
    "rubber":    [0.05, 0.05, 0.05],
    "fence":     [0.40, 0.42, 0.44],
    "mesh":      [0.15, 0.16, 0.17],          # chain-link / balustrade mesh reads dark at night
    "sleeper":   [0.22, 0.17, 0.13],
    "rail":      [0.40, 0.38, 0.36],
    "hazard":    [0.82, 0.16, 0.12],
    "grass":     [0.14, 0.17, 0.10],
    "hut":       [0.74, 0.74, 0.70],
}
CTR = [[0.12, 0.29, 0.48], [0.48, 0.13, 0.10], [0.68, 0.35, 0.10], [0.15, 0.33, 0.21], [0.50, 0.51, 0.52],
       [0.72, 0.72, 0.70], [0.10, 0.36, 0.38], [0.34, 0.12, 0.12], [0.70, 0.56, 0.14], [0.20, 0.22, 0.26]]


class Rng:
    """Deterministic LCG (python's hash() is salted per process; the YAML must be reproducible)."""

    def __init__(self, seed: str):
        self.s = zlib.crc32(seed.encode()) & 0x7FFFFFFF or 1

    def r(self) -> float:
        self.s = (self.s * 1103515245 + 12345) & 0x7FFFFFFF
        return self.s / 0x7FFFFFFF

    def pick(self, seq):
        return seq[int(self.r() * len(seq)) % len(seq)]


class PortLevel(Level):
    """levelkit.Level plus the top-level keys this mission keeps from its greybox (gridc reads rewards;
    the beat sheet is story metadata, as in the other campaign missions)."""

    extra_top = ('cinematic_framework: "Save_the_Cat_A_Story"\n\n'
                 "pacing_beat_sheet:\n"
                 '  "0%_Infiltration": "bay_three_hatch"\n'
                 '  "25%_Intel": "the_office_crates"\n'
                 '  "50%_Ambush": "reaper_intervenes"\n'
                 '  "75%_Crossfire": "three_way"\n'
                 '  "100%_Extraction": "under_the_shutter"\n\n'
                 "rewards:\n  intel: 350\n")

    def to_yaml(self, header: str) -> str:
        text = super().to_yaml(header)
        marker = f'district: "{self.district}"\n'
        return text.replace(marker, marker + self.extra_top, 1)


# ---------------------------------------------------------------------------------------- helpers
def W(L, name, mn, mx, color, mat="concrete", flags=("solid",), **kw):
    """A world box (C++ + studio)."""
    return L.box(name, mn, mx, mat, flags, color, prefix=kw.pop("prefix", "box"), **kw)


def S(L, mn, mx, color, mat="drywall", prefix="dress", solid=False, **kw):
    """A studio-only box (browser dressing; non-solid unless asked)."""
    return L.box(None, mn, mx, mat, ("solid",) if solid else (), color, studio=True, prefix=prefix, **kw)


def lamp(L, name, x, y, z, color="light_sodium", w=0.5, d=0.35, h=0.14, world=True):
    """A light box hanging under y (world = the C++ light model sees it too)."""
    col = PAL[color] if isinstance(color, str) else color
    return L.box(name, [x - w / 2, y - h, z - d / 2], [x + w / 2, y, z + d / 2], "glass", ("light",), col,
                 studio=not world, prefix="lamp")


def flight(L, prefix, axis, start, l0, l1, base_y, top_y, n, run, thick=0.5, color=None, mat="steel"):
    """A flight of n steps (world boxes); axis '+x'/'-x'/'+z'/'-z' = the way up. Each step is a tread
    `thick` deep (>= one riser, so the treads merge into one stepped soffit for both movers), clamped
    to base_y: a stair you can stack over another one or walk under."""
    rise = (top_y - base_y) / n
    sgn = 1.0 if axis[0] == "+" else -1.0
    col = color or C["steel_dk"]
    for i in range(n):
        a = start + sgn * run * i
        b = start + sgn * run * (i + 1)
        lo, hi = min(a, b), max(a, b)
        top = base_y + rise * (i + 1)
        bot = max(base_y, top - thick)
        if axis[1] == "x":
            W(L, None, [lo, bot, l0], [hi, top, l1], col, mat, prefix=prefix)
        else:
            W(L, None, [l0, bot, lo], [l1, top, hi], col, mat, prefix=prefix)
        # a contrasting nosing strip (studio) so each tread reads in the dark
        if axis[1] == "x":
            e = hi if sgn < 0 else lo
            S(L, [e - 0.03, top, l0 + 0.04], [e + 0.03, top + 0.008, l1 - 0.04], C["yellow"], "steel", prefix + "_nose")
        else:
            e = hi if sgn < 0 else lo
            S(L, [l0 + 0.04, top, e - 0.03], [l1 - 0.04, top + 0.008, e + 0.03], C["yellow"], "steel", prefix + "_nose")
    return start + sgn * run * n


def rail_panel(L, mn, mx, color=None):
    """A see-through steel balustrade / mesh screen (studio-solid; the browser draws it as mesh)."""
    return L.box(None, mn, mx, "steel", ("solid",), color or C["mesh"], studio=True, prefix="mesh", seethrough=True)


def fence(L, prefix, axis, a0, a1, c, h=2.6, post_every=3.0, wire=True):
    """Security fence. C++: a 0.6 m kick-rail on a nav cell boundary (blocks the capsule, never forms a
    nav island, never blocks a line of sight). Studio: posts, see-through mesh, top rail, barbed wire."""
    if axis == "x":
        W(L, None, [a0, 0, c - 0.04], [a1, 0.6, c + 0.04], C["fence"], "steel", prefix=prefix + "_kick")
    else:
        W(L, None, [c - 0.04, 0, a0], [c + 0.04, 0.6, a1], C["fence"], "steel", prefix=prefix + "_kick")
    n = max(1, int(math.ceil((a1 - a0) / post_every)))
    for k in range(n + 1):
        a = a0 + (a1 - a0) * k / n
        if axis == "x":
            S(L, [a - 0.04, 0, c - 0.04], [a + 0.04, h + 0.5, c + 0.04], C["steel_dk"], "steel", prefix + "_post", solid=True)
        else:
            S(L, [c - 0.04, 0, a - 0.04], [c + 0.04, h + 0.5, a + 0.04], C["steel_dk"], "steel", prefix + "_post", solid=True)
    if axis == "x":
        rail_panel(L, [a0, 0.6, c - 0.02], [a1, h, c + 0.02])
        S(L, [a0, h - 0.05, c - 0.03], [a1, h, c + 0.03], C["steel"], "steel", prefix + "_rail")
    else:
        rail_panel(L, [c - 0.02, 0.6, a0], [c + 0.02, h, a1])
        S(L, [c - 0.03, h - 0.05, a0], [c + 0.03, h, a1], C["steel"], "steel", prefix + "_rail")
    if wire:
        for k, (dy, off) in enumerate(((0.15, 0.08), (0.3, 0.16), (0.45, 0.24))):
            if axis == "x":
                S(L, [a0, h + dy, c + off - 0.01], [a1, h + dy + 0.015, c + off + 0.01], C["steel_dk"], "steel",
                  prefix + "_wire")
            else:
                S(L, [c + off - 0.01, h + dy, a0], [c + off + 0.01, h + dy + 0.015, a1], C["steel_dk"], "steel",
                  prefix + "_wire")


def lamp_post(L, prefix, x, z, h=8.0, arm=(0.0, 1.2), color="light_sodium"):
    """A quay / yard lamp: pole (world, nav-aligned at an integer point) and a sodium head on an arm."""
    W(L, None, [x - 0.1, 0, z - 0.1], [x + 0.1, h, z + 0.1], C["steel_dk"], "steel", prefix=prefix + "_pole")
    hx, hz = x + arm[0], z + arm[1]
    S(L, [min(x, hx) - 0.04, h - 0.1, min(z, hz) - 0.04], [max(x, hx) + 0.04, h - 0.02, max(z, hz) + 0.04],
      C["steel_dk"], "steel", prefix + "_arm")
    L.box(None, [hx - 0.32, h - 0.32, hz - 0.22], [hx + 0.32, h - 0.14, hz + 0.22], "glass", ("light",),
          PAL[color], prefix=prefix + "_head")


def floodmast(L, prefix, x, z, h=16.0, facing=(0.0, -1.0), n=3):
    """A floodlight mast: lattice pole (world), a head frame and n floodlights aimed one way."""
    W(L, None, [x - 0.2, 0, z - 0.2], [x + 0.2, h, z + 0.2], C["steel"], "steel", prefix=prefix + "_mast")
    S(L, [x - 0.35, 0, z - 0.35], [x + 0.35, 0.6, z + 0.35], C["slab"], "concrete", prefix + "_base", solid=True)
    fx, fz = facing
    S(L, [x - 1.6 * abs(fz) - 0.1, h - 0.1, z - 1.6 * abs(fx) - 0.1],
      [x + 1.6 * abs(fz) + 0.1, h + 0.05, z + 1.6 * abs(fx) + 0.1], C["steel_dk"], "steel", prefix + "_frame")
    for k in range(n):
        o = (k - (n - 1) / 2) * 1.1
        cx, cz = x + o * abs(fz) + fx * 0.3, z + o * abs(fx) + fz * 0.3
        L.box(None, [cx - 0.3, h - 0.55, cz - 0.3], [cx + 0.3, h - 0.1, cz + 0.3], "glass", ("light",),
              PAL["light_cool"], prefix=prefix + "_head")


def container(L, rng, x0, z0, along_x=True, length=12.19, tiers=1, world=True, colors=None, open_door=False):
    """An ISO container stack. The bottom box is a world box (C++ cover, sight, collision); the tiers
    above are studio boxes (the C++ AI never looks over a 2.6 m stack). Dressing: top rails, door bars."""
    H, Wd = 2.59, 2.44
    cols = colors or [rng.pick(CTR) for _ in range(tiers)]
    for t in range(tiers):
        y0 = t * H
        if along_x:
            mn, mx = [x0, y0, z0], [x0 + length, y0 + H, z0 + Wd]
        else:
            mn, mx = [x0, y0, z0], [x0 + Wd, y0 + H, z0 + length]
        col = cols[t]
        if t == 0 and world:
            W(L, None, mn, mx, col, "steel", ("solid", "cover"), prefix="ctr")
        else:
            S(L, mn, mx, col, "steel", "ctr_up", solid=True)
        dk = [c * 0.62 for c in col]
        # top side rails (both long faces) and the door end's locking bars
        if along_x:
            for zz in (mn[2] - 0.015, mx[2] - 0.005):
                S(L, [mn[0], mx[1] - 0.12, zz], [mx[0], mx[1], zz + 0.02], dk, "steel", "ctr_rail")
            for k in range(4):
                bz = mn[2] + 0.35 + k * 0.58
                S(L, [mx[0], y0 + 0.12, bz - 0.025], [mx[0] + 0.03, y0 + H - 0.12, bz + 0.025], dk, "steel", "ctr_bar")
        else:
            for xx in (mn[0] - 0.015, mx[0] - 0.005):
                S(L, [xx, mx[1] - 0.12, mn[2]], [xx + 0.02, mx[1], mx[2]], dk, "steel", "ctr_rail")
            for k in range(4):
                bx = mn[0] + 0.35 + k * 0.58
                S(L, [bx - 0.025, y0 + 0.12, mx[2]], [bx + 0.025, y0 + H - 0.12, mx[2] + 0.03], dk, "steel", "ctr_bar")
    return cols


def ribs(L, axis, n, c, a0, a1, y0, y1, color, every=0.6, prefix="rib"):
    """Corrugated cladding: vertical ribs proud of a facade (studio dressing)."""
    k = int((a1 - a0) / every)
    for i in range(k):
        a = a0 + (i + 0.5) * (a1 - a0) / k
        p0, p1 = c + n * 0.0, c + n * 0.035
        lo, hi = min(p0, p1), max(p0, p1)
        if axis == "x":
            S(L, [a - 0.05, y0, lo], [a + 0.05, y1, hi], color, "steel", prefix)
        else:
            S(L, [lo, y0, a - 0.05], [hi, y1, a + 0.05], color, "steel", prefix)


def face(L, axis, n, c, a0, a1, y0, y1, d0, d1, color, mat="drywall", prefix="dress", solid=False, **kw):
    """A box on a facade plane: axis 'x' = the facade runs along X at z=c (outward normal n in z)."""
    p0, p1 = c + n * d0, c + n * d1
    lo, hi = min(p0, p1), max(p0, p1)
    if axis == "x":
        return S(L, [a0, y0, lo], [a1, y1, hi], color, mat, prefix, solid, **kw)
    return S(L, [lo, y0, a0], [hi, y1, a1], color, mat, prefix, solid, **kw)


def roller_door(L, axis, n, c, a0, a1, y1, color=None, raised=0.0, prefix="roller"):
    """Roller shutter dressing on a door opening: slat lines, the drum box above, guides, bumpers."""
    col = color or [0.44, 0.46, 0.48]
    face(L, axis, n, c, a0 - 0.25, a1 + 0.25, y1, y1 + 0.7, 0.16, 0.6, C["steel_dk"], "steel", prefix + "_drum")
    for a in (a0 - 0.12, a1):
        face(L, axis, n, c, a, a + 0.12, 0, y1, 0.16, 0.3, C["steel_dk"], "steel", prefix + "_guide")
    if raised < y1 - 0.2:
        k = int((y1 - raised) / 0.35)
        for i in range(k):
            y = raised + 0.2 + i * 0.35
            face(L, axis, n, c, a0, a1, y, y + 0.03, 0.15, 0.17, [v * 0.7 for v in col], "steel", prefix + "_slat")


# ===================================================================================================
def build() -> Level:
    L = PortLevel("m3_derelict_warehouse", "east_island_pier", bounds=[-62.0, 62.0, -54.0, 54.0],
                  spawn=[-59.0, 0.0, 18.5], spawn_yaw=PI / 2, nav_height=NAV_H)
    _ground_and_water(L)
    _shed_shell(L)
    _stair_tower(L)
    _roof(L)
    _mezzanine(L)
    _shed_floor(L)
    _gantry_crane(L)
    _rail_siding(L)
    _container_stacks(L)
    _truck_yard(L)
    _nw_yard(L)
    _west_road(L)
    _quay(L)
    _gameplay(L)
    # review additions, appended so every earlier world box keeps its index in the .gmb
    _east_stair(L)
    _boundary(L)
    return L


# ----------------------------------------------------------------------------------- ground + water
def _ground_and_water(L):
    W(L, "ground", [-62.0, -1.0, -40.2], [56.2, 0.0, 54.0], C["asphalt"], "bedrock")
    W(L, "ground_ne", [56.2, -1.0, 26.0], [62.0, 0.0, 54.0], C["asphalt"], "bedrock")
    # the quay coping: a 0.5 m fender beam along the water (the C++ capsule cannot step it; it sits
    # between nav cell centres so its top is never a nav island)
    W(L, "quay_coping_s", [-62.0, 0.0, -40.2], [56.2, 0.5, -39.8], C["slab"], "concrete")
    W(L, "quay_coping_e", [55.8, 0.0, -39.8], [56.2, 0.5, 26.0], C["slab"], "concrete")
    for k in range(int((56.2 + 62.0) / 2.0)):
        x = -62.0 + k * 2.0
        S(L, [x, 0.5, -40.2], [x + 1.0, 0.51, -39.8], C["yellow"], "concrete", "coping_paint")
    # water (studio): a dark sheet 1.4 m down, the quay wall faces and tyre fenders
    S(L, [-62.0, -1.4, -54.0], [62.0, -1.36, -40.2], C["water"], "glass", "water")
    S(L, [56.2, -1.4, -40.2], [62.0, -1.36, 26.0], C["water"], "glass", "water")
    S(L, [-62.0, -3.2, -40.45], [56.2, 0.0, -40.2], C["quay_face"], "concrete", "quay_face")
    S(L, [56.2, -3.2, -40.45], [56.45, 0.0, 26.0], C["quay_face"], "concrete", "quay_face")
    for k in range(int(118.0 / 6.0)):
        x = -59.0 + k * 6.0
        S(L, [x - 0.45, -1.2, -40.75], [x + 0.45, -0.3, -40.45], C["rubber"], "drywall", "fender")
    for k in range(int(66.0 / 6.0)):
        z = -37.0 + k * 6.0
        S(L, [56.45, -1.2, z - 0.45], [56.75, -0.3, z + 0.45], C["rubber"], "drywall", "fender")
    # surfaces: concrete quay apron, asphalt yards, wet patches
    S(L, [-62.0, 0.0, -39.8], [55.8, 0.006, -22.15], C["apron"], "concrete", "apron")
    S(L, [-7.85, 0.0, -22.15], [55.8, 0.006, -16.0], C["apron_d"], "concrete", "apron")
    rng = Rng("m3-puddles")
    for k in range(34):
        x = -58 + rng.r() * 112
        z = -38 + rng.r() * 86
        w, d = 1.0 + rng.r() * 3.5, 0.8 + rng.r() * 2.5
        S(L, [x, 0.007, z], [x + w, 0.009, z + d], C["asphalt_w"], "glass", "puddle")
    # painted quay lines: the safety line 2 m off the edge and the crane rail lane
    S(L, [-62.0, 0.007, -38.0], [55.8, 0.01, -37.85], C["yellow"], "concrete", "line")
    S(L, [53.8, 0.007, -38.0], [53.95, 0.01, 24.0], C["yellow"], "concrete", "line")


# ----------------------------------------------------------------------------------------- the shed
def _shed_shell(L):
    t = WT
    # south wall: four dock doors (3.6 x 4.5 m roller doors)
    L.wall_x("wh_s", WX0 - t / 2, WX1 + t / 2, WZ0, t, 0.0, EAVE, [(a, b, 0.0, 4.5) for a, b in DOCKS],
             mat="steel", color=C["clad"])
    # the dock shutter: the westmost door, open until the Grid lockdown drops it
    W(L, "dock_shutter", [DOCKS[0][0], 0.0, WZ0 - 0.12], [DOCKS[0][1], 4.5, WZ0 + 0.12], [0.46, 0.44, 0.40], "steel")
    for k, (a, b) in enumerate(DOCKS[1:], start=2):
        W(L, f"dock_door_{k}", [a, 0.0, WZ0 - 0.12], [b, 4.5, WZ0 + 0.12], [0.44, 0.46, 0.48], "steel")
    # north wall: the bay 1 personnel door pair (a 12 ga breach) and the rail door (shut)
    L.wall_x("wh_n", WX0 - t / 2, WX1 + t / 2, WZ1, t, 0.0, EAVE, [(-46.6, -45.0, 0.0, 2.4), (-20.0, -16.0, 0.0, 4.5)],
             mat="steel", color=C["clad"])
    L.member("north_door", [-46.6, 0.0, WZ1 - 0.12], [-45.0, 2.4, WZ1 + 0.12], hp=500, graph="north_door",
             mat="steel", flags=["solid", "destructible", "sound_portal"], color=[0.30, 0.34, 0.36], hp_studio=260.0)
    W(L, "rail_door", [-20.0, 0.0, WZ1 - 0.12], [-16.0, 4.5, WZ1 + 0.12], [0.44, 0.46, 0.48], "steel")
    # west wall (blind) and east wall: the open roller door, a shut one, a personnel door
    L.wall_z("wh_w", WZ0 + t / 2, WZ1 - t / 2, WX0, t, 0.0, EAVE, mat="steel", color=C["clad"])
    L.wall_z("wh_e", WZ0 + t / 2, WZ1 - t / 2, WX1, t, 0.0, EAVE,
             [(-14.0, -10.0, 0.0, 4.5), (-2.0, 2.0, 0.0, 4.5), (6.0, 7.2, 0.0, 2.4)], mat="steel", color=C["clad"])
    W(L, "east_door_2", [WX1 - 0.12, 0.0, -2.0], [WX1 + 0.12, 4.5, 2.0], [0.44, 0.46, 0.48], "steel")
    W(L, "east_pdoor", [WX1 - 0.06, 0.0, 6.0], [WX1 + 0.06, 2.4, 7.2], [0.30, 0.34, 0.36], "steel")

    # ---- studio dressing: plinth, corrugated cladding, clerestory glazing, doors, signage ----
    o = t / 2
    for axis, n, c, a0, a1 in (("x", -1, WZ0 - o, WX0 - o, WX1 + o), ("x", 1, WZ1 + o, WX0 - o, WX1 + o),
                               ("z", -1, WX0 - o, WZ0 - o, WZ1 + o), ("z", 1, WX1 + o, WZ0 - o, WZ1 + o)):
        face(L, axis, n, c, a0, a1, 0.0, 1.2, 0.0, 0.06, C["plinth"], "concrete", "plinth")
        ribs(L, axis, n, c, a0, a1, 1.2, EAVE, C["clad_d"], every=0.9)
        face(L, axis, n, c, a0, a1, EAVE - 0.4, EAVE, 0.0, 0.12, C["steel_dk"], "steel", "gutter")
        # clerestory: a band of wired glass high up
        face(L, axis, n, c, a0 + 1.0, a1 - 1.0, 7.4, 8.6, 0.0, 0.045, C["glass_off"], "glass", "clerestory")
        face(L, axis, -n, c, a0 + 1.0, a1 - 1.0, 7.4, 8.6, t - 0.01, t + 0.02, C["glass_off"], "glass", "clerestory")
        # rust streaks under the gutter
        rng = Rng(f"rust{axis}{n}")
        for k in range(9):
            a = a0 + 2 + rng.r() * (a1 - a0 - 4)
            face(L, axis, n, c, a, a + 0.3 + rng.r() * 0.6, 4.0 + rng.r() * 3, EAVE - 0.4, 0.035, 0.045,
                 C["clad_rust"], "steel", "streak")
    for k, (a, b) in enumerate(DOCKS):
        roller_door(L, "x", -1, WZ0 - o, a, b, 4.5, raised=4.3 if k == 0 else (CROUCH_GAP if k == 2 else 0.0),
                    prefix=f"dock{k}")
        for bx in (a - 0.6, b + 0.2):                                   # dock bumpers
            face(L, "x", -1, WZ0 - o, bx, bx + 0.4, 0.6, 1.4, 0.06, 0.32, C["rubber"], "drywall", "bumper", solid=True)
        face(L, "x", -1, WZ0 - o, a - 0.15, b + 0.15, 0.0, 0.012, 0.0, 2.6, C["yellow"], "concrete", "dock_hatch")
    roller_door(L, "z", 1, WX1 + o, -14.0, -10.0, 4.5, raised=4.3, prefix="east_door")
    roller_door(L, "z", 1, WX1 + o, -2.0, 2.0, 4.5, prefix="east_door2")
    roller_door(L, "x", 1, WZ1 + o, -20.0, -16.0, 4.5, raised=CROUCH_GAP, prefix="rail_door")
    # dock door 3 and the rail door hang jammed CROUCH_GAP off the floor in the browser (studio
    # `remove` drops their C++ leaves, which stay shut): the raised leaf is a studio box, so the gap
    # is a real crouch (studio crouch height 1.15 m) and the door reads as a door, not a ghost
    for x0, x1, z in ((DOCKS[2][0], DOCKS[2][1], WZ0), (-20.0, -16.0, WZ1)):
        S(L, [x0, CROUCH_GAP, z - 0.12], [x1, 4.5, z + 0.12], [0.44, 0.46, 0.48], "steel", "jammed_leaf", solid=True)
        S(L, [x0, CROUCH_GAP - 0.08, z - 0.13], [x1, CROUCH_GAP, z + 0.13], C["rubber"], "drywall", "leaf_seal")
    # signage: the shed number in a lit sign over the quay and the yard (amber backlit panels)
    L.box(None, [-31.5, 8.9, WZ0 - 0.32], [-24.5, 9.9, WZ0 - 0.2], "glass", ("light",), [0.85, 0.55, 0.20],
          studio=True, prefix="sign_shed3")
    L.box(None, [WX1 + 0.2, 8.9, -7.5], [WX1 + 0.32, 9.9, -1.5], "glass", ("light",), [0.85, 0.55, 0.20],
          studio=True, prefix="sign_shed3")
    # interior: portal-frame columns along the long walls, the slab, floor markings
    for x in (-40.0, -32.0, -24.0, -16.0):
        for z in (WZ0 + o, WZ1 - o - 0.5):
            S(L, [x - 0.25, 0, z], [x + 0.25, EAVE - 0.6, z + 0.5], C["steel_dk"], "steel", "column", solid=True)
    S(L, [WX0 + o, 0.0, WZ0 + o], [WX1 - o, 0.006, WZ1 - o], C["floor"], "concrete", "shed_floor")
    for z in (-17.4, -4.1):                                             # aisle lines
        S(L, [WX0 + 3.8, 0.007, z - 0.06], [WX1 - 1.0, 0.01, z + 0.06], C["yellow"], "concrete", "aisle_line")
    for x in (-44.1, -24.7):
        S(L, [x - 0.06, 0.007, -21.5], [x + 0.06, 0.01, 1.8], C["yellow"], "concrete", "aisle_line")
    # outside lights over the doors (the dock shutter's lamp is dead: the dark way out)
    for k, (a, b) in enumerate(DOCKS):
        if k == 0:
            S(L, [(a + b) / 2 - 0.3, 5.2, WZ0 - 0.45], [(a + b) / 2 + 0.3, 5.4, WZ0 - 0.15], [0.20, 0.20, 0.18],
              "glass", "dead_lamp")
            continue
        lamp(L, None, (a + b) / 2, 5.4, WZ0 - 0.35, "light_sodium", 0.6, 0.3)
    lamp(L, "lamp_east_door", WX1 + 0.35, 5.4, -12.0, "light_sodium", 0.3, 0.6)
    lamp(L, "lamp_rail_door", -18.0, 5.4, WZ1 + 0.35, "light_sodium", 0.6, 0.3)


def _stair_tower(L):
    """The scissor fire stair on the north facade: four 15-riser flights (0.18 / 0.28) to the roof,
    landings at both ends, a steel divider between the lanes and a mesh-clad cage (studio)."""
    zi0, zi1 = WZ1 + WT / 2, 13.45           # lane B (inner, flights 2 and 4)
    zo0, zo1 = 13.55, 14.85                  # lane A (outer, flights 1 and 3)
    xw0, xw1, xe0, xe1 = -41.7, -40.4, -36.2, -34.9
    flight(L, "fs_f1", "+x", xw1, zo0, zo1, 0.0, 2.7, 15, 0.28)
    flight(L, "fs_f2", "-x", xe0, zi0, zi1, 2.7, 5.4, 15, 0.28)
    flight(L, "fs_f3", "+x", xw1, zo0, zo1, 5.4, 8.1, 15, 0.28)
    flight(L, "fs_f4", "-x", xe0, zi0, zi1, 8.1, ROOF, 15, 0.28)
    W(L, "fs_land_1", [xe0, 2.2, zi0], [xe1, 2.7, zo1], C["steel_dk"], "steel")
    W(L, "fs_land_2", [xw0, 4.9, zi0], [xw1, 5.4, zo1], C["steel_dk"], "steel")
    W(L, "fs_land_3", [xe0, 7.6, zi0], [xe1, 8.1, zo1], C["steel_dk"], "steel")
    W(L, "fs_land_4", [xw0, ROOF - 0.5, zi0], [xw1, ROOF, zo1], C["steel_dk"], "steel")
    W(L, "fs_divider", [xw1, 0.0, zi1], [xe0, ROOF + 1.0, zo0], C["steel_dk"], "steel")
    # the cage: mesh screens (see-through), open at the foot of lane A
    rail_panel(L, [xw1, 0.0, zo1], [xe1, ROOF + 1.1, zo1 + 0.05])
    rail_panel(L, [xw0, 2.4, zo1], [xw1, ROOF + 1.1, zo1 + 0.05])
    rail_panel(L, [xw0 - 0.05, 2.4, zi0], [xw0, ROOF + 1.1, zo1])
    rail_panel(L, [xe1, 0.0, zi0], [xe1 + 0.05, ROOF + 1.1, zo1])
    rail_panel(L, [xw0 - 0.05, 0.0, zi0], [xw0, 2.4, zi1])          # lane B's foot is caged off
    for k, y in enumerate((2.7, 5.4, 8.1, ROOF)):                   # landing edge trims
        S(L, [xw0, y - 0.55, zo1 + 0.05], [xe1, y - 0.5, zo1 + 0.1], C["steel"], "steel", "fs_trim")
    S(L, [xw0 - 0.2, 0.0, zo1 + 0.3], [xw0 + 0.6, 0.012, zo1 + 1.5], C["yellow"], "concrete", "fs_mark")
    lamp(L, None, -38.5, ROOF + 1.6, zo1 + 0.15, [1.0, 0.18, 0.10], 0.18, 0.12, 0.18, world=False)


def _roof(L):
    L.slab("roof", WX0 - WT / 2, WX1 + WT / 2, WZ0 - WT / 2, WZ1 + WT / 2, EAVE, ROOF, holes=[HATCH],
           color=C["roof"])
    # the bay 3 hatch lid - sealed unless the campaign holds Winters File 04 (gridc/C++ open entry_2)
    W(L, "entry_2", [HATCH[0], EAVE, HATCH[2]], [HATCH[1], ROOF, HATCH[3]], [0.34, 0.37, 0.38], "steel")
    # parapets (world: the roof is walked), the gap where the fire stair arrives
    o, p1 = WT / 2, ROOF + 1.0
    for x0, x1 in ((WX0 - o, -41.7), (-40.4, WX1 + o)):
        W(L, None, [x0, ROOF, WZ1 - o], [x1, p1, WZ1 + o], C["plinth"], "concrete", prefix="parapet")
    W(L, None, [WX0 - o, ROOF, WZ0 - o], [WX1 + o, p1, WZ0 + o], C["plinth"], "concrete", prefix="parapet")
    W(L, None, [WX0 - o, ROOF, WZ0 + o], [WX0 + o, p1, WZ1 - o], C["plinth"], "concrete", prefix="parapet")
    W(L, None, [WX1 - o, ROOF, WZ0 + o], [WX1 + o, p1, WZ1 - o], C["plinth"], "concrete", prefix="parapet")
    # studio: membrane finish, skylight strips glowing faintly, HVAC units, vents, the hatch upstand
    S(L, [WX0, ROOF, WZ0], [WX1, ROOF + 0.012, WZ1], [0.12, 0.12, 0.13], "concrete", "roof_felt")
    for x in (-44.0, -36.0, -20.0, -12.0):
        S(L, [x - 1.0, ROOF, -19.0], [x + 1.0, ROOF + 0.25, 6.0], [0.42, 0.55, 0.60], "glass", "skylight")
        for z in range(-18, 6, 3):
            S(L, [x - 1.05, ROOF + 0.25, z], [x + 1.05, ROOF + 0.3, z + 0.08], C["steel_dk"], "steel", "sky_bar")
    for k, (x, z) in enumerate(((-40.0, -8.0), (-32.0, -14.0), (-24.0, -6.0), (-16.0, -16.0), (-28.0, 2.0))):
        S(L, [x - 1.2, ROOF, z - 0.8], [x + 1.2, ROOF + 1.4, z + 0.8], [0.52, 0.53, 0.52], "steel", "hvac", solid=True)
        S(L, [x - 0.5, ROOF + 1.4, z - 0.5], [x + 0.5, ROOF + 1.5, z + 0.5], C["steel_dk"], "steel", "hvac_fan")
    for x, z in ((-46.0, -20.0), (-10.0, -20.0), (-34.0, 4.0), (-14.0, 8.0)):
        S(L, [x - 0.15, ROOF, z - 0.15], [x + 0.15, ROOF + 1.6, z + 0.15], C["steel"], "steel", "vent", solid=True)
    hx0, hx1, hz0, hz1 = HATCH
    for mn, mx in (([hx0 - 0.15, ROOF, hz0 - 0.15], [hx1 + 0.15, ROOF + 0.06, hz0]),
                   ([hx0 - 0.15, ROOF, hz1], [hx1 + 0.15, ROOF + 0.06, hz1 + 0.15]),
                   ([hx0 - 0.15, ROOF, hz0], [hx0, ROOF + 0.06, hz1])):
        S(L, mn, mx, C["yellow"], "steel", "hatch_kerb")
    # the lid, hinged open against the north parapet (it is a world box in the C++ world: entry_2)
    S(L, [hx0, ROOF + 0.06, hz1 + 0.15], [hx1, ROOF + 1.6, hz1 + 0.22], [0.34, 0.37, 0.38], "steel", "hatch_lid_open")
    # aircraft warning lights on the corners
    for x, z in ((WX0, WZ0), (WX1, WZ0), (WX0, WZ1), (WX1, WZ1)):
        lamp(L, None, x, ROOF + 1.25, z, [1.0, 0.16, 0.10], 0.16, 0.16, 0.16, world=False)


def _mezzanine(L):
    """The mezzanine: a steel deck on six columns (graph warehouse_frame), a glazed office block on it
    (DISPATCH, RADIO, MANAGER, RECORDS), its roof the loft under the bay 3 hatch, three stairs (the
    fourth, the east egress stair, is _east_stair)."""
    o = WT / 2
    posts = []
    names = ["mezz_post", "mezz_post_b", "mezz_post_c", "mezz_post_d", "mezz_post_e", "mezz_post_f"]
    for k, (x, z) in enumerate([(x, z) for x in (-42.0, -34.0, -26.0) for z in (2.6, 7.6)]):
        posts.append(L.member(names[k], [x - 0.2, 0.0, z - 0.2], [x + 0.2, DECK - 0.3, z + 0.2], hp=4000,
                              graph="warehouse_frame", mat="steel", color=C["rack_up"], hp_studio=1400.0))
        S(L, [x - 0.22, 0.0, z - 0.22], [x + 0.22, 1.2, z + 0.22], C["yellow"], "steel", "post_guard")
    L.member("mezz_deck", [WX0 + o, DECK - 0.3, 2.0], [-22.0, DECK, WZ1 - o], hp=12000, graph="warehouse_frame",
             mat="steel", supported_by=posts, color=C["steel_dk"], hp_studio=8000.0)
    # balustrades: solid steel plate 1.1 m (it hides a crouched Kira from the floor); the browser draws mesh
    W(L, "mezz_rail_s", [-46.0, DECK, 2.0], [-22.0, DECK + 1.1, 2.06], C["mesh"], "steel", seethrough=True)
    W(L, "mezz_rail_e", [-22.06, DECK, ESTAIR_FOOT - 22 * 0.28], [-22.0, DECK + 1.1, WZ1 - o], C["mesh"], "steel", seethrough=True)
    S(L, [WX0 + o, DECK, 2.0], [-22.0, DECK + 0.012, WZ1 - o], [0.26, 0.27, 0.28], "steel", "deck_plate")
    S(L, [-46.0, DECK - 0.3, 1.9], [-22.0, DECK + 0.1, 2.0], C["yellow"], "steel", "deck_edge")

    # office block walls on the deck
    t = 0.15
    pane = {"color": C["glass_off"]}
    ops = [(-43.4, -41.2, DECK + 0.95, DECK + 2.3, "glass"), (-40.6, -39.5, DECK, DECK + 2.2),        # RECORDS
           (-38.0, -35.4, DECK + 0.95, DECK + 2.3, "glass"), (-34.2, -33.1, DECK, DECK + 2.2),        # MANAGER
           (-31.6, -30.5, DECK, DECK + 2.2), (-30.1, -28.9, DECK + 0.95, DECK + 2.3, "glass"),        # RADIO
           (-27.4, -26.3, DECK, DECK + 2.2), (-26.0, -25.3, DECK + 0.95, DECK + 2.3, "glass")]        # DISPATCH
    L.wall_x("off_front", OFX0, OFX1, OFZ, t, DECK, LOFT - 0.2, ops, color=C["office"], glass=pane)
    for x in (OFX0, -38.5, -32.0, -28.5, OFX1):
        L.wall_z(f"off_wall_{abs(int(x * 10))}", OFZ + t / 2, WZ1 - o, x, t, DECK, LOFT - 0.2, color=C["office"])
    L.slab("loft", OFX0 - 0.1, OFX1 + 0.1, OFZ - 0.1, WZ1 - o, LOFT - 0.2, LOFT, color=C["slab"])
    W(L, "loft_rail_s", [OFX0 - 0.1, LOFT, OFZ - 0.1], [OFX1 + 0.1, LOFT + 1.1, OFZ - 0.04], C["mesh"], "steel",
      seethrough=True)
    W(L, "loft_rail_w", [OFX0 - 0.1, LOFT, OFZ - 0.04], [OFX0 - 0.04, LOFT + 1.1, WZ1 - o], C["mesh"], "steel",
      seethrough=True)
    W(L, "loft_rail_e", [OFX1 + 0.04, LOFT, OFZ - 0.04], [OFX1 + 0.1, LOFT + 1.1, 8.44], C["mesh"], "steel",
      seethrough=True)

    # stairs: hatch -> loft (bay 3), loft -> deck (east end), deck -> floor (west end, down the west wall)
    flight(L, "hatch_stair", "+x", HATCH[1] - 20 * 0.27, 9.6, 11.0, LOFT, ROOF, 20, 0.27)
    rail_panel(L, [HATCH[1] - 5.4, LOFT, 9.5], [HATCH[1], ROOF, 9.56])
    flight(L, "loft_stair", "+z", 3.4, -24.6, -23.2, DECK, LOFT, 18, 0.28)
    W(L, "loft_landing", [-25.0, LOFT - 0.5, 8.44], [-23.2, LOFT, WZ1 - o], C["steel_dk"], "steel")
    rail_panel(L, [-23.2, DECK, 3.4], [-23.14, LOFT + 1.1, WZ1 - o])
    flight(L, "main_stair", "+z", 2.0 - 22 * 0.28, -47.6, -46.2, 0.0, DECK, 22, 0.28)
    rail_panel(L, [-46.2, 0.9, 2.0 - 22 * 0.28], [-46.14, DECK + 1.1, 1.94])
    # ---- office interiors (studio) ----
    for x0, x1, col in ((OFX0, -38.5, C["carpet"]), (-38.5, -32.0, [0.24, 0.20, 0.18]), (-32.0, -28.5, C["carpet"]),
                        (-28.5, OFX1, C["carpet"])):
        S(L, [x0 + 0.08, DECK, OFZ + 0.08], [x1 - 0.08, DECK + 0.012, WZ1 - o], col, "drywall", "carpet")
        lamp(L, None, (x0 + x1) / 2, LOFT - 0.22, 8.2, "light_warm" if col != C["carpet"] else "light_cool", 1.2, 0.3)
    # RECORDS: archive shelving on the north and west walls, the office crate with File 06
    for k in range(4):
        S(L, [-43.7 + k * 1.3, DECK, 11.2], [-42.6 + k * 1.3, DECK + 2.2, 11.75], C["file_cab"], "steel", "shelf", solid=True)
    S(L, [-43.85, DECK, 5.0], [-43.3, DECK + 2.2, 8.0], C["file_cab"], "steel", "shelf", solid=True)
    S(L, [-41.9, DECK, 9.3], [-41.1, DECK + 0.55, 10.1], C["crate"], "steel", "office_crate", solid=True)
    S(L, [-41.9, DECK + 0.55, 9.3], [-41.1, DECK + 0.6, 10.1], C["steel_dk"], "steel", "crate_lid")
    S(L, [-40.6, DECK, 6.6], [-39.0, DECK + 0.76, 7.4], C["desk"], "drywall", "desk", solid=True)
    # MANAGER: desk, safe, sofa, a map of the pier on the wall
    S(L, [-36.6, DECK, 8.6], [-34.4, DECK + 0.76, 9.6], C["desk"], "drywall", "desk", solid=True)
    S(L, [-33.0, DECK, 10.8], [-32.25, DECK + 1.2, 11.7], [0.24, 0.26, 0.24], "steel", "safe", solid=True)
    S(L, [-38.3, DECK, 5.2], [-37.5, DECK + 0.8, 7.6], [0.30, 0.18, 0.14], "drywall", "sofa", solid=True)
    S(L, [-37.5, DECK + 1.2, WZ1 - o - 0.03], [-33.5, DECK + 2.4, WZ1 - o], [0.62, 0.66, 0.60], "drywall", "map")
    # RADIO: the set on its bench, a rack of handsets
    S(L, [-31.8, DECK, 10.9], [-28.7, DECK + 0.8, 11.7], C["desk"], "drywall", "bench", solid=True)
    S(L, [-31.4, DECK + 0.8, 11.1], [-30.2, DECK + 1.3, 11.6], [0.14, 0.15, 0.14], "steel", "radio_set")
    L.box(None, [-30.9, DECK + 1.3, 11.3], [-30.7, DECK + 1.36, 11.35], "glass", ("light",), [1.0, 0.25, 0.1],
          studio=True, prefix="radio_led")
    # DISPATCH: desk, filing cabinets, the office crate with File 07
    S(L, [-28.3, DECK, 5.0], [-27.6, DECK + 1.3, 7.0], C["file_cab"], "steel", "cabinet", solid=True)
    S(L, [-27.9, DECK, 10.6], [-25.4, DECK + 0.76, 11.6], C["desk"], "drywall", "desk", solid=True)
    S(L, [-26.0, DECK, 8.4], [-25.2, DECK + 0.55, 9.2], C["crate"], "steel", "office_crate", solid=True)
    # deck west storage, under-deck storage
    for k in range(3):
        S(L, [-47.6, DECK, 6.0 + k * 1.6], [-46.4, DECK + 1.2, 7.2 + k * 1.6], C["goods"], "drywall", "deck_goods", solid=True)
    W(L, "underdeck_shelf", [-44.0, 0.0, 11.05], [-27.0, 2.8, WZ1 - o], C["rack_up"], "steel", ("solid", "cover"))
    for k in range(4):
        S(L, [-43.5 + k * 4.2, 0.15, 11.15], [-40.3 + k * 4.2, 2.6, 11.8], C["goods"], "drywall", "shelf_goods")
    lamp(L, None, -38.0, DECK - 0.32, 6.0, "light_cool", 1.2, 0.3)
    lamp(L, None, -30.0, DECK - 0.32, 6.0, "light_cool", 1.2, 0.3, world=False)
    # the loft: Delta's stash under tarps at the west end, junk, a work lamp at the hatch
    for k, (x, z) in enumerate(((-42.5, 6.0), (-40.5, 6.2), (-42.6, 9.0), (-38.6, 6.0), (-36.8, 10.4))):
        S(L, [x - 0.6, LOFT, z - 0.5], [x + 0.6, LOFT + 1.0, z + 0.5], [0.20, 0.24, 0.20], "drywall", "stash", solid=True)
        S(L, [x - 0.65, LOFT + 1.0, z - 0.55], [x + 0.65, LOFT + 1.06, z + 0.55], [0.16, 0.22, 0.30], "drywall", "tarp")
    lamp(L, None, -29.5, LOFT + 2.4, 8.0, "light_warm", 0.25, 0.25, world=False)


def _east_stair(L):
    """The east egress stair (a mezzanine needs two ways down): from the staging floor by the rail door
    up along the deck's east edge to a landing at the east end of the office walkway - Kira's other way
    between the floor and the offices. (Built after the gameplay so the earlier world boxes keep their
    order in the .gmb.)"""
    ex0, ex1, top = -21.9, -20.5, ESTAIR_FOOT - 22 * 0.28
    flight(L, "east_stair", "-z", ESTAIR_FOOT, ex0, ex1, 0.0, DECK, 22, 0.28)
    W(L, "east_landing", [-22.0, DECK - 0.5, 2.0], [ex1 + 0.1, DECK, top], C["steel_dk"], "steel")
    rail_panel(L, [ex1, 0.9, top], [ex1 + 0.06, DECK + 1.1, ESTAIR_FOOT])
    rail_panel(L, [ex1 + 0.1, DECK, 2.0], [ex1 + 0.16, DECK + 1.1, top])
    rail_panel(L, [-22.0, DECK, 1.94], [ex1 + 0.16, DECK + 1.1, 2.0])
    S(L, [ex1 - 0.02, DECK + 1.04, top], [ex1 + 0.08, DECK + 1.1, ESTAIR_FOOT], C["yellow"], "steel", "handrail")
    S(L, [-22.0, DECK - 0.3, 1.9], [ex1 + 0.16, DECK + 0.1, 2.0], C["yellow"], "steel", "deck_edge")
    S(L, [ex0 - 0.3, 0.0, ESTAIR_FOOT], [ex1 + 0.3, 0.012, ESTAIR_FOOT + 1.2], C["yellow"], "concrete", "stair_mark")


def _shed_floor(L):
    """Pallet racking (4 double rows, N-S, 7.2 m, a cross gap), the staging area, wh lighting."""
    rows = [(-44.0, -41.6), (-38.4, -36.0), (-32.8, -30.4), (-27.2, -24.8)]
    segs = [(-17.5, -11.6), (-10.0, -4.0)]
    rng = Rng("m3-racks")
    for i, (x0, x1) in enumerate(rows):
        for j, (z0, z1) in enumerate(segs):
            W(L, f"rack_{i}{j}", [x0 + 0.06, 0.0, z0 + 0.06], [x1 - 0.06, 7.2, z1 - 0.06], C["goods"], "drywall",
              ("solid", "cover"))
            for x in (x0, x1 - 0.1):                                   # upright frames on both faces
                nb = int(round((z1 - z0) / 2.7))
                for k in range(nb + 1):
                    z = z0 + (z1 - z0) * k / nb
                    S(L, [x, 0.0, z - 0.05], [x + 0.1, 7.3, z + 0.05], C["rack_up"], "steel", "upright")
                for y in (1.6, 3.4, 5.2, 7.0):                         # beams + pallet bases + loads
                    S(L, [x - 0.01, y - 0.14, z0], [x + 0.11, y, z1], C["rack_beam"], "steel", "beam")
                    S(L, [x - 0.02, y, z0 + 0.1], [x + 0.12, y + 0.14, z1 - 0.1], C["pallet"], "drywall", "pallet")
                    for k in range(nb):
                        za = z0 + (z1 - z0) * k / nb + 0.15
                        zb = z0 + (z1 - z0) * (k + 1) / nb - 0.15
                        col = rng.pick([C["goods"], C["wrap"], [0.30, 0.34, 0.40], C["goods"], [0.60, 0.56, 0.46]])
                        hh = 0.9 + rng.r() * 0.7
                        S(L, [x - 0.03, y + 0.14, za], [x + 0.13, min(y + 0.14 + hh, y + 1.65), zb], col, "drywall",
                          "load")
            S(L, [x0 - 0.15, 0.0, z0 - 0.4], [x1 + 0.15, 0.4, z0 - 0.25], C["yellow"], "steel", "rack_guard", solid=True)
            S(L, [x0 - 0.15, 0.0, z1 + 0.25], [x1 + 0.15, 0.4, z1 + 0.4], C["yellow"], "steel", "rack_guard", solid=True)
    # staging area: pallet towers (C++ cover, 2.7 m), low pallets, drums, a forklift (studio)
    for k, (x, z) in enumerate(((-20.0, -15.0), (-14.5, -1.5), (-19.5, -8.5), (-11.0, 7.5))):
        W(L, f"stage_stack_{k}", [x - 0.6, 0.0, z - 0.6], [x + 0.6, 2.7, z + 0.6], C["wrap"], "drywall",
          ("solid", "cover"))
        S(L, [x - 0.62, 0.0, z - 0.62], [x + 0.62, 0.14, z + 0.62], C["pallet"], "drywall", "pallet_base")
    for k, (x, z) in enumerate(((-22.0, -12.0), (-16.0, -12.5), (-13.0, -16.5), (-22.5, -2.5), (-18.0, 4.0))):
        S(L, [x - 0.6, 0.0, z - 0.5], [x + 0.6, 1.1, z + 0.5], C["goods"], "drywall", "low_pallet", solid=True)
    for k in range(5):                                                  # clear of wh_radio's beat at z -19.5
        x = -10.4 + (k % 3) * 0.62
        z = -20.9 + (k // 3) * 0.62
        S(L, [x - 0.29, 0.0, z - 0.29], [x + 0.29, 0.9, z + 0.29], [0.18, 0.26, 0.42], "steel", "drum", solid=True)
    # forklift parked by the stacks
    fx, fz = -16.5, -6.0
    S(L, [fx - 0.6, 0.0, fz - 1.2], [fx + 0.6, 1.3, fz + 1.0], C["yellow"], "steel", "forklift", solid=True)
    S(L, [fx - 0.55, 1.3, fz - 0.8], [fx + 0.55, 2.2, fz + 0.7], C["steel_dk"], "steel", "forklift_cage")
    S(L, [fx - 0.45, 0.0, fz + 1.0], [fx + 0.45, 2.4, fz + 1.1], C["steel_dk"], "steel", "forklift_mast")
    S(L, [fx - 0.45, 0.05, fz + 1.1], [fx + 0.45, 0.1, fz + 2.2], C["steel_dk"], "steel", "forklift_tines")
    # high-bay lights under the trusses: the staging area and the middle aisles lit, the west aisle dark
    for x, z in ((-34.4, -14.0), (-29.0, -7.0), (-20.0, -16.0), (-20.0, -4.0), (-12.0, -16.0), (-12.0, -4.0),
                 (-14.0, 6.0), (-36.0, -1.0)):
        lamp(L, None, x, 9.4, z, "light_cool", 0.9, 0.9, 0.18)
    for x, z in ((-46.0, -12.0), (-40.0, -19.5)):
        S(L, [x - 0.45, 9.25, z - 0.45], [x + 0.45, 9.4, z + 0.45], [0.18, 0.18, 0.17], "glass", "dead_highbay")
    # roof trusses (studio): a bottom chord on each portal frame, purlins
    for x in (-40.0, -32.0, -24.0, -16.0):
        S(L, [x - 0.15, 9.4, WZ0], [x + 0.15, 9.65, WZ1], C["steel_dk"], "steel", "truss")
        for k in range(8):
            z = WZ0 + 2 + k * 4.0
            S(L, [x - 0.06, 9.65, z - 0.06], [x + 0.06, EAVE, z + 0.06], C["steel_dk"], "steel", "truss_post")
    for z in range(-20, 12, 4):
        S(L, [WX0, EAVE - 0.25, z - 0.08], [WX1, EAVE, z + 0.08], C["steel_dk"], "steel", "purlin")


def _gantry_crane(L):
    """The overhead travelling crane, parked over the dock aisle inside the dock shutter with a 20 ft
    container still on the hook. The runway, bridge and trolley are studio dressing; the worn sling
    and the container are a C++ structural graph (gantry_crane): one suppressed round through the
    sling and the box comes down across the aisle behind Kira (in the studio it lands as cover)."""
    for z0, z1 in ((WZ0 + 0.2, WZ0 + 0.8), (WZ1 - 0.8, WZ1 - 0.2)):
        S(L, [WX0 + 0.2, 8.5, z0], [WX1 - 0.2, 9.0, z1], C["steel_dk"], "steel", "runway")
        for x in range(-46, -8, 4):                                     # runway brackets on the columns
            S(L, [x - 0.15, 7.6, z0], [x + 0.15, 8.5, z1], C["steel_dk"], "steel", "runway_bracket")
    gx, hz = CRANE_X, CRANE_Z
    S(L, [gx - 0.6, 9.0, WZ0 + 0.2], [gx + 0.6, 9.9, WZ1 - 0.2], C["crane"], "steel", "girder")
    S(L, [gx - 0.62, 9.3, WZ0 + 0.2], [gx + 0.62, 9.42, WZ1 - 0.2], [0.10, 0.10, 0.10], "steel", "girder_band")
    for z in (WZ0 + 0.2, WZ1 - 1.4):
        S(L, [gx - 1.4, 8.7, z], [gx + 1.4, 9.6, z + 1.2], C["crane"], "steel", "end_truck")
    S(L, [gx - 1.0, 8.4, hz - 1.0], [gx + 1.0, 9.0, hz + 1.0], C["steel_dk"], "steel", "trolley")
    S(L, [gx - 0.5, 8.4, hz - 0.5], [gx + 0.5, 8.45, hz + 0.5], [0.16, 0.16, 0.16], "steel", "hoist_drum")
    # the worn sling (C++ member: one 9 mm round) and the load it carries
    sling = L.member("crane_sling", [gx - 0.15, 6.0, hz - 0.15], [gx + 0.15, 8.4, hz + 0.15], hp=300,
                     graph="gantry_crane", mat="steel", flags=["solid", "destructible", "structural"],
                     color=[0.20, 0.19, 0.17], hp_studio=40.0)
    lx0, lx1, lz0, lz1, ly0 = gx - 3.03, gx + 3.03, hz - 1.22, hz + 1.22, 2.8
    L.member("crane_load", [lx0, ly0, lz0], [lx1, ly0 + 2.59, lz1], hp=6000, graph="gantry_crane", mat="steel",
             flags=["solid", "destructible", "structural"], supported_by=[sling], color=CTR[2], hp_studio=900.0)
    S(L, [lx0 + 0.1, ly0 + 2.59, lz0 + 0.1], [lx1 - 0.1, ly0 + 2.75, lz1 - 0.1], C["steel_dk"], "steel", "spreader",
      falls_with="crane_load")
    for cx, cz in ((lx0 + 0.3, lz0 + 0.3), (lx1 - 0.3, lz0 + 0.3), (lx0 + 0.3, lz1 - 0.3), (lx1 - 0.3, lz1 - 0.3)):
        x0, x1 = sorted((cx, gx + (cx - gx) * 0.08))
        z0, z1 = sorted((cz, hz + (cz - hz) * 0.08))
        S(L, [x0 - 0.02, ly0 + 2.75, z0 - 0.02], [x1 + 0.02, 5.85, z1 + 0.02], C["steel_dk"], "steel", "sling_leg",
          falls_with="crane_load")
    S(L, [gx - 0.25, 5.8, hz - 0.25], [gx + 0.25, 6.1, hz + 0.25], C["crane"], "steel", "hook_block",
      falls_with="crane_sling")
    for k in range(4):                                                  # door bars on the load
        bz = lz0 + 0.35 + k * 0.58
        S(L, [lx1, ly0 + 0.12, bz - 0.025], [lx1 + 0.03, ly0 + 2.47, bz + 0.025], [0.42, 0.22, 0.06], "steel",
          "ctr_bar", falls_with="crane_load")
    # the pendant control hanging off the trolley and the hazard paint under the load
    S(L, [gx + 0.8, 1.4, hz + 0.6], [gx + 0.95, 1.7, hz + 0.75], C["yellow"], "steel", "pendant")
    S(L, [gx + 0.86, 1.7, hz + 0.66], [gx + 0.89, 8.4, hz + 0.69], C["steel_dk"], "steel", "pendant_cable")
    S(L, [lx0, 0.006, lz0], [lx1, 0.009, lz1], C["yellow"], "concrete", "load_zone")


# ------------------------------------------------------------------------------------ the rail siding
def _rail_siding(L):
    for zc in (18.5, 23.5):
        for dz in (-0.72, 0.72):
            S(L, [-62.0, 0.0, zc + dz - 0.04], [-10.0, 0.16, zc + dz + 0.04], C["rail"], "steel", "rail")
        S(L, [-62.0, 0.0, zc - 1.4], [-10.0, 0.004, zc + 1.4], [0.16, 0.15, 0.14], "concrete", "ballast")
        for k in range(0, 52, 2):
            x = -61.5 + k
            S(L, [x - 0.12, 0.004, zc - 1.25], [x + 0.12, 0.08, zc + 1.25], C["sleeper"], "drywall", "sleeper")
        S(L, [-11.0, 0.0, zc - 1.2], [-10.0, 1.0, zc + 1.2], C["hazard"], "steel", "buffer_stop", solid=True)
    # boxcars on track 1 (bodies are world boxes 1.15..4.3 m: cover and sight lines, never nav islands)
    for k, (x0, x1) in enumerate(((-51.0, -36.0), (-35.0, -20.0))):
        W(L, f"boxcar_{k}", [x0, 1.15, 17.0], [x1, 4.3, 20.0], C["boxcar"], "steel", ("solid", "cover"))
        for bx in (x0 + 1.2, x1 - 3.2):
            S(L, [bx, 0.15, 17.25], [bx + 2.0, 1.15, 19.75], C["steel_dk"], "steel", "bogie", solid=True)
        mid = (x0 + x1) / 2
        for z in (16.97, 20.0):
            S(L, [mid - 1.6, 1.3, z], [mid + 1.6, 4.0, z + 0.03], [0.28, 0.15, 0.10], "steel", "boxcar_door")
        S(L, [x0 + 0.3, 4.3, 18.2], [x1 - 0.3, 4.36, 18.8], C["steel_dk"], "steel", "roofwalk")
        for x in (x0 - 0.4, x1):
            S(L, [x, 0.9, 18.3], [x + 0.4, 1.2, 18.7], C["steel_dk"], "steel", "coupler")
    # track 2: a flatcar with two 20 ft containers and a tank car
    W(L, "flatcar", [-46.0, 1.0, 22.2], [-31.0, 1.3, 24.8], C["steel_dk"], "steel")
    W(L, "flatcar_load", [-45.6, 1.3, 22.28], [-31.4, 3.89, 24.72], CTR[0], "steel", ("solid", "cover"))
    S(L, [-38.55, 1.3, 22.2], [-38.45, 3.89, 24.8], C["steel_dk"], "steel", "ctr_split")
    for bx in (-45.0, -34.0):
        S(L, [bx, 0.15, 22.4], [bx + 2.0, 1.0, 24.6], C["steel_dk"], "steel", "bogie", solid=True)
    W(L, "tank_car", [-28.0, 1.1, 22.3], [-14.0, 4.1, 24.7], C["tank_car"], "steel", ("solid", "cover"))
    S(L, [-28.2, 1.4, 22.0], [-13.8, 3.8, 25.0], C["tank_car"], "steel", "tank_round")
    S(L, [-21.6, 4.1, 23.0], [-20.4, 4.5, 24.0], C["steel_dk"], "steel", "tank_dome")
    for bx in (-27.0, -17.0):
        S(L, [bx, 0.15, 22.5], [bx + 2.0, 1.1, 24.5], C["steel_dk"], "steel", "bogie", solid=True)
    # the walkway along the shed's north wall: dark, a few drums and a skip for cover
    for k, x in enumerate((-30.0, -27.6)):
        S(L, [x - 0.3, 0.0, 15.6], [x + 0.3, 0.9, 16.2], [0.22, 0.30, 0.20], "steel", "drum", solid=True)
    S(L, [-14.0, 0.0, 13.0], [-11.0, 1.4, 14.8], [0.18, 0.30, 0.22], "steel", "skip", solid=True)


# --------------------------------------------------------------------------------- container stacks
STACKS = [
    # (x0, z0, along_x, length, rows, tiers list per row)  rows go +z with 2.5 m pitch
    (-1.0, 9.6, True, 12.19, [3, 2, 2, 1]),         # A north
    (12.2, 9.6, True, 12.19, [2, 3, 3, 2]),         # B north (a 1.0 m alley between A and B)
    (33.4, 9.6, True, 12.19, [1, 2, 3, 3]),         # C north
    (-1.0, -6.6, True, 12.19, [2, 2, 3, 2]),        # A middle
    (12.2, -6.6, True, 12.19, [3, 3, 1, 2]),        # B middle
    (33.4, -6.6, True, 12.19, [2, 1, 2, 3]),        # C middle
    (-1.0, -23.6, True, 12.19, [1, 2, 2, 3, 2]),    # A south (on the apron's east end)
    (12.2, -23.6, True, 12.19, [2, 3, 2, 2, 1]),    # B south
    (33.4, -23.6, True, 12.19, [3, 2, 1, 2, 2]),    # C south
]


def _container_stacks(L):
    rng = Rng("m3-stacks")
    for (x0, z0, ax, ln, tiers) in STACKS:
        for r, n in enumerate(tiers):
            z = z0 + r * 2.5
            container(L, rng, x0, z, ax, ln, n)
    # 20 ft boxes along the east quay edge and the gate road (singles and pairs)
    for k, (x, z, n) in enumerate(((47.0, 9.6, 2), (47.0, 12.1, 1), (47.0, -6.6, 1), (47.0, -4.1, 2),
                                   (47.0, -23.6, 2), (47.0, -21.1, 3))):
        container(L, rng, x, z, True, 6.06, n)
    # a reefer stack with lit status panels by the gate road
    for k in range(3):
        L.box(None, [33.3, 1.0 + k * 0.3, 10.2 + k * 2.5], [33.38, 1.12 + k * 0.3, 10.5 + k * 2.5], "glass",
              ("light",), [0.30, 0.90, 0.40], studio=True, prefix="reefer_led")
    # lane lights at the stack corners (deep shadow in the alleys between)
    for x, z in ((25.0, 6.0), (25.0, -10.0), (33.0, -10.0), (-2.0, 6.0), (11.7, -9.0)):
        lamp_post(L, f"stack_lamp_{abs(int(x))}_{abs(int(z))}", x, z, h=9.0, arm=(0.0, 0.0))
    # lane markings
    for x in (26.0, 32.0):
        S(L, [x - 0.06, 0.007, -26.0], [x + 0.06, 0.01, 46.0], C["white"], "concrete", "lane")
    for z in (4.0, 8.0, -8.0, -12.0):
        S(L, [-1.0, 0.007, z - 0.06], [55.0, 0.01, z + 0.06], C["white"], "concrete", "lane")


# ------------------------------------------------------------------------------------- the truck yard
def _truck_yard(L):
    # perimeter: the north fence with the PIER GATE (x 25..33), the east fence on the basin
    fence(L, "fence_n", "x", -53.0, 25.0, 48.0)
    fence(L, "fence_n", "x", 33.0, 56.0, 48.0)
    fence(L, "fence_e", "z", 26.0, 48.0, 56.0)
    for x in (24.5, 33.0):
        W(L, None, [x, 0.0, 47.5], [x + 0.5, 3.4, 48.5], C["slab"], "concrete", prefix="gate_pier")
    # the gate itself: one leaf rammed off its track by Delta, the other still standing open (studio)
    S(L, [33.5, 0.0, 48.6], [39.5, 2.4, 48.7], C["mesh"], "steel", "gate_leaf", seethrough=True)
    S(L, [21.0, 0.0, 44.6], [24.2, 0.12, 47.2], C["mesh"], "steel", "gate_leaf_down", seethrough=True)
    S(L, [24.6, 1.0, 46.8], [28.8, 1.12, 46.95], C["hazard"], "steel", "boom_arm")
    S(L, [24.6, 0.0, 46.6], [25.0, 1.2, 47.0], C["steel_dk"], "steel", "boom_post", solid=True)
    # the guard hut: 4 x 4 m, a 1.5 m door on the gate side, windows all round
    hx0, hx1, hz0, hz1 = 34.5, 38.5, 40.0, 44.0
    pane = {"color": [0.30, 0.40, 0.44]}
    L.wall_x("hut_s", hx0, hx1, hz0, 0.2, 0.0, 2.8, [(35.0, 38.0, 1.0, 2.2, "glass")], color=C["hut"], glass=pane)
    L.wall_x("hut_n", hx0, hx1, hz1, 0.2, 0.0, 2.8, [(35.0, 38.0, 1.0, 2.2, "glass")], color=C["hut"], glass=pane)
    L.wall_z("hut_w", hz0 + 0.1, hz1 - 0.1, hx0, 0.2, 0.0, 2.8, [(41.2, 42.7, 0.0, 2.4), (43.0, 43.8, 1.0, 2.2, "glass")],
             color=C["hut"], glass=pane)
    L.wall_z("hut_e", hz0 + 0.1, hz1 - 0.1, hx1, 0.2, 0.0, 2.8, [(40.6, 43.4, 1.0, 2.2, "glass")], color=C["hut"],
             glass=pane)
    W(L, "hut_roof", [hx0 - 0.4, 2.8, hz0 - 0.4], [hx1 + 0.4, 3.05, hz1 + 0.4], C["steel_dk"], "steel")
    lamp(L, "hut_lamp", 36.5, 2.75, 42.0, "light_cool", 1.0, 0.3)
    S(L, [hx1 - 1.6, 0.0, hz1 - 0.7], [hx1 - 0.2, 0.9, hz1 - 0.2], C["desk"], "drywall", "hut_desk", solid=True)
    lamp(L, None, hx0 - 0.3, 2.6, 41.95, "light_sodium", 0.2, 0.4, world=False)
    # weighbridge and the gate road
    S(L, [26.0, 0.0, 30.0], [32.0, 0.06, 44.0], [0.28, 0.29, 0.30], "steel", "weighbridge")
    S(L, [24.5, 0.0, 29.5], [33.5, 0.008, 47.5], [0.10, 0.10, 0.11], "concrete", "gate_road")
    # trailers parked nose-out (bodies 1.1..4.0 m are world boxes), one hitched to a tractor
    for k, x in enumerate((2.0, 6.0, 10.0, 14.0)):
        z0 = 29.0
        col = C["trailer"] if k % 2 == 0 else C["trailer_b"]
        W(L, f"trailer_{k}", [x - 1.275, 1.1, z0], [x + 1.275, 4.0, z0 + 13.6], col, "steel", ("solid", "cover"))
        for zz in (z0 + 0.6, z0 + 2.0, z0 + 3.4):
            S(L, [x - 1.25, 0.0, zz], [x + 1.25, 1.0, zz + 1.0], C["rubber"], "drywall", "wheels", solid=True)
        S(L, [x - 1.0, 0.0, z0 + 10.4], [x + 1.0, 1.1, z0 + 10.7], C["steel_dk"], "steel", "landing_legs", solid=True)
        S(L, [x - 1.28, 3.6, z0 - 0.03], [x + 1.28, 3.7, z0], [0.9, 0.2, 0.1], "glass", "tail_lights")
    tx = 14.0
    W(L, "tractor_cab", [tx - 1.25, 0.4, 43.0], [tx + 1.25, 3.7, 45.6], C["cab"], "steel", ("solid", "cover"))
    S(L, [tx - 1.2, 2.0, 45.6], [tx + 1.2, 3.2, 45.64], [0.10, 0.12, 0.14], "glass", "windscreen")
    S(L, [tx - 1.2, 0.0, 42.7], [tx + 1.2, 1.0, 43.6], C["rubber"], "drywall", "wheels", solid=True)
    # the yard office (a portakabin) and an empties stack along the east fence
    W(L, "portakabin", [42.0, 0.0, 30.0], [51.0, 2.9, 33.4], [0.70, 0.70, 0.66], "steel")
    for k in range(3):
        S(L, [43.0 + k * 3.0, 1.0, 29.97], [44.6 + k * 3.0, 2.0, 30.0], C["win_lit"] if k == 1 else C["win"], "glass",
          "cabin_win")
    S(L, [43.5, 0.0, 29.0], [45.5, 0.6, 30.0], C["steel_dk"], "steel", "cabin_steps", solid=True)
    rng = Rng("m3-yard")
    for k, z in enumerate((36.0, 38.5, 41.0)):
        container(L, rng, 43.0, z, True, 12.19, (2, 3, 1)[k])
    # floodlight masts: the gate and the yard are lit like day
    floodmast(L, "mast_gate", 22.0, 46.0, 16.0, (0.0, -1.0))
    floodmast(L, "mast_yard", 20.0, 26.0, 16.0, (-1.0, 0.0))
    floodmast(L, "mast_east", 52.0, 26.0, 16.0, (0.0, -1.0))
    # road markings
    for x in range(-4, 54, 6):
        S(L, [x, 0.007, 27.4], [x + 3.0, 0.01, 27.55], C["white"], "concrete", "lane")


# ------------------------------------------------------------------------- the north-west boundary
def _nw_yard(L):
    fence(L, "fence_w", "z", -40.0, 16.0, -53.0)
    fence(L, "fence_w", "z", 26.0, 38.0, -53.0)
    fence(L, "fence_w", "z", 44.0, 48.0, -53.0)
    # the rail gate: the leaf across track 2 is chained shut, the other hangs open (studio)
    S(L, [-53.1, 0.0, 20.2], [-53.0, 2.4, 26.0], C["mesh"], "steel", "rail_gate", solid=True, seethrough=True)
    S(L, [-52.9, 0.0, 16.0], [-50.2, 2.4, 16.1], C["mesh"], "steel", "rail_gate_open", seethrough=True)
    # the port authority block: two storeys, boarded, a lit stair window
    px0, px1, pz0, pz1 = -48.0, -31.0, 32.0, 45.0
    W(L, "port_authority", [px0, 0.0, pz0], [px1, 8.4, pz1], C["brick"], "concrete")
    S(L, [px0 - 0.1, 8.4, pz0 - 0.1], [px1 + 0.1, 9.2, pz1 + 0.1], C["render"], "concrete", "pa_parapet")
    rng = Rng("m3-pa")
    for fy in (1.0, 4.6):
        for k in range(8):
            x = px0 + 1.0 + k * 2.3
            col = C["win_lit"] if rng.r() < 0.1 else [0.30, 0.25, 0.18] if rng.r() < 0.4 else C["win"]
            S(L, [x, fy, pz0 - 0.04], [x + 1.3, fy + 1.6, pz0], col, "glass", "pa_win")
            S(L, [x - 0.06, fy - 0.08, pz0 - 0.14], [x + 1.36, fy, pz0], C["render"], "concrete", "pa_sill")
    S(L, [-42.0, 0.0, pz0 - 0.06], [-40.0, 2.4, pz0], [0.20, 0.18, 0.16], "drywall", "pa_door")
    lamp(L, None, -41.0, 2.9, pz0 - 0.3, "light_warm", 0.3, 0.3, world=False)
    # the empties yard: a stack of empty boxes between the block and the truck yard
    rng = Rng("m3-empties")
    for k, (x, z, n) in enumerate(((-27.0, 30.0, 2), (-27.0, 32.5, 3), (-27.0, 35.0, 2), (-27.0, 37.5, 1),
                                   (-13.6, 30.0, 1), (-13.6, 32.5, 2), (-13.6, 35.0, 3), (-13.6, 40.0, 2))):
        container(L, rng, x, z, True, 12.19, n)
    S(L, [-53.0, 0.0, 26.5], [-4.0, 0.006, 47.5], [0.12, 0.12, 0.12], "concrete", "yard_surface")
    lamp_post(L, "nw_lamp", -20.0, 44.0, h=8.0, arm=(0.0, -1.2))


def _west_road(L):
    S(L, [-62.0, 0.0, -40.0], [-53.2, 0.008, 54.0], [0.07, 0.072, 0.08], "concrete", "west_road")
    for z in range(-38, 52, 6):
        S(L, [-56.66, 0.009, z], [-56.54, 0.012, z + 3.0], C["white"], "concrete", "road_line")
    S(L, [-62.0, 0.0, 48.2], [56.2, 0.008, 54.0], [0.07, 0.072, 0.08], "concrete", "north_road")
    for x in range(-50, 56, 6):                     # the island road: a 4.4 m service road, edge line only
        S(L, [x, 0.009, 48.5], [x + 3.0, 0.012, 48.62], C["white"], "concrete", "road_line")
    for k, z in enumerate((-30.0, 0.0, 30.0)):
        lamp_post(L, f"west_lamp_{k}", -61.0, z, h=8.0, arm=(1.4, 0.0))
    for k, x in enumerate((-40.0, -8.0, 40.0)):
        lamp_post(L, f"north_lamp_{k}", x, 53.0, h=8.0, arm=(0.0, -1.4))
    # the west gate: open, a Grid checkpoint (jersey chicane, studio)
    for x, z in ((-55.5, 40.0), (-50.5, 42.6)):
        S(L, [x - 1.8, 0.0, z - 0.3], [x + 1.8, 0.82, z + 0.3], [0.62, 0.62, 0.58], "concrete", "jersey", solid=True)
    for z in (38.0, 44.0):
        W(L, None, [-53.25, 0.0, z - 0.25], [-52.75, 3.0, z + 0.25], C["slab"], "concrete", prefix="wgate_pier")


# ------------------------------------------------------------------- the far side of the public roads
def facade(L, rng, axis, n, c, a0, a1, h, color, storeys, sign=None, doors=(), lit=0.08, boarded=0.25,
           mat="concrete", prefix="bnd"):
    """One building front across a public road, the level's natural boundary. The body is a world box
    (0.4 m deep, inside the bounds: C++ collision, sight and sound); the studio dresses the face: plinth,
    window grid with sills (dark, a few lit, some boarded), roller doors, downpipes, a parapet cap,
    roof plant against the sky and an optional lit sign. axis 'x' = the front runs along X at z = c;
    n = the outward normal (towards the road)."""
    deep = 0.4
    p0, p1 = c, c - n * deep
    lo, hi = min(p0, p1), max(p0, p1)
    if axis == "x":
        W(L, None, [a0, 0.0, lo], [a1, h, hi], color, mat, prefix=prefix)
    else:
        W(L, None, [lo, 0.0, a0], [hi, h, a1], color, mat, prefix=prefix)
    dk = [v * 0.7 for v in color]
    face(L, axis, n, c, a0, a1, 0.0, 0.9, 0.0, 0.05, dk, "concrete", prefix + "_plinth")
    face(L, axis, n, c, a0 - 0.05, a1 + 0.05, h - 0.35, h + 0.15, 0.0, 0.12, C["render"], "concrete", prefix + "_cap")
    span = a1 - a0
    # storeys: windows 1.3 x 1.6 on a 3.4 m bay, sills 1.0 above each floor; the ground floor keeps
    # its doors clear
    bays = max(1, int(span / 3.4))
    pitch = span / bays
    fh = (h - 1.0) / storeys
    for s in range(storeys):
        y0 = s * fh + 1.0
        for k in range(bays):
            a = a0 + (k + 0.5) * pitch
            if s == 0 and any(d0 - 1.0 < a < d1 + 1.0 for d0, d1 in doors):
                continue
            r = rng.r()
            col = C["win_lit"] if r < lit else ([0.30, 0.24, 0.17] if r < lit + boarded else C["win"])
            face(L, axis, n, c, a - 0.65, a + 0.65, y0, y0 + 1.6, 0.0, 0.03, col, "glass", prefix + "_win")
            face(L, axis, n, c, a - 0.72, a + 0.72, y0 - 0.08, y0, 0.0, 0.1, C["render"], "concrete", prefix + "_sill")
    for d0, d1 in doors:
        face(L, axis, n, c, d0, d1, 0.0, 4.2, 0.0, 0.06, [0.30, 0.32, 0.33], "steel", prefix + "_door")
        for k in range(11):
            y = 0.25 + k * 0.36
            face(L, axis, n, c, d0, d1, y, y + 0.03, 0.06, 0.08, [0.20, 0.21, 0.22], "steel", prefix + "_slat")
        face(L, axis, n, c, d0 - 0.2, d1 + 0.2, 4.2, 4.6, 0.0, 0.3, C["steel_dk"], "steel", prefix + "_drum")
    for k in range(int(span / 14.0) + 1):
        a = a0 + 0.6 + k * 14.0
        if a < a1 - 0.3:
            face(L, axis, n, c, a - 0.06, a + 0.06, 0.0, h - 0.3, 0.0, 0.12, C["steel_dk"], "steel", prefix + "_pipe")
    # roof plant and a water tank on the skyline (seen from the shed roof)
    for k in range(max(1, int(span / 22.0))):
        a = a0 + (k + 0.5) * span / max(1, int(span / 22.0))
        w = 1.6 + rng.r() * 1.6
        face(L, axis, n, c, a - w, a + w, h, h + 1.2 + rng.r() * 1.0, -deep, -0.08, [0.34, 0.35, 0.35], "steel",
             prefix + "_plant")
    if sign:
        a, w, col = sign
        L.box(None, *_face_box(axis, n, c, a - w / 2, a + w / 2, h - 2.4, h - 1.2, 0.04, 0.16), "glass", ("light",),
              col, studio=True, prefix=prefix + "_sign")


def _face_box(axis, n, c, a0, a1, y0, y1, d0, d1):
    p0, p1 = c + n * d0, c + n * d1
    lo, hi = min(p0, p1), max(p0, p1)
    if axis == "x":
        return [a0, y0, lo], [a1, y1, hi]
    return [lo, y0, a0], [hi, y1, a1]


def palisade(L, axis, c, a0, a1, h=2.6, prefix="bnd_gate"):
    """A shut steel palisade gate across an alley or a track (world body, studio pales)."""
    if axis == "x":
        W(L, None, [a0, 0.0, c - 0.05], [a1, h, c + 0.05], C["steel_dk"], "steel", prefix=prefix, seethrough=True)
    else:
        W(L, None, [c - 0.05, 0.0, a0], [c + 0.05, h, a1], C["steel_dk"], "steel", prefix=prefix, seethrough=True)
    k = int((a1 - a0) / 0.22)
    for i in range(k + 1):
        a = a0 + (a1 - a0) * i / max(1, k)
        if axis == "x":
            S(L, [a - 0.035, 0.0, c - 0.08], [a + 0.035, h + 0.25, c - 0.05], [0.24, 0.26, 0.24], "steel", prefix + "_pale")
        else:
            S(L, [c + 0.05, 0.0, a - 0.035], [c + 0.08, h + 0.25, a + 0.035], [0.24, 0.26, 0.24], "steel", prefix + "_pale")


def _boundary(L):
    """The far sides of the West Road and East Island Road. The pier is an island block: across the
    roads stand the neighbours' buildings (bonded stores, a cold store, a marine workshop), the
    siding's line leaves through a shut rail-yard gate, and the island road is closed east of the
    pier by the Grid. Kira cannot walk off the map anywhere, and nothing is a bare perimeter wall.
    Every front is >= 13 m: from the shed roof (eye 12.4 m) the skyline is roofs and plant, not the
    edge of the world."""
    rng = Rng("m3-boundary")
    xw = -61.6                                      # the west building line (the road's far kerb at -60.0)
    zn = 53.6                                       # the north building line (far kerb at 52.6)
    amber = [0.85, 0.55, 0.20]
    # ---- west: across the West Road, facing east
    facade(L, rng, "z", 1, xw, -40.2, -13.5, 14.0, C["brick"], 3, doors=[(-34.0, -30.4), (-24.0, -20.4)],
           sign=(-27.0, 7.0, amber))                                                  # BONDED STORE 2
    palisade(L, "z", xw - 0.2, -13.5, -10.5)                                          # alley gate
    facade(L, rng, "z", 1, xw, -10.5, 14.5, 13.0, C["clad_d"], 3, doors=[(-4.0, 0.0)], lit=0.0, boarded=0.4,
           mat="steel")                                                               # TRANSIT SHED 1 (closed)
    # the siding's line crosses the road and leaves through the rail-yard gate, chained shut
    for z0, z1 in ((14.5, 15.3), (26.7, 27.5)):
        W(L, None, [-62.0, 0.0, z0], [-61.2, 3.6, z1], C["slab"], "concrete", prefix="bnd_railpier")
    palisade(L, "z", xw - 0.2, 15.3, 26.7, h=3.0, prefix="bnd_railgate")
    S(L, [xw - 0.4, 5.4, 14.5], [xw, 6.0, 27.5], C["steel_dk"], "steel", "bnd_railgantry")
    S(L, [xw - 0.4, 3.6, 14.5], [xw, 5.4, 15.0], C["steel_dk"], "steel", "bnd_railgantry")
    S(L, [xw - 0.4, 3.6, 27.0], [xw, 5.4, 27.5], C["steel_dk"], "steel", "bnd_railgantry")
    L.box(None, [xw + 0.02, 4.9, 20.2], [xw + 0.1, 5.3, 21.8], "glass", ("light",), [1.0, 0.16, 0.10], studio=True,
          prefix="bnd_railsignal")
    facade(L, rng, "z", 1, xw, 27.5, 54.0, 15.0, C["render"], 4, doors=[(33.0, 36.6)],
           sign=(44.0, 9.0, [0.30, 0.70, 0.95]))                                      # EAST ISLAND COLD STORE
    # ---- north: across East Island Road, facing south
    facade(L, rng, "x", -1, zn, xw, -22.0, 13.0, C["brick"], 3, doors=[(-50.0, -46.4), (-36.0, -32.4)],
           sign=(-42.0, 8.0, amber))                                                  # ELLIS BONDED WAREHOUSE
    palisade(L, "x", zn + 0.2, -22.0, -19.0)                                          # alley gate
    facade(L, rng, "x", -1, zn, -19.0, 18.0, 13.0, C["clad"], 3, doors=[(-6.0, -2.4), (6.0, 9.6)], lit=0.15,
           mat="steel", sign=(0.0, 10.0, [0.90, 0.30, 0.20]))                         # MARINE WORKSHOP
    facade(L, rng, "x", -1, zn, 18.0, 62.0, 13.5, [0.44, 0.40, 0.34], 3, doors=[(38.0, 41.6), (48.0, 51.6)])
    # ---- east: the harbour substation on the basin and the Grid's closure of the island road
    sx0, sz0, sz1 = 56.6, 26.0, 47.6
    W(L, "substation", [sx0, 0.0, sz0], [62.0, 6.0, sz1], C["brick"], "concrete")
    face(L, "z", -1, sx0, sz0, sz1, 5.7, 6.2, 0.0, 0.12, C["render"], "concrete", "bnd_cap")
    for k in range(5):
        z = sz0 + 2.5 + k * 4.2
        face(L, "z", -1, sx0, z, z + 1.2, 3.6, 4.4, 0.0, 0.03, [0.22, 0.24, 0.24], "steel", "bnd_louvre")
        face(L, "z", -1, sx0, z + 0.2, z + 1.0, 1.6, 2.1, 0.0, 0.02, C["yellow"], "steel", "bnd_hv_sign")
    face(L, "x", 1, sz1, sx0, 62.0, 0.0, 0.8, 0.0, 0.05, [v * 0.7 for v in C["brick"]], "concrete", "bnd_plinth")
    hx = 61.6
    W(L, "road_closure", [hx, 0.0, sz1], [62.0, 2.7, zn], [0.70, 0.68, 0.60], "drywall")   # > nav_height + a step
    for k in range(int((zn - sz1) / 1.2)):
        z = sz1 + 0.1 + k * 1.2
        S(L, [hx - 0.03, 0.2, z], [hx, 2.5, z + 1.1], [0.62, 0.58, 0.48] if k % 2 else [0.70, 0.66, 0.56],
          "drywall", "bnd_hoarding")
    for z in (sz1 + 0.8, sz1 + 3.0):                                                  # jersey barriers + lamps
        S(L, [hx - 2.2, 0.0, z], [hx - 0.6, 0.82, z + 1.9], [0.62, 0.62, 0.58], "concrete", "jersey", solid=True)
        L.box(None, [hx - 1.5, 0.82, z + 0.85], [hx - 1.3, 0.98, z + 1.05], "glass", ("light",), [1.0, 0.55, 0.12],
              studio=True, prefix="bnd_blinker")
    L.box(None, [hx - 0.06, 1.2, sz1 + 1.6], [hx - 0.02, 2.0, sz1 + 4.4], "glass", ("light",), amber, studio=True,
          prefix="bnd_closed_sign")
    # ---- the far kerbs and pavements (studio, 0.15 m)
    for z0, z1 in ((-40.0, 14.5), (27.5, zn)):
        S(L, [xw, 0.0, z0], [-60.0, 0.15, z1], C["apron"], "concrete", "bnd_pavement", solid=True)
        S(L, [-60.15, 0.0, z0], [-60.0, 0.16, z1], PAL["kerb"], "concrete", "bnd_kerb")
    S(L, [xw, 0.0, 52.6], [hx - 2.4, 0.15, zn], C["apron"], "concrete", "bnd_pavement", solid=True)
    S(L, [-60.0, 0.0, 52.6], [hx - 2.4, 0.16, 52.75], PAL["kerb"], "concrete", "bnd_kerb")
    # wall packs over the doors (studio sodium: pools on the far pavement)
    for x, z, ax in ((-61.35, -32.2, "z"), (-61.35, -22.2, "z"), (-61.35, 34.8, "z"), (-48.2, 53.35, "x"),
                     (-4.2, 53.35, "x"), (39.8, 53.35, "x")):
        w, d = (0.3, 0.5) if ax == "z" else (0.5, 0.3)
        L.box(None, [x - w / 2, 4.6, z - d / 2], [x + w / 2, 4.8, z + d / 2], "glass", ("light",), PAL["light_sodium"],
              studio=True, prefix="bnd_wallpack")


# --------------------------------------------------------------------------------------- the quay
def _quay(L):
    # bollards every 8 m along the edge (studio), mooring lines to the boat
    for k in range(int(116.0 / 8.0)):
        x = -58.0 + k * 8.0
        S(L, [x - 0.22, 0.0, -39.5], [x + 0.22, 0.75, -39.06], [0.12, 0.12, 0.13], "steel", "bollard", solid=True)
        S(L, [x - 0.3, 0.75, -39.58], [x + 0.3, 0.85, -38.98], [0.12, 0.12, 0.13], "steel", "bollard_cap")
    for k in range(7):
        z = -34.0 + k * 8.0
        S(L, [55.06, 0.0, z - 0.22], [55.5, 0.75, z + 0.22], [0.12, 0.12, 0.13], "steel", "bollard", solid=True)
    # the moored patrol boat (studio): hull, deck, wheelhouse, mast with lights
    bx0, bx1, bz0, bz1 = -50.0, -34.0, -46.0, -41.0
    S(L, [bx0, -1.6, bz0], [bx1, 0.1, bz1], C["hull"], "steel", "hull", solid=True)
    S(L, [bx0 + 0.6, -1.6, bz0 + 0.5], [bx0, 0.1, bz1 - 0.5], C["hull"], "steel", "hull_stern", solid=True)
    S(L, [bx1, -1.6, bz0 + 0.8], [bx1 + 2.2, 0.1, bz1 - 0.8], C["hull"], "steel", "hull_bow", solid=True)
    S(L, [bx0, -0.6, bz0 - 0.02], [bx1 + 2.0, -0.4, bz1 + 0.02], C["hull_red"], "steel", "boot_top")
    S(L, [bx0 + 0.2, 0.1, bz0 + 0.2], [bx1, 0.14, bz1 - 0.2], C["deck"], "steel", "boat_deck")
    S(L, [-44.0, 0.14, bz0 + 1.0], [-39.0, 2.6, bz1 - 1.0], [0.80, 0.80, 0.78], "steel", "wheelhouse", solid=True)
    S(L, [-39.05, 1.5, bz0 + 1.1], [-38.95, 2.4, bz1 - 1.1], [0.10, 0.14, 0.18], "glass", "wheelhouse_glass")
    S(L, [-41.7, 2.6, -43.6], [-41.3, 7.0, -43.4], C["steel_dk"], "steel", "mast")
    lamp(L, None, -41.5, 7.2, -43.5, [1.0, 0.95, 0.85], 0.15, 0.15, 0.15, world=False)
    lamp(L, None, -34.0, 0.8, -41.2, [0.2, 1.0, 0.3], 0.12, 0.12, 0.12, world=False)
    lamp(L, None, -34.0, 0.8, -45.8, [1.0, 0.15, 0.1], 0.12, 0.12, 0.12, world=False)
    for x in (-46.0, -38.0):                                              # mooring lines
        S(L, [x - 0.02, 0.5, -41.0], [x + 0.02, 0.54, -39.3], [0.70, 0.66, 0.55], "drywall", "mooring")
    # the gangway down to the boat
    S(L, [-42.6, 0.0, -41.0], [-41.4, 0.08, -39.8], C["steel"], "steel", "gangway")
    # STS crane: four legs straddling the quay (world), sill beams, the portal, the boom over the water
    legs = [(10.0, -37.6), (10.0, -28.4), (24.0, -37.6), (24.0, -28.4)]
    for k, (x, z) in enumerate(legs):
        W(L, f"crane_leg_{k}", [x - 0.6, 0.0, z - 0.6], [x + 0.6, 24.0, z + 0.6], C["crane"], "steel",
          ("solid", "cover"))
        S(L, [x - 1.4, 0.0, z - 0.9], [x + 1.4, 1.3, z + 0.9], C["steel_dk"], "steel", "crane_bogie", solid=True)
    for z in (-37.6, -28.4):
        S(L, [9.4, 14.0, z - 0.6], [24.6, 16.0, z + 0.6], C["crane"], "steel", "portal_beam")
        S(L, [-6.0, 0.0, z - 0.1], [44.0, 0.03, z + 0.1], C["rail"], "steel", "crane_rail")
    for x in (10.0, 24.0):
        S(L, [x - 0.6, 14.0, -37.6], [x + 0.6, 16.0, -28.4], C["crane"], "steel", "portal_beam")
        S(L, [x - 0.5, 24.0, -50.0], [x + 0.5, 25.6, -18.0], C["crane"], "steel", "boom")
    S(L, [12.0, 25.6, -36.0], [22.0, 29.0, -30.0], C["crane_w"], "steel", "machinery_house")
    S(L, [13.5, 23.0, -46.5], [20.5, 24.0, -44.5], C["steel_dk"], "steel", "trolley")
    S(L, [14.0, 19.0, -46.6], [20.06, 21.59, -44.16], CTR[1], "steel", "hung_box")
    for x in (14.2, 19.8):
        S(L, [x - 0.03, 21.59, -45.4], [x + 0.03, 23.0, -45.34], C["steel_dk"], "steel", "ropes")
    for x, z in ((10.0, -37.6), (24.0, -28.4), (17.0, -50.0)):
        lamp(L, None, x, 25.9 if z > -50 else 25.9, z, [1.0, 0.16, 0.10], 0.2, 0.2, 0.2, world=False)
    for x in (12.0, 22.0):
        L.box(None, [x - 0.6, 13.4, -33.6], [x + 0.6, 13.8, -32.4], "glass", ("light",), PAL["light_cool"],
              prefix="crane_flood")
    # a 40 ft box on a terminal chassis under the crane, its tractor still hitched (studio)
    S(L, [11.0, 0.0, -34.2], [23.4, 1.25, -31.8], C["steel_dk"], "steel", "chassis", solid=True)
    S(L, [11.1, 1.25, -34.22], [23.29, 3.84, -31.78], CTR[4], "steel", "chassis_box", solid=True)
    S(L, [23.6, 0.0, -34.1], [29.4, 1.2, -31.9], C["steel_dk"], "steel", "tractor_frame", solid=True)
    S(L, [26.6, 1.2, -34.1], [29.4, 3.5, -31.9], [0.80, 0.55, 0.10], "steel", "tractor_cab", solid=True)
    S(L, [29.4, 2.2, -33.9], [29.44, 3.2, -32.1], [0.10, 0.12, 0.14], "glass", "tractor_glass")
    lamp(L, None, 29.5, 1.0, -33.7, [1.0, 0.95, 0.80], 0.06, 0.2, 0.15, world=False)
    lamp(L, None, 29.5, 1.0, -32.3, [1.0, 0.95, 0.80], 0.06, 0.2, 0.15, world=False)
    # a reach stacker parked on the apron, boom down, spreader on the ground (studio)
    S(L, [-28.0, 0.0, -31.4], [-21.0, 2.4, -28.6], [0.78, 0.48, 0.10], "steel", "stacker_body", solid=True)
    S(L, [-27.6, 2.4, -31.2], [-25.6, 4.4, -28.8], [0.78, 0.48, 0.10], "steel", "stacker_cab", solid=True)
    S(L, [-25.58, 3.0, -31.0], [-25.54, 4.2, -29.0], [0.10, 0.12, 0.14], "glass", "stacker_glass")
    for k in range(5):
        x0 = -25.0 + k * 1.7
        S(L, [x0, 2.4 + k * 0.5, -30.4], [x0 + 1.8, 3.1 + k * 0.5, -29.6], [0.70, 0.42, 0.08], "steel", "stacker_boom")
    S(L, [-17.4, 0.0, -31.8], [-15.6, 0.6, -28.2], C["steel_dk"], "steel", "spreader_rest", solid=True)
    for zz in (-31.6, -28.4):
        S(L, [-27.4, 0.0, zz - 0.35], [-26.0, 1.2, zz + 0.35], C["rubber"], "drywall", "stacker_wheel")
        S(L, [-22.8, 0.0, zz - 0.35], [-21.4, 1.2, zz + 0.35], C["rubber"], "drywall", "stacker_wheel")
    # quay lamps
    for k, x in enumerate((-56.0, -36.0, -16.0, 4.0, 34.0, 50.0)):
        lamp_post(L, f"quay_lamp_{k}", x, -33.0, h=8.0, arm=(0.0, -1.2))
    # quay clutter: a pallet of nets and drums, two spill kits, a cable drum
    for x, z, w, d, h, col in ((-55.0, -27.0, 1.2, 1.0, 1.0, C["goods"]), (-28.0, -36.0, 1.6, 1.2, 0.9, [0.20, 0.30, 0.45]),
                               (-6.0, -36.5, 1.2, 1.2, 1.3, C["crate"]), (52.0, -27.0, 1.0, 1.0, 1.0, C["goods"])):
        S(L, [x - w / 2, 0.0, z - d / 2], [x + w / 2, h, z + d / 2], col, "drywall", "quay_clutter", solid=True)


# ------------------------------------------------------------------------------------------ gameplay
def _gameplay(L):
    V = L.volume
    # objective volumes
    V("bay_three", [-28.6, LOFT, 7.4], 2.0, LOFT - 0.6, LOFT + 2.2)
    V("dock_exit", [-41.0, 0.0, -27.0], 2.0, -0.5, 2.0)
    # browser checkpoints (never overlapping an objective volume)
    V("v_siding", [-48.0, 0.0, 15.8], 2.0, -0.5, 2.6)
    V("v_roof", [-39.0, ROOF, 10.0], 2.4, ROOF - 0.6, ROOF + 2.4)
    V("v_offices", [-33.0, DECK, 3.2], 1.8, DECK - 0.6, DECK + 2.4)
    V("v_floor", [-46.0, 0.0, -10.0], 2.2, -0.5, 2.6)
    # escalation markers (the director's portals, roadblock, landing zone) - all on the AI's one island
    V("portal_pier", [29.0, 0.0, 45.0], 2.0, -1.0, 3.0)
    V("portal_west_road", [-58.0, 0.0, 41.0], 2.0, -1.0, 3.0)
    V("roadblock_west", [-50.5, 0.0, 41.0], 2.5, -1.0, 3.0)
    V("lz_pier", [42.0, 0.0, -31.6], 3.0, -1.0, 3.0)

    A = L.agent
    # inside the shed: the aisle guard, the dock-door guard, the radio in the SE dock corner
    A("wh_guard_a", [-28.8, -10.8], "guard", 1, [[-28.8, -15.5], [-28.8, -6.0]], flashlight=True)
    A("wh_guard_b", [-12.0, -6.0], "guard", 1, [[-12.0, -14.0], [-12.0, 4.0]], flashlight=True)
    A("wh_radio", [-12.0, -19.5], "radio_operator", 1, [[-14.0, -19.5], [-10.0, -19.5]])
    # the gate crew: right where Delta comes through
    A("gate_guard_a", [36.5, 39.0], "guard", 2, [[36.5, 39.0], [36.5, 36.0]], flashlight=True)
    A("gate_guard_b", [27.0, 42.0], "rifleman", 2, [[24.0, 42.0], [32.0, 42.0]])
    # the yard and the stacks between the gate and the shed
    A("yard_guard", [10.0, 25.5], "guard", 3, [[0.0, 25.5], [18.0, 25.5]], flashlight=True)
    A("stack_guard_a", [29.0, 12.0], "guard", 4, [[29.0, 20.0], [29.0, -4.0]], flashlight=True)
    A("stack_guard_b", [6.0, 6.0], "guard", 4, [[-4.0, 6.0], [16.0, 6.0]],
      route=[[16.0, 6.8], [-4.0, 6.8]])        # the studio walks legs straight: clear of the lane lamp at (-2, 6)
    # the quay crane and the west gate checkpoint
    A("quay_guard", [20.0, -35.6], "guard", 5, [[12.0, -35.6], [31.0, -35.6]], flashlight=True)
    A("west_gate_guard", [-59.0, 41.0], "guard", 6, [[-59.0, 36.0], [-59.0, 46.0]], flashlight=True)
    # browser-only guards: the mezzanine walkway, the rail siding, the crane, the loft watch
    A("mezz_guard", [-36.0, 3.2], "guard", 11, [[-45.0, 3.2], [-26.0, 3.2]], studio_only=True, floor_y=DECK,
      flashlight=True)
    A("siding_guard", [-30.0, 21.0], "guard", 12, [[-50.0, 21.0], [-14.0, 21.0]], studio_only=True, flashlight=True)
    A("crane_spotter", [17.0, -30.4], "marksman", 13, None, studio_only=True, yaw=-PI / 2, idle=True)
    A("dock_guard", [-20.0, -26.0], "guard", 14, [[-34.0, -26.0], [-8.0, -26.0]], studio_only=True, flashlight=True)
    A("east_apron_guard", [-6.6, -16.0], "rifleman", 15, [[-6.6, -20.0], [-6.6, 8.0]], studio_only=True)

    # vehicles: what the C++ world parks (its five types) - all clear of the scripted route
    L.vehicles = [
        {"type": "suv", "pos": [40.0, 0.0, 45.5], "yaw": PI / 2},          # Grid gate patrol
        {"type": "apc", "pos": [27.0, 0.0, 34.0], "yaw": 0.0},             # on the weighbridge apron
        {"type": "interceptor", "pos": [-4.6, 0.0, -2.0], "yaw": 0.0},     # by the shed's east doors
        {"type": "apache", "pos": [42.0, 0.0, -31.6], "yaw": PI / 2},      # the pier LZ
        {"type": "suv", "pos": [-58.0, 0.0, 31.5], "yaw": 0.0},            # west gate checkpoint
    ]
    # intel: the two office crates
    L.intel = [{"file": 7, "pos": list(FILE07)},      # PHANTOM - ASSET PROFILE (DISPATCH): the tell
               {"file": 6, "pos": list(FILE06)}]      # PROJECT SCORPION - TRIAL 19 (RECORDS)
    L.traps = [
        # the first file out of the crates is the tell: Reaper's Delta Squad moves in through the pier gate
        {"kind": "delta_strike", "trigger": "intel", "portal": "portal_pier", "count": 3, "fuse_ticks": 300},
        # ... and the Grid starts its lockdown clock on the dock shutter
        {"kind": "lockdown_door", "trigger": "intel", "box": "dock_shutter", "fuse_ticks": 2700},
    ]
    L.loadout = {"gated": True, "left": "suppressed_9mm", "right": "breacher_12ga"}

    O = L.objectives
    O.append({"id": "infiltrate_warehouse", "type": "reach_volume", "volume": "bay_three", "requires": []})
    O.append({"id": "recover_files", "type": "collect_intel", "count": 2, "requires": ["infiltrate_warehouse"]})
    O.append({"id": "survive_three_way", "type": "survive_ticks", "ticks": 600, "requires": ["recover_files"]})
    O.append({"id": "extract_before_lockdown", "type": "reach_volume", "volume": "dock_exit",
              "requires": ["survive_three_way"]})
    L.beats = [
        {"pct": 0, "label": "OPENING IMAGE - the pier at night, the warehouse dark", "when": "objective_done >= 0"},
        {"pct": 25, "label": "DEBATE - through the bay 3 hatch the liaison log gave away", "when": "objective_done >= 1"},
        {"pct": 50, "label": "MIDPOINT - Reaper's Delta Squad crashes the pier gate", "when": "objective_done >= 2"},
        {"pct": 75, "label": "ALL IS LOST - Grid, Delta and Kira, three ways", "when": "objective_done >= 3"},
        {"pct": 100, "label": "FINALE - under the shutter before the Grid lockdown", "when": "mission_complete >= 1"},
    ]
    L.studio.update(_studio_data())


def _studio_data() -> dict:
    return {
        "level_id": "warehouse",
        "title": "LEVEL 4 - THE DERELICT WAREHOUSE",
        "subtitle": "Transit Shed 3, East Island pier",
        "briefing": "Reaper's own liaison log told me how Delta gets into Shed 3: the bay 3 roof hatch. I go in "
                    "over the roof, take the two Winters Files the Grid keeps in the office crates, and I am out "
                    "under the dock shutter before anyone thinks to lock it.",
        "next_level": "crucible",
        "spawn_yaw": PI / 2,
        "kit": {"left": "9mm-suppressed", "right": "12ga-breacher", "locked": ["smg-9", "45-sidearm", "40mm-gl"]},
        "par_seconds": 300,
        "headlamp": False,
        # the hatch: File 04 came with Level 3, so the browser opens it the way the C++ campaign does;
        # dock door 3 and the rail door hang half open for a crouch (the C++ world keeps them shut)
        "remove": ["entry_2", "dock_door_3", "rail_door"],
        "checkpoints": [
            {"id": "rail_siding", "pos": [-59.0, 0.0, 18.5], "yaw": PI / 2},
            {"id": "north_wall", "on": "v_siding", "pos": [-46.0, 0.0, 15.8], "yaw": PI / 2},
            {"id": "roof", "on": "v_roof", "pos": [-38.5, ROOF, 9.5], "yaw": PI / 2},
            {"id": "loft", "on": "bay_three", "pos": [-30.0, LOFT, 7.0], "yaw": PI / 2},
            {"id": "offices", "on": "v_offices", "pos": [-33.0, DECK, 3.2], "yaw": -PI / 2},
            {"id": "shed_floor", "on": "v_floor", "pos": [-46.0, 0.0, -9.0], "yaw": PI},
        ],
        "pickups": [
            {"id": "delta_stash", "pos": [-39.6, LOFT, 8.6], "kind": "crate", "title": "DELTA STASH - 40 MM",
             "gives": ["40mm-gl"]},
            {"id": "hut_locker", "pos": [37.0, 0.0, 41.4], "kind": "crate", "title": "GATE HUT LOCKER - SMG, .45",
             "gives": ["smg-9", "45-sidearm"]},
        ],
        "vehicles": [
            {"type": "technical", "pos": [29.0, 0.0, 50.5], "yaw": PI / 2},    # Delta's, slewed across the gate
            {"type": "box_truck", "pos": [-4.0, 0.0, -14.0], "yaw": 0.0},      # backed up to the east door
            {"type": "swat", "pos": [36.0, 0.0, 31.5], "yaw": PI},             # Grid response van, yard
            {"type": "sedan", "pos": [40.5, 0.0, 41.0], "yaw": 0.0},           # the gate crew's car
            {"type": "sedan", "pos": [-36.0, 0.0, 28.6], "yaw": PI / 2},       # port authority lot
            {"type": "motorcycle", "pos": [-59.3, 0.0, 13.0], "yaw": 0.0},     # Kira's, on the West Road
        ],
    }


# ---------------------------------------------------------------------------------- the critical path
ROUTE = [
    {"name": "along the rail siding", "goal": (-44.0, 0.0, 15.9, 1.0), "remove": ["dock_shutter"]},
    {"name": "up the fire stair to the roof", "goal": (-39.0, ROOF, 10.4, 1.0)},
    {"name": "through the bay 3 hatch onto the loft", "goal": (-28.6, LOFT, 7.6, 1.2), "remove": ["entry_2"]},
    {"name": "down the loft stair to the walkway", "goal": (-24.0, DECK, 2.8, 0.8)},
    {"name": "Winters File 07 (dispatch office)", "goal": (FILE07[0], DECK, FILE07[2], 0.5)},
    {"name": "Winters File 06 (records room)", "goal": (FILE06[0], DECK, FILE06[2], 0.5)},
    {"name": "down the main stair to the floor", "goal": (-46.9, 0.0, -5.2, 0.8)},
    {"name": "the dark west aisle", "goal": (SHOT[0], 0.0, SHOT[1], 0.6),
     "remove": ["crane_sling", "crane_load"]},
    {"name": "out under the dock shutter", "goal": (-41.0, 0.0, -27.0, 1.0)},
]

CPP_BOT = [
    {"stage": "along the rail siding", "crouch": 1},
    {"stage": "up the fire stair to the roof"},
    {"stage": "through the bay 3 hatch onto the loft"},
    {"stage": "down the loft stair to the walkway", "crouch": 1},
    {"stage": "Winters File 07 (dispatch office)", "crouch": 1},
    {"stage": "Winters File 06 (records room)", "crouch": 1, "after": [("hold", HOLD[0], HOLD[1], HOLD_TICKS)]},
    # down the stair on Venom while the gate fight peaks
    {"stage": "down the main stair to the floor", "venom": 1},
    # the sling, with the suppressed 9 mm in the left hand: the load creaks and comes down across the
    # aisle behind her; she waits for it in the dark, then goes
    {"stage": "the dark west aisle", "crouch": 1,
     "after": [("shoot", ["crane_sling"], 1, 1.2), ("hold", SHOT[0], SHOT[1], DROP_TICKS)]},
    {"stage": "out under the dock shutter", "sprint": 1},
]

BOT_ROUTE = [
    {"stage": "along the rail siding"},
    {"stage": "up the fire stair to the roof"},
    {"stage": "through the bay 3 hatch onto the loft"},
    {"stage": "down the loft stair to the walkway"},
    {"stage": "Winters File 07 (dispatch office)", "radius": 0.5},
    {"stage": "Winters File 06 (records room)", "radius": 0.5},
    {"stage": "down the main stair to the floor"},
    {"stage": "the dark west aisle", "after": {"kind": "shoot", "side": "l", "boxes": ["crane_sling"]}},
    {"stage": "out under the dock shutter"},
]

HEADER = """===========================================================================
m3 - LEVEL 4: THE DERELICT WAREHOUSE - GENERATED by tools/levels/build_m3.py; edit the script.
The East Island pier at night. Kira gets into Transit Shed 3 through the bay 3 roof
hatch the Delta liaison log gave away (File 04), takes the two Winters Files from the
office crates, and is caught in the middle when Reaper's Delta Squad crashes the pier
gate: Grid and Delta trade fire, three ways. She rides it out and gets out under the
dock shutter before the Grid lockdown drops it. gridc compiles world/objectives/intel/
traps/loadout to bin/m3_derelict_warehouse.gmb (GMB v3); the studio also reads `studio:`.
==========================================================================="""

BOT_DOC = """m3 "The Derelict Warehouse" as the C++ scripted player runs it: crouched along
the rail siding, up the shed's fire stair, across the roof and down through the
bay 3 hatch (open: File 04) onto the loft, down to the office walkway, File 07 in
DISPATCH (the tell: Delta hits the pier gate 300 ticks later, into the gate crew),
File 06 in RECORDS, then the hold in the records room's lee while Grid and Delta
trade fire, down the main stair and the dark west aisle, out under the dock shutter."""

SPEC = mk.MissionSpec(
    mid="m3", level_id="warehouse", out_yaml="content/missions/m3_derelict_warehouse.yaml",
    route=ROUTE, cpp_bot=CPP_BOT, bot_route=BOT_ROUTE, gun_hand=0, blade_hand=255,
    max_ticks=5250, bot_doc=BOT_DOC, header=HEADER,
    nav_start_removed=("entry_2", "dock_shutter"))


if __name__ == "__main__":
    sys.exit(mk.cli(build, SPEC))
