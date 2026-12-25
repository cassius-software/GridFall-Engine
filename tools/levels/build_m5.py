#!/usr/bin/env python3
"""Generate content/missions/m5_zero_hour_sanctum.yaml - LEVEL 6, ZERO HOUR SANCTUM (campaign m5).

    python3 tools/levels/build_m5.py                      # rewrite the YAML (and lint it)
    python3 tools/levels/build_m5.py --check              # exit 1 if the checked-in YAML is stale
    python3 tools/levels/build_m5.py --lint [-q]          # lint only
    python3 tools/levels/build_m5.py --cpp-route tests/m5_route.hpp [--verify]
    python3 tools/levels/build_m5.py --paths build/agent_m5/m5_paths.json
    python3 tools/levels/build_m5.py --navpaths           # dev aid: C++ AI path lengths (see nav_paths)

THE PITCH
  Zero hour. The Grid command tower stands over Rainline in the rain, its podium lit like an
  embassy, and somewhere inside it General Bentley Winters is watching the clock run down to the
  staged attack. Kira comes in the back way: the dark service yard, the loading dock, the bay
  where RAPTOR's armour is serviced - and on the bench there, the RAPTOR maintenance file (Winters
  File 11) with the codes to the maintenance shaft. The shaft runs through the lift core and lets
  her out under the atrium gallery, behind RAPTOR's line. She breaks the armoured boss (a
  Venom-dosed blade finisher shears the plating, the 12 ga does the rest), slips through the dark
  control room where File 12 lies on the shift desk, goes round the executive corridor to the
  sanctum's south door, and kills the General from behind with the blade while he watches the
  city through the glass. Delta Squad's Sheriff makes the arrest that ends the story.

LAYOUT (metres; +X east, +Z north, Y up). The tower podium and its grounds, 124 x 112 m.
  Ground storey 0..4.1 (slab 4.1-4.5), L2 4.5, L3 9.0, podium roof 13.5; the tower rises ~150 m.
  x[-62,-40]          SERVICE YARD: the service gate (SW, the spawn), containers on the rail
                      embankment wall, box trucks, the dock canopy, plant exhausts
  x[-40,-24] z[-26,-5]  LOADING DOCK: exterior platform 1.2 m, three 3 x 3.6 m roller doors
                      (the middle one up), receiving floor 1.2, racking, the stair down north
  x[-40,-24] z[-5,-2]   SERVICE CORRIDOR (its atrium door is badge-locked)
  x[-40,-30] z[-2,14]   RAPTOR'S MAINTENANCE BAY: the armour frame, plating racks, File 11
  x[-30,-24] z[1,2.6]   THE MAINTENANCE SHAFT through the lift core (entry_4 at the bay end)
  x[-40,-24] z[14,36]   PLANT ROOM: generators, the service stair to L2 (studio), a yard door
                      (the second way into the service wing, through the bay's north door)
  x[-24,2]   z[-26,12]  LOBBY (z<-12) + ATRIUM: security line, reception, the skybridge
                      (atrium_gantry) on its two columns, RAPTOR under it, galleries L2/L3,
                      escalators, the Grid monolith, an 18 m skylight
  x[2,8]     z[-26,18]  OPS CONCOURSE / STAFF SPINE: one straight run from the staff entrance in
                      the south facade to the executive corridor; the security office + armory
                      cage x[8,20], the motor pool hall x[20,40]
  x[8,28]    z[-10,12]  CONTROL ROOM (dark, tiered consoles, the video wall, File 12); the L2
                      observation deck + stair; SERVER HALL x[28,40]
  z[18,21]            EXECUTIVE CORRIDOR; the link corridor x[24,27] from the control room
  x[14,30]   z[21,36]   THE SANCTUM: the north glass (a terrace door in it: the front way, in his
                      eyeline), Winters, his desk, the south lockdown door (the back way); war
                      room W, exec lobby E; his detail's post (sanctum_guard_post) is outside
                      on the terrace by the helipad
  z[-52,-26]          FORECOURT: security gatehouse, barrier arms, bollards, reflecting pool,
                      flagpoles, the drop-off, the tank at the gate
  x[40,61]            MOTOR POOL under its canopy; z[36,46] NORTH TERRACE + HELIPAD (lz_roof);
                      z[46,52] the north road (roadblock_north); the canal beyond (boundary)

C++ DESIGN NOTES (src/ is fixed; the level is designed inside it)
  * nav_height 2.25: under every door head the AI uses (2.4 m) and over every floor it walks,
    so lintels never reach the nav ray; galleries, slabs and the skybridge are far above it.
    World (C++) walls stop at 4.5 m; upper storeys, slabs and roofs are studio boxes.
  * Every AI opening is >= 1.6 m and the grounds are a ring round the podium: every agent,
    patrol point, portal and trap portal is on one nav island (missionkit's [nav] line).
  * The C++ AI copies a path into a 16-point buffer (ai::AgentScratch::path; before r3 a longer path
    overran it, since r3 the AI keeps 16 points and re-plans): every patrol is a
    short straight line and --navpaths checks the long hunts (the elite detail's run from the
    terrace post to the spawn in the "Winters gunfire" test - 4 points along the terrace and down
    the yard - the cordon, the portals). The doors that would turn those hunts into a maze of
    corners (the corridor's motor pool exit) are locked steel.
  * C++ guards that stand still face +z (they spawn on an exact nav-cell centre and never turn):
    each post is placed so north is the way he should be watching. Walking is silent in the
    C++ sim, so the scripted player only has to stay out of the cones and the light.

Clean-room: written from scratch for this engine.
"""
from __future__ import annotations

import heapq
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from levelkit import Level, PAL  # noqa: E402
import missionkit as mk  # noqa: E402

PI = math.pi
NAV_H = 2.25        # the C++ AI's nav ray starts here: under every door head, over every floor
DH = 2.4            # door head of every opening the AI uses
WTOP = 4.5          # world (C++) walls stop here; upper storeys are studio boxes
CEIL = 4.1          # ground-storey ceiling
L2 = 4.5            # floors
L3 = 9.0
ROOF = 13.5
PARAPET = 14.6
DOCK = 1.2          # loading dock / receiving floor
# The browser opens entry_4 on File 11 only once its runtime opens studio `gates` whose opens_on is
# "intel:<file>" (requested from viewer/shared/gridfall_level.js, see the m5 result). Until then the
# studio drops entry_4 (the hatch hangs open) so the shaft - the stealth route - is always there.
BROWSER_GATE_ON_INTEL = True
TIER1, TIER2 = 0.18, 0.36   # control room tiers
EXT = 0.4           # exterior wall
INT = 0.2           # partition

# ---------------------------------------------------------------------------- material sheet (night)
C = {
    "asphalt":    [0.070, 0.074, 0.080],
    "asphalt_w":  [0.050, 0.055, 0.062],
    "puddle":     [0.030, 0.036, 0.044],
    "paving":     [0.34, 0.34, 0.35],
    "paving_dk":  [0.24, 0.24, 0.25],
    "kerb":       [0.50, 0.50, 0.49],
    "line":       [0.86, 0.86, 0.82],
    "line_y":     [0.86, 0.66, 0.12],
    "stone":      [0.28, 0.29, 0.31],
    "stone_lt":   [0.52, 0.53, 0.55],
    "stone_dk":   [0.15, 0.16, 0.18],
    "conc":       [0.40, 0.40, 0.39],
    "conc_dk":    [0.25, 0.25, 0.25],
    "precast":    [0.44, 0.43, 0.41],
    "glass_ext":  [0.09, 0.13, 0.16],
    "glass_int":  [0.36, 0.50, 0.56],
    "glass_dk":   [0.06, 0.08, 0.10],
    "mullion":    [0.18, 0.20, 0.22],
    "steel":      PAL["steel"],
    "steel_dk":   PAL["steel_dark"],
    "door_steel": PAL["door_steel"],
    "gunmetal":   [0.16, 0.17, 0.19],
    "plaster":    [0.74, 0.74, 0.72],
    "plaster_c":  [0.62, 0.65, 0.68],
    "ceiling":    [0.80, 0.80, 0.79],
    "terrazzo":   [0.72, 0.72, 0.70],
    "marble_dk":  [0.11, 0.11, 0.12],
    "epoxy":      [0.30, 0.33, 0.31],
    "epoxy_g":    [0.26, 0.28, 0.30],
    "carpet":     [0.14, 0.12, 0.11],
    "carpet_b":   [0.10, 0.12, 0.16],
    "walnut":     [0.32, 0.19, 0.11],
    "leather":    [0.09, 0.07, 0.06],
    "grid_blue":  [0.08, 0.15, 0.30],
    "grid_cyan":  [0.20, 0.72, 0.92],
    "grid_red":   [0.62, 0.07, 0.05],
    "screen":     [0.22, 0.50, 0.80],
    "screen_dim": [0.08, 0.20, 0.34],
    "screen_red": [0.75, 0.14, 0.09],
    "screen_amb": [0.85, 0.55, 0.12],
    "rack":       [0.07, 0.08, 0.09],
    "led_g":      [0.20, 0.90, 0.50],
    "led_r":      [0.95, 0.15, 0.10],
    "yellow":     PAL["yellow"],
    "hazard":     PAL["hazard_red"],
    "rust":       [0.36, 0.20, 0.12],
    "cont_a":     [0.10, 0.20, 0.36],
    "cont_b":     [0.42, 0.16, 0.10],
    "cont_c":     [0.34, 0.36, 0.34],
    "cont_d":     [0.20, 0.30, 0.22],
    "foliage":    PAL["foliage"],
    "bark":       PAL["bark"],
    "soil":       [0.12, 0.09, 0.07],
    "water":      [0.025, 0.040, 0.055],
    "rubber":     [0.05, 0.05, 0.05],
    "wood":       PAL["wood"],
    "cool":       PAL["light_cool"],
    "warm":       PAL["light_warm"],
    "sodium":     PAL["light_sodium"],
    "led":        [0.86, 0.93, 1.00],
    "blue_glow":  [0.36, 0.62, 1.00],
    "green_glow": [0.30, 1.00, 0.45],
    "amber":      [1.00, 0.62, 0.15],
    "beacon":     [1.00, 0.10, 0.06],
    "exit":       PAL["exit_red"],
    "win_lit":    [0.62, 0.66, 0.70],
    "win_warm":   [0.66, 0.54, 0.36],
    "sky_dk":     [0.10, 0.11, 0.13],
}


def col(c):
    if isinstance(c, str):
        return C[c] if c in C else PAL[c]
    return c


class SanctumLevel(Level):
    """levelkit.Level plus the top-level keys this mission keeps from its greybox (gridc reads rewards)."""

    extra_top = ""

    def to_yaml(self, header: str) -> str:
        text = super().to_yaml(header)
        marker = f'district: "{self.district}"\n'
        return text.replace(marker, marker + self.extra_top, 1)


# ---------------------------------------------------------------------------------------- helpers
def W(L, name, mn, mx, c, mat="concrete", flags=("solid",), prefix="box", **kw):
    """A world box (C++ + studio)."""
    return L.box(name, mn, mx, mat, flags, col(c), prefix=prefix, **kw)


def S(L, mn, mx, c, mat="drywall", solid=False, prefix="dress", flags=None, **kw):
    """A studio-only box (browser dressing; non-solid unless asked)."""
    fl = tuple(flags) if flags is not None else (("solid",) if solid else ())
    return L.box(None, mn, mx, mat, fl, col(c), studio=True, prefix=prefix, **kw)


def lamp(L, x, z, y, w=0.6, d=0.6, color="cool", world=False, kind="panel"):
    """An emissive lamp with its underside at y. kind: panel | head (a high mount, wide pool) |
    exit (a sign) | warn (a glow). world=True: a C++ stealth light too (light_level counts every
    light box within 10 m, by xz distance only), so the C++ lights sit where the stealth matters."""
    pre = {"panel": "lamp", "head": "lamp_head", "exit": "exit", "warn": "glow_warn"}[kind]
    return L.box(None, [x - w / 2, y, z - d / 2], [x + w / 2, y + 0.08, z + d / 2], "glass", ("light",), col(color),
                 studio=not world, prefix=pre)


def wall(L, prefix, axis, a0, a1, c, y0, y1, ops=(), t=INT, color="plaster", mat="drywall", studio=False,
         glass_col=None, door_col=None):
    """A wall along X (axis 'x', centred on z = c) or Z (axis 'z', centred on x = c), y0..y1.

    ops: (o0, o1, oy0, oy1[, kind]) along the wall, clipped to y0..y1:
      'door'   an open doorway        'gdoor'  a doorway with a glass transom (curtain walls)
      'glass'  a pane, world/studio as the wall   'sglass' a studio-only pane (C++ sees through)
      'shut'   a closed steel leaf     'hole'   a plain opening (same as door)
    """
    cc = col(color)
    gc = col(glass_col) if glass_col is not None else C["glass_int"]

    def emit(b0, b1, yy0, yy1, m=mat, k=cc, st=studio, pre=prefix, fl=("solid",)):
        if b1 - b0 < 0.001 or yy1 - yy0 < 0.001:
            return None
        if axis == "x":
            return L.box(None, [b0, yy0, c - t / 2], [b1, yy1, c + t / 2], m, fl, k, st, pre)
        return L.box(None, [c - t / 2, yy0, b0], [c + t / 2, yy1, b1], m, fl, k, st, pre)

    cur = a0
    for o in sorted(ops, key=lambda o: o[0]):
        o0, o1, oy0, oy1 = max(o[0], a0), min(o[1], a1), o[2], o[3]
        kind = o[4] if len(o) > 4 else "door"
        emit(cur, o0, y0, y1)
        lo, hi = max(y0, oy0), min(y1, oy1)
        emit(o0, o1, y0, lo)
        if kind == "gdoor":
            emit(o0, o1, hi, y1, m="glass", k=gc, pre=prefix + "_pane")
        else:
            emit(o0, o1, hi, y1)
        if kind == "glass":
            emit(o0, o1, lo, hi, m="glass", k=gc, pre=prefix + "_pane")
        elif kind == "sglass":
            emit(o0, o1, lo, hi, m="glass", k=gc, st=True, pre=prefix + "_pane")
        elif kind == "shut":
            emit(o0, o1, lo, hi, m="steel", k=col(door_col or "door_steel"), pre=prefix + "_door")
        cur = o1
    emit(cur, a1, y0, y1)


def band(a0, a1, n, w, sill, head, kind="sglass"):
    """n evenly spaced windows of width w between a0 and a1."""
    step = (a1 - a0) / n
    return [(a0 + step * (k + 0.5) - w / 2, a0 + step * (k + 0.5) + w / 2, sill, head, kind) for k in range(n)]


def mullions(L, axis, a0, a1, c, y0, y1, step=1.5, n_out=1.0, d=0.08, color="mullion", transoms=()):
    """Curtain-wall mullions (studio) on the face of a glazed wall; n_out is the outward side (+1/-1)."""
    k = max(1, int(round((a1 - a0) / step)))
    p0, p1 = c + n_out * 0.0, c + n_out * d
    lo, hi = min(p0, p1), max(p0, p1)
    for i in range(k + 1):
        a = a0 + (a1 - a0) * i / k
        if axis == "x":
            S(L, [a - 0.04, y0, lo], [a + 0.04, y1, hi], color, "steel", prefix="mull")
        else:
            S(L, [lo, y0, a - 0.04], [hi, y1, a + 0.04], color, "steel", prefix="mull")
    for y in transoms:
        if axis == "x":
            S(L, [a0, y - 0.04, lo], [a1, y + 0.04, hi], color, "steel", prefix="mull")
        else:
            S(L, [lo, y - 0.04, a0], [hi, y + 0.04, a1], color, "steel", prefix="mull")


def floor_patch(L, x0, x1, z0, z1, color, y=0.0, prefix="floor"):
    return S(L, [x0, y, z0], [x1, y + 0.012, z1], color, prefix=prefix)


def stripe(L, x0, x1, z0, z1, color="line", y=0.0):
    return S(L, [x0, y + 0.012, z0], [x1, y + 0.02, z1], color, prefix="mark")


def leaf(L, axis, a, c, side, w=0.9, h=DH - 0.05, color="door_steel"):
    """An open door leaf standing at 90 degrees at the jamb a of an opening in a wall at c
    (studio, non-solid). side: +1/-1, the room side it swings into."""
    if axis == "x":
        S(L, [a - 0.03, 0.0, c + (0.1 if side > 0 else -0.1 - w)], [a + 0.03, h, c + (0.1 + w if side > 0 else -0.1)],
          color, "steel", prefix="leaf")
    else:
        S(L, [c + (0.1 if side > 0 else -0.1 - w), 0.0, a - 0.03], [c + (0.1 + w if side > 0 else -0.1), h, a + 0.03],
          color, "steel", prefix="leaf")


def tree(L, prefix, x, z, h=7.0, r=2.0, world=True):
    L.box(None, [x - 0.18, 0, z - 0.18], [x + 0.18, h * 0.55, z + 0.18], "drywall", ("solid",), col("bark"),
          studio=not world, prefix=prefix + "_trunk")
    S(L, [x - r, h * 0.42, z - r], [x + r, h * 0.92, z + r], "foliage", prefix=prefix + "_crown")
    S(L, [x - r * 0.65, h * 0.85, z - r * 0.65], [x + r * 0.65, h * 1.08, z + r * 0.65], [0.13, 0.24, 0.10],
      prefix=prefix + "_crown")


def planter(L, x, z, w=1.6, d=1.6, h=0.9, world=True, shrub=True, color="stone"):
    L.box(None, [x - w / 2, 0, z - d / 2], [x + w / 2, h, z + d / 2], "concrete", ("solid", "cover"), col(color),
          studio=not world, prefix="planter")
    S(L, [x - w / 2 + 0.08, h, z - d / 2 + 0.08], [x + w / 2 - 0.08, h + 0.02, z + d / 2 - 0.08], "soil", prefix="soil")
    if shrub:
        S(L, [x - w / 2 + 0.15, h, z - d / 2 + 0.15], [x + w / 2 - 0.15, h + 0.75, z + d / 2 - 0.15], "foliage",
          prefix="shrub")


def bollard(L, x, z, h=1.0):
    S(L, [x - 0.11, 0, z - 0.11], [x + 0.11, h, z + 0.11], "stone_dk", "steel", solid=True, prefix="bollard")
    S(L, [x - 0.12, h - 0.16, z - 0.12], [x + 0.12, h - 0.1, z + 0.12], "steel", "steel", prefix="bollard_band")


