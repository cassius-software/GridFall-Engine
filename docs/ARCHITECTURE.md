# GRIDFALL — architecture notes (M1)

Companion to `README.md` (what exists) and `STATUS.md` (what does not). This file is the map you need
before changing anything.

---

## 1. The prime directive

> **Simulation and presentation are separate programs that share typed data through explicit phase
> boundaries.** Nothing in presentation may mutate simulation state; nothing in simulation may read a
> GPU counter or a wall clock.

Enforcement today:

* `tools/ci/check_no_wallclock.sh` greps every simulation header for `std::chrono`, `clock_gettime`,
  `SDL_GetTicks`, `gettimeofday`, … Only `src/main.cpp` (pacing / bench) may use wall time.
* Input enters only as `sim::CommandFrame` (`src/sim/command_frame.hpp`). Every device family —
  keyboard+mouse, any gamepad, a touchscreen, XR gaze+pinch — is normalised into that one struct by
  `src/input/input_router.hpp`; see `docs/CONTROLS.md`. The router is a pure function of
  `RawInput` + `DeviceProfile` (no clock, no RNG, `dt` clamped to 0.1 s), which is why its output can
  be pinned as a golden fixture and replayed in a browser.
* Everything that can affect the future is covered by `Simulation::state_hash()`.

## 2. Tick phase order (`src/sim/simulation.hpp`)

| # | Phase | Writes | Time group |
|---|---|---|---|
| 0 | Venom / player state | `PlayerState`, venom meter, neural debt, clock mask | — |
| 1 | Player locomotion | `Transform`, `Velocity` (player) | `TG_PLAYER` (0.65x in venom) |
| 2 | Interaction / scanning | scanned flags | `TG_SIM` |
| 3 | Weapons + projectiles | pool integration/CCD, penetration, trauma, plates, structural hits, noise | `TG_SIM` |
| 3b | Vehicles | mount state, suspension/hover integration, cannon → `StructuralGraph` | mixed (`TG_PLAYER` when ridden) |
| 4 | AI: perception → concept → squad → nav → locomotion | `Perception`, `AgentState`, `Transform` (agents) | `TG_WORLD` (0.20x in venom) |
| 5 | Destruction solve + world consequences | geometry actives, navmesh cells, counters | `TG_SIM` |
| 6 | Mission objective graph | mission states | `TG_SIM` |
| 7 | Heat / escalation | evidence channels, `heat_tier_`, ATU queue, lightbar policy | `TG_SIM` |
| 8 | Telemetry | trace ring | — |
| 9 | Clock advance | `TimeGroups` | — |

`AGENTS.md`-style rules that keep this honest: a phase may read anything written by an earlier phase,
and nothing else. If you need data from a later phase, restructure — do not add a second pass.

## 3. Time

`core/time_groups.hpp`

* 1 tick = 1000 subticks = 1/60 s. All simulation durations are integer subticks.
* Venom is **two rational time groups**, not a `dt` multiplier: `TG_WORLD = 1/5`, `TG_PLAYER = 13/20`.
  The implementation keeps a numerator accumulator *and* its remainder, so there is no per-call
  truncation and no drift (verified over 216,000 ticks).
* `Ticker` is the only bridge from variable frame time to whole ticks; it clamps catch-up to avoid a
  spiral of death. Determinism is unaffected because the sim only ever advances in whole ticks.

## 4. Memory model

`core/ecs.hpp` + `src/generated/components_generated.hpp`

