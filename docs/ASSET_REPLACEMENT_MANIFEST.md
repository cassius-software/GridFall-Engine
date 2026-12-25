# Asset Replacement Manifest — Photorealistic Production Gate

**Strict Policy:** **ONLY photorealistic elements** ship in the final product (`1 unit = 1.0 m` real-world metric scale). No cartoon, stylized, or arcade placeholders are permitted in the shipped release.

## Current Temporary Blockout / Placeholder Inventory

| Asset / Subsystem | Current File(s) | Current Status | Required Final Photorealistic Replacement |
|---|---|---|---|
| **Weapon Viewmodel Meshes** | `src/render/fp_viewmodel_rig.hpp` | **Temporary blockout** (parametric boxes at metric scale: carbine ~0.68 m suppressed, sidearm ~0.31 m suppressed) | Human-authored glTF 2.0 PBR scanned/high-poly weapon meshes + KTX2/BasisU 4K ORM/normal maps |
| **World / Architecture Geometry** | `src/render/vk/vk_native_renderer.hpp` + `GeometryWorld` | **Temporary blockout** (AABBs, agent silhouettes `1.78 m` tall / `0.64 m` wide, eye height `1.62 m`) | Photorealistic architectural scans/modular glTF 2.0 kits, KTX2/BasisU PBR materials, bevelled concrete/steel/glass |
| **Surface Textures & Shader Materials** | `shaders/gridfall_native.{vert,frag}` | **Temporary blockout** (architectural grid line + flat tint + AgX approximation) | Full PBR multi-scatter GGX textures (albedo, normal, roughness, metalness, AO) + ACES 2.0 / AgX LUT |
| **First-Person Animation Rig** | `src/render/fp_viewmodel_rig.hpp` | **Temporary procedural rig** (damped springs + analytical 2-bone IK) | Optical/inertial mocap FBX/BVH skeletons retargeted to metric scale + full finger/hand/reload mocap |
| **Character Avatars (Legacy Viewer)** | `content/art/characters/*.glb` | **Placeholder** (original CC0-1.0 procedurally-generated placeholders via `tools/assets/build_placeholders.py`) | Production photorealistic character scans with real wardrobe/gear (zero trademarks) |
| **96 kHz Audio Stems & Ballistics** | `src/audio/acoustics_dsp_96k.hpp`, `viewer/shared/gridfall_audio.js` | **Temporary procedural DSP / parameter envelope** | Real 96 kHz / 24-bit field-recorded DAW stems (outdoor/indoor gunshots, bolt clacks, brass, canyon tails) |
| **Cold-Open Voiceover** | `content/audio/vo_intro_coldopen.wav` | **Not yet recorded** | Human-recorded creator voiceover (96 kHz / 24-bit mono WAV, zero AI voice synthesis) |

## Verified Real-World Metric Scaling Constants (`1 unit = 1.0 m`)

- Player first-person eye height (`native_main.cpp`, `intro_flyover.hpp`): **`1.62 m`**
- Standing agent silhouette height (`vk_native_renderer.hpp`): **`1.78 m`**, shoulder width **`0.64 m`**
- Reverse-Z camera near plane (`vk_native_renderer.hpp`): **`0.05 m`** (prevents weapon/wall clipping and z-fighting)
- Carbine 2039 blockout length (`fp_viewmodel_rig.hpp`): **`0.62 m`** unsuppressed, **`0.78 m`** suppressed (`z = 0.10 .. -0.68 m`)
- Sidearm 2039 blockout length (`fp_viewmodel_rig.hpp`): **`0.22 m`** unsuppressed, **`0.37 m`** suppressed (`z = 0.06 .. -0.31 m`)