def container(L, x0, z0, along_z=True, color="cont_a", y=0.0, world=True, length=12.19):
    w, h = 2.44, 2.59
    x1, z1 = (x0 + w, z0 + length) if along_z else (x0 + length, z0 + w)
    L.box(None, [x0, y, z0], [x1, y + h, z1], "steel", ("solid", "cover"), col(color), studio=not world, prefix="cont")
    # corrugation ribs and the door end (studio)
    if along_z:
        for k in range(1, int(length / 0.9)):
            zz = z0 + k * 0.9
            S(L, [x0 - 0.03, y + 0.1, zz - 0.05], [x0, y + h - 0.1, zz + 0.05], [c * 0.8 for c in col(color)],
              "steel", prefix="cont_rib")
            S(L, [x1, y + 0.1, zz - 0.05], [x1 + 0.03, y + h - 0.1, zz + 0.05], [c * 0.8 for c in col(color)],
              "steel", prefix="cont_rib")
    else:
        for k in range(1, int(length / 0.9)):
            xx = x0 + k * 0.9
            S(L, [xx - 0.05, y + 0.1, z0 - 0.03], [xx + 0.05, y + h - 0.1, z0], [c * 0.8 for c in col(color)],
              "steel", prefix="cont_rib")


def rail(L, axis, a0, a1, c, y, h=1.1, world=False, seethrough=True, color="steel_dk", glass=False):
    """A balustrade: glass panel + steel handrail (studio unless world)."""
    t = 0.05
    if axis == "x":
        mn, mx = [a0, y, c - t], [a1, y + h, c + t]
    else:
        mn, mx = [c - t, y, a0], [c + t, y + h, a1]
    if glass:
        L.box(None, mn, mx, "glass", ("solid",), col("glass_int"), studio=not world, prefix="balus",
              seethrough=True)
        if axis == "x":
            S(L, [a0, y + h, c - 0.04], [a1, y + h + 0.05, c + 0.04], color, "steel", prefix="handrail")
        else:
            S(L, [c - 0.04, y + h, a0], [c + 0.04, y + h + 0.05, a1], color, "steel", prefix="handrail")
    else:
        L.box(None, mn, mx, "steel", ("solid",), col(color), studio=not world, prefix="rail",
              seethrough=seethrough)


def screen_bank(L, x0, x1, z, y, facing, rows=2, h=0.42, color="screen"):
    """A console's monitor stack (studio, non-light so the room stays dark)."""
    n = max(1, int((x1 - x0) / 0.62))
    for r in range(rows):
        for k in range(n):
            a = x0 + (x1 - x0) * (k + 0.5) / n
            yy = y + r * (h + 0.04)
            c = color if (k + r) % 5 else "screen_red" if (k + r) % 10 == 0 else "screen_amb"
            S(L, [a - 0.28, yy, z - 0.02], [a + 0.28, yy + h, z + 0.02], c, "glass", prefix="mon")


# ============================================================================================ build
def build() -> Level:
    L = SanctumLevel("m5_zero_hour_sanctum", "grid_command_sanctum", bounds=[-62.0, 62.0, -60.0, 58.0],
                     spawn=[-57.0, 0.0, -49.0], spawn_yaw=0.0, nav_height=NAV_H)
    L.extra_top = ('cinematic_framework: "Save_the_Cat_A_Story"\n\n'
                   "pacing_beat_sheet:\n"
                   '  "0%_Infiltration": "the_service_yard_the_dock_and_the_maintenance_shaft"\n'
                   '  "33%_Boss": "raptor_under_the_skybridge"\n'
                   '  "66%_Shadow": "the_dark_control_room"\n'
                   '  "100%_Ending": "the_generals_back_and_the_sheriffs_warrant"\n\n'
                   "rewards:\n  intel: 500\n\n")
    _ground(L)
    _boundary(L)
    _forecourt(L)
    _motor_pool(L)
    _yard(L)
    _terrace(L)
    _podium_shell(L)
    _service_wing(L)
    _atrium(L)
    _east_wing(L)
    _sanctum(L)
    _upper_floors(L)
    _tower(L)
    _skyline(L)
    _gameplay(L)
    return L


# ------------------------------------------------------------------------------------------ ground
def _ground(L):
    W(L, "ground", [-62, -1.0, -60], [62, 0.0, 52], "asphalt", "bedrock")
    # canal (studio): the embankment drops to the water; the far bank and its quay
    S(L, [-80, -1.75, 52.0], [80, -1.65, 58.0], "water", "glass", prefix="canal")
    S(L, [-80, -1.75, 52.0], [80, 0.0, 52.35], "precast", "concrete", solid=True, prefix="quay")
    S(L, [-80, -1.75, 56.0], [80, 0.0, 66.0], "paving_dk", "concrete", solid=True, prefix="far_bank")
    # the avenue (south of the site line), the drive, the plaza paving, the yard, the north road
    floor_patch(L, -62, 62, -59.4, -52.6, "asphalt_w")
    for x in range(-58, 62, 6):
        stripe(L, x, x + 3.0, -56.1, -55.9)                          # avenue centre line
    floor_patch(L, -62, 62, -52.6, -51.4, "paving_dk")               # the site-line footpath
    floor_patch(L, -40, 40, -51.4, -26.0, "paving")                  # forecourt plaza
    floor_patch(L, 14.6, 29.4, -51.4, -36.0, "asphalt", 0.004)       # gate approach
    floor_patch(L, -24.0, 29.4, -36.0, -30.6, "asphalt", 0.004)      # the drive
    floor_patch(L, -24.0, 2.0, -30.6, -27.2, "asphalt", 0.004)       # drop-off lay-by
    for x0 in (-24.0, 14.6):
        S(L, [x0, 0.0, -30.75], [29.4 if x0 > 0 else 2.0, 0.15, -30.6], "kerb", "concrete", prefix="kerb")
    S(L, [-24.0, 0.0, -27.35], [2.0, 0.15, -27.2], "kerb", "concrete", prefix="kerb")
    for x in range(-22, 28, 4):
        stripe(L, x, x + 2.0, -33.4, -33.2)
    floor_patch(L, -61.4, -40.0, -51.4, 46.0, "asphalt_w")            # service yard
    floor_patch(L, 40.0, 61.4, -51.4, 46.0, "asphalt")                # motor pool
    floor_patch(L, -61.4, 61.4, 46.0, 51.8, "asphalt_w")              # north road
    for x in range(-58, 60, 6):
        stripe(L, x, x + 3.0, 48.9, 49.1)
    floor_patch(L, -40.0, 40.0, 36.0, 46.0, "paving_dk")              # north terrace deck
    # rain: standing water in the low spots (studio)
    for (x0, z0, w, d) in ((-56, -44, 3.2, 1.6), (-49, -31, 2.4, 3.0), (-45, -27.5, 3.6, 1.2), (-53, -12, 2.0, 4.0),
                           (-47, 4, 3.0, 2.2), (-30, -48, 4.0, 1.4), (6, -38, 3.0, 1.6), (24, -48, 2.2, 2.6),
                           (48, -30, 2.8, 1.8), (55, 8, 3.4, 2.0), (-20, 48, 4.0, 1.2), (30, 47, 3.0, 1.6),
                           (-12, -55, 5.0, 1.4), (20, -57, 4.0, 1.2)):
        S(L, [x0, 0.013, z0], [x0 + w, 0.016, z0 + d], "puddle", "glass", prefix="puddle")


# ---------------------------------------------------------------------------------------- boundary
def _boundary(L):
    # west: the precast security wall on the rail embankment, razor wire on top
    W(L, "west_wall", [-62.0, 0, -60.0], [-61.4, 3.6, 52.0], "precast")
    for z in range(-58, 52, 4):
        S(L, [-61.75, 3.6, z], [-61.65, 4.1, z + 0.08], "steel_dk", "steel", prefix="wire_post")
    S(L, [-61.85, 3.75, -60], [-61.55, 4.05, 52], [0.30, 0.31, 0.33], "steel", prefix="razor")
    S(L, [-75, -2.0, -60], [-62.0, 1.5, 58], [0.20, 0.19, 0.17], "concrete", prefix="embankment")
    for z in range(-56, 58, 18):
        S(L, [-68.2, 1.5, z], [-67.9, 9.0, z + 0.3], "steel_dk", "steel", prefix="catenary")
        S(L, [-70, 8.6, z], [-66, 8.8, z + 0.3], "steel_dk", "steel", prefix="catenary")
    # east: the neighbouring Grid logistics warehouse, its blank flank wall
    W(L, "east_wall", [61.4, 0, -60.0], [62.0, 8.0, 52.0], "precast")
    S(L, [62.0, 0, -60.0], [80.0, 12.0, 52.0], [0.22, 0.24, 0.26], "concrete", prefix="warehouse")
    # south: across the avenue, the shopfronts of Rainline's Sector 07 (a street wall)
    W(L, "avenue_wall", [-62.0, 0, -60.0], [62.0, 9.0, -59.4], "stone_dk")
    for k, x in enumerate(range(-60, 60, 8)):
        lit = k % 3 != 1
        S(L, [x + 0.6, 0.4, -59.45], [x + 6.8, 3.4, -59.38], "win_warm" if lit else "glass_dk", "glass", prefix="shop")
        S(L, [x + 0.4, 3.6, -59.5], [x + 7.0, 4.2, -59.3], "grid_blue" if k % 4 == 0 else "stone", prefix="awning")
        if lit:
            lamp(L, x + 3.7, -58.8, 3.5, 2.2, 0.15, "warm")
    # north: the canal railing (world: nothing crosses it)
    W(L, "canal_rail", [-61.4, 0, 51.9], [61.4, 1.1, 52.1], "steel_dk", "steel", seethrough=True)
    for x in range(-60, 62, 2):
        S(L, [x - 0.04, 0, 51.85], [x + 0.04, 1.15, 52.15], "steel_dk", "steel", prefix="baluster")
    # the site line: an anti-ram planter wall with three gates (service, pedestrian, vehicle)
    for k, (x0, x1) in enumerate(((-61.4, -60.0), (-54.0, -8.0), (-4.0, 14.6), (29.4, 61.4))):
        W(L, f"site_wall_{k}", [x0, 0, -52.6], [x1, 0.9, -51.4], "stone")
        S(L, [x0 + 0.1, 0.9, -52.5], [x1 - 0.1, 0.92, -51.5], "soil", prefix="soil")
        S(L, [x0 + 0.2, 0.9, -52.4], [x1 - 0.2, 1.5, -51.6], "foliage", prefix="hedge")
        # the steel security fence riding on it (studio)
        S(L, [x0, 0.9, -51.48], [x1, 3.0, -51.42], [0.30, 0.32, 0.34], "steel", solid=True, prefix="fence",
          seethrough=True)
        for x in range(int(math.ceil(x0)), int(x1), 3):
            S(L, [x - 0.05, 0.9, -51.5], [x + 0.05, 3.1, -51.4], "steel_dk", "steel", prefix="fence_post")
    # the service gate leaf stands slid open behind the west pier
    S(L, [-61.3, 0.0, -51.3], [-60.1, 2.6, -51.2], "steel_dk", "steel", solid=True, prefix="gate_leaf")
    # avenue lamps and parked cars (studio)
    for x in range(-50, 62, 20):
        S(L, [x - 0.1, 0, -53.2], [x + 0.1, 7.5, -53.0], "steel_dk", "steel", prefix="pole")
        lamp(L, x, -54.0, 7.3, 0.7, 0.4, "sodium", kind="head")
    for k, x in enumerate((-44.0, -30.0, -2.0, 38.0, 50.0)):
        c = ("cont_c", "grid_red", "steel_dk", "cont_a", "cont_d")[k]
        S(L, [x - 2.4, 0.25, -58.6], [x + 2.4, 1.0, -56.8], c, "steel", solid=True, prefix="parked")
        S(L, [x - 1.3, 1.0, -58.5], [x + 1.3, 1.45, -56.9], "glass_dk", "glass", solid=True, prefix="parked_cab")


# --------------------------------------------------------------------------------------- forecourt
def _forecourt(L):
    # yard / forecourt security fence with a staff gate
    W(L, "yard_fence_s", [-40.05, 0, -51.4], [-39.95, 2.6, -38.0], [0.30, 0.32, 0.34], "steel", seethrough=True)
    # (no fence stub by the facade: the yard gate runs from the fence end up to the building, so the AI's
    #  path from the lobby doors to the dock steps stays one straight line along the facade)
    # motor pool fence with its vehicle gate
    W(L, "pool_fence_s", [39.95, 0, -51.4], [40.05, 2.6, -40.0], [0.30, 0.32, 0.34], "steel", seethrough=True)
    W(L, "pool_fence_n", [39.95, 0, -34.0], [40.05, 2.6, -26.0], [0.30, 0.32, 0.34], "steel", seethrough=True)
    for x0, z0, z1 in ((-40.0, -51.4, -26.0), (40.0, -51.4, -26.0)):
        for z in range(int(z0) + 1, int(z1), 3):
            if (x0 < 0 and -38.0 < z < -29.0) or (x0 > 0 and -40.0 < z < -34.0):
                continue                                                # the staff gate / the vehicle gate
            S(L, [x0 - 0.06, 0, z - 0.06], [x0 + 0.06, 2.7, z + 0.06], "steel_dk", "steel", prefix="fence_post")

    # ---- the security gatehouse on its island between the in and out lanes ----
    S(L, [20.0, 0.0, -51.2], [24.0, 0.15, -44.8], "kerb", "concrete", prefix="island")
    wall(L, "gatehouse", "x", 20.6, 23.4, -49.9, 0.0, 2.8, [(21.0, 23.0, 1.0, 2.4, "glass")], t=0.2,
         color="stone_lt", mat="concrete", glass_col="glass_ext")
    wall(L, "gatehouse_n", "x", 20.6, 23.4, -46.1, 0.0, 2.8, [(21.0, 23.0, 1.0, 2.4, "glass")], t=0.2,
         color="stone_lt", mat="concrete", glass_col="glass_ext")
    wall(L, "gatehouse_w", "z", -50.0, -46.0, 20.7, 0.0, 2.8, [(-48.8, -47.2, 0.9, 2.4, "glass")], t=0.2,
         color="stone_lt", mat="concrete", glass_col="glass_ext")
    wall(L, "gatehouse_e", "z", -50.0, -46.0, 23.3, 0.0, 2.8, [(-48.6, -47.4, 0.0, 2.2, "shut")], t=0.2,
         color="stone_lt", mat="concrete")
    S(L, [20.4, 2.8, -50.2], [23.6, 3.0, -45.8], "stone_dk", prefix="gatehouse_roof")
    S(L, [21.0, 0.0, -49.6], [22.8, 0.8, -49.0], "gunmetal", solid=True, prefix="gate_desk")
    screen_bank(L, 21.1, 22.7, -49.1, 0.82, "+z", rows=1, h=0.34)
    lamp(L, 22.0, -48.0, 2.7, 0.8, 0.4, "cool")
    # the lane canopy on four columns, barrier arms down, road blockers lowered
    for x, z in ((14.9, -50.8), (29.1, -50.8), (14.9, -45.2), (29.1, -45.2)):
        W(L, None, [x - 0.25, 0, z - 0.25], [x + 0.25, 5.4, z + 0.25], "stone_dk", prefix="canopy_col")
    S(L, [14.4, 5.4, -51.3], [29.6, 5.8, -44.7], "stone_dk", "concrete", prefix="gate_canopy")
    S(L, [14.6, 5.25, -51.1], [29.4, 5.4, -44.9], [0.55, 0.56, 0.58], prefix="gate_soffit")
    lamp(L, 17.5, -48.0, 5.15, 1.2, 0.5, "led", world=True)
    lamp(L, 26.5, -48.0, 5.15, 1.2, 0.5, "led", world=True)
    for x0, x1 in ((15.2, 20.0), (24.0, 28.8)):
        S(L, [x0, 0.95, -48.3], [x1, 1.07, -48.2], "line", "steel", prefix="barrier_arm")
        for k in range(int((x1 - x0) / 0.6)):
            if k % 2 == 0:
                S(L, [x0 + 0.6 * k, 0.951, -48.31], [x0 + 0.6 * k + 0.6, 1.069, -48.19], "hazard", "steel",
                  prefix="barrier_band")
        S(L, [x0, 0.0, -47.2], [x1, 0.06, -46.4], "yellow", "steel", prefix="road_blocker")
    for x in (15.6, 28.4):
        S(L, [x - 0.15, 0.0, -48.5], [x + 0.15, 1.1, -48.0], "gunmetal", "steel", solid=True, prefix="barrier_post")
        lamp(L, x, -48.25, 1.15, 0.12, 0.12, "beacon", kind="warn")
    for x in (16.4, 17.8, 26.2, 27.6):
        S(L, [x - 0.4, 0.0, -52.0], [x + 0.4, 0.02, -51.6], "line", prefix="mark")

    # ---- the pedestrian checkpoint ----
    S(L, [-8.6, 0.0, -51.4], [-3.4, 0.12, -49.0], "paving_dk", "concrete", prefix="ped_apron")
    wall(L, "ped_booth", "z", -51.2, -48.6, -9.0, 0.0, 2.6, [(-50.6, -49.2, 1.0, 2.2, "glass")], t=0.2,
         color="stone_lt", mat="concrete", glass_col="glass_ext")
    S(L, [-10.2, 2.6, -51.4], [-2.8, 2.8, -48.4], "stone_dk", prefix="ped_canopy")
    for x in (-7.2, -6.0, -4.8):
        S(L, [x - 0.12, 0.0, -50.6], [x + 0.12, 1.0, -49.8], "steel", "steel", solid=True, prefix="turnstile")
    lamp(L, -6.0, -50.0, 2.5, 1.0, 0.4, "led")

    # ---- the reflecting pool, flagpoles, planters, benches ----
    W(L, "pool", [-34.0, 0, -47.0], [-18.0, 0.45, -39.0], "stone")
    S(L, [-33.7, 0.45, -46.7], [-18.3, 0.46, -39.3], "water", "glass", prefix="pool_water")
    for k in range(5):
        S(L, [-31.5 + k * 3.2, 0.3, -43.2], [-31.3 + k * 3.2, 0.9, -42.8], "led", "glass", prefix="jet")
    for k, x in enumerate((-4.0, 0.0, 4.0)):
        W(L, f"flagpole_{k}", [x - 0.08, 0, -44.08], [x + 0.08, 12.0, -43.92], "steel", "steel")
        S(L, [x + 0.08, 9.6, -44.0], [x + 2.4, 11.4, -43.97], "grid_blue" if k != 1 else "grid_red", prefix="flag")
    S(L, [-6.0, 0.0, -45.0], [6.0, 0.3, -43.0], "stone_lt", "concrete", solid=True, prefix="flag_plinth")
    for (x, z) in ((-12.0, -40.0), (-6.0, -36.9), (32.0, -38.0), (-36.0, -49.0), (36.0, -49.0)):
        planter(L, x, z, 2.4, 2.4, 0.8, shrub=False)
        tree(L, f"plaza_tree_{int(x)}_{int(-z)}", x, z, 7.5, 2.2)
    for x in range(-22, 2, 3):
        bollard(L, x + 0.5, -27.0)
    for x in range(-22, 28, 3):
        bollard(L, x + 0.5, -36.4)
    for x0 in (-28.0, -14.0):
        W(L, None, [x0, 0, -37.8], [x0 + 3.0, 0.45, -37.2], "stone_lt", flags=("solid", "cover"), prefix="bench")
    # the lobby canopy over the drop-off, on two columns
    for x in (-19.0, -5.0):
        S(L, [x - 0.3, 0, -30.3], [x + 0.3, 5.2, -29.7], "stone_dk", "concrete", solid=True, prefix="lobby_canopy_col")
    S(L, [-22.0, 5.2, -31.0], [-2.0, 5.6, -26.0], "stone_dk", "concrete", prefix="lobby_canopy")
    for x in (-18.0, -12.0, -6.0):
        lamp(L, x, -28.5, 5.1, 1.6, 0.3, "led")
    # floodlight masts (C++ lights: the forecourt is lit)
    for k, (x, z) in enumerate(((-24.0, -49.5), (8.0, -49.5), (34.0, -32.0), (-40.0, -38.35))):
        W(L, f"mast_{k}", [x - 0.15, 0, z - 0.15], [x + 0.15, 9.0, z + 0.15], "steel_dk", "steel")
        lamp(L, x, z, 9.0, 1.2, 0.5, "led", world=True, kind="head")
    # the Grid sign at the gate
    S(L, [30.0, 0.0, -50.8], [38.0, 2.2, -50.4], "stone_dk", "concrete", solid=True, prefix="sign_plinth")
    S(L, [30.4, 0.6, -50.85], [37.6, 1.8, -50.8], "grid_blue", "glass", prefix="sign")
    S(L, [33.4, 0.8, -50.87], [34.6, 1.6, -50.85], "grid_cyan", "glass", prefix="sign_logo")


