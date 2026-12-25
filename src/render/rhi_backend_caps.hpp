#pragma once
// ---------------------------------------------------------------------------
//  Cross-Platform RHI Backend Capability & Feature-Gate Descriptor
// ---------------------------------------------------------------------------
//  Clean-room, zero-allocation POD contract for Tier 0 (Mobile TBDR) through
//  Tier 4 (Next-Gen / PS6-class PC). No vendor/proprietary SDK headers.
// ---------------------------------------------------------------------------

#include <cstdint>
#include <type_traits>

namespace gridfall::render {

enum class RhiBackend : uint8_t {
    Vulkan13_TBDR      = 0, // Android / mobile tile-based deferred renderer
    Vulkan14_Desktop   = 1, // Windows / Linux Vulkan 1.4 core
    Vulkan14_Kosmic    = 2, // Apple Silicon / macOS 26+ (Metal 4 ICD)
    Vulkan_MoltenVK    = 3, // Legacy Intel Mac / older macOS-iOS fallback
    Direct3D12_SM69    = 4, // Optional Windows native D3D12 Agility SDK
    WebGPU_WASI        = 5, // Browser / sandboxed fallback
};

enum class QualityTier : uint8_t {
    Tier0_MobileLow   = 0,
    Tier1_Medium      = 1,
    Tier2_High        = 2,
    Tier3_Ultra       = 3,
    Tier4_NextGen     = 4, // PS6-equivalent desktop / flagship
    Custom            = 5,
};

struct alignas(16) RhiBackendCaps {
    RhiBackend backend                  = RhiBackend::Vulkan14_Desktop;
    uint8_t    is_tbdr                  = 0; // mobile tile-memory architecture
    uint8_t    dynamic_rendering        = 0;
    uint8_t    sync2                    = 0;
    uint8_t    timeline_semaphores      = 0;
    uint8_t    bindless_descriptors     = 0;
    uint8_t    indirect_count           = 0; // vkCmdDrawIndexedIndirectCount / ExecuteIndirect
    uint8_t    mesh_shaders             = 0;
    uint8_t    work_graphs              = 0;
    uint8_t    ray_tracing_inline       = 0;
    uint8_t    ray_tracing_ser          = 0; // Shader Execution Reordering
    uint8_t    cooperative_vectors      = 0; // Neural matrix/vector hardware decode
    uint8_t    vrs_tier2                = 0;
    uint8_t    async_compute            = 0;
    uint8_t    hdr10_pq                 = 0;
    uint8_t    vrr_supported            = 0;

    uint32_t   dedicated_vram_mb        = 0;
    uint32_t   max_sampled_images       = 0;
    uint32_t   max_push_constant_bytes  = 0;
    uint32_t   reserved                 = 0;

    static constexpr RhiBackendCaps make_mobile_tbdr(uint32_t vram_mb = 2048) noexcept {
        RhiBackendCaps c{};
        c.backend = RhiBackend::Vulkan13_TBDR;
        c.is_tbdr = 1;
        c.dynamic_rendering = 1;
        c.sync2 = 1;
        c.timeline_semaphores = 1;
        c.bindless_descriptors = 1;
        c.indirect_count = 0;
        c.vrs_tier2 = 1;
        c.dedicated_vram_mb = vram_mb;
        c.max_sampled_images = 4096;
        c.max_push_constant_bytes = 128;
        return c;
    }

    static constexpr RhiBackendCaps make_apple_silicon(bool kosmic_metal4 = true, uint32_t unified_mb = 8192) noexcept {
        RhiBackendCaps c{};
        c.backend = kosmic_metal4 ? RhiBackend::Vulkan14_Kosmic : RhiBackend::Vulkan_MoltenVK;
        c.is_tbdr = 1;
        c.dynamic_rendering = 1;
        c.sync2 = 1;
        c.timeline_semaphores = 1;
        c.bindless_descriptors = kosmic_metal4 ? 1u : 0u;
        c.indirect_count = kosmic_metal4 ? 1u : 0u;
        c.mesh_shaders = kosmic_metal4 ? 1u : 0u;
        c.ray_tracing_inline = kosmic_metal4 ? 1u : 0u;
        c.async_compute = 1;
        c.hdr10_pq = 1;
        c.vrr_supported = 1;
        c.dedicated_vram_mb = unified_mb;
        c.max_sampled_images = kosmic_metal4 ? 65536u : 256u;
        c.max_push_constant_bytes = 256;
        return c;
    }

    static constexpr RhiBackendCaps make_non_rt_laptop(uint32_t vram_mb = 4096) noexcept {
        RhiBackendCaps c{};
        c.backend = RhiBackend::Vulkan14_Desktop;
        c.dynamic_rendering = 1;
        c.sync2 = 1;
        c.timeline_semaphores = 1;
        c.bindless_descriptors = 1;
        c.indirect_count = 1;
        c.vrs_tier2 = 1;
        c.async_compute = 1;
        c.dedicated_vram_mb = vram_mb;
        c.max_sampled_images = 16384;
        c.max_push_constant_bytes = 128;
        return c;
    }

    static constexpr RhiBackendCaps make_nextgen_tier4(uint32_t vram_mb = 16384) noexcept {
        RhiBackendCaps c{};
        c.backend = RhiBackend::Vulkan14_Desktop;
        c.dynamic_rendering = 1;
        c.sync2 = 1;
        c.timeline_semaphores = 1;
        c.bindless_descriptors = 1;
        c.indirect_count = 1;
        c.mesh_shaders = 1;
        c.work_graphs = 1;
        c.ray_tracing_inline = 1;
        c.ray_tracing_ser = 1;
        c.cooperative_vectors = 1;
        c.vrs_tier2 = 1;
        c.async_compute = 1;
        c.hdr10_pq = 1;
        c.vrr_supported = 1;
        c.dedicated_vram_mb = vram_mb;
        c.max_sampled_images = 1048576;
        c.max_push_constant_bytes = 256;
        return c;
    }
};

static_assert(sizeof(RhiBackendCaps) == 32, "RhiBackendCaps must remain 32 bytes (std430 friendly)");
static_assert(alignof(RhiBackendCaps) == 16, "RhiBackendCaps must be 16-byte aligned");
static_assert(std::is_trivially_copyable_v<RhiBackendCaps>, "RhiBackendCaps must be trivially copyable");

[[nodiscard]] constexpr QualityTier select_max_supported_tier(const RhiBackendCaps& caps) noexcept {
    if (caps.mesh_shaders && caps.work_graphs && caps.ray_tracing_inline &&
        caps.ray_tracing_ser && caps.cooperative_vectors && caps.dedicated_vram_mb >= 12288u) {
        return QualityTier::Tier4_NextGen;
    }
    if (caps.mesh_shaders && caps.ray_tracing_inline && caps.indirect_count &&
        caps.dedicated_vram_mb >= 8192u) {
        return QualityTier::Tier3_Ultra;
    }
    if (caps.indirect_count && caps.async_compute && caps.bindless_descriptors &&
        caps.dedicated_vram_mb >= 4096u) {
        return QualityTier::Tier2_High;
    }
    if (caps.dynamic_rendering && caps.sync2 && caps.dedicated_vram_mb >= 2560u) {
        return QualityTier::Tier1_Medium;
    }
    return QualityTier::Tier0_MobileLow;
}

} // namespace gridfall::render
