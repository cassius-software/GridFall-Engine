# Next-Gen Graphics PhD Upgrade & Cross-Platform Architecture (Tier 0–4)

**Project:** 2 LIE IN THE DARK: DIRECTOR'S CUT  
**Engine:** GRIDFALL / Scorpion Venom Engine  
**Date:** 2026-12-21  
**Policy:** Strictly trademark-safe generic terminology throughout. Zero unlicensed brand/franchise references. Empirical claims tagged with epistemic status and credence score.

---

## 1. Executive Summary & Target Envelope

- **`Established fact` (100%)** — The current repository implements a deterministic 60 Hz CPU simulation kernel (`src/sim/`), 4096-sector PVS bitvectors (`src/render/pvs_cull.hpp`), and a WebGL2 studio preview (`viewer/shared/gridfall_render.js`). No native Vulkan/D3D12/Metal RHI exists yet.
- **`Strong evidence` (90%)** — To target **PS6-equivalent next-gen Windows/Linux/macOS PC** alongside **high-end Android/iPhone TBDR GPUs** without maintaining five divergent renderers, the optimal architecture is a **single Vulkan 1.4-first RHI abstraction** backed by:
  - **Vulkan 1.4** native on Windows, Linux, and flagship Android (falling back cleanly to Vulkan 1.3 TBDR paths).
  - **KosmicKrisp** (LunarG's MIT-licensed Mesa Vulkan-on-Metal 4 ICD, Khronos Vulkan 1.4 CTS-conformant on Apple Silicon / macOS 26+ as of September 2026) with **MoltenVK** fallback for older Intel Macs / pre-Metal 4 OS versions.
  - **Optional native D3D12** backend (Agility SDK 1.619+, Shader Model 6.9) for Windows platforms where Work Graphs / native SER are preferred.
  - **Slang** (Khronos-hosted multi-vendor governance, Apache-2.0) as the single modular shader language targeting SPIR-V, DXIL, MSL, and WGSL.

---

## 2. Primary-Source Literature & Specification Synthesis (2024–2026)

### 2.1 PS6-Equivalent / Next-Gen GPU Architecture
- **`Established fact` (95%)** — **Vulkan 1.4 Core & Ecosystem**: LunarG Vulkan SDK `1.4.370.0` (Dec 2026) and Vulkan `1.4.352` (May 2026) advance modern pass-less rendering (**Dynamic Rendering** with tile-local reads), **Synchronization2**, **Timeline Semaphores**, host image copies, and descriptor-heavy bindless pipelines (`vulkan.lunarg.com`, `phoronix.com`). Vendor extensions such as `VK_NV_cooperative_matrix_decode_vector` expose hardware matrix/vector acceleration for neural rendering and compressed texture/feature decoding.
- **`Established fact` (95%)** — **Direct3D 12 Work Graphs & Shader Execution Reordering (SER)**: Microsoft standardized **SER** across vendors inside **Shader Model 6.9** (AgilitySDK `1.619`, Feb 2026) using `HitObject` and `D3D12_RAYTRACING_TIER_1_2` to reorder divergent ray-tracing threads for execution and memory coherence (`devblogs.microsoft.com/directx/shader-execution-reordering/`). **Work Graphs** (`DispatchGraph`) allow GPU-driven deferred shading nodes to specialize per-BRDF instead of running high-register-pressure uber-shaders (NVIDIA Dev Blog, Mar 2024).
- **`Strong evidence` (85%)** — **Mobile TBDR Optimization (Android / iPhone)**: Tile-Based Deferred Rendering architectures penalize external DRAM bandwidth. Using Vulkan 1.4 **Dynamic Rendering local reads** / Metal tile memory to keep G-Buffer subpasses, depth, and tone-mapping transients on-chip avoids full-frame resolve traffic and sustains thermal/wattage budgets on flagship mobile silicon.
- **`Strong evidence` (85%)** — **GPU-Driven Geometry & Memory**: Combine mesh/task shaders (or compute-driven cluster culling with `vkCmdDrawIndexedIndirectCount`) + Hi-Z occlusion + `src/render/pvs_cull.hpp` 4096-sector bitvectors, backed by **Vulkan Memory Allocator (VMA)** (MIT) for explicit per-heap VRAM budgets.

### 2.2 Photorealistic Cinematic Rendering & Trademark-Safe AAA Graphics Menu Taxonomy
Every user-facing graphics setting uses strictly **generic, trademark-safe terminology**:

| Category | Generic Feature Name | Technical Basis |
|---|---|---|
| Display / Output | HDR10 / PQ, Paper White, VRR, Low-Latency Queue | Display-referred Rec.2020 PQ transfer; bounded CPU→GPU frame queue |
| Reconstruction | Temporal Reconstruction, Dynamic Resolution Scaling (DRS), Frame Generation | Jittered sub-pixel history accumulation + optical-flow/motion-vector synthesis |
| Shading Efficiency | Variable Rate Shading (VRS) | Per-tile coarse shading rates on peripheral/low-contrast regions |
| Geometry | Virtualized Cluster Geometry, Meshlet Culling, Draw Distance | Hierarchical cluster DAG + Hi-Z + PVS bitvector culling |
| Shadows | Cascaded Shadow Maps (CSM) + PCSS, Virtual Shadow Maps (VSM), Ray-Traced Shadows | Clipmap/page-table shadow caching vs. analytic contact-hardening PCF |
| Global Illumination | Baked IBL, Dynamic Diffuse GI (DDGI), Screen-Space GI, Radiance Cascades, Reservoir-Resampled GI / Path Tracing | Probe irradiance, cascaded angular radiance, or spatiotemporal reservoir resampling |
| Reflections & Denoising | Screen-Space Reflections, Hardware RT Reflections, Neural Denoising | Stochastic reflection rays + spatiotemporal / lightweight neural filtering |
| Volumetrics | Froxel Volumetric Scattering, Local Participating Media | View-frustum 3D voxel scattering grid driven by async compute |
| Camera & Color | Physical EV100 Exposure, AgX / ACES 2.0 View Transform, 180° Shutter Motion Blur, Depth of Field, Lens Splatter, Edge Sharpening | OpenColorIO ACES 2.0 (ASWF, full Vulkan GPU renderer support) & Troy Sobotka AgX |
| Memory / Streaming | Texture Pool Budget, Mip Bias, Anisotropic Filtering | Explicit KTX2/BasisU transcode budget enforced through VMA |

### 2.3 Cross-Platform Shader & Backend Strategy
- **`Established fact` (95%)** — **Slang Shading Language** (`shader-slang.org`, Khronos-hosted, Apache-2.0): Compiles modular HLSL-compatible source with generics/interfaces to **SPIR-V (Vulkan)**, **DXIL (D3D12)**, **MSL (Metal)**, **WGSL (WebGPU)**, and CPU/CUDA, plus built-in automatic differentiation for differentiable/neural shading research.
- **`Established fact` (95%)** — **Apple Silicon / iOS Path**: LunarG's **KosmicKrisp** (MIT-licensed Mesa driver on Metal 4) passed the **Khronos Vulkan 1.4 CTS** on Apple Silicon (macOS 26+) in September 2026 (`lunarg.com`). Bundling KosmicKrisp for Metal 4 Apple Silicon + **MoltenVK** (Apache-2.0) fallback for legacy Intel/pre-Metal 4 hardware keeps a unified Vulkan 1.4 codebase.

### 2.4 Commercial License, Copyright & Trademark Hygiene Matrix

| SDK / Component | License | Commercial Safe | Notes |
|---|---|---|---|
| **Vulkan Loader / Headers / Validation Layers** | Apache-2.0 / MIT | **Yes** | Khronos open standard |
| **KosmicKrisp** (Mesa Vulkan-on-Metal 4) | MIT | **Yes** | Khronos Vulkan 1.4 CTS-conformant on Apple Silicon |
| **MoltenVK** (Vulkan-on-Metal fallback) | Apache-2.0 | **Yes** | Legacy Intel Mac / older macOS/iOS fallback |
| **Slang** Shader Compiler | Apache-2.0 | **Yes** | Khronos-hosted multi-backend compiler |
| **Vulkan Memory Allocator (VMA)** | MIT | **Yes** | Explicit GPU heap & VRAM budgeting |
| **AMD FidelityFX SDK** | MIT | **Yes** | Open-source temporal/sharpening/reflection techniques |
| **Khronos KTX2 / Basis Universal** | Apache-2.0 | **Yes** | GPU-compressed supercompressed texture streaming |
| **OpenColorIO / ACES 2.0** (ASWF) | BSD-3-Clause / Apache-2.0 | **Yes** | Full ACES 2.0 Output Transforms + Vulkan GPU renderer |
| **Direct3D 12 Agility SDK** | Microsoft Redistributable | **Conditional** | Review redistribution EULA before bundling |
| **Proprietary Vendor Upscalers / Low-Latency SDKs** | Proprietary / Restricted EULA | **Avoid in core** | Keep optional behind runtime dynamic-load plugin interfaces; never hard-link into open core |

---

## 3. Tier 0–4 Scalability Matrix

| Setting | Tier 0 (Mobile TBDR / Low) | Tier 1 (Handheld / Medium) | Tier 2 (Mainstream Desktop / High) | Tier 3 (Enthusiast / Ultra) | Tier 4 (PS6-Class / Next-Gen Ultra) |
|---|---|---|---|---|---|
| **Target API** | Vulkan 1.3 TBDR / Metal | Vulkan 1.3/1.4 | Vulkan 1.4 / D3D12 | Vulkan 1.4 / D3D12 SM 6.9 | Vulkan 1.4 + CoopVec / D3D12 WG+SER |
| **DRS / Reconstruction** | Temporal (Perf) + DRS | Temporal (Balanced) + DRS | Temporal (Quality) | Temporal (Native AA / Quality) | Temporal + Frame Generation |
| **VRS** | Per-view 2×2 coarse | Screen-space 2×2 | Content-adaptive | Off (or subtle) | Off |
| **Geometry** | Traditional Instanced + PVS | GPU Indirect + Hi-Z + PVS | Meshlets / Cluster Cull | Virtualized Cluster Geometry | Full Virtualized Clusters + Work Graphs |
| **Shadows** | 2-cascade CSM | 3-cascade CSM + PCF | 4-cascade CSM + PCSS | Virtual Shadow Maps (VSM) | VSM + Ray-Traced Contact Shadows |
| **GI / Reflections** | SH9 IBL + Baked Probes | IBL + SSGI / SSR | DDGI + SSR | Radiance Cascades / ReSTIR GI | ReSTIR PT + RT Reflections + Neural Denoise |
| **Volumetrics** | Height Fog (analytic) | Low Froxel Grid | Medium Froxel Grid | High Froxel + Async Compute | Full Froxel + Multi-Scatter Media |
| **Color / Post** | EV100 + AgX | EV100 + AgX + Bloom | EV100 + AgX/ACES 2.0 + DoF | + 180° Shutter Blur + Lens FX | Full Cinematic + HDR10/PQ 1000+ nit |
| **VRAM Budget (target)** | ≤ 1.5 GB | ≤ 3.0 GB | ≤ 6.0 GB | ≤ 10.0 GB | ≤ 14.0 GB |

---

## 4. Clean-Room C++ Architecture Implemented in Gate 1

Three zero-allocation, header-only, `-Wall -Wextra -Wpedantic -Wshadow -Werror -fno-rtti -fno-exceptions` modules verified by `tests/test_nextgen_graphics.cpp`:
1. `src/render/rhi_backend_caps.hpp` — Cross-platform backend descriptors, hardware capability flags, `alignas(16)` scalar/std430 ABI guards, and automatic `select_max_supported_tier()`.
2. `src/render/graphics_settings.hpp` — Trademark-safe AAA graphics menu schema, Tier 0–4 presets, `validate_against_caps()` runtime downgrade safety, and deterministic binary serialization/deserialization.
3. `src/render/pipeline_graph.hpp` — Deterministic render-pass DAG with topological sort, cycle rejection, and transient resource lifetime tracking across all 11 canonical passes (Indirect Cull → Hi-Z → Shadows → G-Buffer → Async Compute Volumetrics/GI → Lighting → Glass/FX → Temporal Reconstruction → HDR/AgX/ACES 2.0 Post → Diegetic AR Optical Plane → UI).

---

## 5. Honest Verification Boundaries

- **Verified locally (CPU):** All header ABI checks, Tier 0–4 presets, capability fallback downgrades, deterministic serialization round-trips, and render-pass DAG topological sorting/cycle rejection via Catch2 (`tests/test_nextgen_graphics.cpp`).
- **Not yet verified (requires GPU + SDK host):** Live Vulkan 1.4 device creation, SPIR-V compilation via Slang/glslc, KosmicKrisp/MoltenVK runtime CTS, VMA live heap budgets, and GPU frame-time/VRAM profiling. Never claim Stable Beta completion until Gate 5 hardware soak tests pass.