# -------------------------------------------------------------------------------------- motor pool
def _motor_pool(L):
    # the canopy over two rows of bays, columns along its east and west edges
    for x in (40.8, 61.0):
        for z in (-46.0, -34.0, -22.0, -10.0):
            W(L, None, [x - 0.2, 0, z - 0.2], [x + 0.2, 6.0, z + 0.2], "steel_dk", "steel", prefix="pool_col")
    S(L, [40.4, 6.0, -46.4], [61.4, 6.3, -9.6], "gunmetal", "steel", prefix="pool_roof")
    for z in (-46.0, -34.0, -22.0, -10.0):
        S(L, [40.6, 5.5, z - 0.15], [61.2, 6.0, z + 0.15], "steel_dk", "steel", prefix="pool_truss")
    for z in (-40.0, -28.0, -16.0):
        lamp(L, 44.6, z, 5.4, 2.4, 0.3, "led")
        lamp(L, 57.6, z, 5.4, 2.4, 0.3, "led")
    lamp(L, 51.0, -34.0, 5.4, 1.2, 0.6, "led", world=True)
    lamp(L, 51.0, -16.0, 5.4, 1.2, 0.6, "led", world=True)
    for z in (-46.0, -34.0, -22.0, -10.0):
        stripe(L, 41.2, 48.2, z - 0.06, z + 0.06)
        stripe(L, 54.2, 61.0, z - 0.06, z + 0.06)
    for z in range(-44, -10, 3):
        stripe(L, 50.6, 51.4, z, z + 1.5, "line_y")
    # wheel stops at the bay heads
    for z in (-40.0, -28.0, -16.0):
        S(L, [60.6, 0, z - 1.2], [60.8, 0.12, z + 1.2], "kerb", "concrete", prefix="wheel_stop")
        S(L, [41.2, 0, z - 1.2], [41.4, 0.12, z + 1.2], "kerb", "concrete", prefix="wheel_stop")
    # fuel island, wash bay, the guard hut, tyre racks
    W(L, "fuel_island", [46.0, 0, -4.0], [48.0, 0.3, 4.0], "stone_lt")
    for z in (-2.5, 2.5):
        W(L, None, [46.4, 0.3, z - 0.4], [47.6, 1.8, z + 0.4], [0.62, 0.10, 0.08], "steel", prefix="pump")
    S(L, [44.5, 5.2, -6.0], [49.5, 5.5, 6.0], "gunmetal", "steel", prefix="fuel_canopy")
    for x, z in ((44.8, -5.6), (49.2, -5.6), (44.8, 5.6), (49.2, 5.6)):
        W(L, None, [x - 0.15, 0, z - 0.15], [x + 0.15, 5.2, z + 0.15], "steel_dk", "steel", prefix="fuel_col")
    lamp(L, 47.0, 0.0, 5.1, 2.0, 1.0, "led")
    wall(L, "pool_hut_s", "x", 55.0, 59.0, 0.1, 0.0, 2.8, [(56.0, 58.0, 1.0, 2.2, "glass")], color="stone_lt",
         mat="concrete", glass_col="glass_ext")
    wall(L, "pool_hut_n", "x", 55.0, 59.0, 3.9, 0.0, 2.8, color="stone_lt", mat="concrete")
    wall(L, "pool_hut_w", "z", 0.2, 3.8, 55.1, 0.0, 2.8, [(1.2, 2.8, 0.0, 2.2, "shut")], color="stone_lt",
         mat="concrete")
    wall(L, "pool_hut_e", "z", 0.2, 3.8, 58.9, 0.0, 2.8, color="stone_lt", mat="concrete")
    S(L, [54.8, 2.8, -0.1], [59.2, 3.0, 4.1], "stone_dk", prefix="hut_roof")
    lamp(L, 57.0, 2.0, 2.7, 0.6, 0.6, "cool")
    for k in range(4):
        W(L, None, [59.6, 0, 12.0 + k * 3.0], [61.2, 1.4, 14.0 + k * 3.0], "rubber", "steel", flags=("solid", "cover"),
          prefix="tyre_rack")
    # the jersey barriers at the motor pool's north exit
    for z in (20.0, 26.0):
        W(L, None, [42.0, 0, z], [47.0, 0.8, z + 0.6], "conc", flags=("solid", "cover"), prefix="jersey")


# -------------------------------------------------------------------------------------- service yard
def _yard(L):
    # containers stacked on the embankment wall (the stealth line up the yard)
    for k, (z0, c) in enumerate(((-46.0, "cont_a"), (-32.6, "cont_b"), (-19.2, "cont_c"), (-5.8, "cont_d"))):
        container(L, -61.2, z0, True, c)
        if k in (1, 2):
            container(L, -61.2, z0 + 0.2, True, ("cont_c", "cont_a")[k - 1], y=2.59, world=False)
    container(L, -61.2, 8.0, True, "cont_b")
    # dumpsters, pallets, the compactor: bunched against the compactor and the dock (cover by the wall),
    # so the yard's long north-south run stays one clear line (few corners for the C++ AI's paths)
    for k, (x, z) in enumerate(((-42.1, -0.3), (-44.3, -0.3), (-52.0, -24.0))):
        W(L, f"dumpster_{k}", [x - 0.9, 0, z - 0.75], [x + 0.9, 1.35, z + 0.75], "cont_d" if k % 2 else "steel_dk",
          "steel", flags=("solid", "cover"))
        S(L, [x - 0.95, 1.35, z - 0.8], [x + 0.95, 1.42, z + 0.8], "rubber", prefix="dumpster_lid")
    for k, (x, z) in enumerate(((-53.0, -28.0), (-54.3, -28.0), (-53.6, -26.6), (-45.8, 5.0), (-44.5, 5.0))):
        W(L, None, [x - 0.6, 0, z - 0.5], [x + 0.6, 1.2, z + 0.5], "wood", "drywall", flags=("solid", "cover"),
          prefix="pallet_stack")
    W(L, "compactor", [-44.4, 0, 1.0], [-41.0, 2.4, 4.0], "yellow", "steel", flags=("solid", "cover"))
    # plant exhausts / chillers on the plant room's west wall
    for k, z0 in enumerate((14.0, 19.0, 30.0)):
        W(L, f"chiller_{k}", [-45.5, 0, z0], [-41.0, 2.6, z0 + 4.0], [0.48, 0.50, 0.50], "steel",
          flags=("solid", "cover"))
        for j in range(4):
            S(L, [-45.2 + j * 1.1, 2.6, z0 + 0.4], [-44.4 + j * 1.1, 2.75, z0 + 3.6], "steel_dk", "steel",
              prefix="fan")
    # a guard shed by the service gate, a sodium pole
    W(L, "gate_shed", [-50.4, 0, -50.8], [-48.0, 2.6, -48.6], "stone_lt", flags=("solid", "cover"))
    S(L, [-50.6, 2.6, -51.0], [-47.8, 2.75, -48.4], "stone_dk", prefix="shed_roof")
    # the pole stands on the gate pier (inside the site wall's footprint) so it never splits the gateway
    W(L, "yard_pole", [-53.9, 0, -52.1], [-53.7, 6.5, -51.9], "steel_dk", "steel")
    lamp(L, -53.8, -51.2, 6.4, 0.6, 0.4, "sodium", world=True)
    W(L, "yard_pole_n", [-45.7, 0, 9.9], [-45.5, 7.0, 10.1], "steel_dk", "steel")
    lamp(L, -46.4, 10.0, 6.9, 0.6, 0.4, "sodium", world=True)
    # lane markings
    for z in range(-50, 44, 5):
        stripe(L, -57.1, -56.9, z, z + 2.4, "line_y")
    stripe(L, -54.0, -40.6, -24.8, -24.6, "line_y")


# ------------------------------------------------------------------------------------ north terrace
def _terrace(L):
    # the helipad (lz_roof): an 18 m concrete pad, the H, the perimeter lights
    S(L, [-17.0, 0.0, 35.4 + 0.6], [1.0, 0.03, 52.0 - 0.4], "conc", "concrete", prefix="helipad")
    S(L, [-17.0, 0.0, 36.0], [1.0, 0.04, 36.0], "conc", prefix="helipad")
    S(L, [-12.0, 0.03, 39.6], [-11.0, 0.04, 48.4], "line", prefix="heli_h")
    S(L, [-5.0, 0.03, 39.6], [-4.0, 0.04, 48.4], "line", prefix="heli_h")
    S(L, [-11.0, 0.03, 43.5], [-5.0, 0.04, 44.5], "line", prefix="heli_h")
    for k in range(16):
        a = 2 * PI * k / 16
        x, z = -8.0 + math.sin(a) * 6.6, 44.0 + math.cos(a) * 6.6
        S(L, [x - 0.12, 0.0, z - 0.12], [x + 0.12, 0.08, z + 0.12], "green_glow" if k % 2 else "amber", "glass",
          prefix="pad_light")
    lamp(L, -8.0, 44.0, 0.06, 0.3, 0.3, "green_glow", world=True, kind="warn")
    # garden beds and trees (cover), benches, a windsock
    # (the beds under the sanctum glass leave the General's terrace door clear; the lines from the road and
    # the detail's post to the exec lobby door stay open - fewer corners in the C++ AI's paths)
    for k, (x0, x1, z0, z1) in enumerate(((2.0, 10.0, 39.4, 40.8), (16.0, 21.0, 36.8, 37.9), (23.4, 27.0, 36.8, 37.9),
                                           (-36.0, -21.0, 38.0, 40.0), (17.5, 22.5, 44.4, 45.8),
                                           (-38.0, -30.0, 42.0, 44.0))):
        W(L, f"bed_{k}", [x0, 0, z0], [x1, 0.6, z1], "stone", flags=("solid", "cover"))
        S(L, [x0 + 0.1, 0.6, z0 + 0.1], [x1 - 0.1, 0.62, z1 - 0.1], "soil", prefix="soil")
        S(L, [x0 + 0.2, 0.6, z0 + 0.2], [x1 - 0.2, 1.3, z1 - 0.2], "foliage", prefix="shrub")
    for (x, z) in ((6.0, 40.1), (-28.0, 39.0)):
        tree(L, f"terrace_tree_{int(x)}", x, z, 6.5, 1.8)
    for x in (18.5, 25.7):
        tree(L, f"terrace_tree_{int(x)}", x, 37.35, 4.6, 1.0)
    S(L, [8.0, 0, 50.0], [8.1, 5.0, 50.1], "steel", "steel", solid=True, prefix="windsock")
    S(L, [8.1, 4.4, 49.9], [9.4, 4.8, 50.3], "amber", prefix="windsock_sock")
    # the General's detail: their post by the helipad (sanctum_guard_post), the sentry booth, the mark
    S(L, [13.6, 0.0, 44.5], [15.6, 2.5, 45.9], "stone_lt", "concrete", solid=True, prefix="sentry_booth")
    S(L, [13.5, 2.5, 44.4], [15.7, 2.65, 46.0], "stone_dk", prefix="sentry_roof")
    S(L, [13.62, 1.0, 44.47], [15.58, 2.1, 44.5], "glass_ext", "glass", prefix="sentry_glass")
    lamp(L, 14.6, 44.2, 2.45, 0.5, 0.25, "cool")
    for x in (5.5, 10.5):
        bollard(L, x, 45.4)
    stripe(L, 6.5, 9.5, 42.9, 43.1, "line_y")
    stripe(L, 6.5, 9.5, 44.9, 45.1, "line_y")
    # the north road: lamp posts on the quay, the roadblock chicane (roadblock_north)
    for x in (-36.0, -18.0, 12.0, 36.0):
        W(L, None, [x - 0.1, 0, 51.3], [x + 0.1, 7.0, 51.5], "steel_dk", "steel", prefix="road_pole")
        lamp(L, x, 50.6, 6.9, 0.6, 0.4, "sodium", world=x > 0, kind="head")
    W(L, "roadblock_a", [20.0, 0, 47.0], [23.0, 0.8, 47.6], "conc", flags=("solid", "cover"))
    W(L, "roadblock_b", [25.0, 0, 50.2], [28.0, 0.8, 50.8], "conc", flags=("solid", "cover"))
    S(L, [20.0, 0.8, 47.25], [23.0, 0.85, 47.35], "hazard", prefix="barrier_band")
    S(L, [25.0, 0.8, 50.45], [28.0, 0.85, 50.55], "hazard", prefix="barrier_band")


# ------------------------------------------------------------------------------------- podium shell
def _podium_shell(L):
    stone, glass = "stone", "glass_ext"
    up_band = lambda a0, a1, n, w: band(a0, a1, n, w, L2 + 0.9, L2 + 3.1) + band(a0, a1, n, w, L3 + 0.9, L3 + 3.1)  # noqa: E731

    # ---- south facade (z = -26) ----
    ops = [(-24.0, -15.0, 0.0, CEIL, "glass"), (-15.0, -13.2, 0.0, DH, "gdoor"), (-13.2, -9.8, 0.0, CEIL, "glass"),
           (-9.8, -8.0, 0.0, DH, "gdoor"), (-8.0, 2.0, 0.0, CEIL, "glass")]
    ops += [(3.2, 6.8, 0.0, DH, "gdoor")] + band(8.0, 20.0, 3, 2.8, 0.9, 2.7, "glass")     # the staff entrance
    ops += [(21.0, 25.0, 0.9, 2.7, "glass"), (26.0, 29.0, 0.0, DH, "gdoor"), (30.0, 39.0, 0.9, 2.7, "glass")]
    wall(L, "fac_s", "x", -40.0, 40.0, -25.8, 0.0, WTOP, ops, EXT, stone, "concrete", glass_col=glass)
    up = [(-24.0, 2.0, L2, ROOF - 0.3, "sglass")] + up_band(-39.0, -25.0, 4, 2.2) + up_band(3.0, 39.0, 9, 2.6)
    wall(L, "fac_s_up", "x", -40.0, 40.0, -25.8, WTOP, PARAPET, up, EXT, stone, "concrete", True, glass)
    mullions(L, "x", -24.0, 2.0, -26.0, 0.0, ROOF - 0.3, 1.5, -1, transoms=(CEIL, L2 + 0.1, L3, L3 + 0.1))
    mullions(L, "x", -24.0, 2.0, -25.6, 0.0, CEIL, 1.5, +1)
    leaf(L, "x", -13.2, -25.8, +1)
    leaf(L, "x", -8.0, -25.8, +1)
    S(L, [-12.9, 0.0, -26.8], [-10.1, 2.6, -24.8], "glass_int", "glass", prefix="revolving_drum", seethrough=True)
    S(L, [-13.0, 2.6, -26.9], [-10.0, 2.8, -24.7], "steel", "steel", prefix="revolving_cap")
    S(L, [-22.0, 3.0, -26.1], [-16.0, 3.8, -26.0], "grid_blue", "glass", prefix="facade_sign")
    leaf(L, "x", 3.2, -25.8, +1)
    leaf(L, "x", 6.8, -25.8, +1)
    S(L, [2.6, 2.9, -28.0], [7.4, 3.1, -26.0], "stone_dk", "concrete", prefix="staff_canopy")
    lamp(L, 5.0, -27.0, 2.85, 1.2, 0.3, "cool")
    S(L, [-21.6, 3.15, -26.12], [-16.4, 3.65, -26.1], "grid_cyan", "glass", prefix="facade_sign_letters")

    # ---- west facade (x = -40): the dock doors, the plant room ----
    dock_doors = [(-22.0, -19.0), (-16.0, -13.0), (-10.0, -7.0)]
    ops = []
    for k, (z0, z1) in enumerate(dock_doors):
        ops.append((z0, z1, DOCK, DOCK + 3.6, "door" if k == 1 else "shut"))
    # the plant room's yard door (open: the yard's way into the service wing, and the AI's)
    ops += [(25.5, 27.3, 0.0, DH)] + [(z, z + 2.4, 2.4, 3.6, "glass") for z in (15.6, 19.6, 30.6)]
    wall(L, "fac_w", "z", -26.0, 36.0, -39.8, 0.0, WTOP, ops, EXT, "precast", "concrete", glass_col="glass_dk",
         door_col="door_steel")
    up = [(z0, z1, WTOP, DOCK + 3.6, "door" if k == 1 else "shut") for k, (z0, z1) in enumerate(dock_doors)]
    up += band(-25.0, -2.0, 4, 2.2, L3 + 0.9, L3 + 3.1) + band(15.0, 35.0, 3, 2.2, L2 + 0.9, L2 + 3.1)
    wall(L, "fac_w_up", "z", -26.0, 36.0, -39.8, WTOP, PARAPET, up, EXT, "precast", "concrete", True, "glass_dk")
    # roller shutters: the drum over the open door, slats on the shut ones (studio)
    for k, (z0, z1) in enumerate(dock_doors):
        S(L, [-40.3, DOCK + 3.6, z0 - 0.1], [-39.9, DOCK + 4.1, z1 + 0.1], "gunmetal", "steel", prefix="shutter_drum")
        if k != 1:
            for j in range(12):
                y = DOCK + 0.15 + j * 0.3
                S(L, [-40.04, y, z0], [-40.0, y + 0.04, z1], "steel_dk", "steel", prefix="slat")
        S(L, [-40.1, DOCK + 3.85, (z0 + z1) / 2 - 0.3], [-40.0, DOCK + 4.05, (z0 + z1) / 2 + 0.3],
          "green_glow" if k == 1 else "led_r", "glass", prefix="dock_lamp")

    # ---- north facade (z = 36): plant louvres, the core, the war room, the sanctum glass, exec lobby ----
    ops = band(-38.0, -26.0, 3, 2.4, 2.0, 3.6, "glass")
    ops += [(2.0, 14.0, 0.0, CEIL, "glass"), (14.0, 21.76, 0.0, WTOP, "glass"), (21.76, 22.64, 0.0, DH, "gdoor"),
            (22.64, 30.0, 0.0, WTOP, "glass"), (30.4, 34.6, 0.9, 2.7, "glass"),
            (35.0, 37.0, 0.0, DH, "gdoor"), (37.4, 39.6, 0.9, 2.7, "glass")]
    wall(L, "fac_n", "x", -40.0, 40.0, 35.8, 0.0, WTOP, ops, EXT, stone, "concrete",
         glass_col=glass)
    up = [(14.0, 30.0, WTOP, L3 - 0.4, "sglass")] + up_band(-38.0, -26.0, 3, 2.2) + up_band(2.0, 14.0, 3, 2.6)
    up += up_band(30.0, 40.0, 2, 2.6)
    wall(L, "fac_n_up", "x", -40.0, 40.0, 35.8, WTOP, PARAPET, up, EXT, stone, "concrete", True, glass)
    mullions(L, "x", 14.0, 30.0, 36.0, 0.0, L3 - 0.4, 2.0, +1, transoms=(WTOP,))
    mullions(L, "x", 2.0, 14.0, 36.0, 0.0, CEIL, 2.0, +1)
    leaf(L, "x", 37.0, 35.8, +1)
    leaf(L, "x", 22.64, 35.8, +1, w=0.85)                      # the General's terrace door, a single glass leaf

    # ---- east facade (x = 40) ----
    ops = [(-21.0, -18.0, 0.0, DH, "gdoor"), (-25.0, -22.0, 0.9, 2.7, "glass"), (-12.4, -10.6, 0.0, DH, "shut")]
    ops += band(12.5, 17.5, 1, 2.6, 0.9, 2.7, "glass") + band(21.0, 30.0, 2, 2.6, 0.9, 2.7, "glass")
    ops += [(31.4, 33.4, 0.0, DH, "gdoor")]         # the exec lobby's side door onto the motor-pool drive
    wall(L, "fac_e", "z", -26.0, 36.0, 39.8, 0.0, WTOP, ops, EXT, stone, "concrete", glass_col=glass)
    up = up_band(-25.0, 35.0, 10, 2.6)
    wall(L, "fac_e_up", "z", -26.0, 36.0, 39.8, WTOP, PARAPET, up, EXT, stone, "concrete", True, glass)
    leaf(L, "z", -18.0, 39.8, -1)
    leaf(L, "z", 33.4, 39.8, -1)
    leaf(L, "z", 27.3, -39.8, +1)
    # the podium roof and its parapet cap (studio)
    for (x0, x1, z0, z1) in ((-40.0, 40.0, -26.0, 36.0),):
        S(L, [x0 - 0.1, PARAPET, z0 - 0.1], [x1 + 0.1, PARAPET + 0.15, z0 + 0.5], "stone_lt", prefix="coping")
        S(L, [x0 - 0.1, PARAPET, z1 - 0.5], [x1 + 0.1, PARAPET + 0.15, z1 + 0.1], "stone_lt", prefix="coping")
        S(L, [x0 - 0.1, PARAPET, z0], [x0 + 0.5, PARAPET + 0.15, z1], "stone_lt", prefix="coping")
        S(L, [x1 - 0.5, PARAPET, z0], [x1 + 0.1, PARAPET + 0.15, z1], "stone_lt", prefix="coping")
    # a stone plinth band round the ground storey (studio)
    for (a0, a1, c, axis, n) in ((-40.0, -24.0, -26.0, "x", -1), (2.0, 40.0, -26.0, "x", -1),
                                 (-26.0, 36.0, -40.0, "z", -1), (-26.0, 36.0, 40.0, "z", 1),
                                 (-40.0, 14.0, 36.0, "x", 1), (30.0, 40.0, 36.0, "x", 1)):
        lo, hi = (c, c + n * 0.06) if n > 0 else (c + n * 0.06, c)
        if axis == "x":
            S(L, [a0, 0, lo], [a1, 0.6, hi], "stone_dk", prefix="plinth")
            S(L, [a0, CEIL + 0.1, lo], [a1, L2 + 0.1, hi], "stone_lt", prefix="string_course")
        else:
            S(L, [lo, 0, a0], [hi, 0.6, a1], "stone_dk", prefix="plinth")
            S(L, [lo, CEIL + 0.1, a0], [hi, L2 + 0.1, a1], "stone_lt", prefix="string_course")


