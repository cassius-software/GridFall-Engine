#pragma once
// ---------------------------------------------------------------------------
//  Trademark-Safe Modern AAA Graphics Menu Schema (DOD, Zero-Allocation)
// ---------------------------------------------------------------------------
//  Generic industry-standard terminology only. Zero unlicensed brand names.
//  Includes Tier 0-4 presets, capability validation/fallback downgrades, and
//  deterministic binary round-trip serialization.
// ---------------------------------------------------------------------------

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "rhi_backend_caps.hpp"

namespace gridfall::render {

enum class ReconstructionMode : uint8_t {
    Off                 = 0,
    TemporalPerf        = 1,
    TemporalBalanced    = 2,
    TemporalQuality     = 3,
    TemporalNativeAA    = 4,
};

enum class ShadowMode : uint8_t {
    CSM_2Cascade        = 0,
    CSM_3Cascade_PCF    = 1,
    CSM_4Cascade_PCSS   = 2,
    VirtualShadowMaps   = 3,
    VSM_Plus_RTContact  = 4,
};

enum class GiMode : uint8_t {
    IBL_Only            = 0,
    SSGI                = 1,
    DDGI_Probes         = 2,
    RadianceCascades    = 3,
    ReSTIR_GI_PT        = 4,
};

enum class ReflectionMode : uint8_t {
    IBL_EnvOnly         = 0,
    ScreenSpace         = 1,
    HardwareRT          = 2,
    HardwareRT_Neural   = 3,
};

enum class ViewTransform : uint8_t {
    AgX                 = 0,
    ACES_2_0            = 1,
};

enum class VolumetricQuality : uint8_t {
    AnalyticFog         = 0,
    FroxelLow           = 1,
    FroxelMedium        = 2,
    FroxelHigh          = 3,
    FroxelUltra         = 4,
};

enum class GeometryMode : uint8_t {
    InstancedPVS        = 0,
    IndirectHiZ         = 1,
    MeshletClusters     = 2,
    VirtualizedWorkGraph = 3,
};

struct alignas(16) GraphicsSettings {
    uint32_t           version               = 1;
    QualityTier        preset                = QualityTier::Tier2_High;
    uint8_t            hdr_enabled           = 0;
    uint8_t            vrr_enabled           = 0;
    uint8_t            low_latency_queue     = 1;

    uint8_t            drs_enabled           = 1;
    uint8_t            frame_generation      = 0;
    uint8_t            vrs_enabled           = 1;
    uint8_t            async_compute         = 1;

    ReconstructionMode reconstruction        = ReconstructionMode::TemporalQuality;
    ShadowMode         shadows               = ShadowMode::CSM_4Cascade_PCSS;
    GiMode             global_illumination   = GiMode::DDGI_Probes;
    ReflectionMode     reflections           = ReflectionMode::ScreenSpace;

    GeometryMode       geometry              = GeometryMode::IndirectHiZ;
    VolumetricQuality  volumetrics           = VolumetricQuality::FroxelMedium;
    ViewTransform      view_transform        = ViewTransform::AgX;
    uint8_t            neural_denoiser       = 0;

    uint8_t            motion_blur_180       = 1;
    uint8_t            depth_of_field        = 1;
    uint8_t            lens_splatter         = 1;
    uint8_t            film_grain            = 0;

    float              target_ev100          = 12.0f;
    float              sharpening_strength   = 0.35f;
    float              paper_white_nits      = 203.0f;
    uint32_t           texture_budget_mb     = 4096;

