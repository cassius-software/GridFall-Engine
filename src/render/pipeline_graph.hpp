#pragma once
// ---------------------------------------------------------------------------
//  Deterministic Zero-Allocation Frame-Graph / Render-Pass DAG
// ---------------------------------------------------------------------------
//  Describes the canonical next-gen frame pipeline with topological sorting,
//  cycle detection, and transient resource lifetime computation.
// ---------------------------------------------------------------------------

#include <array>
#include <cstddef>
#include <cstdint>

namespace gridfall::render {

enum class PassQueue : uint8_t {
    Graphics     = 0,
    AsyncCompute = 1,
    Present      = 2,
};

enum class ResourceId : uint8_t {
    InstanceBuffer    = 0,
    VisibleDraws      = 1,
    HiZPyramid        = 2,
    ShadowAtlas       = 3,
    GBuffer           = 4,
    VolumetricFroxels = 5,
    GiRadiance        = 6,
    HdrColor          = 7,
    ReconstructedHdr  = 8,
    PostLdr           = 9,
    ArOpticalPlane    = 10,
    Backbuffer        = 11,
    Count             = 12,
};

struct PassDesc {
    const char* name         = "";
    PassQueue   queue        = PassQueue::Graphics;
    uint32_t    read_mask    = 0;
    uint32_t    write_mask   = 0;
    uint8_t     enabled      = 1;
};

struct ResourceLifetime {
    uint16_t first_pass = 0xFFFFu;
    uint16_t last_pass  = 0;
    bool     used       = false;
};

constexpr uint32_t res_bit(ResourceId id) noexcept {
    return 1u << static_cast<uint32_t>(id);
}

template <size_t MaxPasses = 32>
class PipelineGraph {
public:
    bool add_pass(const PassDesc& p) noexcept {
        if (count_ >= MaxPasses) return false;
        passes_[count_++] = p;
        return true;
    }

    [[nodiscard]] size_t pass_count() const noexcept { return count_; }
    [[nodiscard]] const PassDesc& pass(size_t i) const noexcept { return passes_[i]; }

    // Kahn's topological sort over resource write->read dependencies.
    // Returns false if a dependency cycle is detected.
    bool compile(std::array<uint16_t, MaxPasses>& out_order,
                 size_t& out_len,
                 std::array<ResourceLifetime, static_cast<size_t>(ResourceId::Count)>& lifetimes) const noexcept {
        std::array<std::array<uint8_t, MaxPasses>, MaxPasses> adj{};
        std::array<uint16_t, MaxPasses> indeg{};
        std::array<uint8_t, MaxPasses> emitted{};

        // Build write -> read edges between enabled passes.
        for (size_t i = 0; i < count_; ++i) {
            if (!passes_[i].enabled) continue;
            for (size_t j = 0; j < count_; ++j) {
                if (i == j || !passes_[j].enabled) continue;
                if ((passes_[i].write_mask & passes_[j].read_mask) != 0u) {
                    if (!adj[i][j]) {
                        adj[i][j] = 1;
                        ++indeg[j];
                    }
                }
            }
        }

        size_t expected = 0;
        for (size_t i = 0; i < count_; ++i) {
            if (passes_[i].enabled) ++expected;
        }

        out_len = 0;
        for (size_t step = 0; step < expected; ++step) {
            size_t pick = MaxPasses;
            for (size_t i = 0; i < count_; ++i) {
                if (passes_[i].enabled && !emitted[i] && indeg[i] == 0) {
                    pick = i;
                    break;
                }
            }
            if (pick == MaxPasses) return false; // cycle detected
            emitted[pick] = 1;
            out_order[out_len++] = static_cast<uint16_t>(pick);
            for (size_t j = 0; j < count_; ++j) {
                if (adj[pick][j]) --indeg[j];
            }
        }

        lifetimes = {};
        for (size_t oi = 0; oi < out_len; ++oi) {
            const uint32_t mask = passes_[out_order[oi]].read_mask | passes_[out_order[oi]].write_mask;
            for (size_t r = 0; r < static_cast<size_t>(ResourceId::Count); ++r) {
                if ((mask & (1u << r)) != 0u) {
                    auto& lt = lifetimes[r];
                    if (!lt.used) {
                        lt.used = true;
                        lt.first_pass = static_cast<uint16_t>(oi);
                    }
                    lt.last_pass = static_cast<uint16_t>(oi);
                }
            }
        }
        return true;
    }

private:
    std::array<PassDesc, MaxPasses> passes_{};
    size_t count_ = 0;
};

[[nodiscard]] inline PipelineGraph<16> build_canonical_nextgen_graph() noexcept {
    PipelineGraph<16> g;
    g.add_pass({"IndirectCull", PassQueue::AsyncCompute, res_bit(ResourceId::InstanceBuffer), res_bit(ResourceId::VisibleDraws), 1});
    g.add_pass({"HiZPyramid", PassQueue::Graphics, res_bit(ResourceId::VisibleDraws), res_bit(ResourceId::HiZPyramid), 1});
    g.add_pass({"ShadowMaps", PassQueue::Graphics, res_bit(ResourceId::VisibleDraws) | res_bit(ResourceId::HiZPyramid), res_bit(ResourceId::ShadowAtlas), 1});
    g.add_pass({"GBuffer", PassQueue::Graphics, res_bit(ResourceId::VisibleDraws) | res_bit(ResourceId::HiZPyramid), res_bit(ResourceId::GBuffer), 1});
    g.add_pass({"Volumetrics", PassQueue::AsyncCompute, res_bit(ResourceId::ShadowAtlas) | res_bit(ResourceId::GBuffer), res_bit(ResourceId::VolumetricFroxels), 1});
    g.add_pass({"GlobalIllum", PassQueue::AsyncCompute, res_bit(ResourceId::ShadowAtlas) | res_bit(ResourceId::GBuffer), res_bit(ResourceId::GiRadiance), 1});
    g.add_pass({"DeferredLight", PassQueue::Graphics, res_bit(ResourceId::GBuffer) | res_bit(ResourceId::ShadowAtlas) | res_bit(ResourceId::VolumetricFroxels) | res_bit(ResourceId::GiRadiance), res_bit(ResourceId::HdrColor), 1});
    g.add_pass({"GlassAndFX", PassQueue::Graphics, res_bit(ResourceId::HdrColor) | res_bit(ResourceId::GBuffer), res_bit(ResourceId::HdrColor), 1});
    g.add_pass({"TemporalReconstruct", PassQueue::Graphics, res_bit(ResourceId::HdrColor) | res_bit(ResourceId::GBuffer), res_bit(ResourceId::ReconstructedHdr), 1});
    g.add_pass({"HdrPostViewXform", PassQueue::Graphics, res_bit(ResourceId::ReconstructedHdr), res_bit(ResourceId::PostLdr), 1});
    g.add_pass({"ArOpticalPlane", PassQueue::Graphics, res_bit(ResourceId::PostLdr), res_bit(ResourceId::ArOpticalPlane), 1});
    g.add_pass({"UniversalUI", PassQueue::Present, res_bit(ResourceId::ArOpticalPlane), res_bit(ResourceId::Backbuffer), 1});
    return g;
}

} // namespace gridfall::render
