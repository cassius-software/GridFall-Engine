#!/usr/bin/env python3
"""Generate content/missions/m0_recess_rush.yaml - Level 1, the tutorial: RECESS RUSH.

    python3 tools/levels/build_m0.py            # rewrite the YAML
    python3 tools/levels/build_m0.py --check    # exit 1 if the checked-in YAML is stale

THE PITCH
  P.S. 19, Rainline Elementary, Sector 07. Closed for years; the Grid now runs it as an intake
  annex. Its old bell system still rings the school timetable, and the guards keep to it: when the
  RECESS bell rings, the shift changes and the yard gate stands open for one hour. Kira wakes in
  the detention room with the wall clock already running. She has until the bell.

  Someone has been through here before her and left chalk marks for whoever came next - drawn like
  kids' doodles so the Grid ignores them. Every doodle answers one WHY, simply enough for an
  eight-year-old, and each answer is the reason the next lesson matters (the "5 whys" chain):

    WHY HURRY?      the bell opens the gate for one hour         -> move, run, duck, hop, climb
    WHY SNEAK?      if they SEE you, they TELL                   -> shadows, small+slow, sneak behind
    WHY STOP HIM?   the one with the radio tells EVERYONE        -> quiet shots, stop the caller
    WHY BREAK IT?   doors get locked, walls are thinner          -> big gun, breach, posts hold stuff
    WHY SLOW DOWN?  some doors are too fast for you              -> lamp, Venom

  After the bell: the POP QUIZ. The yard, the field and the bus depot are a graded final exam on
  everything the game can do (stealth, radio, CQC, armor, collapse, Venom, breaching, vehicles,
  heat, intel), marked out of 10 - full marks is a PhD.

LAYOUT (metres; +X east, +Z north, Y up; floors at 0 / 3.8, basement -4)
  main building x[-50,26] z[-12,12], two storeys west of x=12, 7.2 m double-height dining hall
  gym x[26,54] z[-14,12], 9 m tall, locker room + stairs down to the boiler room
  boiler room x[30,52] z[-13.6,4] at -4, service tunnel north under the courtyard, ramp up at z 16-22
  courtyard z[12,26]; the RECESS fence at z=26 with its gate into the field
  exam: athletic field x[-58,-2] (bleachers, press box, water tower), bus depot x[2,58] (garage,
  gatehouse), exit gate in the north fence at x[40,46] -> Rainline street
"""
from __future__ import annotations

import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from levelkit import Level  # noqa: E402

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
OUT = os.path.join(ROOT, "content", "missions", "m0_recess_rush.yaml")

F1, C1, F2, C2 = 0.0, 3.4, 3.8, 7.2       # floor / ceiling heights
EXT, COR, DIV = 0.40, 0.24, 0.20          # wall thickness: exterior, corridor, divider
DOOR_H = 2.2
GAP = (-31.5, -28.5, -1.68, 1.68)         # the hole in the ground-floor corridor (x0, x1, z0, z1)
WIN = (1.0, 2.4)                          # window sill / head above the floor
PI = math.pi


