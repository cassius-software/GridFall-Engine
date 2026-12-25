// ===========================================================================
//  render/pvs_cull.hpp - clean-room PVS bitvector culling (4096 sectors)
//
//  Deliberately NOT derived from vkQuake3/ioq3 (GPLv2): this is an independent
//  implementation of the well-known bitvector visibility idea (dossier IP
//  mandate). A sector is drawn only if the camera PVS, the designer cull-box
//  override and the frustum mask all agree, i.e. three ANDs over 64 words.
//
//  The M1 runtime does not yet submit draws (no RHI); this header exists so the
//  culling contract and its tests are locked in before the renderer lands.
// ===========================================================================
#pragma once

#include <array>
#include <cstdint>
#include <bit>

namespace gridfall::render {

inline constexpr uint32_t kSectorCount = 4096;
inline constexpr uint32_t kWordsPerVector = kSectorCount / 64;   // 64 words = 512 bytes

struct alignas(64) PVSBitvector {
    std::array<uint64_t, kWordsPerVector> bits{};

    void set(uint32_t sector) noexcept {
        if (sector < kSectorCount) bits[sector >> 6] |= (1ull << (sector & 63u));
    }
    void clear(uint32_t sector) noexcept {
        if (sector < kSectorCount) bits[sector >> 6] &= ~(1ull << (sector & 63u));
    }
    [[nodiscard]] bool test(uint32_t sector) const noexcept {
        return sector < kSectorCount && (bits[sector >> 6] & (1ull << (sector & 63u))) != 0;
    }
    void fill_all() noexcept { bits.fill(~0ull); }
    [[nodiscard]] uint32_t count() const noexcept {
        uint32_t n = 0;
        for (uint64_t w : bits) n += static_cast<uint32_t>(std::popcount(w));
        return n;
    }
    [[nodiscard]] PVSBitvector operator&(const PVSBitvector& o) const noexcept {
        PVSBitvector r;
        for (uint32_t i = 0; i < kWordsPerVector; ++i) r.bits[i] = bits[i] & o.bits[i];
        return r;
    }
};

struct CullResult {
    PVSBitvector visible;
    uint32_t     visible_sectors = 0;
    uint32_t     culled_by_pvs = 0;
    uint32_t     culled_by_volume = 0;
    uint32_t     culled_by_frustum = 0;
};

// Intersects camera PVS + designer cull-box override + frustum mask.
[[nodiscard]] inline CullResult cull_sectors(const PVSBitvector& camera_pvs,
                                             const PVSBitvector& designer_cull_boxes,
                                             const PVSBitvector& frustum_mask) noexcept {
    CullResult r{};
    for (uint32_t i = 0; i < kWordsPerVector; ++i) {
        const uint64_t pvs = camera_pvs.bits[i];
        const uint64_t box = designer_cull_boxes.bits[i];
        const uint64_t fru = frustum_mask.bits[i];
        r.visible.bits[i] = pvs & box & fru;
        r.culled_by_pvs     += static_cast<uint32_t>(std::popcount(pvs & ~fru));
        r.culled_by_volume  += static_cast<uint32_t>(std::popcount(pvs & fru & ~box));
        r.culled_by_frustum += static_cast<uint32_t>(std::popcount(~pvs & fru & box));
    }
    r.visible_sectors = r.visible.count();
    return r;
}

// Viewport passes required by the first-person + mirror + CCTV design.
enum class ViewportPassType : uint8_t {
    FirstPersonMain     = 0,   // hides Kira's head, draws animated viewmodel
    VRStereoEye         = 1,   // OpenXR stereo eye
    PlanarMirrorReflect = 2,   // full high-poly Kira in bathroom mirrors
    SecurityCCTVFeed    = 3    // hackable camera feed + IFF overlay
};

} // namespace gridfall::render
