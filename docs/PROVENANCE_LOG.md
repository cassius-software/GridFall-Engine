# PROVENANCE LOG — 2 LIE IN THE DARK: DIRECTOR'S CUT

Engine: **GRIDFALL / Scorpion Venom Engine**
Rights holder (per `docs/THIRD_PARTY.md`): Julian Cassius Subban / JCS Technologies
Archive baseline: `gridfall-engine-beta-postbeta-r4.zip` (no `.git` history bundled in archive)

## 1. Git Commit Attribution Policy

Every future commit in the initialized Git repository must carry these trailers:

```text
Authored-By: <Human Name | AI Assistant + Model>
Human-Reviewed-By: <Human Reviewer Name | PENDING>
Asset-Origin: <original | licensed:<SPDX> | AI-generated (user-directed) | generated:<tool>>
```

## 2. Code Authorship Separation (Baseline Archive)

| Scope | Path(s) | Attribution | Verification Status |
|---|---|---|---|
| Simulation kernel, ECS, detmath, AI, acoustics, physics, mission runtime, save/load | `src/**`, `tools/**`, `tests/**`, `viewer/**` | Baseline archive authored prior to Gate 0 (per README/THIRD_PARTY: project-original clean-room code; no GPL code copied). | `Human-Reviewed-By: PENDING` for commercial release sign-off. |
| Vendored test framework | `third_party/catch2/` | Third-party: Catch2 3.5.4 | Permissive (`BSL-1.0`), verified. |
| Gate 0 IP firewall scanner | `tools/ci/check_ip_clean.py` | AI-assisted (`Authored-By: Gemini (AI)`) | Executed locally; `Human-Reviewed-By: PENDING`. |
| Gate 0 save-state / padding / IP-rename fixes | `src/mission/mission_runtime.hpp`, `src/sim/save_state.hpp`, `src/audio/acoustics.hpp`, `src/physics/cqc.hpp`, `src/sim/simulation.hpp`, `tests/test_ws4_combat.cpp`, `content/data/gameplay.cfg`, `viewer/studio/index.html`, `viewer/grided_studio.html`, `README.md`, `STATUS.md` | AI-assisted (`Authored-By: Gemini (AI)`) | Approved by user ("Fix everything now"); `Human-Reviewed-By: PENDING`. |
| Gate 0 research & governance docs | `docs/research/PHD_SYNTHESIS.md`, `docs/PROVENANCE_LOG.md`, `.agent/*` | AI-assisted (`Authored-By: Gemini (AI)`) | `Human-Reviewed-By: PENDING`. |

## 3. Cover Key Art & Media Provenance

| File / Attachment | Role | Description | `Asset-Origin` | Notes & Copyrightability |
|---|---|---|---|---|
| `1000026999.png` (and duplicate attachment `1000026999_2.png`) | Cover / Key Art (marketing & title screen candidate) | Vertical poster titled **"2 LIE IN THE DARK: DIRECTOR'S CUT"** — intense orange fireball backdrop, two tactical operatives in dark gear walking forward carrying rifles and a black duffel bag. | **`AI-generated (user-directed)`** | Confirmed by user on 2026-12-21. Visually distinct from Section 3.2's **daylight-documentary** in-game lighting north star (do NOT use as in-game lighting/grading reference). **Copyrightability caveat:** Under U.S. Copyright Office (USCO) guidance and the Canadian copyright standard requiring human *skill and judgment* (e.g., *CCH Canadian Ltd. v. Law Society of Upper Canada*), purely AI-generated imagery generally receives limited or no standalone copyright protection unless accompanied by documented, substantial human creative modifications, selection/arrangement, custom typography/layout, or commissioned human-authored replacement prior to trademark/commercial filing. |
| `docs/branding_scorpion_venom_engine.jpg` | Engine brand plate | Supplied Scorpion Venom Engine brand image | Per `docs/THIRD_PARTY.md`: supplied | Clearance search for composite trademark noted as open question in `THIRD_PARTY.md`. |

## 4. Third-Party Placeholder Art License Verification (`content/art/` + `content/art/art.lock.json`)