def build() -> Level:
    L = Level("recess_rush", "sector_07_rainline_ps19", bounds=[-62.0, 62.0, -24.0, 56.0],
              spawn=[-47.6, 0.0, -4.4], spawn_yaw=PI / 2, nav_height=3.35)
    barred = {"bars": True, "color": "glass"}                      # exterior: security glass + bars
    pane = {"destructible": True, "color": [0.55, 0.72, 0.78]}     # interior glass: breaks

    # =====================================================================
    # ground plane: one slab with the two basement stair holes
    # =====================================================================
    L.slab("ground", -62, 62, -24, 56, -1.0, 0.0,
           holes=[(46, 52, -13.6, -11.6), (38, 41, 16, 22), GAP], mat="bedrock", color=[0.12, 0.12, 0.13])
    # the corridor floor over the old crawlspace: whole in the C++ world, fallen in for the studio
    # player (studio.remove + teaching boxes) - the jump lesson. The C++ capsule cannot jump.
    L.box("gap_floor", [GAP[0], -1.0, GAP[2]], [GAP[1], 0.0, GAP[3]], "concrete", ("solid",), [0.12, 0.12, 0.13])

    # =====================================================================
    # MAIN BUILDING - ground floor
    # =====================================================================
    def win_ops(a0, a1, n, y0=WIN[0], y1=WIN[1], w=1.6):
        step = (a1 - a0) / n
        return [(a0 + step * (k + 0.5) - w / 2, a0 + step * (k + 0.5) + w / 2, y0, y1, "glass") for k in range(n)]

    # exterior: south (z=-12), north (z=+12), west (x=-50); brick, barred windows
    south_ops = (win_ops(-49.5, -42.5, 2) + win_ops(-41.5, -31.5, 3) + win_ops(-30.5, -20.5, 3)
                 + win_ops(-19.5, -13.5, 1) + win_ops(-12.5, -4.5, 2))
    L.wall_x("ext_s1", -50, -4, -12, EXT, F1, C1 + 0.4, south_ops, mat="concrete", color="brick", glass=barred)
    north_ops = (win_ops(-49.5, -39.5, 3) + win_ops(-38.5, -28.5, 3) + win_ops(-27.5, -17.5, 3)
                 + win_ops(-16.5, -6.5, 2) + win_ops(7.5, 17.5, 3) + [(21.0, 23.0, 0.0, DOOR_H + 0.3)])
    L.wall_x("ext_n1", -50, 26, 12, EXT, F1, C1 + 0.4, north_ops, mat="concrete", color="brick", glass=barred)
    L.box("vest_door", [21.0, 0.0, 11.85], [23.0, DOOR_H + 0.3, 12.15], "steel", ("solid",), "door_steel")
    L.wall_z("ext_w1", -12, 12, -50, EXT, F1, C1 + 0.4, win_ops(-11, -2.5, 2) + win_ops(2.5, 11, 2),
             mat="concrete", color="brick", glass=barred)

    # corridor walls (z = -1.8 and +1.8), x -50..26
    d = DOOR_H
    cs_ops = [(-46.6, -45.4, 0, d),                      # detention door (open)
              (-37.0, -36.0, 0, d, "closed"),            # office
              (-26.0, -25.0, 0, d, "closed"),            # classroom 101
              (-19.8, -16.8, 0, d),                      # stair W
              (-9.0, -8.0, 0, d, "closed"),              # restrooms
              (4.0, 6.0, 0, d, "closed"),                # cafeteria doors - chained
              (7.6, 10.4, 0, 2.6, "breach"),             # drywall breach section (member)
              ]
    _corridor_wall(L, "cor_s1", -50, 26, -1.8, F1, C1, cs_ops, cafe_chain=(4.0, 6.0))
    cn_ops = [(-45.0, -44.0, 0, d, "closed"), (-34.0, -33.0, 0, d, "closed"), (-23.0, -22.0, 0, d, "closed"),
              (-12.0, -11.0, 0, d, "closed"), (-2.7, -1.5, 0, d),            # janitor (open)
              (0.4, 3.2, 0, d),                                              # stair E
              (12.0, 13.0, 0, d, "closed"), (19.0, 25.0, 0, 2.8)]            # music, vestibule arch
    _corridor_wall(L, "cor_n1", -50, 26, 1.8, F1, C1, cn_ops)
    L.member("breach_wall", [7.6, 0.0, -1.92], [10.4, 2.6, -1.68], hp=120, graph="breach_wall", mat="drywall",
             flags=["solid", "destructible", "sound_portal"], color=[0.86, 0.80, 0.62], hp_studio=240.0)

    # dividers, ground south rooms (z -12..-1.8)
    for x in (-42, -31, -20, -13):
        L.wall_z(f"div_gs_{abs(x)}", -12, -1.8, x, DIV, F1, C1)
    L.wall_z("cafe_w", -12, -1.8, -4, DIV, F1, C2, mat="drywall", color="plaster_blu")
    L.wall_z("kitchen_part", -12, -1.8, 20, DIV, F1, C1, [(-6.2, -5.0, 0, d)], color="plaster_blu")
    # dividers, ground north rooms (z 1.8..12)
    for x in (-39, -28, -17, -6, 0, 7, 18):
        L.wall_z(f"div_gn_{abs(x)}_{'p' if x >= 0 else 'n'}", 1.8, 12, x, DIV, F1, C1)

    # corridor rubble: the ceiling came down east of the west stairs
    L.box("rubble_core", [-12.6, 0, -1.68], [-10.4, C1, 1.68], "concrete", ("solid", "cover"), [0.42, 0.40, 0.37])
    for k, (x0, z0, h) in enumerate([(-13.6, -1.6, 0.9), (-13.3, 0.3, 1.5), (-14.2, -0.6, 0.45)]):
        L.box(f"rubble_{k}", [x0, 0, z0], [x0 + 1.1, h, z0 + 1.2], "concrete", ("solid", "cover"), [0.46, 0.44, 0.40])

    # ceiling / first-floor slab over the two-storey part, roof slabs
    L.slab("slab1", -50, 12, -12, 12, C1, F2,
           holes=[(-20, -13, -11.8, -6.8), (0, 7, 6.8, 11.8), (-4, 12, -12, -1.8)], color="ceiling")
    L.slab("roof_e", 12, 26, -1.8, 12, C1, F2, color="ceiling")          # single storey east
    L.slab("roof_k", 20, 26, -12, -1.8, C1, F2, color="ceiling")         # kitchen
    L.slab("roof", -50, 12, -12, 12, C2, C2 + 0.4, color=[0.30, 0.30, 0.30])
    L.slab("roof_cafe", 12, 20, -12, -1.8, C2, C2 + 0.4, color=[0.30, 0.30, 0.30])

    # =====================================================================
    # MAIN BUILDING - second floor (x -50..12)
    # =====================================================================
    s2_ops = win_ops(-49.5, -39.5, 3, F2 + WIN[0], F2 + WIN[1]) + win_ops(-38.5, -28.5, 3, F2 + WIN[0], F2 + WIN[1]) \
        + win_ops(-27.5, -20.5, 2, F2 + WIN[0], F2 + WIN[1]) + win_ops(-12.5, -4.5, 2, F2 + WIN[0], F2 + WIN[1])
    L.wall_x("ext_s2", -50, -4, -12, EXT, C1 + 0.4, C2 + 0.4, s2_ops, mat="concrete", color="brick", glass=barred)
    n2_ops = (win_ops(-49.5, -39.5, 3, F2 + WIN[0], F2 + WIN[1]) + win_ops(-38.5, -28.5, 3, F2 + WIN[0], F2 + WIN[1])
              + win_ops(-27.5, -17.5, 3, F2 + WIN[0], F2 + WIN[1]) + win_ops(-16.5, -0.5, 5, F2 + WIN[0], F2 + WIN[1])
              + win_ops(7.5, 11.5, 1, F2 + WIN[0], F2 + WIN[1]))
    L.wall_x("ext_n2", -50, 12, 12, EXT, C1 + 0.4, C2 + 0.4, n2_ops, mat="concrete", color="brick", glass=barred)
    L.wall_z("ext_w2", -12, 12, -50, EXT, C1 + 0.4, C2 + 0.4, win_ops(-11, -2.5, 2, F2 + WIN[0], F2 + WIN[1])
             + win_ops(2.5, 11, 2, F2 + WIN[0], F2 + WIN[1]), mat="concrete", color="brick", glass=barred)
    L.wall_z("ext_e2", -1.8, 12, 12, EXT, C1 + 0.4, C2 + 0.4, win_ops(-1.2, 1.2, 1, F2 + WIN[0], F2 + WIN[1])
             + win_ops(8, 11.5, 1, F2 + WIN[0], F2 + WIN[1]), mat="concrete", color="brick", glass=barred)
    c2s = [(-45.0, -44.0, F2, F2 + d, "closed"), (-34.0, -33.0, F2, F2 + d, "closed"),
           (-25.0, -24.0, F2, F2 + d),                  # classroom 203 (open: a hiding place)
           (-16.2, -13.4, F2, F2 + d),                  # stair W arrival
           (-9.0, -8.0, F2, F2 + d)]                    # teachers' lounge (open)
    _corridor_wall(L, "cor_s2", -50, -4, -1.8, F2, C2, c2s)
    c2n = [(-45.0, -44.0, F2, F2 + d, "closed"), (-34.0, -33.0, F2, F2 + d),     # 205 open
           (-23.1, -21.9, F2, F2 + d),                                           # 206 open
           (-15.6, -14.4, F2, F2 + d), (-3.6, -2.4, F2, F2 + d),                 # library doors
           (3.8, 6.8, F2, F2 + d),                                               # stair E top
           (9.0, 10.0, F2, F2 + d, "closed")]                                    # art store
    _corridor_wall(L, "cor_n2", -50, 12, 1.8, F2, C2, c2n)
    for x in (-39, -28, -20, -13):
        L.wall_z(f"div_2s_{abs(x)}", -12, -1.8, x, DIV, F2, C2)
    L.wall_z("div_2n_39", 1.8, 12, -39, DIV, F2, C2)
    L.wall_z("div_2n_28", 1.8, 12, -28, DIV, F2, C2, [(5.9, 7.1, F2, F2 + d)])   # 205 <-> 206 connecting door
    L.wall_z("div_2n_17", 1.8, 12, -17, DIV, F2, C2)
    L.wall_z("div_2n_0", 1.8, 12, 0, DIV, F2, C2)
    L.wall_z("div_2n_7", 1.8, 12, 7, DIV, F2, C2)
    # gallery: the first-floor corridor overlooks the dining hall over a steel balustrade
    L.box("gallery_rail", [-4.0, F2, -1.92], [12.0, F2 + 1.05, -1.68], "steel", ("solid", "cover"), "steel_dark",
          seethrough=True)
    # dining hall shell above the single-storey roofs
    L.wall_x("cafe_n_hi", 12, 20, -1.8, COR, C1, C2, color="plaster_blu")
    L.wall_z("cafe_e_hi", -12, -1.8, 20, DIV, C1, C2, color="plaster_blu")
    cafe_s = win_ops(-3.5, 19.5, 6, 1.0, 3.0)
    L.wall_x("ext_cafe_s", -4, 20, -12, EXT, F1, C2 + 0.4, cafe_s + win_ops(-3.5, 19.5, 6, 4.4, 6.4),
             mat="concrete", color="brick", glass=barred)
    L.wall_x("ext_kitchen_s", 20, 26, -12, EXT, F1, C1 + 0.4, win_ops(20.5, 25.5, 1), mat="concrete",
             color="brick", glass=barred)

    # stairwells
    _stair_w(L)
    _stair_e(L)

    # =====================================================================
    # DINING HALL: the mezzanine on three taped columns (collapse lesson)
    # =====================================================================
    for k, x in enumerate((3.2, 9.4, 15.6)):
        L.member(f"mezz_col_{'abc'[k]}", [x - 0.3, 0.0, -9.9], [x + 0.3, 3.0, -9.3], hp=300, graph="mezzanine",
                 color=[0.62, 0.60, 0.56], hp_studio=420.0, tag="weak")
        for yb in (0.9, 1.9):                                    # red-and-white hazard tape bands
            L.box(None, [x - 0.32, yb, -9.92], [x + 0.32, yb + 0.12, -9.28], "drywall", (), "hazard_red",
                  studio=True, prefix="tape")
    L.member("mezz_deck", [0.2, 3.0, -12.0 + EXT / 2], [19.6, 3.3, -9.3], hp=900, graph="mezzanine",
             supported_by=["mezz_col_a", "mezz_col_b", "mezz_col_c"], color=[0.48, 0.47, 0.45], hp_studio=900.0)
    L.box("mezz_rail", [1.6, 3.3, -9.42], [19.6, 4.3, -9.3], "steel", ("solid",), "steel_dark", seethrough=True,
          falls_with="mezz_deck")
    L.flight("mezz_stair", "-z", -3.2, 0.2, 1.4, 0.0, 3.3, 12, 0.5, mat="steel", color="steel_dark")
    # cafeteria tables (cover) and the serving counter
    for r in range(3):
        for c in range(4):
            x0 = 2.4 + c * 4.3
            z0 = -8.0 + r * 1.9
            L.box(None, [x0, 0, z0], [x0 + 2.8, 0.76, z0 + 0.8], "drywall", ("solid", "cover"), "wood", prefix="table")
    L.box("counter", [20.4, 0, -11.4], [21.2, 1.0, -7.2], "steel", ("solid", "cover"), "steel")   # kitchen pass
    L.box("freezer", [23.5, 0, -11.6], [25.6, 2.4, -9.6], "steel", ("solid",), [0.80, 0.82, 0.84])

    # =====================================================================
    # GYM, coach's office (armory), locker room + stairs down
    # =====================================================================
    gym_hi = win_ops(27, 53, 8, 6.0, 8.2, 2.0)
    L.wall_x("gym_s", 26, 54, -14, EXT, F1, 9.0, gym_hi, mat="concrete", color="brick_dark", glass=barred)
    L.wall_x("gym_n", 26, 54, 12, EXT, F1, 9.0, gym_hi + [(38.5, 41.5, 0.0, 2.6)], mat="concrete",
             color="brick_dark", glass=barred)
    # the courtyard door is chained in the studio (the way out is the boiler room and the fire shutter);
    # the C++ capsule never goes below y 0 (physics/movement.hpp), so its world leaves the door open
    L.box("gym_n_door", [38.5, 0, 11.85], [41.5, 2.6, 12.15], "steel", ("solid",), "door_steel", studio=True)
    L.wall_z("gym_e", -14, 12, 54, EXT, F1, 9.0, win_ops(-13, 11, 6, 6.0, 8.2, 2.0), mat="concrete",
             color="brick_dark", glass=barred)
    L.wall_z("gym_w", -14, 12, 26, EXT, F1, 9.0, [(-8.9, -7.7, 0, d), (-1.0, 1.0, 0, d, "closed")],
             mat="concrete", color="brick_dark")
    L.box("gym_w_chain", [25.7, 0, -1.0], [26.3, d, 1.0], "steel", ("solid",), "door_steel")
    L.slab("gym_roof", 26, 54, -14, 12, 9.0, 9.5, color=[0.30, 0.30, 0.30])
    # bleachers along the north wall, split by the aisle to the courtyard door
    for i in range(5):
        for k, (x0, x1) in enumerate(((30.0, 38.2), (41.8, 50.0))):
            L.box(f"bleach_{i}" if k == 0 else f"bleach_{i}_e", [x0, 0.0, 7.0 + 0.9 * i], [x1, 0.40 * (i + 1), 11.8],
                  "drywall", ("solid", "cover"), "wood")
    # coach's office
    L.wall_z("coach_e", -14, -9, 32, DIV, F1, 3.0)
    L.wall_x("coach_n", 26, 32, -9, DIV, F1, 3.0, [(26.8, 29.2, 1.0, 2.2, "glass"), (29.9, 31.1, 0, d)],
             glass=pane)
    L.slab("coach_ceil", 26.2, 32, -13.8, -9, 3.0, 3.2, color="ceiling", studio=True)
    # locker room
    L.wall_z("lock_w", -14, -6, 44, DIV, F1, 3.0, [(-8.3, -7.1, 0, d)])
    L.wall_x("lock_n", 44, 54, -6, DIV, F1, 3.0)
    L.slab("lock_ceil", 44, 53.8, -13.8, -6, 3.0, 3.2, color="ceiling", studio=True)
    L.box("lock_rail_n", [46, 0, -11.6], [52, 1.0, -11.45], "steel", ("solid",), "steel")
    L.box("lock_rail_w", [45.85, 0, -13.6], [46.0, 1.0, -11.45], "steel", ("solid",), "steel")
    L.flight("base_stair", "+x", 46.0, -13.6, -11.6, -4.0, 0.0, 20, 0.3, color="concrete")
    # hoops
    for x, s in ((27.2, 1), (52.8, -1)):
        L.box(None, [x - 0.1, 2.6, -1.0], [x + 0.1, 3.8, 1.0], "glass", ("solid",), [0.85, 0.88, 0.90], prefix="hoop")
        L.box(None, [x + s * 0.1, 3.0, -0.25], [x + s * 0.6, 3.05, 0.25], "steel", (), "hazard_red", studio=True,
              prefix="rim")

    # =====================================================================
    # BOILER ROOM (basement), service tunnel, ramp up into the courtyard
    # =====================================================================
    L.slab("base_floor", 30, 52, -13.6, 4, -5.0, -4.0, color=[0.36, 0.36, 0.35])
    L.slab("tunnel_floor", 38, 41, 4, 22, -5.0, -4.0, color=[0.36, 0.36, 0.35])
    L.wall_z("base_w", -13.6, 4, 30, EXT, -4.0, -1.0, mat="concrete", color=[0.44, 0.43, 0.41])
    L.wall_z("base_e", -11.6, 4, 52, EXT, -4.0, -1.0, mat="concrete", color=[0.44, 0.43, 0.41])
    L.wall_x("base_s", 30, 52, -13.6, EXT, -4.0, -1.0, mat="concrete", color=[0.44, 0.43, 0.41])
    L.wall_x("base_n", 30, 52, 4, EXT, -4.0, -1.0, [(38.0, 41.0, -4.0, -1.0)], mat="concrete",
             color=[0.44, 0.43, 0.41])
    L.wall_z("tun_w", 4, 22, 38, EXT, -4.0, -1.0, mat="concrete", color=[0.40, 0.40, 0.38])
    L.wall_z("tun_e", 4, 22, 41, EXT, -4.0, -1.0, mat="concrete", color=[0.40, 0.40, 0.38])
    L.flight("ramp", "+z", 16.0, 38.2, 40.8, -4.0, 0.0, 20, 0.3, color="concrete")
    for x0 in (37.75, 41.05):
        L.box(None, [x0, 0, 16.0], [x0 + 0.2, 1.05, 22.0], "steel", ("solid",), "yellow", prefix="ramp_rail")
    L.box("ramp_rail_s", [37.75, 0, 15.8], [41.25, 1.05, 16.0], "steel", ("solid",), "yellow")
    # boilers and tanks (cover, darkness)
    L.box("boiler_a", [33.0, -4, -10.5], [37.0, -1.6, -6.5], "steel", ("solid", "cover"), [0.30, 0.22, 0.18])
    L.box("boiler_b", [33.0, -4, -3.5], [37.0, -1.6, 0.5], "steel", ("solid", "cover"), [0.30, 0.22, 0.18])
    L.box("tank_hw", [43.0, -4, -5.0], [46.0, -1.2, -2.0], "steel", ("solid", "cover"), [0.48, 0.50, 0.52])
    for k, z in enumerate((-12.0, -8.0, -4.0, 0.0, 2.6)):
        L.box(None, [30.2, -1.45, z], [51.8, -1.25, z + 0.2], "steel", (), [0.40, 0.30, 0.22], studio=True,
              prefix="pipe")

    # =====================================================================
    # COURTYARD + the RECESS fence
    # =====================================================================
    L.fence("recess_fence_w", "x", -58, -31, 26.0)
    L.fence("recess_fence_e", "x", -25, 58, 26.0)
    L.box("recess_gate", [-31.0, 0, 25.9], [-25.0, 2.6, 26.1], "steel", ("solid",), "door_steel", studio=True,
          tag="recess_gate", seethrough=True)
    L.fence("fence_w", "z", -24, 50, -58.0)
    L.fence("fence_e", "z", -24, 50, 58.0)
    L.fence("fence_s", "x", -58, 58, -20.0)
    for k, (x, z) in enumerate([(-44, 18), (-30, 17), (-14, 19), (4, 18), (20, 17), (48, 19)]):
        L.tree(f"court_tree_{k}", x, z, h=6.5)
    for k, x in enumerate((-38, -22, -6, 10)):
        L.box(None, [x, 0, 21.5], [x + 2.4, 0.75, 22.3], "drywall", ("solid", "cover"), "wood", prefix="picnic")
    L.box("bell_post", [35.2, 0, 23.8], [35.4, 3.0, 24.0], "steel", ("solid",), "steel_dark")
    L.box("bell", [35.0, 2.6, 23.6], [35.6, 3.1, 24.2], "steel", (), [0.80, 0.60, 0.22], studio=True)

    # =====================================================================
    # EXAM: the athletic field
    # =====================================================================
    L.box("field_grass", [-57.6, 0.0, 26.4], [-2.4, 0.012, 49.6], "drywall", (), "grass", studio=True)
    for k, (x0, x1, z0, z1) in enumerate([(-54, -6, 28.5, 29.3), (-54, -6, 46.7, 47.5), (-54.8, -54, 28.5, 47.5),
                                           (-6, -5.2, 28.5, 47.5)]):
        L.box(None, [x0, 0.012, z0], [x1, 0.02, z1], "drywall", (), "track", studio=True, prefix="track")
    L.box("field_mid", [-30.1, 0.012, 30.0], [-29.9, 0.022, 46.0], "drywall", (), "line_white", studio=True)
    for x in (-50.0, -10.0):                                     # goal frames
        L.box(None, [x - 0.06, 0, 35.4], [x + 0.06, 2.4, 35.52], "steel", ("solid",), "line_white", prefix="goal")
        L.box(None, [x - 0.06, 0, 40.48], [x + 0.06, 2.4, 40.6], "steel", ("solid",), "line_white", prefix="goal")
        L.box(None, [x - 0.06, 2.3, 35.4], [x + 0.06, 2.42, 40.6], "steel", ("solid",), "line_white", prefix="goal")
    # stands: six 0.375 m rows, a 5 m back screen wall (nothing climbable reaches the fence)
    for i in range(6):
        L.box(f"fbleach_{i}", [-46.0, 0, 42.6 + 0.8 * i], [-22.0, 0.375 * (i + 1), 48.9], "steel",
              ("solid", "cover"), [0.62, 0.64, 0.66])
    L.box("stand_back", [-46.2, 0, 48.9], [-21.8, 5.0, 49.2], "concrete", ("solid",), [0.40, 0.40, 0.42])
    L.wall_x("press_s", -38, -30, 46.8, DIV, 2.25, 4.8, [(-37.4, -30.6, 3.0, 4.2, "glass")], mat="drywall",
             color=[0.34, 0.38, 0.44], glass=pane)
    L.wall_z("press_w", 46.8, 48.9, -38, DIV, 2.25, 4.8, color=[0.34, 0.38, 0.44])
    L.wall_z("press_e", 46.8, 48.9, -30, DIV, 2.25, 4.8, [(47.3, 48.5, 2.25, 2.25 + d)], color=[0.34, 0.38, 0.44])
    L.slab("press_roof", -38.2, -29.8, 46.6, 49.2, 4.8, 5.0, color=[0.26, 0.28, 0.32])
    # the water tower (collapse question): four legs hold the tank over the gap in the inner fence
    legs = []
    for k, (x, z) in enumerate([(-10.3, 33.6), (-6.3, 33.6), (-10.3, 37.6), (-6.3, 37.6)]):
        legs.append(L.member(f"tower_leg_{k}", [x, 0, z], [x + 0.6, 6.0, z + 0.6], hp=300, graph="water_tower",
                             mat="steel", color=[0.50, 0.46, 0.40], hp_studio=380.0, tag="weak"))
    L.member("tower_tank", [-11.2, 6.0, 32.8], [-4.8, 9.6, 39.2], hp=2000, graph="water_tower", mat="steel",
             supported_by=legs, color=[0.62, 0.64, 0.60], hp_studio=5000.0)
    # inner fence between the field and the depot, with the gap under the tower's shadow
    L.fence("inner_fence_s", "z", 26.0, 33.0, -2.0)
    L.fence("inner_fence_n", "z", 39.0, 50.0, -2.0)
    for k, (x, z) in enumerate([(-52, 31.0), (-52, 45.0), (-8, 31.0), (-8, 45.5)]):
        L.lamp_post(f"field_light_{k}", x, z, h=11.0, color="light_sodium")

    # =====================================================================
    # EXAM: the bus depot - parking, garage (tank), gatehouse, the exit gate
    # =====================================================================
    # staff lot: nose-out stalls on the south edge (3 m stalls, an 8 m aisle to turn into - cars cannot
    # turn at rest). C++ sees parked cars; the studio swaps each for a drivable one (studio.vehicles).
    for k, (x, col) in enumerate(STALL_CARS):
        L.car(f"car_{k}", x, 29.4, along_x=False, color=col)
    for k in range(6):
        L.box(None, [2.45 + 3.0 * k, 0.012, 26.9], [2.55 + 3.0 * k, 0.02, 31.9], "drywall", (), "line_white",
              studio=True, prefix="stall_line")
    L.bus("bus_a", 9.0, 41.0)
    L.bus("bus_b", 9.0, 45.6)
    # garage x[20,40] z[34,46], 5 m, drywall shell, steel roll-up door + a breachable panel
    gar_ops = [(26.0, 32.0, 0.0, 4.2, "member_door"), (34.0, 37.0, 0.0, 2.6, "member_breach")]
    L.wall_x("gar_s", 20, 40, 34, EXT, F1, 5.0, gar_ops, mat="drywall", color=[0.66, 0.66, 0.62])
    L.member("garage_door", [26.0, 0, 33.85], [32.0, 4.2, 34.15], hp=700, graph="garage", mat="steel", tag="armored",
             flags=["solid", "destructible", "sound_portal"], color=[0.52, 0.55, 0.58], hp_studio=820.0)
    L.member("garage_breach", [34.0, 0, 33.88], [37.0, 2.6, 34.12], hp=120, graph="garage", mat="drywall",
             flags=["solid", "destructible", "sound_portal"], color=[0.80, 0.76, 0.60], hp_studio=240.0)
    L.wall_x("gar_n", 20, 40, 46, EXT, F1, 5.0, mat="drywall", color=[0.66, 0.66, 0.62])
    L.wall_z("gar_w", 34, 46, 20, EXT, F1, 5.0, mat="drywall", color=[0.66, 0.66, 0.62])
    L.wall_z("gar_e", 34, 46, 40, EXT, F1, 5.0, mat="drywall", color=[0.66, 0.66, 0.62])
    L.slab("gar_roof", 19.8, 40.2, 33.8, 46.2, 5.0, 5.3, color=[0.36, 0.36, 0.36])
    L.box("gar_bench", [36.0, 0, 44.6], [39.6, 0.9, 45.6], "steel", ("solid", "cover"), "steel_dark")
    # gatehouse with the second radio
    L.wall_x("gh_s", 46, 50, 44, DIV, F1, 2.8, [(46.6, 49.4, 1.0, 2.2, "glass")], glass=pane, color=[0.70, 0.70, 0.66])
    L.wall_z("gh_w", 44, 48, 46, DIV, F1, 2.8, [(44.9, 46.1, 0, d)], color=[0.70, 0.70, 0.66])
    L.wall_z("gh_e", 44, 48, 50, DIV, F1, 2.8, [(44.6, 47.4, 1.0, 2.2, "glass")], glass=pane, color=[0.70, 0.70, 0.66])
    L.slab("gh_roof", 45.8, 50.2, 43.8, 48.2, 2.8, 3.0, color=[0.36, 0.36, 0.36])
    # perimeter: north fence with the exit gate; the street beyond
    L.fence("fence_n_w", "x", -58, 40, 50.0, h=4.0)       # 4 m ball-stop fence behind the field stands
    L.fence("fence_n_e", "x", 46, 58, 50.0, h=4.0)
    L.member("exam_gate", [40.0, 0, 49.85], [46.0, 3.0, 50.15], hp=400, graph="exam_gate", mat="steel", tag="armored",
             flags=["solid", "destructible", "sound_portal"], color=[0.30, 0.33, 0.36], hp_studio=2400.0)
    L.box("street", [-62, 0.0, 50.4], [62, 0.01, 56], "bedrock", (), [0.10, 0.10, 0.11], studio=True)
    for k, x in enumerate((-40, -10, 20, 50)):
        L.lamp_post(f"street_light_{k}", x, 54.5)
    L.lamp_post("depot_light_a", 18.0, 31.0, h=7.5)
    L.lamp_post("depot_light_b", 44.0, 38.0, h=7.5)
    L.lamp_post("depot_light_c", 4.0, 47.0, h=7.5)
    L.lamp_post("court_light_a", -20.0, 24.6, h=6.0, color="light_warm")
    L.lamp_post("court_light_b", 14.0, 24.6, h=6.0, color="light_warm")
    # south street dressing seen through the windows
    for k, x in enumerate((-44, -20, 4, 30)):
        L.lamp_post(f"south_light_{k}", x, -17.0, h=6.0)
    for k, x in enumerate((-36, -8, 18)):
        L.car(f"south_car_{k}", x, -22.5, along_x=True, color=("car_b", "car_c", "car_a")[k], studio=True)

    _dress_interiors(L)
    _lights(L)
    _gameplay(L)
    return L


