# PhD Synthesis & Gate 0 Audit — 2 LIE IN THE DARK: DIRECTOR'S CUT

**Engine:** GRIDFALL / Scorpion Venom Engine  
**Archive:** `gridfall-engine-beta-postbeta-r4.zip` (220 files, no `.git` history bundled)  
**Date:** 2026-12-20  
**Operational stance:** Empirical, falsifiable, zero fabricated outputs.

---

## 1. Repository Audit & Toolchain Inventory

- **`Established fact` (100%)** — The extracted archive contains **220 files** across `src/`, `content/`, `docs/`, `scripts/`, `tests/`, `third_party/`, `tools/`, and `viewer/`.
- **`Established fact` (100%)** — Core layout verified: `CMakeLists.txt`, `build.bat`, `README.md`, `STATUS.md`, `docs/ARCHITECTURE.md`, `docs/THIRD_PARTY.md`, `content/art/art.lock.json`, `src/core/`, `src/render/pvs_cull.hpp`, `src/audio/acoustics.hpp`, `src/physics/`, `src/ai/`, `src/destruction/`, `src/input/`, `src/net/loopback.hpp`, `src/sim/simulation.hpp`, `src/main.cpp`, `tools/ci/`.
- **`Established fact` (100%)** — Host toolchain inventory (Debian GNU/Linux 12 bookworm):

| Tool / SDK | Status | Version / Note |
|---|---|---|
| `gcc` / `g++` | **PRESENT** | 12.2.0 |
| `clang` / `clang++` | **MISSING** | Required by Gate 1 (`-Werror`) and full Gate 20 dual-compiler lock |
| `cmake` | **MISSING** | `scripts/build.sh` fell back to direct `g++` invocation |
| `ninja` | **MISSING** | Required by Gate 1 CMake+Ninja pipeline |
| `make` | **PRESENT** | GNU Make 4.3 |
| `python3` | **PRESENT** | 3.11.2 |
| `node` / `npm` | **PRESENT** | v18.20.4 / 9.2.0 |
| `git` | **PRESENT** | 2.39.5 (no `.git` dir inside zip) |
| `Catch2` | **PRESENT (vendored)** | 3.5.4 in `third_party/catch2/` (`BSL-1.0`) |
| `Vulkan SDK` / `glslc` / `glslangValidator` / `spirv-val` | **MISSING** | Required for Gate 2 |
| `SDL3` | **MISSING** | Required for Gate 1 HID/controller backend |
| `zig` | **MISSING** | Required for `scripts/build_wasm.sh` and cross-target rows |
| `chromium` | **PRESENT** | 156.0.8078.114 |
| `playwright` | **MISSING** | Causes `check_audio.sh` render half and `check_tutorial.js` to return `SKIP` (exit 2) |

---

## 2. Baseline Build, Test & CI Pass/Fail Table

Exact empirical results executed in `/working_dir/.../work/repo/gridfall-engine` with `g++ 12.2.0`:

| Gate / Check | Command | Exit | Status | Key Empirical Output |
|---|---|---:|---|---|
| Direct Build | `scripts/build.sh` | 0 | **PASS (with warnings)** | Built `build/gridfall_runtime` & `build/gridfall_tests`. Warnings: `-Wstringop-overflow=` and `-Warray-bounds` at `src/sim/save_state.hpp:365:16` |
| Content Lint & License Gate | `tools/ci/check_content.sh` | 0 | **PASS** | 9 components, 6 missions up to date, 119 config keys, 5/5 permissive assets, 0 copyleft grants in 177 files |
| Generated Header Freshness | `tools/ci/check_generated.sh` | 0 | **PASS** | `components_generated.hpp` up to date |
| No Wall-Clock in Sim | `tools/ci/check_no_wallclock.sh` | 0 | **PASS** | Zero wall-clock calls in simulation code |
| Boot Self-Test | `build/gridfall_runtime --selftest` | 0 | **PASS** | 7 agents, 6 structural members, 5458 nav cells, 1 s hash `69f677a5b2607c5e`, Bayesian SSE2 == scalar |
| Unit + Integration Suite | `build/gridfall_tests` | 1 | **FAIL** | **158 passed / 1 failed** (159 cases); **6,672,990 passed / 1 failed** (6,672,991 assertions). Failure: `tests/test_ws7_save.cpp:89` (`m1_1`) — `save::serialize(a) == save::serialize(*b)` diverged 0 ticks after load |
| Scripted Demo | `--demo --trace ... --log ...` | 0 | **PASS** | Tick 700, 5/5 objectives, heat 6, kills 5, `state_hash=6f92587af354d2f4`, `belief_hash=d18120dd515a614d` |
| Determinism Replay | `--replay build/demo.cmdlog` | 0 | **PASS** | 20/60/144 FPS all `6f92587af354d2f4` / `d18120dd515a614d` IDENTICAL |
| Golden State Hash | `tools/ci/check_golden.sh` | 0 | **PASS** | `6f92587af354d2f4` (`content/golden/rainline.hash`) |
| Belief Evaluator | `tools/ci/check_belief.sh` | 0 | **PASS** | Scalar/SSE2/AVX2/JS digest `e43af0977df535b8`; demo `d18120dd515a614d` (zig rows skipped) |
| Detmath Lock (dual CC) | `tools/ci/check_detmath.sh` | 1 | **FAIL** | Missing `clang++` (only 1 compiler available) |
| Detmath Lock (single CC) | `GRIDFALL_DETMATH_SINGLE_CC=1 check_detmath.sh` | 0 | **PASS (partial)** | `g++ -O0/-O2/-O3 -mavx2 -mfma` all lock `86b3b79785980c8d` (2,417,249 outputs); cross-compiler/zig rows skipped |
| Input Routing Golden | `tools/ci/check_input_golden.sh` | 0 | **PASS** | Matches router (10,999 B) |
| Input Transport / HID | `tools/ci/check_transport.sh` | 0 | **PASS** | 383 assertions / 19 cases; `hid_reports.json` (4,363 B) parity; Win32 cross-compile skipped |
| Cross-Platform Matrix | `tools/ci/check_targets.py` | 0 | **PASS** | 25 targets, 7 OS families, 11 archs, 7 libcs |
| Controls Lab Pack + Smoke | `pack_viewer.py --controls` + `check_controls.js` | 0 | **PASS** | 17 profiles, 12 layouts, 30 routing frames match C++ |
| Replay Viewer Smoke | `check_viewer.js viewer/replay_rainline.html` | 0 | **PASS** | 350 samples, 0 NaN |
| Studio Smoke (headless GL) | `check_studio.js viewer/grided_studio.html` | 1 | **FAIL** | **WASM provenance drift:** `gridfall_sim.wasm` built from `d6340668bed097dd`, current `src/` hash is `abcfa6a9d4df344d` (all other checks OK) |
| Real-Browser Render | `check_render.sh viewer/grided_studio.html` | 1 | **FAIL** | Same WASM provenance drift (`d6340668bed097dd` vs `abcfa6a9d4df344d`) |
| Campaign (Level 1 + m1–m5) | `tools/ci/check_campaign.sh` | 0 | **PASS** | 6/6 bytecode match, 267 assertions / 17 cases |
| Level 1 Tutorial | `tools/ci/check_level1.sh` | 0 | **PASS** | Generated, lint clean, C++ route current, bot playthrough complete |
| Level 1 Real Browser | `check_tutorial.js viewer/grided_studio.html` | 2 | **SKIP** | Playwright not installed |
| Levels 3–6 Campaign | `tools/ci/check_campaign_levels.sh` | 0 | **PASS** | `alley`, `warehouse`, `crucible`, `sanctum` bot playthroughs complete |
| Acoustics + WebAudio | `check_audio.sh viewer/grided_studio.html` | 2 | **SKIP (render)** | C++ acoustics 1,461 assertions / 11 cases PASS; 130-case JS parity `1.61e-7` PASS; rendered samples SKIP (no Playwright) |
| Save / Load `.gsav` | `tools/ci/check_save.sh` | 1 | **FAIL** | 12/13 cases PASS; `m1_1` failed at `tests/test_ws7_save.cpp:89` (corrupt byte refusal & tick 0/333/650 CLI resume PASS) |
| Launch Contract | `tools/ci/check_launch.sh` | 1 | **FAIL** | 9/10 OK; `build.bat under Wine` failed (missing Wine / script path issue) |
| IP / Trademark Firewall | `python3 tools/ci/check_ip_clean.py` | 1 | **FAIL** | 16 `Punisher` leaks; 13 gameplay `Heat` hits (non-film); 0 firearm/gear trademark hits |

