# LEVELS — Level 1 "Recess Rush" (the tutorial), the campaign levels and the level pipeline

Level 1 is the first thing a person sees when they open `viewer/grided_studio.html`.
It teaches everything the game can do without a single instruction screen, and ends
in a graded final exam on all of it. Rainline (m1) is unchanged and is still the
scene every pre-existing gate runs against.

## 1. What the player gets

**The fiction.** P.S. 19, an abandoned Rainline elementary school the Grid runs as an
intake annex. The old bell system still rings. At the "recess" bell the yard gate opens
for one hour (the shift change), and that is the way out. Kira wakes in detention with
the clock already running.

**Show, don't tell.** Every lesson is a chalk doodle that looks like a kid drew it on
the wall in front of the thing it explains (ELI8): a stick kid crawling under a fallen
locker, an eye with light rays next to a dark doorway, a stick figure behind a guard,
two posts holding a slab. Each doodle answers a "why" that leads to the next one; the
five whys are collected in a notebook (Tab). A key cap only fades in next to a doodle
if the player has been stuck there for a while, and the doodle earns a gold star once
the player has done the thing.

**The rush.** A recess clock (12:00 of world time) sits at the top of the screen. The
PA crackles. Dying sends Kira back to detention, costs 30 s, and the chalkboard says why
she was caught (seen, fell). Reaching the yard before the bell rings it early.

**The route, in order** (every step is something the game can do):

| space | lesson |
|---|---|
| detention | why hurry: the bell opens the gate for one hour |
| corridor | crouch under the fallen lockers (C) |
| hole in the floor | sprint and jump (Shift, Space) |
| west stairs, first floor | dark hides you, light shows you; guards have cones and hear |
| window guard | get behind an unaware guard: silent takedown (F) |
| library | the radio operator: stop the call before it completes |
| east stairs, office | Winters File 02 on the floor: the 12 ga unlocks |
| dining hall | walls are thinner than they look (breach); big posts hold big things (shoot two of three, the mezzanine falls) |
| coach's cage | the armory: SMG, .45, 40 mm, with an ambush |
| gym | nine metres of high-bay light: nowhere to hide |
| boiler room | the dark: the lamp (L) shows the way and shows you |
| fire shutter | some doors are too fast: Venom (V) slows the world |
| the yard | the bell. RECESS. |
| field, depot | the POP QUIZ: ten graded questions on everything above |
| exit gate | armoured: the 40 mm, or a vehicle |

**The exam.** The yard, the exam field (water tower, stands, a landed helicopter) and the
bus depot (a staff lot of drivable cars, the garage, the armoured exit gate) are graded:
stay unseen, keep the radio silent, take the plated hall monitor, bring a gate down with
something heavy, and so on. The report card at the gate gives a score out of 10 and a
grade from DETENTION - RETAKE up to PhD. Enter continues to Rainline; T retakes.

**Vehicles.** The depot staff lot holds a sedan, an armoured SUV, a technical and a
second sedan nose-out in their bays, a motorcycle by the gatehouse, a box truck and a
SWAT truck by the garage, and an Apache on the field. Every footprint is the engine's
real size (see the vehicle lint in `tools/levels/build_m0.py`).

## 2. Controls used by the tutorial

WASD move, mouse look, Shift sprint, C crouch, Space jump, LMB/RMB fire left/right,
R reload, 1/2/3 weapons, V Venom, L lamp, F takedown / pick up / interact (E also
interacts and mounts vehicles), Tab notebook, Enter continue, T retake.

## 3. How it is built

```
tools/levels/levelkit.py     the level kit: walls with openings, slabs, stairs, lights, props
tools/levels/build_m0.py     Level 1, as code  ->  content/missions/m0_recess_rush.yaml
tools/levels/levelcheck.py   reachability for both movers (studio player, C++ capsule)
tools/gridc/gridc.py         YAML -> content/missions/bin/m0_recess_rush.gmb (C++)
scripts/pack_viewer.py       YAML (incl. studio:) -> window.__GRIDFALL_LEVELS__ in the studio
viewer/shared/gridfall_level.js     the browser level runtime
viewer/shared/gridfall_tutorial.js  the recess director, chalk, notebook, exam, report card
```

The YAML is generated; edit the script and run `python3 tools/levels/build_m0.py`. It
carries the C++ mission (world, agents, volumes, objectives, intel, gated loadout) and a
`studio:` section that gridc ignores: teaching boxes, chalk notes, checkpoints, pickups,
shutters, gates, the exam and the extra studio fleet.

