#!/usr/bin/env python3
"""Generate content/missions/m2_alley_trap_phoenix.yaml - LEVEL 3, THE COLLAPSING ALLEY (campaign m2).

    python3 tools/levels/build_m2.py                      # rewrite the YAML (and lint it)
    python3 tools/levels/build_m2.py --check              # exit 1 if the checked-in YAML is stale
    python3 tools/levels/build_m2.py --lint [-q]          # lint only
    python3 tools/levels/build_m2.py --cpp-route tests/m2_route.hpp [--verify]
    python3 tools/levels/build_m2.py --paths build/agent_m2/m2_paths.json

THE PITCH
  Prosecutor Cameron Phoenix has thrown a GRID dragnet over the Sector 07 back lanes: floodlit roadblocks
  on Kessler Avenue, SUVs nose to tail, flashlights in every courtyard. Kira is inside the net, hiding in
  the yard behind the Golden Lotus noodle bar. She has to slip it unseen - through the Suds & Spin
  laundromat, across the Wash Court under the laundry lines, through a gap in the old alley wall - then
  bring the back lane's two bricked-up arches down behind her, leave the scorpion mark on the wall
  Phoenix keeps finding at her scenes, and be gone over the rooftops before anyone knows she was there.

LAYOUT (metres; +X east, +Z north, Y up). One rain-soaked block of Sector 07, 120 x 100 m.
  z[-50,-44.5]   south row (shopfronts across the avenue)          - boundary
  z[-44.5,-26.5] KESSLER AVENUE: sidewalks, 12 m road, the dragnet's W and E roadblocks
  x[-57,-50]     PELL STREET (west side street, the AI's only way into the back lane)
  z[-26.5,-12]   front row: T1 Golden Lotus (noodle bar), T2, T3 Chen's Pawn & Loan, Cutter's Alley, T4, T5
  z[-12,13.5]    rear zone: noodle yard (spawn), Suds & Spin laundromat, Wash Court; R2; Cutter's Court
  z[13.5,14]     the brick alley wall, the GAP at x[-32.6,-31.4] (1.2 m: Kira fits, the AI's 1.4 m does not)
  z[14,19.5]     THE BACK LANE, bricked-up arches brick_a (x -14) and brick_b (x 6)
  x[30,44]       the taunt yard at the lane's east end, the steel stair tower up N5
  z[19.5,44]     north row tenements N1-N5 on the canal                    - boundary
  x[44,60]       Rainline Cold Storage warehouse, roof 14.4 m: the rooftop exit by its water tower
  z[44,50]       the canal                                                  - boundary

C++ DESIGN NOTES (src/ is fixed; the level is designed inside it)
  * nav_height 2.2, under every 2.3 m door head (the C++ nav ray starts at nav_height; a lintel it
    starts inside becomes a 'floor' and seals the door): the AI walks the avenue, Pell St, the courts,
    the shops and the lane west of brick_a as ONE island; roofs are not on the nav grid at all.
  * The two 12 ga breaches are 20 m apart, so the heat of each collapse (tier 1) decays before the next:
    no tier 2 QRF. Tier 1 retasks the nearest squad (a lone sentry) and sends a two-man patrol from
    portal_dragnet; the gap is too narrow for them, so they walk Pell St into the lane - 90-160 m - and
    arrive where she breached long after she is on the roofs.
  * Only brick_a and brick_b are structural: the campaign test wants exactly two members down.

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
NAV_H = 2.2

# ---------------------------------------------------------------------------- material sheet (night)
C = {
    "asphalt":   [0.085, 0.088, 0.095],
    "asphalt_w": [0.11, 0.115, 0.125],      # wet patches
    "cobble":    [0.17, 0.16, 0.155],
    "pave":      [0.33, 0.33, 0.32],
    "kerb":      [0.46, 0.46, 0.44],
    "yard":      [0.26, 0.25, 0.24],
    "brick_a":   [0.40, 0.22, 0.18],
    "brick_b":   [0.46, 0.27, 0.23],
    "brick_c":   [0.35, 0.27, 0.23],
    "brick_d":   [0.30, 0.20, 0.17],
    "render_a":  [0.50, 0.48, 0.43],
    "render_b":  [0.40, 0.42, 0.44],
    "render_c":  [0.56, 0.50, 0.40],
    "roof":      [0.13, 0.13, 0.14],
    "win":       [0.07, 0.085, 0.10],
    "win_lit":   [0.86, 0.60, 0.33],
    "win_tv":    [0.42, 0.55, 0.80],
    "sill":      [0.52, 0.50, 0.46],
    "frame":     [0.20, 0.19, 0.18],
    "steel":     PAL["steel"],
    "steel_dk":  PAL["steel_dark"],
    "rust":      [0.36, 0.20, 0.12],
    "timber":    [0.38, 0.28, 0.18],
    "dumpster":  [0.16, 0.30, 0.20],
    "dumpster2": [0.20, 0.24, 0.40],
    "barrier":   [0.62, 0.62, 0.58],
    "grid_blue": [0.10, 0.16, 0.30],
    "water":     [0.04, 0.06, 0.07],
    "sheet_a":   [0.85, 0.84, 0.80],
    "sheet_b":   [0.70, 0.36, 0.30],
    "sheet_c":   [0.36, 0.48, 0.62],
    "neon_red":  [1.00, 0.18, 0.12],
    "neon_blu":  [0.30, 0.62, 1.00],
    "neon_yel":  [1.00, 0.80, 0.30],
    "poster":    [0.80, 0.78, 0.70],
    "poster_red": [0.72, 0.12, 0.10],
    "tile":      [0.62, 0.62, 0.60],
    "lino":      [0.36, 0.40, 0.38],
}


class Rng:
    """Deterministic LCG (python's hash() is salted per process; the YAML must be reproducible)."""

    def __init__(self, seed: str):
        self.s = zlib.crc32(seed.encode()) & 0x7FFFFFFF or 1

    def r(self) -> float:
        self.s = (self.s * 1103515245 + 12345) & 0x7FFFFFFF
        return self.s / 0x7FFFFFFF


class AlleyLevel(Level):
    """levelkit.Level plus the top-level keys this mission keeps from its greybox (gridc reads rewards)."""

    extra_top = ""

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


def face_box(L, axis, n, c, a0, a1, y0, y1, d0, d1, color, mat="drywall", prefix="dress", solid=False):
    """A box on a facade plane: axis 'x' = the facade runs along X at z=c (outward normal n in z),
    axis 'z' = along Z at x=c. d0..d1 is the depth off the plane (positive = outward)."""
    p0, p1 = c + n * d0, c + n * d1
    lo, hi = min(p0, p1), max(p0, p1)
    if axis == "x":
        return S(L, [a0, y0, lo], [a1, y1, hi], color, mat, prefix, solid)
    return S(L, [lo, y0, a0], [hi, y1, a1], color, mat, prefix, solid)


def windows(L, axis, n, c, a0, a1, floors, bays, seed, w=1.2, h=1.55, sill=0.9, lit=0.2, ac=0.08,
            skip=()):
    """Sash windows with sills on a facade: one per bay per floor (studio dressing)."""
    rng = Rng(seed)
    for fi, fy in enumerate(floors):
        for k in range(bays):
            roll, roll_ac = rng.r(), rng.r()
            if (fi, k) in skip:
                continue
            a = a0 + (a1 - a0) * (k + 0.5) / bays
            y0 = fy + sill
            col = C["win_lit"] if roll < lit else (C["win_tv"] if roll < lit + 0.03 else C["win"])
            face_box(L, axis, n, c, a - w / 2, a + w / 2, y0, y0 + h, -0.02, 0.03, col, "glass", "win")
            face_box(L, axis, n, c, a - w / 2 - 0.08, a + w / 2 + 0.08, y0 - 0.07, y0, 0.0, 0.13, C["sill"],
                     "concrete", "sill")
            face_box(L, axis, n, c, a - w / 2 - 0.05, a + w / 2 + 0.05, y0 + h, y0 + h + 0.14, 0.0, 0.06,
                     C["sill"], "concrete", "lintel")
            if roll_ac < ac:                       # a window AC unit hanging off the sill
                face_box(L, axis, n, c, a - 0.36, a + 0.36, y0 - 0.55, y0 - 0.08, 0.0, 0.5, [0.62, 0.62, 0.60],
                         "steel", "ac")


def cornice(L, axis, n, c, a0, a1, y, color=None):
    face_box(L, axis, n, c, a0, a1, y - 0.45, y, 0.0, 0.32, color or C["sill"], "concrete", "cornice")
    face_box(L, axis, n, c, a0, a1, y - 0.75, y - 0.62, 0.0, 0.14, color or C["sill"], "concrete", "cornice")


def roof_cap(L, x0, x1, z0, z1, y, parapet=1.0, world=False, gaps=()):
    """Tar roof finish + parapet on a massing box. world=True: the parapet is a world box (a roof Kira walks)."""
    S(L, [x0, y, z0], [x1, y + 0.015, z1], C["roof"], "concrete", "roof")
    t = 0.3
    edges = [("s", x0, x1, z0, z0 + t), ("n", x0, x1, z1 - t, z1), ("w", x0, x0 + t, z0 + t, z1 - t),
             ("e", x1 - t, x1, z0 + t, z1 - t)]
    for side, ex0, ex1, ez0, ez1 in edges:
        cuts = [g for g in gaps if g[0] == side]
        segs = [(ex0, ex1)] if side in "sn" else [(ez0, ez1)]
        for _, g0, g1 in cuts:
            nxt = []
            for s0, s1 in segs:
                if g1 <= s0 or g0 >= s1:
                    nxt.append((s0, s1))
                    continue
                if g0 > s0:
                    nxt.append((s0, g0))
                if g1 < s1:
                    nxt.append((g1, s1))
            segs = nxt
        for s0, s1 in segs:
            mn = [s0, y, ez0] if side in "sn" else [ex0, y, s0]
            mx = [s1, y + parapet, ez1] if side in "sn" else [ex1, y + parapet, s1]
            if world:
                W(L, None, mn, mx, C["render_a"], prefix="parapet")
            else:
                S(L, mn, mx, C["render_a"], "concrete", "parapet")
            cap_mn = [mn[0] - 0.03, mx[1], mn[2] - 0.03]
            cap_mx = [mx[0] + 0.03, mx[1] + 0.06, mx[2] + 0.03]
            S(L, cap_mn, cap_mx, C["sill"], "concrete", "coping")


def treads(L, prefix, axis, start, l0, l1, base_y, n, rise, run, thick=0.2, solid_base=False, color=None):
    """A flight of n steel treads climbing `rise` each; axis '+x'/'-x'/'+z'/'-z' = the way up.
    Thin treads (open risers) keep the head room of a scissor stair; the first flight off the ground
    can be solid blocks."""
    sgn = 1.0 if axis[0] == "+" else -1.0
    for i in range(n):
        a = start + sgn * run * i
        b = start + sgn * run * (i + 1)
        lo, hi = min(a, b), max(a, b)
        top = base_y + rise * (i + 1)
        bot = base_y if solid_base else top - thick
        col = color or C["steel_dk"]
        if axis[1] == "x":
            W(L, None, [lo, bot, l0], [hi, top, l1], col, "steel", prefix=prefix)
        else:
            W(L, None, [l0, bot, lo], [l1, top, hi], col, "steel", prefix=prefix)
    return start + sgn * run * n


def fire_escape(L, axis, n, c, a0, a1, floors, seed):
    """A NYC-style fire escape on a facade (studio dressing): platforms, railings, the stair between
    them and a counterweighted drop ladder."""
    rng = Rng(seed)
    dep = 1.05
    for i, fy in enumerate(floors):
        face_box(L, axis, n, c, a0, a1, fy - 0.06, fy, 0.05, dep, C["steel_dk"], "steel", "fe_deck")
        face_box(L, axis, n, c, a0, a1, fy + 0.95, fy + 1.0, dep - 0.04, dep, C["steel_dk"], "steel", "fe_rail")
        face_box(L, axis, n, c, a0, a0 + 0.04, fy, fy + 1.0, 0.05, dep, C["steel_dk"], "steel", "fe_rail")
        face_box(L, axis, n, c, a1 - 0.04, a1, fy, fy + 1.0, 0.05, dep, C["steel_dk"], "steel", "fe_rail")
        for k in range(1, int((a1 - a0) / 0.6)):
            a = a0 + k * 0.6
            face_box(L, axis, n, c, a - 0.012, a + 0.012, fy, fy + 0.95, dep - 0.04, dep - 0.01, C["steel_dk"],
                     "steel", "fe_bar")
        if i + 1 < len(floors):                    # the stair up to the next platform, inside the deck
            fy2 = floors[i + 1]
            steps = 8
            sw = (a1 - a0 - 0.9) / steps
            for s in range(steps):
                aa = a0 + 0.3 + s * sw if (i % 2 == 0) else a1 - 0.3 - (s + 1) * sw
                yy = fy + (fy2 - fy) * (s + 1) / (steps + 1)
                face_box(L, axis, n, c, aa, aa + sw, yy - 0.04, yy, 0.25, 0.85, C["steel_dk"], "steel", "fe_step")
        if i == 0:                                 # the drop ladder, hauled up
            la = a1 - 0.7 if rng.r() < 0.5 else a0 + 0.3
            face_box(L, axis, n, c, la, la + 0.04, fy - 2.4, fy, dep - 0.3, dep - 0.26, C["steel_dk"], "steel", "fe_lad")
            face_box(L, axis, n, c, la + 0.42, la + 0.46, fy - 2.4, fy, dep - 0.3, dep - 0.26, C["steel_dk"], "steel",
                     "fe_lad")
            for r in range(8):
                face_box(L, axis, n, c, la, la + 0.46, fy - 2.3 + r * 0.3, fy - 2.27 + r * 0.3, dep - 0.3, dep - 0.26,
                         C["steel_dk"], "steel", "fe_lad")


def shopfront(L, axis, n, c, a0, a1, sign_col, glass_col=None, shutter=False, door=None, sign_lit=True,
              awning=None, name="shop"):
    """Ground-floor shopfront dressing: stall riser, glazing with mullions, fascia sign, awning."""
    face_box(L, axis, n, c, a0, a1, 0.0, 0.55, 0.0, 0.06, C["frame"], "concrete", name + "_riser")
    gc = glass_col or [0.16, 0.20, 0.22]
    if shutter:
        face_box(L, axis, n, c, a0 + 0.1, a1 - 0.1, 0.55, 3.0, 0.02, 0.07, [0.38, 0.40, 0.42], "steel", name + "_shutter")
        for k in range(int((3.0 - 0.55) / 0.12)):
            y = 0.6 + k * 0.12
            face_box(L, axis, n, c, a0 + 0.1, a1 - 0.1, y, y + 0.02, 0.07, 0.08, [0.30, 0.32, 0.34], "steel",
                     name + "_slat")
    else:
        face_box(L, axis, n, c, a0 + 0.1, a1 - 0.1, 0.55, 3.0, -0.02, 0.03, gc, "glass", name + "_glass")
        m = max(1, int((a1 - a0) / 1.6))
        for k in range(m + 1):
            a = a0 + 0.1 + (a1 - a0 - 0.2) * k / m
            face_box(L, axis, n, c, a - 0.04, a + 0.04, 0.55, 3.0, 0.0, 0.07, C["frame"], "steel", name + "_mull")
    face_box(L, axis, n, c, a0, a1, 3.05, 3.85, 0.0, 0.16, C["frame"], "drywall", name + "_fascia")
    sa0, sa1 = a0 + (a1 - a0) * 0.18, a1 - (a1 - a0) * 0.18
    if sign_lit:
        p0, p1 = c + n * 0.16, c + n * 0.22
        lo, hi = min(p0, p1), max(p0, p1)
        mn = [sa0, 3.2, lo] if axis == "x" else [lo, 3.2, sa0]
        mx = [sa1, 3.7, hi] if axis == "x" else [hi, 3.7, sa1]
        L.box(None, mn, mx, "glass", ("light",), sign_col, studio=True, prefix=name + "_sign")
    else:
        face_box(L, axis, n, c, sa0, sa1, 3.2, 3.7, 0.16, 0.2, sign_col, "drywall", name + "_sign")
    if awning:
        face_box(L, axis, n, c, a0 + 0.2, a1 - 0.2, 2.75, 2.85, 0.1, awning[0], awning[1], "drywall", name + "_awning")
        face_box(L, axis, n, c, a0 + 0.2, a1 - 0.2, 2.45, 2.85, awning[0] - 0.05, awning[0], awning[1], "drywall",
                 name + "_valance")


def floor_finish(L, x0, x1, z0, z1, y, color, prefix="floor"):
    S(L, [x0, y, z0], [x1, y + 0.012, z1], color, "drywall", prefix)


def drainpipe(L, axis, n, c, a, y1):
    face_box(L, axis, n, c, a - 0.06, a + 0.06, 0.0, y1, 0.03, 0.15, [0.20, 0.21, 0.22], "steel", "pipe")


def dumpster(L, x, z, along_x=True, color=None):
    hx, hz = (0.95, 0.6) if along_x else (0.6, 0.95)
    W(L, None, [x - hx, 0, z - hz], [x + hx, 1.25, z + hz], color or C["dumpster"], "steel", ("solid", "cover"),
      prefix="dumpster")
    S(L, [x - hx - 0.02, 1.25, z - hz - 0.02], [x + hx + 0.02, 1.33, z + hz + 0.02], [0.10, 0.10, 0.10], "steel",
      "dumpster_lid")


def lamp_head(L, name, x, y, z, color="light_warm", w=0.35, d=0.25, world=True):
    """A small wall/caged lamp: a light box (world = the C++ AI's light model sees it too)."""
    col = PAL[color] if isinstance(color, str) else color
    return L.box(name, [x - w / 2, y - 0.12, z - d / 2], [x + w / 2, y, z + d / 2], "glass", ("light",), col,
                 studio=not world, prefix="lamp")


def street_lamp(L, prefix, x, z, arm_dz, h=7.5):
    """A cobra-head street light: pole + arm (world) and a sodium head over the road ('head' = a 14 kW-ish
    lamp in the studio's light pricing)."""
    W(L, None, [x - 0.09, 0, z - 0.09], [x + 0.09, h, z + 0.09], C["steel_dk"], "steel", prefix=prefix + "_pole")
    z2 = z + arm_dz
    S(L, [x - 0.05, h - 0.12, min(z, z2)], [x + 0.05, h - 0.04, max(z, z2)], C["steel_dk"], "steel", prefix + "_arm")
    L.box(None, [x - 0.3, h - 0.3, z2 - 0.22], [x + 0.3, h - 0.12, z2 + 0.22], "glass", ("light",), "light_sodium",
          prefix=prefix + "_head")


def water_tank(L, prefix, cx, cz, y0, r, h, legs_h):
    """A timber rooftop water tank on a steel stand: four legs and a deck (world), the round tub as three
    crossed boxes (a 16-sided silhouette), steel hoops, a stepped conical roof and a cat ladder (studio)."""
    for dx in (-0.62 * r, 0.62 * r - 0.25):
        for dz in (-0.62 * r, 0.62 * r - 0.25):
            W(L, None, [cx + dx, y0, cz + dz], [cx + dx + 0.25, y0 + legs_h, cz + dz + 0.25], C["steel_dk"], "steel",
              prefix=prefix + "_leg")
    yd = y0 + legs_h
    S(L, [cx - 0.95 * r, yd - 0.2, cz - 0.95 * r], [cx + 0.95 * r, yd, cz + 0.95 * r], C["steel_dk"], "steel",
      prefix + "_deck")
    for k in range(3):                              # cross bracing between the legs (studio)
        y = y0 + legs_h * (k + 0.5) / 3.0
        S(L, [cx - 0.62 * r, y - 0.05, cz - 0.62 * r], [cx + 0.62 * r, y + 0.05, cz - 0.62 * r + 0.08], C["steel_dk"],
          "steel", prefix + "_brace")
        S(L, [cx - 0.62 * r, y - 0.05, cz + 0.62 * r - 0.08], [cx + 0.62 * r, y + 0.05, cz + 0.62 * r], C["steel_dk"],
          "steel", prefix + "_brace")
    tub = [0.34, 0.24, 0.16]
    W(L, prefix + "_tub", [cx - 0.85 * r, yd, cz - 0.85 * r], [cx + 0.85 * r, yd + h, cz + 0.85 * r], tub, "drywall")
    S(L, [cx - r, yd, cz - 0.52 * r], [cx + r, yd + h, cz + 0.52 * r], tub, "drywall", prefix + "_stave")
    S(L, [cx - 0.52 * r, yd, cz - r], [cx + 0.52 * r, yd + h, cz + r], tub, "drywall", prefix + "_stave")
    for k in range(4):                              # hoops
        y = yd + 0.3 + k * (h - 0.6) / 3.0
        e = 0.03
        S(L, [cx - r - e, y, cz - 0.52 * r - e], [cx + r + e, y + 0.06, cz + 0.52 * r + e], C["steel_dk"], "steel",
          prefix + "_hoop")
        S(L, [cx - 0.52 * r - e, y, cz - r - e], [cx + 0.52 * r + e, y + 0.06, cz + r + e], C["steel_dk"], "steel",
          prefix + "_hoop")
        S(L, [cx - 0.85 * r - e, y, cz - 0.85 * r - e], [cx + 0.85 * r + e, y + 0.06, cz + 0.85 * r + e], C["steel_dk"],
          "steel", prefix + "_hoop")
    for k in range(4):                              # the conical roof
        f = 1.05 - k * 0.27
        y = yd + h + k * 0.28
        S(L, [cx - f * 0.85 * r, y, cz - f * 0.85 * r], [cx + f * 0.85 * r, y + 0.28, cz + f * 0.85 * r],
          [0.24, 0.18, 0.13], "drywall", prefix + "_roof")
        S(L, [cx - f * r, y, cz - f * 0.5 * r], [cx + f * r, y + 0.2, cz + f * 0.5 * r], [0.24, 0.18, 0.13], "drywall",
          prefix + "_roof")
        S(L, [cx - f * 0.5 * r, y, cz - f * r], [cx + f * 0.5 * r, y + 0.2, cz + f * r], [0.24, 0.18, 0.13], "drywall",
          prefix + "_roof")
    lx = cx + 0.86 * r                              # cat ladder up the east side
    for x in (lx, lx + 0.04):
        S(L, [x, y0, cz - 0.22], [x + 0.03, yd + h + 0.6, cz - 0.19], C["steel_dk"], "steel", prefix + "_ladder")
        S(L, [x, y0, cz + 0.19], [x + 0.03, yd + h + 0.6, cz + 0.22], C["steel_dk"], "steel", prefix + "_ladder")
    for k in range(int((legs_h + h) / 0.3)):
        y = y0 + 0.3 + k * 0.3
        S(L, [lx, y, cz - 0.22], [lx + 0.07, y + 0.03, cz + 0.22], C["steel_dk"], "steel", prefix + "_rung")
    return yd + h


def jersey(L, x0, z0, x1, z1):
    W(L, None, [x0, 0, z0], [x1, 0.82, z1], C["barrier"], "concrete", ("solid", "cover"), prefix="jersey")


# ===================================================================================================
def build() -> Level:
    L = AlleyLevel("m2_alley_trap_phoenix", "sector_07_rainline_backlanes", bounds=[-60.0, 60.0, -50.0, 50.0],
                   spawn=[-46.5, 0.0, -10.5], spawn_yaw=0.75, nav_height=NAV_H)
    L.extra_top = (
        '\ncinematic_framework: "Save_the_Cat_A_Story"\n\n'
        "pacing_beat_sheet:\n"
        '  "0%_Infiltration": "dragnet_floodlights_on_kessler_avenue"\n'
        '  "25%_Evasion": "through_the_laundromat_and_the_gap"\n'
        '  "50%_Collapse": "bring_the_back_lane_down"\n'
        '  "75%_Taunt": "the_scorpion_mark"\n'
        '  "100%_Extraction": "gone_over_the_rooftops"\n\n'
        "rewards:\n  intel: 300\n"
    )
    _ground(L)
    _avenue(L)
    _pell_street(L)
    _front_row(L)
    _noodle_bar(L)
    _yard_and_laundromat(L)
    _wash_court(L)
    _cutters_court(L)
    _alley_wall_and_lane(L)
    _north_row(L)
    _taunt_yard_and_stair(L)
    _warehouse(L)
    _canal(L)
    _gameplay(L)
    return L


# --------------------------------------------------------------------------------------------- ground
def _ground(L):
    W(L, "ground", [-60, -1.0, -50], [60, 0.0, 44], [0.10, 0.10, 0.11], "bedrock")
    # surfaces (studio finishes): avenue asphalt, Pell St, courts, the cobbled lane
    floor_finish(L, -60, 60, -41.5, -29.5, 0.0, C["asphalt"], "asphalt")
    floor_finish(L, -57, -52, -29.5, 44, 0.0, C["asphalt"], "asphalt")
    floor_finish(L, -50, -38, -12, 0, 0.0, C["yard"], "yard")
    floor_finish(L, -50, -25, 0, 13.5, 0.0, C["yard"], "court")
    floor_finish(L, -25, 44, -12, 13.5, 0.0, [0.24, 0.235, 0.23], "court")
    floor_finish(L, -2, 1.5, -26.5, -12, 0.0, C["cobble"], "alley")
    floor_finish(L, -50, 44, 14, 19.5, 0.0, C["cobble"], "lane")
    floor_finish(L, 30, 44, 19.5, 26, 0.0, C["cobble"], "lane")
    # rain: wet sheen patches on the road and the lane
    rng = Rng("puddles")
    for k in range(34):
        if k < 18:
            x, z = -58 + rng.r() * 116, -41 + rng.r() * 11
        elif k < 28:
            x, z = -48 + rng.r() * 90, 14.6 + rng.r() * 4.4
        else:
            x, z = -48 + rng.r() * 20, 1 + rng.r() * 11
        w, d = 0.8 + rng.r() * 2.2, 0.6 + rng.r() * 1.4
        S(L, [x - w / 2, 0.012, z - d / 2], [x + w / 2, 0.016, z + d / 2], [0.05, 0.06, 0.07], "glass", "puddle")


# ------------------------------------------------------------------------------------- Kessler Avenue
def _avenue(L):
    # south row across the avenue: the boundary - shopfronts below, tenements above
    segs = [(-60, -41, 15.0, C["brick_b"]), (-41, -24, 18.6, C["render_a"]), (-24, -6, 11.4, C["brick_c"]),
            (-6, 14, 15.0, C["brick_a"]), (14, 34, 22.2, C["render_b"]), (34, 60, 13.0, C["brick_d"])]
    signs = [C["neon_red"], C["neon_blu"], C["neon_yel"], [0.9, 0.9, 0.85], C["neon_blu"], C["neon_red"]]
    for k, (x0, x1, h, col) in enumerate(segs):
        W(L, f"south_row_{k}", [x0, 0, -50], [x1, h, -44.5], col)
        floors = [4.2 + 3.6 * i for i in range(int((h - 4.2) / 3.6))]
        windows(L, "x", 1, -44.5, x0 + 0.6, x1 - 0.6, floors, max(2, int((x1 - x0) / 3.2)), f"south{k}", lit=0.28)
        cornice(L, "x", 1, -44.5, x0, x1, h)
        roof_cap(L, x0, x1, -50, -44.5, h)
        n_shops = max(1, int((x1 - x0) / 9))
        for s in range(n_shops):
            a0 = x0 + (x1 - x0) * s / n_shops + 0.3
            a1 = x0 + (x1 - x0) * (s + 1) / n_shops - 0.3
            shopfront(L, "x", 1, -44.5, a0, a1, signs[(k + s) % len(signs)], shutter=((k + s) % 3 == 1),
                      sign_lit=((k + s) % 2 == 0), awning=(1.3, [0.20, 0.22, 0.20]) if (k + s) % 4 == 0 else None,
                      name=f"sshop{k}{s}")
    # sidewalks + kerbs (0.15 m), north and south
    W(L, "sidewalk_s", [-60, 0, -44.5], [60, 0.15, -41.5], C["pave"])
    W(L, "sidewalk_n_w", [-60, 0, -29.5], [-57, 0.15, -26.5], C["pave"])
    W(L, "sidewalk_n", [-52, 0, -29.5], [44, 0.15, -26.5], C["pave"])
    W(L, "sidewalk_n_e", [44, 0, -29.5], [60, 0.15, -26.5], C["pave"])
    for z in (-41.62, -29.5):
        S(L, [-60, 0.0, z], [60, 0.16, z + 0.12], C["kerb"], "concrete", "kerb")
    # road markings: double yellow centre line, lane dashes, the zebra across Pell St
    S(L, [-60, 0.012, -35.62], [60, 0.018, -35.5], PAL["yellow"], "drywall", "line")
    S(L, [-60, 0.012, -35.38], [60, 0.018, -35.5 + 0.12], PAL["yellow"], "drywall", "line")
    for x in range(-58, 60, 6):
        for z in (-38.9, -32.1):
            S(L, [x, 0.012, z - 0.06], [x + 3, 0.018, z + 0.06], PAL["line_white"], "drywall", "dash")
    for k in range(9):
        x = -56.6 + k * 0.5
        S(L, [x, 0.012, -28.9], [x + 0.3, 0.018, -27.0], PAL["line_white"], "drywall", "zebra")
    # boundary hoardings at both avenue ends: the dragnet's cordon (steel crowd barriers + hoarding)
    for x0, x1 in ((-60.0, -59.7), (59.7, 60.0)):
        W(L, None, [x0, 0, -44.5], [x1, 3.2, -26.5], [0.30, 0.31, 0.30], "drywall", prefix="cordon")
        for k in range(6):
            z = -43.5 + k * 3.0
            S(L, [x0 - 0.02, 0.4, z], [x1 + 0.02, 2.6, z + 2.4], [0.70, 0.66, 0.30] if k % 2 else C["grid_blue"],
              "drywall", "cordon_panel")
    # street lights (sodium, 7.5 m), alternating sides
    for k, x in enumerate((-44, -24, -4, 16, 36)):
        street_lamp(L, f"ave_n{k}", x, -29.05, -1.6)
    for k, x in enumerate((-34, -14, 6, 26, 47)):
        street_lamp(L, f"ave_s{k}", x, -41.95, 1.6)
    # street furniture: hydrants, newspaper boxes, bins, a bus shelter on the south side
    for x, z in ((-47.5, -29.0), (9.5, -29.0), (-18.0, -42.0), (31.0, -42.0)):
        S(L, [x - 0.15, 0.15, z - 0.15], [x + 0.15, 0.85, z + 0.15], [0.62, 0.12, 0.10], "steel", "hydrant", True)
    for x in (-21.0, 19.5):
        W(L, None, [x, 0.15, -27.2], [x + 0.6, 1.2, -26.75], [0.14, 0.30, 0.52], "steel", ("solid",), prefix="newsbox")
    W(L, "bus_shelter_back", [-9.0, 0.15, -44.35], [-4.0, 2.6, -44.25], [0.40, 0.55, 0.62], "glass")
    S(L, [-9.1, 2.6, -44.4], [-3.9, 2.7, -42.9], C["steel_dk"], "steel", "bus_shelter_roof")
    S(L, [-8.6, 0.15, -44.1], [-4.4, 0.6, -43.7], C["timber"], "drywall", "bus_bench", True)

    # ---- the WEST ROADBLOCK (x -30): jersey chicane, two SUVs, floodlight mast, SWAT truck ----
    jersey(L, -31.3, -41.4, -30.7, -38.4)
    jersey(L, -31.3, -38.4, -30.7, -35.4)
    jersey(L, -27.3, -32.6, -26.7, -29.6)
    jersey(L, -27.3, -35.6, -26.7, -32.6)
    _floodlight(L, "flood_w", -28.0, -43.1, 1)
    # ---- the EAST ROADBLOCK (x 33): APC across the eastbound lane, jerseys, mast ----
    jersey(L, 28.7, -41.4, 29.3, -38.4)
    jersey(L, 38.7, -32.6, 39.3, -29.6)
    _floodlight(L, "flood_e", 31.0, -43.1, 1)
    # road flares and cones at both checkpoints (studio)
    for x, z in ((-33.5, -36.0), (-25.0, -36.5), (26.5, -36.0), (41.0, -35.0)):
        S(L, [x - 0.18, 0, z - 0.18], [x + 0.18, 0.7, z + 0.18], [0.95, 0.45, 0.10], "drywall", "cone", True)
    L.box(None, [-35.2, 0.0, -35.9], [-35.0, 0.08, -35.7], "glass", ("light",), C["neon_red"], studio=True,
          prefix="flare_warn")
    L.box(None, [27.0, 0.0, -37.3], [27.2, 0.08, -37.1], "glass", ("light",), C["neon_red"], studio=True,
          prefix="flare_warn")


def _floodlight(L, name, x, z, facing):
    """A portable floodlight mast on a trailer: the dragnet's light on the avenue (world: the C++ light
    model counts its heads)."""
    W(L, None, [x - 1.0, 0.15, z - 0.6], [x + 1.0, 0.9, z + 0.6], [0.70, 0.60, 0.18], "steel", ("solid", "cover"),
      prefix=name + "_trailer")
    W(L, None, [x - 0.1, 0.9, z - 0.1], [x + 0.1, 6.6, z + 0.1], C["steel"], "steel", prefix=name + "_mast")
    S(L, [x - 1.1, 6.5, z - 0.06], [x + 1.1, 6.6, z + 0.06], C["steel"], "steel", name + "_bar")
    for k, dx in enumerate((-0.7, 0.7)):
        L.box(f"{name}_head_{k}", [x + dx - 0.3, 6.6, z + facing * 0.1], [x + dx + 0.3, 7.0, z + facing * 0.35],
              "glass", ("light",), "light_cool")


# ---------------------------------------------------------------------------------------- Pell Street
def _pell_street(L):
    # the buildings across Pell St: boundary
    segs = [(-26.5, -8, 15.0, C["brick_d"]), (-8, 12, 18.6, C["brick_b"]), (12, 30, 11.4, C["render_c"]),
            (30, 44, 15.0, C["brick_a"])]
    for k, (z0, z1, h, col) in enumerate(segs):
        W(L, f"pell_west_{k}", [-60, 0, z0], [-58.6, h, z1], col)
        floors = [4.2 + 3.6 * i for i in range(int((h - 4.2) / 3.6))]
        windows(L, "z", 1, -58.6, z0 + 0.5, z1 - 0.5, floors, max(2, int((z1 - z0) / 3.4)), f"pellw{k}", lit=0.3)
        cornice(L, "z", 1, -58.6, z0, z1, h)
        shopfront(L, "z", 1, -58.6, z0 + 0.4, z1 - 0.4, C["neon_yel"] if k % 2 else C["neon_blu"],
                  shutter=(k % 2 == 0), sign_lit=(k == 1), name=f"pshop{k}")
        if k in (1, 3):
            fire_escape(L, "z", 1, -58.6, z0 + 3.0, z0 + 7.5, floors, f"pellfe{k}")
    W(L, "pell_sidewalk_w", [-58.6, 0, -26.5], [-57, 0.15, 44], C["pave"])
    W(L, "pell_sidewalk_e", [-52, 0, -26.5], [-50, 0.15, 44], C["pave"])
    for x in (-57.12, -52.0):
        S(L, [x, 0.0, -26.5], [x + 0.12, 0.16, 44], C["kerb"], "concrete", "kerb")
    for k, z in enumerate((-14.0, 10.0, 34.0)):
        street_lamp(L, f"pell{k}", -57.4, z, 0.0, h=6.5)
    # the canal railing at Pell St's north end, an iron footbridge closed off by the dragnet
    W(L, "pell_rail", [-58.6, 0, 43.85], [-50, 1.1, 44.0], C["steel_dk"], "steel")
    S(L, [-56.0, 0.0, 44.0], [-53.0, 0.9, 50.0], C["rust"], "steel", "footbridge")
    S(L, [-56.2, 0.0, 43.4], [-52.8, 1.1, 43.6], [0.80, 0.70, 0.20], "drywall", "bridge_barrier", True)
    for z in (-19.0, -4.0, 22.0):
        S(L, [-51.9, 0.15, z], [-51.3, 1.1, z + 0.6], [0.16, 0.18, 0.17], "steel", "trashbin", True)


# ------------------------------------------------------------------------------------------ front row
FRONT = [  # name, x0, x1, roof, facade colour
    ("t1", -50.0, -36.0, 15.0, C["brick_b"]),
    ("t2", -36.0, -20.0, 18.6, C["render_a"]),
    ("t3", -20.0, -2.0, 15.0, C["brick_a"]),
    ("t4", 1.5, 24.0, 18.6, C["brick_c"]),
    ("t5", 24.0, 44.0, 15.0, C["render_b"]),
]


def _front_row(L):
    for name, x0, x1, h, col in FRONT:
        upper = [4.2 + 3.6 * i for i in range(int((h - 4.2) / 3.6) + 0)]
        if name in ("t1", "t3"):           # hollow shop ground floors (built in their own functions)
            W(L, f"{name}_upper", [x0, 4.2, -26.5], [x1, h, -12], col)
        else:
            W(L, f"{name}_mass", [x0, 0, -26.5], [x1, h, -12], col)
        windows(L, "x", -1, -26.5, x0 + 0.6, x1 - 0.6, upper, max(3, int((x1 - x0) / 3.0)), name + "front",
                lit=0.25, ac=0.12)
        windows(L, "x", 1, -12.0, x0 + 0.6, x1 - 0.6, upper, max(3, int((x1 - x0) / 3.0)), name + "rear",
                lit=0.3, ac=0.06)
        cornice(L, "x", -1, -26.5, x0, x1, h)
        roof_cap(L, x0, x1, -26.5, -12, h)
        S(L, [x0 + 0.1, 4.0, -26.68], [x1 - 0.1, 4.2, -26.5], C["sill"], "concrete", "string")
    # T2: a closed tailor (shutter), T4: Rainline Savings & Loan (dark glass), T5: a shuttered bodega
    shopfront(L, "x", -1, -26.5, -35.6, -20.4, [0.85, 0.82, 0.70], shutter=True, sign_lit=False, name="tailor")
    shopfront(L, "x", -1, -26.5, 2.0, 23.5, [0.88, 0.86, 0.80], glass_col=[0.08, 0.10, 0.12], sign_lit=True,
              name="bank")
    shopfront(L, "x", -1, -26.5, 24.5, 43.5, C["neon_red"], shutter=True, sign_lit=True,
              awning=(1.4, [0.16, 0.34, 0.20]), name="bodega")
    # fire escapes on the rear facades (the court side)
    fire_escape(L, "x", 1, -12.0, -48.5, -44.0, [4.2, 7.8, 11.4], "fe_t1")
    fire_escape(L, "x", 1, -12.0, -18.5, -14.0, [4.2, 7.8, 11.4], "fe_t3")
    fire_escape(L, "x", 1, -12.0, 26.0, 30.5, [4.2, 7.8, 11.4], "fe_t5")
    # Cutter's Alley: the 3.5 m service alley between T3 and T4
    for x in (-1.9, 1.4):
        S(L, [x, 0, -26.4], [x + 0.06, 3.0, -12.2], [0.20, 0.20, 0.20], "steel", "alley_pipe")
    lamp_head(L, "cutters_lamp", -0.25, 4.4, -18.0, "light_sodium")
    S(L, [-2.0, 4.4, -18.02], [1.5, 4.43, -17.98], [0.06, 0.06, 0.06], "steel", "cutters_lamp_span")   # hung on a span wire


# --------------------------------------------------------------------------------------- noodle bar
def _noodle_bar(L):
    """T1 ground floor: the Golden Lotus, closed for the night. The front is shuttered; the side door
    opens onto Pell St and the kitchen door into the yard (both 1.6 m: the AI walks through)."""
    x0, x1, z0, z1 = -50.0, -36.0, -26.5, -12.0
    t = 0.3
    # south: the shopfront is glass and a rolled-down shutter (solid)
    L.wall_x("lotus_front", x0, x1, z0 + t / 2, t, 0, 3.9, [(-48.8, -45.0, 0.6, 3.0, "glass"),
                                                           (-44.4, -42.6, 0.0, 3.0),
                                                           (-42.0, -37.0, 0.6, 3.0, "glass")],
             mat="concrete", color=C["brick_b"], glass={"color": [0.20, 0.14, 0.12]})
    W(L, "lotus_shutter", [-44.4, 0, z0 + 0.02], [-42.6, 3.0, z0 + 0.12], [0.40, 0.40, 0.42], "steel")
    L.wall_z("lotus_side", z0, z1, x0 + t / 2, t, 0, 3.9, [(-25.0, -22.0, 0.9, 2.6, "glass"), (-21.0, -19.4, 0.0, 2.4),
                                                          (-17.0, -15.0, 0.9, 2.6, "glass")],
             mat="concrete", color=C["brick_b"], glass={"color": [0.20, 0.14, 0.12]})
    L.wall_x("lotus_back", x0, x1, z1 - t / 2, t, 0, 3.9, [(-46.4, -44.8, 0.0, 2.3), (-41.5, -39.5, 1.3, 2.3, "glass")],
             mat="concrete", color=C["brick_b"], glass={"color": [0.30, 0.28, 0.22]})
    W(L, "lotus_party", [x1 - t, 0, z0], [x1, 3.9, z1], C["render_a"])
    L.slab("lotus_ceil", x0, x1, z0, z1, 3.9, 4.2, color="ceiling")
    # kitchen partition with the pass door
    L.wall_x("lotus_kitchen", x0 + t, x1 - t, -17.5, 0.15, 0, 3.9, [(-41.2, -39.6, 0, 2.3)], color="plaster")
    # dining room: the bar counter on the east wall (world), tables with chairs up (studio)
    W(L, "lotus_bar", [-38.4, 0, -24.0], [-36.3, 1.1, -19.0], C["timber"], "drywall", ("solid", "cover"))
    for r in range(2):
        for c in range(3):
            tx, tz = -47.4 + c * 3.0, -24.4 + r * 3.2
            S(L, [tx - 0.5, 0, tz - 0.5], [tx + 0.5, 0.75, tz + 0.5], [0.30, 0.10, 0.08], "drywall", "lotus_table", True)
            for dx in (-0.25, 0.25):
                S(L, [tx + dx - 0.18, 0.75, tz - 0.18], [tx + dx + 0.18, 1.2, tz + 0.18], [0.20, 0.08, 0.06],
                  "drywall", "lotus_chair_up")
    # kitchen: steel benches on the north wall, the wok range, a walk-in fridge
    W(L, "lotus_bench_w", [-49.7, 0, -13.1], [-47.0, 0.92, -12.3], C["steel"], "steel", ("solid", "cover"))
    W(L, "lotus_bench_e", [-43.5, 0, -13.1], [-37.0, 0.92, -12.3], C["steel"], "steel", ("solid", "cover"))
    W(L, "lotus_range", [-49.7, 0, -17.35], [-42.4, 0.92, -16.5], C["steel_dk"], "steel", ("solid", "cover"))
    W(L, "lotus_fridge", [-38.6, 0, -17.35], [-36.3, 2.4, -15.0], [0.78, 0.80, 0.80], "steel")
    S(L, [-49.6, 1.6, -17.3], [-42.5, 2.4, -16.4], C["steel"], "steel", "lotus_hood")
    floor_finish(L, x0 + t, x1 - t, z0 + t, -17.6, 0.0, [0.40, 0.14, 0.10], "lotus_floor")
    floor_finish(L, x0 + t, x1 - t, -17.4, z1 - t, 0.0, C["tile"], "lotus_tiles")
    # light: red lanterns over the tables (the neon bleeds onto the avenue), one kitchen tube
    for k, (lx, lz) in enumerate(((-46.0, -23.0), (-41.0, -21.0))):
        L.box(f"lotus_lantern_{k}", [lx - 0.25, 3.0, lz - 0.25], [lx + 0.25, 3.5, lz + 0.25], "glass", ("light",),
              [1.0, 0.30, 0.16])
    L.light_panel(-44.0, -14.8, 3.88, w=1.2, d=0.2, color="light_cool")
    # the front: the GOLDEN LOTUS sign in red neon, the side door sign on Pell St
    shopfront_sign = [0.98, 0.20, 0.14]
    L.box("lotus_sign", [-48.0, 4.35, -26.82], [-38.0, 5.35, -26.62], "glass", ("light",), shopfront_sign)
    S(L, [-50.0, 3.92, -27.9], [-36.0, 4.02, -26.5], [0.42, 0.06, 0.05], "drywall", "lotus_awning")
    S(L, [-50.0, 3.4, -27.92], [-36.0, 4.0, -27.84], [0.42, 0.06, 0.05], "drywall", "lotus_valance")


# ------------------------------------------------------------------------------ yard + laundromat
def _yard_and_laundromat(L):
    # ---- the noodle yard x[-50,-38] z[-12,0] ----
    L.wall_z("yard_w", -12, 0, -50.15, 0.3, 0, 3.2, [(-9.5, -5.5, 0, 2.6)], mat="concrete", color=C["brick_d"])
    W(L, "yard_gate_pell", [-50.25, 0, -9.5], [-50.05, 2.6, -5.5], C["steel_dk"], "steel")
    L.wall_x("yard_n", -50, -38, 0.15, 0.3, 0, 3.2, [(-45.6, -43.2, 0, 2.6)], mat="concrete", color=C["brick_d"])
    # the yard gate into the Wash Court: chained shut (the dragnet sentry in the court would see straight
    # down the yard through an open one) - the way through is the laundromat
    W(L, "yard_gate", [-45.6, 0, 0.05], [-43.2, 2.6, 0.25], C["steel_dk"], "steel")
    S(L, [-44.5, 0.9, 0.0], [-44.3, 1.3, 0.3], [0.55, 0.55, 0.52], "steel", "gate_chain")
    for k in range(7):
        x = -45.45 + k * 0.36
        S(L, [x, 0.1, 0.25], [x + 0.03, 2.5, 0.29], C["steel_dk"], "steel", "gate_bar")
    dumpster(L, -48.9, -2.6, along_x=False)
    W(L, "yard_drums", [-39.6, 0, -11.8], [-38.3, 0.95, -9.6], [0.20, 0.22, 0.26], "steel", ("solid", "cover"))
    W(L, "yard_crates", [-42.6, 0, -11.85], [-40.2, 1.1, -11.0], C["timber"], "drywall", ("solid", "cover"))
    S(L, [-42.5, 1.1, -11.8], [-41.0, 1.6, -11.1], [0.50, 0.62, 0.28], "drywall", "cabbage_crates", True)
    W(L, "yard_gas_cage", [-49.9, 0, -11.9], [-48.6, 1.6, -10.9], C["steel"], "steel")
    S(L, [-47.3, 3.4, -12.6], [-46.5, 4.0, -12.0], C["steel"], "steel", "steam_vent")      # kitchen extract
    lamp_head(L, "yard_bulb", -45.6, 2.7, -11.75, [1.0, 0.25, 0.14])                        # the red door lamp
    floor_finish(L, -49.85, -38.1, -11.85, -0.15, 0.0, C["yard"], "yard_conc")
    drainpipe(L, "x", 1, -12.0, -38.6, 15.0)

    # ---- Suds & Spin laundromat x[-38,-25] z[-12,0]: two storeys, ceiling 3.6 ----
    lx0, lx1, lz0, lz1 = -38.0, -25.0, -12.0, 0.0
    L.wall_z("laund_w", lz0, lz1, lx0 + 0.15, 0.3, 0, 3.6, [(-11.2, -8.0, 0.7, 2.8, "glass"), (-7.2, -5.6, 0, 2.3),
                                                           (-4.6, -0.9, 0.7, 2.8, "glass")],
             mat="concrete", color=C["render_c"], glass={"color": [0.30, 0.42, 0.48]})
    L.wall_x("laund_n", lx0, lx1, lz1 - 0.15, 0.3, 0, 3.6, [(-36.5, -32.5, 2.2, 3.1, "glass"), (-28.6, -27.0, 0, 2.3)],
             mat="concrete", color=C["render_c"], glass={"color": [0.30, 0.42, 0.48]})
    W(L, "laund_e", [lx1 - 0.3, 0, lz0], [lx1, 3.6, lz1 - 0.3], C["render_c"])
    L.slab("laund_ceil", lx0, lx1, lz0, lz1, 3.6, 3.9, color="ceiling")
    W(L, "laund_upper", [lx0, 3.9, lz0], [lx1, 7.5, lz1], C["render_c"])
    windows(L, "z", -1, lx0, lz0 + 0.5, lz1 - 0.5, [3.9], 4, "laundw", lit=0.5)
    windows(L, "x", 1, lz1, lx0 + 0.5, lx1 - 0.5, [3.9], 4, "laundn", lit=0.25)
    roof_cap(L, lx0, lx1, lz0, lz1, 7.5)
    shopfront(L, "z", -1, lx0, -11.6, -0.5, C["neon_blu"], sign_lit=True, name="laund")
    # back office (SE): File 04 is on its floor
    L.wall_z("laund_office_w", lz0, -7.6, -30.0, 0.15, 0, 3.6)
    L.wall_x("laund_office_n", -29.92, lx1 - 0.3, -7.6, 0.15, 0, 3.6, [(-29.0, -27.6, 0, 2.2)])   # 1.4 m: C++ AI door
    W(L, "laund_desk", [-27.2, 0, -11.65], [-25.5, 0.76, -10.6], C["timber"], "drywall", ("solid", "cover"))
    W(L, "laund_safe", [-29.85, 0, -11.65], [-29.0, 1.1, -10.9], [0.22, 0.24, 0.24], "steel")
    S(L, [-26.9, 0.76, -11.4], [-26.3, 1.1, -11.0], [0.15, 0.15, 0.17], "steel", "laund_monitor")
    L.light_panel(-27.6, -9.8, 3.58, w=0.6, d=0.6, color="light_warm")
    # machines: washers on the south wall, a back-to-back island, stacked dryers on the north wall
    W(L, "washers_s", [-37.6, 0, -11.95], [-30.6, 0.95, -11.2], [0.88, 0.88, 0.86], "steel", ("solid", "cover"))
    W(L, "washers_island", [-36.0, 0, -9.4], [-31.0, 0.95, -8.1], [0.88, 0.88, 0.86], "steel", ("solid", "cover"))
    W(L, "dryers_n", [-37.6, 0, -1.15], [-30.2, 1.95, -0.3], [0.80, 0.81, 0.80], "steel", ("solid", "cover"))
    W(L, "fold_table", [-36.0, 0, -4.6], [-31.0, 0.9, -3.6], [0.70, 0.70, 0.66], "drywall", ("solid", "cover"))
    W(L, "laund_vending", [-26.25, 0, -3.4], [-25.3, 1.85, -2.45], [0.70, 0.12, 0.10], "steel")
    for k in range(7):                                # washer doors (round glass) - dressing
        x = -37.1 + k * 1.0
        S(L, [x, 0.3, -11.22], [x + 0.6, 0.8, -11.18], [0.20, 0.24, 0.28], "glass", "washer_door")
        S(L, [x, 0.3, -8.12], [x + 0.6, 0.8, -8.08], [0.20, 0.24, 0.28], "glass", "washer_door")
    for k in range(7):
        x = -37.2 + k * 1.05
        for y in (0.25, 1.15):
            S(L, [x, y, -1.17], [x + 0.65, y + 0.6, -1.13], [0.18, 0.20, 0.22], "glass", "dryer_door")
    S(L, [-29.6, 0, -2.6], [-28.9, 0.9, -2.0], [0.50, 0.52, 0.56], "steel", "laundry_cart", True)
    S(L, [-36.9, 0, -2.6], [-35.5, 0.45, -2.2], [0.30, 0.30, 0.34], "drywall", "bench", True)
    floor_finish(L, lx0 + 0.3, lx1 - 0.3, lz0 + 0.05, lz1 - 0.3, 0.0, [0.66, 0.66, 0.62], "laund_floor")
    for k in range(12):                                # checker tiles
        x = lx0 + 0.6 + k * 1.0
        S(L, [x, 0.013, -7.6], [x + 0.5, 0.016, -4.8], [0.22, 0.22, 0.22], "drywall", "laund_check")
    # fluorescent tubes: the bright, exposed heart of the first half
    for x in (-35.0, -31.0):
        for z in (-9.8, -6.3, -2.6):
            L.light_panel(x, z, 3.58, w=1.25, d=0.22, color="light_cool")
    L.light_panel(-27.6, -4.4, 3.58, w=0.22, d=1.25, color="light_cool")


# ------------------------------------------------------------------------------------- Wash Court
def _wash_court(L):
    # west wall on Pell St with a chained iron gate, east wall to Cutter's Court
    L.wall_z("court_w", 0, 13.5, -50.15, 0.3, 0, 3.2, [(5.0, 8.0, 0, 2.6)], mat="concrete", color=C["brick_d"])
    W(L, "court_gate_pell", [-50.25, 0, 5.0], [-50.05, 2.6, 8.0], C["steel_dk"], "steel")
    W(L, "court_e", [-25.3, 0, 0], [-25.0, 3.2, 13.5], C["brick_d"])
    # R2: the rear tenement between the two courts
    W(L, "r2_mass", [-25.0, 0, -12], [-14.0, 10.8, 0], C["brick_c"])
    windows(L, "x", 1, 0.0, -24.5, -14.5, [3.6, 7.2], 3, "r2n", lit=0.35)
    windows(L, "z", 1, -14.0, -11.5, -0.5, [3.6, 7.2], 3, "r2e", lit=0.2)
    roof_cap(L, -25.0, -14.0, -12.0, 0.0, 10.8)
    fire_escape(L, "x", 1, 0.0, -21.5, -17.0, [3.6, 7.2], "fe_r2")
    # the shed in the NW corner, pallets, an old fridge, dumpsters on the alley wall
    W(L, "court_shed", [-49.85, 0, 9.4], [-47.4, 2.7, 13.5], C["rust"], "steel")
    S(L, [-50.0, 2.7, 9.2], [-47.2, 2.82, 13.5], [0.28, 0.30, 0.30], "steel", "shed_roof")
    dumpster(L, -42.6, 12.75, along_x=True, color=C["dumpster2"])
    dumpster(L, -26.6, 11.8, along_x=False)
    W(L, "court_pallets", [-39.8, 0, 7.4], [-38.6, 0.9, 8.6], C["timber"], "drywall", ("solid", "cover"))
    W(L, "court_fridge", [-48.6, 0, 1.0], [-47.9, 1.7, 1.7], [0.82, 0.82, 0.78], "steel")
    S(L, [-36.6, 0, 3.0], [-35.6, 0.72, 4.0], [0.85, 0.85, 0.82], "drywall", "plastic_table", True)
    for dx, dz in ((-0.6, 0.0), (0.6, 0.2), (0.0, 0.7)):
        S(L, [-36.1 + dx - 0.22, 0, 3.5 + dz - 0.22], [-36.1 + dx + 0.22, 0.45, 3.5 + dz + 0.22],
          [0.80, 0.80, 0.76], "drywall", "plastic_chair", True)
    for k, (px, pz) in enumerate(((-30.4, 0.9), (-25.8, 4.0), (-49.4, 4.0))):
        S(L, [px - 0.3, 0, pz - 0.3], [px + 0.3, 0.55, pz + 0.3], [0.36, 0.22, 0.16], "drywall", "planter", True)
        S(L, [px - 0.35, 0.55, pz - 0.35], [px + 0.35, 1.2, pz + 0.35], C["sheet_a"] if False else [0.16, 0.28, 0.12],
          "drywall", "plant")
    # mid-court cover on the crossing from the back door to the gap: a stack of laundry hampers and bread
    # crates (breaks dragnet_c's line from the west side; the court was 14 m of open ground)
    W(L, "court_crates", [-35.4, 0, 5.4], [-34.0, 1.25, 6.8], [0.20, 0.32, 0.44], "drywall", ("solid", "cover"))
    S(L, [-35.3, 1.25, 5.5], [-34.5, 1.6, 6.2], [0.62, 0.30, 0.16], "drywall", "court_crate_top", True)
    S(L, [-33.9, 0, 5.6], [-33.3, 0.6, 6.2], [0.20, 0.32, 0.44], "drywall", "court_crate_loose", True)
    # laundry lines across the court at 4.6 m, sheets hanging (sightline breakers in the browser); each
    # line runs between steel posts bolted to the tops of the court's 3.2 m side walls
    rng = Rng("laundry")
    for k, z in enumerate((3.2, 6.4, 9.6)):
        S(L, [-50.15, 4.6, z - 0.01], [-25.15, 4.62, z + 0.01], [0.75, 0.75, 0.72], "drywall", "line")
        for px in (-50.15, -25.15):
            S(L, [px - 0.04, 3.2, z - 0.04], [px + 0.04, 4.85, z + 0.04], C["steel_dk"], "steel", "line_post")
            S(L, [px - 0.04, 4.62, z - 0.25], [px + 0.04, 4.68, z + 0.25], C["steel_dk"], "steel", "line_arm")
        x = -48.5
        while x < -27:
            w = 0.8 + rng.r() * 1.2
            hgt = 0.8 + rng.r() * 0.9
            col = (C["sheet_a"], C["sheet_b"], C["sheet_c"], [0.80, 0.74, 0.50])[int(rng.r() * 4) % 4]
            S(L, [x, 4.6 - hgt, z - 0.015], [x + w, 4.58, z + 0.015], col, "drywall", "sheet")
            x += w + 0.4 + rng.r() * 1.6
    # the caged bulb over the laundromat's back door (the one bright spot Kira crosses)
    lamp_head(L, "court_bulb", -27.8, 3.05, 0.45, "light_warm")
    S(L, [-27.83, 3.05, 0.0], [-27.77, 3.1, 0.4], C["steel_dk"], "steel", "court_bulb_bracket")
    floor_finish(L, -49.85, -25.3, 0.3, 13.5, 0.0, C["yard"], "court_conc")
    for k in range(4):
        S(L, [-49.5 + k * 6.0, 0.012, 6.5], [-46.5 + k * 6.0, 0.016, 7.2], [0.05, 0.06, 0.07], "glass", "puddle")


# ----------------------------------------------------------------------------------- Cutter's Court
def _cutters_court(L):
    """The eastern rear court: the pawnshop's back door, Cutter's Alley, Kowalski Auto, a timber gate
    into the lane (breachable). dragnet_d and dragnet_h sweep it."""
    # T3 ground floor: Chen's Pawn & Loan (hollow), front door on the avenue, back door into the court
    x0, x1, z0, z1 = -20.0, -2.0, -26.5, -12.0
    L.wall_x("pawn_front", x0, x1, z0 + 0.15, 0.3, 0, 3.9, [(-19.2, -13.6, 0.6, 3.0, "glass"), (-12.8, -11.2, 0, 2.4),
                                                            (-10.4, -2.8, 0.6, 3.0, "glass")],
             mat="concrete", color=C["brick_a"], glass={"color": [0.18, 0.20, 0.16], "bars": True})
    L.wall_x("pawn_back", x0, x1, z1 - 0.15, 0.3, 0, 3.9, [(-9.6, -8.0, 0, 2.3)], mat="concrete", color=C["brick_a"])
    W(L, "pawn_wall_w", [x0, 0, z0], [x0 + 0.3, 3.9, z1], C["brick_a"])
    W(L, "pawn_wall_e", [x1 - 0.3, 0, z0], [x1, 3.9, z1], C["brick_a"])
    L.slab("pawn_ceil", x0, x1, z0, z1, 3.9, 4.2, color="ceiling")
    W(L, "pawn_counter_w", [-19.6, 0, -22.4], [-15.2, 1.0, -21.6], [0.30, 0.34, 0.36], "glass", ("solid", "cover"))
    W(L, "pawn_counter_e", [-8.2, 0, -22.4], [-3.0, 1.0, -21.6], [0.30, 0.34, 0.36], "glass", ("solid", "cover"))
    W(L, "pawn_shelves", [-19.7, 0, -17.0], [-19.0, 2.4, -13.0], C["timber"], "drywall")
    W(L, "pawn_safe", [-3.1, 0, -14.0], [-2.3, 1.4, -12.6], [0.18, 0.20, 0.20], "steel")
    for k in range(5):                                 # guitars on the wall, TVs, a neon "LOANS"
        S(L, [-18.4 + k * 0.9, 1.4, -12.32], [-18.0 + k * 0.9, 2.5, -12.28], [0.50, 0.24, 0.10], "drywall", "guitar")
    L.box("pawn_neon", [-9.2, 2.2, -26.36], [-6.4, 2.7, -26.3], "glass", ("light",), C["neon_yel"], studio=True,
          prefix="pawn_sign")
    L.light_panel(-11.0, -19.0, 3.88, w=1.2, d=0.25, color="light_cool")
    floor_finish(L, x0 + 0.3, x1 - 0.3, z0 + 0.3, z1 - 0.3, 0.0, C["lino"], "pawn_floor")
    S(L, [-20.0, 3.95, -27.7], [-2.0, 4.05, -26.5], [0.70, 0.56, 0.08], "drywall", "pawn_awning")
    S(L, [-20.0, 3.95, -27.72], [-2.0, 4.0, -27.62], [0.70, 0.56, 0.08], "drywall", "pawn_valance")
    shopfront_band = [0.90, 0.75, 0.10]
    S(L, [-16.0, 4.3, -26.7], [-6.0, 5.1, -26.5], shopfront_band, "drywall", "pawn_board")
    # R3 Kowalski Auto (two storeys, roller door shut)
    W(L, "r3_mass", [4.0, 0, -12.0], [18.0, 7.2, -2.0], C["render_b"])
    face_box(L, "x", 1, -2.0, 6.0, 12.0, 0.0, 3.6, 0.0, 0.08, [0.36, 0.38, 0.40], "steel", "roller")
    for k in range(18):
        face_box(L, "x", 1, -2.0, 6.0, 12.0, 0.1 + k * 0.2, 0.12 + k * 0.2, 0.08, 0.1, [0.28, 0.30, 0.32], "steel",
                 "roller_slat")
    face_box(L, "x", 1, -2.0, 5.0, 17.0, 4.0, 4.7, 0.0, 0.1, [0.80, 0.80, 0.76], "drywall", "kowalski_sign")
    windows(L, "x", 1, -2.0, 13.0, 17.5, [3.6], 2, "r3n", lit=0.0)
    roof_cap(L, 4.0, 18.0, -12.0, -2.0, 7.2)
    lamp_head(L, "kowalski_lamp", 9.0, 4.0, -1.8, "light_sodium")
    # court props: a car under a tarp, dumpsters, pallets, a dead tree, a hoop
    W(L, "tarp_car", [24.0, 0, 6.0], [28.6, 1.45, 8.0], [0.22, 0.26, 0.24], "drywall", ("solid", "cover"))
    dumpster(L, -8.0, 12.7, along_x=True)
    dumpster(L, 14.2, 12.55, along_x=False, color=C["dumpster2"])
    dumpster(L, 42.7, -6.0, along_x=False)
    W(L, "cc_pallets", [32.0, 0, 11.6], [34.6, 1.2, 13.3], C["timber"], "drywall", ("solid", "cover"))
    W(L, "cc_tree", [-6.2, 0, 4.8], [-5.8, 4.4, 5.2], PAL["bark"], "drywall")
    S(L, [-7.6, 3.6, 3.4], [-4.4, 5.2, 6.6], [0.18, 0.16, 0.12], "drywall", "dead_crown")
    S(L, [43.85, 2.7, 1.2], [44.0, 3.8, 3.0], [0.85, 0.85, 0.85], "glass", "hoop")
    S(L, [43.3, 2.95, 1.85], [43.85, 3.0, 2.35], PAL["hazard_red"], "steel", "rim")
    _lockups(L)
    # washing strung from R2's back windows to posts on the lock-up roofs (north-south lines)
    for k, x in enumerate((-22.5, -19.5, -16.5)):
        S(L, [x - 0.01, 4.4, 0.0], [x + 0.01, 4.42, LOCKUP_Z0 + 0.15], [0.75, 0.75, 0.72], "drywall", "line")
        S(L, [x - 0.04, LOCKUP_H, LOCKUP_Z0 + 0.1], [x + 0.04, 4.6, LOCKUP_Z0 + 0.18], C["steel_dk"], "steel",
          "line_post")
        S(L, [x - 0.06, 4.3, 0.0], [x + 0.06, 4.45, 0.12], C["steel_dk"], "steel", "line_pulley")
        rng = Rng(f"cc_laundry{k}")
        z = 0.8
        while z < LOCKUP_Z0 - 0.8:
            w = 0.7 + rng.r()
            S(L, [x - 0.015, 3.4 + rng.r() * 0.4, z], [x + 0.015, 4.38, z + w],
              (C["sheet_a"], C["sheet_c"], C["sheet_b"])[int(rng.r() * 3) % 3], "drywall", "sheet")
            z += w + 0.5 + rng.r() * 1.6
    # cover in the open middle of the court (it was 20 m of bare concrete): a builder's skip, two IBC
    # totes by the containers, a dead Transit van on flat tyres outside Kowalski's
    W(L, "cc_skip", [-4.0, 0, 3.4], [-0.4, 1.3, 5.2], [0.70, 0.46, 0.10], "steel", ("solid", "cover"))
    S(L, [-3.9, 1.3, 3.5], [-0.5, 1.55, 5.1], [0.30, 0.26, 0.22], "drywall", "skip_rubble")
    W(L, "cc_ibc", [33.6, 0, -1.4], [36.0, 1.15, -0.4], [0.82, 0.84, 0.80], "drywall", ("solid", "cover"))
    for x in (33.6, 34.8):
        S(L, [x + 0.05, 1.15, -1.35], [x + 1.15, 1.2, -0.45], C["steel"], "steel", "ibc_cage")
    W(L, "cc_van", [13.4, 0, 0.6], [18.6, 2.1, 2.6], [0.78, 0.78, 0.76], "steel", ("solid", "cover"))
    S(L, [13.35, 1.2, 0.75], [13.42, 1.85, 2.45], [0.08, 0.10, 0.12], "glass", "van_windscreen")
    S(L, [13.6, 0.9, 0.55], [18.4, 1.05, 0.6], [0.12, 0.30, 0.52], "drywall", "van_stripe")
    for x in (14.2, 17.6):
        for z in (0.55, 2.6):
            S(L, [x - 0.33, 0, z - 0.05], [x + 0.33, 0.55, z + 0.05], [0.06, 0.06, 0.06], "drywall", "van_tyre")
    for k, (lx, lz) in enumerate(((-12.0, -11.75), (22.0, -11.75))):
        lamp_head(L, f"cc_lamp_{k}", lx, 3.4, lz, "light_sodium")
    floor_finish(L, -24.95, 43.9, -11.9, 13.45, 0.0, [0.24, 0.235, 0.23], "cc_conc")
    # Kowalski Auto's yard: a stacked pair of 20 ft containers (world: cover and a sight block), a lean-to
    # over the work bay, tyre stacks, a car up on axle stands, drums, an engine hoist
    for k, (y0, x0, col) in enumerate(((0.0, 29.8, [0.46, 0.16, 0.10]), (2.59, 30.3, [0.12, 0.26, 0.42]))):
        W(L, f"container_{k}", [x0, y0, -11.7], [x0 + 6.06, y0 + 2.59, -9.26], col, "steel", ("solid", "cover"))
        for j in range(15):                    # corrugation
            x = x0 + 0.2 + j * 0.4
            S(L, [x, y0 + 0.1, -9.26], [x + 0.18, y0 + 2.49, -9.2], [c * 0.8 for c in col], "steel", "container_rib")
        S(L, [x0 + 6.06, y0 + 0.05, -11.65], [x0 + 6.1, y0 + 2.54, -9.31], [c * 0.9 for c in col], "steel",
          "container_doors")
        for z in (-11.0, -10.0):
            S(L, [x0 + 6.1, y0 + 0.1, z], [x0 + 6.14, y0 + 2.49, z + 0.04], C["steel_dk"], "steel", "container_bar")
    for x in (18.4, 22.6):
        W(L, None, [x, 0, -6.3], [x + 0.12, 3.2, -6.18], C["steel_dk"], "steel", prefix="leanto_post")
    S(L, [18.0, 3.2, -12.0], [23.2, 3.3, -6.0], [0.30, 0.32, 0.32], "steel", "leanto_roof")
    L.box("leanto_tube", [19.8, 3.05, -9.2], [21.0, 3.15, -9.0], "glass", ("light",), "light_cool", studio=True)
    W(L, "auto_bench", [18.3, 0, -11.9], [22.0, 0.95, -11.2], C["steel"], "steel", ("solid", "cover"))
    S(L, [18.6, 0.95, -11.8], [19.4, 1.25, -11.4], [0.60, 0.10, 0.08], "steel", "toolbox")
    W(L, "car_on_stands", [19.4, 0.45, -10.4], [21.3, 1.85, -6.9], [0.36, 0.38, 0.42], "steel", ("solid", "cover"))
    S(L, [19.6, 1.85, -9.6], [21.1, 2.25, -7.6], [0.10, 0.12, 0.14], "glass", "car_cabin")
    for x, z in ((19.5, -10.2), (21.0, -10.2), (19.5, -7.3), (21.0, -7.3)):
        S(L, [x - 0.12, 0, z - 0.12], [x + 0.12, 0.45, z + 0.12], PAL["hazard_red"], "steel", "axle_stand", True)
    rng = Rng("tyres")
    for k, (x, z) in enumerate(((23.0, -11.4), (23.9, -11.4), (23.0, -10.5), (26.8, -11.5), (16.6, -1.2))):
        hgt = 0.22 * (3 + int(rng.r() * 4))
        S(L, [x - 0.36, 0, z - 0.36], [x + 0.36, hgt, z + 0.36], [0.07, 0.07, 0.07], "drywall", "tyre_stack", True)
        S(L, [x - 0.4, 0, z - 0.26], [x + 0.4, hgt, z + 0.26], [0.07, 0.07, 0.07], "drywall", "tyre_stack")
    for k, (x, z) in enumerate(((27.6, -11.6), (28.4, -11.6), (27.6, -10.8))):
        S(L, [x - 0.29, 0, z - 0.29], [x + 0.29, 0.88, z + 0.29], (C["grid_blue"], C["rust"], [0.2, 0.3, 0.2])[k],
          "steel", "drum", True)
    S(L, [23.4, 0, -8.6], [24.4, 2.2, -8.5], PAL["yellow"], "steel", "hoist_mast")
    S(L, [23.4, 2.1, -8.6], [25.6, 2.2, -8.5], PAL["yellow"], "steel", "hoist_boom")
    S(L, [25.5, 1.3, -8.58], [25.52, 2.1, -8.52], C["steel_dk"], "steel", "hoist_chain")
    S(L, [25.2, 0.9, -8.8], [25.8, 1.3, -8.3], [0.26, 0.26, 0.28], "steel", "engine_block")
    L.box("kowalski_flood", [17.6, 4.6, -2.3], [18.0, 4.8, -1.9], "glass", ("light",), "light_cool", studio=True)
    # graffiti on the court side of the alley wall
    for k, (x, w, col) in enumerate(((-9.6, 3.2, [0.10, 0.45, 0.50]), (16.5, 4.0, [0.60, 0.16, 0.40]),
                                     (30.0, 2.6, [0.85, 0.70, 0.15]))):
        S(L, [x, 0.6, 13.47], [x + w, 2.2, 13.5], col, "drywall", "graffiti")
        S(L, [x + 0.3, 0.9, 13.45], [x + w - 0.4, 1.8, 13.47], [0.92, 0.92, 0.90], "drywall", "graffiti")
    # the pawnshop's back room cache (studio pickup) sits on this crate
    S(L, [-17.0, 0, -15.2], [-15.4, 0.7, -14.0], C["timber"], "drywall", "pawn_crate", True)


LOCKUP_Z0, LOCKUP_Z1, LOCKUP_H = 8.2, 13.5, 2.7
LOCKUP_BLOCKS = ((-25.0, 5), (-1.5, 5))       # (west end, bays) - 2.9 m bays, a 9 m yard between them


def _lockups(L):
    """Two rows of brick lock-up garages built against the alley wall's court side (5.3 m deep, 2.7 m to
    the felt roof, 2.9 m bays with 2.3 x 2.1 m up-and-over doors): they break Cutter's Court into a
    service yard instead of one bare 60 m lot, and give dragnet_h's side of the court sight blocks."""
    rng = Rng("lockups")
    door_cols = ([0.30, 0.34, 0.30], [0.36, 0.20, 0.14], [0.22, 0.28, 0.38], [0.42, 0.40, 0.34], C["rust"])
    for bi, (x0, bays) in enumerate(LOCKUP_BLOCKS):
        x1 = x0 + 2.9 * bays
        W(L, f"lockups_{bi}", [x0, 0, LOCKUP_Z0], [x1, LOCKUP_H, LOCKUP_Z1], C["brick_c"])
        S(L, [x0 - 0.05, LOCKUP_H, LOCKUP_Z0 - 0.25], [x1 + 0.05, LOCKUP_H + 0.08, LOCKUP_Z1], [0.12, 0.12, 0.13],
          "drywall", "lockup_felt")
        S(L, [x0 - 0.05, LOCKUP_H - 0.22, LOCKUP_Z0 - 0.27], [x1 + 0.05, LOCKUP_H + 0.1, LOCKUP_Z0 - 0.2],
          C["sill"], "concrete", "lockup_fascia")
        S(L, [x0, LOCKUP_H - 0.35, LOCKUP_Z0 - 0.4], [x1, LOCKUP_H - 0.25, LOCKUP_Z0 - 0.27], C["steel_dk"],
          "steel", "lockup_gutter")
        for side_x in (x0 + 0.1, x1 - 0.22):
            S(L, [side_x, 0, LOCKUP_Z0 - 0.2], [side_x + 0.12, LOCKUP_H - 0.3, LOCKUP_Z0 - 0.08], [0.20, 0.21, 0.22],
              "steel", "pipe")
        for k in range(bays):
            a = x0 + 2.9 * k
            roll = rng.r()
            col = door_cols[int(rng.r() * len(door_cols)) % len(door_cols)]
            face_box(L, "x", -1, LOCKUP_Z0, a + 0.3, a + 2.6, 0.0, 2.1, 0.0, 0.05, col, "steel", "lockup_door")
            for j in range(6):                 # the door's pressed ribs
                y = 0.25 + j * 0.32
                face_box(L, "x", -1, LOCKUP_Z0, a + 0.35, a + 2.55, y, y + 0.04, 0.05, 0.07,
                         [c * 0.8 for c in col], "steel", "lockup_rib")
            face_box(L, "x", -1, LOCKUP_Z0, a + 0.25, a + 2.65, 2.1, 2.24, 0.0, 0.08, C["sill"], "concrete",
                     "lockup_lintel")
            face_box(L, "x", -1, LOCKUP_Z0, a + 1.25, a + 1.65, 1.7, 1.95, 0.07, 0.08, [0.9, 0.9, 0.86], "drywall",
                     "lockup_number")
            if roll < 0.35:                    # a padlock hasp, a NO PARKING stencil
                face_box(L, "x", -1, LOCKUP_Z0, a + 1.4, a + 1.5, 0.35, 0.5, 0.05, 0.1, C["steel"], "steel",
                         "lockup_hasp")
            if roll > 0.7:
                S(L, [a + 0.5, 0.012, LOCKUP_Z0 - 1.6], [a + 2.4, 0.016, LOCKUP_Z0 - 1.2], PAL["yellow"], "drywall",
                  "no_parking")
    # one sodium bulkhead over the yard between the rows: a pool of light with dark doorways either side
    gap0 = LOCKUP_BLOCKS[0][0] + 2.9 * LOCKUP_BLOCKS[0][1]
    lamp_head(L, "lockup_lamp", gap0 + 0.12, 2.5, 10.0, "light_sodium", w=0.25, d=0.35)
    lamp_head(L, "lockup_lamp_b", 6.0, 2.55, LOCKUP_Z0 - 0.12, "light_warm", w=0.35, d=0.25)


# ------------------------------------------------------------------------- alley wall + back lane
BRICK_A_X = -14.0
BRICK_B_X = 6.0
GAP = (-32.6, -31.4)


def _alley_wall_and_lane(L):
    # the old brick alley wall, 4 m: the gap (1.2 m, rubble) and Cutter's Court's timber gate
    L.wall_x("alley_wall", -50.0, 44.0, 13.75, 0.5, 0, 4.0, [(GAP[0], GAP[1], 0.0, 2.3), (24.0, 26.4, 0.0, 2.6)],
             mat="concrete", color=C["brick_a"])
    W(L, "lane_gate", [24.0, 0, 13.6], [26.4, 2.6, 13.9], C["timber"], "drywall", ("solid", "destructible"))
    S(L, [24.0, 2.6, 13.55], [26.4, 2.7, 13.95], C["steel_dk"], "steel", "lane_gate_bar")
    S(L, [-50.0, 4.0, 13.45], [44.0, 4.12, 14.05], [0.42, 0.40, 0.38], "concrete", "wall_coping")
    # the gap: ragged brick edges and fallen bricks either side (studio, clear of the 1.2 m opening)
    for k, (x, y0, y1) in enumerate(((GAP[0] - 0.25, 2.0, 2.6), (GAP[1], 1.9, 2.5), (GAP[0] - 0.1, 2.3, 2.9))):
        S(L, [x, y0, 13.48], [x + 0.35, y1, 14.02], C["brick_b"], "concrete", "gap_edge")
    rng = Rng("gap_rubble")
    for k in range(10):
        side = -1 if k % 2 else 1
        x = (GAP[0] - 0.4 - rng.r() * 1.4) if side < 0 else (GAP[1] + 0.1 + rng.r() * 1.4)
        z = 13.0 + rng.r() * 1.7
        if 13.4 < z < 14.1:
            z = 12.9 if z < 13.75 else 14.6
        s = 0.18 + rng.r() * 0.2
        S(L, [x, 0, z], [x + s * 1.6, s * 0.6, z + s], C["brick_b"], "concrete", "rubble", True)
    drainpipe(L, "x", 1, 13.5, GAP[1] + 0.35, 4.0)

    # the lane's west end on Pell St: an open iron gate (2 m)
    L.wall_z("lane_w", 14.0, 19.5, -50.15, 0.3, 0, 3.2, [(15.7, 17.7, 0, 2.6)], mat="concrete", color=C["brick_d"])
    S(L, [-50.3, 2.6, 15.7], [-50.0, 3.2, 17.7], C["steel_dk"], "steel", "lane_gate_arch")
    # the two bricked-up arches across the lane (old dye-works gateways): piers (world) + arch, the
    # infill is the structural member Kira brings down with the 12 ga.
    # The arch head is studio-only (solid in the browser): after a breach the C++ sim re-rasterises the
    # breach's 8 m nav tiles with a 6.0 m ceiling (simulation.hpp consume_destruction_events ->
    # rebuild_dirty(geo_, 6.0f)), not nav_height, so a world arch at 3.6-4.4 m would turn into a 4.4 m
    # 'floor' across the opened lane and the C++ AI could never follow her through the breach (it would
    # re-plan every tick instead). Nothing in the C++ world reaches 3.6 m in the lane.
    for nm, x in (("brick_a", BRICK_A_X), ("brick_b", BRICK_B_X)):
        W(L, f"{nm}_pier_s", [x - 0.45, 0, 14.0], [x + 0.45, 4.4, 14.45], C["brick_d"])
        W(L, f"{nm}_pier_n", [x - 0.45, 0, 19.05], [x + 0.45, 4.4, 19.5], C["brick_d"])
        L.box(f"{nm}_arch", [x - 0.45, 3.6, 14.45], [x + 0.45, 4.4, 19.05], "concrete", ("solid",), C["brick_d"],
              studio=True)
        L.member(nm, [x - 0.25, 0.0, 14.45], [x + 0.25, 3.6, 19.05], hp=700, graph="alley_walls",
                 color=C["brick_b"], hp_studio=700.0)
        S(L, [x - 0.5, 4.4, 13.95], [x + 0.5, 4.55, 19.55], C["sill"], "concrete", "arch_coping")
        for k in range(4):                         # soot streaks + a faded stencil on the infill
            S(L, [x - 0.27, 0.5 + k * 0.7, 15.0 + k * 0.9], [x - 0.25, 1.0 + k * 0.7, 15.6 + k * 0.9],
              [0.28, 0.17, 0.14], "drywall", "soot", falls_with=nm)
    # bins, a skip, crates along the lane (cover, clear 1.4 m+ for the AI)
    for k, x in enumerate((-46.0, -38.5, -23.5, -7.5, 16.0)):
        W(L, None, [x, 0, 18.6], [x + 0.7, 1.1, 19.45], [0.12, 0.20, 0.14], "steel", ("solid", "cover"),
          prefix="wheelie_bin")
    W(L, "lane_skip", [11.4, 0, 18.0], [15.0, 1.3, 19.45], [0.62, 0.42, 0.10], "steel", ("solid", "cover"))
    W(L, "lane_crates", [-3.6, 0, 14.05], [-2.2, 1.0, 15.0], C["timber"], "drywall", ("solid", "cover"))
    W(L, "lane_mattress", [9.5, 0, 14.0], [11.2, 1.9, 14.3], [0.62, 0.58, 0.48], "drywall")
    # caged wall lamps on the north row's back walls: pools of light, long dark stretches between
    for k, x in enumerate((-41.0, -22.0, -4.0, 14.0, 27.0)):
        lamp_head(L, f"lane_lamp_{k}", x, 3.4, 19.3, "light_warm")
    # overhead: phone/power wires and a rope of washing across the lane
    for k, x in enumerate((-44.0, -28.0, -10.0, 2.0, 20.0)):
        wy = 6.2 + (k % 2) * 0.6
        S(L, [x, wy, 14.0], [x + 0.02, wy + 0.02, 19.5], [0.06, 0.06, 0.06], "steel", "wire")
        # the south end ties off on a bracket pole bolted to the alley wall's coping (the north end is
        # on the tenement's back wall)
        S(L, [x - 0.04, 4.12, 13.7], [x + 0.06, wy + 0.25, 13.8], C["steel_dk"], "steel", "wire_pole")
        S(L, [x - 0.12, wy - 0.04, 13.72], [x + 0.14, wy, 13.78], C["steel_dk"], "steel", "wire_insulator")


# ------------------------------------------------------------------------------------- north row
NORTH = [  # name, x0, x1, z0, roof, colour
    ("n1", -50.0, -31.0, 19.5, 10.8, C["brick_c"]),
    ("n2", -31.0, -12.0, 19.5, 14.4, C["brick_a"]),
    ("n3", -12.0, 10.0, 19.5, 10.8, C["render_a"]),
    ("n4", 10.0, 30.0, 19.5, 14.4, C["brick_b"]),
    ("n5", 30.0, 44.0, 26.0, 10.8, C["brick_d"]),
]


def _north_row(L):
    for name, x0, x1, z0, h, col in NORTH:
        W(L, f"{name}_mass", [x0, 0, z0], [x1, h, 44.0], col)
        floors = [3.6 * i for i in range(1, int(h / 3.6))]
        windows(L, "x", -1, z0, x0 + 0.6, x1 - 0.6, floors, max(3, int((x1 - x0) / 3.2)), name + "lane", lit=0.22,
                ac=0.15)
        windows(L, "x", 1, 44.0, x0 + 0.6, x1 - 0.6, [0.0] + floors, max(3, int((x1 - x0) / 3.2)), name + "canal",
                lit=0.3)
        cornice(L, "x", -1, z0, x0, x1, h)
        if name == "n4":                     # N4's roof is walkable: the fire escape tops out on it
            roof_cap(L, x0, x1, z0, 44.0, h, world=True, gaps=[("s", FE_X0 + 3.6, FE_X0 + 6.4), ("e", 28.0, 31.0)])
        elif name != "n5":
            roof_cap(L, x0, x1, z0, 44.0, h)
        # ground floor on the lane: steel back doors, a barred window
        for k in range(max(1, int((x1 - x0) / 9))):
            a = x0 + 2.0 + k * 9.0
            face_box(L, "x", -1, z0, a, a + 1.0, 0.0, 2.1, 0.0, 0.06, [0.24, 0.26, 0.28], "steel", "back_door")
            face_box(L, "x", -1, z0, a - 0.1, a + 1.1, 2.1, 2.25, 0.0, 0.08, C["sill"], "concrete", "door_head")
        drainpipe(L, "x", -1, z0, x1 - 0.4, h)
    fire_escape(L, "x", -1, 19.5, -46.0, -41.5, [3.6, 7.2], "fe_n1")
    fire_escape(L, "x", -1, 19.5, -26.0, -21.5, [3.6, 7.2, 10.8], "fe_n2")
    fire_escape(L, "x", -1, 19.5, -2.0, 2.5, [3.6, 7.2], "fe_n3")
    _n4_fire_escape(L)
    # rooftop clutter (the skyline from the stair tower; N4's is solid - Kira can walk that roof)
    for k, (x, z, y) in enumerate(((-40.0, 34.0, 10.8), (-20.0, 30.0, 14.4), (0.0, 36.0, 10.8), (20.0, 32.0, 14.4))):
        walk = k == 3
        if walk:
            water_tank(L, "n4_tank", x, z, y, 1.3, 2.2, 1.8)
        else:
            S(L, [x - 1.2, y, z - 1.2], [x + 1.2, y + 2.4, z + 1.2], [0.30, 0.22, 0.16], "drywall", "roof_tank")
        S(L, [x + 3.0, y, z - 4.0], [x + 4.4, y + 1.1, z - 2.8], [0.55, 0.56, 0.56], "steel", "roof_ac", walk)
        S(L, [x - 5.0, y, z + 2.0], [x - 3.4, y + 2.6, z + 3.6], C["render_a"], "concrete", "stair_bulkhead", walk)
        S(L, [x - 4.9, y + 0.0, z + 1.96], [x - 4.1, y + 2.1, z + 2.0], [0.24, 0.26, 0.28], "steel", "bulkhead_door")
    # N4's side wall above the taunt yard: a faded painted advert
    S(L, [29.92, 5.0, 20.5], [30.0, 9.0, 25.4], [0.52, 0.46, 0.30], "drywall", "ghost_sign")


FE_X0 = 20.0          # N4's fire escape on the lane: x[FE_X0, FE_X0 + 6]
FE_OUT = (17.4, 18.4)  # outer lane (the stairs)
FE_IN = (18.45, 19.45)  # inner lane (the platforms, against the wall)


def _n4_fire_escape(L):
    """The one fire escape in the lane whose drop stair has been left down: a real alternate up to N4's roof
    (and a 3.6 m drop onto N5's). All four flights climb east in the outer lane, 18 treads of 0.2 m;
    each platform runs the inner lane with a landing at each end, the stair coming up through the hatch."""
    a = FE_X0 + 1.0                          # each flight's first tread
    n, rise, run = 18, 0.2, 0.22
    for k, y in enumerate((0.0, 3.6, 7.2, 10.8)):
        treads(L, f"fe4_flight{k}", "+x", a, FE_OUT[0], FE_OUT[1], y, n, rise, run, thick=0.08)
        y2 = y + n * rise
        e0 = a + n * run                       # the east landing the flight arrives on
        if y2 < 14.0:
            W(L, f"fe4_deck{k}", [FE_X0, y2 - 0.1, FE_IN[0]], [FE_X0 + 6.0, y2, FE_IN[1]], C["steel_dk"], "steel")
            W(L, f"fe4_west{k}", [FE_X0, y2 - 0.1, FE_OUT[0]], [a, y2, FE_IN[0]], C["steel_dk"], "steel")
        else:                                  # the top: a short deck onto the roof through the parapet gap
            W(L, f"fe4_deck{k}", [FE_X0 + 3.6, y2 - 0.1, FE_IN[0]], [FE_X0 + 6.0, y2, 19.5], C["steel_dk"], "steel")
        W(L, f"fe4_east{k}", [e0, y2 - 0.1, FE_OUT[0]], [FE_X0 + 6.0, y2, FE_IN[0]], C["steel_dk"], "steel")
        # railings: balusters, top and mid rails on the outer edge and the ends (studio: open bars)
        S(L, [FE_X0, y2 + 0.95, FE_OUT[0] - 0.05], [FE_X0 + 6.0, y2 + 1.0, FE_OUT[0]], C["steel_dk"], "steel", "fe4_rail")
        S(L, [FE_X0, y2 + 0.45, FE_OUT[0] - 0.05], [FE_X0 + 6.0, y2 + 0.48, FE_OUT[0]], C["steel_dk"], "steel", "fe4_rail")
        for x in (FE_X0, FE_X0 + 5.96):
            S(L, [x, y2, FE_OUT[0] - 0.05], [x + 0.04, y2 + 1.0, FE_IN[1]], C["steel_dk"], "steel", "fe4_rail")
        for j in range(21):
            x = FE_X0 + 0.15 + j * 0.285
            S(L, [x, y2, FE_OUT[0] - 0.04], [x + 0.02, y2 + 0.95, FE_OUT[0] - 0.02], C["steel_dk"], "steel", "fe4_bar")
        # the stair's stringers and hand rail (a stepped rail following the flight)
        for j in range(0, n, 3):
            x = a + j * run
            yy = y + (j + 1) * rise
            S(L, [x, yy + 0.85, FE_OUT[0] + 0.02], [x + 3 * run, yy + 0.9, FE_OUT[0] + 0.06], C["steel_dk"], "steel",
              "fe4_handrail")
            S(L, [x, yy - 0.3, FE_OUT[0]], [x + 3 * run, yy - 0.08, FE_OUT[0] + 0.04], C["steel_dk"], "steel",
              "fe4_stringer")
        if y2 < 14.0:                          # the brackets under each platform
            for x in (FE_X0 + 0.3, FE_X0 + 3.0, FE_X0 + 5.6):
                S(L, [x, y2 - 0.7, 19.3], [x + 0.08, y2 - 0.1, 19.5], C["steel_dk"], "steel", "fe4_bracket")
                S(L, [x, y2 - 0.25, FE_OUT[0]], [x + 0.08, y2 - 0.1, 19.5], C["steel_dk"], "steel", "fe4_bracket")
    # the counterweight of the drop stair, hanging off the first platform
    S(L, [FE_X0 + 5.4, 2.4, 17.45], [FE_X0 + 5.7, 3.4, 17.7], C["rust"], "steel", "fe4_counterweight")


# ------------------------------------------------------------------ taunt yard + the stair tower
TOWER = {"xw": (32.4, 33.8), "xf": (33.8, 36.6), "xe": (36.6, 38.0), "lane_a": (23.2, 24.5),
         "spine": (24.5, 24.6), "lane_b": (24.6, 25.9)}
RISE, RUN, NSTEP = 0.18, 0.28, 10


def _taunt_yard_and_stair(L):
    T = TOWER
    za0, za1 = T["lane_a"]
    zb0, zb1 = T["lane_b"]
    xw0, xw1 = T["xw"]
    xf0, xf1 = T["xf"]
    xe0, xe1 = T["xe"]
    zl0, zl1 = za0, zb1
    for k in range(1, 7):                      # six flights of ten, 1.8 m each: ground -> N5 roof at 10.8
        base = 1.8 * (k - 1)
        top = base + 1.8
        if k % 2:                              # lane A, climbing east
            treads(L, f"stair_f{k}", "+x", xf0, za0, za1, base, NSTEP, RISE, RUN, solid_base=(k == 1))
            W(L, None, [xf0, base, za0 - 0.1], [xf1, top + 1.05, za0], C["steel_dk"], "steel", prefix="stair_rail")
            W(L, f"stair_land_e{k}", [xe0, top - 0.2, zl0], [xe1, top, zl1], C["steel_dk"], "steel")
            W(L, None, [xe1, top, zl0], [xe1 + 0.1, top + 1.05, zl1], C["steel_dk"], "steel", prefix="stair_rail")
            W(L, None, [xe0, top, za0 - 0.1], [xe1 + 0.1, top + 1.05, za0], C["steel_dk"], "steel", prefix="stair_rail")
        else:                                  # lane B, climbing west
            treads(L, f"stair_f{k}", "-x", xf1, zb0, zb1, base, NSTEP, RISE, RUN)
            zt = 26.0 if k == 6 else zl1        # the top landing runs onto the roof
            W(L, f"stair_land_w{k}", [xw0, top - 0.2, zl0], [xw1, top, zt], C["steel_dk"], "steel")
            W(L, None, [xw0 - 0.1, top, zl0], [xw0, top + 1.05, zt], C["steel_dk"], "steel", prefix="stair_rail")
            W(L, None, [xw0 - 0.1, top, za0 - 0.1], [xw1, top + 1.05, za0], C["steel_dk"], "steel", prefix="stair_rail")
    W(L, "stair_spine", [xf0, 0, T["spine"][0]], [xf1, 11.9, T["spine"][1]], [0.26, 0.28, 0.30], "steel")
    for x in (xw0 - 0.1, xe1):                 # the tower's corner posts (studio dressing)
        S(L, [x, 0, za0 - 0.15], [x + 0.1, 11.9, za0 - 0.05], C["steel_dk"], "steel", "stair_post")
    # the taunt wall: Rainline Cold Storage's blank west wall, GRID WANTED posters, one bare bulb
    rng = Rng("posters")
    for k in range(14):
        y = 1.0 + (k % 3) * 0.75 + rng.r() * 0.2
        z = 19.8 + (k // 3) * 1.15 + rng.r() * 0.2
        col = C["poster_red"] if k in (4, 7) else (C["poster"] if k % 3 else [0.62, 0.66, 0.70])
        S(L, [43.95, y, z], [43.99, y + 0.62, z + 0.45], col, "drywall", "poster")
    S(L, [43.93, 1.0, 20.6], [43.97, 2.9, 23.0], [0.08, 0.08, 0.09], "drywall", "taunt_board")    # the mark goes here
    lamp_head(L, "taunt_bulb", 43.75, 3.6, 21.8, [1.0, 0.82, 0.55], w=0.2, d=0.2)
    S(L, [43.6, 3.6, 21.75], [43.65, 4.4, 21.85], [0.06, 0.06, 0.06], "steel", "bulb_flex")
    # yard props
    dumpster(L, 31.2, 20.6, along_x=False, color=C["dumpster2"])
    W(L, "taunt_tyres", [40.2, 0, 24.6], [41.6, 1.0, 25.9], [0.08, 0.08, 0.08], "drywall", ("solid", "cover"))
    S(L, [39.0, 0.0, 19.7], [40.6, 0.25, 21.6], [0.50, 0.44, 0.36], "drywall", "old_mattress", True)


# ------------------------------------------------------------------------------------- the roofs
def _warehouse(L):
    # N5 roof: a walkable roof (world parapets with the stair tower's gap), water tank, AC, pigeon coop
    roof_cap(L, 30.0, 44.0, 26.0, 44.0, 10.8, world=True, gaps=[("s", 32.4, 33.8), ("w", 26.0, 44.0),
                                                                ("e", 26.0, 44.0)])
    water_tank(L, "n5_tank", 35.3, 34.8, 10.8, 1.6, 2.6, 2.2)
    W(L, "n5_ac_a", [37.2, 10.8, 27.2], [38.6, 12.0, 28.6], [0.58, 0.58, 0.56], "steel", ("solid", "cover"))
    W(L, "n5_ac_b", [31.0, 10.8, 30.0], [32.4, 12.0, 31.4], [0.58, 0.58, 0.56], "steel", ("solid", "cover"))
    W(L, "n5_coop", [38.4, 10.8, 40.4], [42.0, 12.6, 43.4], C["timber"], "drywall")
    S(L, [38.3, 12.6, 40.3], [42.1, 12.7, 43.5], [0.20, 0.20, 0.20], "steel", "coop_roof")
    W(L, "n5_vent", [31.4, 10.8, 38.0], [32.2, 12.2, 38.8], C["steel"], "steel")
    L.box("n5_lamp", [30.9, 12.6, 33.9], [31.1, 12.8, 34.1], "glass", ("light",), [1.0, 0.80, 0.50])
    # the steel stair from N5's roof up the warehouse wall: two flights of ten, landing between
    sx0, sx1 = 42.4, 43.9
    treads(L, "wstair_a", "+z", 31.0, sx0, sx1, 10.8, NSTEP, RISE, RUN)
    W(L, "wstair_land", [sx0, 12.4, 33.8], [sx1, 12.6, 35.2], C["steel_dk"], "steel")
    treads(L, "wstair_b", "+z", 35.2, sx0, sx1, 12.6, NSTEP, RISE, RUN)
    W(L, "wstair_top", [sx0, 14.2, 38.0], [44.0, 14.4, 39.6], C["steel_dk"], "steel")
    W(L, None, [sx0 - 0.1, 10.8, 31.0], [sx0, 13.65, 33.8], C["steel_dk"], "steel", prefix="wstair_rail")
    W(L, None, [sx0 - 0.1, 12.6, 33.8], [sx0, 15.45, 39.6], C["steel_dk"], "steel", prefix="wstair_rail")
    W(L, None, [sx0 - 0.1, 14.4, 39.6], [44.0, 15.45, 39.7], C["steel_dk"], "steel", prefix="wstair_rail")

    # ---- Rainline Cold Storage: the warehouse, x[44,60] z[-26.5,44], roof 14.4 ----
    W(L, "warehouse", [44.0, 0, -26.5], [60.0, 14.4, 44.0], C["brick_a"])
    roof_cap(L, 44.0, 60.0, -26.5, 44.0, 14.4, world=True, gaps=[("w", 38.0, 39.6)])
    for k in range(6):                         # tall arched windows on the avenue and the court
        a = 45.2 + k * 2.4
        face_box(L, "x", -1, -26.5, a, a + 1.4, 4.0, 11.5, -0.02, 0.03, C["win"], "glass", "wh_win")
        face_box(L, "x", -1, -26.5, a - 0.1, a + 1.5, 3.86, 4.0, 0.0, 0.14, C["sill"], "concrete", "wh_sill")
    for k in range(8):
        a = -24.0 + k * 4.5
        face_box(L, "z", -1, 44.0, a, a + 1.6, 4.0, 11.5, -0.02, 0.03, C["win"], "glass", "wh_win")
    face_box(L, "x", -1, -26.5, 47.0, 57.0, 0.0, 4.2, 0.0, 0.08, [0.34, 0.36, 0.38], "steel", "wh_dock_door")
    face_box(L, "x", -1, -26.5, 45.0, 59.0, 12.0, 13.6, 0.0, 0.08, [0.76, 0.72, 0.58], "drywall", "wh_name")
    face_box(L, "z", -1, 44.0, -10.0, 10.0, 12.2, 13.6, 0.0, 0.05, [0.62, 0.58, 0.46], "drywall", "wh_paint")
    cornice(L, "x", -1, -26.5, 44.0, 60.0, 14.4)
    # roof: skylights (raised glass, world), vents, a billboard to the avenue, the water tower
    for k in range(6):
        z = -22.0 + k * 8.0
        W(L, f"skylight_{k}", [49.6, 14.4, z], [54.4, 14.9, z + 5.0], [0.34, 0.44, 0.48], "glass")
        if k in (3, 5):
            L.box(f"skylight_glow_{k}", [51.0, 14.9, z + 1.5], [53.0, 14.95, z + 3.5], "glass", ("light",),
                  [0.70, 0.78, 0.82], studio=True)
    for k, (x, z) in enumerate(((46.4, 4.0), (57.6, -10.0), (46.4, 24.0))):
        W(L, None, [x - 0.5, 14.4, z - 0.5], [x + 0.5, 15.6, z + 0.5], C["steel"], "steel", prefix="wh_vent")
    for x in (46.0, 58.0):
        W(L, None, [x - 0.12, 14.4, -24.0], [x + 0.12, 21.0, -23.76], C["steel_dk"], "steel", prefix="billboard_post")
    S(L, [45.4, 17.0, -24.2], [58.6, 21.0, -24.0], [0.12, 0.18, 0.32], "drywall", "billboard")
    S(L, [46.4, 18.6, -24.25], [57.6, 19.6, -24.2], [0.92, 0.92, 0.88], "drywall", "billboard_text")
    for x in (48.0, 52.0, 56.0):
        L.box(None, [x - 0.2, 16.7, -24.9], [x + 0.2, 16.9, -24.6], "glass", ("light",), "light_cool", studio=True,
              prefix="billboard_head")
    top = water_tank(L, "wtower", 56.8, 33.3, 14.4, 2.5, 4.0, 3.2)
    S(L, [56.75, top + 1.0, 33.25], [56.85, top + 2.4, 33.35], C["steel_dk"], "steel", "wtower_mast")
    L.box("wtower_beacon", [56.65, top + 2.4, 33.15], [56.95, top + 2.65, 33.45], "glass", ("light",), C["neon_red"],
          studio=True)
    # the way out: a cable from the tower's anchor over the canal to the far bank
    S(L, [57.9, 18.0, 35.7], [58.0, 18.06, 58.0], [0.08, 0.08, 0.08], "steel", "zip_cable")
    W(L, "zip_anchor", [57.6, 14.4, 41.6], [58.4, 15.5, 42.4], C["steel_dk"], "steel")


def _canal(L):
    """The canal along the north edge: dark water, the far bank's warehouses (studio only)."""
    S(L, [-60, -1.4, 44.0], [60, -1.35, 50.0], C["water"], "glass", "canal_water")
    S(L, [-60, -1.4, 43.7], [60, 0.0, 44.0], [0.30, 0.30, 0.29], "concrete", "quay_wall")
    S(L, [-60, -1.4, 50.0], [60, 1.2, 50.6], [0.30, 0.30, 0.29], "concrete", "quay_far")
    for k, (x0, x1, h) in enumerate(((-60, -34, 12.0), (-34, -10, 18.0), (-10, 18, 9.0), (18, 40, 15.0),
                                     (40, 60, 21.0))):
        S(L, [x0, 1.2, 50.6], [x1, h, 58.0], (C["brick_d"], C["render_b"], C["brick_c"])[k % 3], "concrete",
          "far_bank")
        windows(L, "x", -1, 50.6, x0 + 1.0, x1 - 1.0, [4.0 + 3.6 * i for i in range(int((h - 4) / 3.6))],
                max(2, int((x1 - x0) / 4.0)), f"far{k}", lit=0.18, ac=0.0)


# ------------------------------------------------------------------------------------- gameplay
def _gameplay(L):
    V = L.volume
    # objective volumes
    V("dragnet_gap", [-32.0, 0.0, 13.75], 1.4, -0.5, 2.0)
    V("taunt_wall", [42.4, 0.0, 21.8], 1.6, -0.5, 2.0)
    V("rooftop_exit", [57.0, 14.4, 40.5], 1.8, 13.6, 17.0)
    # browser checkpoints (never overlapping an objective volume)
    V("v_laundromat", [-33.0, 0.0, -6.4], 2.0, -0.5, 2.6)
    V("v_wash_court", [-28.0, 0.0, 4.0], 2.0, -0.5, 2.6)
    V("v_back_lane", [-4.0, 0.0, 16.75], 2.4, -0.5, 2.6)
    V("v_stair_tower", [33.0, 0.0, 21.2], 1.6, -0.5, 2.6)
    V("v_rooftops", [36.0, 10.8, 29.5], 2.6, 10.2, 13.4)
    # escalation markers (the director's portals, roadblocks, landing zone) - all on the avenue
    V("portal_dragnet", [-54.5, 0.0, -36.0], 2.0, -1.0, 3.0)
    V("portal_east_road", [55.0, 0.0, -35.5], 2.0, -1.0, 3.0)
    V("roadblock_south", [-20.0, 0.0, -35.5], 3.0, -1.0, 3.0)
    V("lz_south_lot", [12.0, 0.0, -35.5], 3.0, -1.0, 3.0)

    # ---------------- the dragnet (C++ agents, all on the ground nav island) ----------------
    A = L.agent
    A("dragnet_a", [-40.0, -28.0], "guard", 1, [[-46.0, -28.0], [-32.0, -28.0]], floor_y=0.15, flashlight=True)
    A("dragnet_b", [-26.0, -37.2], "guard", 1, [[-34.0, -37.2], [-21.0, -37.2]], flashlight=True,
      route=[[-30.0, -37.2], [-21.0, -37.2]])  # the studio walks legs straight: stop short of jersey_1
    A("dragnet_radio", [-29.0, -34.0], "radio_operator", 1, [[-29.5, -34.0], [-27.8, -34.0]])
    A("dragnet_c", [-45.0, 6.0], "guard", 2, [[-45.0, 2.5], [-45.0, 11.5]], flashlight=True)
    A("dragnet_d", [-0.25, -20.0], "guard", 3, [[-0.25, -24.0], [-0.25, -5.0]], flashlight=True)
    A("dragnet_e", [35.5, -38.6], "guard", 4, [[35.5, -38.6], [35.5, -38.6]], yaw=PI)
    A("dragnet_f", [30.0, -32.6], "rifleman", 4, [[24.0, -32.6], [40.0, -32.6]],
      route=[[24.0, -32.6], [38.0, -32.6]])    # ... and short of jersey_5
    A("dragnet_g", [-54.5, -31.0], "guard", 5, [[-54.5, -31.0], [-54.5, -31.0]], yaw=0.0)
    A("dragnet_h", [27.0, 4.0], "guard", 6, [[16.0, 4.0], [38.0, 4.0]], flashlight=True)
    A("dragnet_k", [0.0, -43.0], "guard", 7, [[-10.0, -43.0], [12.0, -43.0]], floor_y=0.15)
    # browser-only extras: the SWAT crew at the west roadblock, a spotter at Pell St's canal end
    A("swat_a", [-40.5, -33.4], "rifleman", 11, None, studio_only=True, yaw=PI, idle=True, flashlight=True)
    A("swat_b", [-37.0, -39.2], "rifleman", 11, [[-37.0, -39.2], [-42.0, -39.2]], studio_only=True)  # along the van's far side
    A("pell_spotter", [-54.5, 40.5], "guard", 12, None, studio_only=True, yaw=PI, idle=True, flashlight=True)
    A("east_crew", [44.5, -33.0], "guard", 13, [[44.5, -33.0], [50.0, -33.0]], studio_only=True)

    # ---------------- vehicles ----------------
    L.vehicles = [
        {"type": "suv", "pos": [-34.0, 0.0, -32.6], "yaw": 0.35},        # nose-in across the westbound lane
        {"type": "suv", "pos": [-23.0, 0.0, -39.8], "yaw": 1.2},
        {"type": "interceptor", "pos": [19.0, 0.0, -30.75], "yaw": PI / 2},
        {"type": "apc", "pos": [34.0, 0.0, -36.8], "yaw": PI / 2},
        {"type": "suv", "pos": [-54.5, 0.0, 26.0], "yaw": 0.0},           # a GRID patrol car in Pell St
    ]
    # ---------------- intel ----------------
    L.intel = [{"file": 4, "pos": [-28.3, 0.0, -9.5]},     # DELTA SQUAD LIAISON LOG - the laundromat office
               {"file": 5, "pos": [37.6, 10.8, 32.6]}]     # PIPELINE: PORT OF EAST ISLAND - by N5's water tank
    L.traps = [{"kind": "elite_guards", "trigger": "alarm", "portal": "portal_dragnet", "count": 3}]
    L.loadout = {"gated": True, "left": "suppressed_9mm", "right": "breacher_12ga"}

    O = L.objectives
    O.append({"id": "slip_the_dragnet", "type": "reach_volume", "volume": "dragnet_gap", "max_heat": 0,
              "requires": []})
    O.append({"id": "collapse_alley", "type": "destroy_structure", "target": "alley_walls", "min_members": 2,
              "requires": ["slip_the_dragnet"]})
    O.append({"id": "leave_the_taunt", "type": "interact_volume", "volume": "taunt_wall",
              "requires": ["collapse_alley"]})
    O.append({"id": "extract_unseen", "type": "reach_volume", "volume": "rooftop_exit", "max_heat": 2,
              "requires": ["leave_the_taunt"]})
    L.beats = [
        {"pct": 0, "label": "OPENING IMAGE - floodlights on Kessler Avenue, Kira in the noodle yard",
         "when": "objective_done >= 0"},
        {"pct": 25, "label": "CATALYST - through the laundromat and the gap: the net closes on nothing",
         "when": "objective_done >= 1"},
        {"pct": 50, "label": "MIDPOINT - the back lane comes down behind her", "when": "objective_done >= 2"},
        {"pct": 75, "label": "BAD GUYS CLOSE IN - the scorpion mark, for Phoenix alone", "when": "objective_done >= 3"},
        {"pct": 100, "label": "FINALE - over the rooftops; Phoenix arrives to an empty lane and a message",
         "when": "mission_complete >= 1"},
    ]
    L.studio.update(_studio_data())


def _studio_data() -> dict:
    return {
        "level_id": "alley",
        "title": "LEVEL 3 - THE COLLAPSING ALLEY",
        "subtitle": "Sector 07 back lanes, Rainline",
        "briefing": "Phoenix has thrown his whole dragnet over Sector 07 to catch me. I slip it through the old "
                    "wall behind the laundromat, bring the back lane down behind me, leave him my mark, and I am "
                    "gone over the roofs before anyone knows I was here.",
        "next_level": "warehouse",
        "spawn_yaw": 0.75,
        "kit": {"left": "9mm-suppressed", "right": "12ga-breacher", "locked": ["smg-9", "45-sidearm", "40mm-gl"]},
        "par_seconds": 240,
        "headlamp": False,
        "checkpoints": [
            {"id": "noodle_yard", "pos": [-46.5, 0.0, -10.5], "yaw": 0.75},
            {"id": "laundromat", "on": "v_laundromat", "pos": [-34.0, 0.0, -6.4], "yaw": 1.5708},
            {"id": "wash_court", "on": "v_wash_court", "pos": [-27.8, 0.0, 2.0], "yaw": 0.0},
            {"id": "the_gap", "on": "dragnet_gap", "pos": [-31.0, 0.0, 16.4], "yaw": 1.5708},
            {"id": "back_lane", "on": "v_back_lane", "pos": [-4.0, 0.0, 16.4], "yaw": 1.5708},
            {"id": "taunt_yard", "on": "v_stair_tower", "pos": [33.0, 0.0, 21.0], "yaw": 1.5708},
            {"id": "rooftops", "on": "v_rooftops", "pos": [35.0, 10.8, 29.0], "yaw": 1.5708},
        ],
        "pickups": [
            {"id": "pawn_cache", "pos": [-16.2, 0.7, -14.6], "kind": "crate", "title": "CHEN'S BACK ROOM - SMG, .45",
             "gives": ["smg-9", "45-sidearm"]},
            {"id": "pipeline_crate", "pos": [39.4, 10.8, 31.6], "kind": "crate",
             "title": "PORT OF EAST ISLAND CRATE - 40 MM", "gives": ["40mm-gl"]},
        ],
        "agent_extras_note": "flashlights on the sweep teams; dragnet_c sweeps the Wash Court north-south",
        "vehicles": [
            {"type": "sedan", "pos": [-47.0, 0.0, -40.3], "yaw": PI / 2},
            {"type": "sedan", "pos": [8.0, 0.0, -40.3], "yaw": -PI / 2},
            {"type": "sedan", "pos": [-6.0, 0.0, -30.75], "yaw": PI / 2},
            {"type": "box_truck", "pos": [-54.5, 0.0, -9.0], "yaw": 0.0},
            {"type": "swat", "pos": [-39.5, 0.0, -36.6], "yaw": PI / 2},
            {"type": "technical", "pos": [44.0, 0.0, -39.6], "yaw": -PI / 2},
            {"type": "motorcycle", "pos": [-37.0, 0.0, 10.6], "yaw": 0.3},
            {"type": "motorcycle", "pos": [2.5, 0.0, 6.0], "yaw": -0.4},
        ],
    }


# ---------------------------------------------------------------------------------- the critical path
BRICK_A_APPROACH = (BRICK_A_X - 3.0, 0.0, 16.75, 0.4)
BRICK_B_APPROACH = (BRICK_B_X - 3.0, 0.0, 16.75, 0.4)
ROUTE = [
    {"name": "into the laundromat", "goal": (-36.6, 0.0, -6.4, 0.8)},
    {"name": "Winters File 04 (laundromat office)", "goal": (-28.3, 0.0, -9.5, 0.5)},
    {"name": "out the back door into the Wash Court", "goal": (-27.8, 0.0, 1.0, 0.8)},
    {"name": "through the gap in the alley wall", "goal": (-32.0, 0.0, 15.4, 0.8)},
    {"name": "breach the first arch (brick_a)", "goal": (BRICK_A_X + 2.5, 0.0, 16.75, 1.0), "remove": ["brick_a"]},
    {"name": "breach the second arch (brick_b)", "goal": (BRICK_B_X + 2.5, 0.0, 16.75, 1.0), "remove": ["brick_b"]},
    {"name": "the taunt wall", "goal": (42.4, 0.0, 21.8, 0.8)},
    {"name": "up the stair tower to N5's roof", "goal": (33.1, 10.8, 27.0, 0.8)},
    {"name": "Winters File 05 (water tank)", "goal": (37.6, 10.8, 32.6, 0.5)},
    {"name": "up the steel stair to the warehouse roof", "goal": (45.4, 14.4, 38.8, 0.8)},
    {"name": "rooftop exit", "goal": (57.0, 14.4, 40.5, 1.0)},
]

CPP_BOT = [
    {"stage": "into the laundromat", "crouch": 1},
    {"stage": "Winters File 04 (laundromat office)"},
    {"stage": "out the back door into the Wash Court", "crouch": 1},
    {"stage": "through the gap in the alley wall", "crouch": 1},
    {"stage": "breach the first arch (brick_a)", "approach": BRICK_A_APPROACH, "action": [("shoot", ["brick_a"], 0)]},
    {"stage": "breach the second arch (brick_b)", "approach": BRICK_B_APPROACH, "action": [("shoot", ["brick_b"], 0)]},
    {"stage": "the taunt wall", "after": [("interact", 20)]},
    {"stage": "up the stair tower to N5's roof"},
    {"stage": "Winters File 05 (water tank)"},
    {"stage": "up the steel stair to the warehouse roof"},
    {"stage": "rooftop exit"},
]

BOT_ROUTE = [
    {"stage": "into the laundromat"},
    {"stage": "Winters File 04 (laundromat office)", "radius": 0.5},
    {"stage": "out the back door into the Wash Court"},
    {"stage": "through the gap in the alley wall"},
    {"stage": "breach the first arch (brick_a)", "approach": BRICK_A_APPROACH,
     "action": {"kind": "shoot", "side": "r", "boxes": ["brick_a"]}},
    {"stage": "breach the second arch (brick_b)", "approach": BRICK_B_APPROACH,
     "action": {"kind": "shoot", "side": "r", "boxes": ["brick_b"]}},
    {"stage": "the taunt wall", "after": {"kind": "interact", "volume": "taunt_wall"}},
    {"stage": "up the stair tower to N5's roof"},
    {"stage": "Winters File 05 (water tank)", "radius": 0.5},
    {"stage": "up the steel stair to the warehouse roof"},
    {"stage": "rooftop exit"},
]

HEADER = """===========================================================================
m2 - LEVEL 3: THE COLLAPSING ALLEY - GENERATED by tools/levels/build_m2.py; edit the script.
Phoenix's GRID dragnet sweeps the Sector 07 back lanes in the rain. Kira slips the net
through a gap in the alley wall before anyone sees her, brings the brick down behind her
in the back lane, leaves the scorpion mark Phoenix keeps finding at her scenes, and is
gone over the rooftops unseen. gridc compiles world/objectives/intel/traps/loadout to
bin/m2_alley_trap_phoenix.gmb (GMB v3); the studio also reads `studio:`.
==========================================================================="""

BOT_DOC = """m2 "The Collapsing Alley" as the C++ scripted player ghosts it: crouched
through the laundromat and the Wash Court (dragnet_c sweeps its west side),
through the gap, the 12 ga into both bricked-up arches (20 m apart, so the
heat of one collapse has decayed before the next), the scorpion mark, up the
stair tower, Winters File 05 on N5's roof, the warehouse roof, gone."""

SPEC = mk.MissionSpec(
    mid="m2", level_id="alley", out_yaml="content/missions/m2_alley_trap_phoenix.yaml",
    route=ROUTE, cpp_bot=CPP_BOT, bot_route=BOT_ROUTE, gun_hand=0, blade_hand=255,
    max_ticks=4700, bot_doc=BOT_DOC, header=HEADER)


if __name__ == "__main__":
    sys.exit(mk.cli(build, SPEC))