---

## 3. License & IP Firewall Audit

- **`Established fact` (100%)** — Every asset in `content/art/art.lock.json` is permissive (`MIT` or `CC0-1.0`) and SHA-256 pinned.
- **`Established fact` (100%)** — Every file in `docs/licenses/` is permissive (`MIT`, `BSD-2-Clause`, `Apache-2.0`, `Apache-2.0 WITH LLVM-exception`, `CC0-1.0`). Poly Haven's *website* repository is AGPL-3.0 and is intentionally NOT copied into this repo (only referenced by hash).
- **`Established fact` (100%)** — `tools/ci/check_ip_clean.py` was **missing**; created in Gate 0 as a read-only scanner.
- **`Established fact` (100%)** — Commercial firearm/gear trademarks (`Glock`, `Heckler & Koch`, `SIG Sauer`, `Colt`, `Magpul`, `EOTech`, `Trijicon`, `Crye`): **0 hits**.
- **`Established fact` (100%)** — Hard reference-IP leaks: **16 hits for `Punisher` / `PUNISHER EXECUTION`** across `README.md`, `STATUS.md`, `content/data/gameplay.cfg`, `src/audio/acoustics.hpp`, `src/physics/cqc.hpp`, `src/sim/simulation.hpp`, `tests/test_ws4_combat.cpp`, `viewer/studio/index.html`, and packed `viewer/grided_studio.html`.
- **`Established fact` (100%)** — **13 hits for title-case `Heat`** — all inspected and confirmed to refer to the legitimate 6-tier heat/escalation gameplay mechanic, not the film *Heat*.

---

## 4. Primary-Source Literature & Specification Synthesis

### 4.1 Vulkan 1.3/1.4, GPU-Driven Culling & MoltenVK/KosmicKrisp Parity
- **`Established fact` (95%)** — Modern desktop Vulkan replaces legacy `VkRenderPass`/`VkFramebuffer` objects with **Dynamic Rendering**, replaces fragmented pipeline barriers with **Synchronization2**, and uses **timeline semaphores** (monotonic 64-bit counters) to unify CPU/GPU frame-in-flight orchestration and async compute overlap (`docs.vulkan.org` Synchronization2 & Vulkan 1.4 guides).
- **`Strong evidence` (85%)** — Vulkan 1.4 promotes features including host image copies and tile-local reads in dynamic rendering; descriptor indexing (`VK_EXT_descriptor_indexing`, core in 1.2) supports bindless textures/materials; **GPU-driven indirect culling** uses `vkCmdDrawIndexedIndirectCount` fed by compute frustum + Hi-Z occlusion + `pvs_cull.hpp` 4096-sector bitvectors. **Vulkan Memory Allocator (VMA)** (MIT) provides explicit VRAM budgeting.
- **`Inference` (80%)** — Apple Silicon targets via **MoltenVK** / **KosmicKrisp** (Vulkan-on-Metal) require feature-flag negotiation and graceful fallback tiers (Tier 0–3) because indirect-count, bindless buffer limits, and ray-query support differ from desktop discrete GPUs.