**The browser runtime** wraps the studio's own functions through `globalThis` (no edits
to the studio's code paths, and each wrapper falls through to the original while
Rainline is the active level): a 4 m spatial grid for collision and rays over ~1000
boxes, a stealth model (vision cones, light measured at the chest and occlusion-tested,
crouch, sprint, hearing), silent takedowns, armour plates, the structural collapse
reduction (a member falls when most of its supports are gone and crushes what is on it
or under it), shutters, gates, checkpoints, and lamps priced by kind for the HDR
renderer. On the forward renderer (software rasterisers, or P) the lamps are baked into
each box's colour so dark rooms still read dark.

**Which level boots:** `#level=<id>` wins (`#level=rainline`, `#level=recess_rush`);
`#trailer` is Rainline; automation (webdriver, the headless vm) gets Rainline; a person
gets Level 1.

## 4. Verification

| gate | what it proves |
|---|---|
| `tools/ci/check_level1.sh` | the YAML is what the script generates; the lint is clean (studio and C++ reachability stage by stage, every lesson impossible without its skill, spawns standable, vehicles clear of walls and each other); the C++ route is current; then `check_levels.js` |
| `tools/ci/check_levels.js` | in the packed studio (Node vm): the loader, grid parity against brute force (4000 probes, 1500 rays), every mechanic, the director (clock, PA, detention, notebook, adaptive hints, bell, quiz), and a bot that plays the whole level, every lesson for real, to the report card |
| `tools/ci/check_campaign.sh` | `m0_recess_rush.gmb` matches its YAML; the C++ scripted player clears all 11 objectives (`[campaign][tutorial]`, deterministic over two runs) |
| `tools/ci/check_tutorial.js` (soft) | Chromium: every space renders in both renderers (not black, not burnt out, not flat), the HUD sits inside the viewport the studio panels leave, the chalk is on the board, notebook and report card; screenshots in `docs/evidence/tutorial/` |

## 5. C++ differences, on purpose