# ---------------------------------------------------------------------------
def _corridor_wall(L: Level, prefix, x0, x1, z, y0, y1, ops, cafe_chain=None):
    """Corridor wall: openings that are 'closed' get a door leaf, 'breach' stays open for a member."""
    clean = []
    for o in ops:
        kind = o[4] if len(o) > 4 else "door"
        clean.append((o[0], o[1], o[2], o[3]))
        if kind == "closed":
            mat, col = ("steel", "door_steel") if (cafe_chain and abs(o[0] - cafe_chain[0]) < 0.01) else ("drywall", "door")
            L.box(None, [o[0], o[2], z - 0.06], [o[1], o[3], z + 0.06], mat, ("solid",), col, prefix=prefix + "_door")
    L.wall_x(prefix, x0, x1, z, COR, y0, y1, clean, color="plaster")


def _stair_w(L: Level):
    """U-stair x[-20,-13] z[-12,-1.8]: in from the corridor, up -z to the landing against the
    exterior wall, back +z to the first floor. 20 risers of 0.19 m, 0.30 m goings, 1.9 m landing."""
    L.flight("stw_f1", "-z", -6.8, -20.0, -16.6, 0.0, 1.9, 10, 0.3)
    L.box("stw_land", [-20.0, 0.0, -11.8], [-13.0, 1.9, -9.8], "concrete", ("solid",), "terrazzo")
    L.flight("stw_f2", "+z", -9.8, -16.4, -13.0, 1.9, 3.8, 10, 0.3)
    L.box("stw_core", [-16.6, 0.0, -9.8], [-16.4, 4.9, -6.8], "drywall", ("solid",), "plaster_grn")
    L.box("stw_rail", [-20.0, F2, -6.9], [-16.6, F2 + 1.05, -6.7], "steel", ("solid",), "steel_dark", seethrough=True)