# ------------------------------------------------------------------------------------- service wing
def _service_wing(L):
    # ---- the exterior loading platform, its steps and canopy ----
    W(L, "dock_platform", [-43.5, 0, -24.0], [-40.0, DOCK, -5.0], "conc")
    S(L, [-43.55, DOCK - 0.04, -24.0], [-43.45, DOCK, -5.0], "yellow", "steel", prefix="dock_edge")
    # the steps hug the building corner: up them and straight on along the wall to the open roller door
    L.flight("dock_steps", "+z", -25.8, -42.0, -40.0, 0.0, DOCK, 6, 0.3, mat="concrete", color=col("conc"))
    S(L, [-42.15, 0.0, -25.8], [-42.05, DOCK + 1.0, -24.0], "yellow", "steel", solid=True, prefix="step_rail")
    for k, (z0, z1) in enumerate(((-22.0, -19.0), (-16.0, -13.0), (-10.0, -7.0))):
        for z in (z0 - 0.3, z1 + 0.05):
            S(L, [-43.75, 0.3, z], [-43.5, 1.1, z + 0.25], "rubber", "steel", solid=True, prefix="dock_bumper")
        S(L, [-41.0, DOCK - 0.01, z0 + 0.2], [-40.0, DOCK + 0.004, z1 - 0.2], "steel_dk", "steel", prefix="leveller")
    S(L, [-46.0, 5.6, -25.0], [-39.6, 5.85, -4.0], "gunmetal", "steel", prefix="dock_canopy")
    for z in (-24.8, -12.0, -4.2):
        S(L, [-45.9, 0, z - 0.1], [-45.7, 5.6, z + 0.1], "steel_dk", "steel", solid=True, prefix="canopy_post")
    lamp(L, -42.0, -14.5, 5.45, 0.8, 0.5, "sodium", world=True, kind="head")
    lamp(L, -42.0, -6.5, 5.45, 0.6, 0.4, "sodium")

    # ---- the dock hall: receiving floor at 1.2, the stair down to the service corridor ----
    STAIR = (-33.0, -31.2)
    L.slab("dock_floor", -39.6, -24.15, -25.6, -5.1, 0.0, DOCK, holes=[(STAIR[0], STAIR[1], -7.9, -5.1)],
           color=col("epoxy"))
    L.flight("dock_stair", "-z", -6.1, STAIR[0], STAIR[1], 0.0, DOCK, 6, 0.3, mat="concrete", color=col("conc"))
    for x in (STAIR[0] - 0.05, STAIR[1] + 0.05):
        W(L, None, [x - 0.05, DOCK, -7.9], [x + 0.05, DOCK + 1.1, -5.1], "yellow", "steel", prefix="stair_rail",
          seethrough=True)
    floor_patch(L, -39.6, -24.15, -25.6, -6.3, "epoxy_g", DOCK)
    for z in (-21.0, -15.0, -9.0):
        stripe(L, -39.6, -35.0, z - 0.05, z + 0.05, "line_y", DOCK)
    stripe(L, -35.0, -34.9, -25.0, -6.6, "line_y", DOCK)
    # pallet racking: two runs (2.7 m bays, 1.1 m deep), loads on the bottom beam as cover
    for run, (x0, x1) in enumerate(((-26.5, -25.4), (-30.6, -28.4))):
        z0, z1 = (-24.6, -11.1) if run == 0 else (-22.0, -11.2)
        nb = int(round((z1 - z0) / 2.7))
        for b in range(nb + 1):
            z = z0 + b * (z1 - z0) / nb
            for xx in (x0, x1):
                S(L, [xx - 0.05, DOCK, z - 0.05], [xx + 0.05, DOCK + 5.0, z + 0.05], [0.18, 0.30, 0.56], "steel",
                  solid=True, prefix="upright")
        for lvl in (DOCK + 1.6, DOCK + 3.2, DOCK + 4.8):
            S(L, [x0, lvl - 0.1, z0], [x1, lvl, z1], [0.82, 0.42, 0.10], "steel", prefix="beam")
        W(L, f"rack_load_{run}", [x0 + 0.05, DOCK, z0 + 0.1], [x1 - 0.05, DOCK + 1.4, z1 - 0.1], "wood", "drywall",
          flags=("solid", "cover"))
        for b in range(nb):
            za = z0 + b * (z1 - z0) / nb
            for lvl in (DOCK + 1.6, DOCK + 3.2):
                S(L, [x0 + 0.1, lvl, za + 0.15], [x1 - 0.1, lvl + 1.1, za + 1.25], [0.55, 0.45, 0.32], prefix="pallet")
                S(L, [x0 + 0.1, lvl, za + 1.4], [x1 - 0.1, lvl + 1.0, za + 2.5], [0.30, 0.32, 0.36], prefix="crate")
    # the forklift, pallet jack, cages of seized goods
    S(L, [-36.2, DOCK, -11.4], [-34.8, DOCK + 2.2, -9.0], "yellow", "steel", solid=True, prefix="forklift")
    S(L, [-36.1, DOCK, -12.6], [-35.95, DOCK + 2.0, -11.4], "steel_dk", "steel", solid=True, prefix="forklift_mast")
    W(L, "cage_a", [-38.6, DOCK, -25.2], [-36.2, DOCK + 2.2, -23.6], [0.30, 0.32, 0.34], "steel",
      flags=("solid", "cover"), seethrough=True)
    W(L, "cage_b", [-35.8, DOCK, -25.2], [-33.4, DOCK + 2.2, -23.6], [0.30, 0.32, 0.34], "steel",
      flags=("solid", "cover"), seethrough=True)
    # the dock office (glazed, NE corner)
    wall(L, "dock_off_w", "z", -9.6, -5.1, -27.8, DOCK, WTOP, [(-8.6, -6.8, DOCK, DOCK + 2.2, "door")], color="plaster")
    wall(L, "dock_off_s", "x", -27.8, -24.15, -9.6, DOCK, WTOP, [(-27.2, -24.6, DOCK + 0.9, DOCK + 2.3, "glass")],
         color="plaster")
    S(L, [-27.8, DOCK + 2.9, -9.6], [-24.15, DOCK + 3.0, -5.1], "ceiling", prefix="dock_off_ceil")
    S(L, [-26.8, DOCK, -7.2], [-24.4, DOCK + 0.75, -6.4], "steel_dk", solid=True, prefix="dock_desk")
    screen_bank(L, -26.6, -24.6, -6.5, DOCK + 0.77, "-z", rows=1, h=0.36)
    lamp(L, -26.0, -7.4, DOCK + 2.85, 1.0, 0.3, "cool")
    # work lights: warm pools down the hall, dark between them
    for z in (-21.0, -14.5, -8.0):
        lamp(L, -37.0, z, 6.2, 0.6, 0.6, "warm", kind="head")
    lamp(L, -27.5, -18.0, 6.2, 0.5, 0.5, "warm")
    lamp(L, -32.1, -5.5, 3.2, 0.3, 0.15, "exit", kind="exit")

    # ---- interior walls of the wing ----
    wall(L, "dock_n", "x", -39.6, -24.15, -5.0, 0.0, WTOP, [(STAIR[0], STAIR[1], 0.0, DH)], color="plaster_c",
         mat="concrete")
    wall(L, "cor_n", "x", -39.6, -24.15, -2.0, 0.0, WTOP, [(-32.8, -31.0, 0.0, DH)], color="plaster_c",
         mat="concrete")
    leaf(L, "x", -31.0, -2.0, +1)
    # RAPTOR's bay: the east wall carries entry_4, the maintenance-shaft hatch (File 11 opens it)
    wall(L, "bay_e", "z", -2.0, 14.0, -30.0, 0.0, WTOP, [(0.9, 2.7, 0.0, 2.6)], 0.3, color="conc_dk", mat="concrete")
    W(L, "entry_4", [-30.12, 0.0, 0.9], [-29.88, 2.6, 2.7], "door_steel", "steel")
    if not BROWSER_GATE_ON_INTEL:
        # the browser drops entry_4: its leaf hangs swung back into the bay against the wall
        S(L, [-31.85, 0.0, 2.72], [-30.15, 2.6, 2.8], "door_steel", "steel", prefix="hatch_leaf")
    S(L, [-29.86, 2.0, 1.2], [-29.82, 2.4, 2.4], "hazard", "steel", prefix="hatch_band")
    S(L, [-29.86, 1.1, 2.75], [-29.82, 1.5, 3.05], "led_r", "glass", prefix="hatch_keypad")
    wall(L, "bay_n", "x", -39.6, -30.15, 14.0, 0.0, WTOP, [(-38.0, -36.2, 0.0, DH)], color="conc_dk",
         mat="concrete")
    # the maintenance shaft: a 1.6 m passage through the lift core, out under the west gallery
    wall(L, "shaft_s", "x", -29.85, -24.15, 0.8, 0.0, WTOP, color="conc_dk", mat="concrete")
    wall(L, "shaft_n", "x", -29.85, -24.15, 2.8, 0.0, WTOP, color="conc_dk", mat="concrete")
    S(L, [-30.0, 2.6, 0.7], [-24.15, 2.8, 2.9], "conc_dk", "concrete", solid=True, prefix="shaft_ceil")
    for z in (0.95, 2.45):
        S(L, [-29.8, 2.2, z], [-24.3, 2.3, z + 0.2], "steel_dk", "steel", prefix="cable_tray")
    for x in (-28.5, -26.5):
        S(L, [x, 1.9, 0.91], [x + 0.06, 1.96, 0.93], "led_r", "glass", prefix="status_led")
    floor_patch(L, -29.85, -24.15, 0.9, 2.7, "conc_dk")
    # the riser room south of the shaft, the lift shafts north of it (closed)
    wall(L, "core_s", "x", -29.85, -24.15, -2.0, 0.0, WTOP, color="conc_dk", mat="concrete")
    wall(L, "core_n", "x", -29.85, -24.15, 14.0, 0.0, WTOP, color="conc_dk", mat="concrete")
    wall(L, "lift_div", "z", 2.9, 13.9, -27.0, 0.0, WTOP, color="conc_dk", mat="concrete")

    # ---- the service corridor ----
    floor_patch(L, -39.6, -24.15, -4.9, -2.1, "epoxy_g")
    S(L, [-39.6, 3.2, -4.9], [-24.15, 3.3, -2.1], "ceiling", prefix="cor_ceil")
    for x in (-37.0, -31.0, -26.0):
        lamp(L, x, -3.5, 3.15, 1.2, 0.2, "cool")
    S(L, [-39.6, 2.8, -2.4], [-24.15, 3.1, -2.15], "steel_dk", "steel", prefix="duct")
    S(L, [-24.32, 2.5, -3.8], [-24.3, 2.8, -3.2], "exit", "glass", prefix="badge_reader_red")

    # ---- RAPTOR's maintenance bay ----
    floor_patch(L, -39.6, -30.15, -1.9, 13.9, "epoxy")
    for z in (2.0, 9.0):
        stripe(L, -39.4, -30.4, z - 0.05, z + 0.05, "line_y")
    # the armour service frame: four posts, a top ring, the empty plating on its stand
    for x, z in ((-37.4, 4.4), (-34.0, 4.4), (-37.4, 7.8), (-34.0, 7.8)):
        W(L, None, [x - 0.12, 0, z - 0.12], [x + 0.12, 3.4, z + 0.12], "gunmetal", "steel", prefix="frame_post")
    S(L, [-37.5, 3.4, 4.3], [-33.9, 3.6, 7.9], "gunmetal", "steel", prefix="frame_ring")
    S(L, [-36.2, 0.0, 5.6], [-35.2, 0.15, 6.6], "steel_dk", "steel", prefix="suit_base")
    S(L, [-36.3, 0.9, 5.7], [-35.1, 2.3, 6.5], [0.20, 0.22, 0.24], "steel", prefix="suit_torso")
    S(L, [-36.0, 2.3, 5.85], [-35.4, 2.75, 6.35], [0.20, 0.22, 0.24], "steel", prefix="suit_helm")
    S(L, [-35.9, 2.45, 5.82], [-35.5, 2.55, 5.86], "led_r", "glass", prefix="suit_visor")
    for x0 in (-36.3, -35.4):
        S(L, [x0, 0.15, 5.8], [x0 + 0.5, 0.9, 6.4], [0.20, 0.22, 0.24], "steel", prefix="suit_leg")
    # plating racks along the west wall, tool chests, the workbench (File 11)
    for k, z0 in enumerate((-1.2, 3.0, 9.6)):
        W(L, f"plate_rack_{k}", [-39.5, 0, z0], [-38.8, 2.2, z0 + 3.0], "steel_dk", "steel",
          flags=("solid", "cover"))
        for j in range(5):
            S(L, [-38.8, 0.3 + j * 0.38, z0 + 0.2], [-38.7, 0.6 + j * 0.38, z0 + 2.8], [0.26, 0.28, 0.30], "steel",
              prefix="plate")
    # the workbench against the west wall between the plating racks (the bay's north-south aisle stays clear)
    W(L, "workbench", [-39.5, 0, 6.6], [-38.7, 0.92, 9.4], "steel", "steel", flags=("solid", "cover"))
    S(L, [-39.48, 0.92, 7.0], [-39.42, 1.4, 8.6], "screen_dim", "glass", prefix="bench_screen")
    S(L, [-39.2, 0.92, 7.8], [-38.8, 0.95, 8.3], [0.85, 0.82, 0.70], prefix="file_folder")
    for k, z in enumerate((10.4, 11.8)):          # against the east wall, clear of the hatch and the door line
        W(L, f"tool_chest_{k}", [-31.0, 0, z], [-30.2, 1.05, z + 1.2], "hazard", "steel", flags=("solid", "cover"))
    S(L, [-39.6, 5.6, 1.0], [-30.15, 5.9, 1.3], "yellow", "steel", prefix="crane_beam")
    S(L, [-39.6, 5.6, 11.0], [-30.15, 5.9, 11.3], "yellow", "steel", prefix="crane_beam")
    S(L, [-36.0, 4.6, 1.0], [-35.4, 5.6, 11.3], "yellow", "steel", prefix="crane_bridge")
    S(L, [-35.8, 3.8, 5.9], [-35.6, 4.6, 6.1], "steel_dk", "steel", prefix="crane_hook")
    lamp(L, -38.5, 8.4, 3.2, 0.3, 1.0, "cool", world=True)                   # the task light over the bench
    lamp(L, -31.0, 1.8, 2.5, 0.25, 0.12, "amber", kind="warn")               # the hatch's warning lamp
    S(L, [-39.55, 2.6, 6.0], [-39.5, 3.4, 9.0], "grid_blue", "glass", prefix="raptor_sign")
    S(L, [-39.5, 2.75, 6.6], [-39.48, 3.25, 8.4], "grid_red", "glass", prefix="raptor_sign_letters")

    # ---- the plant room (generators; the service stair to L2 for the vertical route) ----
    floor_patch(L, -39.6, -24.15, 14.1, 35.6, "conc_dk")
    for k, (x0, z0) in enumerate(((-35.6, 16.6), (-35.6, 20.6))):
        W(L, f"generator_{k}", [x0, 0, z0], [x0 + 6.0, 2.4, z0 + 3.0], [0.30, 0.34, 0.30], "steel",
          flags=("solid", "cover"))
        S(L, [x0 + 0.5, 2.4, z0 + 0.8], [x0 + 1.1, 4.6, z0 + 1.4], "steel_dk", "steel", prefix="exhaust")
    W(L, "chiller_in", [-38.4, 0, 30.0], [-32.0, 2.0, 34.0], [0.44, 0.46, 0.46], "steel", flags=("solid", "cover"))
    for x in (-36.0, -30.0):
        lamp(L, x, 22.0, 4.0, 1.2, 0.2, "cool")
    lamp(L, -26.0, 32.0, 4.0, 1.2, 0.2, "cool")
    wall(L, "plant_e", "z", 14.0, 35.6, -24.0, 0.0, WTOP, [(15.0, 16.8, 0.0, DH, "shut")], 0.3, color="conc_dk",
         mat="concrete")
    # the service stair: 25 risers of 0.18 up to the L2 gallery corridor
    L.flight("svc_stair", "+z", 18.0, -28.6, -25.0, 0.0, L2, 25, 0.28, mat="concrete", color=col("conc"), studio=True)
    S(L, [-28.7, 0.0, 18.0], [-28.6, L2 + 1.0, 25.0], "steel_dk", "steel", solid=True, prefix="stair_wall")