| File | SHA-256 (first 16 hex) | Upstream Source | License | Commercial Safe | Status |
|---|---|---|---|---|---|
| `content/art/characters/kira.glb` | `b9ffdfdb17963f9e` | Microsoft Rocketbox (`Military_Female_01`) | `MIT` | Yes | Pinned & verified (`docs/licenses/rocketbox-LICENSE.md`) |
| `content/art/characters/grid_police.glb` | `0701f414de0dfd36` | Microsoft Rocketbox (`Police_Male_01`) | `MIT` | Yes | Pinned & verified (`docs/licenses/rocketbox-LICENSE.md`) |
| `content/art/characters/grid_atu.glb` | `355a8d087ac8e480` | Microsoft Rocketbox (`Military_Male_01`) | `MIT` | Yes | Pinned & verified (`docs/licenses/rocketbox-LICENSE.md`) |
| `content/art/props/lantern.glb` | `b69b12133bed57a2` | Khronos `glTF-Sample-Assets` (`Lantern`) | `CC0-1.0` | Yes | Pinned & verified (`docs/licenses/khronos-lantern-metadata.json`) |
| `content/art/env/potsdamer_platz_1k.hdr` | `7afe4c2f9700ee78` | Poly Haven ("Potsdamer Platz" 1k via `pmndrs/drei-assets`) | `CC0-1.0` | Yes | Pinned; attribution file `docs/licenses/pmndrs-drei-assets-README.md` + external license page hash (`polyhaven.com/license` site repo is AGPL-3.0, intentionally NOT copied). |

## 5. Third-Party Runtime / Toolchain License Texts (`docs/licenses/`)

| File | Component | License | Commercial Safe | Notes |
|---|---|---|---|---|
| `cloudlibc-LICENSE.txt` | cloudlibc | `BSD-2-Clause` | Yes | Notice reproduction required on binary distribution. |
| `llvm-libcxx-LICENSE.txt` | LLVM `libc++` | `Apache-2.0 WITH LLVM-exception` | Yes | Used in `zig c++` wasm link. |
| `llvm-libcxxabi-LICENSE.txt` | LLVM `libc++abi` | `Apache-2.0 WITH LLVM-exception` | Yes | Used in `zig c++` wasm link. |
| `musl-COPYRIGHT.txt` | musl | `MIT` | Yes | Used in `wasi-libc` top half. |
| `pcg-c-basic-LICENSE.txt` | PCG32 | `Apache-2.0` | Yes | Reference algorithm for `src/core/rng.hpp`. |
| `wasi-libc-LICENSE-MIT.txt` | wasi-libc (MIT option) | `MIT` | Yes | Selected under MIT option. |
| `wasi-libc-LICENSE.txt` | wasi-libc | `Apache-2.0 WITH LLVM-exception OR Apache-2.0 OR MIT` | Yes | Multi-license; permissive. |
| `zig-LICENSE.txt` | Zig runtime | `MIT` | Yes | Linked into `viewer/sim/gridfall_sim.wasm`. |
| `rocketbox-LICENSE.md` | Microsoft Rocketbox | `MIT` | Yes | Notice embedded in `viewer/grided_studio.html`. |
| `khronos-lantern-metadata.json` | Khronos Lantern | `CC0-1.0` | Yes | Public domain dedication. |
| `pmndrs-drei-assets-README.md` | `pmndrs/drei-assets` | Attribution only | Yes | Provenance record for Poly Haven HDRI. |

**Copyleft/NC contamination scan (`check_assets.py`):** 0 copyleft or non-commercial license grants found in 177 scanned text files.

## 6. Planned Human-Recorded Voiceover Assets (Placeholder Entry)

| Path | Role | Format | `Asset-Origin` | Notes |
|---|---|---|---|---|
| `content/audio/vo_intro_coldopen.wav` | Cold-open intro monologue ending on `"Action."` before smashing straight into Level 1 bolt-rack + harsh daylight | 96 kHz / 24-bit mono WAV | **`human-recorded creator voiceover`** | File not yet recorded/bundled in archive. No AI voice synthesis permitted. |