def _stair_e(L: Level):
    """U-stair x[0,7] z[1.8,12]: up +z to the landing against the north wall, back -z to the first floor."""
    L.flight("ste_f1", "+z", 6.8, 0.0, 3.4, 0.0, 1.9, 10, 0.3)
    L.box("ste_land", [0.0, 0.0, 9.8], [7.0, 1.9, 11.8], "concrete", ("solid",), "terrazzo")
    L.flight("ste_f2", "-z", 9.8, 3.6, 7.0, 1.9, 3.8, 10, 0.3)
    L.box("ste_core", [3.4, 0.0, 6.8], [3.6, 4.9, 9.8], "drywall", ("solid",), "plaster_grn")
    L.box("ste_rail", [0.0, F2, 6.7], [3.4, F2 + 1.05, 6.9], "steel", ("solid",), "steel_dark", seethrough=True)


def _dress_interiors(L: Level):
    """Floor finishes, lockers, desks, chalkboards, shelves: studio-only dressing."""
    def floor(x0, x1, z0, z1, y, color):
        L.box(None, [x0, y, z0], [x1, y + 0.012, z1], "drywall", (), color, studio=True, prefix="floor")

    floor(-49.8, 25.9, -1.68, 1.68, F1, "terrazzo")
    floor(-49.8, 11.8, -1.68, 1.68, F2, "terrazzo")
    for x0, x1 in ((-49.8, -42.1), (-41.9, -31.1), (-30.9, -20.1), (-12.9, -4.1)):
        floor(x0, x1, -11.8, -1.92, F1, "lino")
    floor(-3.9, 19.9, -11.8, -1.92, F1, "lino_blu")
    for x0, x1 in ((-49.8, -39.1), (-38.9, -28.1), (-27.9, -17.1), (-16.9, -6.1), (-5.9, -0.1), (7.1, 17.9)):
        floor(x0, x1, 1.92, 11.8, F1, "lino")
    for x0, x1 in ((-49.8, -39.1), (-38.9, -28.1), (-27.9, -20.1), (-12.9, -4.1)):
        floor(x0, x1, -11.8, -1.92, F2, "lino_blu")
    for x0, x1 in ((-49.8, -39.1), (-38.9, -28.1), (-27.9, -17.1), (-16.9, -0.1), (7.1, 11.8)):
        floor(x0, x1, 1.92, 11.8, F2, "lino")
    floor(26.2, 53.8, -13.8, 11.8, F1, "wood_floor")
    floor(44.1, 53.8, -13.8, -6.1, F1, [0.42, 0.44, 0.42])
    for x0, x1, z0, z1 in ((39.9, 40.1, -13.0, 11.0), (27.0, 53.0, -0.6, -0.5), (27.0, 53.0, 0.5, 0.6)):
        L.box(None, [x0, 0.013, z0], [x1, 0.016, z1], "drywall", (), "line_white", studio=True, prefix="court")

    # lockers line the corridors (cover in the stealth wing)
    for a0, a1 in ((-44.5, -40.5), (-35.5, -27.0), (-24.5, -20.2)):
        L.lockers("lockers_g", a0, a1, -1.68, "+z", color="locker_blu")
    for a0, a1 in ((-49.6, -45.6), (-43.4, -40.5), (-38.1, -34.6), (-32.4, -23.6)):
        L.lockers("lockers_gn", a0, a1, 1.68, "-z", color="locker_red")
    for a0, a1 in ((-49.6, -45.6), (-43.4, -34.6), (-31.6, -25.6)):
        L.lockers("lockers_2", a0, a1, -1.68, "+z", color="locker_grn", y=F2)
    for a0, a1 in ((14.0, 18.6),):
        L.lockers("lockers_e", a0, a1, 1.68, "-z", color="locker_blu")
    for a0, a1 in ((44.6, 53.4),):
        L.lockers("lockers_lr", a0, a1, -6.12, "-z", h=1.9, color=[0.46, 0.50, 0.54])

    # classrooms: desks + chalkboards (2F stealth rooms, ground classrooms seen through doors)
    L.desk_grid("desks_203", -27.2, -21.0, -10.6, -4.0, F2, 4, 3)
    L.desk_grid("desks_205", -38.2, -29.2, 3.4, 10.4, F2, 4, 4)
    L.desk_grid("desks_206", -27.0, -18.4, 3.4, 9.0, F2, 3, 4)
    L.desk_grid("desks_det", -49.0, -43.6, -11.0, -6.0, F1, 2, 3)
    L.chalkboard("board_det", -9.6, -5.2, -42.1, 0.95, "-x", h=1.35)        # WHY HURRY? (the opening image)
    L.box("det_clock", [-42.14, 2.55, -7.7], [-42.1, 2.95, -7.3], "drywall", (), "line_white", studio=True)
    # library shelves (cover) - world boxes so the C++ guards and Kira share the same sight lines
    for k, x in enumerate((-14.0, -11.0, -8.0, -5.0)):
        L.box(f"shelf_{k}", [x, F2, 4.0], [x + 0.6, F2 + 2.1, 9.6], "drywall", ("solid", "cover"), "wood")
    for k, x in enumerate((-15.8, -9.6)):
        L.box(f"lib_table_{k}", [x, F2, 2.6], [x + 3.0, F2 + 0.76, 3.4], "drywall", ("solid", "cover"), "wood")
    L.box("lib_desk", [-3.0, F2, 9.2], [-0.6, F2 + 1.05, 10.2], "drywall", ("solid", "cover"), "wood")
    # teachers' lounge
    L.box("lounge_table", [-10.5, F2, -8.0], [-6.5, F2 + 0.74, -6.2], "drywall", ("solid", "cover"), "wood")
    L.box("lounge_sofa", [-12.6, F2, -11.6], [-8.0, F2 + 0.8, -10.6], "drywall", ("solid", "cover"), [0.36, 0.20, 0.18])
    # janitor: shelving + mop sink
    L.box("jan_shelf", [-5.7, F1, 9.6], [-0.4, F1 + 2.0, 11.6], "steel", ("solid",), "steel")
    L.box("jan_sink", [-5.6, F1, 2.6], [-4.4, F1 + 0.8, 3.8], "steel", ("solid",), [0.70, 0.72, 0.74])
    # office counter, music risers (seen through glass), kitchen
    L.box("office_counter", [-41.0, 0, -6.0], [-33.0, 1.1, -5.2], "drywall", ("solid", "cover"), "wood")
    L.box("kitchen_island", [22.0, 0, -6.0], [24.6, 0.95, -3.4], "steel", ("solid", "cover"), "steel")


def _lights(L: Level):
    """Lighting design doubles as stealth design: lit pools, dark gaps, guiding light at exits."""
    cool, warm = "light_cool", "light_warm"
    # ground corridor west: evenly lit (the run), fluorescent panels across the corridor
    for x in (-47, -43, -39, -35, -31, -27, -23, -19, -15):
        L.light_panel(x, 0.0, C1, w=0.3, d=1.2, color=cool)
    # first-floor corridor: deliberately broken lights - lit pools and dark gaps for the stealth lesson
    for x in (-46, -38, -34, -26, -14, -6, 2, 8):
        L.light_panel(x, 0.0, C2, w=0.3, d=1.2, color=cool)
    # east ground corridor
    for x in (-8, -2, 4, 10, 16, 22):
        L.light_panel(x, 0.0, C1, w=0.3, d=1.2, color=cool)
    # rooms
    L.light_panel(-46.0, -7.0, C1, color=warm)                    # detention: a single warm lamp
    for x, z in ((-24.0, -7.0), (-33.5, 7.0), (-22.5, 7.0), (-8.5, -7.0)):
        L.light_panel(x, z, C2, color=cool)                       # 203, 205, 206, lounge
    for x in (-13.0, -7.0):
        L.light_panel(x, 7.0, C2, w=0.3, d=4.0, color=warm)        # library reading lamps
    for x in (2.0, 9.0, 16.0):
        L.light_panel(x, -6.5, C2, w=0.6, d=3.0, color=cool)       # dining hall high-bays
    L.light_panel(23.0, -7.0, C1, color=cool)                     # kitchen
    L.light_panel(-3.0, 6.0, C1, color=warm)                      # janitor bulb (File 02)
    L.light_panel(3.5, 9.3, C2, color=cool)                       # stair E well
    L.light_panel(-16.5, -9.3, C2, color=cool)                    # stair W well
    for x in (31, 40, 49):
        for z in (-8.0, 2.0):
            L.light_panel(x, z, 9.0, w=1.0, d=1.0, color=cool)     # gym high-bays
    L.light_panel(29.0, -11.5, 3.0, color=warm)                   # coach's office
    # basement: almost nothing - one red exit light by the tunnel and the shutter's warning lamp
    L.box("exit_sign_tun", [38.9, -1.5, 3.7], [40.1, -1.25, 3.8], "glass", ("light",), "exit_red")
    L.box("shutter_lamp", [40.75, -1.4, 7.9], [40.8, -1.2, 8.3], "glass", ("light",), [1.0, 0.55, 0.10])
    # exit signs over the doors the route uses (a trail of red)
    for x, z, y, along_x in ((-46.0, -1.62, 2.45, True), (-18.3, -1.62, 2.45, True), (-14.8, -1.62, F2 + 2.45, True),
                             (5.3, 1.62, F2 + 2.45, True), (1.8, 1.62, 2.45, True), (25.74, -8.3, 2.45, False),
                             (44.26, -7.7, 2.45, False)):
        if along_x:
            L.box(None, [x - 0.3, y, z - 0.04], [x + 0.3, y + 0.18, z + 0.04], "glass", ("light",), "exit_red",
                  prefix="exit")
        else:
            L.box(None, [x - 0.04, y, z - 0.3], [x + 0.04, y + 0.18, z + 0.3], "glass", ("light",), "exit_red",
                  prefix="exit")
    # garage + gatehouse interiors
    L.light_panel(30.0, 40.0, 5.0, w=1.0, d=1.0, color=cool)
    L.light_panel(48.0, 46.0, 2.8, color=cool)
    L.light_panel(-34.0, 47.9, 4.8, color=warm)                   # press box (the sniper's glow)


# the staff lot (x of each nose-out stall with a parked car) and what the studio parks there instead
STALL_CARS = [(4.0, "car_a"), (10.0, "car_b"), (13.0, "car_c"), (16.0, "car_a")]
STALL_DRIVABLE = ["sedan", "suv", "technical", "sedan"]