# -------------------------------------------------------------------------------------------- atrium
GANTRY = {"x0": -20.8, "x1": -1.2, "z0": -4.0, "z1": 0.6, "y0": 4.0, "y1": 4.5}


def _atrium(L):
    # ---- walls ----
    wall(L, "atr_w", "z", -25.6, 12.0, -24.0, 0.0, WTOP, [(-4.4, -2.6, 0.0, DH, "shut"), (1.0, 2.6, 0.0, 2.6)], 0.3,
         color="stone_lt", mat="concrete", door_col="door_steel")
    S(L, [-23.8, 0.0, 1.0], [-23.75, 2.6, 1.9], "steel_dk", "steel", prefix="grille")        # the service grille, open
    S(L, [-23.84, 2.62, 1.2], [-23.82, 2.82, 2.4], "exit", "glass", prefix="maint_sign")
    wall(L, "atr_n", "x", -23.85, 2.0, 12.0, 0.0, WTOP, [(-20.0, -14.5, 0.0, 3.2), (-7.5, -2.0, 0.0, 3.2)], 0.3,
         color="stone_lt", mat="concrete")
    wall(L, "lobby_e", "z", -25.6, 21.0, 2.0, 0.0, WTOP,
         [(-21.0, -19.2, 0.0, DH), (-3.0, -0.6, 0.0, DH), (13.2, 17.8, 0.0, DH)], 0.3, color="stone_lt",
         mat="concrete")
    leaf(L, "z", -19.2, 2.0, +1)
    wall(L, "liftlobby_n", "x", -23.85, 1.85, 21.0, 0.0, WTOP, color="stone", mat="concrete")
    wall(L, "liftlobby_w", "z", 12.15, 20.9, -24.0, 0.0, WTOP, color="stone", mat="concrete")
    wall(L, "core_e", "z", 21.0, 35.6, 2.0, 0.0, WTOP, color="stone", mat="concrete")

    # ---- floors ----
    floor_patch(L, -23.85, 1.85, -25.6, 11.85, "terrazzo")
    for z in range(-24, 12, 4):
        stripe(L, -23.85, 1.85, z - 0.03, z + 0.03, "marble_dk")
    for x in range(-22, 2, 4):
        stripe(L, x - 0.03, x + 0.03, -25.6, 11.85, "marble_dk")
    floor_patch(L, -14.0, -6.0, -6.0, 2.0, "marble_dk", 0.002)                  # the Grid seal in the floor
    S(L, [-11.2, 0.014, -3.2], [-8.8, 0.02, -0.8], "grid_cyan", "glass", prefix="seal")
    floor_patch(L, -23.85, 1.85, 12.15, 20.85, "terrazzo")

    # ---- the skybridge (atrium_gantry) on its two columns: RAPTOR's line runs under it ----
    g = GANTRY
    L.member("gantry_col_w", [-14.6, 0.0, -2.4], [-13.8, g["y0"], -1.6], hp=700, graph="atrium_frame",
             color=col("stone_lt"))
    L.member("gantry_col_e", [-6.2, 0.0, -2.4], [-5.4, g["y0"], -1.6], hp=700, graph="atrium_frame",
             color=col("stone_lt"))
    L.member("atrium_gantry", [g["x0"], g["y0"], g["z0"]], [g["x1"], g["y1"], g["z1"]], hp=3000, graph="atrium_frame",
             flags=["solid", "destructible", "structural"], supported_by=["gantry_col_w", "gantry_col_e"],
             color=col("stone"))
    # its studio skin: steel fascia, glass balustrades, the underside light strip
    S(L, [g["x0"], g["y0"] - 0.35, g["z0"] - 0.05], [g["x1"], g["y0"], g["z0"]], "steel_dk", "steel",
      prefix="gantry_fascia", falls_with="atrium_gantry")
    S(L, [g["x0"], g["y0"] - 0.35, g["z1"]], [g["x1"], g["y0"], g["z1"] + 0.05], "steel_dk", "steel",
      prefix="gantry_fascia", falls_with="atrium_gantry")
    for z in (g["z0"] + 0.05, g["z1"] - 0.05):
        S(L, [g["x0"], g["y1"], z - 0.04], [g["x1"], g["y1"] + 1.1, z + 0.04], "glass_int", "glass", solid=True,
          prefix="gantry_balus", seethrough=True, falls_with="atrium_gantry")
        S(L, [g["x0"], g["y1"] + 1.1, z - 0.04], [g["x1"], g["y1"] + 1.15, z + 0.04], "steel", "steel",
          prefix="gantry_handrail", falls_with="atrium_gantry")
    for x in (-14.2, -5.8):                                                        # column capitals
        S(L, [x - 0.6, g["y0"] - 0.5, -2.6], [x + 0.6, g["y0"], -1.4], "stone_lt", "concrete", prefix="capital")
    for k in range(3):
        S(L, [-12.4 + k * 2.8, 0.008, -2.6], [-11.6 + k * 2.8, 0.012, -0.4], "line_y", prefix="raptor_line")
    lamp(L, -10.0, -1.7, g["y0"] - 0.1, 3.6, 0.25, "cool", world=True)          # RAPTOR's lit line
    lamp(L, -17.6, -1.7, g["y0"] - 0.1, 2.0, 0.25, "cool")
    lamp(L, -3.4, -1.7, g["y0"] - 0.1, 2.0, 0.25, "cool")

    # ---- gallery columns, lobby columns ----
    for x in (-21.0, -1.0):
        for z in (-9.0, -6.5, 4.5, 9.0):
            # the skybridge-landing columns are browser-solid only: the C++ AI's lines across the atrium
            # stay straight (fewer string-pulled corners for the 16-point path buffer)
            L.box(None, [x - 0.3, 0, z - 0.3], [x + 0.3, WTOP, z + 0.3], "concrete", ("solid",), col("stone_lt"),
                  studio=abs(z) < 8.0, prefix="atr_col")
            S(L, [x - 0.3, WTOP, z - 0.3], [x + 0.3, ROOF - 0.4, z + 0.3], "stone_lt", "concrete", prefix="atr_col_up")
    for x in (-15.0, -7.0):
        for z in (-9.0, 9.0):
            W(L, None, [x - 0.3, 0, z - 0.3], [x + 0.3, WTOP, z + 0.3], "stone_lt", prefix="atr_col")
            S(L, [x - 0.3, WTOP, z - 0.3], [x + 0.3, ROOF - 0.4, z + 0.3], "stone_lt", "concrete", prefix="atr_col_up")
    for x in (-17.0, -10.0, -3.0):
        S(L, [x - 0.3, 0, -19.3], [x + 0.3, WTOP, -18.7], "stone_lt", "concrete", solid=True, prefix="lobby_col")

    # ---- cover on the atrium floor: planters, the monolith, benches, the kiosk ----
    for (x, z) in ((-17.5, -6.8), (-17.5, 6.0), (-4.6, -6.8)):
        planter(L, x, z, 1.8, 1.8, 0.9)
        tree(L, f"atr_tree_{int(-x)}_{int(z + 10)}", x, z, 5.5, 1.1, world=False)
    W(L, "monolith", [-11.0, 0, 5.4], [-9.0, 7.5, 6.6], "marble_dk", flags=("solid", "cover"))
    S(L, [-10.6, 3.0, 5.36], [-9.4, 4.6, 5.4], "grid_cyan", "glass", prefix="monolith_emblem")
    S(L, [-10.6, 3.0, 6.6], [-9.4, 4.6, 6.64], "grid_cyan", "glass", prefix="monolith_emblem")
    for (x0, z0, w, d) in ((-20.0, -2.6, 0.6, 2.4), (-14.0, 9.6, 3.0, 0.6), (-6.4, 9.6, 3.0, 0.6)):
        W(L, None, [x0, 0, z0], [x0 + w, 0.46, z0 + d], "walnut", "drywall", prefix="bench")
    W(L, "kiosk", [-16.0, 0, 1.6], [-14.8, 1.2, 3.0], "gunmetal", "steel", flags=("solid", "cover"))
    S(L, [-15.9, 1.2, 1.7], [-14.9, 1.75, 1.75], "screen", "glass", prefix="kiosk_screen")
    # the escalators to the north gallery (studio: the C++ walk stays on the ground)
    L.flight("escalator_up", "+z", 1.4, -3.6, -1.4, 0.0, L2, 25, 0.3, mat="steel", color=col("steel_dk"), studio=True)
    L.flight("escalator_dn", "+z", 1.4, -5.8, -3.6, 0.0, L2, 25, 0.3, mat="steel", color=col("gunmetal"), studio=True)
    for x in (-5.9, -3.6, -1.3):
        S(L, [x - 0.06, 0.0, 1.4], [x + 0.06, 1.0, 1.7], "glass_int", "glass", solid=True, prefix="esc_newel")
    S(L, [-6.0, 0.0, 1.0], [-1.2, 0.02, 1.4], "steel", prefix="esc_plate")

    # ---- the lobby: security line, reception, the Grid wall ----
    W(L, "xray_a", [-21.0, 0, -18.9], [-18.6, 1.6, -17.9], "stone_lt", "steel", flags=("solid", "cover"))
    W(L, "xray_b", [-3.4, 0, -18.9], [-1.0, 1.6, -17.9], "stone_lt", "steel", flags=("solid", "cover"))
    W(L, "barrier_w", [-23.85, 0, -18.5], [-21.0, 1.1, -18.3], "glass_int", "glass", seethrough=True)
    W(L, "barrier_e", [-1.0, 0, -18.5], [1.85, 1.1, -18.3], "glass_int", "glass", seethrough=True)
    for x in (-16.2, -14.4, -12.6, -10.8, -9.0, -7.2, -5.4):
        S(L, [x - 0.12, 0, -18.9], [x + 0.12, 1.0, -17.9], "steel", "steel", solid=True, prefix="turnstile")
        S(L, [x - 0.1, 1.0, -18.85], [x + 0.1, 1.02, -18.75], "green_glow", "glass", prefix="turnstile_led")
    W(L, "reception", [-16.5, 0, -15.6], [-10.5, 1.1, -14.7], "marble_dk", "concrete", flags=("solid", "cover"))
    S(L, [-16.6, 1.1, -15.7], [-10.4, 1.16, -14.6], "stone_lt", prefix="reception_top")
    screen_bank(L, -15.9, -11.1, -15.0, 1.16, "+z", rows=1, h=0.34)
    S(L, [-23.82, 0.6, -24.0], [-23.78, 3.8, -13.0], "grid_blue", "glass", prefix="grid_wall")
    S(L, [-23.78, 1.4, -20.0], [-23.76, 3.0, -17.0], "grid_cyan", "glass", prefix="grid_wall_logo")
    S(L, [-19.0, 3.2, 11.84], [-5.0, 4.0, 11.86], "grid_blue", "glass", prefix="atr_sign")
    S(L, [-16.0, 3.35, 11.83], [-8.0, 3.85, 11.84], "grid_cyan", "glass", prefix="atr_sign_letters")
    for x in range(-22, 2, 4):
        lamp(L, x + 1.0, -22.5, CEIL - 0.1, 0.4, 2.4, "led", world=(x == -14))
        lamp(L, x + 1.0, -15.5, CEIL - 0.1, 0.4, 2.4, "led")
    # the lift lobby: six lift doors, warm downlights
    for k, x in enumerate((-21.0, -17.0, -13.0, -9.0, -5.0, -1.0)):
        S(L, [x - 0.8, 0.0, 20.82], [x + 0.8, 2.4, 20.85], "steel", "steel", prefix="lift_door")
        S(L, [x - 0.1, 2.5, 20.82], [x + 0.1, 2.7, 20.84], "amber", "glass", prefix="lift_lamp")
        lamp(L, x, 16.5, CEIL - 0.1, 0.5, 0.5, "warm")
    # the atrium's own light: cold pendants high up (studio), the skylight glow
    for (x, z) in ((-16.0, -6.0), (-6.0, -6.0), (-16.0, 6.0), (-6.0, 6.0)):
        lamp(L, x, z, 12.0, 1.0, 1.0, "led", kind="head")
    lamp(L, -10.0, 7.5, CEIL - 0.1, 0.8, 0.8, "cool", world=True)                 # the monolith's pool
    for x in (-22.5, -0.5):
        for z in (-7.0, 7.0):
            lamp(L, x, z, CEIL - 0.1, 0.5, 0.5, "cool")
    lamp(L, -23.6, 3.2, 2.8, 0.3, 0.15, "exit", kind="exit")