* The C++ capsule mover clamps feet to y >= 0 (`src/physics/movement.hpp`), so the
  C++ world has no basement: its route leaves the gym through the courtyard door, which
  the studio keeps chained (the studio's way out is the boiler room and the shutter).
* The C++ structural solver drops a deck but not the men on it, so the two mezzanine
  guards exist only in the browser, where the collapse takes them.
* The crawl, the jump, the shutter, the gates and the chalk are studio-only; the C++
  mission is the same sheet of objectives on the same building.

## 6. The campaign levels (Levels 3-6, missions m2-m5)

After Rainline (Level 2, unchanged) the campaign runs through four large levels, each a
real-world-scale block built from code like Level 1 and played from Kira's side. Every
one is a C++ mission (the same objectives, Winters Files, traps and bosses the `[campaign]`
tests drive) and a studio level with the browser mission director on top.

| level | id | site | C++ / studio boxes | agents (C++ + studio) |
|---|---|---|---|---|
| 3 THE COLLAPSING ALLEY | `alley` | 120 x 100 m night block of Sector 07 | 497 / 3952 | 10 + 4 |
| 4 THE DERELICT WAREHOUSE | `warehouse` | 124 x 108 m container-port pier | 438 / 2930 | 10 + 5 |
| 5 THE INDUSTRIAL CRUCIBLE | `crucible` | 124 x 112 m steel works | 402 / 1918 | 7 + 9 |
| 6 ZERO HOUR SANCTUM | `sanctum` | 124 x 118 m command-tower podium | 445 / 2691 | 11 + 10 |

**3 — The Collapsing Alley.** Out of the noodle yard behind the Golden Lotus, through the
Suds & Spin laundromat (File 04), across Wash Court under the laundry lines, through a 1.2 m
break in the alley wall the Grid's men cannot fit, then the back lane: two bricked-up
dye-works arches come down to the 12 ga, Kira leaves her mark on the cold-store wall, climbs
a scissor stair tower to the roofs (File 05) and leaves under the water tower. Kessler
Avenue holds the dragnet's roadblocks; Pell Street, Cutter's Court (Kowalski Auto, lock-up
garages) and a working fire escape are the alternates.

**4 — The Derelict Warehouse.** From the rail siding onto Transit Shed 3's roof, down the
bay 3 hatch to the loft and the mezzanine office block (Files 07 and 06), across a racked
shed floor with dark aisles and a gantry crane carrying a 20 ft box on a worn sling. File 07
brings a Delta strike in at the pier gate and a three-way fight with the Grid; the dock
shutter locks down on a fuse, so Kira drops the crane load and gets out under it in time.

**5 — The Industrial Crucible.** In along a dark service lane and through an intake louvre
into the melt shop (16 m eaves, the crucible on two struts, the furnace glowing, PHANTOM's
catwalk overhead). Files 08-10 are in the weighbridge office, the control room and the
foreman's office across the scrap yard and the rolling mill. Two shots bring the crucible
down, PHANTOM comes for her, Phoenix's elites and Delta arrive, and she leaves by the vent.

**6 — Zero Hour Sanctum.** Through the service yard and the dock hall to RAPTOR's
maintenance bay, where File 11's codes open a pitch-dark maintenance shaft that comes out
behind RAPTOR in the atrium (Venom blade finisher, then the 12 ga). File 12 waits in the dark
control room (stay unseen), then the executive corridor, the sanctum and General Winters,
taken from behind with the blade. Delta's Sheriff cordon arrests her: extradition ordered.

Every level uses all ten vehicle types at their real footprints, has several routes between
its beats (loud and quiet), lights its stealth spaces as pools with dark gaps, and ends at
buildings, perimeter walls or water rather than invisible walls.

**The mission director** (`viewer/shared/gridfall_mission.js`) runs on any level whose
`studio:` section has no tutorial and that has objectives (it stays off on Rainline and
Level 1): a briefing card, an objective sheet in `MissionRuntime::tick` order (with the
`max_heat` rule), hold-E interactions, traps (alarm/intel/boss/volume triggers; elite
guards, Delta strike, lockdown doors, rigged charges, the Sheriff cordon), PHANTOM / RAPTOR
/ WINTERS with their rules from `gameplay.cfg`, a Delta-vs-Grid crossfire, checkpoints at
each objective, and a complete card (time vs par, kills, alarms, heat, files, grade S-D)
whose Enter chains to the next level. M opens a level select anywhere in PLAY LIVE;
`#level=<id>` boots a level directly.

**Building one.** `tools/levels/build_mN.py` writes the YAML on `levelkit` and
`missionkit` (`MissionSpec`: ROUTE stages, the C++ bot's actions, the studio bot's actions).
`missionkit` lints both movers stage by stage, every spawn / patrol point / intel /
checkpoint / pickup, vehicle footprints and rotor discs, every studio patrol leg against
walls and parked vehicles, and the C++ AI's nav: every agent, patrol point and spawn portal
must sit on one nav island, before and after each breach (the engine rebuilds the 8 m tiles
around a destroyed box with a 6 m ceiling, and an AI that cannot reach its goal re-plans
every tick). `--cpp-route` writes `tests/mN_route.hpp`, `--paths` the studio bot's
waypoints, `--ai-starts` the AI start list for `tools/levels/navscan.cpp`, which runs the
engine's own planner from every AI start to a grid of the map and reports the longest routes
(the AI stores 16 corners; since r3 a longer route keeps its first 16 and re-plans, so long
routes are safe but walk in legs). `tools/levels/planview.py` draws a
plan of any mission (`--nav` outlines the AI's islands, `--route` / `--paths` the bots).

| gate | what it proves |
|---|---|
| `tools/ci/check_campaign_levels.sh` | m2-m5 YAMLs are what their scripts generate and lint clean; the C++ routes are current; then `check_missions.js --strict` |
| `tools/ci/check_missions.js` | in the packed studio (Node vm), per level: loader, briefing, every objective for real, a death and checkpoint respawn, every trap, every boss rule, the crossfire, the complete card and chaining, retry, and a bot that plays the level through |
| `tools/ci/check_campaign.sh` | the bytecode matches each YAML; the C++ scripted player clears each mission with the Winters mask it carries in (`[campaign]`, deterministic), and `[save]` / `[acoustics]` replay the same runs |

**C++ and studio differences, on purpose or by engine limit.** The C++ AI navigates one
ground layer, so decks, lofts and roofs are studio verticals; destroyed members vanish in
C++ (the studio leaves the crane load as rubble); C++ patrols hold their first point (an
engine issue, reported) while studio guards walk their legs; PHANTOM's studio hunt is direct
steering with wall sliding, not pathfinding. On campaign levels the studio's heat drains an
extra 0.1/s after 6 s unseen, because C++ evidence fades in about a second. The runtime has no
`--mission` flag yet, so m2-m5 run in C++ through the test suite.