def _gameplay(L: Level):
    """Volumes, guards, vehicles, intel, objectives, studio teaching data."""
    V = L.volume
    V("v_detention_out", [-46.0, 0.0, 0.0], 1.6)
    V("v_corridor_run", [-43.0, 0.0, 0.0], 1.8)
    V("v_crawl", [-39.3, 0.0, 0.0], 1.8)
    V("v_hop", [-31.5, 0.0, 0.0], 1.8)
    V("v_upstairs", [-14.8, F2, -2.6], 1.4, F2 - 0.4, F2 + 2.4)
    V("v_lib", [-8.5, F2, 6.0], 4.0, F2 - 0.4, F2 + 2.4)
    V("v_east_ground", [1.8, 0.0, 2.4], 1.4)
    V("v_janitor", [-3.0, 0.0, 7.0], 2.4)
    V("v_cafe", [9.0, 0.0, -7.0], 3.5)
    V("v_gym", [40.0, 0.0, -2.0], 6.0)
    V("v_basement", [40.0, -4.0, -6.0], 6.0, -4.4, -1.4)
    V("v_shutter", [39.5, -4.0, 6.6], 1.6, -4.4, -1.4)
    V("recess_yard", [39.5, 0.0, 23.2], 2.4)
    V("v_exam_field", [-28.0, 0.0, 31.5], 4.0)
    V("v_depot", [6.0, 0.0, 36.0], 5.0)
    V("dismissal", [43.0, 0.0, 53.2], 2.6)
    # escalation markers (gameplay never reports Kira inside these)
    V("portal_north_street", [-30.0, 0.0, 53.5], 2.0, -1.0, 3.0)
    V("portal_east_street", [56.0, 0.0, 53.5], 2.0, -1.0, 3.0)
    V("portal_west_field", [-55.0, 0.0, 38.0], 2.0, -1.0, 3.0)
    V("roadblock_depot", [30.0, 0.0, 30.0], 3.0, -1.0, 3.0)
    V("lz_field", [-30.0, 0.0, 38.0], 3.0, -1.0, 3.0)

    # ---------------- guards (C++ + studio) ----------------
    A = L.agent
    # first floor: the hall monitor's patrol through lit pools and dark gaps; the window watcher
    A("hall_guard", [-38.0, 0.0], "guard", 1, [[-40.0, 0.0], [-7.0, 0.0]], floor_y=F2, flashlight=True,
      route=[[-40.0, 0.0], [-7.0, 0.0]])
    A("window_guard", [-21.5, 10.6], "guard", 1, [[-21.5, 10.6], [-21.5, 10.6]], floor_y=F2, yaw=0.0, idle=True,
      flashlight=False)
    # library: the radio and his partner among the stacks
    A("lib_radio", [-9.6, 7.0], "radio_operator", 2, [[-9.6, 3.6], [-9.6, 10.6]], floor_y=F2, flashlight=False)
    A("lib_guard", [-15.5, 6.0], "guard", 2, [[-15.8, 3.4], [-15.8, 10.4]], floor_y=F2, flashlight=True)
    # east wing: the corridor guard who hears the 12 ga
    A("east_guard", [16.0, 0.0], "guard", 3, [[10.0, 0.0], [22.0, 0.0]], flashlight=True)
    # dining hall: two on the mezzanine, one under it. The mezzanine pair are browser-only: there the
    # collapse takes them with the deck (the lesson); the C++ structural solver drops a deck but never
    # the men standing on it, so in its world they would only be two survivors at 3.3 m.
    A("mezz_guard_a", [5.0, -10.6], "guard", 4, [[2.0, -10.6], [8.0, -10.6]], floor_y=3.3, studio_only=True)
    A("mezz_guard_b", [13.0, -10.6], "guard", 4, [[10.0, -10.6], [17.0, -10.6]], floor_y=3.3, studio_only=True)
    A("cafe_radio", [9.4, -8.6], "radio_operator", 4, [[3.0, -8.6], [16.0, -8.6]])
    # exam: field patrols, the plated hall monitor under the tower, depot, gatehouse radio
    A("field_a", [-44.0, 32.0], "guard", 5, [[-50.0, 32.0], [-36.0, 32.0], [-36.0, 41.0], [-50.0, 41.0]],
      flashlight=True)
    A("field_b", [-20.0, 31.0], "guard", 5, [[-24.0, 31.0], [-14.0, 31.0], [-14.0, 43.0], [-24.0, 43.0]],
      flashlight=True)
    A("hall_monitor", [-7.0, 35.6], "heavy", 6, [[-9.0, 35.6], [-3.5, 35.6]], plates=["head", "torso", "limb"],
      hp=420.0, boss="monitor")
    A("depot_a", [8.0, 37.0], "guard", 7, [[4.0, 36.5], [17.0, 36.5]], flashlight=True)
    A("garage_a", [21.6, 38.0], "guard", 7, [[21.6, 36.0], [21.6, 44.4]])
    A("gate_radio", [48.0, 46.0], "radio_operator", 8, [[47.0, 45.4], [49.0, 46.6]])
    A("gate_guard", [43.0, 47.0], "rifleman", 8, [[41.0, 47.5], [45.0, 47.5]], flashlight=True)
    # studio-only guards (roles the C++ capsule cannot reach or the C++ sim does not have)
    A("boiler_guard", [40.0, -11.0], "guard", 9, [[40.0, -11.0], [48.0, -9.0], [48.0, 2.0], [40.0, 2.0]],
      studio_only=True, floor_y=-4.0, flashlight=True)
    A("sniper", [-34.0, 48.1], "marksman", 10, None, studio_only=True, floor_y=2.25, yaw=PI, idle=True)
    A("depot_radio", [42.0, 32.0], "radio_operator", 7, [[41.0, 30.0], [44.0, 36.0]], studio_only=True)
    A("garage_b", [36.0, 40.0], "guard", 7, [[36.0, 36.5], [36.0, 43.0]], studio_only=True)

    # ---------------- vehicles ----------------
    L.vehicles = [
        {"type": "interceptor", "pos": [23.0, 0.0, 29.6], "yaw": PI / 2},
        {"type": "tank", "pos": [27.0, 0.0, 40.5], "yaw": PI / 2},      # parked across the bay: pivot to leave
        {"type": "apc", "pos": [52.0, 0.0, 30.0], "yaw": -PI / 2},
    ]
    # ---------------- intel: Winters File 02 on the janitor's shelf -> the 12 ga ----------------
    L.intel = [{"file": 2, "pos": [-3.0, 0.0, 9.0]}]
    L.loadout = {"gated": True, "left": "suppressed_9mm", "right": "breacher_12ga"}

    # ---------------- objectives (the C++ campaign view of the same level) ----------------
    O = L.objectives
    O.append({"id": "leave_detention", "type": "reach_volume", "volume": "v_detention_out", "requires": []})
    O.append({"id": "climb_upstairs", "type": "reach_volume", "volume": "v_upstairs", "requires": ["leave_detention"]})
    O.append({"id": "sneak_behind", "type": "execute_target", "target": "window_guard", "requires": ["climb_upstairs"]})
    O.append({"id": "stop_the_radio", "type": "eliminate_target", "target": "lib_radio", "requires": ["sneak_behind"]})
    O.append({"id": "new_toy", "type": "collect_intel", "count": 1, "requires": ["stop_the_radio"]})
    O.append({"id": "walls_are_thinner", "type": "destroy_structure", "target": "breach_wall", "min_members": 1,
              "requires": ["new_toy"]})
    O.append({"id": "posts_hold_stuff", "type": "destroy_structure", "target": "mezzanine", "min_members": 2,
              "requires": ["walls_are_thinner"]})
    O.append({"id": "make_recess", "type": "reach_volume", "volume": "recess_yard", "requires": ["posts_hold_stuff"]})
    O.append({"id": "exam_armor", "type": "eliminate_target", "target": "hall_monitor", "requires": ["make_recess"]})
    O.append({"id": "exam_gate", "type": "destroy_structure", "target": "exam_gate", "min_members": 1,
              "requires": ["exam_armor"]})
    O.append({"id": "dismissal", "type": "reach_volume", "volume": "dismissal", "requires": ["exam_gate"]})
    L.beats = [
        {"pct": 0, "label": "OPENING IMAGE - detention, the clock already running", "when": "objective_done >= 0"},
        {"pct": 20, "label": "CATALYST - the first floor, a flashlight in the dark", "when": "objective_done >= 2"},
        {"pct": 40, "label": "MIDPOINT - the radio goes quiet, a new toy", "when": "objective_done >= 4"},
        {"pct": 60, "label": "ALL IS LOST - the dining hall comes down", "when": "objective_done >= 7"},
        {"pct": 80, "label": "BREAK INTO THREE - the bell, then the pop quiz", "when": "objective_done >= 8"},
        {"pct": 100, "label": "FINALE - class dismissed, Rainline beyond the gate", "when": "mission_complete >= 1"},
    ]

    L.studio = _studio_data()