### 4.2 Photorealistic Rendering Stack
- **`Established fact` (95%)** — **Multiple-Scattering Microfacet BSDFs**: Heitz, Hanika, d'Eon & Dachsbacher (SIGGRAPH 2016) formulate Smith microsurface multiple scattering via microflake volumetric theory, correcting energy loss at high roughness compared to single-scatter GGX (`jo.dreggn.org/home/2016_microfacets.pdf`). For real-time 1 spp shading, Kulla–Conty / Turquin energy compensation lookup tables preserve multi-scatter albedo without stochastic walks.
- **`Strong evidence` (85%)** — **LTC** (Heitz et al. 2016, *Real-Time Polygonal-Light Shading with Linearly Transformed Cosines*) provides analytic area-light shading matching the daylight-documentary lighting direction.
- **`Established fact` (95%)** — **AgX vs. ACES 2.0**: Troy Sobotka's **AgX** (default in Blender 4.0+) prioritizes clean highlight rolloff and minimal hue skew across ~16.5 stops (10 below to 6.5 above mid-gray), while **ACES 2.0** introduces a revamped analytical Output Transform (replacing older ACES 1.x LUT/skew issues) in OCIO v2 across 30 stops of encoding headroom. Both should be supported as switchable view transforms during Gate 2 grading, with **EV100 physical camera** exposure mapping luminance directly to sensor stops.
- **`Strong evidence` (85%)** — **Shadows & GI**: Cascaded Shadow Maps (CSM) + Percentage-Closer Soft Shadows (PCSS) for dynamic sunlight; **ReSTIR GI** (Ouyang et al. 2021), **DDGI** (Majercik et al. 2019), and **Radiance Cascades** (Sannikov 2023; Osborne & Sannikov 2024, arXiv:2408.14425) represent distinct cost/quality points for Tier 0–3 fallback. Froxel volumetric scattering (Wronski / Hillaire) handles rain/smoke/urban haze.

### 4.3 External/Terminal Ballistics & Firearm Operating Mechanics
- **`Strong evidence` (85%)** — Point-mass external ballistics using **G1/G7 ballistic coefficients** (standard drag functions) accurately captures velocity decay and transonic destabilization without full 6-DOF CFD cost.
- **`Inference` (80%)** — Terminal penetration/deflection should model energy thresholds and obliquity angles per material (hardened steel, laminated auto glass, gypsum drywall, poured concrete) — extending `src/physics/ballistics.hpp`'s existing joule-threshold CCD pool while strictly preserving integer-tick determinism. Closed-bolt (`30+1`, LRBHO, chamber-retained round) vs. open-bolt (`30+0`) state machines must keep chamber state distinct from retained magazine pools.

### 4.4 Real-Time Acoustic Simulation
- **`Established fact` (95%)** — Current `src/audio/acoustics.hpp` uses Amanatides–Woo 2D DDA + 3D slab occlusion, single-bounce structural portals, and 6-ray Sabine RT60 (`0.161 V / A`).
- **`Strong evidence` (85%)** — Scaling to Gate 3's 4-layer **96 kHz urban-canyon** acoustics requires image-source/ray-traced early reflections (canyon slap-back), BVH-accelerated occlusion/diffraction, **HRTF binaural** spatialization (replacing equal-power stereo panning), supersonic **N-wave crack synthesis** (already mathematically verified in `check_audio.sh`: Whitham 5.56 N-wave 125 µs, 583 Pa at 2 m), and BS.1770 K-weighted loudness/sidechain dynamics (also already verified in `gridfall_audio.js`).

### 4.5 Real-Time Mechanistic Interpretability for Compact Control Policies
- **`Established fact` (95%)** — **Top-k Sparse Autoencoders** (Gao et al., 2024, *Scaling and Evaluating Sparse Autoencoders*, arXiv:2406.04093) enforce exact $L_0 = k$ sparsity via top-$k$ gating, improving reconstruction-sparsity frontiers and extracting monosemantic features without L1 shrinkage artifacts.
- **`Inference` (85%)** — Mapping this directly onto `src/ai/concept_brain.hpp` (currently 16 sensors → 16 ReLU concept neurons with `steer_add`/`steer_mul` vectors) allows a compact, quantized INT8/FP16 SIMD/SIMT forward pass well inside the **< 0.5 ms** Gate 3 budget while preserving deterministic fixed-order reductions and exposing live monosemantic feature activations to the diegetic AR telemetry overlay.