* Each component is a **dense column** (`Pool<T>::data`) plus a sparse index, 64-byte aligned.
* `Entity { index, generation }`; destroying bumps the generation, so a stale handle fails
  `alive()`/`has()` instead of silently reading a recycled slot (the old demo's ring-buffer failure).
* The component set is generated from `content/schema/components.ecs`:

  ```bash
  python3 tools/gridc/gridc.py codegen --schema content/schema/components.ecs \
                                       --out src/generated/components_generated.hpp
  ```

  Adding a component = edit the IDL, regenerate, rebuild. `World::state_hash()` and the inspector pick
  it up automatically through the generated `GRIDFALL_COMPONENT_LIST` X-macro.
* `Simulation` is ~2 MB (ECS pools inline). **Heap-allocate it** (`std::make_unique`); agent scratch is
  already a heap `std::vector`.

## 5. Collision world, movement and navigation

* `world/geometry_world.hpp` — static axis-aligned blocks with material + role flags (`Solid`,
  `Destructible`, `LightSource`, `SoundPortal`, `Cover`, `Structural`), a 4 m uniform spatial hash, an
  exact 2D DDA raycast, and a local light-level query used by AI detection.
* `physics/movement.hpp` — `CapsuleMover::move(world, feet, delta, params)`. Substepped horizontal
  sweeps, step-up with a real headroom test, explicit `GroundState { contact, y, normal, box, material }`
  (no `ground_y = 0` ambiguity), ledge drop via a bounded support band, ceiling push-down.
* `nav/navmesh.hpp` — the navmesh rasterises **the same geometry the player collides with** (they can
  never disagree). Each cell stores a floor height, so stairs and the 4.2 m deck are traversable and
  A* enforces `|Δfloor| ≤ step_height`. Tiles (8 m) are dirty-flagged; `rebuild_dirty()` recomputes only
  affected cells. Risers ≤ step height are traversable, not obstacles — treating them as obstacles
  carved holes out of every staircase (regression-tested).

## 6. Destruction coupling (the P2 pillar)

`destruction/structural_graph.hpp`

```
energy → member.hp → failure
                       ├─ collision box deactivated
                       ├─ NavmeshInvalidate → nav tiles rebuilt        (same tick)
                       ├─ OcclusionInvalidate → occlusion generation++
                       ├─ LightProbeInvalidate → probe generation++
                       ├─ AcousticPortalOpen → portal opened
                       ├─ CoverCreated / EvidenceCreated
                       └─ load redistribution → dependants crack (60–180 ticks) → fail → cascade
```

A failure emits all consequences *before* the phase returns; `Simulation::consume_destruction_events()`
rebuilds the navmesh immediately. The test asserts walkable-cell count increases within the same tick.

## 7. AI

`ai/concept_brain.hpp` + `ai/agent_ai.hpp`

```
sensors[16] → z = ReLU((W·x + b + steer_add) * steer_mul) → argmax → behaviour
```

* Sensors: sight confidence, distance, light, player speed/posture, radio-operator flag, squad
  casualties, venom, heat, self HP, alarm, last-known age, noise, disguise mismatch, ATU flag.
* Concepts (arg-max is stored in the trace and shown in the viewer): `PATROL, INVESTIGATE,
  DISGUISE_CHECK, RADIO_CALL, SUPPRESS, FLANK_L, FLANK_R, BREACH_COVER, COVER_DIVE, VENOM_POP,
  TERROR_FLINCH, ANTI_ARMOR, SEARCH, EVADE, REGROUP, WITNESS_REPORT`.
* **Steering** is the gameplay hook and is tested: `steer_mul[C_RADIO_CALL] = 0` makes the call concept
  unreachable (EMP jammer). Per-agent steer arrays are supported by `out_acts_steered`.
* Weights are **data** (`content/data/ai_concepts.weights`); the reduction is a strictly ordered scalar
  sum for bit-exact results (an AVX2 FMA path exists behind `GRIDFALL_SIMD_STRICT`, off by default).
* Perception: five sight samples (head/chest/shoulders/feet) against the collision world, attenuated by
  distance, light, posture, motion and disguise; hearing attenuated by geometry.
* The **radio window is exactly 90 ticks** and only radio operators may start one. Interrupting it
  (`interrupt_radio`, a hit while it runs, or killing the caller) keeps the sector silent and increments
  `radio_interrupted`, which the mission graph's `interception_lock` objective reads.
* **Return fire (M2)**: agents in `SUPPRESS`/`FLANK_*`/`VENOM_POP` push rounds into the *same* projectile
  pool the player uses; hit chance is a deterministic per-shot accuracy roll so a firefight is survivable.
* **ATU counter-Venom (M2)**: `is_atu` agents evaluate with `TG_PLAYER` (0.65x) while the world runs at
  0.20x, plus a 1.35x speed term — the rule lives in `agent_ai.hpp`, not the clock, because which
  entity reads which dt is a behaviour decision, not a time-group one.

## 8. Mission pipeline

```
content/missions/*.yaml ──gridc mission──► content/missions/bin/*.gmb (objective-graph bytecode)
                                                    │
                                        mission::MissionRuntime::tick(MissionFacts)
```

`MissionFacts` is written by the simulation each tick (volumes, scans, destroyed members, radio
interrupts, heat, collateral, tick). Objectives unlock through `requires`; branches (`when/goto`) can
activate a target early — e.g. `radio_interrupted >= 1 → extraction_point` — without silently completing
its prerequisites.

**Bytecode v2 (M2)**: the `.gmb` now carries the **mission volumes** (`id, centre, radius, y-range`) and
the **five-Act beat table** (`pct, label`), so `checkpoint_04` / `arcade_deck` / `north_transit` /
`drywall_breach` are authored data. Nothing about a checkpoint coordinate lives in C++ any more.
Overlapping volumes resolve to the **nearest centre** (a landing sits inside the deck it serves), which
is deterministic and documented in ADR-022. The loader still accepts v1 files.

**Adding a mission**: write the YAML, `python3 tools/gridc/gridc.py mission --yaml … --out …`, point
`Simulation::init` at the new `.gmb`. Zero C++ changes (that is the S6 acceptance criterion).

## 8b. Ballistics and wound model (M2)

```
CommandFrame{fire_left, fire_right, swap}
   └─ WeaponSpec (content/data/ordnance.cfg) ─► ProjectilePool (SoA, 384 slots, 64 B aligned)
        └─ CCD: 0.35 m sub-steps, segment-vs-AABB + segment-vs-capsule
             └─ penetration: energy vs MaterialThresholds (glass 20 J … steel 1200 J)
                  └─ resolve_trauma: 85 % of post-armour energy deposited
                       └─ severed_bone_bitmask (64-bit), arterial, stagger, terror AOE
```

`resolve_trauma` is a **pure function** of (energy, hit zone, armour, bone id) — which is why the wound
table can be unit-tested without a world. Damage to hit points is a *separate*, data-driven mapping
(`damage.player_hp_per_joule`); the trauma layer stays in joules on purpose (ADR-019).

## 8c. Viewers

| Artefact | Source | Gate |
|---|---|---|
| `viewer/replay_rainline.html` | `viewer/index.html` + packed trace | `tools/ci/check_viewer.js` (scrubs all samples, 0 NaN) |
| `viewer/grided_studio.html` | `viewer/studio/index.html` + packed trace + brain weights | `tools/ci/check_studio.js` (stub GL: draws, FBOs, PVS, brain, glTF, picking, GLSL declaration check) |

The studio's instance record is **20 floats = 5 vec4 slots** — `centre+yaw`, `extent+materialId`,
`rgba`, `emissive/rough/metal/uvScale`, `flags/hash/pad/pad`. That layout is the renderer contract a
native RHI must consume unchanged (ADR-052). `flags` bit 9 (512) marks a render-to-texture screen quad;
the mirror and CCTV passes are the only places Kira's rig is allowed to be drawn (strict first person).

## 9. Determinism checklist for contributors

1. No wall-clock reads outside `src/main.cpp`.
2. No global RNG: derive a stream with `core::make_stream(world_seed, RngSystem::X, tick)`.
3. If you add state that can influence the future, hash it in `Simulation::state_hash()`.
4. Derived caches (paths) may be excluded **only** if they are a pure function of hashed state.
5. Never let iteration order depend on pointer values or hash-map order; iterate dense columns or sort.
6. Keep float reductions in a fixed order; do not introduce `-ffast-math` or automatic FMA contraction.
7. Re-run `./scripts/test.sh` — the replay gate and the golden hash will tell you immediately.

## 10. File map by concern

| Concern | Files |
|---|---|
| Deterministic kernel | `core/{simd_branchless,hash,rng,time_groups,ecs,config}.hpp` |
| World & movement | `world/geometry_world.hpp`, `physics/movement.hpp` |
| Navigation | `nav/navmesh.hpp` |
| Destruction | `destruction/structural_graph.hpp` |
| AI | `ai/concept_brain.hpp`, `ai/agent_ai.hpp` |
| Ballistics | `physics/ballistics.hpp`, `content/data/ordnance.cfg` |
| Heat & vehicles | `sim/heat.hpp`, `sim/vehicles.hpp` |
| Input (DualSense Edge) | `input/dualsense_edge_hid.hpp` |
| Input (auto-config, M3) | `input/devices.hpp`, `input/touch.hpp`, `input/input_router.hpp`, `docs/CONTROLS.md` |
| Viewers | `viewer/index.html`, `viewer/studio/index.html`, `scripts/pack_viewer.py` |
| Mission | `mission/mission_runtime.hpp`, `tools/gridc/gridc.py` |
| Netcode seam | `net/loopback.hpp`, `sim/command_frame.hpp` |
| Rendering contract | `render/pvs_cull.hpp` |
| Game assembly | `sim/simulation.hpp` (Rainline greybox + phases) |
| Tooling | `src/main.cpp`, `viewer/`, `tools/ci/` |

## 11. Formal SIPOC-X Subsystem Contracts (Gate 1)

Every subsystem boundary conforms to a deterministic **SIPOC-X** contract (Supplier, Input, Process, Output, Customer, Exception/Invariant). No presentation subsystem may mutate hashed simulation state.

| Subsystem | Supplier (S) | Input (I) | Process (P) | Output (O) | Customer (C) | Exception / Invariant (X) |
|---|---|---|---|---|---|---|
| **Simulation Kernel** (`src/sim/simulation.hpp`) | `InputRouter`, `MissionRuntime`, `Config` | `CommandFrame`, `.gmb` bytecode, `gameplay.cfg` | 10-phase fixed 60 Hz tick (1000 subticks/tick; integer-rational `TG_WORLD=1/5`, `TG_PLAYER=13/20`) | Immutable frame snapshot, `state_hash()`, `audio::Cue[]`, trace samples | Render, Audio, Save/Load, Replay | Zero wall-clock reads; bit-exact hash across 20/60/144 FPS replay |
| **Render / Vulkan RHI** (`src/render/pvs_cull.hpp` + future `src/render/vulkan/`) | Simulation snapshot, `content/art/` | 20-float instance records, 4096-sector PVS bitvectors, bone palettes | GPU-driven indirect culling (`vkCmdDrawIndexedIndirectCount`), Hi-Z occlusion, GGX PBR, EV100, AgX/ACES 2.0, CSM+PCSS, Tier 0–3 fallback | Swapchain image, VMA telemetry | Display / Viewport (1–4P split-screen) | Zero Vulkan validation errors; read-only view of sim state |
| **Audio 96 kHz DSP** (`src/audio/acoustics.hpp` + future native backend) | Simulation, `GeometryWorld`, `StructuralGraph` | `audio::Cue`, listener transforms (1–4P), occlusion boxes, portals | DDA occlusion, portal diffraction, Sabine RT60, Whitham N-wave snap, HRTF binaural, BS.1770 loudness/sidechain | 96 kHz stereo/5.1 PCM output bus | Audio device / Headphone / Speaker | Never hashed; presentation-only; deterministic cue emission |
| **Input / SDL3 + DualSense Edge** (`src/input/`) | Hardware HID / evdev / XInput / WebHID / Touch | Raw device reports, `input_profiles.cfg` | Pure `RawInput + DeviceProfile -> CommandFrame` routing; USB `0x01` / BT `0x31` (`0xA2` CRC32) trigger output packing | Normalized `CommandFrame`, HID adaptive trigger/lightbar reports | Simulation Kernel, physical controller | No clock, no RNG; invalid CRC packets dropped before router |
| **Ballistics & Firearms FSM** (`src/physics/{ballistics,firearms_fsm,recoil}.hpp`) | `Simulation`, `ordnance.cfg` | Trigger edge, reload request, chamber/mag state, aim vector + HOB | `30+1`/`30+0` chamber FSM, retained mag pool, LRBHO, CCD ray-vs-AABB/capsule, material penetration, damped-spring recoil | Projectile impacts, trauma bitmask, ejected casings, recoil state | Simulation, Audio, Telemetry | Integer-tick determinism; zero commercial firearm trademarks |
| **MechInterp AI** (`src/ai/{concept_brain,bayesian_ace_evaluator}.hpp`) | Perception, `GeometryWorld`, `ai_concepts.weights` | 16 normalized sensors, α-law log-odds observations, steering vectors | Fixed-order scalar/SSE2/AVX2 forward pass -> ReLU / Top-k sparse concepts -> activation steering (`steer_add`/`steer_mul`) | Concept activations, `belief_hash()`, 5-state FSM actions | AI locomotion, diegetic AR telemetry | Bit-exact SSE2/AVX2 == scalar; target < 0.5 ms budget |
| **Destruction** (`src/destruction/structural_graph.hpp`) | Ballistics, Explosives, CQC executions | Impact energy (J), member ID | Support-edge load redistribution, 60–180 tick crack warning, cascading failure | Deactivated AABBs, `NavmeshInvalidate`, `AcousticPortalOpen`, evidence | Navmesh, Acoustics, Render, heat ladder | Same-tick consequence consumption before phase exit |
| **Telemetry / Profiler** (`src/core/telemetry_ring.hpp`) | All subsystems (non-hashed) | Explicit `(tick, subtick, tag, value, payload)` records | Lock-free zero-allocation SPSC binary ring buffer (power-of-two capacity, cacheline-aligned records) | Binary stream for offline/overlay capture | Debug overlay, CI soak tests | Never allocates on hot path; never reads wall clock inside sim |