def _studio_data() -> dict:
    """Teaching data for the browser director (gridfall_tutorial.js). All story text lives here."""
    return {
        "title": "LEVEL 1 - RECESS RUSH",
        "subtitle": "P.S. 19, Rainline Elementary - Grid Intake Annex 7",
        "spawn_yaw": 1.5708,
        "kit": {"left": "9mm-suppressed", "right": "cqc-blade", "locked": ["smg-9", "45-sidearm", "40mm-gl"]},
        "recess_seconds": 720,
        "par_seconds": 480,
        # checkpoints: [volume that activates it, respawn position, yaw]
        "checkpoints": [
            {"id": "detention", "pos": [-47.6, 0.0, -4.4], "yaw": 1.5708},
            {"id": "corridor", "on": "v_detention_out", "pos": [-45.0, 0.0, 0.0], "yaw": 1.5708},
            {"id": "upstairs", "on": "v_upstairs", "pos": [-14.8, 3.8, -2.6], "yaw": 0.0},
            {"id": "library", "on": "v_lib", "pos": [-2.0, 3.8, 0.0], "yaw": -1.5708},
            {"id": "east", "on": "v_east_ground", "pos": [1.8, 0.0, 0.0], "yaw": -1.5708},
            {"id": "cafe", "on": "v_cafe", "pos": [9.0, 0.0, -3.0], "yaw": 3.1416},
            {"id": "gym", "on": "v_gym", "pos": [27.5, 0.0, -8.3], "yaw": 1.5708},
            {"id": "basement", "on": "v_basement", "pos": [45.0, -4.0, -12.6], "yaw": -1.5708},
            {"id": "recess", "on": "recess_yard", "pos": [39.5, 0.0, 23.0], "yaw": -1.5708},
            {"id": "exam", "on": "v_exam_field", "pos": [-28.0, 0.0, 27.5], "yaw": 0.0},
            {"id": "depot", "on": "v_depot", "pos": [3.0, 0.0, 36.0], "yaw": 1.5708},
        ],
        # chalk doodles: pos = centre on the surface, n = the way the surface faces, size in metres
        "notes": [
            {"id": "why_hurry", "pos": [-42.15, 1.62, -7.4], "n": [-1, 0, 0], "w": 3.6, "h": 1.15, "why": 1,
             "doodle": "bell_gate", "lines": ["WHY HURRY?", "BELL RINGS = GATE OPENS", "FOR ONE HOUR. BE THERE!"]},
            {"id": "this_way", "pos": [-45.0, 0.02, 0.0], "n": [0, 1, 0], "w": 1.6, "h": 0.8, "doodle": "arrow_e",
             "lines": []},
            {"id": "run", "pos": [-42.0, 1.3, 1.21], "n": [0, 0, -1], "w": 1.2, "h": 0.9, "doodle": "run",
             "lines": ["LATE? RUN!"], "key": "SHIFT", "hint": "run", "zone": "v_corridor_run"},
            {"id": "duck", "pos": [-40.26, 1.95, 0.0], "n": [-1, 0, 0], "w": 1.6, "h": 0.8, "doodle": "crawl",
             "lines": ["TOO LOW?", "GET SMALL"], "key": "C", "hint": "crouch", "zone": "v_crawl"},
            {"id": "hop", "pos": [-31.4, 1.3, 1.21], "n": [0, 0, -1], "w": 1.2, "h": 0.9, "doodle": "jump_gap",
             "lines": ["A HOLE?", "RUN, THEN JUMP!"], "key": "SPACE", "hint": "jump", "zone": "v_hop"},
            {"id": "up", "pos": [-18.3, 2.8, -1.66], "n": [0, 0, 1], "w": 1.4, "h": 0.55, "doodle": "arrow_up",
             "lines": ["UP!"]},
            {"id": "why_sneak", "pos": [-18.3, 3.05, -11.78], "n": [0, 0, 1], "w": 2.6, "h": 1.2, "why": 2,
             "doodle": "eye_tell", "lines": ["WHY SNEAK?", "IF THEY SEE YOU,", "THEY TELL. THEN MORE COME."]},
            {"id": "dark", "pos": [-30.0, F2 + 1.4, 1.62], "n": [0, 0, -1], "w": 1.6, "h": 1.1, "doodle": "moon",
             "lines": ["DARK = HIDDEN", "LIGHT = SEEN"]},
            {"id": "small_slow", "pos": [-22.0, F2 + 1.3, -1.62], "n": [0, 0, 1], "w": 1.6, "h": 1.1,
             "doodle": "tiptoe", "lines": ["SMALL + SLOW", "= QUIET"], "key": "C", "hint": "sneak"},
            {"id": "behind", "pos": [-17.13, F2 + 1.5, 6.0], "n": [-1, 0, 0], "w": 2.4, "h": 1.2, "doodle": "behind",
             "lines": ["SNEAK BEHIND.", "SHHH."], "key": "F", "hint": "takedown", "zone_agent": "window_guard"},
            {"id": "why_radio", "pos": [-16.9, F2 + 1.5, 7.0], "n": [1, 0, 0], "w": 2.6, "h": 1.3, "why": 3,
             "doodle": "radio", "lines": ["WHY STOP HIM FIRST?", "THE ONE WITH THE RADIO", "TELLS EVERYBODY."]},
            {"id": "quiet", "pos": [-12.0, F2 + 1.3, 1.94], "n": [0, 0, 1], "w": 1.6, "h": 1.0, "doodle": "shh",
             "lines": ["LEFT HAND", "= QUIET"], "key": "LMB", "hint": "quiet_shot"},
            {"id": "new_toy", "pos": [-3.0, 2.68, 11.78], "n": [0, 0, -1], "w": 2.4, "h": 0.9, "doodle": "boom",
             "lines": ["NEW TOY! BIG BANG.", "THEY HEAR BIG BANGS."], "key": "RMB", "hint": "loud_shot"},
            {"id": "why_break", "pos": [9.0, 1.4, -1.66], "n": [0, 0, 1], "w": 2.6, "h": 1.2, "why": 4,
             "doodle": "wall_crack", "lines": ["WHY BREAK IT?", "DOORS GET LOCKED.", "WALLS ARE THINNER."],
             "key": "RMB", "hint": "breach"},
            {"id": "posts", "pos": [-3.88, 1.6, -7.0], "n": [1, 0, 0], "w": 2.8, "h": 1.4, "doodle": "posts",
             "lines": ["BIG POSTS HOLD BIG STUFF.", "NO POSTS? STUFF FALLS!"]},
            {"id": "reload", "pos": [19.86, 1.4, -4.0], "n": [-1, 0, 0], "w": 1.4, "h": 1.0, "doodle": "reload",
             "lines": ["EMPTY?", "RELOAD"], "key": "R", "hint": "reload"},
            {"id": "two_hands", "pos": [31.88, 1.6, -11.5], "n": [-1, 0, 0], "w": 2.4, "h": 1.2, "doodle": "hands",
             "lines": ["TWO HANDS, TWO JOBS", "1 SWAP  2 LEFT  3 RIGHT"]},
            {"id": "heat", "pos": [43.9, 1.6, -10.0], "n": [-1, 0, 0], "w": 2.6, "h": 1.2, "doodle": "stars",
             "lines": ["LOTS OF NOISE = LOTS OF THEM.", "HIDE. THEY FORGET."]},
            {"id": "lamp", "pos": [30.2, -2.5, -5.0], "n": [1, 0, 0], "w": 1.8, "h": 1.0, "doodle": "lamp",
             "lines": ["YOUR LIGHT", "SHOWS YOU"], "key": "L", "hint": "lamp", "glow": True},
            {"id": "why_slow", "pos": [38.22, -2.3, 6.0], "n": [1, 0, 0], "w": 2.4, "h": 1.2, "why": 5,
             "doodle": "scorpion", "lines": ["WHY SLOW DOWN?", "SOME DOORS ARE TOO FAST.", "MAKE THE WORLD SLOW."],
             "key": "V", "hint": "venom", "glow": True, "zone": "v_shutter"},
            {"id": "quiz", "pos": [-21.5, 1.5, 25.95], "n": [0, 0, -1], "w": 3.0, "h": 1.3, "doodle": "quiz",
             "lines": ["POP QUIZ!", "SHOW WHAT YOU KNOW."]},
            {"id": "cheat_sheet", "pos": [-12.88, F2 + 1.5, -9.0], "n": [1, 0, 0], "w": 1.6, "h": 0.9,
             "doodle": "star", "lines": ["TEACHERS ONLY:", "~ = CHEAT SHEET"]},
            {"id": "beat", "pos": [44.0, 2.7, 11.78], "n": [0, 0, -1], "w": 1.4, "h": 0.8, "doodle": "note",
             "lines": ["B = BEAT"]},
            {"id": "wheels", "pos": [25.0, 1.6, 33.78], "n": [0, 0, -1], "w": 2.4, "h": 1.1, "doodle": "tank",
             "lines": ["BIG GATE?", "BIGGER GUN."], "key": "E", "hint": "mount"},
        ],
        # the fire shutter: a 1.2 m deep blast door cycling every 0.6 s of world time (rise 0.15, open
        # 0.18, slam 0.12, shut 0.15). Open 0.18 s < the 0.30 s a sprint needs to clear 1.88 m, so it
        # cannot be beaten in real time; under Venom (world x0.20) it stays open 0.9 s of real time and
        # a 0.75x jog clears it in 0.72 s. Caught under it: shoved back out, 25 damage.
        "shutters": [
            {"id": "fire_shutter", "min": [38.2, -4.0, 8.4], "max": [40.8, -1.0, 9.6], "lift": 2.9,
             "period": 0.6, "rise": 0.15, "open": 0.18, "fall": 0.12, "crush": 25, "color": [0.60, 0.20, 0.12]},
        ],
        "gates": [{"box": "recess_gate", "opens_on": "recess", "slide": [-6.0, 0.0, 0.0]}],
        # the crawl and the hole (studio only: the C++ capsule does not crouch or jump)
        "remove": ["gap_floor"] + [f"car_{k}{s}_0" for k in range(len(STALL_CARS)) for s in ("", "_cab")],
        "teaching_boxes": [
            {"id": "crawl_slab", "min": [-40.2, 1.25, -1.68], "max": [-38.4, C1, 1.68], "material": "concrete",
             "color": [0.44, 0.42, 0.38], "flags": ["solid"]},
            {"id": "crawl_lockers_a", "min": [-40.4, 0.0, -1.68], "max": [-38.2, 1.25, -1.2], "material": "steel",
             "color": [0.22, 0.36, 0.62], "flags": ["solid"]},
            {"id": "crawl_lockers_b", "min": [-40.4, 0.0, 1.2], "max": [-38.2, 1.25, 1.68], "material": "steel",
             "color": [0.22, 0.36, 0.62], "flags": ["solid"]},
            # the hole: 1.4 m deep crawlspace, a rubble heap up the west side to climb out and retry.
            # Jog + jump clears it (2.6 m of air); a sprint without a jump falls in (1.9 m).
            {"id": "pit_floor", "min": [-31.6, -1.6, -1.78], "max": [-28.4, -1.4, 1.78], "material": "concrete",
             "color": [0.30, 0.28, 0.25], "flags": ["solid"]},
            {"id": "pit_wall_w", "min": [-31.6, -1.4, -1.78], "max": [-31.5, -1.0, 1.78], "material": "concrete",
             "color": [0.36, 0.34, 0.31], "flags": ["solid"]},
            {"id": "pit_wall_e", "min": [-28.5, -1.4, -1.78], "max": [-28.4, -1.0, 1.78], "material": "concrete",
             "color": [0.36, 0.34, 0.31], "flags": ["solid"]},
            {"id": "pit_wall_s", "min": [-31.5, -1.4, -1.78], "max": [-28.5, -1.0, -1.68], "material": "concrete",
             "color": [0.36, 0.34, 0.31], "flags": ["solid"]},
            {"id": "pit_wall_n", "min": [-31.5, -1.4, 1.68], "max": [-28.5, -1.0, 1.78], "material": "concrete",
             "color": [0.36, 0.34, 0.31], "flags": ["solid"]},
            {"id": "pit_rubble_1", "min": [-31.5, -1.4, -1.68], "max": [-29.9, -1.0, -0.3], "material": "concrete",
             "color": [0.44, 0.42, 0.38], "flags": ["solid"]},
            {"id": "pit_rubble_2", "min": [-31.5, -1.0, -1.68], "max": [-30.4, -0.6, -0.6], "material": "concrete",
             "color": [0.46, 0.44, 0.40], "flags": ["solid"]},
            {"id": "pit_rubble_3", "min": [-31.5, -0.6, -1.68], "max": [-30.9, -0.2, -0.9], "material": "concrete",
             "color": [0.48, 0.46, 0.42], "flags": ["solid"]},
            {"id": "pit_edge_w", "min": [-31.9, 0.0, -1.68], "max": [-31.5, 0.012, 1.68], "material": "steel",
             "color": [0.96, 0.78, 0.10], "flags": []},
            {"id": "pit_edge_e", "min": [-28.5, 0.0, -1.68], "max": [-28.1, 0.012, 1.68], "material": "steel",
             "color": [0.96, 0.78, 0.10], "flags": []},
        ],
        "pickups": [
            {"id": "armory", "pos": [28.2, 0.0, -12.2], "gives": ["smg-9", "45-sidearm", "40mm-gl"],
             "label": "COACH'S CAGE - SMG, .45, 40 MM", "ambush": "gym_squad"},
            {"id": "principal_file", "pos": [-36.8, 2.25, 48.2], "gives": [], "secret": True,
             "label": "PRINCIPAL'S FILE - INTAKE ANNEX 7",
             "body": "P.S. 19 closed in 2009. Since the Grid took the building, Annex 7 has processed 212 adult "
                     "detainees through these classrooms. The bell schedule was kept on purpose: routine makes guards "
                     "predictable, and predictable guards never ask why the chalk drawings on the walls keep changing."},
        ],
        "squads": {
            "gym_squad": {"portal": [40.0, 0.0, 10.4], "count": 3, "hp": 100, "radio": 1},
        },
        "pa": [
            {"at": 0, "text": "P.S. 19 BELL SYSTEM - RECESS IN 12 MINUTES."},
            {"on": "v_upstairs", "text": "HALL MONITORS, FIRST FLOOR. LIGHTS ARE ON A TIMER."},
            {"left": 300, "text": "FIVE MINUTES TO RECESS."},
            {"left": 60, "text": "ONE MINUTE. LINE UP AT THE YARD GATE."},
            {"on": "recess_yard", "text": "RECESS. THE YARD GATE IS OPEN FOR ONE HOUR."},
            {"on": "v_exam_field", "text": "POP QUIZ, SUBJECT K.R.H. THE EXAMINERS ARE ON THE FIELD."},
        ],
        "exam": {
            "start_on": "recess_yard",
            "questions": [
                {"id": "unseen", "q": "Cross the field without a full alert", "skill": "stealth"},
                {"id": "silence", "q": "No radio call gets through", "skill": "radio"},
                {"id": "ghost", "q": "A silent takedown", "skill": "cqc"},
                {"id": "gravity", "q": "Bring the water tower down", "skill": "collapse"},
                {"id": "armor", "q": "Defeat the plated hall monitor", "skill": "armor"},
                {"id": "venom", "q": "Two down in one Venom dose", "skill": "venom"},
                {"id": "breach", "q": "Get into the bus garage", "skill": "breach"},
                {"id": "wheels", "q": "Open the exit gate from a vehicle", "skill": "vehicles"},
                {"id": "cool", "q": "Never bring the ATU (heat below 6)", "skill": "heat"},
                {"id": "bookworm", "q": "Find the principal's file", "skill": "intel"},
            ],
            "grades": [[10, "PH.D. - SUMMA CUM LAUDE"], [9, "PH.D."], [8, "MASTER'S"], [6, "BACHELOR'S"],
                       [4, "DIPLOMA"], [0, "DETENTION - RETAKE"]],
        },
        "next_level": "rainline",
        # the lamp starts off: lit corridors teach "dark hides you" first; the basement needs it on
        "headlamp": False,
        # browser-only fleet: every vehicle type the studio can drive (the C++ world parks 3).
        # stall cars replace the static boxes C++ sees (removed below); the heli has a 14.6 m clear disc.
        "vehicles": [{"type": t, "pos": [x, 0.0, 29.4], "yaw": 0.0} for (x, _), t in zip(STALL_CARS, STALL_DRIVABLE)]
        + [{"type": "motorcycle", "pos": [53.0, 0.0, 40.0], "yaw": 0.0},
           {"type": "box_truck", "pos": [30.0, 0.0, 48.0], "yaw": PI / 2},
           {"type": "swat", "pos": [30.0, 0.0, 53.1], "yaw": PI / 2},
           {"type": "apache", "pos": [-30.0, 0.0, 35.0], "yaw": PI / 2}],
    }