### 4.6 SDL3 Native Gamepad/HID & Multi-Listener Split-Screen Audio
- **`Strong evidence` (85%)** — Existing `src/input/dualsense_edge_hid.hpp` already implements USB (`0x01`) / BT (`0x31`, `0xA2` CRC32) output reports with closed-form trigger-effect zone packing (`0x21`/`0x25`/`0x26`). In Gate 1, wrapping Linux `hidraw` / Windows `hid.dll` behind **SDL3** removes platform fragmentation while preserving direct raw-report output for DualSense Edge adaptive triggers (noting upstream SDL tracking for native trigger output reports, e.g., libsdl-org/SDL#5125).
- **`Inference` (85%)** — For 1–4P split-screen audio, each active viewport registers a listener transform against the same immutable `GeometryWorld` / `Acoustics` state; per-source gain/occlusion takes the **perceptual max/closest-listener attenuation** (or dedicated per-player binaural bus mixed by distance weighting) to prevent quadruple voice explosion while maintaining directional clarity.

### 4.7 Split-Screen + Online Deterministic Architecture
- **`Established fact` (100%)** — The existing simulation kernel enforces a fixed **60 Hz tick (1000 subticks)**, integer-rational time groups (`TG_WORLD = 1/5`, `TG_PLAYER = 13/20`), `CommandFrame`-only input, zero wall-clock reads, and single-hash state verification (`state_hash()`).
- **`Inference` (85%)** — This design is **already rollback-compatible** in principle once `tests/test_ws7_save.cpp:89` (`m1_1`) is fixed: `save_state.hpp` snapshots the full `Simulation`, enabling deterministic save/restore for `src/net/` rollback netcode or lockstep multiplayer, with input buffering isolating presentation FPS jitter from simulation ticks.

---

## 5. Baseline vs. Layers 2–3 Gap Analysis & Phase 1 Roadmap

| Subsystem | Current Baseline (Gate 0) | Layers 2–3 Target | SIPOC-X Contract Gap |
|---|---|---|---|
| Rendering | `src/render/pvs_cull.hpp` + WebGL2 JS studio (`gridfall_render.js`) | Native Vulkan 1.3/1.4, GPU-driven indirect culling, AgX/ACES 2.0, EV100, CSM+PCSS, Tier 0–3, VMA | No native RHI, no SPIR-V shader pipeline, no Vulkan validation gate |
| Acoustics | `src/audio/acoustics.hpp` (DDA + 1-bounce portal + Sabine) + WebAudio JS | 4-layer 96 kHz native backend, urban-canyon early reflections, HRTF, hot-reload WAV stems | No native audio device I/O, no HRTF, single-listener only |
| Ballistics & CQC | `src/physics/{ballistics,cqc,recoil}.hpp` (CCD, joules, spring recoil) | `30+1`/`30+0` chamber FSM, retained mags, LRBHO, HOB optics, G1/G7 drag, cover vs. concealment | Missing chamber/mag state separation, G1/G7 tables, full Catch2 Firearms Matrix |
| AI | `concept_brain.hpp` (16→16 ReLU) + `bayesian_ace_evaluator.hpp` | Top-k sparse SIMD/SIMT (< 0.5 ms), linear steering, bounding overwatch, AR telemetry | Missing sparse top-k gating & SIMD micro-benchmark gate |
| Save / Replay | `save_state.hpp` + `tests/test_ws7_save.cpp` | Bit-exact snapshot/rollback foundation for 1–4P + online | **`m1_1` failing** (`tests/test_ws7_save.cpp:89`) + GCC 12 overflow warning |
| Build & IP Hygiene | Direct `g++ 12.2.0`; stale `.wasm`; 16 `Punisher` hits | Clang C++20/23 CMake+Ninja `-Werror`, clean WASM, 0 IP leaks | Missing full toolchain host; `check_ip_clean.py` fails on 16 `Punisher` hits |

### Minimal-Risk Phase 1 Migration Roadmap
1. **Fix Gate 0 defects first** (zero architectural churn): resolve `m1_1` save serialization divergence + line 365 warning, rename 16 `Punisher` hits, confirm `1000026999.png` provenance.
2. **Stand up full toolchain host** (`clang++`, `cmake`, `ninja`, Vulkan SDK, SDL3, `zig`) and rebuild `gridfall_sim.wasm` so all 29+ baseline gates go green with `-Werror`.
3. **Wrap input & audio backends cleanly** behind presentation interfaces (`SDL3` + native 96 kHz audio ring) without mutating `src/sim/` tick phases or golden hashes.
4. **Scaffold Vulkan 1.3/1.4 RHI** consuming the existing 20-float instance record contract (`docs/ARCHITECTURE.md` §8c) and `pvs_cull.hpp` bitvectors.