# ------------------------------------------------------------------------------------------ east wing
def _east_wing(L):
    # ---- partitions ----
    wall(L, "conc_e", "z", -10.0, 18.0, 8.0, 0.0, WTOP, [(-8.5, -6.7, 0.0, DH)], 0.25,
         color="plaster_c", mat="concrete")
    leaf(L, "z", -6.7, 8.0, +1)
    # the staff spine: the concourse runs on south past the security office to the staff entrance
    wall(L, "sec_w", "z", -25.6, -13.0, 8.0, 0.0, WTOP, [(-17.2, -15.4, 0.0, DH)], 0.25, color="plaster_c",
         mat="concrete")
    leaf(L, "z", -15.4, 8.0, +1)
    wall(L, "scor_s", "x", 8.0, 39.6, -13.0, 0.0, WTOP, [(12.0, 13.8, 0.0, DH), (30.0, 31.8, 0.0, DH)],
         color="plaster_c", mat="concrete")
    wall(L, "scor_n", "x", 8.0, 39.6, -10.0, 0.0, WTOP, [(37.0, 38.8, 0.0, DH)], 0.25, color="plaster_c",
         mat="concrete")
    wall(L, "sec_e", "z", -25.6, -13.1, 20.0, 0.0, WTOP, color="plaster", mat="drywall")
    wall(L, "ctrl_e", "z", -9.9, 12.0, 28.0, 0.0, WTOP, [(-2.0, -0.2, 0.0, DH)], 0.25, color="plaster_c",
         mat="concrete")
    wall(L, "ctrl_n", "x", 8.1, 39.6, 12.0, 0.0, WTOP, [(24.6, 26.4, 0.0, DH)], 0.25, color="plaster_c",
         mat="concrete")
    for k, x in enumerate((20.0, 24.0, 27.0)):
        wall(L, f"band_{k}", "z", 12.1, 18.0, x, 0.0, WTOP, color="plaster", mat="drywall")
    wall(L, "exec_s", "x", 8.1, 39.6, 18.0, 0.0, WTOP, [(14.0, 15.8, 0.0, DH), (24.1, 26.9, 0.0, DH),
                                                         (33.0, 34.8, 0.0, DH)], color="walnut", mat="drywall")
    wall(L, "exec_n", "x", 2.15, 39.6, 21.0, 0.0, WTOP, [(6.0, 7.8, 0.0, DH), (21.0, 23.0, 0.0, 3.0),
                                                         (33.0, 34.8, 0.0, DH)], 0.3, color="walnut",
         mat="concrete")

    # ---- the ops concourse / staff spine (one straight run from the staff entrance to the exec corridor) ----
    floor_patch(L, 2.15, 7.9, -25.6, 17.9, "terrazzo")
    for z in (-23.0, -17.0, -9.0, -3.0, 3.0, 9.0, 15.0):
        lamp(L, 5.0, z, CEIL - 0.1, 2.0, 0.3, "led", world=(z == 15.0))
    S(L, [7.86, 1.0, -5.6], [7.9, 2.2, -2.0], "grid_blue", "glass", prefix="ops_sign")
    S(L, [7.85, 1.3, -5.2], [7.86, 1.9, -2.4], "grid_cyan", "glass", prefix="ops_sign_letters")
    lamp(L, 7.8, -7.6, 2.6, 0.15, 0.6, "exit", kind="exit")
    W(L, None, [2.2, 0, 9.0], [3.0, 1.1, 11.0], "gunmetal", "steel", flags=("solid", "cover"), prefix="ops_cabinet")

    S(L, [2.2, 2.6, -24.6], [2.24, 3.0, -23.0], "exit", "glass", prefix="staff_sign")
    # ---- security office + armory cage, the motor pool hall ----
    floor_patch(L, 8.15, 19.9, -25.6, -13.1, "carpet_b")
    W(L, "sec_desk", [13.6, 0, -18.0], [19.2, 0.78, -17.0], "gunmetal", "steel", flags=("solid", "cover"))
    screen_bank(L, 13.8, 19.0, -17.05, 0.8, "+z", rows=2, h=0.36)
    for (x0, x1) in ((8.15, 10.6), (11.8, 13.0)):
        S(L, [x0, 0.0, -21.65], [x1, 2.6, -21.55], [0.30, 0.32, 0.34], "steel", solid=True, prefix="armory_mesh",
          seethrough=True)
    S(L, [10.6, 2.2, -21.65], [11.8, 2.6, -21.55], [0.30, 0.32, 0.34], "steel", solid=True, prefix="armory_mesh",
      seethrough=True)
    S(L, [12.95, 0.0, -25.5], [13.05, 2.6, -21.55], [0.30, 0.32, 0.34], "steel", solid=True, prefix="armory_mesh",
      seethrough=True)
    W(L, "armory_rack", [8.3, 0, -25.4], [12.8, 1.9, -24.8], "steel_dk", "steel", flags=("solid", "cover"))
    for k in range(6):
        S(L, [8.5 + k * 0.7, 1.0, -24.8], [8.6 + k * 0.7, 1.8, -24.7], "rubber", "steel", prefix="rifle")
    for x in (11.0, 16.5):
        lamp(L, x, -20.0, CEIL - 0.1, 1.2, 0.3, "cool")
    for k in range(6):
        S(L, [14.2 + k * 0.9, 0, -25.55], [15.0 + k * 0.9, 1.9, -25.1], "steel", "steel", solid=True,
          prefix="locker")
    floor_patch(L, 20.1, 39.6, -25.6, -13.1, "terrazzo")
    W(L, "pool_counter", [30.0, 0, -18.8], [36.0, 1.1, -18.0], "stone_lt", "concrete", flags=("solid", "cover"))
    for x in (24.0, 30.0, 36.0):
        lamp(L, x, -20.0, CEIL - 0.1, 1.2, 0.3, "led")
    floor_patch(L, 8.0, 39.6, -12.9, -10.1, "terrazzo")
    for x in (12.0, 20.0, 28.0, 36.0):
        lamp(L, x, -11.5, CEIL - 0.1, 1.2, 0.3, "led")

    # ---- the control room: dark, tiered, the video wall ----
    floor_patch(L, 8.15, 27.85, -9.85, 11.85, "carpet")
    W(L, "tier_back", [8.15, 0, -9.85], [26.4, TIER2, -5.5], "carpet", "drywall")
    W(L, "tier_mid", [8.15, 0, -5.5], [26.4, TIER1, -1.0], "carpet", "drywall")
    S(L, [8.15, TIER2, -5.54], [26.4, TIER2 + 0.01, -5.5], "led", "glass", prefix="step_light")
    S(L, [8.15, TIER1, -1.04], [26.4, TIER1 + 0.01, -1.0], "led", "glass", prefix="step_light")
    # console rows, each split by a centre aisle
    for k, (z0, y0) in enumerate(((-3.4, TIER1), (1.6, 0.0), (6.6, 0.0))):
        for (x0, x1) in ((10.0, 16.8), (18.6, 25.0)):
            W(L, f"console_{k}_{int(x0)}", [x0, y0, z0], [x1, y0 + 0.76, z0 + 0.8], "gunmetal", "steel",
              flags=("solid", "cover"))
            screen_bank(L, x0 + 0.2, x1 - 0.2, z0 + 0.7, y0 + 0.78, "+z", rows=2, h=0.36,
                        color="screen" if k != 1 else "screen_dim")
            for j in range(int((x1 - x0) / 1.2)):
                S(L, [x0 + 0.3 + j * 1.2, y0, z0 - 0.75], [x0 + 0.85 + j * 1.2, y0 + 0.5, z0 - 0.2], "leather",
                  prefix="chair")
    W(L, "shift_desk", [10.5, TIER2, -8.6], [13.5, TIER2 + 0.76, -7.9], "walnut", "drywall", flags=("solid", "cover"))
    screen_bank(L, 10.7, 13.3, -8.55, TIER2 + 0.78, "+z", rows=1, h=0.36, color="screen_dim")
    S(L, [11.8, TIER2 + 0.76, -8.3], [12.3, TIER2 + 0.79, -8.0], [0.85, 0.82, 0.70], prefix="file_folder")
    # the video wall: a mosaic of panels, the zero-hour clock, the city map (non-light: the room is dark)
    for r in range(4):
        for k in range(10):
            x0 = 10.2 + k * 1.56
            c = "screen" if (k + r) % 3 else "screen_dim"
            if r == 3 and k in (4, 5):
                c = "screen_red"
            S(L, [x0, 1.0 + r * 1.3, 11.7], [x0 + 1.52, 2.26 + r * 1.3, 11.74], c, "glass", prefix="vwall")
    S(L, [16.4, 6.3, 11.66], [19.8, 6.9, 11.7], "screen_red", "glass", prefix="zero_clock")
    for x in (12.0, 18.0, 24.0):
        lamp(L, x, 11.2, 7.2, 0.4, 0.2, "blue_glow", kind="warn")                # the screens' glow
    lamp(L, 25.5, 11.7, 2.6, 0.6, 0.15, "exit", kind="exit")
    lamp(L, 8.3, -7.6, 2.6, 0.15, 0.6, "exit", kind="exit")
    # the observation deck (L2, studio) and its stair down the east aisle
    L.slab("obs_deck", 8.15, 27.85, -9.85, -6.4, CEIL, L2, color=col("conc"), studio=True)
    rail(L, "x", 8.15, 26.5, -6.4, L2, glass=True)
    L.flight("obs_stair", "-z", 0.6, 26.6, 27.8, 0.0, L2, 25, 0.28, mat="steel", color=col("steel_dk"), studio=True)
    S(L, [26.5, 0.0, -6.4], [26.6, L2 + 1.1, 0.6], "glass_int", "glass", solid=True, prefix="obs_stair_balus",
      seethrough=True)
    S(L, [8.15, 8.5, -9.85], [27.85, 8.6, 11.85], "ceiling", prefix="ctrl_ceil")
    S(L, [8.15, CEIL - 0.6, -6.6], [27.85, CEIL, -6.4], "steel_dk", "steel", prefix="obs_fascia")

    # ---- the server hall ----
    floor_patch(L, 28.15, 39.6, -9.85, 11.85, [0.42, 0.44, 0.46])
    for k, x0 in enumerate((30.4, 33.4, 36.4)):
        for (z0, z1) in ((-8.5, 0.0), (2.0, 10.5)):
            W(L, f"rack_{k}_{int(z0 + 9)}", [x0, 0, z0], [x0 + 1.2, 2.2, z1], "rack", "steel",
              flags=("solid", "cover"))
            for j in range(int((z1 - z0) / 0.6)):
                for side in (x0 - 0.01, x0 + 1.2):
                    S(L, [side, 0.4 + (j % 4) * 0.42, z0 + 0.15 + j * 0.6], [side + 0.01, 0.43 + (j % 4) * 0.42,
                      z0 + 0.25 + j * 0.6], "led_g" if j % 3 else "led_r", "glass", prefix="rack_led")
        lamp(L, x0 - 0.9, -4.0, 3.2, 0.3, 3.0, "blue_glow")
        lamp(L, x0 - 0.9, 6.0, 3.2, 0.3, 3.0, "blue_glow")
    S(L, [28.15, 3.4, -9.85], [39.6, 3.5, 11.85], "steel_dk", "steel", prefix="cable_ladder")

    # ---- the north band: briefing room, comms, the link corridor, staff room ----
    floor_patch(L, 8.15, 19.9, 12.15, 17.9, "carpet_b")
    W(L, "brief_table", [10.0, 0, 14.2], [18.0, 0.76, 15.8], "walnut", "drywall", flags=("solid", "cover"))
    lamp(L, 14.0, 15.0, CEIL - 0.1, 3.0, 0.4, "warm")
    floor_patch(L, 24.1, 26.9, 12.15, 17.9, "carpet")
    lamp(L, 25.5, 15.0, CEIL - 0.1, 0.4, 1.2, "warm")
    W(L, "comms_rack", [20.4, 0, 12.6], [23.6, 2.0, 13.4], "rack", "steel", flags=("solid", "cover"))
    floor_patch(L, 27.1, 39.6, 12.15, 17.9, "carpet_b")
    lamp(L, 33.0, 15.0, CEIL - 0.1, 1.2, 0.3, "cool")

    # ---- the executive corridor: walnut, warm cove light, the General's portraits ----
    floor_patch(L, 2.15, 39.6, 18.1, 20.85, "carpet")
    floor_patch(L, 2.15, 39.6, 19.2, 19.8, [0.30, 0.10, 0.08], 0.002)              # the runner
    S(L, [2.15, CEIL - 0.6, 18.1], [39.6, CEIL - 0.5, 18.4], "walnut", prefix="cove")
    S(L, [2.15, CEIL - 0.6, 20.6], [39.6, CEIL - 0.5, 20.85], "walnut", prefix="cove")
    for x in (5.0, 11.0, 17.0, 29.0, 37.0):
        lamp(L, x, 19.5, CEIL - 0.2, 0.3, 0.3, "warm", world=(x in (11.0, 29.0)))
    for x in (9.0, 15.5, 28.0, 36.5):
        S(L, [x - 0.6, 1.3, 20.82], [x + 0.6, 2.3, 20.84], [0.30, 0.24, 0.16], prefix="portrait")
    lamp(L, 22.0, 20.7, 3.1, 0.6, 0.15, "exit", kind="exit")


# ------------------------------------------------------------------------------------------ sanctum
WINTERS = (24.25, 32.75)      # an exact nav-cell centre: he never moves, never turns (+z: the glass)


def _sanctum(L):
    # walls: the war room glass (W), the exec lobby wall (E)
    wall(L, "sanct_w", "z", 21.15, 35.6, 14.0, 0.0, WTOP, [(21.6, 35.2, 0.0, CEIL, "glass")], 0.15, color="walnut",
         mat="drywall", glass_col="glass_int")
    wall(L, "sanct_e", "z", 21.15, 35.6, 30.0, 0.0, WTOP, [(26.0, 27.8, 0.0, DH)], 0.3, color="walnut",
         mat="concrete")
    mullions(L, "z", 21.6, 35.2, 13.92, 0.0, CEIL, 1.8, -1)
    # the lockdown door: a 2.0 m blast door in the south wall (stands open until he sees her)
    W(L, "sanctum_door", [21.0, 0.0, 20.8], [23.0, 3.0, 21.2], "door_steel", "steel")
    S(L, [20.6, 0.0, 21.15], [21.0, 3.2, 21.35], "gunmetal", "steel", prefix="blast_frame")
    S(L, [23.0, 0.0, 21.15], [23.4, 3.2, 21.35], "gunmetal", "steel", prefix="blast_frame")
    S(L, [20.6, 3.0, 21.15], [23.4, 3.2, 21.35], "gunmetal", "steel", prefix="blast_frame")
    S(L, [21.1, 3.25, 21.36], [22.9, 3.4, 21.4], "amber", "glass", prefix="lockdown_strip")
    # floor, ceiling, the panoramic glass looking north over Rainline
    floor_patch(L, 14.1, 29.85, 21.15, 35.6, "carpet")
    floor_patch(L, 18.0, 26.0, 28.5, 34.5, [0.22, 0.10, 0.08], 0.002)               # the rug
    S(L, [14.1, L3 - 0.5, 21.15], [29.85, L3 - 0.4, 35.6], "ceiling", prefix="sanct_ceil")
    for x in (17.0, 22.0, 27.0):
        S(L, [x - 1.6, L3 - 0.9, 23.0], [x + 1.6, L3 - 0.5, 34.0], "walnut", prefix="coffer")
    # the General's desk (winters_desk), his chair, the credenza, the conference table, sofas
    W(L, "winters_desk", [16.6, 0.0, 26.0], [19.8, 0.78, 27.0], "walnut", "drywall", flags=("solid", "cover"))
    S(L, [16.5, 0.78, 25.9], [19.9, 0.82, 27.1], "marble_dk", prefix="desk_top")
    S(L, [17.8, 0.0, 27.4], [18.6, 1.3, 28.1], "leather", solid=True, prefix="winters_chair")
    screen_bank(L, 16.9, 18.4, 26.2, 0.82, "-z", rows=1, h=0.34, color="screen_dim")
    W(L, "credenza", [15.0, 0.0, 21.5], [20.0, 0.9, 22.1], "walnut", "drywall", flags=("solid", "cover"))
    # the conference table stands off the line between his two doors (east and south)
    # (and leaves a walkway along the east wall to the glass)
    W(L, "conf_table", [26.0, 0.0, 29.4], [28.0, 0.76, 33.4], "walnut", "drywall", flags=("solid", "cover"))
    for z in (29.9, 31.1, 32.3):
        S(L, [25.4, 0, z], [25.9, 0.9, z + 0.5], "leather", prefix="chair")
        S(L, [28.1, 0, z], [28.6, 0.9, z + 0.5], "leather", prefix="chair")
    S(L, [14.6, 0.0, 31.0], [15.6, 0.8, 34.5], "leather", solid=True, prefix="sofa")
    S(L, [16.6, 0.0, 32.2], [18.0, 0.42, 33.6], "marble_dk", solid=True, prefix="coffee_table")
    S(L, [14.6, 0.0, 24.2], [15.4, 1.4, 25.0], "stone_lt", "concrete", solid=True, prefix="sabre_plinth")
    S(L, [14.65, 1.4, 24.25], [15.35, 2.0, 24.95], "glass_int", "glass", solid=True, prefix="sabre_case",
      seethrough=True)
    # the wall of the war: Rainline's map with the zero-hour targets, the Grid standard
    S(L, [15.0, 1.0, 21.37], [20.0, 3.6, 21.41], [0.12, 0.16, 0.20], prefix="war_map")
    for (x, y) in ((16.0, 2.1), (17.4, 2.8), (18.9, 1.7), (19.2, 3.1)):
        S(L, [x, y, 21.41], [x + 0.12, y + 0.12, 21.43], "screen_red", "glass", prefix="map_target")
    S(L, [29.6, 0, 22.0], [29.7, 3.4, 22.1], "steel", "steel", prefix="standard_pole")
    S(L, [28.4, 2.0, 22.04], [29.6, 3.3, 22.06], "grid_blue", prefix="standard")
    # light: the desk lamp (C++ light: the only warm pool), a cool cove, the city through the glass
    S(L, [17.0, 0.82, 26.3], [17.15, 1.3, 26.45], "steel", "steel", prefix="desk_lamp_stem")
    lamp(L, 17.08, 26.38, 1.3, 0.35, 0.3, "warm", world=True)
    for x in (16.0, 28.0):
        lamp(L, x, 34.8, L3 - 0.6, 0.4, 0.4, "cool")
    lamp(L, 22.0, 23.0, L3 - 0.6, 0.5, 0.5, "warm")

    # ---- the war room (W) ----
    floor_patch(L, 2.15, 13.9, 21.15, 35.6, "carpet_b")
    W(L, "war_table", [5.0, 0.0, 26.0], [11.0, 0.9, 30.0], "gunmetal", "steel", flags=("solid", "cover"))
    S(L, [5.2, 0.9, 26.2], [10.8, 0.93, 29.8], "screen", "glass", prefix="war_table_screen")
    lamp(L, 8.0, 28.0, CEIL - 0.1, 3.0, 2.0, "blue_glow")
    S(L, [2.2, 1.0, 24.0], [2.24, 3.6, 33.0], "screen_dim", "glass", prefix="war_screens")
    S(L, [2.15, CEIL, 21.15], [13.9, CEIL + 0.1, 35.6], "ceiling", prefix="war_ceil")

    # ---- the exec lobby: the secretary, the detail's gun locker, the terrace door ----
    floor_patch(L, 30.15, 39.6, 21.15, 35.6, "terrazzo")
    W(L, "sec_post", [36.0, 0.0, 24.0], [39.4, 1.1, 25.0], "marble_dk", "concrete", flags=("solid", "cover"))
    screen_bank(L, 36.2, 39.2, 24.95, 1.12, "+z", rows=2, h=0.34)
    W(L, "gun_locker", [38.8, 0.0, 28.0], [39.5, 2.1, 31.0], "steel_dk", "steel", flags=("solid", "cover"))
    W(L, "secretary_desk", [31.0, 0.0, 30.0], [33.4, 0.76, 31.0], "walnut", "drywall", flags=("solid", "cover"))
    for x in (33.0, 37.0):
        lamp(L, x, 28.0, CEIL - 0.1, 1.2, 0.3, "cool", world=(x == 33.0))
    S(L, [30.15, CEIL, 21.15], [39.6, CEIL + 0.1, 35.6], "ceiling", prefix="exec_ceil")