# ---------------------------------------------------------------------------
#  ROUTE: the critical path, stage by stage, with the lesson each stage forces
# ---------------------------------------------------------------------------
MEZZ = ["mezz_col_a", "mezz_col_b", "mezz_col_c", "mezz_deck", "mezz_rail"]
MEZZ_RUBBLE = {"id": "mezz_rubble", "min": [0.2, 0.0, -11.8], "max": [19.6, 0.3, -9.3], "flags": ["solid"]}
ROUTE = [
    # name, goal (x, y, z, radius), boxes removed from here on, lesson: what must FAIL without the skill
    {"name": "leave detention", "goal": (-46.0, 0.0, 0.0, 1.6)},
    {"name": "crawl under the fallen ceiling", "goal": (-37.5, 0.0, 0.0, 0.8),
     "lesson": {"why": "crouch", "mover": {"crouch_height": None}}},
    {"name": "jump the hole in the floor", "goal": (-27.4, 0.0, 0.0, 0.8),
     "lesson": {"why": "jump", "mover": {"jump": 0.0, "jump_v": 0.0}}},
    {"name": "up the west stairs", "goal": (-14.8, 3.8, -2.6, 1.4)},
    {"name": "behind the window guard", "goal": (-21.5, 3.8, 9.4, 1.0)},
    {"name": "into the library", "goal": (-8.5, 3.8, 6.0, 4.0)},
    {"name": "down the east stairs", "goal": (1.8, 0.0, 2.4, 1.4)},
    {"name": "Winters File 02 (the 12 ga)", "goal": (-3.0, 0.0, 9.0, 1.4)},
    {"name": "breach into the dining hall", "goal": (9.0, 0.0, -7.0, 3.5), "remove": ["breach_wall"],
     "lesson": {"why": "breach", "keep": ["breach_wall"]}},
    {"name": "up onto the mezzanine", "goal": (10.0, 3.3, -10.6, 1.0)},
    {"name": "the mezzanine comes down, into the kitchen", "goal": (23.0, 0.0, -8.0, 1.0), "remove": MEZZ,
     "add": [MEZZ_RUBBLE]},
    {"name": "coach's cage (armory)", "goal": (28.2, 0.0, -12.2, 1.2)},
    {"name": "across the gym", "goal": (40.0, 0.0, -2.0, 6.0)},
    {"name": "down to the boiler room", "goal": (40.0, -4.0, -6.0, 6.0)},
    {"name": "the fire shutter", "goal": (39.5, -4.0, 6.6, 1.6)},
    {"name": "under the shutter (Venom), up the ramp", "goal": (39.5, 0.0, 23.2, 2.4), "remove": ["fire_shutter"],
     "lesson": {"why": "venom", "keep": ["fire_shutter"]}},
    {"name": "the bell: through the recess gate", "goal": (-28.0, 0.0, 31.5, 4.0), "remove": ["recess_gate"],
     "lesson": {"why": "the bell", "keep": ["recess_gate"]}},
    {"name": "principal's file in the press box", "goal": (-36.8, 2.25, 48.2, 1.2)},
    {"name": "through the fence gap to the depot", "goal": (6.0, 0.0, 36.0, 5.0)},
    {"name": "breach the bus garage", "goal": (29.0, 0.0, 38.0, 2.0), "remove": ["garage_breach"],
     "lesson": {"why": "breach", "keep": ["garage_breach"]}},
    {"name": "class dismissed", "goal": (43.0, 0.0, 53.2, 2.6), "remove": ["exam_gate"],
     "lesson": {"why": "the exit gate", "keep": ["exam_gate"]}},
]
CPP_ROUTE = ["leave detention", "up the west stairs", "behind the window guard", "into the library",
             "down the east stairs", "Winters File 02 (the 12 ga)", "breach into the dining hall",
             "the mezzanine comes down, into the kitchen", "across the gym",
             "under the shutter (Venom), up the ramp", "the bell: through the recess gate",
             "through the fence gap to the depot", "class dismissed"]


def CPP_FLOOR(L):
    """The C++ capsule mover clamps feet to y >= 0 (physics/movement.hpp): below ground is solid to it."""
    x0, x1, z0, z1 = L.bounds
    return {"id": "__cpp_floor_plane", "min": [x0, -60.0, z0], "max": [x1, 0.0, z1], "flags": ["solid"]}


def lint(L: Level, verbose=True) -> list:
    """Static checks + a stage-by-stage reachability walk for the studio player and the C++ capsule."""
    import levelcheck as lc
    errs = lc.lint_bounds(L)
    st = L.studio
    teach = [dict(t, flags=t["flags"]) for t in st["teaching_boxes"]]
    shut = [{"id": t["id"], "min": t["min"], "max": t["max"], "flags": ["solid"]} for t in st["shutters"]]
    gone = set(st.get("remove", ()))
    every = [b for b in L.world if b["id"] not in gone] + L.studio_boxes + teach + shut
    errs += lc.lint_notes(st["notes"], every)
    cache = {}

    def cols(mode, removed, added, radius):
        key = (mode, frozenset(removed), tuple(b["id"] for b in added), radius)
        if key not in cache:
            src = L.world + [CPP_FLOOR(L)] if mode == "c++" else every
            boxes = [b for b in src if "solid" in b["flags"] and b["id"] not in removed] + list(added)
            cache[key] = lc.Columns(boxes, L.bounds, radius)
        return cache[key]

    def walk(mode, mover, stages):
        removed, added = set(), []
        start = None
        sp = L.spawn
        c0 = cols(mode, removed, added, mover.radius)
        start = lc.settle(c0, mover, sp[0], sp[1], sp[2])
        if start is None:
            return [f"[{mode}] player spawn {sp} is not standable"]
        out = []
        for stg in stages:
            removed |= set(stg.get("remove", ()))
            added = added + list(stg.get("add", ()))
            gx, gy, gz, gr = stg["goal"]
            cg = cols(mode, removed, added, mover.radius)
            goal_fn = lc.near_goal(cg, gx, gy, gz, gr)
            found, seen = lc.bfs(cg, mover, start, goal_fn)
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

    errs += walk("studio", lc.STUDIO, ROUTE)
    errs += walk("c++", lc.CPP, [s for s in ROUTE if s["name"] in CPP_ROUTE])
    # spawns: every guard, checkpoint and pickup stands on a real floor with headroom
    cw = cols("c++", set(), [], lc.CPP.radius)
    cs = cols("studio", set(), [], lc.STUDIO.radius)
    for a in L.agents:
        if lc.settle(cw, lc.CPP.variant(crouch_height=None), a["pos"][0], a.get("floor_y", 0.0), a["pos"][1]) is None:
            errs.append(f"agent {a['id']} at {a['pos']} floor {a.get('floor_y', 0.0)} is not standable (C++)")
        if lc.settle(cs, lc.STUDIO.variant(crouch_height=None), a["pos"][0], a.get("floor_y", 0.0), a["pos"][1]) is None:
            errs.append(f"agent {a['id']} at {a['pos']} floor {a.get('floor_y', 0.0)} is not standable (studio)")
    for a in L.studio_agents:
        if lc.settle(cs, lc.STUDIO.variant(crouch_height=None), a["pos"][0], a.get("floor_y", 0.0), a["pos"][1]) is None:
            errs.append(f"studio agent {a['id']} at {a['pos']} is not standable")
    for cp in st["checkpoints"]:
        if lc.settle(cs, lc.STUDIO.variant(crouch_height=None), *cp["pos"]) is None:
            errs.append(f"checkpoint {cp['id']} at {cp['pos']} is not standable")
    for pk in st["pickups"]:
        if lc.settle(cs, lc.STUDIO, *pk["pos"]) is None:
            errs.append(f"pickup {pk['id']} at {pk['pos']} is not standable")
    # vehicles: real-world footprints (engine thread spec: length x width x height; tank incl. barrel)
    dims = {"interceptor": (4.95, 1.98, 1.48), "apc": (6.95, 2.72, 2.64), "tank": (9.8, 3.66, 2.44),
            "apache": (15.5, 2.0, 3.87), "suv": (5.70, 2.20, 2.00), "motorcycle": (2.25, 0.95, 1.40),
            "technical": (5.90, 2.00, 1.90), "swat": (6.10, 2.40, 2.80), "sedan": (4.85, 1.84, 1.45),
            "box_truck": (7.50, 2.50, 3.40)}
    cpp_world = [b for b in L.world + L.studio_boxes if "solid" in b["flags"]]
    studio_world = [b for b in every if "solid" in b["flags"]]
    fleet = [(v, cpp_world) for v in L.vehicles] + [(v, studio_world) for v in st.get("vehicles", [])]
    for v, boxes in fleet:
        p, (ln, wd, ht) = v["pos"], dims[v["type"]]
        along_z = abs(math.cos(v.get("yaw", 0.0))) > 0.5
        hx, hz = (wd / 2, ln / 2) if along_z else (ln / 2, wd / 2)
        for b in boxes:
            if (p[0] + hx > b["min"][0] and p[0] - hx < b["max"][0] and p[2] + hz > b["min"][2]
                    and p[2] - hz < b["max"][2] and p[1] + ht > b["min"][1] and p[1] + 0.25 < b["max"][1]):
                errs.append(f"vehicle {v['type']} at {p} overlaps {b['id']}")
                break
        if v["type"] == "apache":       # rotor disc 7.3 m radius, clear up to the rotor plane + 3.75 m
            for b in boxes:
                dx = max(b["min"][0] - p[0], 0.0, p[0] - b["max"][0])
                dz = max(b["min"][2] - p[2], 0.0, p[2] - b["max"][2])
                if math.hypot(dx, dz) < 7.3 and b["max"][1] > p[1] + 0.3 and b["min"][1] < p[1] + ht + 3.75:
                    errs.append(f"apache rotor disc at {p} hits {b['id']}")
                    break
    for i, (a, _) in enumerate(fleet):          # and not inside each other
        for b, _ in fleet[i + 1:]:
            ra, rb = dims[a["type"]][0] / 2, dims[b["type"]][0] / 2
            if math.hypot(a["pos"][0] - b["pos"][0], a["pos"][2] - b["pos"][2]) < (ra + rb) * 0.55 and a is not b:
                if abs(a["pos"][0] - b["pos"][0]) < 2.5 and abs(a["pos"][2] - b["pos"][2]) < 2.5:
                    errs.append(f"vehicles {a['type']} and {b['type']} share a spot")
    return errs