    uint32_t           anisotropy            = 16;
    uint32_t           target_fps            = 60;
    uint32_t           reserved0             = 0;
    uint32_t           reserved1             = 0;
};

static_assert(sizeof(GraphicsSettings) == 64,
              "GraphicsSettings must remain 64 bytes");
static_assert(alignof(GraphicsSettings) == 16, "GraphicsSettings must be 16-byte aligned");
static_assert(std::is_trivially_copyable_v<GraphicsSettings>, "GraphicsSettings must be trivially copyable");

[[nodiscard]] constexpr GraphicsSettings make_preset(QualityTier tier) noexcept {
    GraphicsSettings s{};
    s.preset = tier;
    switch (tier) {
    case QualityTier::Tier0_MobileLow:
        s.hdr_enabled = 0; s.vrr_enabled = 0; s.frame_generation = 0; s.vrs_enabled = 1;
        s.async_compute = 0; s.reconstruction = ReconstructionMode::TemporalPerf;
        s.shadows = ShadowMode::CSM_2Cascade; s.global_illumination = GiMode::IBL_Only;
        s.reflections = ReflectionMode::IBL_EnvOnly; s.geometry = GeometryMode::InstancedPVS;
        s.volumetrics = VolumetricQuality::AnalyticFog; s.neural_denoiser = 0;
        s.motion_blur_180 = 0; s.depth_of_field = 0; s.lens_splatter = 0;
        s.texture_budget_mb = 1536; s.anisotropy = 4;
        break;
    case QualityTier::Tier1_Medium:
        s.hdr_enabled = 0; s.vrr_enabled = 0; s.frame_generation = 0; s.vrs_enabled = 1;
        s.async_compute = 0; s.reconstruction = ReconstructionMode::TemporalBalanced;
        s.shadows = ShadowMode::CSM_3Cascade_PCF; s.global_illumination = GiMode::SSGI;
        s.reflections = ReflectionMode::ScreenSpace; s.geometry = GeometryMode::IndirectHiZ;
        s.volumetrics = VolumetricQuality::FroxelLow; s.neural_denoiser = 0;
        s.motion_blur_180 = 0; s.depth_of_field = 1; s.lens_splatter = 1;
        s.texture_budget_mb = 3072; s.anisotropy = 8;
        break;
    case QualityTier::Tier2_High:
        // default initializer already configures Tier 2 High
        break;
    case QualityTier::Tier3_Ultra:
        s.hdr_enabled = 1; s.vrr_enabled = 1; s.frame_generation = 0; s.vrs_enabled = 0;
        s.async_compute = 1; s.reconstruction = ReconstructionMode::TemporalQuality;
        s.shadows = ShadowMode::VirtualShadowMaps; s.global_illumination = GiMode::RadianceCascades;
        s.reflections = ReflectionMode::HardwareRT; s.geometry = GeometryMode::MeshletClusters;
        s.volumetrics = VolumetricQuality::FroxelHigh; s.neural_denoiser = 0;
        s.motion_blur_180 = 1; s.depth_of_field = 1; s.lens_splatter = 1;
        s.texture_budget_mb = 10240; s.anisotropy = 16;
        break;
    case QualityTier::Tier4_NextGen:
    case QualityTier::Custom:
        s.preset = QualityTier::Tier4_NextGen;
        s.hdr_enabled = 1; s.vrr_enabled = 1; s.frame_generation = 1; s.vrs_enabled = 0;
        s.async_compute = 1; s.reconstruction = ReconstructionMode::TemporalNativeAA;
        s.shadows = ShadowMode::VSM_Plus_RTContact; s.global_illumination = GiMode::ReSTIR_GI_PT;
        s.reflections = ReflectionMode::HardwareRT_Neural; s.geometry = GeometryMode::VirtualizedWorkGraph;
        s.volumetrics = VolumetricQuality::FroxelUltra; s.neural_denoiser = 1;
        s.motion_blur_180 = 1; s.depth_of_field = 1; s.lens_splatter = 1;
        s.texture_budget_mb = 14336; s.anisotropy = 16;
        break;
    }
    return s;
}

// Gracefully clamps requested settings to verified backend capabilities.
// Returns the count of individual settings downgraded for telemetry/UI notices.
[[nodiscard]] constexpr uint32_t validate_against_caps(GraphicsSettings& s, const RhiBackendCaps& caps) noexcept {
    uint32_t downgrades = 0;
    if (s.hdr_enabled && !caps.hdr10_pq) { s.hdr_enabled = 0; ++downgrades; }
    if (s.vrr_enabled && !caps.vrr_supported) { s.vrr_enabled = 0; ++downgrades; }
    if (s.vrs_enabled && !caps.vrs_tier2) { s.vrs_enabled = 0; ++downgrades; }
    if (s.async_compute && !caps.async_compute) { s.async_compute = 0; ++downgrades; }
    if (s.frame_generation && !caps.async_compute) { s.frame_generation = 0; ++downgrades; }

    if (s.geometry == GeometryMode::VirtualizedWorkGraph && !caps.work_graphs) {
        s.geometry = caps.mesh_shaders ? GeometryMode::MeshletClusters
                   : caps.indirect_count ? GeometryMode::IndirectHiZ
                   : GeometryMode::InstancedPVS;
        ++downgrades;
    } else if (s.geometry == GeometryMode::MeshletClusters && !caps.mesh_shaders) {
        s.geometry = caps.indirect_count ? GeometryMode::IndirectHiZ : GeometryMode::InstancedPVS;
        ++downgrades;
    } else if (s.geometry == GeometryMode::IndirectHiZ && !caps.indirect_count) {
        s.geometry = GeometryMode::InstancedPVS;
        ++downgrades;
    }

    if (s.shadows == ShadowMode::VSM_Plus_RTContact && !caps.ray_tracing_inline) {
        s.shadows = caps.indirect_count ? ShadowMode::VirtualShadowMaps : ShadowMode::CSM_3Cascade_PCF;
        ++downgrades;
    } else if (s.shadows == ShadowMode::VirtualShadowMaps && !caps.indirect_count) {
        s.shadows = ShadowMode::CSM_3Cascade_PCF;
        ++downgrades;
    }

    if (s.global_illumination == GiMode::ReSTIR_GI_PT && !caps.ray_tracing_inline) {
        s.global_illumination = caps.async_compute ? GiMode::DDGI_Probes : GiMode::IBL_Only;
        ++downgrades;
    } else if (s.global_illumination == GiMode::RadianceCascades && !caps.async_compute) {
        s.global_illumination = GiMode::IBL_Only;
        ++downgrades;
    }

    if (s.reflections == ReflectionMode::HardwareRT_Neural &&
        (!caps.ray_tracing_inline || !caps.cooperative_vectors)) {
        s.reflections = caps.ray_tracing_inline ? ReflectionMode::HardwareRT : (caps.is_tbdr ? ReflectionMode::IBL_EnvOnly : ReflectionMode::ScreenSpace);
        ++downgrades;
    } else if (s.reflections == ReflectionMode::HardwareRT && !caps.ray_tracing_inline) {
        s.reflections = caps.is_tbdr ? ReflectionMode::IBL_EnvOnly : ReflectionMode::ScreenSpace;
        ++downgrades;
    }

    if (s.neural_denoiser && !caps.cooperative_vectors) {
        s.neural_denoiser = 0;
        ++downgrades;
    }

    // Clamp texture pool budget to <= 75% of reported VRAM to leave room for targets & OS.
    const uint32_t max_budget = (caps.dedicated_vram_mb * 3u) / 4u;
    if (caps.dedicated_vram_mb > 0 && s.texture_budget_mb > max_budget) {
        s.texture_budget_mb = max_budget;
        ++downgrades;
    }
    return downgrades;
}

inline void serialize_settings(const GraphicsSettings& s, std::array<uint8_t, sizeof(GraphicsSettings)>& out) noexcept {
    std::memcpy(out.data(), &s, sizeof(GraphicsSettings));
}

inline bool deserialize_settings(const std::array<uint8_t, sizeof(GraphicsSettings)>& in, GraphicsSettings& out) noexcept {
    GraphicsSettings tmp{};
    std::memcpy(&tmp, in.data(), sizeof(GraphicsSettings));
    if (tmp.version != 1) return false;
    out = tmp;
    return true;
}

} // namespace gridfall::render