# ------------------------------------------------------------------------------------ upper floors
def _upper_floors(L):
    """Studio-only: the L2 / L3 slabs, the gallery ring round the atrium void, the roof and skylight.
    L2 is reachable (the service stair, the escalators): west gallery -> skybridge -> east gallery ->
    the corridor over the concourse -> the control room's observation deck."""
    void = (-21.0, -1.0, -9.0, 9.0)
    svc = (-28.6, -25.0, 18.0, 25.0)                     # the service stair's well in the plant room
    esc = (-5.8, -1.4, 1.4, 9.0)                         # the escalator well
    obs = (8.15, 27.85, -9.85, -6.4)                     # the control room's double height (deck below)
    ctrl = (8.15, 27.85, -6.4, 11.85)
    sanct = (14.0, 30.0, 21.0, 36.0)
    dock = (-40.0, -24.0, -26.0, -5.0)                   # the dock hall is 6.5 m clear
    bay = (-40.0, -30.0, -2.0, 14.0)                     # RAPTOR's bay is double height
    L.slab("l2", -40.0, 40.0, -26.0, 36.0, CEIL, L2, holes=[void, svc, esc, obs, ctrl, sanct, dock, bay],
           color=col("conc"), studio=True)
    L.slab("dock_roof", -40.0, -24.0, -26.0, -5.0, 6.5, 6.9, color=col("conc"), studio=True)
    L.slab("bay_roof", -40.0, -30.0, -2.0, 14.0, 6.5, 6.9, color=col("conc"), studio=True)
    L.slab("l3", -40.0, 40.0, -26.0, 36.0, L3 - 0.4, L3, holes=[void], color=col("conc"), studio=True)
    L.slab("roof", -40.0, 40.0, -26.0, 36.0, ROOF - 0.4, ROOF, holes=[void], color=col("conc_dk"), studio=True)
    # gallery floors (terrazzo), balustrades round the void, the skybridge landings left open
    g = GANTRY
    for y in (L2, L3):
        floor_patch(L, -24.0, 2.0, -26.0, -9.0, "terrazzo", y)
        floor_patch(L, -24.0, 2.0, 9.0, 21.0, "terrazzo", y)
        floor_patch(L, -24.0, -21.0, -9.0, 9.0, "terrazzo", y)
        floor_patch(L, -1.0, 2.0, -9.0, 9.0, "terrazzo", y)
        rail(L, "x", -21.0, -1.0, -9.0, y, glass=True)
        rail(L, "x", -21.0, -5.8 if y == L2 else -1.0, 9.0, y, glass=True)
        for x in (-21.0, -1.0):
            if y == L2:
                rail(L, "z", -9.0, g["z0"], x, y, glass=True)
                rail(L, "z", g["z1"], 9.0, x, y, glass=True)
            else:
                rail(L, "z", -9.0, 9.0, x, y, glass=True)
        for x in (-20.0, -12.0, -4.0):
            lamp(L, x, -10.5, (L3 - 0.55) if y == L2 else (ROOF - 0.55), 0.4, 0.4, "cool")
    # L2 walls (studio): the gallery ring's outer walls, the stair landing, the corridor over the
    # concourse to the observation deck; the rest of L2 is offices behind glass fronts
    # (l2_w runs on past the landing to the office partition at z 27, and the landing's south wall is
    #  blind: the stair landing is a closed lobby, so the unfinished L2 plate beyond is never walkable)
    wall(L, "l2_w", "z", -26.0, 27.1, -24.0, L2, L3 - 0.4, [(14.0, 16.0, L2, L2 + DH)], 0.3, color="stone_lt",
         mat="concrete", studio=True)
    wall(L, "l2_land_s", "x", -30.0, -24.0, 13.0, L2, L3 - 0.4, (), 0.2, color="plaster", studio=True)
    wall(L, "l2_land_w", "z", 13.0, 26.0, -30.0, L2, L3 - 0.4, color="plaster", studio=True)
    wall(L, "l2_land_n", "x", -30.0, -24.0, 26.0, L2, L3 - 0.4, color="plaster", studio=True)
    wall(L, "l2_n", "x", -24.0, 2.0, 21.0, L2, L3 - 0.4, band(-23.0, 1.0, 6, 2.6, L2 + 0.0, L2 + DH, "sglass"),
         0.3, color="stone_lt", mat="concrete", studio=True)
    wall(L, "l2_e", "z", -26.0, 21.0, 2.0, L2, L3 - 0.4, [(-9.6, -7.0, L2, L2 + DH)] +
         band(-25.0, -12.0, 3, 2.6, L2, L2 + DH, "sglass") + band(-4.0, 20.0, 5, 2.6, L2, L2 + DH, "sglass"),
         0.3, color="stone_lt", mat="concrete", studio=True)
    wall(L, "l2_cor_s", "x", 2.0, 8.15, -10.0, L2, L3 - 0.4, color="plaster", studio=True)
    wall(L, "l2_cor_n", "x", 2.0, 8.15, -6.4, L2, L3 - 0.4, color="plaster", studio=True)
    wall(L, "l2_obs_w", "z", -10.0, 12.0, 8.0, L2, L3 - 0.4, [(-9.6, -6.8, L2, L2 + DH)], 0.25, color="plaster_c",
         studio=True)
    for k, x in enumerate((-20.0, -14.0, -6.0, 0.0)):
        lamp(L, x, 18.0, L3 - 0.5, 1.2, 0.3, "cool")
    lamp(L, 5.0, -8.2, L3 - 0.5, 1.2, 0.3, "cool")
    lamp(L, -27.0, 19.5, L3 - 0.5, 1.2, 0.3, "cool")
    _l2_offices(L)
    # the upper storeys of the control room / dock / bay / sanctum shells (studio walls)
    wall(L, "ctrl_up_e", "z", -10.0, 12.0, 28.0, WTOP, L3 - 0.4, color="plaster_c", studio=True)
    wall(L, "ctrl_up_n", "x", 8.0, 28.0, 12.0, WTOP, L3 - 0.4, color="plaster_c", studio=True)
    wall(L, "ctrl_up_s", "x", 8.0, 28.0, -10.0, WTOP, L3 - 0.4, color="plaster_c", studio=True)
    wall(L, "dock_up_e", "z", -26.0, -5.0, -24.0, WTOP, 6.5, (), 0.3, color="plaster_c", studio=True)
    wall(L, "dock_up_n", "x", -40.0, -24.0, -5.0, WTOP, 6.5, color="plaster_c", studio=True)
    wall(L, "bay_up_e", "z", -2.0, 14.0, -30.0, WTOP, 6.5, (), 0.3, color="conc_dk", studio=True)
    wall(L, "bay_up_n", "x", -40.0, -30.0, 14.0, WTOP, 6.5, color="conc_dk", studio=True)
    wall(L, "bay_up_s", "x", -40.0, -30.0, -2.0, WTOP, 6.5, color="conc_dk", studio=True)
    wall(L, "sanct_up_w", "z", 21.0, 36.0, 14.0, WTOP, L3 - 0.4, color="walnut", studio=True)
    wall(L, "sanct_up_e", "z", 21.0, 36.0, 30.0, WTOP, L3 - 0.4, (), 0.3, color="walnut", studio=True)
    wall(L, "sanct_up_s", "x", 14.0, 30.0, 21.0, WTOP, L3 - 0.4, (), 0.3, color="walnut", studio=True)
    # the clerestory and the skylight over the void
    for (a0, a1, c, axis) in ((-21.0, -1.0, -9.0, "x"), (-21.0, -1.0, 9.0, "x"), (-9.0, 9.0, -21.0, "z"),
                              (-9.0, 9.0, -1.0, "z")):
        wall(L, f"clere_{axis}{int(c)}", axis, a0, a1, c, ROOF, 17.0, band(a0, a1, 6, 2.4, ROOF + 0.4, 16.6, "sglass"),
             0.3, color="stone_lt", mat="concrete", studio=True, glass_col="glass_ext")
    S(L, [-21.15, 17.0, -9.15], [-0.85, 17.1, 9.15], "glass_ext", "glass", prefix="skylight")
    for x in range(-20, 0, 2):
        S(L, [x - 0.05, 17.0, -9.0], [x + 0.05, 17.4, 9.0], "steel_dk", "steel", prefix="skylight_rib")
    # rooftop plant (studio)
    for (x0, z0, w, d, h) in ((-36.0, 20.0, 8.0, 10.0, 3.2), (10.0, -20.0, 10.0, 6.0, 2.6), (30.0, 0.0, 6.0, 12.0, 3.0)):
        S(L, [x0, ROOF, z0], [x0 + w, ROOF + h, z0 + d], [0.36, 0.38, 0.38], "steel", prefix="roof_plant")


def _l2_offices(L):
    """Studio-only: the night-dark Grid offices behind the L2 gallery glass (l2_n, l2_e). Partitions
    close each office strip so the glass looks into rooms, not onto the open L2 plate; workstations
    face the glass with their monitors left on standby (non-light: the offices stay dark)."""
    y = L2
    # partitions: the east strip over the concourse (x 2..8) and the north band over the core (z 21..27)
    wall(L, "l2_off_e_s", "z", -26.0, -10.0, 8.0, y, L3 - 0.4, color="plaster", studio=True)
    wall(L, "l2_off_e_n", "z", 12.0, 21.15, 8.0, y, L3 - 0.4, color="plaster", studio=True)
    wall(L, "l2_off_ne", "x", 2.0, 8.0, 21.0, y, L3 - 0.4, color="plaster", studio=True)
    wall(L, "l2_off_n", "x", -24.0, 2.15, 27.0, y, L3 - 0.4, color="plaster", studio=True)
    wall(L, "l2_off_nw", "z", 21.0, 27.1, 2.0, y, L3 - 0.4, (), 0.3, color="stone_lt", mat="concrete", studio=True)
    floor_patch(L, 2.15, 7.9, -25.8, -10.1, "carpet_b", y)
    floor_patch(L, 2.15, 7.9, -6.3, 20.9, "carpet_b", y)
    floor_patch(L, -23.85, 1.85, 21.15, 26.9, "carpet_b", y)

    def station(x0, z0, along_z, face):
        """One workstation: a 1.6 x 0.8 desk, modesty panel, a monitor towards `face` (+1/-1), a chair."""
        if along_z:
            S(L, [x0, y + 0.72, z0], [x0 + 0.8, y + 0.76, z0 + 1.6], "walnut", prefix="off_desk")
            px = x0 + (0.78 if face > 0 else 0.0)
            S(L, [px, y, z0], [px + 0.02, y + 0.72, z0 + 1.6], "gunmetal", "steel", prefix="off_desk")
            mx = x0 + (0.55 if face > 0 else 0.2)
            S(L, [mx, y + 0.76, z0 + 0.5], [mx + 0.05, y + 1.12, z0 + 1.1], "screen_dim", "glass", prefix="off_mon")
            cx = x0 - 0.6 if face > 0 else x0 + 0.9
            S(L, [cx, y, z0 + 0.55], [cx + 0.5, y + 0.95, z0 + 1.05], "leather", prefix="off_chair")
        else:
            S(L, [x0, y + 0.72, z0], [x0 + 1.6, y + 0.76, z0 + 0.8], "walnut", prefix="off_desk")
            pz = z0 + (0.78 if face > 0 else 0.0)
            S(L, [x0, y, pz], [x0 + 1.6, y + 0.72, pz + 0.02], "gunmetal", "steel", prefix="off_desk")
            mz = z0 + (0.55 if face > 0 else 0.2)
            S(L, [x0 + 0.5, y + 0.76, mz], [x0 + 1.1, y + 1.12, mz + 0.05], "screen_dim", "glass", prefix="off_mon")
            cz = z0 - 0.6 if face > 0 else z0 + 0.9
            S(L, [x0 + 0.55, y, cz], [x0 + 1.05, y + 0.95, cz + 0.5], "leather", prefix="off_chair")

    # the east strip: bench desking along the glass (two desks back to back, a low screen between)
    for (z_a, z_b) in ((-25.0, -10.8), (-5.6, 20.2)):
        z = z_a
        while z + 1.6 <= z_b:
            station(3.6, z, True, +1)                 # back to the gallery glass
            station(4.4, z, True, -1)                 # facing the glass
            z += 2.2
        S(L, [4.38, y, z_a], [4.42, y + 1.25, z - 0.6], [0.36, 0.38, 0.40], prefix="off_screen")
        S(L, [7.4, y, z_a + 0.4], [7.85, y + 1.3, z_a + 3.2], "steel_dk", "steel", prefix="off_cabinet")
    # the north band: the same bench desking, filing cabinets along the partition
    for x in range(-23, 0, 2):
        station(float(x), 22.6, False, +1)
        station(float(x), 23.4, False, -1)
    S(L, [-23.0, y, 23.38], [0.6, y + 1.25, 23.42], [0.36, 0.38, 0.40], prefix="off_screen")
    S(L, [-23.6, y, 26.2], [1.6, y + 1.4, 26.8], "steel_dk", "steel", prefix="off_cabinet")
    for (x, z) in ((5.0, -18.0), (5.0, 4.0), (-11.0, 24.0)):           # standby glow of an exit sign
        S(L, [x - 0.3, L3 - 0.9, z - 0.04], [x + 0.3, L3 - 0.7, z + 0.04], "exit", "glass", prefix="off_exit")


# --------------------------------------------------------------------------------------------- tower
def _tower(L):
    """The Grid command tower over the core (studio, non-solid): the landmark seen from everywhere."""
    x0, x1, z0, z1 = -23.0, 1.0, 13.0, 35.0
    S(L, [x0, ROOF, z0], [x1, 150.0, z1], "glass_ext", "glass", prefix="tower")
    for k in range(int((150.0 - ROOF) / 4.2)):
        y = ROOF + 4.2 * (k + 1)
        S(L, [x0 - 0.12, y - 0.3, z0 - 0.12], [x1 + 0.12, y, z1 + 0.12], "stone_dk", "concrete", prefix="tower_band")
        if k % 3 != 0:
            for j in range(6):
                if (k * 7 + j * 3) % 5 == 0:
                    xa = x0 + 1.0 + j * 3.8
                    S(L, [xa, y - 3.6, z0 - 0.14], [xa + 2.6, y - 1.0, z0 - 0.12], "win_lit", "glass", prefix="tower_win")
                    S(L, [xa, y - 3.6, z1 + 0.12], [xa + 2.6, y - 1.0, z1 + 0.14], "win_lit", "glass", prefix="tower_win")
    for xa in (x0, x1 - 0.8):
        S(L, [xa, ROOF, z0 - 0.3], [xa + 0.8, 152.0, z0 + 0.5], "stone_lt", "concrete", prefix="tower_fin")
        S(L, [xa, ROOF, z1 - 0.5], [xa + 0.8, 152.0, z1 + 0.3], "stone_lt", "concrete", prefix="tower_fin")
    S(L, [x0 + 2.0, 150.0, z0 + 2.0], [x1 - 2.0, 158.0, z1 - 2.0], "stone_dk", "concrete", prefix="tower_crown")
    S(L, [-11.2, 158.0, 23.8], [-10.8, 172.0, 24.2], "steel", "steel", prefix="tower_mast")
    lamp(L, -11.0, 24.0, 171.8, 0.6, 0.6, "beacon", kind="head")
    S(L, [x0 + 4.0, 140.0, z0 - 0.2], [x1 - 4.0, 146.0, z0 - 0.15], "grid_blue", "glass", prefix="tower_logo")
    S(L, [x0 + 9.0, 141.0, z0 - 0.25], [x1 - 9.0, 145.0, z0 - 0.2], "grid_cyan", "glass", prefix="tower_logo")


def _skyline(L):
    """Rainline beyond the site (studio, non-solid): towers across the canal and the avenue."""
    blocks = [(-60, 70, 18, 14, 60), (-30, 74, 14, 12, 92), (0, 68, 20, 12, 48), (30, 72, 16, 16, 110),
              (56, 66, 14, 12, 40), (-56, -80, 16, 14, 38), (-20, -84, 22, 14, 70), (16, -78, 14, 12, 54),
              (44, -86, 18, 16, 84), (-90, -20, 14, 22, 44), (-92, 24, 16, 18, 66), (88, -10, 16, 20, 58),
              (90, 30, 14, 16, 36)]
    for k, (x, z, w, d, h) in enumerate(blocks):
        S(L, [x - w / 2, -2.0, z - d / 2], [x + w / 2, h, z + d / 2], "sky_dk", "concrete", prefix="skyline")
        for j in range(int(h / 9)):
            if (k + j) % 3 == 0:
                S(L, [x - w / 2 + 1, 4 + j * 9, z - d / 2 - 0.05], [x + w / 2 - 1, 6 + j * 9, z - d / 2],
                  "win_warm" if (k + j) % 2 else "win_lit", "glass", prefix="skyline_win")
                S(L, [x - w / 2 + 1, 4 + j * 9, z + d / 2], [x + w / 2 - 1, 6 + j * 9, z + d / 2 + 0.05],
                  "win_warm" if (k + j) % 2 else "win_lit", "glass", prefix="skyline_win")


# ----------------------------------------------------------------------------------------- gameplay
def _gameplay(L):
    V = L.volume
    V("control_room", [13.0, TIER2, -7.0], 2.6, -0.5, 2.6)
    V("sanctum_guard_post", [8.0, 0.0, 44.0], 1.0, -0.5, 2.0)
    V("portal_command_gate", [22.0, 0.0, -42.0], 2.0, -1.0, 3.0)
    V("roadblock_north", [24.0, 0.0, 49.0], 3.0, -1.0, 3.0)
    V("lz_roof", [-8.0, 0.0, 44.0], 3.0, -1.0, 3.0)
    # browser checkpoints (never overlapping an objective volume)
    V("v_dock", [-37.0, DOCK, -14.5], 1.8, DOCK - 0.5, DOCK + 2.6)
    V("v_bay", [-35.1, 0.0, 1.0], 1.4, -0.5, 2.6)
    V("v_atrium", [-21.6, 0.0, 1.8], 1.4, -0.5, 2.6)
    V("v_concourse", [5.0, 0.0, -1.8], 1.6, -0.5, 2.6)
    V("v_exec", [25.5, 0.0, 19.5], 1.4, -0.5, 2.6)

    A = L.agent
    # the bosses
    # RAPTOR walks his line east first: in C++ he then holds the east end facing the concourse, his back to
    # the maintenance shaft (a straight 18 m sightline down the shaft would otherwise catch her in the bay)
    A("raptor", [-10.0, -1.0], "raptor", 8, [[-7.5, -1.0], [-12.5, -1.0]], plates=["head", "torso", "limb"],
      hp=650.0, floor_y=0.0, flashlight=False)
    A("winters", list(WINTERS), "winters", 9, [list(WINTERS), list(WINTERS)], hp=300.0, floor_y=0.0, yaw=0.0,
      idle=True, flashlight=False)
    # the Grid garrison (C++): every post faces north or walks a straight line
    A("gate_guard", [17.0, -43.25], "rifleman", 1, [[17.0, -43.25], [27.0, -43.25]], flashlight=True)
    A("plaza_guard", [-20.0, -33.25], "guard", 1, [[-20.0, -33.25], [-2.0, -33.25]], flashlight=True)
    A("pool_guard", [51.25, -38.0], "guard", 2, [[51.25, -38.0], [51.25, -18.0]], flashlight=True)
    A("yard_guard", [-50.75, 20.0], "guard", 3, [[-50.75, 20.0], [-50.75, 34.0]], flashlight=True)
    A("dock_guard", [-37.0, -22.75], "guard", 3, [[-37.0, -22.75], [-31.0, -22.75]], floor_y=DOCK, flashlight=False)
    A("lobby_guard", [-15.0, -20.75], "guard", 4, [[-15.0, -20.75], [-7.0, -20.75]], flashlight=False)
    A("ops_guard", [18.25, 9.75], "guard", 5, [[18.25, 9.75], [18.25, 9.75]], yaw=0.0, idle=True, flashlight=False)
    A("exec_guard", [35.75, 31.75], "rifleman", 6, [[35.75, 31.75], [35.75, 31.75]], yaw=0.0, idle=True,
      flashlight=False)
    A("terrace_guard", [4.0, 43.25], "guard", 7, [[4.0, 43.25], [16.0, 43.25]], flashlight=True)
    # browser-only extras: the lobby pair, the gallery marksman, the motor pool mechanic, the server
    # tech, the exec corridor walker, the terrace pair, the forecourt, the yard smoker
    A("lobby_b", [-4.5, -16.0], "guard", 11, None, studio_only=True, yaw=PI, idle=True, flashlight=False)
    # (the loop passes the security line in the open lane by xray_a and in a turnstile lane: a browser patrol
    #  walks straight legs, and a leg through a solid prop is skipped)
    A("lobby_c", [-17.95, -23.0], "guard", 11, [[-17.95, -23.0], [-17.95, -14.0], [-6.0, -14.0], [-6.0, -23.0]],
      studio_only=True)
    A("gallery_marksman", [-11.0, -10.5], "marksman", 12, None, studio_only=True, floor_y=L2, yaw=0.0, idle=True,
      flashlight=False)
    A("gallery_n", [-16.0, 10.5], "guard", 12, [[-20.0, 10.5], [-3.0, 10.5]], studio_only=True, floor_y=L2,
      flashlight=True)
    A("mechanic", [48.0, -22.0], "guard", 13, None, studio_only=True, yaw=-PI / 2, idle=True)
    A("server_tech", [32.4, 1.3], "guard", 14, [[32.4, -8.0], [32.4, 10.0]], studio_only=True, flashlight=True)
    A("exec_walker", [10.0, 19.5], "guard", 15, [[4.0, 19.5], [16.0, 19.5]], studio_only=True, flashlight=False)
    A("terrace_b", [-29.0, 41.0], "rifleman", 16, [[-29.0, 41.0], [-20.0, 41.0], [-20.0, 45.5], [-29.0, 45.5]],
      studio_only=True, flashlight=True)
    A("forecourt_b", [10.0, -32.0], "guard", 17, [[4.0, -33.25], [14.0, -33.25]], studio_only=True, flashlight=True)
    A("yard_smoker", [-46.6, -0.3], "guard", 18, None, studio_only=True, yaw=PI, idle=True, flashlight=False)

    # ---------------- vehicles: zero hour readiness at the gate, the motor pool, the helipad ----------------
    L.vehicles = [
        {"type": "tank", "pos": [12.0, 0.0, -46.0], "yaw": PI},
        {"type": "apc", "pos": [57.4, 0.0, -40.0], "yaw": PI / 2},
        {"type": "suv", "pos": [57.6, 0.0, -28.0], "yaw": PI / 2},
        {"type": "suv", "pos": [57.6, 0.0, -16.0], "yaw": PI / 2},
        {"type": "interceptor", "pos": [44.6, 0.0, -40.0], "yaw": -PI / 2},
        {"type": "apache", "pos": [-8.0, 0.0, 44.0], "yaw": PI / 2},
    ]
    # ---------------- intel: the last two Winters Files ----------------
    L.intel = [{"file": 11, "pos": [-38.15, 0.0, 8.7]},       # RAPTOR PROGRAM - MAINTENANCE -> entry_4 (the shaft)
               {"file": 12, "pos": [12.0, TIER2, -7.3]}]      # WINTERS - EYES ONLY (the shift desk)
    L.traps = [
        # if the General sees her coming: the sanctum seals, the charge by the door goes, and his
        # detail deploys from its post on the terrace (in through the sanctum's terrace door)
        {"kind": "lockdown_door", "trigger": "boss_alert", "agent": "winters", "box": "sanctum_door"},
        {"kind": "explosive", "trigger": "boss_alert", "agent": "winters", "pos": [22.0, 0.0, 22.6], "radius_m": 4.0,
         "joules": 3000.0, "fuse_ticks": 180},
        {"kind": "elite_guards", "trigger": "boss_alert", "agent": "winters", "portal": "sanctum_guard_post",
         "count": 2, "fuse_ticks": 60},
        # the ending: Delta Squad and the Sheriff's warrant
        {"kind": "sheriff_cordon", "trigger": "boss_dead", "agent": "winters", "count": 4, "radius_m": 3.0,
         "fuse_ticks": 30},
    ]
    L.loadout = {"gated": True, "left": "breacher_12ga", "right": "cqc_blade"}

    O = L.objectives
    O.append({"id": "break_raptor", "type": "eliminate_target", "target": "raptor", "requires": []})
    O.append({"id": "shadow_infiltration", "type": "reach_volume", "volume": "control_room", "max_heat": 2,
              "requires": ["break_raptor"]})
    O.append({"id": "execute_winters", "type": "execute_target", "target": "winters",
              "requires": ["shadow_infiltration"]})
    L.beats = [
        {"pct": 0, "label": "OPENING IMAGE - zero hour, the tower's red light over Rainline", "when": "objective_done >= 0"},
        {"pct": 33, "label": "MIDPOINT - RAPTOR's plating comes off under the blade", "when": "objective_done >= 1"},
        {"pct": 66, "label": "DARK NIGHT OF THE SOUL - the control room, and the General's back",
         "when": "objective_done >= 2"},
        {"pct": 100, "label": "ENDING - Delta Squad and the Sheriff's warrant: Kira Rayne Hunter arrested, "
                              "extradition ordered", "when": "mission_complete >= 1"},
    ]
    L.studio.update(_studio_data())