# The studio bot (tools/ci/check_levels.js) plays this: every ROUTE stage the browser player needs, with
# where to stand and what to do when a stage needs more than walking. `approach` is walked with the
# stage's boxes still standing; the action then has to remove them for real before the rest is walked.
BOT_ROUTE = [
    {"stage": "leave detention"},
    {"stage": "crawl under the fallen ceiling"},
    {"stage": "jump the hole in the floor"},
    {"stage": "up the west stairs"},
    {"stage": "behind the window guard", "after": {"kind": "takedown", "agent": "window_guard"}},
    {"stage": "into the library"},
    {"stage": "down the east stairs"},
    {"stage": "Winters File 02 (the 12 ga)", "radius": 0.5, "after": {"kind": "kit", "has": "12ga-breacher"}},
    {"stage": "breach into the dining hall", "approach": (9.0, 0.0, 0.2, 0.4),
     "action": {"kind": "shoot", "side": "r", "boxes": ["breach_wall"]}},
    {"stage": "the mezzanine comes down, into the kitchen", "approach": (10.25, 0.0, -6.65, 0.3),
     "action": {"kind": "shoot", "side": "r", "boxes": ["mezz_col_b", "mezz_col_a", "mezz_col_c"], "until": "mezz_deck"}},
    {"stage": "coach's cage (armory)", "after": {"kind": "interact", "pickup": "armory"}},
    {"stage": "across the gym"},
    {"stage": "down to the boiler room"},
    {"stage": "the fire shutter"},
    {"stage": "under the shutter (Venom), up the ramp", "action": {"kind": "venom_shutter", "shutter": "fire_shutter"}},
    {"stage": "the bell: through the recess gate", "action": {"kind": "gate", "box": "recess_gate"}},
    {"stage": "principal's file in the press box", "after": {"kind": "interact", "pickup": "principal_file"}},
    {"stage": "through the fence gap to the depot"},
    {"stage": "breach the bus garage", "approach": (35.5, 0.0, 31.0, 0.4),
     "action": {"kind": "shoot", "side": "r", "boxes": ["garage_breach"]}},
    {"stage": "class dismissed", "approach": (43.0, 0.0, 41.0, 0.4),
     "action": {"kind": "shoot", "side": "r", "weapon": "40mm-gl", "boxes": ["exam_gate"]}},
]


def bot_paths(L: Level) -> dict:
    """Steering waypoints for BOT_ROUTE, from the same reachability search the lint runs."""
    import levelcheck as lc
    st = L.studio
    teach = [dict(t, flags=t["flags"]) for t in st["teaching_boxes"]]
    shut = [{"id": t["id"], "min": t["min"], "max": t["max"], "flags": ["solid"]} for t in st["shutters"]]
    gone = set(st.get("remove", ()))
    base = [b for b in L.world if b["id"] not in gone] + L.studio_boxes + teach + shut
    mover = lc.STUDIO
    by_name = {s["name"]: s for s in ROUTE}
    removed, added = set(), []
    order = [s["name"] for s in ROUTE]

    def world(rm, ad):
        boxes = [b for b in base if b["id"] not in rm and "solid" in b["flags"]] + list(ad)
        return lc.Columns(boxes, L.bounds, mover.radius)

    sp = L.spawn
    cols = world(removed, added)
    state = lc.settle(cols, mover, sp[0], sp[1], sp[2])
    out = {"level": "recess_rush", "mover": {"radius": mover.radius, "height": mover.height}, "stages": []}
    done = 0
    for item in BOT_ROUTE:
        name = item["stage"]
        idx = order.index(name)
        for skipped in order[done:idx]:                 # stages the bot does not walk still change the world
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


# The C++ simulation's scripted player (tests/campaign_bot.hpp) on the C++ world: no crawl, no jump,
# a gated kit (9 mm left, the blade right until Winters File 02 swaps the 12 ga in).
CPP_BOT_ROUTE = [
    {"stage": "leave detention"},
    {"stage": "up the west stairs"},
    {"stage": "behind the window guard", "after": ("blade", "window_guard")},
    {"stage": "into the library", "after": ("kill", "lib_radio", 1)},
    {"stage": "down the east stairs"},
    {"stage": "Winters File 02 (the 12 ga)", "radius": 0.5},
    {"stage": "breach into the dining hall", "approach": (9.0, 0.0, 0.2, 0.4), "action": [("shoot", ["breach_wall"], 0)],
     "after": ("kill", "cafe_radio", 1)},                       # the radio first: a collapse brings a search
    {"stage": "the mezzanine comes down, into the kitchen", "approach": (10.25, 0.0, -6.65, 0.3),
     "action": [("shoot", ["mezz_col_b", "mezz_col_a"], 0)]},
    {"stage": "across the gym"},
    {"stage": "under the shutter (Venom), up the ramp"},       # C++: out the courtyard door (no basement)
    {"stage": "the bell: through the recess gate", "after": ("kill", "hall_monitor", 0)},
    {"stage": "through the fence gap to the depot"},
    {"stage": "class dismissed", "approach": (43.0, 0.0, 44.0, 0.5),
     "action": [("kill", "gate_radio", 1), ("shoot", ["exam_gate"], 0)]},
]


def cpp_bot(L: Level) -> str:
    """tests/m0_route.hpp: CPP_BOT_ROUTE as campaign::Bot steps, walked by the C++ capsule's own search."""
    import levelcheck as lc
    mover = lc.CPP
    by_name = {s["name"]: s for s in ROUTE}
    order = [s["name"] for s in ROUTE]
    removed = set()

    def world(rm):
        return lc.Columns([b for b in L.world + [CPP_FLOOR(L)] if "solid" in b["flags"] and b["id"] not in rm],
                          L.bounds, mover.radius)

    def walk(cols, state, goal, label):
        par = {}
        found, _ = lc.cheapest(cols, mover, state, goal, par)
        if found is None:
            raise SystemExit(f"cpp_bot: the C++ capsule cannot reach '{label}'")
        # the C++ capsule slides along walls, so a line that grazes one is still a line it can walk
        return found, lc.waypoints(cols, mover, lc.path_to(par, found), margin=0.0)

    def go(w):
        x, y, z = w["p"]
        return f"        to({x:.3f}f, {y:.2f}f, {z:.3f}f),"

    sp = L.spawn
    state = lc.settle(world(removed), mover, sp[0], sp[1], sp[2])
    lines, done = [], 0
    for item in CPP_BOT_ROUTE:
        name = item["stage"]
        idx = order.index(name)
        for skipped in order[done:idx]:
            removed |= set(by_name[skipped].get("remove", ()))
        done = idx + 1
        stg = by_name[name]
        lines.append(f"        // {name}")
        if "approach" in item:
            ax, ay, az, ar = item["approach"]
            state, pts = walk(world(removed), state, lc.near_goal(world(removed), ax, ay, az, ar), name + " (approach)")
            lines += [go(w) for w in pts[1:]]
        for act in item.get("action", ()):
            if act[0] == "shoot":
                for box in act[1]:
                    lines.append(f'        with_hand(shoot_box("{box}"), {act[2]}),')
            elif act[0] == "kill":
                lines.append(f'        with_hand(kill("{act[1]}"), {act[2]}),')
        removed |= set(stg.get("remove", ()))
        gx, gy, gz, gr = stg["goal"]
        cols = world(removed)
        state, pts = walk(cols, state, lc.near_goal(cols, gx, gy, gz, item.get("radius", min(gr, 1.2))), name)
        lines += [go(w) for w in pts[1:]]
        aft = item.get("after")
        if aft and aft[0] == "blade":
            lines.append(f'        blade("{aft[1]}"),')
        elif aft and aft[0] == "kill":
            lines.append(f'        with_hand(kill("{aft[1]}"), {aft[2]}),')
    body = "\n".join(lines)
    return f"""// ===========================================================================
//  tests/m0_route.hpp - GENERATED by tools/levels/build_m0.py --cpp-route; edit the script.
//
//  Level 1 "Recess Rush" as the C++ scripted player walks it: every waypoint
//  comes from the same reachability search the level lint runs for the C++
//  capsule (radius {mover.radius} m, step {mover.step} m, no crawl, no jump), string-pulled,
//  with each floor change kept. The kit is gated: 9 mm left, the blade right
//  until Winters File 02 puts the 12 ga in that hand.
// ===========================================================================
#pragma once

#include "campaign_bot.hpp"

namespace campaign {{

inline Bot m0_bot() {{
    Bot b({{
{body}
    }}, /*gun_hand=*/1, /*blade_hand=*/0);
    return b;
}}

}} // namespace campaign
"""


HEADER = """===========================================================================
LEVEL 1 - RECESS RUSH (tutorial) - GENERATED by tools/levels/build_m0.py; edit the script.
The C++ simulation reads world/objectives/intel/loadout through gridc; the studio additionally
reads `studio:` (teaching boxes, chalk doodles, checkpoints, the exam). See docs/LEVELS.md.
==========================================================================="""


def main() -> int:
    L = build()
    text = L.to_yaml(HEADER)
    rel = os.path.relpath(OUT, ROOT)
    if "--check" in sys.argv:
        cur = open(OUT, encoding="utf-8").read() if os.path.exists(OUT) else ""
        if cur != text:
            print(f"build_m0: {rel} is stale - run python3 tools/levels/build_m0.py")
            return 1
        print(f"build_m0: {rel} up to date ({L.stats()})")
    elif "--paths" in sys.argv:
        import json
        dst = sys.argv[sys.argv.index("--paths") + 1]
        paths = bot_paths(L)
        os.makedirs(os.path.dirname(os.path.abspath(dst)), exist_ok=True)
        with open(dst, "w", encoding="utf-8") as fh:
            json.dump(paths, fh, separators=(",", ":"))
        n = sum(len(s["approach"]) + len(s["path"]) for s in paths["stages"])
        print(f"build_m0: wrote {dst} ({len(paths['stages'])} stages, {n} waypoints)")
        return 0
    elif "--cpp-route" in sys.argv:
        dst = sys.argv[sys.argv.index("--cpp-route") + 1]
        text = cpp_bot(L)
        if "--verify" in sys.argv:
            cur = open(dst, encoding="utf-8").read() if os.path.exists(dst) else ""
            if cur != text:
                print(f"build_m0: {dst} is stale - run python3 tools/levels/build_m0.py --cpp-route {dst}")
                return 1
            print(f"build_m0: {dst} up to date ({text.count('to(')} waypoints)")
            return 0
        with open(dst, "w", encoding="utf-8") as fh:
            fh.write(text)
        print(f"build_m0: wrote {dst} ({text.count('to(')} waypoints)")
        return 0
    elif "--lint" not in sys.argv:
        with open(OUT, "w", encoding="utf-8") as fh:
            fh.write(text)
        print(f"build_m0: wrote {rel} {L.stats()}")
    errs = lint(L, verbose="-q" not in sys.argv)
    for e in errs:
        print("  LINT " + e)
    print(f"build_m0: lint {'FAILED (%d)' % len(errs) if errs else 'clean'}")
    return 1 if errs else 0


if __name__ == "__main__":
    sys.exit(main())