def _studio_data() -> dict:
    return {
        "level_id": "sanctum",
        "title": "LEVEL 6 - ZERO HOUR SANCTUM",
        "subtitle": "Grid command tower, Rainline - zero hour",
        "briefing": "Zero hour. Winters is up there watching the clock run out on his staged attack. RAPTOR's "
                    "maintenance file is somewhere in his service bay - its codes open the shaft that comes out right "
                    "behind him. I break RAPTOR, I ghost the dark control room, and I go round to the "
                    "sanctum's back door. No gun ends the General. The blade does.",
        "spawn_yaw": 0.0,
        "kit": {"left": "12ga-breacher", "right": "cqc-blade",
                "locked": ["9mm-suppressed", "smg-9", "45-sidearm", "40mm-gl"]},
        "par_seconds": 420,
        "headlamp": False,
        "objective_text": {
            "break_raptor": "BREAK RAPTOR - VENOM BLADE FOR THE PLATING, THEN THE 12 GA",
            "shadow_infiltration": "THE DARK CONTROL ROOM - GET IN UNSEEN",
            "execute_winters": "GENERAL WINTERS - THE BLADE, FROM BEHIND",
        },
        "epilogue": "THE GENERAL IS DEAD. ZERO HOUR NEVER COMES. DELTA SQUAD TAKES KIRA RAYNE HUNTER ON THE "
                    "SHERIFF'S WARRANT - EXTRADITION ORDERED.",
        # the maintenance-shaft hatch: File 11's codes lift it (the C++ opens entry_4 on the pickup)
        **({"gates": [{"box": "entry_4", "opens_on": "intel:11", "slide": [0.0, 2.7, 0.0]}]}
           if BROWSER_GATE_ON_INTEL else {"remove": ["entry_4"]}),
        "checkpoints": [
            {"id": "service_gate", "pos": [-57.0, 0.0, -49.0], "yaw": 0.0},
            {"id": "dock", "on": "v_dock", "pos": [-37.0, DOCK, -14.5], "yaw": PI / 2},
            {"id": "raptor_bay", "on": "v_bay", "pos": [-35.1, 0.0, 0.6], "yaw": 0.0},
            {"id": "atrium", "on": "v_atrium", "pos": [-22.4, 0.0, 1.8], "yaw": PI / 2},
            {"id": "concourse", "on": "v_concourse", "pos": [4.6, 0.0, -1.8], "yaw": PI / 2},
            {"id": "exec_corridor", "on": "v_exec", "pos": [25.5, 0.0, 19.4], "yaw": -PI / 2},
        ],
        "pickups": [
            {"id": "grid_armory", "pos": [10.5, 0.0, -23.4], "kind": "crate", "title": "GRID ARMORY - 9 MM, SMG, .45",
             "label": "GRID ARMORY - 9 MM, SMG, .45",
             "gives": ["9mm-suppressed", "smg-9", "45-sidearm"]},
            {"id": "motor_pool_cache", "pos": [57.0, 0.0, -1.0], "kind": "crate",
             "title": "MOTOR POOL HUT - 40 MM", "label": "MOTOR POOL HUT - 40 MM", "gives": ["40mm-gl"]},
            {"id": "scorpion_file", "pos": [35.0, 0.0, 1.0], "kind": "crate", "gives": [], "secret": True,
             "title": "PROJECT SCORPION - SUBJECT K.R.H.", "label": "PROJECT SCORPION - SUBJECT K.R.H.",
             "body": "Server hall, rack 7, an unencrypted backup. Project Scorpion's subject file: Kira Rayne Hunter, "
                     "Venom tolerance 3.1x baseline, 'retirement authorised at Zero Hour plus six'. The authorising "
                     "signature is the General's. Winters never meant for anyone from Scorpion to walk out of "
                     "Rainline - not even the people who built her."},
        ],
        # the studio fleet: the motor pool's SWAT truck and technical, the dock's box trucks, a courier
        # bike in the yard, staff sedans and an escort SUV at the drop-off
        "vehicles": [
            {"type": "swat", "pos": [44.6, 0.0, -28.0], "yaw": -PI / 2},
            {"type": "technical", "pos": [44.6, 0.0, -16.0], "yaw": -PI / 2},
            {"type": "box_truck", "pos": [-47.5, 0.0, -20.5], "yaw": PI / 2},
            {"type": "box_truck", "pos": [-50.0, 0.0, -40.0], "yaw": 0.0},
            {"type": "motorcycle", "pos": [-45.0, 0.0, -30.0], "yaw": 0.0},
            {"type": "sedan", "pos": [-18.0, 0.0, -28.6], "yaw": PI / 2},
            {"type": "sedan", "pos": [-11.0, 0.0, -28.6], "yaw": PI / 2},
            {"type": "suv", "pos": [-1.4, 0.0, -28.6], "yaw": PI / 2},
            {"type": "suv", "pos": [33.5, 0.0, 48.4], "yaw": -PI / 2},      # the General's escort, engine running
        ],
    }


# ---------------------------------------------------------------------------------- the critical path
WIN_BACK = (WINTERS[0], WINTERS[1] - 2.3)
ROUTE = [
    {"name": "through the service gate, up the dark lane", "goal": (-55.5, 0.0, -30.0, 1.5),
     "remove": ["sanctum_door"]},          # the lockdown door stands open until he sees her
    {"name": "to the foot of the dock steps", "goal": (-41.0, 0.0, -26.5, 0.8)},
    {"name": "up onto the loading platform", "goal": (-42.0, DOCK, -17.5, 1.0)},
    {"name": "through the open roller door", "goal": (-37.0, DOCK, -14.5, 1.0)},
    {"name": "down the dock stair to the service corridor", "goal": (-32.1, 0.0, -3.5, 0.8)},
    {"name": "into RAPTOR's maintenance bay", "goal": (-35.1, 0.0, 1.0, 0.8)},
    {"name": "Winters File 11 (the maintenance shaft codes)", "goal": (-38.15, 0.0, 8.7, 0.5)},
    {"name": "through the maintenance shaft", "goal": (-22.6, 0.0, 1.8, 0.8), "remove": ["entry_4"]},
    {"name": "behind RAPTOR's line", "goal": (-16.5, 0.0, 1.0, 1.0)},
    {"name": "the east doors to the ops concourse", "goal": (5.0, 0.0, -1.8, 1.0)},
    {"name": "into the dark control room: Winters File 12", "goal": (12.0, TIER2, -7.3, 0.5)},
    {"name": "down the east aisle and out the north door", "goal": (25.5, 0.0, 13.6, 0.8)},
    {"name": "round the executive corridor to the sanctum door", "goal": (22.0, 0.0, 19.6, 0.8)},
    {"name": "through the lockdown door", "goal": (22.6, 0.0, 24.0, 0.8)},
    {"name": "behind the General", "goal": (WIN_BACK[0], 0.0, WIN_BACK[1], 0.5)},
]

CPP_BOT = [
    {"stage": "through the service gate, up the dark lane"},
    {"stage": "to the foot of the dock steps"},
    {"stage": "up onto the loading platform"},
    {"stage": "through the open roller door", "crouch": 1},
    {"stage": "down the dock stair to the service corridor", "crouch": 1},
    {"stage": "into RAPTOR's maintenance bay"},
    {"stage": "Winters File 11 (the maintenance shaft codes)", "radius": 0.5},
    {"stage": "through the maintenance shaft", "crouch": 1},
    {"stage": "behind RAPTOR's line", "crouch": 1, "after": [("finisher", "raptor"), ("kill", "raptor", 1)]},
    {"stage": "the east doors to the ops concourse"},
    {"stage": "into the dark control room: Winters File 12", "radius": 0.5, "crouch": 1},
    {"stage": "down the east aisle and out the north door", "crouch": 1},
    {"stage": "round the executive corridor to the sanctum door", "crouch": 1},
    {"stage": "through the lockdown door", "crouch": 1},
    {"stage": "behind the General", "crouch": 1,
     "after": [("blade", "winters"), ("hold", WIN_BACK[0], WIN_BACK[1], 120, 0)]},
]

BOT_ROUTE = [
    {"stage": "through the service gate, up the dark lane"},
    {"stage": "to the foot of the dock steps"},
    {"stage": "up onto the loading platform"},
    {"stage": "through the open roller door"},
    {"stage": "down the dock stair to the service corridor"},
    {"stage": "into RAPTOR's maintenance bay"},
    {"stage": "Winters File 11 (the maintenance shaft codes)", "radius": 0.5,
     "after": {"kind": "interact", "pickup": "file_11"}},
    ({"stage": "through the maintenance shaft", "approach": (-31.0, 0.0, 1.8, 0.4),
      "action": {"kind": "gate", "box": "entry_4"}} if BROWSER_GATE_ON_INTEL
     else {"stage": "through the maintenance shaft"}),
    {"stage": "behind RAPTOR's line", "after": {"kind": "finisher", "agent": "raptor"}},
    {"stage": "the east doors to the ops concourse",
     "action": {"kind": "kill", "agent": "raptor", "weapon": "12ga-breacher", "side": "l"}},
    {"stage": "into the dark control room: Winters File 12", "radius": 0.5,
     "after": {"kind": "interact", "pickup": "file_12"}},
    {"stage": "down the east aisle and out the north door"},
    {"stage": "round the executive corridor to the sanctum door"},
    {"stage": "through the lockdown door"},
    {"stage": "behind the General", "after": {"kind": "takedown", "agent": "winters"}},
]

HEADER = """===========================================================================
m5 - LEVEL 6: ZERO HOUR SANCTUM - GENERATED by tools/levels/build_m5.py; edit the script.
The Grid command tower's podium at zero hour. Kira comes in through the dark service yard and
the loading dock, takes the RAPTOR maintenance file (Winters File 11) off the bench in RAPTOR's
bay, opens the maintenance shaft with it and comes out under the atrium gallery behind RAPTOR's
line; a Venom-dosed blade finisher shears his plating and the 12 ga finishes him; she ghosts the
dark control room (File 12), goes round the executive corridor to the sanctum's south door and
kills General Bentley Winters from behind with the blade. Delta Squad's Sheriff makes the arrest.
gridc compiles world/objectives/intel/traps/loadout to bin/m5_zero_hour_sanctum.gmb (GMB v3);
the studio also reads `studio:`.
==========================================================================="""

BOT_DOC = """m5 "Zero Hour Sanctum" as the C++ scripted player runs it: in through the
service gate and up the dark lane behind the containers, up the dock steps
and through the open roller door (the dock guard walks the far end), down
the stair to the service corridor and into RAPTOR's bay for Winters File 11,
which opens entry_4; through the maintenance shaft and out under the west
gallery behind RAPTOR's line; the Venom-dosed blade finisher shears his
plating and the 12 ga (left hand) does the rest; across the atrium to the
ops concourse, crouched into the dark control room for File 12 on the shift
desk (the operator watches the video wall), down the east aisle, out the
north door, round the executive corridor and through the sanctum's south
door to the General's back: the blade (right hand), never a gun."""

SPEC = mk.MissionSpec(
    mid="m5", level_id="sanctum", out_yaml="content/missions/m5_zero_hour_sanctum.yaml",
    route=ROUTE, cpp_bot=CPP_BOT, bot_route=BOT_ROUTE, gun_hand=1, blade_hand=0,
    max_ticks=6700, bot_doc=BOT_DOC, header=HEADER,
    nav_start_removed=["sanctum_door"])


# ------------------------------------------------------------------------------ dev aid: AI paths
def nav_solver(L, removed=("sanctum_door",)):
    """(NavGrid, solve): solve((x, z), (x, z)) approximates nav::NavGrid::solve - A* on the 0.5 m nav grid
    (octile, no corner cutting, 0.42 m steps) + greedy string pulling - and returns the kept cells.
    An approximation: the C++ heap breaks ties by cell index and rasterises in float, so a count can
    differ by a point or two. The layout's path counts were checked against the real engine with a
    C++ probe calling nav::NavGrid::find_path on the compiled .gmb (every AI start and spawn marker to
    every route waypoint and to every walkable cell on a 4 m grid, lockdown door open and shut: <= 16)."""
    ng = mk.NavGrid(L, removed)
    cols, rows = ng.cols, ng.rows
    STEP = 0.42 + 1e-3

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
                    if (abs(di) == r or abs(dj) == r) and ok(i0 + di, j0 + dj):
                        return i0 + di, j0 + dj
        return None

    def seg_clear(a, b):
        (i0, j0), (i1, j1) = a, b
        di, dj = abs(i1 - i0), abs(j1 - j0)
        si, sj = (1 if i0 < i1 else -1), (1 if j0 < j1 else -1)
        i, j, err = i0, j0, di - dj
        prev = fl(i0, j0)
        for _ in range((di + dj) * 2 + 4):
            if not ok(i, j) or abs(fl(i, j) - prev) > STEP:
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
        best, came, heap, closed = {s: 0.0}, {s: None}, [(h(*s), s)], set()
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
                if not ok(ni, nj) or abs(fl(ni, nj) - cf) > STEP:
                    continue
                if k >= 4 and (not ok(ci + di, cj) or not ok(ci, cj + dj) or abs(fl(ci + di, cj) - cf) > STEP
                               or abs(fl(ci, cj + dj) - cf) > STEP):
                    continue
                nd = best[cur] + (1.4142 if k >= 4 else 1.0) * 0.5 + abs(fl(ni, nj) - cf)
                if nd < best.get((ni, nj), 1e18):
                    best[(ni, nj)] = nd
                    came[(ni, nj)] = cur
                    heapq.heappush(heap, (nd + h(ni, nj), (ni, nj)))
        if g not in came:
            return None
        cells, c = [], g
        while c is not None:
            cells.append(c)
            c = came[c]
        cells.reverse()
        out, a = [cells[0]], 0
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
    return ng, solve


def nav_paths(L, removed=("sanctum_door",), show=()):
    """Prints how many points the C++ AI's string-pulled path keeps for the long hunts of this mission.
    The C++ AI copies a path into a 16-point buffer (ai::AgentScratch::path), so every path a hunter can
    be given was kept <= 16 (before r3 a longer one overran it; since r3 the hunter keeps the first 16 points
    and re-plans). NAVPATHS_SEALED=1: with the lockdown door shut (after boss_alert)."""
    if os.environ.get("NAVPATHS_SEALED"):
        removed = ()
    ng, solve = nav_solver(L, removed)
    starts = {"guard post (elites)": (8.0, 45.2), "guard post (elites 2)": (8.0, 42.8), "portal_command_gate": (22.0, -42.0),
              "roadblock_north": (24.0, 49.0), "lz_roof": (-8.0, 44.0), "raptor": (-10.0, -1.0),
              "gate_guard": (17.0, -43.25), "plaza_guard": (-20.0, -33.25), "pool_guard": (51.25, -38.0),
              "yard_guard": (-50.75, 20.0), "dock_guard": (-37.0, -22.75), "lobby_guard": (-15.0, -20.75),
              "ops_guard": (18.25, 9.75), "exec_guard": (35.75, 31.75), "terrace_guard": (4.0, 43.25)}
    kira = {"spawn": (-57.0, -49.0), "dock steps": (-41.0, -26.2), "dock hall": (-37.0, -14.5),
            "corridor": (-32.1, -3.5), "atrium west": (-16.5, 1.0), "concourse": (5.0, -1.8),
            "control room": (12.0, -7.3), "exec corridor": (22.0, 19.6), "sanctum": WIN_BACK}
    for (a, b) in show:
        pts = solve(a, b)
        print(f"  [navpaths] {a} -> {b}:", [(round(ng.x0 + (i + 0.5) * 0.5, 2), round(ng.z0 + (j + 0.5) * 0.5, 2))
                                           for (i, j) in (pts or [])])
    if show:
        return 0
    worst = 0
    for sn, sp in starts.items():
        row = []
        for kn, kp in kira.items():
            pts = solve(sp, kp)
            n = len(pts) if pts else -1
            worst = max(worst, n)
            row.append(f"{kn} {n}")
        print(f"  [navpaths] {sn:<22} " + ", ".join(row))
    print(f"  [navpaths] longest path: {worst} points (C++ buffer 16)")
    return worst


if __name__ == "__main__":
    if "--navpaths" in sys.argv:
        pairs = []
        for a in sys.argv[sys.argv.index("--navpaths") + 1:]:
            x0, z0, x1, z1 = (float(v) for v in a.split(","))
            pairs.append(((x0, z0), (x1, z1)))
        sys.exit(0 if nav_paths(build(), show=pairs) <= 16 else 1)
    sys.exit(mk.cli(build, SPEC))
